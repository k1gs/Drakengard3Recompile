/* The existing upload has one vertex reservation per logical reference. Keep
 * its offsets and FIFO batch boundaries. Within each reservation we pack the
 * actual vertex snapshots at the front and write one index per reference to
 * a separate, equally long stream. Both regions retire with the same fence. */
enum { PORT_VP_VERTEX_BYTES = 16 * 4 * sizeof(float), PORT_VP_PARITIES = 2 };
static u64 port_mixed_identity_indices;

static u64 port_vp_index_offset(unsigned parity)
{
    return (u64)MAX_VERTICES * (PORT_VP_PARITIES * PORT_VP_VERTEX_BYTES + parity * sizeof(u32));
}

static u32* port_vp_indices(unsigned parity)
{
    return (u32*)((u8*)s_d3d.vp_vb_mapped + port_vp_index_offset(parity));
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
    draw->vb_byte_offset = byte_offset;
    draw->vertex_count = count;
    draw->first_index = byte_offset / PORT_VP_VERTEX_BYTES;
    draw->index_count = indexed ? count : 0;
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
