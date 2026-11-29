/* Focused GPU contract for the screen-texture gate.  The fixture exercises
 * the production core with a real render target and reads the persistent
 * screen-copy resource back through the same D3D12 queue. */
int port_check_screen_copy_gpu(void)
{
    if (s_d3d.device || s_screen_copy)
        return 2;
    ID3D12Device *device = NULL;
    IDXGIFactory4 *factory = NULL;
    IDXGIAdapter *warp = NULL;
    ID3D12CommandQueue *queue = NULL;
    ID3D12CommandAllocator *allocator = NULL;
    ID3D12GraphicsCommandList *list = NULL;
    ID3D12Fence *fence = NULL;
    ID3D12DescriptorHeap *rtv_heap = NULL;
    ID3D12Resource *scan = NULL;
    ID3D12Resource *readback = NULL;
    HANDLE event = NULL;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = {0};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {0};
    UINT rows = 0;
    UINT64 bytes = 0;
    HRESULT hr = S_OK;
    int ok = 0, software = 0;
    ID3D12Resource *saved_readback = s_d3d.readback_buf;
    u32 saved_readback_pitch = s_d3d.readback_pitch;
    u32 saved_width = s_d3d.width, saved_height = s_d3d.height;
    int saved_dump_pending = s_sc_dump_pending;
    ID3D12Resource *saved_target = s_d3d.render_targets[0];
#define SCREEN_COPY_GPU_TRY(call) do { hr = (call); if (FAILED(hr)) goto cleanup; } while (0)

    hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device,
                           (void **)&device);
    if (FAILED(hr)) {
        software = 1;
        SCREEN_COPY_GPU_TRY(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory));
        SCREEN_COPY_GPU_TRY(factory->lpVtbl->EnumWarpAdapter(factory, &IID_IDXGIAdapter,
                                                              (void **)&warp));
        SCREEN_COPY_GPU_TRY(D3D12CreateDevice((IUnknown *)warp, D3D_FEATURE_LEVEL_11_0,
                                              &IID_ID3D12Device, (void **)&device));
    }
    s_d3d.device = device;
    D3D12_COMMAND_QUEUE_DESC qd = {0};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateCommandQueue(
        device, &qd, &IID_ID3D12CommandQueue, (void **)&queue));
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateCommandAllocator(
        device, qd.Type, &IID_ID3D12CommandAllocator, (void **)&allocator));
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateCommandList(
        device, 0, qd.Type, allocator, NULL, &IID_ID3D12GraphicsCommandList,
        (void **)&list));
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateFence(
        device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
    event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!event)
        goto cleanup;

    D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 1;
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateDescriptorHeap(
        device, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtv_heap));
    rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtv_heap, &rtv);

    D3D12_RESOURCE_DESC td = {0};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = 2;
    td.Height = 2;
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv = {0};
    cv.Format = td.Format;
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateCommittedResource(
        device, &(D3D12_HEAP_PROPERTIES){D3D12_HEAP_TYPE_DEFAULT}, D3D12_HEAP_FLAG_NONE,
        &td, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, &IID_ID3D12Resource,
        (void **)&scan));
    device->lpVtbl->CreateRenderTargetView(device, scan, NULL, rtv);
    device->lpVtbl->GetCopyableFootprints(device, &td, 0, 1, 0, &fp, &rows, NULL, &bytes);

    D3D12_RESOURCE_DESC bd = {0};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = fp.Footprint.RowPitch * 2u;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    SCREEN_COPY_GPU_TRY(device->lpVtbl->CreateCommittedResource(
        device, &(D3D12_HEAP_PROPERTIES){D3D12_HEAP_TYPE_READBACK}, D3D12_HEAP_FLAG_NONE,
        &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource,
        (void **)&readback));

    s_d3d.cmd_list = list;
    s_d3d.render_targets[0] = scan;
    s_d3d.width = 2;
    s_d3d.height = 2;
    s_d3d.readback_buf = readback;
    s_d3d.readback_pitch = fp.Footprint.RowPitch;
    s_sc_dump_pending = 0;
    /* Default must not allocate or write a screen snapshot. */
    port_screen_copy_capture(0, 0, 0);
    int default_no_copy = s_screen_copy == NULL;

    const float first[4] = {1, 0, 0, 1};
    const float second[4] = {0, 1, 0, 1};
    list->lpVtbl->ClearRenderTargetView(list, rtv, first, 0, NULL);
    port_screen_copy_capture(0, 1, 1);
    ID3D12Resource *snapshot = s_screen_copy;
    int legacy_copy = snapshot != NULL;
    int red_dump_queued = s_sc_dump_pending != 0;

    if (!snapshot)
        goto cleanup;

    /* Submit the red source and read the production dump before changing the
     * RT. This is an independent content check, not a pointer/lifetime check. */
    SCREEN_COPY_GPU_TRY(list->lpVtbl->Close(list));
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)list};
    queue->lpVtbl->ExecuteCommandLists(queue, 1, lists);
    SCREEN_COPY_GPU_TRY(queue->lpVtbl->Signal(queue, fence, 1));
    SCREEN_COPY_GPU_TRY(fence->lpVtbl->SetEventOnCompletion(fence, 1, event));
    if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0)
        goto cleanup;
    unsigned char *data = NULL;
    D3D12_RANGE range = {0, (SIZE_T)bd.Width};
    SCREEN_COPY_GPU_TRY(readback->lpVtbl->Map(readback, 0, &range, (void **)&data));
    int red_pixels = 1;
    for (unsigned y = 0; y < 2; y++)
        for (unsigned x = 0; x < 2; x++) {
            const unsigned char *p = data + y * fp.Footprint.RowPitch + x * 4;
            if (p[0] != 255 || p[1] != 0 || p[2] != 0 || p[3] != 255)
                red_pixels = 0;
        }
    D3D12_RANGE written = {0, 0};
    readback->lpVtbl->Unmap(readback, 0, &written);

    SCREEN_COPY_GPU_TRY(allocator->lpVtbl->Reset(allocator));
    SCREEN_COPY_GPU_TRY(list->lpVtbl->Reset(list, allocator, NULL));
    s_d3d.cmd_list = list;
    s_sc_dump_pending = 0;
    list->lpVtbl->ClearRenderTargetView(list, rtv, second, 0, NULL);
    port_screen_copy_capture(0, 0, 0);
    int default_preserves = s_screen_copy == snapshot;
    port_screen_copy_capture(0, 0, 1);
    int dump_copy = s_screen_copy == snapshot;
    int green_dump_queued = s_sc_dump_pending != 0;
    SCREEN_COPY_GPU_TRY(list->lpVtbl->Close(list));
    queue->lpVtbl->ExecuteCommandLists(queue, 1, lists);
    SCREEN_COPY_GPU_TRY(queue->lpVtbl->Signal(queue, fence, 2));
    SCREEN_COPY_GPU_TRY(fence->lpVtbl->SetEventOnCompletion(fence, 2, event));
    if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0)
        goto cleanup;
    data = NULL;
    SCREEN_COPY_GPU_TRY(readback->lpVtbl->Map(readback, 0, &range, (void **)&data));
    int green_pixels = 1;
    for (unsigned y = 0; y < 2; y++)
        for (unsigned x = 0; x < 2; x++) {
            const unsigned char *p = data + y * fp.Footprint.RowPitch + x * 4;
            if (p[0] != 0 || p[1] != 255 || p[2] != 0 || p[3] != 255)
                green_pixels = 0;
        }
    readback->lpVtbl->Unmap(readback, 0, &written);
    ok = default_no_copy && legacy_copy && red_dump_queued && red_pixels &&
         default_preserves && dump_copy && green_dump_queued && green_pixels;
    fprintf(stderr, "[compat-check] screen-copy GPU device=%s default-no-copy=%d "
                    "legacy-copy=%d red-queued=%d red-pixels=%d default-preserves=%d "
                    "dump-copy=%d green-queued=%d green-pixels=%d %s\n",
            software ? "WARP" : "hardware", default_no_copy, legacy_copy,
            red_dump_queued, red_pixels, default_preserves, dump_copy,
            green_dump_queued, green_pixels, ok ? "PASS" : "FAIL");
cleanup:
    if (s_d3d.render_targets[0] == scan)
        s_d3d.render_targets[0] = NULL;
    s_d3d.cmd_list = NULL;
    s_d3d.render_targets[0] = saved_target;
    s_d3d.readback_buf = saved_readback;
    s_d3d.readback_pitch = saved_readback_pitch;
    s_d3d.width = saved_width;
    s_d3d.height = saved_height;
    s_sc_dump_pending = saved_dump_pending;
    s_d3d.device = NULL;
    if (s_screen_copy) {
        s_screen_copy->lpVtbl->Release(s_screen_copy);
        s_screen_copy = NULL;
    }
    if (FAILED(hr))
        fprintf(stderr, "[compat-check] screen-copy GPU HRESULT=%08lX FAIL\n",
                (unsigned long)hr);
    if (readback) readback->lpVtbl->Release(readback);
    if (scan) scan->lpVtbl->Release(scan);
    if (rtv_heap) rtv_heap->lpVtbl->Release(rtv_heap);
    if (event) CloseHandle(event);
    if (list) list->lpVtbl->Release(list);
    if (allocator) allocator->lpVtbl->Release(allocator);
    if (queue) queue->lpVtbl->Release(queue);
    if (fence) fence->lpVtbl->Release(fence);
    if (device) device->lpVtbl->Release(device);
    if (warp) warp->lpVtbl->Release(warp);
    if (factory) factory->lpVtbl->Release(factory);
    return ok ? 0 : 1;
#undef SCREEN_COPY_GPU_TRY
}
