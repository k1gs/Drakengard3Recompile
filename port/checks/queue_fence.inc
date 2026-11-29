/* Hold the real renderer queue behind a CPU-released fence. An early or
 * stale completion would make either the fence check or the second copy fail. */
int port_check_queue_fence_gpu(void)
{
    if (s_d3d.initialized || s_d3d.device) return 2;
    ID3D12CommandAllocator* allocator = NULL;
    ID3D12GraphicsCommandList* list = NULL;
    ID3D12Fence* gate = NULL;
    D3D12_COMMAND_QUEUE_DESC queue_desc = {0};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    port_rt_require(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device,
                                      (void**)&s_d3d.device));
    ID3D12Device* device = s_d3d.device;
    port_rt_require(device->lpVtbl->CreateCommandQueue(device, &queue_desc,
                    &IID_ID3D12CommandQueue, (void**)&s_d3d.cmd_queue));
    port_rt_require(device->lpVtbl->CreateCommandAllocator(device, queue_desc.Type,
                    &IID_ID3D12CommandAllocator, (void**)&allocator));
    port_rt_require(device->lpVtbl->CreateCommandList(device, 0, queue_desc.Type, allocator, NULL,
                    &IID_ID3D12GraphicsCommandList, (void**)&list));
    port_rt_require(device->lpVtbl->CreateFence(device, 0, D3D12_FENCE_FLAG_NONE,
                    &IID_ID3D12Fence, (void**)&s_d3d.fence));
    port_rt_require(device->lpVtbl->CreateFence(device, 0, D3D12_FENCE_FLAG_NONE,
                    &IID_ID3D12Fence, (void**)&gate));
    s_d3d.fence_event = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (!s_d3d.fence_event) abort();
    const u32 values[] = {0x11223344u, 0x55667788u};
    ID3D12Resource* upload = port_rt_buffer(sizeof(values), D3D12_HEAP_TYPE_UPLOAD,
                                             D3D12_RESOURCE_STATE_GENERIC_READ, 0);
    ID3D12Resource* readback = port_rt_buffer(sizeof(values), D3D12_HEAP_TYPE_READBACK,
                                               D3D12_RESOURCE_STATE_COPY_DEST, 0);
    D3D12_RANGE empty = {0, 0}, used = {0, sizeof(values)};
    void* data = NULL;
    port_rt_require(upload->lpVtbl->Map(upload, 0, &empty, &data));
    memcpy(data, values, sizeof(values));
    upload->lpVtbl->Unmap(upload, 0, &used);

    int passed = 1;
    u64 tickets[2] = {0};
    ID3D12CommandList* lists[] = {(ID3D12CommandList*)list};
    for (unsigned i = 0; i < 2; ++i) {
        s_d3d.frame_index = i;
        if (i) {
            port_rt_require(allocator->lpVtbl->Reset(allocator));
            port_rt_require(list->lpVtbl->Reset(list, allocator, NULL));
        }
        list->lpVtbl->CopyBufferRegion(list, readback, i * 4, upload, i * 4, 4);
        port_rt_require(list->lpVtbl->Close(list));
        port_rt_require(s_d3d.cmd_queue->lpVtbl->Wait(s_d3d.cmd_queue, gate, i + 1));
        port_execute_render_list(lists);
        tickets[i] = port_queue_cover_tail();
        passed &= port_queue_cover_tail() == tickets[i];
        passed &= s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < tickets[i];
        port_rt_require(gate->lpVtbl->Signal(gate, i + 1));
        wait_for_gpu();
        passed &= s_d3d.fence_values[i] == tickets[i];
    }
    port_rt_require(readback->lpVtbl->Map(readback, 0, &used, &data));
    passed &= memcmp(data, values, sizeof(values)) == 0;
    readback->lpVtbl->Unmap(readback, 0, &empty);
    passed &= tickets[1] > tickets[0] && s_d3d.fence_values[0] == tickets[0];
    passed &= port_queue_stats.signals == 2 && port_queue_stats.reused == 4;
    port_reuse_queue_ticket = 0;
    wait_for_gpu();
    passed &= s_d3d.queue_ticket > tickets[1] && port_queue_stats.signals == 3;
    port_reuse_queue_ticket = 1;

    fprintf(stderr, "[compat-check] queue fence copies=2 tickets=%llu,%llu signals=%u reused=%u %s\n",
            (unsigned long long)tickets[0], (unsigned long long)tickets[1],
            port_queue_stats.signals, port_queue_stats.reused, passed ? "PASS" : "FAIL");
    readback->lpVtbl->Release(readback);
    upload->lpVtbl->Release(upload);
    list->lpVtbl->Release(list);
    allocator->lpVtbl->Release(allocator);
    gate->lpVtbl->Release(gate);
    CloseHandle(s_d3d.fence_event);
    s_d3d.fence->lpVtbl->Release(s_d3d.fence);
    s_d3d.cmd_queue->lpVtbl->Release(s_d3d.cmd_queue);
    device->lpVtbl->Release(device);
    memset(&s_d3d, 0, sizeof(s_d3d));
    return passed ? 0 : 1;
}
