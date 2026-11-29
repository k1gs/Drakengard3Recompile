/* CPU contract: report readers cannot observe a slot before publication. */
typedef struct {
    HANDLE started;
    HANDLE finished;
    u32 slot;
    u32 value;
    volatile LONG result;
} PortZpassReaderThread;

static DWORD WINAPI port_zpass_reader_thread(void* opaque)
{
    PortZpassReaderThread* t=(PortZpassReaderThread*)opaque;
    SetEvent(t->started);
    u32 value=cellGcmGetReport(1,t->slot);
    t->result=(LONG)(value==t->value);
    SetEvent(t->finished);
    return 0;
}

int port_check_zpass_reader_visibility(void)
{
    const u32 slot=PORT_LOCAL_REPORT_COUNT-2;
    const u32 published=0x13579BDFu;
    int ok=1, defer_rejected=0;
    HANDLE started=NULL,finished=NULL,thread=NULL;
    CellGcmReportData* direct=NULL;
    CellGcmReportData* located=NULL;
    PortZpassReaderThread state={0};

    started=CreateEventA(NULL,TRUE,FALSE,NULL);
    finished=CreateEventA(NULL,TRUE,FALSE,NULL);
    if(!started || !finished) { ok=0; goto cleanup; }

    AcquireSRWLockExclusive(&port_report_table_lock);
    port_gcm_report_publish(slot,0x1111222233334444ull,0x2468ACE0u);
    state.started=started;state.finished=finished;state.slot=slot;state.value=published;
    thread=CreateThread(NULL,0,port_zpass_reader_thread,&state,0,NULL);
    if(!thread || WaitForSingleObject(started,1000)!=WAIT_OBJECT_0 ||
       WaitForSingleObject(finished,25)!=WAIT_TIMEOUT) ok=0;
    /* The reader is blocked on the table lock; publish the distinguishing
     * value while this same lock is held, then make it visible on release. */
    port_gcm_report_publish(slot,0xAAAABBBBCCCCDDDDull,published);
    ReleaseSRWLockExclusive(&port_report_table_lock);
    if(thread && (WaitForSingleObject(finished,2000)!=WAIT_OBJECT_0 ||
                  state.result!=1)) ok=0;

    direct=cellGcmGetReportDataAddress(slot);
    located=cellGcmGetReportDataAddressLocation(slot,CELL_GCM_LOCATION_LOCAL);
    ok &= direct==&s_report_data[slot] && located==direct &&
          direct->value==published && port_report_pointer_exposed;
    ok &= cellGcmGetReportDataAddress(CELL_GCM_MAX_REPORT_COUNT)==NULL;
    ok &= cellGcmGetReportDataAddressLocation(CELL_GCM_MAX_REPORT_COUNT,
                                               CELL_GCM_LOCATION_MAIN)==NULL;
    ok &= cellGcmGetReport(1,CELL_GCM_MAX_REPORT_COUNT)==0;
    /* Existing data does not make a deferred query legal after pointer
     * exposure; this call owns/releases the table lock internally. */
    defer_rejected=port_gcm_defer_report(slot)==0;
    ok &= defer_rejected;
    AcquireSRWLockExclusive(&port_report_table_lock);
    port_gcm_report_publish(slot,0xAAAABBBBCCCCDDDEull,published+1);
    ReleaseSRWLockExclusive(&port_report_table_lock);
    ok &= direct && direct->value==published+1;

cleanup:
    if(thread) {
        if (WaitForSingleObject(thread,2000)!=WAIT_OBJECT_0)
            abort(); /* The stack and the events still belong to the reader. */
        CloseHandle(thread);
    }
    if(started)CloseHandle(started);
    if(finished)CloseHandle(finished);
    fprintf(stderr,"[compat-check] ZPASS readers visibility=%d pointer=%d defer-rejected=%d\n",
        ok,direct==&s_report_data[slot],defer_rejected);
    return ok;
}

int port_check_defer_gpu_report(u32 slot)
{
    return port_gcm_defer_report(slot);
}

int port_check_zpass_index_header(u32 header, u32 primitive)
{
    return port_gcm_continues_reports(header, primitive);
}

typedef struct {
    u32 calls;
    u32 first[3], count[3];
    int triangles;
} PortIndexPacketWitness;

static void port_observe_index_packet(void* context, u32 primitive, u32 first, u32 count)
{
    PortIndexPacketWitness* observed = context;
    if (observed->calls < 3) {
        observed->first[observed->calls] = first;
        observed->count[observed->calls] = count;
    }
    ++observed->calls;
    observed->triangles &= primitive == RSX_PRIMITIVE_TRIANGLES;
}

int port_check_zpass_index_packet(void)
{
    const u32 fifo = 0x40000000u;
    port_gcm_contract_begin(fifo);
    PortIndexPacketWitness observed = {0};
    observed.triangles = 1;
    rsx_backend backend = {0};
    backend.userdata = &observed;
    backend.draw_indexed = port_observe_index_packet;
    rsx_set_backend(&backend);

    const u32 words[] = {
        (1u << 18) | NV4097_SET_BEGIN_END, RSX_PRIMITIVE_TRIANGLES,
        0x40081824u, (251u << 24) | 7u, (35u << 24) | 259u,
        0x00081824u, (2u << 24) | 401u, (5u << 24) | 404u,
    };
    for (unsigned i = 0; i < sizeof(words) / sizeof(*words); ++i)
        vm_write32(fifo + 4 * i, words[i]);
    vm_write32(GCM_CONTROL_GUEST_ADDR, 20);
    cellGcm_rsx_process_fifo();
    int first_pair = port_gcm_contract_get() == 20 && observed.calls == 2;
    vm_write32(GCM_CONTROL_GUEST_ADDR, sizeof(words));
    cellGcm_rsx_process_fifo();
    rsx_set_backend(NULL);
    int ok = first_pair && observed.calls == 3 && observed.triangles &&
             port_gcm_contract_get() == sizeof(words) &&
             observed.first[0] == 7 && observed.count[0] == 252 &&
             observed.first[1] == 259 && observed.count[1] == 36 &&
             observed.first[2] == 401 && observed.count[2] == 3;
    fprintf(stderr, "[compat-check] indexed FIFO repeated and incrementing packets draws=%u %s\n",
            observed.calls, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

void port_check_finish_gpu_reports(void)
{
    port_gcm_finish_reports();
}
