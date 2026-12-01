/* NV4097 report methods, with the existing HLE local-report table as the
 * consumer. Main-memory reports and other counters need separate producers.
 * https://github.com/RPCS3/rpcs3/blob/master/rpcs3/Emu/RSX/NV47/HW/nv4097.cpp */
extern void port_renderer_zpass_clear(void);
extern void port_renderer_zpass_reset(void);
extern void port_renderer_zpass_enable(u32,u32);
extern int port_renderer_zpass_read(u32*);
extern unsigned port_zpass_report_count;
extern int port_renderer_defer_zpass(u32 slot);
extern int port_renderer_can_extend_zpass(u32 draw_words);
extern void port_renderer_finish_zpass_reports(void);

/* The local report DMA object is a 32 KiB window of 16-byte guest records.
 * The HLE table uses host byte order and also serves timestamp-only calls.
 * Only FIFO report completions publish bytes into the DMA window.
 * https://github.com/RPCS3/rpcs3/blob/master/rpcs3/Emu/Cell/lv2/sys_rsx.h */
enum { PORT_LOCAL_REPORT_DMA=0x66626660u, PORT_LOCAL_REPORT_COUNT=2048,
       PORT_REPORT_SIZE=16, PORT_REPORT_PUBLISHED=1, PORT_REPORT_UNSUPPORTED=0x100 };
static u32 port_report_context=PORT_LOCAL_REPORT_DMA;
static u8 port_local_report_bytes[PORT_LOCAL_REPORT_COUNT*PORT_REPORT_SIZE];
static u16 port_local_report_state[PORT_LOCAL_REPORT_COUNT];
static SRWLOCK port_report_table_lock = SRWLOCK_INIT;
/* A returned pointer can outlive a FIFO walk, and can alias adjacent slots. */
static int port_report_pointer_exposed;
static volatile LONG port_zpass_compare_override = -1;
static volatile LONG port_zpass_multiword = 1;

void port_gcm_set_zpass_compare_mode(int enabled)
{
    InterlockedExchange(&port_zpass_compare_override, enabled);
}

void port_gcm_set_zpass_packet_mode(int enabled)
{
    InterlockedExchange(&port_zpass_multiword, enabled);
}

static void port_gcm_report_publish(u32 index,u64 timestamp,u32 samples)
{
    s_report_data[index]=(CellGcmReportData){timestamp,samples,0};
    u8* bytes=port_local_report_bytes+index*PORT_REPORT_SIZE;
    for(unsigned i=0;i<8;i++)bytes[i]=(u8)(timestamp>>(56-8*i));
    for(unsigned i=0;i<4;i++)bytes[8+i]=(u8)(samples>>(24-8*i));
    memset(bytes+12,0,4);
    port_local_report_state[index]=PORT_REPORT_PUBLISHED;
}

void port_gcm_publish_zpass(u32 index, u32 samples)
{
    /* As in the synchronous path, stamp publication after GPU completion. */
    if (!port_zpass_report_count)
        AcquireSRWLockExclusive(&port_report_table_lock);
    port_gcm_report_publish(index, get_timestamp_ns(), samples);
    if (!port_zpass_report_count)
        ReleaseSRWLockExclusive(&port_report_table_lock);
    static unsigned shown;
    if (shown < 16) {
        ++shown;
        fprintf(stderr, "[rsx-report] zpass offset=%06X samples=%u\n", index * PORT_REPORT_SIZE, samples);
    }
}

enum { PORT_REPORT_SYNC, PORT_REPORT_BATCH, PORT_REPORT_ADJACENT };

static int port_gcm_report_mode(void)
{
    static int enabled = -1;
    static int compare;
    if (enabled < 0) {
        const char *value = getenv("PORT_ZPASS_BATCH");
        enabled = value ? (atoi(value) != 0) : PORT_REPORT_ADJACENT;
        compare = getenv("PORT_ZPASS_COMPARE_TRIGGER") != NULL;
    }
    if (compare) {
        LONG override = InterlockedCompareExchange(&port_zpass_compare_override, -1, -1);
        if (override >= 0)
            return override != 0;
    }
    return enabled;
}

static int port_gcm_defer_report(u32 slot)
{
    const int already_owned = port_zpass_report_count != 0;
    if (!already_owned)
        AcquireSRWLockExclusive(&port_report_table_lock);
    if (!port_report_pointer_exposed && port_renderer_defer_zpass(slot))
        return 1;
    if (!already_owned)
        ReleaseSRWLockExclusive(&port_report_table_lock);
    return 0;
}

static void port_gcm_finish_reports(void)
{
    if (port_zpass_report_count) {
        port_renderer_finish_zpass_reports();
        ReleaseSRWLockExclusive(&port_report_table_lock);
    }
}

static void port_gcm_finish_before(u32 header)
{
    if (!port_zpass_report_count) return;
    const uint64_t start = port_fifo_current_phase != PORT_FIFO_OUTSIDE ? port_fifo_profile_ticks() : 0;
    port_gcm_finish_reports();
    if (start) port_fifo_profile_report_boundary(header, start);
}

/* These packets only set vertex inputs or issue independent indexed VP
 * draws in the same pass. Finish before any copy, semaphore, target change,
 * callback, control-flow instruction or unrecognised packet. */
static int port_report_packet_supported(u32 header)
{
    const u32 count = (header >> 18) & 0x7ffu;
    const u32 method = header & 0x1ffcu;
    const u32 type = header >> 29;
    if ((type != 0 && type != 2) || (header & 0x3E003u) || !count)
        return 0;
    /* Non-incrementing packets repeat DRAW_INDEX_ARRAY for every argument.
     * An incrementing multiword packet also reaches different methods. */
    if (method == NV4097_DRAW_INDEX_ARRAY)
        return count == 1 || (type == 2 && port_zpass_multiword);
    if (count == 2 && type == 0 && method == NV4097_SET_INDEX_ARRAY_ADDRESS)
        return 1;
    if (count != 1)
        return 0;
    if ((method >= NV4097_SET_VERTEX_DATA_ARRAY_OFFSET && method < NV4097_SET_VERTEX_DATA_ARRAY_OFFSET + 64) ||
        (method >= NV4097_SET_VERTEX_DATA_ARRAY_FORMAT && method < NV4097_SET_VERTEX_DATA_ARRAY_FORMAT + 64))
        return 1;
    switch (method) {
    case 0x17C8: /* CLEAR_REPORT_VALUE */
    case 0x17CC: /* SET_ZPASS_PIXEL_COUNT_ENABLE */
    case 0x1800: /* GET_REPORT */
    case 0x1FC0: /* SET_FREQUENCY_DIVIDER_OPERATION */
    case 0x1714: /* INVALIDATE_VERTEX_FILE */
    case NV4097_SET_INDEX_ARRAY_ADDRESS:
    case NV4097_SET_INDEX_ARRAY_DMA:
    case NV4097_SET_BEGIN_END:
        return 1;
    default:
        return 0;
    }
}

static int port_gcm_continues_reports(u32 header, u32 primitive)
{
    if (!port_report_packet_supported(header)) return 0;
    if ((header & 0x1ffcu) != NV4097_DRAW_INDEX_ARRAY) return 1;
    return primitive == RSX_PRIMITIVE_TRIANGLES &&
           port_renderer_can_extend_zpass((header >> 18) & 0x7ffu);
}

static u32 port_fifo_word_be(const u8 *data);
static int port_fifo_published_range(u32 io, u32 ea, u32 put, u32 bytes);

/* Inspect only fully published packets after the current report. A second
 * result needs a new counter epoch and its own draw. The FIFO owner still
 * rereads and executes every packet, including its normal capacity checks. */
static int port_following_zpass_report(const u8 *bytes, u32 byte_count, u32 primitive)
{
    int cleared = 0, drawn = 0, enabled = 1;
    while (byte_count >= 8) {
        const u32 header = port_fifo_word_be(bytes);
        const u32 length = 4 + 4 * ((header >> 18) & 0x7ffu);
        if (length > byte_count || !port_report_packet_supported(header)) return 0;
        const u32 value = port_fifo_word_be(bytes + 4);
        switch (header & 0x1ffcu) {
        case 0x17C8: /* CLEAR_REPORT_VALUE */
            if (value & 1u) { cleared = 1; drawn = 0; }
            break;
        case 0x17CC: /* SET_ZPASS_PIXEL_COUNT_ENABLE */
            enabled = value != 0;
            break;
        case NV4097_SET_BEGIN_END:
            primitive = value;
            break;
        case NV4097_DRAW_INDEX_ARRAY:
            if (!enabled || !cleared || primitive != RSX_PRIMITIVE_TRIANGLES) return 0;
            drawn = 1;
            break;
        case 0x1800: /* GET_REPORT */
            return drawn && (value >> 24) == 1 && value % PORT_REPORT_SIZE == 0 &&
                   (value & 0xffffffu) < PORT_LOCAL_REPORT_COUNT * PORT_REPORT_SIZE;
        }
        bytes += length;
        byte_count -= length;
    }
    return 0;
}

static int port_report_has_successor(u32 ea, u32 put, u32 primitive)
{
    const u32 io = s_fifo_getoff;
    if (io >= put) return 0;
    const u32 page_left = VM_PAGE_SIZE - ea % VM_PAGE_SIZE;
    const u32 room = put - io < page_left ? put - io : page_left;
    if (room <= 8 || !port_fifo_published_range(io, ea, put, room)) return 0;
    return port_following_zpass_report(vm_base + ea + 8, room - 8, primitive);
}

static void port_gcm_process_report(u32 method, u32 value, u32 header_ea, u32 put, u32 primitive)
{
    switch(method) {
    case 0x1A8:
        port_report_context=value;
        return;
    case 0x17C8:
        if(value&1u)port_renderer_zpass_clear();
        return;
    case 0x17CC:
    case 0x1D84:
        port_renderer_zpass_enable(method,value);
        return;
    case 0x1800:
        break;
    default:
        return;
    }

    const u32 type=value>>24,offset=value&0xFFFFFFu;
    const u32 index=offset/PORT_REPORT_SIZE;
    const int local_slot=port_report_context==PORT_LOCAL_REPORT_DMA &&
        offset%PORT_REPORT_SIZE==0 && index<PORT_LOCAL_REPORT_COUNT;
    u32 samples;
    if (header_ea && local_slot && type == 1) {
        const int mode = port_gcm_report_mode();
        const int adjacent = mode == PORT_REPORT_ADJACENT && port_report_has_successor(header_ea, put, primitive);
        if ((mode == PORT_REPORT_BATCH || adjacent || port_zpass_report_count) && port_gcm_defer_report(index)) {
            if (mode != PORT_REPORT_BATCH && !adjacent) port_gcm_finish_reports();
            return;
        }
    }
    port_gcm_finish_reports();
    if(!local_slot || type!=1 || !port_renderer_zpass_read(&samples)) {
        if(local_slot)port_local_report_state[index]=(u16)(PORT_REPORT_UNSUPPORTED|type);
        static unsigned shown;
        if(shown++<16)fprintf(stderr,"[rsx-report] unsupported type=%u context=%08X offset=%06X\n",
            type,port_report_context,offset);
        return;
    }
    port_gcm_publish_zpass(index, samples);
}

void port_gcm_report_method(u32 method, u32 value)
{
    port_gcm_process_report(method, value, 0, 0, 0);
}

static void port_gcm_report_reset(void)
{
    port_gcm_finish_reports();
    port_report_context=PORT_LOCAL_REPORT_DMA;
    memset(port_local_report_state,0,sizeof(port_local_report_state));
    port_renderer_zpass_reset();
}

static void port_gcm_clear_report_table(void)
{
    AcquireSRWLockExclusive(&port_report_table_lock);
    memset(s_report_data, 0, sizeof(s_report_data));
    ReleaseSRWLockExclusive(&port_report_table_lock);
}
