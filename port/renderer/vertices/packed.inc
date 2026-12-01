/* Compare the live source record once and write a changed vertex directly to
 * its upload slot. Only complete shader inputs with these formats use this
 * path. Partial float and half arrays still take their missing lanes from the
 * immediate registers. */
enum { PORT_PACKED_FIELDS = 8, PORT_PACKED_BYTES = 40 };

typedef struct {
    unsigned slot, offset;
} PortPackedField;

typedef struct {
    u32 index, uploaded;
    u8 source[PORT_PACKED_BYTES];
} PortPackedEntry;

typedef struct {
    u32 address, stride;
    unsigned bytes, offset;
    int main_memory;
} PortPackedSpan;

typedef struct {
    PortPackedSpan spans[PORT_PACKED_FIELDS];
    unsigned span_count;
    PortPackedField position;
    PortPackedField halves[4], normalized[2], unsigned_bytes[3];
    unsigned half_count, normalized_count, unsigned_count;
    PortPackedEntry entries[PORT_VERTEX_CACHE_SLOTS];
    u32 valid;
} PortPackedVertices;

static int port_plan_packed_vertices(PortPackedVertices* plan, const PortIndexedVertices* cache,
                                     const rsx_state* state)
{
    const PortVertexInputs* inputs = cache->inputs;
    if (!port_fast_vertex_expansion || !inputs || !inputs->known ||
        inputs->slot_count != cache->field_count || cache->field_count > PORT_PACKED_FIELDS ||
        cache->source_bytes > PORT_PACKED_BYTES) return 0;
    unsigned order[PORT_PACKED_FIELDS];
    for (unsigned i = 0; i < cache->field_count; ++i) {
        const rsx_vertex_attrib* attr = &state->vertex_attribs[cache->fields[i].attribute];
        if (attr->frequency > 1) return 0;
        unsigned pos = i;
        while (pos && state->vertex_attribs[cache->fields[order[pos - 1]].attribute].offset > attr->offset) {
            order[pos] = order[pos - 1];
            --pos;
        }
        order[pos] = i;
    }
    int has_position = 0;
    unsigned used = 0;
    plan->half_count = plan->normalized_count = plan->unsigned_count = 0;
    plan->span_count = 0;
    plan->valid = 0;
    PortPackedSpan* span = NULL;
    for (unsigned i = 0; i < cache->field_count; ++i) {
        const PortVertexField* field = &cache->fields[order[i]];
        const rsx_vertex_attrib* attr = &state->vertex_attribs[field->attribute];
        const u32 offset = attr->offset & 0x7fffffffu;
        int main_memory = attr->offset >> 31;
        if (!span || span->main_memory != main_memory || span->stride != attr->stride ||
            offset - span->address > span->bytes || (offset - span->address) % 4) {
            span = &plan->spans[plan->span_count++];
            *span = (PortPackedSpan){ offset, attr->stride, 0, used, main_memory };
        }
        unsigned relative = offset - span->address;
        if (relative + field->bytes > span->bytes) span->bytes = relative + field->bytes;
        used = span->offset + span->bytes;
        if (used > PORT_PACKED_BYTES) return 0;
        const PortPackedField packed = { field->attribute, span->offset + relative };
        if (field->decode == port_vertex_float3) {
            if (has_position) return 0;
            has_position = 1;
            plan->position = packed;
        } else if (field->decode == port_vertex_half2 && plan->half_count < 4) {
            plan->halves[plan->half_count++] = packed;
        } else if (field->decode == port_vertex_unorm8x4 && plan->normalized_count < 2) {
            plan->normalized[plan->normalized_count++] = packed;
        } else if (field->decode == port_vertex_uint8x4 && plan->unsigned_count < 3) {
            plan->unsigned_bytes[plan->unsigned_count++] = packed;
        } else {
            return 0;
        }
    }
    return has_position && plan->half_count && plan->normalized_count && plan->unsigned_count;
}

/* Every source load stays within the union of the active guest fields.
 * Page boundaries in MAIN and 32-bit address wrap require separate field
 * resolution. The caller handles that rare vertex through the ordinary fetch. */
static int port_read_packed_vertex(const PortPackedVertices* plan, u32 index, u32 local_base, u8* bytes)
{
    for (unsigned i = 0; i < plan->span_count; ++i) {
        const PortPackedSpan* span = &plan->spans[i];
        const u32 offset = span->address + index * span->stride;
        u32 ea;
        if (span->main_memory) {
            if (span->bytes > 0x100000u - (offset & 0xfffffu)) return 0;
            ea = cellGcmResolveLocated(0, offset);
        } else ea = local_base + offset;
        if (ea > UINT32_MAX - (span->bytes - 1)) return 0;
        const u8* src = vm_base + ea;
        u8* dst = bytes + span->offset;
        switch (span->bytes) {
        case 4:  memcpy(dst, src, 4); break;
        case 8:  memcpy(dst, src, 8); break;
        case 12: memcpy(dst, src, 12); break;
        case 16: memcpy(dst, src, 16); break;
        case 20: memcpy(dst, src, 20); break;
        case 24: memcpy(dst, src, 24); break;
        case 28: memcpy(dst, src, 28); break;
        case 32: memcpy(dst, src, 32); break;
        case 36: memcpy(dst, src, 36); break;
        case 40: memcpy(dst, src, 40); break;
        default: return 0;
        }
    }
    return 1;
}

static void port_store_packed_vertex(const PortPackedVertices* plan, const rsx_state* state,
                                     const u8* source, VPSlot* destination)
{
    const PortPackedField pos = plan->position;
    VPSlot decoded;
    port_vertex_float3(source + pos.offset, decoded.v);
    decoded.v[3] = state->vertex_data4f[pos.slot][3];
    destination[pos.slot] = decoded;
    for (unsigned i = 0; i < plan->half_count; ++i) {
        const PortPackedField field = plan->halves[i];
        port_vertex_half2(source + field.offset, decoded.v);
        memcpy(decoded.v + 2, state->vertex_data4f[field.slot] + 2, 2 * sizeof(float));
        destination[field.slot] = decoded;
    }
    for (unsigned i = 0; i < plan->unsigned_count; ++i) {
        const PortPackedField field = plan->unsigned_bytes[i];
        port_vertex_uint8x4(source + field.offset, destination[field.slot].v);
    }
    for (unsigned i = 0; i < plan->normalized_count; ++i) {
        const PortPackedField field = plan->normalized[i];
        port_vertex_unorm8x4(source + field.offset, destination[field.slot].v);
    }
}

static u32 port_upload_packed_packet(PortPackedVertices* plan, const PortIndexedVertices* cache,
                                     const rsx_state* state, u32 local_base, const u8* local, unsigned width,
                                     u32 first, u32 count, VPSlot* vertices, u32 base, u32* indices)
{
    u32 valid = plan->valid, touched = 0, written = 0;
    u8 current[PORT_PACKED_BYTES] = {0};
    for (u32 k = 0; k < count; ++k) {
        const u32 index = local ? port_read_local_index(local, first + k, width) : read_guest_index(state, first + k);
        const unsigned bucket = index % PORT_VERTEX_CACHE_SLOTS;
        const u32 bit = 1u << bucket;
        PortPackedEntry* entry = &plan->entries[bucket];
        if (!port_read_packed_vertex(plan, index, local_base, current)) {
            VPSlot* dst = vertices + (size_t)written * cache->stride_slots;
            for (unsigned i = 0; i < cache->field_count; ++i) {
                const PortVertexField* field = &cache->fields[i];
                unsigned attr = field->attribute;
                VPSlot value;
                memcpy(value.v, state->vertex_data4f[attr], sizeof(value));
                port_decode_attrib(&state->vertex_attribs[attr], attr, field->components,
                                   port_vertex_source(state, attr, index), value.v);
                dst[attr] = value;
            }
            indices[k] = base + written++;
            valid &= ~bit;
            continue;
        }
        if (!(valid & bit) || entry->index != index || memcmp(entry->source, current, sizeof(current))) {
            memcpy(entry->source, current, sizeof(current));
            port_store_packed_vertex(plan, state, current, vertices + (size_t)written * cache->stride_slots);
            entry->index = index;
            entry->uploaded = base + written++;
            valid |= bit;
        }
        indices[k] = entry->uploaded;
        touched |= bit;
    }
    plan->valid = valid & touched;
    return written;
}
