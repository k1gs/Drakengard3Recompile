/* Cache decoded attributes in CPU memory for one indexed triangle list.
 * The D3D12 upload heap is write-combined. Never read it back to expand a
 * repeated index. Check the actual guest bytes even on an index hit. */
enum { PORT_VERTEX_CACHE_SLOTS = 32 };

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

typedef void (*PortVertexDecoder)(const u8* source, float out[4]);

typedef struct {
    u32 attribute;
    u32 components;
    u32 bytes;
    u32 snapshot_offset;
    PortVertexDecoder decode;
} PortVertexField;

typedef struct {
    u32 first_field, field_count;
    u32 bytes, stride, base_ea;
} PortVertexSpan;

typedef struct {
    u32 index;
    u8 source[16 * 16];
    VPSlot decoded[16];
} PortDecodedVertex;

typedef struct {
    PortVertexField fields[16];
    PortVertexSpan spans[16];
    unsigned span_count;
    unsigned first_individual, field_count;
    unsigned source_bytes;
    u32 valid;
    PortDecodedVertex entries[PORT_VERTEX_CACHE_SLOTS];
    u32 uploaded_index[PORT_VERTEX_CACHE_SLOTS];
    const PortVertexInputs* inputs;
    unsigned stride_slots;
} PortIndexedVertices;

static u32 port_vertex_input_bytes(u32 type, u32 components)
{
    switch (type) {
    case 1: /* S1 */
    case 3: /* SF */
    case 5: /* S32K */
        return components * 2;
    case 4: /* UB */
    case 7: /* UB256 */
        return components;
    case 6: /* CMP */
        return 4;
    default:
        /* Float32 and the existing diagnostic decoder for unknown types. */
        return components * 4;
    }
}

static u32 port_vertex_layout_offset(const rsx_vertex_attrib* attr)
{
    /* The other inputs retain register order and resolve at every fetch. */
    return !(attr->offset & 0x80000000u) && attr->frequency <= 1 ? attr->offset : UINT32_MAX;
}

/* A draw fixes the format and component count. These small readers touch only
 * the supplied lanes, so immediate register values survive a partial array. */
static void port_vertex_float2(const u8* src, float out[4])
{
    out[0] = port_rsx_rd_bef(src);
    out[1] = port_rsx_rd_bef(src + 4);
}

static void port_vertex_float3(const u8* src, float out[4])
{
    port_vertex_float2(src, out);
    out[2] = port_rsx_rd_bef(src + 8);
}

static void port_vertex_float4(const u8* src, float out[4])
{
    port_vertex_float3(src, out);
    out[3] = port_rsx_rd_bef(src + 12);
}

static void port_vertex_half2(const u8* src, float* out)
{
    out[0] = port_rsx_rd_half_be(src);
    out[1] = port_rsx_rd_half_be(src + 2);
}

static void port_vertex_half4(const u8* src, float out[4])
{
    port_vertex_half2(src, out);
    port_vertex_half2(src + 4, out + 2);
}

#if defined(_M_X64) || defined(__SSE2__)
static inline __m128 port_vertex_byte_lanes(const u8* src)
{
    int packed;
    memcpy(&packed, src, sizeof(packed));
    __m128i zero = _mm_setzero_si128();
    __m128i words = _mm_unpacklo_epi8(_mm_cvtsi32_si128(packed), zero);
    return _mm_cvtepi32_ps(_mm_unpacklo_epi16(words, zero));
}
#endif

static void port_vertex_uint8x4(const u8* src, float out[4])
{
#if defined(_M_X64) || defined(__SSE2__)
    _mm_storeu_ps(out, port_vertex_byte_lanes(src));
#else
    for (unsigned i = 0; i < 4; ++i) out[i] = (float)src[i];
#endif
}

static void port_vertex_unorm8x4(const u8* src, float out[4])
{
#if defined(_M_X64) || defined(__SSE2__)
    _mm_storeu_ps(out, _mm_div_ps(port_vertex_byte_lanes(src), _mm_set1_ps(255.0f)));
#else
    for (unsigned i = 0; i < 4; ++i) out[i] = (float)src[i] / 255.0f;
#endif
}

static PortVertexDecoder port_vertex_decoder(u32 type, u32 components)
{
    switch (type) {
    case 2:
        if (components == 2) return port_vertex_float2;
        if (components == 3) return port_vertex_float3;
        if (components == 4) return port_vertex_float4;
        break;
    case 3:
        if (components == 2) return port_vertex_half2;
        if (components == 4) return port_vertex_half4;
        break;
    case 4:
        if (components == 4) return port_vertex_unorm8x4;
        break;
    case 6:
        return port_decode_cmp_vertex;
    case 7:
        if (components == 4) return port_vertex_uint8x4;
        break;
    }
    return NULL;
}

static void port_setup_indexed_vertices(PortIndexedVertices* cache, const rsx_state* state,
                                        const PortVertexInputs* inputs)
{
    const u16 needed = port_vertex_attribute_mask(inputs);
    unsigned field_count = 0;
    cache->inputs = inputs;
    cache->stride_slots = 16;
    cache->span_count = 0;
    cache->valid = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const rsx_vertex_attrib* attr = &state->vertex_attribs[i];
        if (!attr->enabled || !(needed & (1u << i))) continue;
        /* Attribute register order need not match the layout in memory. */
        u32 order = port_vertex_layout_offset(attr);
        unsigned pos = field_count++;
        while (pos && port_vertex_layout_offset(&state->vertex_attribs[cache->fields[pos - 1].attribute]) > order) {
            cache->fields[pos] = cache->fields[pos - 1];
            --pos;
        }
        PortVertexField* field = &cache->fields[pos];
        field->attribute = i;
        field->components = port_vertex_components(attr);
        field->bytes = port_vertex_input_bytes(attr->type, field->components);
        field->snapshot_offset = 0;
        field->decode = port_fast_vertex_expansion ? port_vertex_decoder(attr->type, field->components) : NULL;
    }

    u32 snapshot_offset = 0;
    PortVertexSpan* span = NULL;
    u32 span_offset = 0;
    u32 snapshot_start = 0;
    cache->field_count = field_count;
    cache->first_individual = field_count;
    for (unsigned i = 0; i < field_count; ++i) {
        PortVertexField* field = &cache->fields[i];
        const rsx_vertex_attrib* attr = &state->vertex_attribs[field->attribute];
        if (port_vertex_layout_offset(attr) == UINT32_MAX) {
            cache->first_individual = i;
            break;
        }
        /* Only join overlapping or adjacent fields of the same LOCAL stream.
         * A gap can include inaccessible guest memory. */
        if (!span || attr->stride != span->stride || attr->offset - span_offset > span->bytes) {
            span = &cache->spans[cache->span_count++];
            span->first_field = i;
            span->field_count = 0;
            span->bytes = 0;
            span->stride = attr->stride;
            span->base_ea = cellGcmResolveLocated(1, attr->offset);
            span_offset = attr->offset;
            snapshot_start = snapshot_offset;
        }
        u32 relative = attr->offset - span_offset;
        field->snapshot_offset = snapshot_start + relative;
        if (relative + field->bytes > span->bytes) span->bytes = relative + field->bytes;
        snapshot_offset = snapshot_start + span->bytes;
        ++span->field_count;
    }
    /* MAIN and frequency-divided inputs retain individual source lookups. */
    for (unsigned i = cache->first_individual; i < field_count; ++i) {
        cache->fields[i].snapshot_offset = snapshot_offset;
        snapshot_offset += cache->fields[i].bytes;
    }
    cache->source_bytes = snapshot_offset;
}

static void port_begin_indexed_vertices(PortIndexedVertices* cache, const rsx_state* state)
{
    port_setup_indexed_vertices(cache, state, NULL);
}

static void port_decode_vertex_field(const rsx_state* state, const PortVertexField* field,
                                     PortDecodedVertex* vertex)
{
    unsigned attr = field->attribute;
    const u8* source = vertex->source + field->snapshot_offset;
    float* out = vertex->decoded[attr].v;
    if (field->decode)
        field->decode(source, out);
    else
        port_decode_attrib(&state->vertex_attribs[attr], attr, field->components, source, out);
}

/* Keep short live spans in registers between comparison and snapshot. Both
 * end loads stay inside the field, even for an unaligned float3 at a page end.
 * On a new index the previous snapshot can be uninitialized. */
static int port_snapshot_vertex_bytes(u8* saved, const u8* source, u32 bytes, int same_index)
{
    if (bytes == sizeof(u32)) {
        u32 value;
        memcpy(&value, source, sizeof(value));
        if (same_index && !memcmp(saved, &value, sizeof(value))) return 1;
        memcpy(saved, &value, sizeof(value));
        return 0;
    }
    if (bytes >= sizeof(u64) && bytes <= 2 * sizeof(u64)) {
        u64 head, tail;
        size_t end = bytes - sizeof(tail);
        memcpy(&head, source, sizeof(head));
        memcpy(&tail, source + end, sizeof(tail));
        if (same_index && !memcmp(saved, &head, sizeof(head)) &&
                          !memcmp(saved + end, &tail, sizeof(tail))) return 1;
        memcpy(saved, &head, sizeof(head));
        memcpy(saved + end, &tail, sizeof(tail));
        return 0;
    }
#if defined(_M_X64) || defined(__SSE2__)
    if (bytes > 16 && bytes <= 32) {
        size_t end = bytes - 16;
        __m128i head = _mm_loadu_si128((const __m128i*)source);
        __m128i tail = _mm_loadu_si128((const __m128i*)(source + end));
        if (same_index) {
            __m128i a = _mm_cmpeq_epi8(head, _mm_loadu_si128((const __m128i*)saved));
            __m128i b = _mm_cmpeq_epi8(tail, _mm_loadu_si128((const __m128i*)(saved + end)));
            if (_mm_movemask_epi8(_mm_and_si128(a, b)) == 0xffff) return 1;
        }
        _mm_storeu_si128((__m128i*)saved, head);
        _mm_storeu_si128((__m128i*)(saved + end), tail);
        return 0;
    }
#endif
    if (same_index && !memcmp(saved, source, bytes)) return 1;
    memcpy(saved, source, bytes);
    return 0;
}

static unsigned port_refresh_vertex(PortIndexedVertices* cache, const rsx_state* state, u32 index)
{
    unsigned slot = index % PORT_VERTEX_CACHE_SLOTS;
    u32 bit = 1u << slot;
    PortDecodedVertex* entry = &cache->entries[slot];
    int same_index = (cache->valid & bit) && entry->index == index;
    unsigned reused = same_index;

    if (!(cache->valid & bit)) {
        /* Disabled attributes and unsupplied components keep their immediate
         * register values for this draw. Format and registers are RSX state. */
        memcpy(entry->decoded, state->vertex_data4f, sizeof(entry->decoded));
        cache->valid |= bit;
    }
    entry->index = index;
    for (unsigned i = 0; i < cache->span_count; ++i) {
        const PortVertexSpan* span = &cache->spans[i];
        const PortVertexField* first = &cache->fields[span->first_field];
        u32 ea = span->base_ea + index * span->stride;
        if (ea > UINT32_MAX - (span->bytes - 1)) {
            /* Each field's guest start address wraps separately at 32 bits. */
            for (unsigned k = 0; k < span->field_count; ++k) {
                const PortVertexField* field = &first[k];
                const u8* src = port_vertex_source(state, field->attribute, index);
                port_decode_attrib(&state->vertex_attribs[field->attribute], field->attribute,
                                   field->components, src, entry->decoded[field->attribute].v);
            }
            reused = 0;
            continue;
        }
        const u8* src = vm_base + ea;
        u8* saved = entry->source + first->snapshot_offset;
        if (port_snapshot_vertex_bytes(saved, src, span->bytes, same_index)) continue;
        for (unsigned k = 0; k < span->field_count; ++k)
            port_decode_vertex_field(state, &first[k], entry);
        reused = 0;
    }
    for (unsigned i = cache->first_individual; i < cache->field_count; ++i) {
        const PortVertexField* field = &cache->fields[i];
        const u8* src = port_vertex_source(state, field->attribute, index);
        u8* saved = entry->source + field->snapshot_offset;
        if (port_snapshot_vertex_bytes(saved, src, field->bytes, same_index)) continue;
        port_decode_vertex_field(state, field, entry);
        reused = 0;
    }
    /* VTX_POS requests the full-input path before the packet is prepared. */
    if (!cache->inputs)
        rsx_vtx_pos_dbg(state, entry->decoded[0].v, port_vertex_components(&state->vertex_attribs[0]));
    return reused;
}

static unsigned port_expand_vertex(PortIndexedVertices* cache, const rsx_state* state,
                                   u32 index, VPSlot out[16])
{
    unsigned reused = port_refresh_vertex(cache, state, index);
    const PortDecodedVertex* entry = &cache->entries[index % PORT_VERTEX_CACHE_SLOTS];
    memcpy(out, entry->decoded, sizeof(entry->decoded));
    return reused;
}

static void port_index_vertex(PortIndexedVertices* cache, const rsx_state* state, u32 index,
                              VPSlot* vertices, u32 base_vertex, u32* written, u32* output_index)
{
    unsigned slot = index % PORT_VERTEX_CACHE_SLOTS;
    if (!port_refresh_vertex(cache, state, index)) {
        /* A changed guest value needs its own immutable GPU vertex. Previous
         * indices may still refer to the old contents of this cache slot. */
        const PortDecodedVertex* entry = &cache->entries[slot];
        port_store_vertex_inputs(vertices + *written * cache->stride_slots, entry->decoded, cache->inputs);
        cache->uploaded_index[slot] = base_vertex + *written;
        ++*written;
    }
    *output_index = cache->uploaded_index[slot];
}

static u32 port_read_local_index(const u8* base, u32 index, unsigned width)
{
    const u8* p = base + (u64)index * width;
    u32 value = ((u32)p[0] << 8) | p[1];
    if (width == 4) value = (value << 16) | ((u32)p[2] << 8) | p[3];
    return value;
}

static const u8* port_local_index_base(const rsx_state* state, u32 count)
{
    if (count && port_use_local_index_base && (state->index_array_dma & 0xf) == 0) {
        /* Only the LOCAL base is stable for the draw. Fetch live index bytes
         * at each reference and resolve MAIN IO mappings at the point of use. */
        return vm_base + cellGcmResolveLocated(1, state->index_array_offset);
    }
    return NULL;
}

static u32 port_expand_indexed_vertices(const rsx_state* state, u32 first, u32 count, VPSlot* out)
{
    PortIndexedVertices cache;
    port_begin_indexed_vertices(&cache, state);
    const u8* local = port_local_index_base(state, count);
    const unsigned width = ((state->index_array_dma >> 4) & 0xf) == 1 ? 2 : 4;
    u32 reused = 0;
    for (u32 k = 0; k < count; ++k) {
        u32 index = local ? port_read_local_index(local, first + k, width) : read_guest_index(state, first + k);
        reused += port_expand_vertex(&cache, state, index, &out[k * 16]);
    }
    return reused;
}

static u32 port_index_vertices(const rsx_state* state, u32 first, u32 count,
                               VPSlot* vertices, u32* indices, u32 base_vertex,
                               const PortVertexInputs* inputs, unsigned stride_slots)
{
    const PortFifoPhase previous = port_fifo_enter(PORT_FIFO_VERTICES);
    PortIndexedVertices cache;
    port_setup_indexed_vertices(&cache, state, inputs);
    cache.stride_slots = stride_slots;
    const u8* local = port_local_index_base(state, count);
    const unsigned width = ((state->index_array_dma >> 4) & 0xf) == 1 ? 2 : 4;
    /* Each RSX index packet carries up to 256 references. Keep its small R32
     * stores together rather than alternating two write-combined streams. */
    u32 packet_indices[256];
    u32* destination = inputs && count <= 256 ? packet_indices : indices;
    u32 written = 0;
    for (u32 k = 0; k < count; ++k) {
        u32 index = local ? port_read_local_index(local, first + k, width) : read_guest_index(state, first + k);
        port_index_vertex(&cache, state, index, vertices, base_vertex, &written, &destination[k]);
    }
    if (destination == packet_indices) memcpy(indices, packet_indices, count * sizeof(*indices));
    port_fifo_leave(previous);
    return written;
}

/* The FIFO recorder owns one unfinished triangle list. Absolute R32 indices
 * can address a previous packet only while both belong to the same VB view. */
#include "renderer/vertices/float3.inc"
#include "renderer/vertices/packed.inc"

typedef struct {
    PortIndexedVertices cache;
    PortFloat3Cache float3;
    PortPackedVertices packed;
    int packed_enabled;
    int float3_attribute;
    rsx_vertex_attrib attributes[16];
    float immediate[16][4];
    const rsx_state* state;
    const u8* memory;
    VPSlot* next_vertices;
    u32 next_first, next_base, frequency_op, local_base;
    u16 input_mask;
    int full_debug, fast_decoder;
} PortVertexPacketStream;
static PortVertexPacketStream port_packet_stream;
static struct {
    u64 packets, continued, float3_refs;
} port_packet_stats;

static int port_continue_vertex_packet(const PortVertexPacketStream* stream, const rsx_state* state,
                                       u32 first, u32 base, const VPSlot* vertices,
                                       const PortVertexInputs* inputs, unsigned stride, u32 local_base)
{
    return stream->state == state && stream->memory == vm_base &&
           stream->next_first == first && stream->next_base == base && stream->next_vertices == vertices &&
           stream->cache.stride_slots == stride && stream->local_base == local_base &&
           stream->full_debug == (inputs == NULL) && stream->input_mask == port_vertex_attribute_mask(inputs) &&
           stream->fast_decoder == port_fast_vertex_expansion && stream->frequency_op == state->frequency_divider_op &&
           !memcmp(stream->attributes, state->vertex_attribs, sizeof(stream->attributes)) &&
           !memcmp(stream->immediate, state->vertex_data4f, sizeof(stream->immediate));
}

#include "renderer/diagnostics/vertex_packets.inc"

static u32 port_index_draw_packet(const rsx_state* state, u32 first, u32 count,
                                  VPSlot* vertices, u32* indices, u32 base,
                                  const PortVertexInputs* inputs, unsigned stride, int continuation)
{
    PortVertexPacketStream* stream = &port_packet_stream;
    ++port_packet_stats.packets;
    if ((!port_use_packet_vertices && !port_sample_packet_vertices) || count > 256 || !count) {
        stream->state = NULL;
        return port_index_vertices(state, first, count, vertices, indices, base, inputs, stride);
    }

    const PortFifoPhase previous = port_fifo_enter(PORT_FIFO_VERTICES);
    const u32 local_base = cellGcmResolveLocated(1, 0);
    PortIndexedVertices* cache = &stream->cache;
    const int carry = continuation && port_continue_vertex_packet(stream, state, first, base, vertices,
                                                                  inputs, stride, local_base);
    if (!carry) {
        port_setup_indexed_vertices(cache, state, inputs);
        cache->stride_slots = stride;
        stream->float3_attribute = port_single_float3_attribute(state, inputs);
        stream->float3.valid = 0;
        stream->packed_enabled = port_plan_packed_vertices(&stream->packed, cache, state);
        stream->state = state;
        stream->memory = vm_base;
        stream->local_base = local_base;
        stream->input_mask = port_vertex_attribute_mask(inputs);
        stream->full_debug = inputs == NULL;
        stream->fast_decoder = port_fast_vertex_expansion;
        stream->frequency_op = state->frequency_divider_op;
        memcpy(stream->attributes, state->vertex_attribs, sizeof(stream->attributes));
        memcpy(stream->immediate, state->vertex_data4f, sizeof(stream->immediate));
    } else {
        /* The shader cache can move in memory without changing the mask. */
        cache->inputs = inputs;
        ++port_packet_stats.continued;
    }
    stream->next_first = first + count;
    stream->next_base = base + count;
    stream->next_vertices = vertices + (size_t)stride * count;

    u32 packet_indices[256];
    const u8* local = port_local_index_base(state, count);
    const unsigned width = ((state->index_array_dma >> 4) & 0xf) == 1 ? 2 : 4;
    u32 written = 0;
    if (port_sample_packet_vertices) {
        written = port_probe_vertex_packet(cache, state, first, count, vertices, packet_indices, base, local, width, carry);
    } else if (stream->packed_enabled) {
        written = port_upload_packed_packet(&stream->packed, cache, state, local_base, local, width,
                                            first, count, vertices, base, packet_indices);
    } else if (stream->float3_attribute >= 0) {
        written = port_upload_float3_packet(&stream->float3, state, (unsigned)stream->float3_attribute,
                                            stride, local_base, local, width, first, count, vertices, base,
                                            packet_indices);
        port_packet_stats.float3_refs += count;
    } else {
        u32 touched = 0;
        for (u32 k = 0; k < count; ++k) {
            u32 index = local ? port_read_local_index(local, first + k, width) : read_guest_index(state, first + k);
            port_index_vertex(cache, state, index, vertices, base, &written, &packet_indices[k]);
            touched |= 1u << (index % PORT_VERTEX_CACHE_SLOTS);
        }
        /* Only entries observed in this packet may carry into its neighbor. */
        cache->valid = touched;
    }
    memcpy(indices, packet_indices, (size_t)count * sizeof(*indices));
    port_fifo_leave(previous);
    return written;
}
