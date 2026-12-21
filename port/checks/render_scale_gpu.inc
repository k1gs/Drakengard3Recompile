/* Hardware/WARP D3D12 contract for internal resolution scaling (1.0x/1.5x/2.0x/3.0x):
 * verifies scaled RT dimensions, guest-byte import/publish readback, scaled viewport/scissor
 * rasterization, scaled feedback_copy snapshots, and scaled depth/stencil alias views. */
int port_check_render_scale_gpu(void)
{
    if (s_d3d.device || s_d3d.off_rt_count || port_depth_count) return 2;
    extern uint8_t* vm_base;
    if (!vm_base) return 2;

    ID3D12Device* device = NULL;
    IDXGIFactory4* factory = NULL;
    IDXGIAdapter* warp = NULL;
    ID3D12CommandQueue* queue = NULL;
    ID3D12CommandAllocator* allocator = NULL;
    ID3D12GraphicsCommandList* list = NULL;
    ID3D12Fence* fence = NULL;
    HANDLE event = NULL;
    HRESULT hr = S_OK;
    int software = 0, ok = 0;
    unsigned scales_passed = 0;
    const char* fail_step = "init";
    const u32 saved_num = port_render_scale().num;
    const u32 saved_den = port_render_scale().den;

#define RS_TRY(call) do { hr = (call); if (FAILED(hr)) { fail_step = #call; goto cleanup; } } while (0)
    hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**)&device);
    if (FAILED(hr)) {
        software = 1;
        RS_TRY(CreateDXGIFactory1(&IID_IDXGIFactory4, (void**)&factory));
        RS_TRY(factory->lpVtbl->EnumWarpAdapter(factory, &IID_IDXGIAdapter, (void**)&warp));
        RS_TRY(D3D12CreateDevice((IUnknown*)warp, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**)&device));
    }
    D3D12_COMMAND_QUEUE_DESC qd = {0};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    RS_TRY(device->lpVtbl->CreateCommandQueue(device, &qd, &IID_ID3D12CommandQueue, (void**)&queue));
    RS_TRY(device->lpVtbl->CreateCommandAllocator(device, qd.Type, &IID_ID3D12CommandAllocator, (void**)&allocator));
    RS_TRY(device->lpVtbl->CreateCommandList(device, 0, qd.Type, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void**)&list));
    RS_TRY(device->lpVtbl->CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&fence));
    event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!event) goto cleanup;

    s_d3d.device = device;
    s_d3d.cmd_queue = queue;
    s_d3d.cmd_allocators[0] = allocator;
    s_d3d.cmd_list = list;
    s_d3d.fence = fence;
    s_d3d.fence_event = event;
    s_d3d.frame_index = 0;
    s_d3d.fence_values[0] = 0;

    static const u32 test_scales[4][2] = {{3, 2}, {2, 1}, {3, 1}, {1, 1}};
    const u32 guest_w = 16, guest_h = 16, guest_pitch = 64;
    const u32 color_ea = port_color_address(0xFEED0000u, 0x10000u);
    const u32 depth_off = 0x40000u;

    /* Prepare deterministic 16x16 guest ARGB8 pattern in RSX local memory. */
    u8 expected_guest[16 * 64];
    for (u32 y = 0; y < guest_h; ++y) {
        for (u32 x = 0; x < guest_w; ++x) {
            u8* p = expected_guest + y * guest_pitch + x * 4u;
            p[0] = 0xFFu;
            p[1] = (u8)(x * 15u);
            p[2] = (u8)(y * 15u);
            p[3] = (u8)((x ^ y) * 15u);
        }
    }

    u64 fence_val = 0;
    for (unsigned si = 0; si < 4; ++si) {
        const u32 num = test_scales[si][0], den = test_scales[si][1];
        port_set_render_scale_for_test(num, den);
        const u32 expect_pw = (guest_w * num + den / 2u) / den;
        const u32 expect_ph = (guest_h * num + den / 2u) / den;
        s_d3d.width = (1280u * num + den / 2u) / den;
        s_d3d.height = (720u * num + den / 2u) / den;

        if (port_guest_display_w() != 1280u || port_guest_display_h() != 720u) { fail_step = "guest_display"; goto cleanup; }

        memcpy(vm_base + color_ea, expected_guest, sizeof(expected_guest));
        int slot = off_rt_get(0x10000u, color_ea, guest_pitch, guest_w, guest_h, 0x108u);
        if (slot < 0) { fail_step = "off_rt_get"; goto cleanup; }
        OffRT* rt = &s_d3d.off_rt[slot];
        D3D12_RESOURCE_DESC rdesc = {0};
        rt->res->lpVtbl->GetDesc(rt->res, &rdesc);
        if (rt->w != guest_w || rt->h != guest_h ||
            rt->phys_w != expect_pw || rt->phys_h != expect_ph ||
            rdesc.Width != expect_pw || rdesc.Height != expect_ph ||
            rt->backing_size != sizeof(expected_guest)) {
            fail_step = "rt_desc";
            goto cleanup;
        }

        /* 1. Submit import and verify bit-exact guest readback via port_renderer_read_color. */
        port_rt_mark_dirty(slot);
        RS_TRY(list->lpVtbl->Close(list));
        ID3D12CommandList* lists1[] = {(ID3D12CommandList*)list};
        queue->lpVtbl->ExecuteCommandLists(queue, 1, lists1);
        { u64 done = fence->lpVtbl->GetCompletedValue(fence); if (done != UINT64_MAX && done > fence_val) fence_val = done; }
        ++fence_val;
        RS_TRY(queue->lpVtbl->Signal(queue, fence, fence_val));
        s_d3d.fence_values[0] = fence_val;
        RS_TRY(fence->lpVtbl->SetEventOnCompletion(fence, fence_val, event));
        if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0) { fail_step = "wait1"; goto cleanup; }

        u8* readback_guest = port_renderer_read_color(color_ea, (u32)sizeof(expected_guest));
        if (!readback_guest) { fail_step = "read_color_null"; goto cleanup; }
        int roundtrip_ok = (memcmp(readback_guest, expected_guest, sizeof(expected_guest)) == 0);
        free(readback_guest);
        if (!roundtrip_ok) { fail_step = "roundtrip_mismatch"; goto cleanup; }

        /* 2. Reset list: test scaled clear + scaled scissor + scaled feedback_copy + scaled depth. */
        RS_TRY(allocator->lpVtbl->Reset(allocator));
        RS_TRY(list->lpVtbl->Reset(list, allocator, NULL));
        port_rt_buffers_decay();
        port_feedback_begin_batch();

        off_rt_transition(slot, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12DrawRecord clr = {0};
        clr.is_clear = 1;
        clr.clear_flags = 0xF0u;
        clr.cc[0] = 0.0f; clr.cc[1] = 0.0f; clr.cc[2] = 0.0f; clr.cc[3] = 1.0f;
        clr.sc_x = 0; clr.sc_y = 0; clr.sc_w = 0xFFFFFFFFu; clr.sc_h = 0xFFFFFFFFu;
        port_clear_color_view(&clr, off_rt_rtv(slot), guest_w, guest_h, DXGI_FORMAT_R8G8B8A8_UNORM);

        /* Scissored masked clear (exercises scaled viewport + scaled scissor rasterization). */
        clr.clear_flags = 0x70u; /* RGB mask -> forces port_masked_clear triangle */
        clr.cc[0] = 0.0f; clr.cc[1] = 1.0f; clr.cc[2] = 0.0f; clr.cc[3] = 1.0f;
        clr.sc_x = 2; clr.sc_y = 4; clr.sc_w = 6; clr.sc_h = 4;
        port_clear_color_view(&clr, off_rt_rtv(slot), guest_w, guest_h, DXGI_FORMAT_R8G8B8A8_UNORM);
        D3D12_RECT expect_sc = port_draw_scissor_scaled(&clr, guest_w, guest_h, expect_pw, expect_ph);

        ID3D12Resource* snap = port_feedback_copy(slot);
        if (!snap) goto cleanup;
        D3D12_RESOURCE_DESC sdesc = {0};
        snap->lpVtbl->GetDesc(snap, &sdesc);
        if (sdesc.Width != expect_pw || sdesc.Height != expect_ph) goto cleanup;

        /* Copy feedback snapshot to readback buffer to verify every scaled pixel. */
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT sfp = {0};
        UINT64 sbytes = 0;
        device->lpVtbl->GetCopyableFootprints(device, &sdesc, 0, 1, 0, &sfp, NULL, NULL, &sbytes);
        ID3D12Resource* rb = port_rt_buffer(sbytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, 0);
        D3D12_RESOURCE_STATES snap_st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        port_rt_buffer_state(snap, &snap_st, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION src_loc = {0}, dst_loc = {0};
        src_loc.pResource = snap; src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst_loc.pResource = rb; dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst_loc.PlacedFootprint = sfp;
        list->lpVtbl->CopyTextureRegion(list, &dst_loc, 0, 0, 0, &src_loc, NULL);
        port_rt_buffer_state(snap, &snap_st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        /* 3. Scaled depth surface + packed/float depth alias views. */
        rsx_state dst_st = {0};
        dst_st.surface_format = (1u << 8) | (2u << 5);
        dst_st.surface_clip_w = guest_w; dst_st.surface_clip_h = guest_h;
        dst_st.surface_zeta_pitch = guest_pitch; dst_st.surface_zeta_offset = depth_off;
        D3D12DrawRecord dclr = {0};
        dclr.is_clear = 1; dclr.clear_flags = 3; dclr.clear_depth = 0.5f; dclr.clear_stencil = 0x5Au;
        dclr.clear_stencil_mask = 0xFFu;
        dclr.sc_x = 0; dclr.sc_y = 0; dclr.sc_w = 0xFFFFFFFFu; dclr.sc_h = 0xFFFFFFFFu;
        dclr.rt_fmt = dst_st.surface_format;
        port_snapshot_depth(&dclr, &dst_st);
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = port_depth_view(&dclr);
        if (!dsv.ptr || !port_depth_count) goto cleanup;
        PortDepthSurface* dsurf = &port_depth_surfaces[port_depth_count - 1];
        D3D12_RESOURCE_DESC ddesc = {0};
        dsurf->resource->lpVtbl->GetDesc(dsurf->resource, &ddesc);
        if (ddesc.Width != expect_pw || ddesc.Height != expect_ph) { rb->lpVtbl->Release(rb); goto cleanup; }
        port_clear_depth_view(&dclr, dsv);
        port_depth_note_write(&dclr);
        ID3D12Resource* dv_packed = port_sample_depth_view(dsurf, 0, 1, 1, 0, 0, guest_w, guest_h);
        ID3D12Resource* dv_float = port_sample_depth_view(dsurf, 1, 0, 0, 0, 0, guest_w, guest_h);
        if (!dv_packed || !dv_float) { rb->lpVtbl->Release(rb); goto cleanup; }
        D3D12_RESOURCE_DESC pdesc = {0}, fdesc = {0};
        dv_packed->lpVtbl->GetDesc(dv_packed, &pdesc);
        dv_float->lpVtbl->GetDesc(dv_float, &fdesc);
        if (pdesc.Width != expect_pw || pdesc.Height != expect_ph ||
            fdesc.Width != expect_pw || fdesc.Height != expect_ph) {
            rb->lpVtbl->Release(rb);
            goto cleanup;
        }

        RS_TRY(list->lpVtbl->Close(list));
        ID3D12CommandList* lists2[] = {(ID3D12CommandList*)list};
        queue->lpVtbl->ExecuteCommandLists(queue, 1, lists2);
        { u64 done = fence->lpVtbl->GetCompletedValue(fence); if (done != UINT64_MAX && done > fence_val) fence_val = done; }
        ++fence_val;
        RS_TRY(queue->lpVtbl->Signal(queue, fence, fence_val));
        s_d3d.fence_values[0] = fence_val;
        RS_TRY(fence->lpVtbl->SetEventOnCompletion(fence, fence_val, event));
        if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0) { fail_step = "wait2"; rb->lpVtbl->Release(rb); goto cleanup; }

        const u8* mapped = NULL;
        D3D12_RANGE rr = {0, (SIZE_T)sbytes}, wr = {0, 0};
        RS_TRY(rb->lpVtbl->Map(rb, 0, &rr, (void**)&mapped));
        int pixels_ok = 1;
        for (u32 y = 0; y < expect_ph; ++y) {
            for (u32 x = 0; x < expect_pw; ++x) {
                const u8* px = mapped + sfp.Offset + y * sfp.Footprint.RowPitch + x * 4u;
                int inside = ((LONG)x >= expect_sc.left && (LONG)x < expect_sc.right &&
                              (LONG)y >= expect_sc.top && (LONG)y < expect_sc.bottom);
                if (px[0] != 0 || px[1] != (inside ? 255 : 0) || px[2] != 0 || px[3] != 255)
                    pixels_ok = 0;
            }
        }
        rb->lpVtbl->Unmap(rb, 0, &wr);
        rb->lpVtbl->Release(rb);
        if (!pixels_ok) { fail_step = "pixels_mismatch"; goto cleanup; }

        /* Clean per-scale surfaces before next scale iteration. */
        port_feedback_release();
        port_release_depth_surfaces();
        port_rt_storage_release();
        port_release_retired_rts();
        RS_TRY(allocator->lpVtbl->Reset(allocator));
        RS_TRY(list->lpVtbl->Reset(list, allocator, NULL));
        ++scales_passed;
    }
    ok = (scales_passed == 4);

cleanup:
    port_set_render_scale_for_test(saved_num, saved_den);
    port_release_clear_pipelines();
    port_feedback_release();
    port_release_depth_surfaces();
    port_rt_storage_release();
    port_release_retired_rts();
    s_d3d.device = NULL;
    s_d3d.cmd_queue = NULL;
    s_d3d.cmd_allocators[0] = NULL;
    s_d3d.cmd_list = NULL;
    s_d3d.fence = NULL;
    s_d3d.fence_event = NULL;
    s_d3d.width = 0;
    s_d3d.height = 0;
    if (event) CloseHandle(event);
    if (fence) fence->lpVtbl->Release(fence);
    if (list) list->lpVtbl->Release(list);
    if (allocator) allocator->lpVtbl->Release(allocator);
    if (queue) queue->lpVtbl->Release(queue);
    if (device) device->lpVtbl->Release(device);
    if (warp) warp->lpVtbl->Release(warp);
    if (factory) factory->lpVtbl->Release(factory);
    fprintf(stderr, "[compat-check] render scale GPU device=%s scales=%u/4 (1.5x/2x/3x/1x) %s step=%s hr=%08lX\n",
            software ? "WARP" : "hardware", scales_passed, ok ? "PASS" : "FAIL", ok ? "ok" : fail_step, (unsigned long)hr);
    return ok ? 0 : 1;
#undef RS_TRY
}
