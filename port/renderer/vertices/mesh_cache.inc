/* Persistent GPU static indexed-geometry cache backed by 4 KiB MEM_WRITE_WATCH
 * page tracking and cellGcm IO-map generation counters.
 *
 * Contiguous DRAW_INDEX_ARRAY triangle packets inside one BEGIN/END are
 * coalesced before upload. Static meshes decode each unique vertex once into a
 * shared DEFAULT VRAM slab and validate untouched guest pages before reuse. */

enum {
    PORT_MESH_SLAB_BYTES      = 8u * 1024u * 1024u,
    PORT_MESH_MAX_SLABS       = 16,
    PORT_MESH_STAGING_BYTES   = 16u * 1024u * 1024u,
    PORT_MESH_TABLE_SLOTS     = 16384,
    PORT_MESH_MAX_ENTRIES     = 8192,
    PORT_MESH_MAX_RANGES      = 12,
    PORT_MESH_MAX_COPIES      = 1024,
    PORT_MESH_MAX_INDICES     = 65536,
    PORT_MESH_MAX_INDEX_SPAN  = 65536,
    PORT_MESH_MAX_RANGE_BYTES = 8u * 1024u * 1024u
};

extern u64 port_guest_range_version(u32 ea, size_t bytes);

typedef struct {
    u32 offset;
    u32 stride;
    u8 slot;
    u8 enabled;
    u8 type;
    u8 size;
    float imm[4];
} PortMeshAttrKey;

typedef struct {
    u32 index_offset;
    u32 index_dma;
    u32 first;
    u32 count;
    u32 local_base;
    u16 input_mask;
    u8 stride_slots;
    u8 slot_count;
    PortMeshAttrKey attrs[16];
} PortMeshKey;

typedef struct {
    u32 ea;
    u32 bytes;
    u64 version;
} PortMeshRange;

typedef struct {
    int in_use;
    int slab_idx;
    int hash_next;
    int slab_next;
    u64 hash;
    u64 io_map_gen;
    int has_main;
    u32 range_count;
    PortMeshRange ranges[PORT_MESH_MAX_RANGES];
    PortMeshKey key;
    u64 vb_gpu_va;
    u64 ib_gpu_va;
    u32 vb_bytes;
    u32 ib_bytes;
    u32 unique_verts;
    u8 ib_r16;
    u8 stride_slots;
    u16 stored_attributes;
} PortMeshEntry;

typedef struct {
    ID3D12Resource* res;
    u64 gpu_va;
    D3D12_RESOURCE_STATES state;
    u32 bump;
    u64 last_ticket;
    u64 last_frame;
    int entry_head;
} PortMeshSlab;

typedef struct {
    int slab_idx;
    u32 dst_off;
    u32 src_off;
    u32 bytes;
} PortMeshCopy;

typedef struct {
    int active;
    const rsx_state* state;
    u32 begin_epoch;
    u32 first;
    u32 count;
    u32 index_offset;
    u32 index_dma;
} PortPendingIndexedDraw;

static PortPendingIndexedDraw port_pending_indexed;

static struct {
    int mode; /* -1 uninit, 0 off, 1 on */
    int initialized;
    ID3D12Device* owner_device;
    PortMeshSlab slabs[PORT_MESH_MAX_SLABS];
    int slab_count;
    int current_slab;
    u32 batch_used_slabs;

    ID3D12Resource* staging[PORT_VP_PARITIES];
    u8* staging_mapped[PORT_VP_PARITIES];
    u32 staging_bump[PORT_VP_PARITIES];
    PortMeshCopy copies[PORT_MESH_MAX_COPIES];
    u32 copy_count;

    PortMeshEntry entries[PORT_MESH_MAX_ENTRIES];
    int buckets[PORT_MESH_TABLE_SLOTS];
    int free_head;

    /* Reusable scratch buffers for O(N) unique-vertex deduplication. */
    u32* raw_idx;
    u32* compact_idx;
    u32* unique_guest_idx;
    u32 scratch_cap;
    u32 remap[PORT_MESH_MAX_INDEX_SPAN];
    u32 remap_stamp[PORT_MESH_MAX_INDEX_SPAN];
    u32 stamp;

    /* Bounded runtime diagnostics. */
    u64 hits, misses, ww_invalidations, iomap_invalidations;
    u64 slab_recycles, entry_evictions, fallbacks;
    u64 cached_refs, unique_verts_built;
} s_mesh_cache = { -1 };

static int port_mesh_cache_enabled(void)
{
    if (s_mesh_cache.mode < 0) {
        const char* e = getenv("PORT_MESH_CACHE");
        s_mesh_cache.mode = (!e || !*e || strcmp(e, "0") != 0) ? 1 : 0;
    }
    return s_mesh_cache.mode;
}

static void port_mesh_cache_init_tables(void)
{
    if (s_mesh_cache.initialized) return;
    for (int i = 0; i < PORT_MESH_TABLE_SLOTS; ++i)
        s_mesh_cache.buckets[i] = -1;
    for (int i = 0; i < PORT_MESH_MAX_ENTRIES; ++i) {
        s_mesh_cache.entries[i].in_use = 0;
        s_mesh_cache.entries[i].hash_next = (i + 1 < PORT_MESH_MAX_ENTRIES) ? (i + 1) : -1;
        s_mesh_cache.entries[i].slab_next = -1;
    }
    s_mesh_cache.free_head = 0;
    s_mesh_cache.current_slab = -1;
    s_mesh_cache.initialized = 1;
}

static void port_mesh_cache_unlink_hash(int idx)
{
    PortMeshEntry* e = &s_mesh_cache.entries[idx];
    const u32 b = (u32)(e->hash & (PORT_MESH_TABLE_SLOTS - 1));
    int* cur = &s_mesh_cache.buckets[b];
    while (*cur >= 0) {
        if (*cur == idx) {
            *cur = e->hash_next;
            e->hash_next = -1;
            return;
        }
        cur = &s_mesh_cache.entries[*cur].hash_next;
    }
}

static void port_mesh_cache_unlink_slab(int idx)
{
    PortMeshEntry* e = &s_mesh_cache.entries[idx];
    if (e->slab_idx < 0 || e->slab_idx >= s_mesh_cache.slab_count) return;
    int* cur = &s_mesh_cache.slabs[e->slab_idx].entry_head;
    while (*cur >= 0) {
        if (*cur == idx) {
            *cur = e->slab_next;
            e->slab_next = -1;
            return;
        }
        cur = &s_mesh_cache.entries[*cur].slab_next;
    }
}

static void port_mesh_cache_free_entry(int idx)
{
    PortMeshEntry* e = &s_mesh_cache.entries[idx];
    if (!e->in_use) return;
    port_mesh_cache_unlink_hash(idx);
    port_mesh_cache_unlink_slab(idx);
    e->in_use = 0;
    e->slab_idx = -1;
    e->hash_next = s_mesh_cache.free_head;
    s_mesh_cache.free_head = idx;
}

static void port_mesh_cache_clear_slab_entries(int slab_idx)
{
    PortMeshSlab* slab = &s_mesh_cache.slabs[slab_idx];
    int idx = slab->entry_head;
    slab->entry_head = -1;
    while (idx >= 0) {
        PortMeshEntry* e = &s_mesh_cache.entries[idx];
        int next = e->slab_next;
        e->slab_next = -1;
        port_mesh_cache_unlink_hash(idx);
        e->in_use = 0;
        e->slab_idx = -1;
        e->hash_next = s_mesh_cache.free_head;
        s_mesh_cache.free_head = idx;
        idx = next;
    }
}

static void port_mesh_cache_shutdown(void)
{
    port_pending_indexed.active = 0;
    for (int i = 0; i < s_mesh_cache.slab_count; ++i) {
        port_mesh_cache_clear_slab_entries(i);
        if (s_mesh_cache.slabs[i].res) {
            s_mesh_cache.slabs[i].res->lpVtbl->Release(s_mesh_cache.slabs[i].res);
            s_mesh_cache.slabs[i].res = NULL;
        }
    }
    s_mesh_cache.slab_count = 0;
    s_mesh_cache.current_slab = -1;
    s_mesh_cache.batch_used_slabs = 0;
    s_mesh_cache.copy_count = 0;
    for (unsigned p = 0; p < PORT_VP_PARITIES; ++p) {
        if (s_mesh_cache.staging[p]) {
            if (s_mesh_cache.staging_mapped[p]) {
                s_mesh_cache.staging[p]->lpVtbl->Unmap(s_mesh_cache.staging[p], 0, NULL);
                s_mesh_cache.staging_mapped[p] = NULL;
            }
            s_mesh_cache.staging[p]->lpVtbl->Release(s_mesh_cache.staging[p]);
            s_mesh_cache.staging[p] = NULL;
        }
        s_mesh_cache.staging_bump[p] = 0;
    }
    free(s_mesh_cache.raw_idx);
    free(s_mesh_cache.compact_idx);
    free(s_mesh_cache.unique_guest_idx);
    s_mesh_cache.raw_idx = NULL;
    s_mesh_cache.compact_idx = NULL;
    s_mesh_cache.unique_guest_idx = NULL;
    s_mesh_cache.scratch_cap = 0;
    s_mesh_cache.owner_device = NULL;
    s_mesh_cache.initialized = 0;
}

static int port_mesh_cache_ensure_device(void)
{
    if (!s_d3d.device) return 0;
    if (s_mesh_cache.owner_device && s_mesh_cache.owner_device != s_d3d.device)
        port_mesh_cache_shutdown();
    port_mesh_cache_init_tables();
    s_mesh_cache.owner_device = s_d3d.device;
    return 1;
}

static int port_mesh_cache_ensure_staging(unsigned parity)
{
    parity &= (PORT_VP_PARITIES - 1u);
    if (s_mesh_cache.staging[parity]) return 1;
    ID3D12Resource* buf = port_rt_buffer(PORT_MESH_STAGING_BYTES,
                                         D3D12_HEAP_TYPE_UPLOAD,
                                         D3D12_RESOURCE_STATE_GENERIC_READ, 0);
    if (!buf) return 0;
    void* mapped = NULL;
    D3D12_RANGE nr = {0, 0};
    if (FAILED(buf->lpVtbl->Map(buf, 0, &nr, &mapped)) || !mapped) {
        buf->lpVtbl->Release(buf);
        return 0;
    }
    s_mesh_cache.staging[parity] = buf;
    s_mesh_cache.staging_mapped[parity] = (u8*)mapped;
    s_mesh_cache.staging_bump[parity] = 0;
    return 1;
}

static int port_mesh_cache_ensure_scratch(u32 count)
{
    if (count <= s_mesh_cache.scratch_cap) return 1;
    u32 cap = s_mesh_cache.scratch_cap ? s_mesh_cache.scratch_cap : 4096u;
    while (cap < count) cap *= 2u;
    u32* r = (u32*)realloc(s_mesh_cache.raw_idx, (size_t)cap * sizeof(u32));
    if (!r) return 0;
    s_mesh_cache.raw_idx = r;
    u32* c = (u32*)realloc(s_mesh_cache.compact_idx, (size_t)cap * sizeof(u32));
    if (!c) return 0;
    s_mesh_cache.compact_idx = c;
    u32* u = (u32*)realloc(s_mesh_cache.unique_guest_idx, (size_t)cap * sizeof(u32));
    if (!u) return 0;
    s_mesh_cache.unique_guest_idx = u;
    s_mesh_cache.scratch_cap = cap;
    return 1;
}

static int port_mesh_cache_alloc_slab(u32 bytes, int* out_slab, u32* out_off)
{
    if (bytes > PORT_MESH_SLAB_BYTES) return 0;
    if (s_mesh_cache.current_slab >= 0) {
        PortMeshSlab* cur = &s_mesh_cache.slabs[s_mesh_cache.current_slab];
        if (cur->bump + bytes <= PORT_MESH_SLAB_BYTES) {
            *out_slab = s_mesh_cache.current_slab;
            *out_off = cur->bump;
            cur->bump += bytes;
            return 1;
        }
    }
    /* Reuse any already-allocated slab that still has room (e.g. after entry eviction). */
    for (int i = 0; i < s_mesh_cache.slab_count; ++i) {
        PortMeshSlab* slab = &s_mesh_cache.slabs[i];
        if (slab->bump + bytes <= PORT_MESH_SLAB_BYTES) {
            s_mesh_cache.current_slab = i;
            *out_slab = i;
            *out_off = slab->bump;
            slab->bump += bytes;
            return 1;
        }
    }
    /* Allocate a fresh slab up to the bounded cap. */
    if (s_mesh_cache.slab_count < PORT_MESH_MAX_SLABS) {
        ID3D12Resource* res = port_rt_buffer(PORT_MESH_SLAB_BYTES,
                                             D3D12_HEAP_TYPE_DEFAULT,
                                             D3D12_RESOURCE_STATE_COPY_DEST, 0);
        if (!res) return 0;
        int idx = s_mesh_cache.slab_count++;
        PortMeshSlab* slab = &s_mesh_cache.slabs[idx];
        slab->res = res;
        slab->gpu_va = res->lpVtbl->GetGPUVirtualAddress(res);
        slab->state = D3D12_RESOURCE_STATE_COPY_DEST;
        slab->bump = bytes;
        slab->last_ticket = 0;
        slab->last_frame = s_d3d.frame_count;
        slab->entry_head = -1;
        s_mesh_cache.current_slab = idx;
        *out_slab = idx;
        *out_off = 0;
        return 1;
    }
    /* Recycle the LRU slab that is NOT referenced by the current unsubmitted batch. */
    int victim = -1;
    u64 best_frame = UINT64_MAX;
    for (int i = 0; i < s_mesh_cache.slab_count; ++i) {
        if (s_mesh_cache.batch_used_slabs & (1u << i)) continue;
        if (s_mesh_cache.slabs[i].last_frame < best_frame) {
            best_frame = s_mesh_cache.slabs[i].last_frame;
            victim = i;
        }
    }
    if (victim < 0) return 0;
    PortMeshSlab* slab = &s_mesh_cache.slabs[victim];
    if (slab->last_ticket && s_d3d.fence) {
        port_queue_check(port_wait_queue_ticket(slab->last_ticket, PORT_WAIT_OTHER),
                         "recycle mesh cache slab");
    }
    port_mesh_cache_clear_slab_entries(victim);
    slab->bump = bytes;
    slab->last_ticket = 0;
    slab->last_frame = s_d3d.frame_count;
    s_mesh_cache.current_slab = victim;
    ++s_mesh_cache.slab_recycles;
    *out_slab = victim;
    *out_off = 0;
    return 1;
}

static int port_mesh_cache_alloc_entry_slot(void)
{
    if (s_mesh_cache.free_head >= 0) {
        int idx = s_mesh_cache.free_head;
        s_mesh_cache.free_head = s_mesh_cache.entries[idx].hash_next;
        s_mesh_cache.entries[idx].hash_next = -1;
        return idx;
    }
    /* Entry pool full: recycle the oldest non-batch slab to free many entries at once. */
    int victim = -1;
    u64 best_frame = UINT64_MAX;
    for (int i = 0; i < s_mesh_cache.slab_count; ++i) {
        if ((s_mesh_cache.batch_used_slabs & (1u << i)) || s_mesh_cache.slabs[i].entry_head < 0)
            continue;
        if (s_mesh_cache.slabs[i].last_frame < best_frame) {
            best_frame = s_mesh_cache.slabs[i].last_frame;
            victim = i;
        }
    }
    if (victim >= 0) {
        PortMeshSlab* slab = &s_mesh_cache.slabs[victim];
        if (slab->last_ticket && s_d3d.fence) {
            port_queue_check(port_wait_queue_ticket(slab->last_ticket, PORT_WAIT_OTHER),
                             "evict mesh cache entries");
        }
        port_mesh_cache_clear_slab_entries(victim);
        slab->bump = 0;
        slab->last_ticket = 0;
        ++s_mesh_cache.entry_evictions;
    }
    if (s_mesh_cache.free_head < 0) return -1;
    int idx = s_mesh_cache.free_head;
    s_mesh_cache.free_head = s_mesh_cache.entries[idx].hash_next;
    s_mesh_cache.entries[idx].hash_next = -1;
    return idx;
}

static u64 port_mesh_key_hash(const PortMeshKey* k)
{
    const size_t n = offsetof(PortMeshKey, attrs) + (size_t)k->slot_count * sizeof(PortMeshAttrKey);
    const u8* p = (const u8*)k;
    u64 h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= (u64)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static int port_mesh_key_equal(const PortMeshKey* a, const PortMeshKey* b)
{
    if (a->slot_count != b->slot_count) return 0;
    const size_t n = offsetof(PortMeshKey, attrs) + (size_t)a->slot_count * sizeof(PortMeshAttrKey);
    return memcmp(a, b, n) == 0;
}

static int port_mesh_build_key(PortMeshKey* k, const rsx_state* state,
                               u32 first, u32 count, u32 local_base,
                               const PortVertexInputs* inputs, unsigned stride_slots)
{
    if (!inputs || !inputs->known || inputs->slot_count == 0 || inputs->slot_count > 16)
        return 0;
    memset(k, 0, sizeof(*k));
    k->index_offset = state->index_array_offset;
    k->index_dma = state->index_array_dma & 0xFFu;
    k->first = first;
    k->count = count;
    k->local_base = local_base;
    k->input_mask = inputs->attributes;
    k->stride_slots = (u8)stride_slots;
    k->slot_count = inputs->slot_count;
    for (unsigned i = 0; i < inputs->slot_count; ++i) {
        const unsigned slot = inputs->slots[i];
        const rsx_vertex_attrib* a = &state->vertex_attribs[slot];
        PortMeshAttrKey* ak = &k->attrs[i];
        ak->slot = (u8)slot;
        ak->enabled = a->enabled ? 1 : 0;
        if (a->enabled) {
            if (a->frequency > 1) return 0;
            ak->offset = a->offset;
            ak->stride = a->stride;
            ak->type = (u8)a->type;
            ak->size = (u8)a->size;
            const u32 comps = (a->type == 6) ? 4u : port_vertex_components(a);
            for (u32 c = comps; c < 4u; ++c)
                ak->imm[c] = state->vertex_data4f[slot][c];
        } else {
            memcpy(ak->imm, state->vertex_data4f[slot], sizeof(ak->imm));
        }
    }
    return 1;
}

static int port_mesh_add_page_range(PortMeshRange* ranges, u32* count, u32 ea, u32 bytes)
{
    if (!bytes || (u64)ea + bytes > 0x100000000ull) return 0;
    const u64 p_lo = (u64)ea & ~4095ull;
    const u64 p_hi = ((u64)ea + bytes + 4095ull) & ~4095ull;
    if (p_hi > 0x100000000ull || p_hi <= p_lo) return 0;
    u64 lo = p_lo, hi = p_hi;
    /* Merge any overlapping or adjacent 4 KiB page ranges so interleaved vertex
     * attributes produce a single GetWriteWatch query. */
    u32 out = 0;
    for (u32 i = 0; i < *count; ++i) {
        const u64 r_lo = (u64)ranges[i].ea;
        const u64 r_hi = r_lo + (u64)ranges[i].bytes;
        if (r_hi >= lo && hi >= r_lo) {
            if (r_lo < lo) lo = r_lo;
            if (r_hi > hi) hi = r_hi;
        } else {
            ranges[out++] = ranges[i];
        }
    }
    if (out >= PORT_MESH_MAX_RANGES) return 0;
    ranges[out].ea = (u32)lo;
    ranges[out].bytes = (u32)(hi - lo);
    ranges[out].version = 0;
    *count = out + 1;
    return 1;
}

static int port_mesh_add_located_range(PortMeshRange* ranges, u32* count,
                                       int is_main, u32 local_base,
                                       u32 offset, u64 span_bytes, int* has_main)
{
    if (!span_bytes || span_bytes > PORT_MESH_MAX_RANGE_BYTES) return 0;
    if (!is_main) {
        if ((u64)offset + span_bytes > 0x100000000ull) return 0;
        const u64 ea = (u64)local_base + offset;
        if (ea + span_bytes > 0x100000000ull) return 0;
        return port_mesh_add_page_range(ranges, count, (u32)ea, (u32)span_bytes);
    }
    *has_main = 1;
    if ((u64)offset + span_bytes > 0x100000000ull) return 0;
    u64 cur = offset;
    u64 rem = span_bytes;
    while (rem > 0) {
        const u64 page_rem = 0x100000ull - (cur & 0xFFFFFull);
        const u64 chunk = rem < page_rem ? rem : page_rem;
        const u32 ea = cellGcmResolveLocated(0, (u32)cur);
        if (!port_mesh_add_page_range(ranges, count, ea, (u32)chunk)) return 0;
        cur += chunk;
        rem -= chunk;
    }
    return 1;
}

static PortMeshEntry* port_mesh_cache_lookup(const PortMeshKey* k, u64 hash)
{
    const u32 b = (u32)(hash & (PORT_MESH_TABLE_SLOTS - 1));
    int idx = s_mesh_cache.buckets[b];
    while (idx >= 0) {
        PortMeshEntry* e = &s_mesh_cache.entries[idx];
        const int next = e->hash_next;
        if (e->hash == hash && port_mesh_key_equal(&e->key, k)) {
            if (e->has_main && e->io_map_gen != port_gcm_io_map_generation()) {
                port_mesh_cache_free_entry(idx);
                ++s_mesh_cache.iomap_invalidations;
                return NULL;
            }
            for (u32 r = 0; r < e->range_count; ++r) {
                const u64 v = port_guest_range_version(e->ranges[r].ea, e->ranges[r].bytes);
                if (!v || v != e->ranges[r].version) {
                    port_mesh_cache_free_entry(idx);
                    ++s_mesh_cache.ww_invalidations;
                    return NULL;
                }
            }
            s_mesh_cache.batch_used_slabs |= (1u << e->slab_idx);
            s_mesh_cache.slabs[e->slab_idx].last_frame = s_d3d.frame_count;
            ++s_mesh_cache.hits;
            return e;
        }
        idx = next;
    }
    return NULL;
}

static void port_mesh_decode_unique_vertices(const rsx_state* state,
                                             const PortVertexInputs* inputs,
                                             unsigned stride_slots,
                                             u32 local_base,
                                             const u32* unique_guest_idx,
                                             u32 unique_count,
                                             VPSlot* dst_vb)
{
    /* Fast path 1: single FLOAT3 position stream (depth prepass). */
    const int f3_slot = port_single_float3_attribute(state, inputs);
    if (f3_slot >= 0) {
        const rsx_vertex_attrib* a = &state->vertex_attribs[f3_slot];
        const int is_main = (a->offset >> 31) != 0;
        const u32 off = a->offset & 0x7FFFFFFFu;
        const u32 stride = a->stride;
        const float w = state->vertex_data4f[f3_slot][3];
        for (u32 i = 0; i < unique_count; ++i) {
            const u32 gi = unique_guest_idx[i];
            const u32 addr = off + gi * stride;
            const u32 ea = is_main ? cellGcmResolveLocated(0, addr) : (local_base + addr);
            VPSlot v;
            port_vertex_float3(vm_base + ea, v.v);
            v.v[3] = w;
            dst_vb[(size_t)i * stride_slots + (unsigned)f3_slot] = v;
        }
        return;
    }

    /* Fast path 2: packed multi-attribute streams (013d/01a7/01af/073d). */
    PortIndexedVertices tmp_cache;
    port_setup_indexed_vertices(&tmp_cache, state, inputs);
    PortPackedVertices packed;
    if (port_plan_packed_vertices(&packed, &tmp_cache, state)) {
        u8 current[PORT_PACKED_BYTES];
        for (u32 i = 0; i < unique_count; ++i) {
            const u32 gi = unique_guest_idx[i];
            VPSlot* dst = dst_vb + (size_t)i * stride_slots;
            if (port_read_packed_vertex(&packed, gi, local_base, current)) {
                port_store_packed_vertex(&packed, state, current, dst);
            } else {
                for (unsigned f = 0; f < tmp_cache.field_count; ++f) {
                    const PortVertexField* field = &tmp_cache.fields[f];
                    const unsigned attr = field->attribute;
                    VPSlot v;
                    memcpy(v.v, state->vertex_data4f[attr], sizeof(v.v));
                    port_decode_attrib(&state->vertex_attribs[attr], (int)attr,
                                       field->components, port_vertex_source(state, (int)attr, gi), v.v);
                    dst[attr] = v;
                }
            }
        }
        return;
    }

    /* General path: exact bit-for-bit decode for every RSX format & disabled slot. */
    PortVertexDecoder decs[16];
    u32 comps[16];
    for (unsigned s = 0; s < inputs->slot_count; ++s) {
        const unsigned attr = inputs->slots[s];
        const rsx_vertex_attrib* a = &state->vertex_attribs[attr];
        comps[s] = port_vertex_components(a);
        decs[s] = (a->enabled && port_fast_vertex_expansion)
            ? port_vertex_decoder(a->type, comps[s]) : NULL;
    }
    for (u32 i = 0; i < unique_count; ++i) {
        const u32 gi = unique_guest_idx[i];
        VPSlot* dst = dst_vb + (size_t)i * stride_slots;
        for (unsigned s = 0; s < inputs->slot_count; ++s) {
            const unsigned attr = inputs->slots[s];
            const rsx_vertex_attrib* a = &state->vertex_attribs[attr];
            VPSlot v;
            memcpy(v.v, state->vertex_data4f[attr], sizeof(v.v));
            if (a->enabled) {
                const u8* src = port_vertex_source(state, (int)attr, gi);
                if (decs[s]) decs[s](src, v.v);
                else port_decode_attrib(a, (int)attr, comps[s], src, v.v);
            }
            dst[attr] = v;
        }
    }
}

static PortMeshEntry* port_mesh_cache_build(const PortMeshKey* k, u64 hash,
                                            const rsx_state* state,
                                            const PortVertexInputs* inputs)
{
    const u32 count = k->count;
    const u32 first = k->first;
    const unsigned width = ((k->index_dma >> 4) & 0xFu) == 1u ? 2u : 4u;
    const int idx_main = (k->index_dma & 0xFu) != 0u;
    const u32 local_base = k->local_base;
    const u64 io_map_gen = port_gcm_io_map_generation();

    if (!port_mesh_cache_ensure_scratch(count)) return NULL;

    /* Step A: track IB guest pages and snapshot versions BEFORE reading indices. */
    PortMeshRange ib_ranges[PORT_MESH_MAX_RANGES];
    u32 ib_range_count = 0;
    int has_main = 0;
    const u64 idx_start = (u64)k->index_offset + (u64)first * width;
    if (idx_start > 0xFFFFFFFFull) return NULL;
    if (!port_mesh_add_located_range(ib_ranges, &ib_range_count, idx_main, local_base,
                                     (u32)idx_start, (u64)count * width, &has_main))
        return NULL;
    for (u32 r = 0; r < ib_range_count; ++r) {
        ib_ranges[r].version = port_guest_range_version(ib_ranges[r].ea, ib_ranges[r].bytes);
        if (!ib_ranges[r].version) return NULL;
    }

    /* Step B: read guest indices and deduplicate unique vertices in O(N). */
    const u8* local_ib = (!idx_main && port_use_local_index_base)
        ? (vm_base + local_base + k->index_offset) : NULL;
    u32 min_idx = UINT32_MAX, max_idx = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 idx = local_ib
            ? port_read_local_index(local_ib, first + i, width)
            : read_guest_index(state, first + i);
        s_mesh_cache.raw_idx[i] = idx;
        if (idx < min_idx) min_idx = idx;
        if (idx > max_idx) max_idx = idx;
    }
    if (min_idx > max_idx || (u64)max_idx - (u64)min_idx >= PORT_MESH_MAX_INDEX_SPAN)
        return NULL;

    if (++s_mesh_cache.stamp == 0) {
        memset(s_mesh_cache.remap_stamp, 0, sizeof(s_mesh_cache.remap_stamp));
        s_mesh_cache.stamp = 1;
    }
    const u32 stamp = s_mesh_cache.stamp;
    u32 unique_count = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 gi = s_mesh_cache.raw_idx[i];
        const u32 rel = gi - min_idx;
        if (s_mesh_cache.remap_stamp[rel] != stamp) {
            s_mesh_cache.remap_stamp[rel] = stamp;
            s_mesh_cache.remap[rel] = unique_count;
            s_mesh_cache.unique_guest_idx[unique_count++] = gi;
        }
        s_mesh_cache.compact_idx[i] = s_mesh_cache.remap[rel];
    }

    /* Step C: compute merged IB+VB 4 KiB page ranges and snapshot versions BEFORE vertex decode. */
    PortMeshRange all_ranges[PORT_MESH_MAX_RANGES];
    u32 range_count = ib_range_count;
    memcpy(all_ranges, ib_ranges, ib_range_count * sizeof(PortMeshRange));
    for (unsigned s = 0; s < inputs->slot_count; ++s) {
        const unsigned attr = inputs->slots[s];
        const rsx_vertex_attrib* a = &state->vertex_attribs[attr];
        if (!a->enabled) continue;
        const int is_main = (a->offset >> 31) != 0;
        const u32 base_off = a->offset & 0x7FFFFFFFu;
        const u32 fbytes = port_vertex_input_bytes(a->type, port_vertex_components(a));
        u64 start_off, span_bytes;
        if (a->stride == 0) {
            start_off = base_off;
            span_bytes = fbytes;
        } else {
            start_off = (u64)base_off + (u64)min_idx * a->stride;
            span_bytes = (u64)(max_idx - min_idx) * a->stride + fbytes;
        }
        if (start_off > 0xFFFFFFFFull) return NULL;
        if (!port_mesh_add_located_range(all_ranges, &range_count, is_main, local_base,
                                         (u32)start_off, span_bytes, &has_main))
            return NULL;
    }
    for (u32 r = 0; r < range_count; ++r) {
        all_ranges[r].version = port_guest_range_version(all_ranges[r].ea, all_ranges[r].bytes);
        if (!all_ranges[r].version) return NULL;
    }
    /* Verify IB pages were not modified between Step A and Step C. */
    for (u32 r = 0; r < ib_range_count; ++r) {
        const u64 v = port_guest_range_version(ib_ranges[r].ea, ib_ranges[r].bytes);
        if (!v || v != ib_ranges[r].version) return NULL;
    }

    /* Step D: reserve staging + DEFAULT slab space (rollback-safe on concurrent write). */
    const unsigned parity = (unsigned)(s_d3d.vp_parity & (PORT_VP_PARITIES - 1u));
    if (!port_mesh_cache_ensure_staging(parity)) return NULL;
    if (s_mesh_cache.copy_count >= PORT_MESH_MAX_COPIES) return NULL;

    const u32 vb_bytes = ((unique_count * (u32)k->stride_slots * (u32)sizeof(VPSlot)) + 15u) & ~15u;
    const u8 use_r16 = (unique_count <= 65535u) ? 1 : 0;
    const u32 ib_bytes = (count * (use_r16 ? 2u : 4u) + 3u) & ~3u;
    const u32 total_bytes = (vb_bytes + ib_bytes + 15u) & ~15u;

    const u32 src_off = (s_mesh_cache.staging_bump[parity] + 15u) & ~15u;
    if ((u64)src_off + total_bytes > PORT_MESH_STAGING_BYTES) return NULL;

    int slab_idx = -1;
    u32 dst_off = 0;
    if (!port_mesh_cache_alloc_slab(total_bytes, &slab_idx, &dst_off)) return NULL;

    /* Step E: decode unique vertices and pack compact indices into staging. */
    u8* staging_dst = s_mesh_cache.staging_mapped[parity] + src_off;
    port_mesh_decode_unique_vertices(state, inputs, k->stride_slots, local_base,
                                     s_mesh_cache.unique_guest_idx, unique_count,
                                     (VPSlot*)staging_dst);
    u8* ib_dst = staging_dst + vb_bytes;
    if (use_r16) {
        u16* dst16 = (u16*)ib_dst;
        for (u32 i = 0; i < count; ++i) dst16[i] = (u16)s_mesh_cache.compact_idx[i];
    } else {
        memcpy(ib_dst, s_mesh_cache.compact_idx, (size_t)count * sizeof(u32));
    }

    /* Step F: seqlock post-verification -- abort cache insert on any concurrent write/remap. */
    int clean = !(has_main && port_gcm_io_map_generation() != io_map_gen);
    for (u32 r = 0; clean && r < range_count; ++r) {
        const u64 v_after = port_guest_range_version(all_ranges[r].ea, all_ranges[r].bytes);
        if (!v_after || v_after != all_ranges[r].version) clean = 0;
    }
    if (!clean) {
        /* Roll back bump reservation inside slab if still at tail. */
        if (s_mesh_cache.slabs[slab_idx].bump == dst_off + total_bytes)
            s_mesh_cache.slabs[slab_idx].bump = dst_off;
        return NULL;
    }

    int slot = port_mesh_cache_alloc_entry_slot();
    if (slot < 0) {
        if (s_mesh_cache.slabs[slab_idx].bump == dst_off + total_bytes)
            s_mesh_cache.slabs[slab_idx].bump = dst_off;
        return NULL;
    }

    /* Step G: commit staging bump, queue CopyBufferRegion, link hash + slab entry. */
    s_mesh_cache.staging_bump[parity] = src_off + total_bytes;
    PortMeshCopy* cp = &s_mesh_cache.copies[s_mesh_cache.copy_count++];
    cp->slab_idx = slab_idx;
    cp->dst_off = dst_off;
    cp->src_off = src_off;
    cp->bytes = total_bytes;

    s_mesh_cache.batch_used_slabs |= (1u << slab_idx);
    s_mesh_cache.slabs[slab_idx].last_frame = s_d3d.frame_count;

    PortMeshEntry* e = &s_mesh_cache.entries[slot];
    e->in_use = 1;
    e->slab_idx = slab_idx;
    e->hash = hash;
    e->io_map_gen = io_map_gen;
    e->has_main = has_main;
    e->range_count = range_count;
    memcpy(e->ranges, all_ranges, range_count * sizeof(PortMeshRange));
    e->key = *k;
    e->vb_gpu_va = s_mesh_cache.slabs[slab_idx].gpu_va + dst_off;
    e->ib_gpu_va = e->vb_gpu_va + vb_bytes;
    e->vb_bytes = vb_bytes;
    e->ib_bytes = ib_bytes;
    e->unique_verts = unique_count;
    e->ib_r16 = use_r16;
    e->stride_slots = k->stride_slots;
    e->stored_attributes = inputs->attributes;

    const u32 b = (u32)(hash & (PORT_MESH_TABLE_SLOTS - 1));
    e->hash_next = s_mesh_cache.buckets[b];
    s_mesh_cache.buckets[b] = slot;
    e->slab_next = s_mesh_cache.slabs[slab_idx].entry_head;
    s_mesh_cache.slabs[slab_idx].entry_head = slot;

    ++s_mesh_cache.misses;
    s_mesh_cache.unique_verts_built += unique_count;
    return e;
}

static void port_mesh_cache_flush_copies(ID3D12GraphicsCommandList* list)
{
    if (!s_mesh_cache.copy_count) return;
    const unsigned parity = (unsigned)(s_d3d.vp_parity & (PORT_VP_PARITIES - 1u));
    ID3D12Resource* src = s_mesh_cache.staging[parity];
    if (!src) {
        s_mesh_cache.copy_count = 0;
        return;
    }

    u32 touched_mask = 0;
    for (u32 i = 0; i < s_mesh_cache.copy_count; ++i)
        touched_mask |= (1u << s_mesh_cache.copies[i].slab_idx);

    D3D12_RESOURCE_BARRIER barriers[PORT_MESH_MAX_SLABS];
    UINT n_barriers = 0;
    for (int s = 0; s < s_mesh_cache.slab_count; ++s) {
        if (!(touched_mask & (1u << s))) continue;
        PortMeshSlab* slab = &s_mesh_cache.slabs[s];
        if (slab->state != D3D12_RESOURCE_STATE_COPY_DEST) {
            D3D12_RESOURCE_BARRIER* b = &barriers[n_barriers++];
            memset(b, 0, sizeof(*b));
            b->Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b->Transition.pResource = slab->res;
            b->Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b->Transition.StateBefore = slab->state;
            b->Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            slab->state = D3D12_RESOURCE_STATE_COPY_DEST;
        }
    }
    if (n_barriers)
        list->lpVtbl->ResourceBarrier(list, n_barriers, barriers);

    for (u32 i = 0; i < s_mesh_cache.copy_count; ++i) {
        const PortMeshCopy* cp = &s_mesh_cache.copies[i];
        list->lpVtbl->CopyBufferRegion(list, s_mesh_cache.slabs[cp->slab_idx].res,
                                       cp->dst_off, src, cp->src_off, cp->bytes);
    }

    n_barriers = 0;
    for (int s = 0; s < s_mesh_cache.slab_count; ++s) {
        if (!(touched_mask & (1u << s))) continue;
        PortMeshSlab* slab = &s_mesh_cache.slabs[s];
        D3D12_RESOURCE_BARRIER* b = &barriers[n_barriers++];
        memset(b, 0, sizeof(*b));
        b->Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b->Transition.pResource = slab->res;
        b->Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b->Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b->Transition.StateAfter = D3D12_RESOURCE_STATE_GENERIC_READ;
        slab->state = D3D12_RESOURCE_STATE_GENERIC_READ;
    }
    if (n_barriers)
        list->lpVtbl->ResourceBarrier(list, n_barriers, barriers);

    s_mesh_cache.copy_count = 0;
}

static void port_mesh_cache_stamp_used(u64 ticket)
{
    u32 mask = s_mesh_cache.batch_used_slabs;
    for (int s = 0; mask && s < s_mesh_cache.slab_count; ++s) {
        if (mask & (1u << s)) {
            s_mesh_cache.slabs[s].last_ticket = ticket;
            mask &= ~(1u << s);
        }
    }
    s_mesh_cache.batch_used_slabs = 0;
}

static void port_mesh_cache_begin_parity(u32 parity)
{
    s_mesh_cache.staging_bump[parity & (PORT_VP_PARITIES - 1u)] = 0;
}

static void port_mesh_cache_emit_stats(void)
{
    if (!port_mesh_cache_enabled()) return;
    fprintf(stderr, "[mesh-cache] hits=%llu misses=%llu ww_inv=%llu io_inv=%llu fallbacks=%llu "
                    "recycles=%llu evicts=%llu slabs=%d refs=%llu built_verts=%llu\n",
            (unsigned long long)s_mesh_cache.hits,
            (unsigned long long)s_mesh_cache.misses,
            (unsigned long long)s_mesh_cache.ww_invalidations,
            (unsigned long long)s_mesh_cache.iomap_invalidations,
            (unsigned long long)s_mesh_cache.fallbacks,
            (unsigned long long)s_mesh_cache.slab_recycles,
            (unsigned long long)s_mesh_cache.entry_evictions,
            s_mesh_cache.slab_count,
            (unsigned long long)s_mesh_cache.cached_refs,
            (unsigned long long)s_mesh_cache.unique_verts_built);
    s_mesh_cache.hits = 0;
    s_mesh_cache.misses = 0;
    s_mesh_cache.ww_invalidations = 0;
    s_mesh_cache.iomap_invalidations = 0;
    s_mesh_cache.fallbacks = 0;
    s_mesh_cache.slab_recycles = 0;
    s_mesh_cache.entry_evictions = 0;
    s_mesh_cache.cached_refs = 0;
    s_mesh_cache.unique_verts_built = 0;
}

static int port_try_draw_indexed_cached(const rsx_state* state, u32 first, u32 count,
                                        int* out_cached_vs, PortMeshEntry** out_entry)
{
    /* Skip tiny quads/sprites (< 6 triangles): dynamic UI/particle rings cost
     * almost nothing to stream via vp_vb and would otherwise pollute cache entries. */
    if (!port_mesh_cache_enabled() || !state || !vm_base || !s_d3d.vp_ready ||
        port_needs_full_vertex_inputs() || port_needs_expanded_debug_vertices() ||
        port_verify_index_references || port_verify_attribute_references ||
        count < 18 || (count % 3) != 0 || count > PORT_MESH_MAX_INDICES ||
        s_d3d.draw_count >= MAX_DRAWS)
        return 0;
    if (!port_mesh_cache_ensure_device()) return 0;

    const int cached_vs = vp_lookup_vs(state, 1);
    if (cached_vs < 0) return 0;
    const PortVertexInputs* inputs = port_record_input_union(cached_vs, 0);
    if (!inputs || !inputs->known || !port_use_vertex_attributes) return 0;

    const double tv = perf_on() ? perf_now() : 0.0;
    const PortFifoPhase prev_phase = port_fifo_enter(PORT_FIFO_VERTICES);
    const u32 local_base = cellGcmResolveLocated(1, 0);
    const unsigned stride_slots = port_vertex_stride_slots(inputs);
    PortMeshKey key;
    PortMeshEntry* entry = NULL;
    if (port_mesh_build_key(&key, state, first, count, local_base, inputs, stride_slots)) {
        const u64 hash = port_mesh_key_hash(&key);
        entry = port_mesh_cache_lookup(&key, hash);
        if (!entry)
            entry = port_mesh_cache_build(&key, hash, state, inputs);
    }
    port_fifo_leave(prev_phase);

    if (!entry) {
        ++s_mesh_cache.fallbacks;
        return 0;
    }

    s_req_verts += count;
    s_req_draws++;
    s_mesh_cache.cached_refs += count;
    if (perf_on()) {
        const double elapsed = perf_now() - tv;
        s_perf_vtx += elapsed;
        if ((state->index_array_dma & 0xFu) == 0u) {
            s_perf_local_indices += count;
            s_perf_local_vertex_seconds += elapsed;
        } else {
            s_perf_main_vertex_seconds += elapsed;
        }
        s_perf_nverts += count;
        s_perf_indexed += count;
        s_perf_vertex_reuses += count;
    }
    *out_cached_vs = cached_vs;
    *out_entry = entry;
    return 1;
}
