/* PORT_QUEUE_GPU_PROFILE=1 measures time between a render list's GPU timestamps.
 * Mode 2 also correlates its first timestamp with the CPU call to Execute.
 * Only a completed ticket permits reading or reusing the list's query pair. */
#define PORT_QUEUE_GPU_TIMESTAMP_SLOTS 32u

typedef struct PortQueueGpuTimestampSlot {
    u64 ticket;
    u64 submitted_qpc;
    PortQueueCause cause;
    unsigned active;
    unsigned resolved;
} PortQueueGpuTimestampSlot;

static ID3D12QueryHeap* port_queue_gpu_query_heap;
static ID3D12Resource* port_queue_gpu_readback;
static PortQueueGpuTimestampSlot port_queue_gpu_slots[PORT_QUEUE_GPU_TIMESTAMP_SLOTS];
static u64 port_queue_gpu_frequency;
static unsigned port_queue_gpu_slot;
static int port_queue_gpu_active_slot = -1;
static int port_queue_gpu_recorded_slot = -1;
static int port_queue_gpu_enabled = -1;
static u64 port_queue_cpu_frequency;
typedef struct PortQueueGpuCauseBucket {
    unsigned batches;
    double seconds;
    unsigned calibrated_batches;
    double submission_seconds;
} PortQueueGpuCauseBucket;
static PortQueueGpuCauseBucket port_queue_gpu_buckets[PORT_QUEUE_CAUSES];

static int port_queue_gpu_profile_enabled(void)
{
    if (port_queue_gpu_enabled < 0) {
        const char* e = getenv("PORT_QUEUE_GPU_PROFILE");
        port_queue_gpu_enabled = e && *e && strcmp(e, "0") != 0;
        if (e && strcmp(e, "2") == 0) {
            LARGE_INTEGER frequency;
            if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0)
                port_queue_cpu_frequency = (u64)frequency.QuadPart;
        }
    }
    return port_queue_gpu_enabled;
}

static int port_queue_gpu_profile_ready(void)
{
    return port_queue_gpu_profile_enabled() && port_queue_gpu_query_heap &&
           port_queue_gpu_readback && port_queue_gpu_frequency;
}

/* Call once after device/queue initialization. Unsupported timestamp queries
 * are diagnostic-only: leave the renderer fully functional and silent. */
static void port_queue_gpu_profile_init(void)
{
    if (!port_queue_gpu_profile_enabled() || port_queue_gpu_query_heap ||
        !s_d3d.device || !s_d3d.cmd_queue) return;

    if (FAILED(s_d3d.cmd_queue->lpVtbl->GetTimestampFrequency(
            s_d3d.cmd_queue, &port_queue_gpu_frequency)) ||
        !port_queue_gpu_frequency) {
        port_queue_gpu_frequency = 0;
        return;
    }
    memset(port_queue_gpu_slots, 0, sizeof(port_queue_gpu_slots));
    memset(port_queue_gpu_buckets, 0, sizeof(port_queue_gpu_buckets));
    port_queue_gpu_slot = 0;
    port_queue_gpu_active_slot = -1;

    D3D12_QUERY_HEAP_DESC q = {0};
    q.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    q.Count = PORT_QUEUE_GPU_TIMESTAMP_SLOTS * 2u;
    if (FAILED(s_d3d.device->lpVtbl->CreateQueryHeap(
            s_d3d.device, &q, &IID_ID3D12QueryHeap,
            (void**)&port_queue_gpu_query_heap))) {
        port_queue_gpu_frequency = 0;
        return;
    }

    D3D12_HEAP_PROPERTIES hp = {0};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC d = {0};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = (u64)PORT_QUEUE_GPU_TIMESTAMP_SLOTS * 2u * sizeof(u64);
    d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &d,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource,
            (void**)&port_queue_gpu_readback))) {
        port_queue_gpu_query_heap->lpVtbl->Release(port_queue_gpu_query_heap);
        port_queue_gpu_query_heap = NULL;
        port_queue_gpu_frequency = 0;
    }
}

static int port_queue_gpu_profile_take_slot(void)
{
    if (!port_queue_gpu_profile_ready()) return -1;
    for (unsigned n = 0; n < PORT_QUEUE_GPU_TIMESTAMP_SLOTS; ++n) {
        unsigned i = (port_queue_gpu_slot + n) % PORT_QUEUE_GPU_TIMESTAMP_SLOTS;
        PortQueueGpuTimestampSlot* s = &port_queue_gpu_slots[i];
        if (!s->active) {
            memset(s, 0, sizeof(*s));
            port_queue_gpu_slot = (i + 1u) % PORT_QUEUE_GPU_TIMESTAMP_SLOTS;
            return (int)i;
        }
    }
    return -1; /* Never stall merely to collect diagnostics. */
}

static double port_clock_difference(u64 a, u64 b, u64 frequency)
{
    return a >= b ? (double)(a - b) / frequency : -(double)(b - a) / frequency;
}

/* `completed` is a previously-read fence value; this function never waits. */
static void port_queue_gpu_profile_collect(u64 completed)
{
    if (!port_queue_gpu_profile_ready() || completed == UINT64_MAX) return;
    u64 gpu_clock = 0, cpu_clock = 0;
    int calibration_attempted = 0;
    for (unsigned i = 0; i < PORT_QUEUE_GPU_TIMESTAMP_SLOTS; ++i) {
        PortQueueGpuTimestampSlot* s = &port_queue_gpu_slots[i];
        if (!s->active || !s->resolved || !s->ticket || completed < s->ticket) continue;
        const SIZE_T offset = (SIZE_T)i * 2u * sizeof(u64);
        D3D12_RANGE r = {offset, offset + 2u * sizeof(u64)};
        void* mapped = NULL;
        if (FAILED(port_queue_gpu_readback->lpVtbl->Map(port_queue_gpu_readback, 0, &r, &mapped)) || !mapped)
            continue;
        const u64* values = (const u64*)((const char*)mapped + offset);
        u64 a = values[0], b = values[1];
        if (b >= a) {
            PortQueueGpuCauseBucket* bucket = &port_queue_gpu_buckets[s->cause];
            ++bucket->batches;
            bucket->seconds += (double)(b - a) / (double)port_queue_gpu_frequency;
            if (s->submitted_qpc) {
                if (!calibration_attempted) {
                    calibration_attempted = 1;
                    if (FAILED(s_d3d.cmd_queue->lpVtbl->GetClockCalibration(
                            s_d3d.cmd_queue, &gpu_clock, &cpu_clock)))
                        cpu_clock = 0;
                }
                if (cpu_clock) {
                    ++bucket->calibrated_batches;
                    bucket->submission_seconds +=
                        port_clock_difference(cpu_clock, s->submitted_qpc, port_queue_cpu_frequency) +
                        port_clock_difference(a, gpu_clock, port_queue_gpu_frequency);
                }
            }
        }
        D3D12_RANGE none = {0, 0};
        port_queue_gpu_readback->lpVtbl->Unmap(port_queue_gpu_readback, 0, &none);
        s->active = 0;
    }
}

/* Emit and reset completed samples at a profiling-window boundary. */
static void port_queue_gpu_profile_emit(void)
{
    if (!port_queue_gpu_profile_enabled()) return;
    if (s_d3d.fence)
        port_queue_gpu_profile_collect(s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence));
    for (unsigned i = 0; i < PORT_QUEUE_CAUSES; ++i) {
        const PortQueueGpuCauseBucket* bucket = &port_queue_gpu_buckets[i];
        if (bucket->batches)
            fprintf(stderr, "[queue-gpu] cause=%s batches=%u gpu=%.6fs\n",
                    port_queue_cause_names[i], bucket->batches, bucket->seconds);
        if (bucket->calibrated_batches)
            fprintf(stderr, "[queue-start] cause=%s batches=%u submit_to_first_gpu=%.6fs\n",
                    port_queue_cause_names[i], bucket->calibrated_batches, bucket->submission_seconds);
    }
    memset(port_queue_gpu_buckets, 0, sizeof(port_queue_gpu_buckets));
}

/* Must run after queue Signal, with the exact ticket covering this list. */
static void port_queue_gpu_profile_submit(u64 ticket)
{
    if (!port_queue_gpu_profile_ready()) return;
    for (unsigned i = 0; i < PORT_QUEUE_GPU_TIMESTAMP_SLOTS; ++i) {
        PortQueueGpuTimestampSlot* s = &port_queue_gpu_slots[i];
        if (s->active && s->resolved == 1u && !s->ticket) s->ticket = ticket;
    }
}

static void port_queue_gpu_profile_begin(ID3D12GraphicsCommandList* list, PortQueueCause cause)
{
    port_queue_gpu_recorded_slot = -1;
    if (!port_queue_gpu_profile_ready() || !list) return;
    u64 completed = s_d3d.fence ? s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) : 0;
    if (completed == UINT64_MAX) return;
    port_queue_gpu_profile_collect(completed);
    int i = port_queue_gpu_profile_take_slot();
    if (i < 0) return;
    port_queue_gpu_slots[i].active = 1;
    port_queue_gpu_slots[i].resolved = 0;
    port_queue_gpu_slots[i].cause = cause;
    list->lpVtbl->EndQuery(list, port_queue_gpu_query_heap,
                           D3D12_QUERY_TYPE_TIMESTAMP, (UINT)(i * 2u));
    port_queue_gpu_active_slot = i;
}

static void port_queue_gpu_profile_end(ID3D12GraphicsCommandList* list)
{
    if (!port_queue_gpu_profile_ready() || !list) return;
    if (port_queue_gpu_active_slot < 0) return;
    unsigned i = (unsigned)port_queue_gpu_active_slot;
    PortQueueGpuTimestampSlot* s = &port_queue_gpu_slots[i];
    if (!s->active || s->resolved) return;
    list->lpVtbl->EndQuery(list, port_queue_gpu_query_heap,
                           D3D12_QUERY_TYPE_TIMESTAMP, (UINT)(i * 2u + 1u));
    list->lpVtbl->ResolveQueryData(list, port_queue_gpu_query_heap,
        D3D12_QUERY_TYPE_TIMESTAMP, (UINT)(i * 2u), 2u,
        port_queue_gpu_readback, (u64)i * 2u * sizeof(u64));
    s->resolved = 1;
    if (port_queue_cpu_frequency) port_queue_gpu_recorded_slot = (int)i;
    port_queue_gpu_active_slot = -1;
}

/* Sample only the Execute that owns this resolved pair. Utility lists and
 * subsequent fence signals can arrive at different points on the CPU clock. */
static void port_queue_gpu_profile_execute(void)
{
    if (port_queue_gpu_recorded_slot < 0) return;
    LARGE_INTEGER submitted;
    if (QueryPerformanceCounter(&submitted))
        port_queue_gpu_slots[port_queue_gpu_recorded_slot].submitted_qpc = (u64)submitted.QuadPart;
    port_queue_gpu_recorded_slot = -1;
}

static void port_queue_gpu_profile_release(void)
{
    port_queue_gpu_profile_emit();
    if (port_queue_gpu_readback) {
        port_queue_gpu_readback->lpVtbl->Release(port_queue_gpu_readback);
        port_queue_gpu_readback = NULL;
    }
    if (port_queue_gpu_query_heap) {
        port_queue_gpu_query_heap->lpVtbl->Release(port_queue_gpu_query_heap);
        port_queue_gpu_query_heap = NULL;
    }
    port_queue_gpu_frequency = 0;
    memset(port_queue_gpu_slots, 0, sizeof(port_queue_gpu_slots));
    port_queue_gpu_slot = 0;
    port_queue_gpu_active_slot = -1;
    port_queue_gpu_recorded_slot = -1;
}
