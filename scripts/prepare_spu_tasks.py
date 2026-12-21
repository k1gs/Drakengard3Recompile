"""Prepare SPURS workload dispatch and pin asynchronous task arguments."""
from prepare_jobchains import prepare as prepare_jobchains
from compat_source import resolve_local_includes, write_if_changed


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Pinned task dispatch source changed: ' + old[:90])
    return text.replace(old, new)


def workload(text):
    # O(1) 512-bucket hash index for the SPU workload registry (avoids ~100-entry
    # linear scans on every synchronous jobchain job and async task dispatch).
    reg_hash = '''static spu_workload_entry s_registry[SPU_WORKLOAD_MAX];
static unsigned           s_registry_count = 0;
#define PORT_SPU_REG_BUCKETS 512u
static int                s_port_reg_buckets[PORT_SPU_REG_BUCKETS];
static int                s_port_reg_next[SPU_WORKLOAD_MAX];
static int                s_port_reg_ready = 0;

static unsigned port_spu_reg_bucket(uint64_t fp)
{
    uint64_t x = fp ^ (fp >> 33);
    x *= 0xff51afd7ed558ccdULL;
    x ^= (x >> 33);
    return (unsigned)(x & (PORT_SPU_REG_BUCKETS - 1u));
}

static void port_spu_reg_init(void)
{
    if (s_port_reg_ready) return;
    for (unsigned i = 0; i < PORT_SPU_REG_BUCKETS; i++)
        s_port_reg_buckets[i] = -1;
    s_port_reg_ready = 1;
}

static int port_spu_reg_lookup(uint64_t fp)
{
    if (!s_port_reg_ready) return -1;
    for (int i = s_port_reg_buckets[port_spu_reg_bucket(fp)]; i >= 0; i = s_port_reg_next[i])
        if (s_registry[i].fp == fp) return i;
    return -1;
}'''
    text = once(text, '''static spu_workload_entry s_registry[SPU_WORKLOAD_MAX];
static unsigned           s_registry_count = 0;''', reg_hash)
    text = once(text, '''    s_registry[s_registry_count].fp       = fingerprint;
    s_registry[s_registry_count].fn       = fn;
    s_registry[s_registry_count].image_id = image_id;
    s_registry[s_registry_count].name     = name;
    s_registry_count++;''', '''    port_spu_reg_init();
    unsigned slot = s_registry_count;
    s_registry[slot].fp       = fingerprint;
    s_registry[slot].fn       = fn;
    s_registry[slot].image_id = image_id;
    s_registry[slot].name     = name;
    unsigned b = port_spu_reg_bucket(fingerprint);
    s_port_reg_next[slot] = s_port_reg_buckets[b];
    s_port_reg_buckets[b] = (int)slot;
    s_registry_count++;''')
    text = once(text, '''spu_lifted_entry_fn spu_workload_find(uint64_t fingerprint)
{
    for (unsigned i = 0; i < s_registry_count; i++)
        if (s_registry[i].fp == fingerprint)
            return s_registry[i].fn;
    return NULL;
}

spu_lifted_entry_fn spu_workload_find_img(uint64_t fingerprint, int* image_id_out)
{
    for (unsigned i = 0; i < s_registry_count; i++)
        if (s_registry[i].fp == fingerprint) {
            if (image_id_out) *image_id_out = s_registry[i].image_id;
            return s_registry[i].fn;
        }
    if (image_id_out) *image_id_out = 0;
    return NULL;
}''', '''spu_lifted_entry_fn spu_workload_find(uint64_t fingerprint)
{
    int i = port_spu_reg_lookup(fingerprint);
    return i >= 0 ? s_registry[i].fn : NULL;
}

spu_lifted_entry_fn spu_workload_find_img(uint64_t fingerprint, int* image_id_out)
{
    int i = port_spu_reg_lookup(fingerprint);
    if (i >= 0) {
        if (image_id_out) *image_id_out = s_registry[i].image_id;
        return s_registry[i].fn;
    }
    if (image_id_out) *image_id_out = 0;
    return NULL;
}''')
    linear_scan = '''    for (unsigned i = 0; i < s_registry_count; i++)
        if (s_registry[i].fp == fp) { fn = s_registry[i].fn; image_id = s_registry[i].image_id; break; }'''
    if text.count(linear_scan) != 3:
        raise ValueError(f'Expected 3 SPU registry linear scans, got {text.count(linear_scan)}')
    text = text.replace(linear_scan, '''    { int _ri = port_spu_reg_lookup(fp);
      if (_ri >= 0) { fn = s_registry[_ri].fn; image_id = s_registry[_ri].image_id; } }''')

    # A chain can run the same binary from many distinct job descriptors.
    # Validate the binary's current bytes before reusing its fingerprint.
    job_lookup = '''int spu_workload_dispatch_job(const uint8_t* image, uint32_t image_size,
                              uint32_t job_ea, uint32_t job_desc_size)
{
    if (!image || image_size == 0) return 0;

    uint64_t fp = spu_workload_fingerprint(image, image_size);'''
    text = once(text, job_lookup, job_lookup.replace('spu_workload_fingerprint(',
                                                     'port_spu_image_fingerprint('))
    text = once(text, 'typedef struct {\n    const uint8_t*      image;',
        'typedef struct spu_async_job {\n    const uint8_t*      image;')
    text = once(text, '} spu_async_job;',
        '    uint8_t taskinfo[48];\n    uint8_t from_pool;\n    struct spu_async_job* pool_next;\n} spu_async_job;')
    text = once(text, 'static void ts_unlock(void) { InterlockedExchange(&s_ts_lock, 0); }',
        'static void ts_unlock(void) { InterlockedExchange(&s_ts_lock, 0); }\n'
        'void port_taskset_lock(void) { ts_lock(); }\nvoid port_taskset_unlock(void) { ts_unlock(); }')
    text = once(text, 'spu_workload_dispatch_async(vm_base + elf, (uint32_t)sz, ctx);',
        'port_dispatch_task_locked(vm_base + elf, (uint32_t)sz, ctx, taskset_ea, t);')
    text = once(text, 'int spu_workload_dispatch_async(const uint8_t* image, uint32_t image_size,\n                                uint32_t args_ea)',
        'static int dispatch_async(const uint8_t* image, uint32_t image_size,\n                                uint32_t args_ea, uint32_t taskset_ea, uint32_t taskid)')
    old = '''static int dispatch_async(const uint8_t* image, uint32_t image_size,
                                uint32_t args_ea, uint32_t taskset_ea, uint32_t taskid)
{
    if (!image || image_size == 0) return 0;

    uint64_t fp = spu_workload_fingerprint(image, image_size);'''
    helper = '''static uint64_t port_async_image_fingerprint(const void* image, size_t size) {
    return port_spu_image_fingerprint(image,size);
}

'''
    text = once(text, old, helper+old.replace(
        'uint64_t fp = spu_workload_fingerprint(image, image_size);',
        'uint64_t fp = port_async_image_fingerprint(image, image_size);'))
    old = '''    { extern uint32_t g_ydkj_real_taskset_ea, g_ydkj_real_taskid;
      j->taskset_ea = g_ydkj_real_taskset_ea; j->taskid = g_ydkj_real_taskid; }'''
    new = '''    j->taskset_ea = taskset_ea; j->taskid = taskid;
    if (taskset_ea) {
        extern uint8_t* vm_base;
        if (taskid >= 128) port_task_dispatch_blocker("invalid task slot");
        memcpy(j->taskinfo, vm_base + taskset_ea + 0x80 + 0x30 * taskid, 48);
        uint32_t elf = ((uint32_t)j->taskinfo[0x14]<<24) | ((uint32_t)j->taskinfo[0x15]<<16)
                     | ((uint32_t)j->taskinfo[0x16]<<8) | j->taskinfo[0x17];
        if ((elf & ~7u) != (uint32_t)(image-vm_base)) port_task_dispatch_blocker("ELF/TaskInfo mismatch at enqueue");
        uint8_t* run = ts_running(taskset_ea);
        uint8_t mask = (uint8_t)(0x80u >> (taskid & 7));
        if (!run) port_task_dispatch_blocker("taskset running table exhausted");
        if (run[taskid/8] & mask) { free(j); return 1; }
        if (j->image_id == 42) {
            uint32_t queue = ((uint32_t)j->taskinfo[0]<<24) | ((uint32_t)j->taskinfo[1]<<16)
                           | ((uint32_t)j->taskinfo[2]<<8) | j->taskinfo[3];
            port_lf_register_consumer(queue, taskset_ea, taskid);
        }
        run[taskid/8] |= mask;
        vm_base[taskset_ea + 0x20 + taskid/8] &= (uint8_t)~mask;
        static unsigned trace_count;
        if (trace_count++ < 16) {
            uint32_t a[4];
            for (unsigned k=0;k<4;k++) a[k]=((uint32_t)j->taskinfo[4*k]<<24)
                |((uint32_t)j->taskinfo[4*k+1]<<16)|((uint32_t)j->taskinfo[4*k+2]<<8)|j->taskinfo[4*k+3];
            fprintf(stderr,"[task-enqueue] image=%d taskset=%08X slot=%u elf=%08X args=%08X %08X %08X %08X\\n",
                j->image_id,taskset_ea,taskid,elf,a[0],a[1],a[2],a[3]);
        }
    }'''
    text = once(text, old, new)
    anchor='            int32_t rc = spu_run_lifted_job_abi(j->fn, ls, j->args_ea, j->image_id,'
    text = once(text,anchor,
        '            port_task_result_trace(0,j->image_id,j->taskset_ea,j->taskid,j->taskinfo,ls,0);\n'+anchor)
    anchor='            fprintf(stderr, "[spu_workload] async image=%d RETURNED rc=%d "'
    text = once(text,anchor,
        '            port_task_result_trace(1,j->image_id,j->taskset_ea,j->taskid,j->taskinfo,ls,rc);\n'+anchor)
    # Auto-scheduled tasks use the same claim operation as CreateTask.
    text = once(text, '        run[t / 8] |= m;\n        fprintf(stderr, "[taskset] start task',
        '        fprintf(stderr, "[taskset] start task')
    text = once(text, '                    spurs_pm_build_context(ls, j->taskset_ea, j->taskid, 0, 0);',
        '                    spurs_pm_build_context(ls, j->taskset_ea, j->taskid, 0, 0);\n'
        '                    /* Preserve enqueue-time args/ELF/context; keep the builder full LS pattern. */\n'
        '                    memcpy(ls + 0x2780, j->taskinfo, 32);')
    # Persistent worker pool & reusable per-worker 256 KiB scratch LS.
    pool_helpers = r'''
#ifdef _WIN32
static _Thread_local unsigned long long s_port_wait_exit_ms;
static _Thread_local uint8_t* s_port_worker_ls;
static _Thread_local int s_port_worker_ls_busy;
static SRWLOCK s_port_pool_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_port_pool_cv = CONDITION_VARIABLE_INIT;
static spu_async_job* s_port_pool_head;
static spu_async_job* s_port_pool_tail;
static spu_async_job* s_port_pool_free;
static unsigned s_port_pool_queued;
static unsigned s_port_pool_idle;
static unsigned s_port_pool_workers;
static volatile LONG s_port_pool_mode = -1;
enum { PORT_SPURS_POOL_MAX_WORKERS = 128u };

static int port_spurs_pool_enabled(void)
{
    LONG m = s_port_pool_mode;
    if (m < 0) {
        const char* e = getenv("PORT_SPURS_WORKER_POOL");
        m = (!e || !*e || strcmp(e, "0") != 0) ? 1 : 0;
        InterlockedExchange(&s_port_pool_mode, m);
    }
    return m != 0;
}

static spu_async_job* port_spu_alloc_job(void)
{
    if (!port_spurs_pool_enabled())
        return (spu_async_job*)malloc(sizeof(spu_async_job));
    AcquireSRWLockExclusive(&s_port_pool_lock);
    spu_async_job* j = s_port_pool_free;
    if (j) s_port_pool_free = j->pool_next;
    ReleaseSRWLockExclusive(&s_port_pool_lock);
    if (!j) j = (spu_async_job*)malloc(sizeof(spu_async_job));
    if (j) {
        j->from_pool = 1;
        j->pool_next = NULL;
    }
    return j;
}

static void port_spu_free_job(spu_async_job* j)
{
    if (!j) return;
    if (!j->from_pool) {
        free(j);
        return;
    }
    AcquireSRWLockExclusive(&s_port_pool_lock);
    j->pool_next = s_port_pool_free;
    s_port_pool_free = j;
    ReleaseSRWLockExclusive(&s_port_pool_lock);
}

static uint8_t* port_spu_alloc_temp_ls(void)
{
    if (s_port_worker_ls && !s_port_worker_ls_busy) {
        s_port_worker_ls_busy = 1;
        memset(s_port_worker_ls, 0, SPU_LS_SIZE);
        return s_port_worker_ls;
    }
    return (uint8_t*)calloc(1, SPU_LS_SIZE);
}

static void port_spu_free_temp_ls(uint8_t* ls)
{
    if (!ls) return;
    if (ls == s_port_worker_ls) {
        s_port_worker_ls_busy = 0;
        return;
    }
    free(ls);
}

static void spu_async_run(spu_async_job* j);

static DWORD WINAPI port_spu_pool_worker(LPVOID unused)
{
    (void)unused;
    { ULONG g = 256 * 1024; SetThreadStackGuarantee(&g); }
    ULONG_PTR stack_lo = 0, stack_hi = 0;
    GetCurrentThreadStackLimits(&stack_lo, &stack_hi);
    s_port_worker_ls = (uint8_t*)malloc(SPU_LS_SIZE);
    s_port_worker_ls_busy = 0;
    extern void spu_coh_forget_range(uintptr_t, uintptr_t);
    for (;;) {
        AcquireSRWLockExclusive(&s_port_pool_lock);
        while (!s_port_pool_head) {
            s_port_pool_idle++;
            SleepConditionVariableSRW(&s_port_pool_cv, &s_port_pool_lock, INFINITE, 0);
            s_port_pool_idle--;
        }
        spu_async_job* j = s_port_pool_head;
        s_port_pool_head = j->pool_next;
        if (!s_port_pool_head) s_port_pool_tail = NULL;
        s_port_pool_queued--;
        ReleaseSRWLockExclusive(&s_port_pool_lock);
        j->pool_next = NULL;
        spu_async_run(j);
        s_port_wait_exit_ms = 0;
        spu_coh_forget_range((uintptr_t)stack_lo, (uintptr_t)stack_hi);
    }
}

static int port_spu_pool_submit(spu_async_job* j)
{
    if (!port_spurs_pool_enabled()) {
        j->from_pool = 0;
        HANDLE th = CreateThread(NULL, 256u << 20, spu_async_thread, j,
                                 STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!th) return 0;
        CloseHandle(th);
        return 1;
    }
    int spawn = 0;
    int overflow = 0;
    AcquireSRWLockExclusive(&s_port_pool_lock);
    if (s_port_pool_idle == 0 && s_port_pool_workers >= PORT_SPURS_POOL_MAX_WORKERS) {
        overflow = 1;
    } else {
        j->from_pool = 1;
        j->pool_next = NULL;
        if (s_port_pool_tail) s_port_pool_tail->pool_next = j;
        else s_port_pool_head = j;
        s_port_pool_tail = j;
        s_port_pool_queued++;
        if (s_port_pool_idle < s_port_pool_queued &&
            s_port_pool_workers < PORT_SPURS_POOL_MAX_WORKERS) {
            s_port_pool_workers++;
            spawn = 1;
        }
    }
    ReleaseSRWLockExclusive(&s_port_pool_lock);
    if (overflow) {
        j->from_pool = 0;
        HANDLE th = CreateThread(NULL, 256u << 20, spu_async_thread, j,
                                 STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!th) return 0;
        CloseHandle(th);
        return 1;
    }
    WakeConditionVariable(&s_port_pool_cv);
    if (spawn) {
        HANDLE th = CreateThread(NULL, 256u << 20, port_spu_pool_worker, NULL,
                                 STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!th) {
            int empty_pool = 0;
            AcquireSRWLockExclusive(&s_port_pool_lock);
            s_port_pool_workers--;
            if (s_port_pool_workers == 0 && s_port_pool_head) {
                /* Remove unserviced job if this was the sole worker attempt. */
                spu_async_job* prev = NULL;
                spu_async_job* cur = s_port_pool_head;
                while (cur && cur != j) { prev = cur; cur = cur->pool_next; }
                if (cur == j) {
                    if (prev) prev->pool_next = j->pool_next;
                    else s_port_pool_head = j->pool_next;
                    if (s_port_pool_tail == j) s_port_pool_tail = prev;
                    s_port_pool_queued--;
                    j->pool_next = NULL;
                    empty_pool = 1;
                }
            }
            ReleaseSRWLockExclusive(&s_port_pool_lock);
            if (empty_pool) return 0;
        } else {
            CloseHandle(th);
        }
    }
    return 1;
}
#endif
'''
    text = once(text, 'static void spu_async_run(spu_async_job* j)\n{',
        'static DWORD WINAPI spu_async_thread(LPVOID p);\n' + pool_helpers +
        '\nstatic void spu_async_run(spu_async_job* j)\n{')
    text = once(text, '    } else {\n        ls = (uint8_t*)calloc(1, SPU_LS_SIZE);\n    }',
        '    } else {\n#ifdef _WIN32\n        ls = port_spu_alloc_temp_ls();\n#else\n        ls = (uint8_t*)calloc(1, SPU_LS_SIZE);\n#endif\n    }')
    text = once(text, '                free(ls); free(j); return;',
        '#ifdef _WIN32\n                port_spu_free_temp_ls(ls); port_spu_free_job(j); return;\n#else\n                free(ls); free(j); return;\n#endif')
    text = once(text, '        if (!ts_slot) free(ls);',
        '#ifdef _WIN32\n        if (!ts_slot) port_spu_free_temp_ls(ls);\n#else\n        if (!ts_slot) free(ls);\n#endif')
    text = once(text, '    free(j);\n}',
        '#ifdef _WIN32\n    port_spu_free_job(j);\n#else\n    free(j);\n#endif\n}')
    text = once(text, '    spu_async_job* j = (spu_async_job*)malloc(sizeof(*j));',
        '#ifdef _WIN32\n    spu_async_job* j = port_spu_alloc_job();\n#else\n    spu_async_job* j = (spu_async_job*)malloc(sizeof(*j));\n#endif')
    text = once(text, '    HANDLE th = CreateThread(NULL, 256u << 20, spu_async_thread, j,\n'
                      '                             STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);\n'
                      '    if (!th) { free(j); return 0; }\n'
                      '    CloseHandle(th);   /* detached */',
        '    if (!port_spu_pool_submit(j)) {\n'
        '        if (taskset_ea) port_task_dispatch_blocker("SPURS worker dispatch failed");\n'
        '        port_spu_free_job(j);\n'
        '        return 0;\n'
        '    }')
    text = once(text, '    static _Thread_local unsigned long long s_wait_exit_ms;',
        '    /* Reuse file-scope TLS stamped/cleared on worker thread job boundary. */')
    text = text.replace('s_wait_exit_ms', 's_port_wait_exit_ms')
    # Gate per-task hot-path log storms behind ps3_log_verbose().
    text = once(text,
        '        fprintf(stderr, "[taskset] start task %u of taskset 0x%08X elf=0x%08X "\n'
        '                        "(after task %u exited)\\n", t, taskset_ea, elf, done_task);',
        '        if (ps3_log_verbose())\n'
        '            fprintf(stderr, "[taskset] start task %u of taskset 0x%08X elf=0x%08X "\n'
        '                            "(after task %u exited)\\n", t, taskset_ea, elf, done_task);')
    text = once(text,
        '                    fprintf(stderr, "[taskset] built SpursTasksetContext image=%d "\n'
        '                            "taskset=0x%08X task=%u\\n", j->image_id,\n'
        '                            j->taskset_ea, j->taskid); fflush(stderr);',
        '                    if (ps3_log_verbose()) {\n'
        '                        fprintf(stderr, "[taskset] built SpursTasksetContext image=%d "\n'
        '                                "taskset=0x%08X task=%u\\n", j->image_id,\n'
        '                                j->taskset_ea, j->taskid); fflush(stderr);\n'
        '                    }')
    text = once(text,
        '            fprintf(stderr, "[spu_workload] async image=%d RETURNED rc=%d "\n'
        '                    "(job ran to completion, did not loop)\\n", j->image_id, rc);',
        '            if (ps3_log_verbose())\n'
        '                fprintf(stderr, "[spu_workload] async image=%d RETURNED rc=%d "\n'
        '                        "(job ran to completion, did not loop)\\n", j->image_id, rc);')
    text = once(text,
        '    fprintf(stderr,\n'
        '        "[spu_workload] dispatch HIT (async) fp=0x%016llX args=0x%08X image=%d -> spawning thread\\n",\n'
        '        (unsigned long long)fp, args_ea, image_id);',
        '    if (ps3_log_verbose())\n'
        '        fprintf(stderr,\n'
        '            "[spu_workload] dispatch HIT (async) fp=0x%016llX args=0x%08X image=%d -> spawning thread\\n",\n'
        '            (unsigned long long)fp, args_ea, image_id);')
    # Also free leaked j on the already-running task slot path (uses pool free).
    text = once(text, 'if (run[taskid/8] & mask) { free(j); return 1; }',
        'if (run[taskid/8] & mask) {\n#ifdef _WIN32\n            port_spu_free_job(j);\n#else\n            free(j);\n#endif\n            return 1;\n        }')
    text += '''
/* Task callers hold the taskset lock through slot allocation and enqueue. */
int port_dispatch_task_locked(const uint8_t* image, uint32_t size, uint32_t args,
                              uint32_t taskset, uint32_t taskid) {
    int result=dispatch_async(image,size,args,taskset,taskid);
    if (!result) port_task_dispatch_blocker("task enqueue failed");
    return result;
}
int spu_workload_dispatch_async(const uint8_t* image, uint32_t size, uint32_t args) {
    return dispatch_async(image,size,args,0,0);
}
/* The fixture exercises the same identity path as the real async dispatcher. */
uint64_t port_spu_async_contract_fingerprint(const void* image, size_t size) {
    return port_async_image_fingerprint(image,size);
}
'''
    return ('#include <stdint.h>\n#include <stddef.h>\n'
        'uint64_t port_spu_image_fingerprint(const void*,size_t);\n'
        'void port_task_result_trace(int,int,uint32_t,uint32_t,const uint8_t*,const uint8_t*,int);\n'
        'void port_lf_register_consumer(uint32_t,uint32_t,uint32_t);\n'
        'void port_task_dispatch_blocker(const char*);\n'
        'int port_dispatch_task_locked(const uint8_t*,uint32_t,uint32_t,uint32_t,uint32_t);\n') + text


def prepare_job_local_store(sdk, output):
    source = sdk / 'runtime/spu/spurs_job.c'
    text = source.read_text(encoding='utf-8')
    # The context owns a zeroed local store for the entire synchronous call.
    # Stage the binary, DMA inputs and descriptor directly into that store.
    text = once(text, '''    uint8_t* ls = (uint8_t*)calloc(1, SPU_LS_SIZE);
    if (!ls) return -1;''', '''    spu_context ctx;
    spu_context_init(&ctx, 0);
    uint8_t* ls = ctx.ls;''')
    text = once(text, '''    spu_context ctx;
    spu_context_init(&ctx, 0);
    ctx.image_id = image_id;
    memcpy(ctx.ls, ls, SPU_LS_SIZE);''', '    ctx.image_id = image_id;')
    text = once(text, '    free(ls);\n    return 0;', '    return 0;')
    write_if_changed(output / 'spurs_job_compat.c', resolve_local_includes(text, source, sdk))


def prepare_spurs(sdk, output):
    prepare_job_local_store(sdk, output)
    source = sdk / 'libs/spurs/cellSpurs.c'
    text = source.read_text(encoding='utf-8')
    # The taskset argument is a guest BE doubleword, not a host struct field.
    # The SDK stubs discarded it twice, so task CRTs read their allocator at EA 0.
    text = once(text, '    (void)attr;\n    return cellSpursCreateTaskset(spurs, taskset, 0, NULL, 0);', r'''    uint32_t ea=(uint32_t)(uintptr_t)attr;
    if(!ea) return CELL_SPURS_TASK_ERROR_NULL_POINTER;
    if(ea & 7) return CELL_SPURS_TASK_ERROR_ALIGN;
    if(vm_read32(ea)!=1) return CELL_SPURS_TASK_ERROR_INVAL;
    uint64_t args=vm_read64(ea+8);
    if(getenv("PORT_TASK_RESULT_TRACE"))
        fprintf(stderr,"[taskset-args] taskset=%08X args=%016llX\n",
            (uint32_t)(uintptr_t)taskset,(unsigned long long)args);
    return cellSpursCreateTaskset(spurs,taskset,args,
        (const u8*)(uintptr_t)(ea+16),vm_read32(ea+24));''')
    begin=text.index('    (void)sdkVersion; (void)argTaskset; (void)priority; (void)maxContention;',
                     text.index('s32 _cellSpursTasksetAttributeInitialize('))
    end=text.index('\n}',begin)
    text=text[:begin]+r'''    uint32_t ea=(uint32_t)(uintptr_t)attr;
    uint32_t priorities=(uint32_t)priority;
    if(!ea || !priorities) return CELL_SPURS_TASK_ERROR_NULL_POINTER;
    if(ea & 7) return CELL_SPURS_TASK_ERROR_ALIGN;
    for(unsigned i=0;i<8;i++)
        if(vm_base[priorities+i]>15) return CELL_SPURS_TASK_ERROR_INVAL;
    uint8_t saved_priority[8];
    memcpy(saved_priority,vm_base+priorities,8);
    memset(vm_base+ea,0,512); // CellSpursTasksetAttribute, including reserved bytes.
    vm_write32(ea,revision);
    vm_write32(ea+4,sdkVersion);
    vm_write64(ea+8,argTaskset);
    memcpy(vm_base+ea+16,saved_priority,8);
    vm_write32(ea+24,maxContention);
    vm_write32(ea+32,6400);
    return CELL_OK;'''+text[end:]
    # Job return is not an application user-event. The upstream broadcast of
    # monotonically increasing job indices into every attached queue corrupts
    # Drakengard's event-helper slot array (job 321 clears resource table slot 0).
    # Real SPU send_event already routes through the bound port in lv2_register.
    start=text.index('/* SPURS_EVENT_D3=<n>: probe.')
    end=text.index('static void jc_execute(',start)
    removed=text[start:end]
    if removed.count('static void jc_signal_done(')!=1 or 's_spurs_event_queue[i]' not in removed:
        raise ValueError('Pinned synthetic job-completion body changed')
    text=text[:start]+text[end:]
    text=once(text,'static void jc_execute(',
        'void (*port_jc_end_hook)(u32,u32)=0; /* Isolated native regression seam. */\nstatic void jc_execute(')
    for old in ('            jc_signal_done(jc_ea, idx);\n',
                '                if (jobs) jc_signal_done(jc_ea, jobs - 1);\n',
                '    jc_signal_done(s_jobchains[slot].jc_ea, -1);\n'):
        text=once(text,old,'')
    start=text.index('            /* Signal per JOB, not per lap.')
    end=text.index('            pc += 8; continue;',start)
    text=text[:start]+text[end:]
    start=text.index('    /* Tell the application the chain is done.')
    end=text.index('    return 0;',start)
    text=text[:start]+text[end:]
    text = once(text, '    u32 free_slot = CELL_SPURS_MAX_TASK;',
        '    port_taskset_lock();\n    u32 free_slot = CELL_SPURS_MAX_TASK;')
    text = once(text, '        s_jobchains[i].run_count++;',
        '        s_jobchains[i].run_count++;\n'
        '        if(port_jc_trace_enabled() && s_jobchains[i].run_count<=512)\n'
        '            fprintf(stderr,"[JC] %s chain=%08X run=%d running=%ld entry=%08X cmd=%016llX\\n",\n'
        '                who,(u32)jc_ea,s_jobchains[i].run_count,(long)s_jobchains[i].running,\n'
        '                s_jobchains[i].entry_ea,(unsigned long long)vm_read64(s_jobchains[i].entry_ea));')
    text = once(text, '    s_jobchains[slot].running = 0;',
        '    if(port_jc_trace_enabled()) fprintf(stderr,"[JC] worker end chain=%08X runs=%d\\n",\n'
        '        s_jobchains[slot].jc_ea,s_jobchains[slot].run_count);\n'
        '    s_jobchains[slot].running = 0;')
    text = once(text, '                printf("[cellSpurs] chain 0x%08X: END after %d job(s)\\n", jc_ea, jobs);',
        '                if(port_jc_trace_enabled()) fprintf(stderr,"[JC] END chain=%08X pc=%08X jobs=%d reread=%016llX\\n",\n'
        '                    jc_ea,pc,jobs,(unsigned long long)vm_read64(pc));\n'
        '                if(port_jc_end_hook) port_jc_end_hook(jc_ea,pc);\n'
        '                if (ps3_log_verbose()) printf("[cellSpurs] chain 0x%08X: END after %d job(s)\\n", jc_ea, jobs);')
    text = once(text,
        '            printf("[cellSpurs] CreateTask(id=%u, entry=%p, arg=%08X %08X %08X %08X"\n'
        '                   " ctx=0x%08X lsp=%08X %08X %08X %08X)\\n",',
        '            if (ps3_log_verbose())\n'
        '                printf("[cellSpurs] CreateTask(id=%u, entry=%p, arg=%08X %08X %08X %08X"\n'
        '                       " ctx=0x%08X lsp=%08X %08X %08X %08X)\\n",')
    text = once(text,
        '    printf("[cellSpurs] _SendSignal(taskset=0x%08X id=%u)\\n", taskset_ea, taskId);',
        '    if (ps3_log_verbose()) printf("[cellSpurs] _SendSignal(taskset=0x%08X id=%u)\\n", taskset_ea, taskId);')
    text=prepare_jobchains(text)
    text = once(text, '                    spu_workload_dispatch_async(host_elf, (uint32_t)sz,\n                                                (uint32_t)(uintptr_t)context);',
        '                    if (!port_dispatch_task_locked(host_elf, (uint32_t)sz,\n'
        '                                                (uint32_t)(uintptr_t)context, taskset_ea, i))\n'
        '                        port_task_dispatch_blocker("task image not dispatched");')
    text = once(text, '            return CELL_OK;\n        }\n    }\n\n    fprintf(stderr, "[cellSpurs] CreateTask:',
        '            port_taskset_unlock();\n            return CELL_OK;\n        }\n    }\n\n    port_taskset_unlock();\n    fprintf(stderr, "[cellSpurs] CreateTask:')
    text = resolve_local_includes(text, source, sdk)
    text = ('#include <stdint.h>\nvoid port_taskset_lock(void);\nvoid port_taskset_unlock(void);\n'
        'void port_task_dispatch_blocker(const char*);\n'
        'int port_dispatch_task_locked(const uint8_t*,uint32_t,uint32_t,uint32_t,uint32_t);\n') + text
    target = output / 'cellSpurs_compat.c'
    if not target.exists() or target.read_text(encoding='utf-8') != text:
        target.write_text(text, encoding='utf-8')
