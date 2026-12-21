"""Preserve a registered SPURS command stream across workload wake signals."""


def prepare(text):
    def once(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError('Pinned jobchain source changed: ' + old[:90])
        text = text.replace(old, new)

    once('} s_jobchains[MAX_JOBCHAINS];', r'''} s_jobchains[MAX_JOBCHAINS];
static u32 s_jc_cursor[MAX_JOBCHAINS],s_jc_return[MAX_JOBCHAINS];
static int s_jc_pending[MAX_JOBCHAINS];
static int s_jc_worker_live[MAX_JOBCHAINS];
static int s_jc_sync_ready[MAX_JOBCHAINS];
static SRWLOCK s_jc_state_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_jc_wake_cv[MAX_JOBCHAINS];
static CONDITION_VARIABLE s_jc_done_cv[MAX_JOBCHAINS];
static volatile LONG s_jc_pool_mode = -1;
static volatile LONG s_jc_trace_mode = -1;
static volatile LONG s_jc_delay_cached = -1;
static int port_jc_pool_enabled(void) {
    LONG m = s_jc_pool_mode;
    if (m < 0) {
        const char* e = getenv("PORT_SPURS_JC_POOL");
        m = (!e || !*e || strcmp(e, "0") != 0) ? 1 : 0;
        InterlockedExchange(&s_jc_pool_mode, m);
    }
    return m != 0;
}
static int port_jc_trace_enabled(void) {
    LONG m = s_jc_trace_mode;
    if (m < 0) {
        m = getenv("PORT_JC_TRACE") ? 1 : 0;
        InterlockedExchange(&s_jc_trace_mode, m);
    }
    return m != 0;
}
static unsigned port_jc_delay_ms(void) {
    LONG m = s_jc_delay_cached;
    if (m < 0) {
        const char* e = getenv("SPURS_JC_DELAY");
        m = (e && *e) ? (LONG)atoi(e) : 0;
        if (m < 0) m = 0;
        InterlockedExchange(&s_jc_delay_cached, m);
    }
    return (unsigned)m;
}
static void jc_lock_state(void) { AcquireSRWLockExclusive(&s_jc_state_lock); }
static void jc_unlock_state(void) { ReleaseSRWLockExclusive(&s_jc_state_lock); }
static void jc_ensure_slot_sync(int slot) {
    if (!s_jc_sync_ready[slot]) {
        InitializeConditionVariable(&s_jc_wake_cv[slot]);
        InitializeConditionVariable(&s_jc_done_cv[slot]);
        s_jc_sync_ready[slot] = 1;
    }
}
''')
    once('            s_jobchains[i].run_count = 0;',
         '            jc_lock_state();\n'
         '            jc_ensure_slot_sync(i);\n'
         '            while (s_jobchains[i].running)\n'
         '                SleepConditionVariableSRW(&s_jc_done_cv[i], &s_jc_state_lock, INFINITE, 0);\n'
         '            s_jobchains[i].run_count = 0;\n'
         '            s_jc_cursor[i]=entry_ea;s_jc_return[i]=0;s_jc_pending[i]=0;\n'
         '            jc_unlock_state();')
    start = text.index('static void jc_execute(')
    end = text.index('static DWORD WINAPI jc_thread(', start)
    body = text[start:end]
    body = body.replace('static void jc_execute(', 'static int jc_execute(', 1)
    old = '    u32 pc = entry_ea, ret_pc = 0;'
    if body.count(old) != 1:
        raise ValueError('Pinned jobchain entry changed')
    body = body.replace(old, '''    int slot=-1;
    for(int i=0;i<MAX_JOBCHAINS;i++) if(s_jobchains[i].jc_ea==jc_ea) { slot=i;break; }
    if(slot<0) abort();
    u32 pc=s_jc_cursor[slot],ret_pc=s_jc_return[slot];
    (void)entry_ea;''')
    body = body.replace('return;', 'return 0;')
    old = '''                if(port_jc_end_hook) port_jc_end_hook(jc_ea,pc);'''
    if body.count(old) != 1:
        raise ValueError('Pinned jobchain END hook changed')
    body = body.replace(old, '''                s_jc_cursor[slot]=pc;s_jc_return[slot]=ret_pc;
                if(port_jc_end_hook) port_jc_end_hook(jc_ea,pc);''')
    old = '                return 0;\n            }\n            if (ext == (7 | (14 << 3)))'
    if body.count(old) != 1:
        raise ValueError('Pinned jobchain END return changed')
    body = body.replace(old, '                return 1;\n            }\n            if (ext == (7 | (14 << 3)))')
    old='           jc_ea, jobs);\n}'
    if body.count(old)!=1:
        raise ValueError('Pinned jobchain malformed-stream exit changed')
    body=body.replace(old,'           jc_ea, jobs);\n    return 0;\n}')
    text = text[:start] + body + text[end:]
    start = text.index('static DWORD WINAPI jc_thread(')
    end = text.index('/* cellSpursRunJobChain --', start)
    text = text[:start] + r'''static DWORD WINAPI jc_thread(LPVOID p)
{
    int slot=(int)(intptr_t)p;
    ULONG_PTR stack_lo=0, stack_hi=0;
    GetCurrentThreadStackLimits(&stack_lo, &stack_hi);
    extern void spu_coh_forget_range(uintptr_t, uintptr_t);
    for(;;) {
        jc_lock_state();
        while(!s_jobchains[slot].running)
            SleepConditionVariableSRW(&s_jc_wake_cv[slot], &s_jc_state_lock, INFINITE, 0);
        jc_unlock_state();
        unsigned delay=port_jc_delay_ms();
        if(delay) Sleep(delay);
        for(;;) {
            jc_lock_state();
            s_jc_pending[slot]=0;
            u32 entry_ea=s_jobchains[slot].entry_ea;
            u32 jc_ea=s_jobchains[slot].jc_ea;
            u32 size_desc=s_jobchains[slot].size_desc;
            jc_unlock_state();
            int ended=jc_execute(entry_ea, jc_ea, size_desc);
            jc_lock_state();
            /* An END is a published idle tail, not permission to replay the
             * already consumed prefix. A signal received while retiring must
             * re-read that very tail, which the PPU may now have replaced. */
            if(ended && s_jobchains[slot].running && s_jc_pending[slot] &&
               vm_read64(s_jc_cursor[slot])!=127ull) {
                jc_unlock_state();continue;
            }
            if(port_jc_trace_enabled()) fprintf(stderr,"[JC] worker end chain=%08X runs=%d cursor=%08X\n",
                s_jobchains[slot].jc_ea,s_jobchains[slot].run_count,s_jc_cursor[slot]);
            s_jc_pending[slot]=0;s_jobchains[slot].running=0;
            WakeAllConditionVariable(&s_jc_done_cv[slot]);
            int keep_alive=port_jc_pool_enabled();
            if(!keep_alive) s_jc_worker_live[slot]=0;
            jc_unlock_state();
            spu_coh_forget_range((uintptr_t)stack_lo, (uintptr_t)stack_hi);
            if(!keep_alive) return 0;
            break;
        }
    }
}

''' + text[end:]
    old = '''        /* Coalesce: a chain already being walked must not start twice. */
        if (_InterlockedCompareExchange(&s_jobchains[i].running, 1, 0) == 0) {
            HANDLE th = CreateThread(NULL, 1u << 20, jc_thread, (LPVOID)(intptr_t)i, 0, NULL);
            if (th) CloseHandle(th);
            else s_jobchains[i].running = 0;
        }'''
    once(old, '''        /* Serialize signal publication with worker retirement. */
        jc_lock_state();
        jc_ensure_slot_sync(i);
        s_jc_pending[i]=1;
        int wake=0, launch=0;
        if(!s_jobchains[i].running) {
            s_jobchains[i].running=1;
            if(s_jc_worker_live[i]) wake=1;
            else { s_jc_worker_live[i]=1; launch=1; }
        }
        jc_unlock_state();
        if(wake) {
            WakeConditionVariable(&s_jc_wake_cv[i]);
        } else if(launch) {
            HANDLE th=CreateThread(NULL,1u<<20,jc_thread,(LPVOID)(intptr_t)i,0,NULL);
            if(th) CloseHandle(th);
            else {
                jc_lock_state();
                s_jc_worker_live[i]=0;s_jobchains[i].running=0;
                WakeAllConditionVariable(&s_jc_done_cv[i]);
                jc_unlock_state();
                return CELL_SPURS_CORE_ERROR_AGAIN;
            }
        }''')
    once('            s_jobchains[i].running = 0;   /* stop the walker; Join can now succeed */',
         '            jc_lock_state();\n'
         '            jc_ensure_slot_sync(i);\n'
         '            s_jc_pending[i] = 0;\n'
         '            s_jobchains[i].running = 0;   /* stop the walker; Join can now succeed */\n'
         '            WakeAllConditionVariable(&s_jc_done_cv[i]);\n'
         '            jc_unlock_state();')
    old_join = '''        while (s_jobchains[i].running) {
#ifdef _WIN32
            Sleep(0);
#else
            usleep(0);
#endif
        }'''
    once(old_join, '''        jc_lock_state();
        jc_ensure_slot_sync(i);
        while (s_jobchains[i].running)
            SleepConditionVariableSRW(&s_jc_done_cv[i], &s_jc_state_lock, INFINITE, 0);
        jc_unlock_state();''')
    return text
