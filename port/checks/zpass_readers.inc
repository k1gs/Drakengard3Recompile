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

void port_check_finish_gpu_reports(void)
{
    port_gcm_finish_reports();
}
