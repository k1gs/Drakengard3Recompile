/* A single live float3 needs twelve guest bytes and one immediate lane.
 * Keep those bytes with the uploaded index for this draw. The GPU retains
 * each old vertex when the guest changes the same index between references. */
typedef struct {
    u32 index, uploaded;
    u32 xyz[3];
} PortFloat3Entry;

typedef struct {
    PortFloat3Entry entries[PORT_VERTEX_CACHE_SLOTS];
    u32 valid;
} PortFloat3Cache;

static int port_single_float3_attribute(const rsx_state* state, const PortVertexInputs* inputs)
{
    if (!port_fast_vertex_expansion || !inputs || !inputs->known || inputs->slot_count != 1)
        return -1;
    const unsigned slot = inputs->slots[0];
    const rsx_vertex_attrib* attr = &state->vertex_attribs[slot];
    return attr->enabled && attr->type == 2 && attr->size == 3 && attr->frequency <= 1
        ? (int)slot : -1;
}

static u32 port_upload_float3_packet(PortFloat3Cache* cache, const rsx_state* state,
                                     unsigned slot, unsigned stride_slots, u32 local_base,
                                     const u8* local_indices, unsigned index_width,
                                     u32 first, u32 count, VPSlot* vertices, u32 base, u32* indices)
{
    const rsx_vertex_attrib* attr = &state->vertex_attribs[slot];
    const int main_memory = (attr->offset >> 31) != 0;
    const u32 offset = attr->offset & 0x7fffffffu;
    const u32 stride = attr->stride;
    const float w = state->vertex_data4f[slot][3];
    u32 valid = cache->valid, touched = 0, written = 0;

    for (u32 k = 0; k < count; ++k) {
        const u32 index = local_indices ? port_read_local_index(local_indices, first + k, index_width)
                                        : read_guest_index(state, first + k);
        const u32 address = offset + index * stride;
        const u32 ea = main_memory ? cellGcmResolveLocated(0, address) : local_base + address;
        u32 xyz[3];
        memcpy(xyz, vm_base + ea, sizeof(xyz));

        const unsigned bucket = index % PORT_VERTEX_CACHE_SLOTS;
        PortFloat3Entry* entry = &cache->entries[bucket];
        const u32 bit = 1u << bucket;
        if (!(valid & bit) || entry->index != index || memcmp(entry->xyz, xyz, sizeof(xyz))) {
            VPSlot vertex;
            port_vertex_float3((const u8*)xyz, vertex.v);
            vertex.v[3] = w;
            vertices[(size_t)written * stride_slots + slot] = vertex;
            memcpy(entry->xyz, xyz, sizeof(xyz));
            entry->index = index;
            entry->uploaded = base + written;
            ++written;
            valid |= bit;
        }
        indices[k] = entry->uploaded;
        touched |= bit;
    }
    cache->valid = touched;
    return written;
}
