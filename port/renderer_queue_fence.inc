/* Only the render owner submits to this queue. A ticket covers precisely the
 * work submitted before its Signal, including a preceding Present. */
static int port_reuse_queue_ticket = 1;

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
        s_d3d.queue_work_pending = 0;
        ++port_queue_stats.signals;
    }
    s_d3d.fence_values[s_d3d.frame_index] = s_d3d.queue_ticket;
    return s_d3d.queue_ticket;
}

static HRESULT port_wait_queue_ticket_impl(u64 ticket)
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
    if (start) port_queue_stats.wait_seconds += perf_now() - start;
    return S_OK;
}

static HRESULT port_wait_queue_ticket(u64 ticket)
{
    const PortFifoPhase previous = port_fifo_enter(PORT_FIFO_FENCE);
    HRESULT hr = port_wait_queue_ticket_impl(ticket);
    port_fifo_leave(previous);
    return hr;
}

static void wait_for_gpu(void)
{
    port_queue_check(port_wait_queue_ticket(port_queue_cover_tail()), "drain render queue");
}

static void move_to_next_frame(void)
{
    port_queue_cover_tail();
    s_d3d.frame_index = s_d3d.swap_chain->lpVtbl->GetCurrentBackBufferIndex(s_d3d.swap_chain);
    port_queue_check(port_wait_queue_ticket(s_d3d.fence_values[s_d3d.frame_index]),
                     "acquire back buffer");
}

static void port_emit_queue_stats(void)
{
    fprintf(stderr, "[queue-work] signals=%u reused=%u events=%u wait=%.6fs\n",
            port_queue_stats.signals, port_queue_stats.reused, port_queue_stats.event_waits,
            port_queue_stats.wait_seconds);
    memset(&port_queue_stats, 0, sizeof(port_queue_stats));
}
