/* Only the render owner submits to this queue. A ticket covers precisely the
 * work submitted before its Signal, including a preceding Present. */
static int port_reuse_queue_ticket = 1;
#include "renderer/queue/consumer.h"
static PortQueueCause port_queue_cause = PORT_QUEUE_OTHER;
static const char* const port_queue_cause_names[PORT_QUEUE_CAUSES] = {
    "present", "sema1d70", "sema1d74", "ref50", "sema6c", "zpass", "nv0039", "flip", "other"
};
#include "renderer/queue/timestamps.inc"
#include "renderer/queue/async_labels.inc"
static u64 port_parity_ticket[PORT_VP_PARITIES];
_Static_assert(SRV_HEAP_SIZE == DRAW_SRV_BASE + PORT_VP_PARITIES * MAX_DRAWS * PORT_TEXTURE_UNITS,
               "SRV heap size must match PORT_VP_PARITIES");
static int port_async_1d70_mode = -1;
static int port_async_batch;
static u32 port_async_label_ea;
static u32 port_async_label_val;
static void port_stamp_retired_rts(u64 ticket);
static void port_texture_stamp_used(u64 ticket);
static void port_mesh_cache_stamp_used(u64 ticket);
static void port_mesh_cache_begin_parity(u32 parity);
static void port_mesh_cache_flush_copies(ID3D12GraphicsCommandList* list);
static void port_mesh_cache_shutdown(void);
static void port_mesh_cache_emit_stats(void);

static int port_async_1d70_enabled(void)
{
    if (port_async_1d70_mode < 0) {
        const char* e = getenv("PORT_ASYNC_1D70");
        port_async_1d70_mode = (!e || !*e || strcmp(e, "0") != 0) ? 1 : 0;
    }
    return port_async_1d70_mode;
}

static inline u32 port_draw_srv_base(void)
{
    return DRAW_SRV_BASE + (u32)(s_d3d.vp_parity & (PORT_VP_PARITIES - 1)) * MAX_DRAWS * PORT_TEXTURE_UNITS;
}
typedef enum {
    PORT_WAIT_SHARED_REUSE,
    PORT_WAIT_BACKBUFFER,
    PORT_WAIT_OFFSCREEN_TAIL,
    PORT_WAIT_COMPLETION,
    PORT_WAIT_READBACK,
    PORT_WAIT_OTHER,
    PORT_WAIT_SITES
} PortQueueWaitSite;
static const char* const port_wait_site_names[PORT_WAIT_SITES] = {
    "shared_reuse", "backbuffer", "offscreen_tail", "completion", "readback", "other"
};
typedef struct {
    unsigned events;
    double seconds;
} PortQueueWait;
static PortQueueWait port_queue_waits[PORT_QUEUE_CAUSES][PORT_WAIT_SITES];

static struct {
    unsigned signals;
    unsigned reused;
    unsigned event_waits;
    double wait_seconds;
} port_queue_stats;

static void port_execute_render_list(ID3D12CommandList* const* lists)
{
    s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, lists);
    s_d3d.queue_work_pending = 1;
}

static void port_queue_check(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        fprintf(stderr, "[queue-fence] %s failed, HRESULT=%08lX\n",
                operation, (unsigned long)result);
        abort();
    }
}

static u64 port_queue_cover_tail(void)
{
    if (port_reuse_queue_ticket && s_d3d.queue_ticket && !s_d3d.queue_work_pending) {
        ++port_queue_stats.reused;
    } else {
        /* Some standalone GPU checks hand an already-used fence to the
         * renderer. Start beyond its completed value as well as our last ticket. */
        u64 completed = s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence);
        if (completed == UINT64_MAX) port_queue_check(DXGI_ERROR_DEVICE_REMOVED, "read fence");
        u64 last = s_d3d.queue_ticket > completed ? s_d3d.queue_ticket : completed;
        if (last >= UINT64_MAX - 1) port_queue_check(E_UNEXPECTED, "fence value exhausted");
        u64 next = last + 1;
        port_queue_check(s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, s_d3d.fence, next),
                         "signal render queue");
        s_d3d.queue_ticket = next;
        port_queue_gpu_profile_submit(next);
        s_d3d.queue_work_pending = 0;
        ++port_queue_stats.signals;
    }
    s_d3d.fence_values[s_d3d.frame_index] = s_d3d.queue_ticket;
    return s_d3d.queue_ticket;
}

static HRESULT port_wait_queue_ticket_impl(u64 ticket, PortQueueWaitSite site)
{
    if (!ticket) return S_OK;
    u64 completed = s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence);
    if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
    if (completed >= ticket) return S_OK;

    HRESULT result = s_d3d.fence->lpVtbl->SetEventOnCompletion(
        s_d3d.fence, ticket, s_d3d.fence_event);
    if (FAILED(result)) return result;
    const double start = perf_on() ? perf_now() : 0.0;
    ++port_queue_stats.event_waits;
    for (unsigned attempt = 0; completed < ticket; ++attempt) {
        DWORD status = WaitForSingleObject(s_d3d.fence_event, 2000);
        if (status == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
        completed = s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence);
        if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
        if (completed >= ticket) break;
        if (status != WAIT_TIMEOUT) return E_UNEXPECTED;
        result = s_d3d.device->lpVtbl->GetDeviceRemovedReason(s_d3d.device);
        if (FAILED(result)) return result;
        fprintf(stderr, "[queue-fence] waiting for %llu, completed %llu\n",
                (unsigned long long)ticket, (unsigned long long)completed);
        if (attempt == 2) return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
    }
    if (start) {
        const double elapsed = perf_now() - start;
        port_queue_stats.wait_seconds += elapsed;
        PortQueueWait* wait = &port_queue_waits[port_queue_cause][site];
        ++wait->events;
        wait->seconds += elapsed;
    }
    return S_OK;
}

static HRESULT port_wait_queue_ticket(u64 ticket, PortQueueWaitSite site)
{
    const PortFifoPhase previous = port_fifo_enter(PORT_FIFO_FENCE);
    HRESULT hr = port_wait_queue_ticket_impl(ticket, site);
    port_fifo_leave(previous);
    return hr;
}

static void port_wait_for_tail(PortQueueWaitSite site)
{
    const u64 ticket = port_queue_cover_tail();
    port_queue_check(port_wait_queue_ticket(ticket, site), "drain render queue");
    port_async_labels_flush(ticket);
}

static void port_wait_parity(unsigned parity, PortQueueWaitSite site)
{
    const u64 ticket = port_parity_ticket[parity & (PORT_VP_PARITIES - 1)];
    if (!ticket) return;
    port_queue_check(port_wait_queue_ticket(ticket, site), "acquire upload parity");
}

static void wait_for_gpu(void)
{
    port_wait_for_tail(PORT_WAIT_OTHER);
}

static void port_wait_for_zpass_readback(void)
{
    const PortQueueCause previous = port_queue_cause;
    port_queue_cause = PORT_QUEUE_ZPASS;
    port_wait_for_tail(PORT_WAIT_READBACK);
    port_queue_cause = previous;
}

static void move_to_next_frame(int presented)
{
    const u32 submitted_parity = (u32)((s_d3d.vp_parity + PORT_VP_PARITIES - 1) & (PORT_VP_PARITIES - 1));
    const u32 next_parity = (u32)(s_d3d.vp_parity & (PORT_VP_PARITIES - 1));
    const u64 ticket = port_queue_cover_tail();
    port_parity_ticket[submitted_parity] = ticket;
    port_stamp_retired_rts(ticket);
    port_texture_stamp_used(ticket);
    port_mesh_cache_stamp_used(ticket);
    if (port_async_batch) {
        if (!port_async_labels_enqueue(s_d3d.fence, ticket, port_async_label_ea, port_async_label_val)) {
            port_queue_check(port_wait_queue_ticket(ticket, PORT_WAIT_COMPLETION),
                             "publish fallback 1d70 label");
            port_async_label_publish_now(port_async_label_ea, port_async_label_val);
        }
        /* Wait only for the OTHER parity (submission N-1) before the FIFO
         * writes submission N+1 into it; submission N stays in flight on GPU. */
        port_wait_parity(next_parity, PORT_WAIT_SHARED_REUSE);
        port_mesh_cache_begin_parity(next_parity);
        return;
    }
    s_d3d.frame_index = s_d3d.swap_chain->lpVtbl->GetCurrentBackBufferIndex(s_d3d.swap_chain);
    PortQueueWaitSite site = presented ? PORT_WAIT_BACKBUFFER : PORT_WAIT_OFFSCREEN_TAIL;
    port_queue_check(port_wait_queue_ticket(s_d3d.fence_values[s_d3d.frame_index], site),
                     "acquire back buffer");
    if (presented)
        port_wait_parity(next_parity, PORT_WAIT_SHARED_REUSE);
    port_mesh_cache_begin_parity(next_parity);
}

static void port_emit_queue_stats(void)
{
    fprintf(stderr, "[queue-work] signals=%u reused=%u events=%u wait=%.6fs\n",
            port_queue_stats.signals, port_queue_stats.reused, port_queue_stats.event_waits,
            port_queue_stats.wait_seconds);
    memset(&port_queue_stats, 0, sizeof(port_queue_stats));
    unsigned buckets = 0;
    for (unsigned cause = 0; cause < PORT_QUEUE_CAUSES; ++cause) {
        for (unsigned site = 0; site < PORT_WAIT_SITES; ++site) {
            const PortQueueWait* wait = &port_queue_waits[cause][site];
            if (!wait->events) continue;
            fprintf(stderr, "[queue-consumer] cause=%s site=%s events=%u wait=%.6fs\n",
                    port_queue_cause_names[cause], port_wait_site_names[site],
                    wait->events, wait->seconds);
            ++buckets;
        }
    }
    fprintf(stderr, "[queue-consumers] buckets=%u\n", buckets);
    port_queue_gpu_profile_emit();
    port_mesh_cache_emit_stats();
    memset(port_queue_waits, 0, sizeof(port_queue_waits));
}
