"""Integrate the report-table HLE visibility boundary into generated GCM."""


def prepare(text: str) -> str:
    def once(old: str, new: str, count: int = 1) -> None:
        nonlocal text
        if text.count(old) != count:
            raise ValueError("Pinned report-reader anchor changed: " + old[:100])
        text = text.replace(old, new)

    # Independent of s_gcm_fifo_lock: FIFO can synchronously enter a guest
    # callback while it still owns that lock.
    anchor = "CellGcmReportData* cellGcmGetReportDataAddress(u32 index)"
    helpers = r'''static volatile LONG port_report_get_report_log_count;
static CellGcmReportData* port_report_pointer(u32 index)
{
    AcquireSRWLockExclusive(&port_report_table_lock);
    port_report_pointer_exposed=1;
    CellGcmReportData* result=&s_report_data[index];
    ReleaseSRWLockExclusive(&port_report_table_lock);
    return result;
}
static u64 port_report_timestamp(u32 index)
{
    AcquireSRWLockExclusive(&port_report_table_lock);
    s_report_data[index].timestamp=get_timestamp_ns();
    u64 result=s_report_data[index].timestamp;
    ReleaseSRWLockExclusive(&port_report_table_lock);
    return result;
}
static u32 port_report_value(u32 index)
{
    AcquireSRWLockShared(&port_report_table_lock);
    u32 result=s_report_data[index].value;
    ReleaseSRWLockShared(&port_report_table_lock);
    return result;
}
'''
    once(anchor, helpers + "\n" + anchor)
    once("    return &s_report_data[index];\n}\n\n/* NID: 0x97FC4B73 */",
         "    return port_report_pointer(index);\n}\n\n/* NID: 0x97FC4B73 */")

    old = """    { static int n = 0;
      if (n++ < 8 || (n % 2000) == 0) printf("[cellGcmSys] GetReport(type=%u, index=%u) -> %u%c", type, index,
                          index < CELL_GCM_MAX_REPORT_COUNT ? s_report_data[index].value : 0u, 10); }
    if (index >= CELL_GCM_MAX_REPORT_COUNT) return 0;
    return s_report_data[index].value;
"""
    new = """    if (index >= CELL_GCM_MAX_REPORT_COUNT) {
        LONG n=InterlockedIncrement(&port_report_get_report_log_count);
        if (n <= 8 || (n % 2000) == 0)
            printf("[cellGcmSys] GetReport(type=%u, index=%u) -> %u%c", type, index, 0u, 10);
        return 0;
    }
    u32 result=port_report_value(index);
    LONG n=InterlockedIncrement(&port_report_get_report_log_count);
    if (n <= 8 || (n % 2000) == 0)
        printf("[cellGcmSys] GetReport(type=%u, index=%u) -> %u%c", type, index, result, 10);
    return result;
"""
    once(old, new)
    once("    s_report_data[index].timestamp = get_timestamp_ns();\n"
         "    return s_report_data[index].timestamp;",
         "    return port_report_timestamp(index);", 2)
    once("    return &s_report_data[index];\n}\n\n/* Get report value at index with location */",
         "    return port_report_pointer(index);\n}\n\n/* Get report value at index with location */")
    once("    return s_report_data[index].value;\n}\n\n/* ---------------------------------------------------------------------------\n * VRAM upload registry",
         "    return port_report_value(index);\n}\n\n/* ---------------------------------------------------------------------------\n * VRAM upload registry")
    return text
