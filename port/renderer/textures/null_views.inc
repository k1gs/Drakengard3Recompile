/* Draw windows have one writer, srv_write_ex, and retire with the submitting
 * fence. Remember only standard null views. Real resources keep their existing
 * lifetime and every request for one still writes a fresh descriptor. */
static void port_reset_draw_null_views(ID3D12DescriptorHeap* heap)
{
    s_d3d.draw_null_heap = heap;
    memset(s_d3d.draw_null_views, 0, sizeof(s_d3d.draw_null_views));
}

static int port_reuse_draw_null_view(u32 slot, ID3D12Resource* resource, DXGI_FORMAT format,
                                     UINT mapping, int cube)
{
    if (slot < DRAW_SRV_BASE || slot >= SRV_HEAP_SIZE ||
        !s_d3d.draw_null_heap || s_d3d.draw_null_heap != s_d3d.srv_heap)
        return 0;

    u8* previous = &s_d3d.draw_null_views[slot - DRAW_SRV_BASE];
    if (resource || format != DXGI_FORMAT_R8G8B8A8_UNORM ||
        mapping != D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING) {
        *previous = 0;
        return 0;
    }

    /* The descriptor writer fixes every other field, including one mip. */
    const u8 dimension = cube ? D3D12_SRV_DIMENSION_TEXTURECUBE : D3D12_SRV_DIMENSION_TEXTURE2D;
    ++port_null_srv_requests;
    if (port_reuse_null_srvs && *previous == dimension) {
        ++port_null_srv_reused;
        return 1;
    }
    *previous = dimension;
    return 0;
}
