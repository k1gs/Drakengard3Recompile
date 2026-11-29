/* A report counts samples from guest draws since CLEAR_REPORT_VALUE.
 * Keep the generation on each record so a clear never splits a render batch. */
static u64 port_zpass_epoch=1;
static int port_zpass_enabled,port_zcull_enabled=1;
static u32 port_zpass_total,port_zpass_queries;
static ID3D12QueryHeap* port_zpass_heap;
static ID3D12Resource* port_zpass_readback;

/* Only the FIFO owner records and resolves these requests. A clear starts a
 * new counter, but the samples of older, requested epochs still belong to
 * their respective guest slots until the GPU completes the submission. */
typedef struct {
    u64 epoch;
    u32 slot;
    u32 samples;
} PortZpassReport;

enum { PORT_ZPASS_BATCH_LIMIT = 64 };
static PortZpassReport port_zpass_reports[PORT_ZPASS_BATCH_LIMIT];
unsigned port_zpass_report_count;
static u64 port_zpass_query_epochs[MAX_DRAWS];
static u64 port_zpass_batches, port_zpass_batched_reports;

static void port_zpass_emit_perf(void)
{
    fprintf(stderr, "[ZPASS-batch] groups=%llu reports=%llu\n",
            (unsigned long long)port_zpass_batches, (unsigned long long)port_zpass_batched_reports);
    port_zpass_batches = port_zpass_batched_reports = 0;

    /* An opt-in same-scene comparison starts at a complete PERF boundary.
     * Reverse the order of each pair to balance drift while the scene runs. */
    static const char *trigger;
    static int initialized;
    static int window = -1;
    static const int modes[] = {0, 1, 1, 0};
    if (!initialized) {
        trigger = getenv("PORT_ZPASS_COMPARE_TRIGGER");
        initialized = 1;
    }
    if (!trigger)
        return;
    if (window < 0) {
        FILE *armed = fopen(trigger, "rb");
        if (!armed)
            return;
        fclose(armed);
    } else {
        fprintf(stderr, "[ZPASS-compare] window=%d mode=%d\n", window, modes[(window / 2) % 4]);
    }
    ++window;
    extern void port_gcm_set_zpass_compare_mode(int enabled);
    port_gcm_set_zpass_compare_mode(modes[(window / 2) % 4]);
}

static PortZpassReport *port_zpass_report_for_epoch(u64 epoch)
{
    unsigned lo = 0, hi = port_zpass_report_count;
    while (lo < hi) {
        const unsigned mid = lo + (hi - lo) / 2;
        if (port_zpass_reports[mid].epoch < epoch)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == port_zpass_report_count || port_zpass_reports[lo].epoch != epoch)
        return NULL;
    return &port_zpass_reports[lo];
}

int port_renderer_defer_zpass(u32 slot)
{
    if (!s_d3d.initialized || !s_d3d.draw_count || port_zpass_report_count == PORT_ZPASS_BATCH_LIMIT)
        return 0;
    const D3D12DrawRecord *last = &s_d3d.draws[s_d3d.draw_count - 1];
    if (!last->is_vp || last->is_clear || last->zpass_epoch != port_zpass_epoch)
        return 0;
    if (port_zpass_report_count && port_zpass_reports[port_zpass_report_count - 1].epoch >= port_zpass_epoch)
        return 0;
    port_zpass_reports[port_zpass_report_count++] = (PortZpassReport){port_zpass_epoch, slot, port_zpass_total};
    return 1;
}

int port_renderer_can_extend_zpass(void)
{
    /* A DRAW_INDEX_ARRAY word uploads at most 256 triangle vertices of 16
     * float4 attributes. A full vertex buffer or record array requires a new
     * submission before reading this draw. */
    return port_zpass_report_count &&
           port_zpass_reports[port_zpass_report_count - 1].epoch != port_zpass_epoch &&
           s_d3d.draw_count < MAX_DRAWS &&
           s_d3d.vp_vb_offset <= (u64)(MAX_VERTICES - 256) * (16 * 4 * sizeof(float));
}

void port_renderer_zpass_clear(void)
{
    port_zpass_epoch++;
    port_zpass_total=0;
}

void port_renderer_zpass_reset(void)
{
    port_renderer_zpass_clear();
    port_zpass_enabled=0;
    port_zcull_enabled=1;
}

void port_renderer_zpass_enable(u32 method,u32 value)
{
    if(method==0x17CCu)port_zpass_enabled=value!=0;
    else port_zcull_enabled=value!=0;
}

static u64 port_zpass_draw_epoch(void)
{
    return port_zpass_enabled && port_zcull_enabled ? port_zpass_epoch : 0;
}

static void port_zpass_draw(const D3D12DrawRecord* draw,u32 start_vertex)
{
    ID3D12GraphicsCommandList* list=s_d3d.cmd_list;
    const int counted = draw->zpass_epoch &&
        (draw->zpass_epoch == port_zpass_epoch || port_zpass_report_for_epoch(draw->zpass_epoch));
    if(counted) {
        if(!port_zpass_heap) {
            D3D12_QUERY_HEAP_DESC desc={0};
            desc.Type=D3D12_QUERY_HEAP_TYPE_OCCLUSION;
            desc.Count=MAX_DRAWS;
            port_rt_require(s_d3d.device->lpVtbl->CreateQueryHeap(s_d3d.device,&desc,
                &IID_ID3D12QueryHeap,(void**)&port_zpass_heap));
            port_zpass_readback=port_rt_buffer(MAX_DRAWS*sizeof(u64),
                D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,0);
        }
        if(port_zpass_queries>=MAX_DRAWS)abort();
        port_zpass_query_epochs[port_zpass_queries] = draw->zpass_epoch;
        list->lpVtbl->BeginQuery(list,port_zpass_heap,D3D12_QUERY_TYPE_OCCLUSION,port_zpass_queries);
    }
    list->lpVtbl->DrawInstanced(list,draw->vertex_count,1,start_vertex,0);
    if(counted)
        list->lpVtbl->EndQuery(list,port_zpass_heap,D3D12_QUERY_TYPE_OCCLUSION,port_zpass_queries++);
}

static void port_zpass_resolve(void)
{
    if(!port_zpass_queries)return;
    ID3D12GraphicsCommandList* list=s_d3d.cmd_list;
    list->lpVtbl->ResolveQueryData(list,port_zpass_heap,D3D12_QUERY_TYPE_OCCLUSION,
        0,port_zpass_queries,port_zpass_readback,0);
}

/* The renderer already fences at the next batch boundary. GET_REPORT can
 * collect early, after submitting and waiting for any relevant pending draws. */
static void port_zpass_collect(void)
{
    if(!port_zpass_queries)return;
    u64 completed=s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence);
    if(completed==UINT64_MAX || completed<s_d3d.fence_values[s_d3d.frame_index]) {
        fprintf(stderr,"[zpass] query fence did not complete\n");
        abort();
    }
    u64 *samples = NULL;
    D3D12_RANGE read = {0, port_zpass_queries * sizeof(u64)}, written = {0, 0};
    port_rt_require(port_zpass_readback->lpVtbl->Map(port_zpass_readback, 0, &read, (void **)&samples));
    for (u32 i = 0; i < port_zpass_queries; ++i) {
        const u64 epoch = port_zpass_query_epochs[i];
        if (epoch == port_zpass_epoch)
            port_zpass_total += (u32)samples[i];
        PortZpassReport *report = port_zpass_report_for_epoch(epoch);
        if (report)
            report->samples += (u32)samples[i];
    }
    port_zpass_readback->lpVtbl->Unmap(port_zpass_readback, 0, &written);
    port_zpass_queries=0;
}

void port_renderer_finish_zpass_reports(void)
{
    if (!port_zpass_report_count)
        return;
    extern void port_renderer_submit_pending(void);
    extern void port_gcm_publish_zpass(u32 slot, u32 samples);
    if (s_d3d.draw_count) {
        port_renderer_submit_pending(); /* Includes the fence for these draws. */
    } else if (port_zpass_queries) {
        wait_for_gpu();
    }
    port_zpass_collect();
    for (unsigned i = 0; i < port_zpass_report_count; ++i)
        port_gcm_publish_zpass(port_zpass_reports[i].slot, port_zpass_reports[i].samples);
    ++port_zpass_batches;
    port_zpass_batched_reports += port_zpass_report_count;
    port_zpass_report_count = 0;
}

int port_renderer_zpass_read(u32* samples)
{
    if(!s_d3d.initialized)return 0;
    for(u32 i=0;i<s_d3d.draw_count;i++) {
        if(s_d3d.draws[i].zpass_epoch!=port_zpass_epoch)continue;
        extern void port_renderer_submit_pending(void);
        port_renderer_submit_pending();
        port_zpass_collect();
        *samples=port_zpass_total;
        return 1;
    }
    if(port_zpass_queries) {
        wait_for_gpu();
        port_zpass_collect();
    }
    *samples=port_zpass_total;
    return 1;
}

static void port_zpass_release(void)
{
    if(port_zpass_heap)port_zpass_heap->lpVtbl->Release(port_zpass_heap);
    if(port_zpass_readback)port_zpass_readback->lpVtbl->Release(port_zpass_readback);
    port_zpass_heap=NULL;
    port_zpass_readback=NULL;
    port_zpass_queries=0;
    port_renderer_zpass_reset();
}
