static struct {
    u32 eas[8];
    u32 vals[8];
    volatile LONG count;
} port_async_label_test_log;

static void port_async_label_test_observe(u32 guest_ea, u32 value)
{
    LONG idx = InterlockedIncrement(&port_async_label_test_log.count) - 1;
    if (idx >= 0 && idx < 8) {
        port_async_label_test_log.eas[idx] = guest_ea;
        port_async_label_test_log.vals[idx] = value;
    }
}

static int port_check_async_1d70_contract(ID3D12Device* device, ID3D12CommandQueue* queue,
                                          ID3D12CommandAllocator* allocator,
                                          ID3D12GraphicsCommandList* list,
                                          ID3D12Fence* gate, u64 gate_base)
{
    (void)device;
    memset(&port_async_label_test_log, 0, sizeof(port_async_label_test_log));
    port_async_label_observer = port_async_label_test_observe;

    ID3D12Resource* r1 = port_rt_buffer(64, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, 0);
    ID3D12Resource* r2 = port_rt_buffer(64, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, 0);
    ID3D12CommandList* lists[] = {(ID3D12CommandList*)list};

    port_rt_require(allocator->lpVtbl->Reset(allocator));
    port_rt_require(list->lpVtbl->Reset(list, allocator, NULL));
    port_rt_require(list->lpVtbl->Close(list));

    /* Submission 1 behind gate_base + 1: enqueue label 0x1111 + retire r1. */
    port_rt_require(queue->lpVtbl->Wait(queue, gate, gate_base + 1));
    port_execute_render_list(lists);
    const u64 t1 = port_queue_cover_tail();
    port_retire_resources(r1, NULL);
    port_stamp_retired_rts(t1);
    int ok = port_async_labels_enqueue(s_d3d.fence, t1, 0xF0000FF0u, 0x1111u);

    /* Submission 2 behind gate_base + 2: enqueue label 0x2222 + empty-batch 0x3333 + retire r2. */
    port_rt_require(queue->lpVtbl->Wait(queue, gate, gate_base + 2));
    port_execute_render_list(lists);
    const u64 t2 = port_queue_cover_tail();
    port_retire_resources(r2, NULL);
    port_stamp_retired_rts(t2);
    ok &= (t2 > t1);
    ok &= port_async_labels_enqueue(s_d3d.fence, t2, 0xF0000FF0u, 0x2222u);
    ok &= port_async_labels_enqueue(s_d3d.fence, t2, 0xF0000FF0u, 0x3333u);

    /* Neither label nor retired resource may complete while gate is closed. */
    Sleep(15);
    port_release_retired_rts();
    ok &= (ReadAcquire(&port_async_label_test_log.count) == 0);
    ok &= (port_retired_rt_count == 2);

    /* Open gate 1: only t1's label and retired resource may publish/release. */
    port_rt_require(gate->lpVtbl->Signal(gate, gate_base + 1));
    port_queue_check(port_wait_queue_ticket(t1, PORT_WAIT_OTHER), "wait t1");
    port_async_labels_flush(t1);
    Sleep(10);
    port_release_retired_rts();
    ok &= (ReadAcquire(&port_async_label_test_log.count) == 1);
    ok &= (port_async_label_test_log.eas[0] == 0xF0000FF0u && port_async_label_test_log.vals[0] == 0x1111u);
    ok &= (port_retired_rt_count == 1);

    /* Open gate 2 and drain tail: remaining labels publish in strict order and r2 frees. */
    port_rt_require(gate->lpVtbl->Signal(gate, gate_base + 2));
    wait_for_gpu();
    port_release_retired_rts();
    ok &= (ReadAcquire(&port_async_label_test_log.count) == 3);
    ok &= (port_async_label_test_log.vals[1] == 0x2222u && port_async_label_test_log.vals[2] == 0x3333u);
    ok &= (port_retired_rt_count == 0);

    port_async_labels_shutdown();
    port_async_label_observer = NULL;
    port_destroy_retired_rts();
    fprintf(stderr, "[compat-check] async 1d70 ordered-labels=%ld vals=%X,%X,%X retired-left=%u %s\n",
            (long)port_async_label_test_log.count,
            port_async_label_test_log.vals[0], port_async_label_test_log.vals[1],
            port_async_label_test_log.vals[2], port_retired_rt_count, ok ? "PASS" : "FAIL");
    return ok;
}

/* Hold the real renderer queue behind a CPU-released fence. An early or
 * stale completion would make either the fence check or the second copy fail. */
int port_check_queue_fence_gpu(void)
{
    if (s_d3d.initialized || s_d3d.device) return 2;
    ID3D12CommandAllocator* allocator = NULL;
    ID3D12GraphicsCommandList* list = NULL;
    ID3D12Fence* gate = NULL;
    D3D12_COMMAND_QUEUE_DESC queue_desc = {0};
    /* Direct queues support timestamp queries on every D3D12 device. The
     * ordinary copy-queue contract still runs when profiling is disabled. */
    int profile = port_queue_gpu_profile_enabled();
    queue_desc.Type = profile ? D3D12_COMMAND_LIST_TYPE_DIRECT : D3D12_COMMAND_LIST_TYPE_COPY;
    port_rt_require(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device,
                                      (void**)&s_d3d.device));
    ID3D12Device* device = s_d3d.device;
    port_rt_require(device->lpVtbl->CreateCommandQueue(device, &queue_desc,
                    &IID_ID3D12CommandQueue, (void**)&s_d3d.cmd_queue));
    if (profile) port_queue_gpu_profile_init();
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
        if (profile) port_queue_gpu_profile_begin(list, PORT_QUEUE_OTHER);
        list->lpVtbl->CopyBufferRegion(list, readback, i * 4, upload, i * 4, 4);
        if (profile) port_queue_gpu_profile_end(list);
        port_rt_require(list->lpVtbl->Close(list));
        port_rt_require(s_d3d.cmd_queue->lpVtbl->Wait(s_d3d.cmd_queue, gate, i + 1));
        port_queue_gpu_profile_execute();
        port_execute_render_list(lists);
        tickets[i] = port_queue_cover_tail();
        passed &= port_queue_cover_tail() == tickets[i];
        passed &= s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < tickets[i];
        if (profile) {
            port_queue_gpu_profile_collect(s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence));
            passed &= port_queue_gpu_buckets[PORT_QUEUE_OTHER].batches == i;
            if (port_queue_cpu_frequency) Sleep(12);
        }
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

    if (profile) {
        port_queue_gpu_profile_collect(s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence));
        const PortQueueGpuCauseBucket* measured = &port_queue_gpu_buckets[PORT_QUEUE_OTHER];
        passed &= measured->batches == 2;
        if (port_queue_cpu_frequency) {
            /* The direct queue cannot reach either first timestamp until the
             * CPU opens its gate. Count each delayed list exactly once. */
            passed &= measured->calibrated_batches == 2 && measured->submission_seconds >= 0.018;
        } else {
            passed &= measured->calibrated_batches == 0;
        }
        port_queue_gpu_profile_release();
    }

    passed &= port_check_async_1d70_contract(device, s_d3d.cmd_queue, allocator, list, gate, 2);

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
