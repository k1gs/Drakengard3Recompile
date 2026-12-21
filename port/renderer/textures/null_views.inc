/* Draw windows have one writer (srv_write_known / srv_write_ex) and retire
 * with the submitting fence. Null views memoize standard RGBA8 defaults; real
 * views memoize ONLY when the caller supplies a monotonic 64-bit resource UID
 * that is never reused after Release (eliminating ABA pointer reuse). */
static u64 s_port_srv_uid_seq;
static u64 port_real_srv_requests, port_real_srv_reused;

static inline u64 port_next_srv_uid(void)
{
    return ++s_port_srv_uid_seq;
}

static void port_reset_draw_null_views(ID3D12DescriptorHeap* heap)
{
    s_d3d.draw_null_heap = heap;
    memset(s_d3d.draw_null_views, 0, sizeof(s_d3d.draw_null_views));
    memset(s_d3d.draw_real_views, 0, sizeof(s_d3d.draw_real_views));
}

static int port_reuse_draw_null_view(u32 slot, ID3D12Resource* resource, DXGI_FORMAT format,
                                     UINT mapping, int cube)
{
    if (slot < DRAW_SRV_BASE || slot >= SRV_HEAP_SIZE ||
        !s_d3d.draw_null_heap || s_d3d.draw_null_heap != s_d3d.srv_heap)
        return 0;

    const u32 idx = slot - DRAW_SRV_BASE;
    u8* previous = &s_d3d.draw_null_views[idx];
    if (resource || format != DXGI_FORMAT_R8G8B8A8_UNORM ||
        mapping != D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING) {
        *previous = 0;
        s_d3d.draw_real_views[idx].uid = 0;
        return 0;
    }

    s_d3d.draw_real_views[idx].uid = 0;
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

static void srv_write_ex(u32 heap_slot, ID3D12Resource* res, DXGI_FORMAT fmt, UINT mapping, int cube);

static void srv_write_known(u32 heap_slot, ID3D12Resource* res, u64 srv_uid, UINT known_mips,
                            DXGI_FORMAT fmt, UINT mapping, int cube)
{
    if (!res) {
        srv_write_ex(heap_slot, NULL, fmt, mapping, cube);
        return;
    }
    const int cacheable = srv_uid && heap_slot >= DRAW_SRV_BASE && heap_slot < SRV_HEAP_SIZE &&
                          s_d3d.draw_null_heap && s_d3d.draw_null_heap == s_d3d.srv_heap;
    if (cacheable) {
        const u32 idx = heap_slot - DRAW_SRV_BASE;
        s_d3d.draw_null_views[idx] = 0;
        ++port_real_srv_requests;
        if (port_reuse_null_srvs &&
            s_d3d.draw_real_views[idx].uid == srv_uid &&
            s_d3d.draw_real_views[idx].format == (u32)fmt &&
            s_d3d.draw_real_views[idx].mapping == mapping &&
            s_d3d.draw_real_views[idx].levels == (u16)known_mips &&
            s_d3d.draw_real_views[idx].cube == (u8)(cube ? 1 : 0)) {
            ++port_real_srv_reused;
            return;
        }
        s_d3d.draw_real_views[idx].uid = srv_uid;
        s_d3d.draw_real_views[idx].format = (u32)fmt;
        s_d3d.draw_real_views[idx].mapping = mapping;
        s_d3d.draw_real_views[idx].levels = (u16)known_mips;
        s_d3d.draw_real_views[idx].cube = (u8)(cube ? 1 : 0);
    } else if (heap_slot >= DRAW_SRV_BASE && heap_slot < SRV_HEAP_SIZE &&
               s_d3d.draw_null_heap && s_d3d.draw_null_heap == s_d3d.srv_heap) {
        const u32 idx = heap_slot - DRAW_SRV_BASE;
        s_d3d.draw_null_views[idx] = 0;
        s_d3d.draw_real_views[idx].uid = 0;
    }
    UINT levels = known_mips;
    if (!levels) {
        D3D12_RESOURCE_DESC resource_desc = {0};
        res->lpVtbl->GetDesc(res, &resource_desc);
        levels = resource_desc.MipLevels;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.Format = fmt;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = mapping;
    sv.Texture2D.MipLevels = levels;
    if (cube) {
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        sv.TextureCube.MipLevels = levels;
        sv.TextureCube.MostDetailedMip = 0;
        sv.TextureCube.ResourceMinLODClamp = 0.0f;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    s_d3d.srv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &h);
    h.ptr += (u64)heap_slot * s_d3d.srv_inc;
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, res, &sv, h);
}
