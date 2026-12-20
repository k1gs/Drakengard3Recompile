/* Ordered GPU-completion publisher for NV4097_BACK_END_WRITE_SEMAPHORE_RELEASE
 * (0x1D70). Guest labels are written strictly in FIFO order and strictly after
 * the covering D3D12 hardware fence reaches its ticket, using a dedicated event
 * handle so the FIFO thread never shares wait handles with this worker. */

#define PORT_ASYNC_LABEL_CAPACITY 256u

typedef struct {
    ID3D12Fence* fence;
    u64 ticket;
    u32 guest_ea;
    u32 value;
} PortAsyncLabel;

static CRITICAL_SECTION port_async_label_lock;
static CONDITION_VARIABLE port_async_label_work_cv;
static CONDITION_VARIABLE port_async_label_flush_cv;
static INIT_ONCE port_async_label_sync_once = INIT_ONCE_STATIC_INIT;
static HANDLE port_async_label_thread;
static HANDLE port_async_label_event;
static PortAsyncLabel port_async_label_ring[PORT_ASYNC_LABEL_CAPACITY];
static u64 port_async_label_enqueued;
static u64 port_async_label_published;
static int port_async_label_stopping;
static void (*port_async_label_observer)(u32 guest_ea, u32 value);

static BOOL CALLBACK port_async_label_init_sync(PINIT_ONCE once, PVOID param, PVOID* ctx)
{
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&port_async_label_lock);
    InitializeConditionVariable(&port_async_label_work_cv);
    InitializeConditionVariable(&port_async_label_flush_cv);
    return TRUE;
}

static void port_async_label_publish_now(u32 guest_ea, u32 value)
{
    extern void vm_write32(uint64_t a, uint32_t v);
    extern void port_gcm_notify_write(u32 ea, u32 size);
    if (port_async_label_observer) {
        port_async_label_observer(guest_ea, value);
        return;
    }
    vm_write32((uint64_t)guest_ea, value);
    MemoryBarrier();
    port_gcm_notify_write(guest_ea, 4);
}

static DWORD WINAPI port_async_label_worker(LPVOID unused)
{
    (void)unused;
    for (;;) {
        EnterCriticalSection(&port_async_label_lock);
        while (port_async_label_published == port_async_label_enqueued && !port_async_label_stopping)
            SleepConditionVariableCS(&port_async_label_work_cv, &port_async_label_lock, INFINITE);
        if (port_async_label_published == port_async_label_enqueued && port_async_label_stopping) {
            LeaveCriticalSection(&port_async_label_lock);
            break;
        }
        PortAsyncLabel item = port_async_label_ring[port_async_label_published % PORT_ASYNC_LABEL_CAPACITY];
        LeaveCriticalSection(&port_async_label_lock);

        int completed_ok = 0;
        if (item.fence) {
            u64 completed = item.fence->lpVtbl->GetCompletedValue(item.fence);
            if (completed != UINT64_MAX && completed < item.ticket) {
                HRESULT hr = item.fence->lpVtbl->SetEventOnCompletion(
                    item.fence, item.ticket, port_async_label_event);
                if (SUCCEEDED(hr)) {
                    for (;;) {
                        completed = item.fence->lpVtbl->GetCompletedValue(item.fence);
                        if (completed == UINT64_MAX || completed >= item.ticket) break;
                        DWORD st = WaitForSingleObject(port_async_label_event, 2000);
                        if (st == WAIT_FAILED) break;
                    }
                }
            }
            completed = item.fence->lpVtbl->GetCompletedValue(item.fence);
            completed_ok = (completed != UINT64_MAX && completed >= item.ticket);
            item.fence->lpVtbl->Release(item.fence);
        }
        if (completed_ok)
            port_async_label_publish_now(item.guest_ea, item.value);

        EnterCriticalSection(&port_async_label_lock);
        ++port_async_label_published;
        WakeAllConditionVariable(&port_async_label_flush_cv);
        LeaveCriticalSection(&port_async_label_lock);
    }
    return 0;
}

static int port_async_labels_start(void)
{
    InitOnceExecuteOnce(&port_async_label_sync_once, port_async_label_init_sync, NULL, NULL);
    EnterCriticalSection(&port_async_label_lock);
    if (port_async_label_thread) {
        LeaveCriticalSection(&port_async_label_lock);
        return 1;
    }
    port_async_label_stopping = 0;
    if (!port_async_label_event) {
        port_async_label_event = CreateEventA(NULL, FALSE, FALSE, NULL);
        if (!port_async_label_event) {
            LeaveCriticalSection(&port_async_label_lock);
            return 0;
        }
    }
    port_async_label_thread = CreateThread(NULL, 0, port_async_label_worker, NULL, 0, NULL);
    int ok = port_async_label_thread != NULL;
    LeaveCriticalSection(&port_async_label_lock);
    return ok;
}

static int port_async_labels_pending(void)
{
    if (!port_async_label_thread) return 0;
    InitOnceExecuteOnce(&port_async_label_sync_once, port_async_label_init_sync, NULL, NULL);
    EnterCriticalSection(&port_async_label_lock);
    int pending = port_async_label_published < port_async_label_enqueued;
    LeaveCriticalSection(&port_async_label_lock);
    return pending;
}

static int port_async_labels_enqueue(ID3D12Fence* fence, u64 ticket, u32 guest_ea, u32 value)
{
    if (!fence || !ticket || !port_async_labels_start()) return 0;
    fence->lpVtbl->AddRef(fence);
    EnterCriticalSection(&port_async_label_lock);
    while (port_async_label_enqueued - port_async_label_published >= PORT_ASYNC_LABEL_CAPACITY)
        SleepConditionVariableCS(&port_async_label_flush_cv, &port_async_label_lock, INFINITE);
    PortAsyncLabel* slot = &port_async_label_ring[port_async_label_enqueued % PORT_ASYNC_LABEL_CAPACITY];
    slot->fence = fence;
    slot->ticket = ticket;
    slot->guest_ea = guest_ea;
    slot->value = value;
    ++port_async_label_enqueued;
    WakeConditionVariable(&port_async_label_work_cv);
    LeaveCriticalSection(&port_async_label_lock);
    return 1;
}

/* Wait until every label enqueued for tickets <= up_to_ticket has been written
 * to guest memory. Caller must already have waited on the D3D12 fence. */
static void port_async_labels_flush(u64 up_to_ticket)
{
    if (!port_async_label_thread) return;
    InitOnceExecuteOnce(&port_async_label_sync_once, port_async_label_init_sync, NULL, NULL);
    EnterCriticalSection(&port_async_label_lock);
    u64 target = port_async_label_published;
    for (u64 seq = port_async_label_published; seq < port_async_label_enqueued; ++seq) {
        if (port_async_label_ring[seq % PORT_ASYNC_LABEL_CAPACITY].ticket <= up_to_ticket)
            target = seq + 1;
        else
            break;
    }
    while (port_async_label_published < target)
        SleepConditionVariableCS(&port_async_label_flush_cv, &port_async_label_lock, INFINITE);
    LeaveCriticalSection(&port_async_label_lock);
}

static void port_async_labels_shutdown(void)
{
    if (!port_async_label_thread) return;
    InitOnceExecuteOnce(&port_async_label_sync_once, port_async_label_init_sync, NULL, NULL);
    EnterCriticalSection(&port_async_label_lock);
    port_async_label_stopping = 1;
    WakeAllConditionVariable(&port_async_label_work_cv);
    HANDLE thread = port_async_label_thread;
    port_async_label_thread = NULL;
    LeaveCriticalSection(&port_async_label_lock);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    EnterCriticalSection(&port_async_label_lock);
    if (port_async_label_event) {
        CloseHandle(port_async_label_event);
        port_async_label_event = NULL;
    }
    port_async_label_enqueued = 0;
    port_async_label_published = 0;
    port_async_label_stopping = 0;
    LeaveCriticalSection(&port_async_label_lock);
}
