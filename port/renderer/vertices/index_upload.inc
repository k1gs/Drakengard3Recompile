/* The existing upload has one vertex reservation per logical reference. Keep
 * its offsets and FIFO batch boundaries. Within each reservation we pack the
 * actual vertex snapshots at the front and write one index per reference to
 * a separate, equally long stream. Both regions retire with the same fence. */
enum { PORT_VP_VERTEX_BYTES = 16 * 4 * sizeof(float), PORT_VP_PARITIES = 4 };
static u64 port_mixed_identity_indices;

typedef struct {
    const PortVertexInputs* required;
    const PortVertexInputs* stored;
    u32 snapshots;
    u32 draw_start;
    unsigned stride_slots;
    int continuation;
} PortVertexUpload;

static struct {
    u64 snapshots, required_bytes, written_bytes, lane_bytes, unknown;
    u64 submitted, submitted_slots, submitted_lanes, submitted_unknown, primary;
} port_vertex_usage;

static const PortVertexInputs* port_record_input_union(int slot, int primary_only)
{
    /* While the primary PSO is still being built a later draw may establish it. */
    if (!s_d3d.vp_ready || !s_d3d.vp_vs_blob) return NULL;
    if (slot < 0 || slot >= s_d3d.vp_vs_n || !s_d3d.vp_vs[slot].vs)
        return primary_only ? &s_d3d.primary_inputs : NULL;
    VPVSEntry* entry = &s_d3d.vp_vs[slot];
    if (entry->input_generation != s_d3d.vp_gen) {
        entry->upload_inputs = port_union_vertex_inputs(&entry->inputs, &s_d3d.primary_inputs);
        entry->input_generation = s_d3d.vp_gen;
    }
    return &entry->upload_inputs;
}

static int port_needs_full_vertex_inputs(void)
{
    static int full = -1;
    if (full < 0)
        full = getenv("RSX_CAP") || getenv("RSX_CAP_DIR") || getenv("IDX_DBG") ||
               getenv("VTX_POS") || getenv("VTX_DUMP") || getenv("PORT_INDEX_UPLOAD_VERIFY_TRIGGER");
    return full;
}

static void port_count_vertex_upload(const PortVertexUpload* upload)
{
    u64 n = upload->snapshots;
    const PortVertexInputs* inputs = upload->required;
    port_vertex_usage.snapshots += n;
    port_vertex_usage.required_bytes += n * (inputs && inputs->known ? inputs->slot_count * 16 : 256);
    port_vertex_usage.lane_bytes += n * (inputs && inputs->known ? inputs->lane_count * 4 : 256);
    port_vertex_usage.written_bytes += n * (upload->stored ? upload->stored->slot_count * 16 : 256);
    if (!inputs || !inputs->known) port_vertex_usage.unknown += n;
}

static void port_record_uploaded_inputs(D3D12DrawRecord* draw, const PortVertexUpload* upload)
{
    draw->uploaded_snapshots += upload->snapshots;
    draw->stored_attributes &= port_vertex_attribute_mask(upload->stored);
}

static void port_check_submitted_inputs(const D3D12DrawRecord* draw, int guest_pipeline, int profile)
{
    if (!draw->uploaded_snapshots) return;
    int primary = !guest_pipeline || draw->vs_idx < 0 || draw->vs_idx >= s_d3d.vp_vs_n ||
                  !s_d3d.vp_vs[draw->vs_idx].vs;
    const PortVertexInputs* actual = primary ? &s_d3d.primary_inputs : &s_d3d.vp_vs[draw->vs_idx].inputs;
    if (port_vertex_attribute_mask(actual) & ~draw->stored_attributes) {
        fprintf(stderr, "[vertex-inputs] missing input vs=%08X supplied=%04X required=%04X\n",
                draw->vs_hash, draw->stored_attributes, port_vertex_attribute_mask(actual));
        abort();
    }
    if (profile) {
        u64 n = draw->uploaded_snapshots;
        port_vertex_usage.submitted += n;
        port_vertex_usage.submitted_slots += n * (actual->known ? actual->slot_count * 16 : 256);
        port_vertex_usage.submitted_lanes += n * (actual->known ? actual->lane_count * 4 : 256);
        if (!actual->known) port_vertex_usage.submitted_unknown += n;
        if (primary) port_vertex_usage.primary += n;
    }
}

static void port_emit_vertex_input_usage(void)
{
    fprintf(stderr, "[vertex-attributes] snapshots=%llu full_bytes=%llu required_bytes=%llu "
                    "written_bytes=%llu lanes_bytes=%llu unknown=%llu\n",
            port_vertex_usage.snapshots, port_vertex_usage.snapshots * 256, port_vertex_usage.required_bytes,
            port_vertex_usage.written_bytes, port_vertex_usage.lane_bytes, port_vertex_usage.unknown);
    fprintf(stderr, "[vertex-inputs-submitted] snapshots=%llu slot_bytes=%llu lane_bytes=%llu unknown=%llu primary=%llu\n",
            port_vertex_usage.submitted, port_vertex_usage.submitted_slots, port_vertex_usage.submitted_lanes,
            port_vertex_usage.submitted_unknown, port_vertex_usage.primary);
    memset(&port_vertex_usage, 0, sizeof(port_vertex_usage));
}

static u64 port_vp_index_offset(unsigned parity)
{
    return (u64)MAX_VERTICES * (PORT_VP_PARITIES * PORT_VP_VERTEX_BYTES + parity * sizeof(u32));
}

static u32* port_vp_indices(unsigned parity)
{
    return (u32*)((u8*)s_d3d.vp_vb_mapped + port_vp_index_offset(parity));
}

/* Keep the draw reservation and its absolute R32 indices in the original
 * logical space. Only the physical spacing inside that draw changes. */
static VPSlot* port_packet_vertices(u32 draw_start, u32 packet_start, unsigned stride_slots)
{
    VPSlot* parity = (VPSlot*)s_d3d.vp_vb_mapped + (size_t)s_d3d.vp_parity * MAX_VERTICES * 16;
    return parity + (size_t)draw_start * 16 + (size_t)(packet_start - draw_start) * stride_slots;
}

static D3D12_VERTEX_BUFFER_VIEW port_draw_vertex_view(const D3D12_VERTEX_BUFFER_VIEW* full,
                                                      const D3D12DrawRecord* draw)
{
    D3D12_VERTEX_BUFFER_VIEW view = *full;
    view.StrideInBytes = draw->stride_slots * sizeof(VPSlot);
    UINT offset = draw->first_index * (full->StrideInBytes - view.StrideInBytes);
    view.BufferLocation += offset;
    view.SizeInBytes -= offset;
    return view;
}

static void port_bind_vp_indices(ID3D12GraphicsCommandList* list)
{
    D3D12_INDEX_BUFFER_VIEW view;
    view.BufferLocation = s_d3d.vp_vb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_vb)
                        + port_vp_index_offset(s_d3d.vp_parity);
    view.SizeInBytes = MAX_VERTICES * sizeof(u32);
    view.Format = DXGI_FORMAT_R32_UINT;
    list->lpVtbl->IASetIndexBuffer(list, &view);
}

static void port_issue_geometry(ID3D12GraphicsCommandList* list, const D3D12DrawRecord* draw,
                                u32 start_vertex)
{
    if (draw->index_count)
        list->lpVtbl->DrawIndexedInstanced(list, draw->index_count, 1, draw->first_index, 0, 0);
    else
        list->lpVtbl->DrawInstanced(list, draw->vertex_count, 1, start_vertex, 0);
}

static void port_record_geometry(D3D12DrawRecord* draw, u32 byte_offset, u32 count, int indexed)
{
    draw->uploaded_snapshots = 0;
    draw->stored_attributes = UINT16_MAX;
    draw->stride_slots = 16;
    draw->last_packet_indexed = indexed;
    draw->vb_byte_offset = byte_offset;
    draw->vertex_count = count;
    draw->first_index = byte_offset / PORT_VP_VERTEX_BYTES;
    draw->index_count = indexed ? count : 0;
    draw->cached_vb_va = 0;
    draw->cached_ib_va = 0;
    draw->cached_vb_bytes = 0;
    draw->cached_ib_bytes = 0;
    draw->cached_ib_r16 = 0;
}

static void port_write_identity_indices(u32 first, u32 count)
{
    u32* destination = port_vp_indices(s_d3d.vp_parity) + first;
    for (u32 i = 0; i < count; ++i) destination[i] = first + i;
    port_mixed_identity_indices += count;
}

/* DRAW_ARRAYS and DRAW_INDEX_ARRAY may contribute to the same BEGIN/END.
 * Preserve partial triangles across that transition with identity indices
 * for the portion that already has one physical vertex per reference. */
static void port_append_geometry(D3D12DrawRecord* draw, u32 count, int indexed)
{
    if (draw->index_count || indexed) {
        if (!draw->index_count) port_write_identity_indices(draw->first_index, draw->vertex_count);
        if (!indexed) port_write_identity_indices(draw->first_index + draw->vertex_count, count);
        draw->index_count = draw->vertex_count + count;
    }
    draw->vertex_count += count;
    draw->last_packet_indexed = indexed;
}

/* Existing position-editing probes operate directly on each expanded vertex. */
static int port_needs_expanded_debug_vertices(void)
{
    static int needed = -1;
    if (needed < 0)
        needed = getenv("RSX_DBG_VTX") || getenv("RSX_DBG_TRACK") || getenv("VP_TESTTRI");
    return needed;
}

/* Keep the raw .vb capture format in logical primitive order. This diagnostic
 * runs after the upload's fence and uses the parity belonging to the capture. */
static void port_dump_vp_vertices(FILE* file, const D3D12DrawRecord* draw, unsigned parity)
{
    const u8* base = (const u8*)s_d3d.vp_vb_mapped + (u64)parity * MAX_VERTICES * PORT_VP_VERTEX_BYTES;
    if (!draw->index_count) {
        fwrite(base + draw->vb_byte_offset, PORT_VP_VERTEX_BYTES, draw->vertex_count, file);
        return;
    }
    const u32* indices = port_vp_indices(parity) + draw->first_index;
    for (u32 i = 0; i < draw->index_count; ++i)
        fwrite(base + (size_t)indices[i] * PORT_VP_VERTEX_BYTES, PORT_VP_VERTEX_BYTES, 1, file);
}
