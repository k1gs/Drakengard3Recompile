"""FIFO semaphore wait preparation for the GCM compatibility source."""


def prepare_semaphore_wait(text):
    """Dispatch PFIFO semaphore methods in order, including packed packets."""
    start = text.index('            /* NV406E semaphore: OFFSET')
    end = text.index('            int port_flip_boundary = 0;', start)
    if 'getenv("GCM_SEMA_ACQUIRE")' not in text[start:end]:
        raise ValueError('Pinned optional FIFO semaphore wait changed')
    text = text[:start] + text[end:]

    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError('Pinned FIFO semaphore anchor changed: ' + old[:70])
        text = text.replace(old, new)

    replace('static u32 s_sema_offset = 0;', '''/* GET stays at the packet header while an argument is waiting. The FIFO
 * owner retains its method index so earlier arguments run exactly once. */
static volatile LONG port_semaphore_wait_address;
static u32 s_sema_resume_arg;
static int s_sema_waiting;
static u32 s_sema_offset = 0;
static u32 s_be_sema_offset = 0;''')
    replace('static void populate_offset_table(u32 ea, u32 io, u32 size)', '''static volatile LONG64 port_io_map_gen = 1;

unsigned long long port_gcm_io_map_generation(void)
{
    return (unsigned long long)InterlockedCompareExchange64(&port_io_map_gen, 0, 0);
}

static void populate_offset_table(u32 ea, u32 io, u32 size)''')
    replace('''        s_io_address_table[ea_page + i] = (u16)(io_page + i);
        s_ea_address_table[io_page + i] = (u16)(ea_page + i);
    }
}''', '''        s_io_address_table[ea_page + i] = (u16)(io_page + i);
        s_ea_address_table[io_page + i] = (u16)(ea_page + i);
    }
    InterlockedIncrement64(&port_io_map_gen);
}''')
    replace('''        s_io_address_table[ea_page + i] = 0xFFFF;
        s_ea_address_table[io_page + i] = 0xFFFF;
    }
}''', '''        s_io_address_table[ea_page + i] = 0xFFFF;
        s_ea_address_table[io_page + i] = 0xFFFF;
    }
    InterlockedIncrement64(&port_io_map_gen);
}''')
    wait_function = 'void cellGcm_fifo_kick_wait(unsigned ms)'
    replace(wait_function, '#include "rsx/fifo/semaphore_wake.inc"\n\n' + wait_function)
    notification = '    if(!size || !s_gcm_kick_ev) return;'
    replace(notification, '    port_signal_semaphore_store(ea, size);\n' + notification)
    # Recycling command storage does not reset the channel's registers.
    replace('static void port_fifo_wrap_reset(void);',
            'static void port_fifo_wrap_reset(void);\nstatic void port_sema_reset(void);')
    anchor = 'static void port_fifo_wrap_reset(void) { memset(&port_fifo_wrap,0,sizeof(port_fifo_wrap)); }'
    replace(anchor, anchor + '''
static void port_sema_reset(void)
{
    InterlockedExchange(&port_semaphore_wait_address, 0);
    s_sema_offset = 0;
    s_be_sema_offset = 0;
    s_sema_resume_arg = 0;
    s_sema_waiting = 0;
}''')
    init = '    port_fifo_wrap_reset();\n    port_gcm_report_reset();'
    if text.count(init) != 2:
        raise ValueError('Pinned GCM init and shutdown anchors changed')
    text = text.replace(init, '    port_sema_reset();\n' + init)
    replace('if (s_fifo_getoff == last && s_fifo_getoff != put)',
            'if (!s_sema_waiting && s_fifo_getoff == last && s_fifo_getoff != put)')
    # Libgcm installs its handler through the HLE API. A low-level RSX
    # context instead has a driver event queue and runs its own interrupt handler.
    replace('                    rsx_raise_user_cmd(vm_read32(dea));', '''
                    const u32 cause = vm_read32(dea);
                    if (s_user_handler_opd || !s_gcm_syscall_mode)
                        cellGcmQueueUserCommand(cause);
                    else
                        rsx_raise_user_cmd(cause);'''.lstrip('\n'))
    for reset in ('    s_fifo_getoff  = get;', '    s_fifo_getoff=0; s_fifo_calloff=0;'):
        replace(reset, reset + '\n    s_sema_resume_arg = 0;\n    s_sema_waiting = 0;')
    replace('            int port_flip_boundary = 0;\n            for (u32 i = 0; i < count; i++) {',
            '''            int port_flip_boundary = 0;
            for (u32 i = s_sema_resume_arg; i < count; i++) {''')
    insert = '                /* GCM_SET_USER_COMMAND is method 0xEB00'
    replace(insert, '''                if (!(subch == 0 && m == NV4097_DRAW_INDEX_ARRAY))
                    port_renderer_flush_pending_indexed();
                if (subch == 0 && m == 0x64u) {
                    s_sema_offset = vm_read32(dea);
                    continue;
                }
                if (subch == 0 && (m == 0x68u || m == 0x6Cu)) {
                    const u32 address = GCM_LABEL_GUEST_BASE + (s_sema_offset & 0xFFFFu);
                    const u32 value = vm_read32(dea);
                    if (m == 0x6Cu) {
                        port_renderer_submit_for(PORT_QUEUE_SEMAPHORE_6C);
                        vm_write32(address, value);
                    } else {
                        const u32 observed = port_read_semaphore_label(address, value);
                        if (observed != value) {
                            static unsigned waits_logged;
                            if (!s_sema_waiting && waits_logged < 12) {
                                ++waits_logged;
                                fprintf(stderr, "[fifo-semaphore] get=%08X arg=%u label=%08X "
                                        "observed=%08X expected=%08X\\n",
                                        s_fifo_getoff, i, address, observed, value);
                            }
                            s_sema_resume_arg = i;
                            s_sema_waiting = 1;
                            break;
                        }
                        s_sema_waiting = 0;
                    }
                    continue;
                }
''' + insert)
    replace('''                    if (m == 0x50u) port_renderer_submit_for(PORT_QUEUE_REFERENCE_50);
                    if (m == 0x1D70u) port_renderer_submit_for(PORT_QUEUE_SEMAPHORE_1D70);
                    if (m == 0x1D74u) port_renderer_submit_for(PORT_QUEUE_SEMAPHORE_1D74);''',
            '''                    if (m == 0x1D6Cu) s_be_sema_offset = vm_read32(dea);
                    if (m == 0x1D70u) {
                        const u32 raw_val = vm_read32(dea);
                        const u32 swapped = (raw_val & 0xff00ff00u) |
                            ((raw_val >> 16) & 0xffu) | ((raw_val & 0xffu) << 16);
                        port_renderer_submit_1d70(GCM_LABEL_GUEST_BASE + (s_be_sema_offset & 0x00FFFFFFu), swapped);
                        continue;
                    }
                    if (m == 0x50u) port_renderer_submit_for(PORT_QUEUE_REFERENCE_50);
                    if (m == 0x1D74u) port_renderer_submit_for(PORT_QUEUE_SEMAPHORE_1D74);''')
    tail = '            s_fifo_getoff += 4 + count * 4;\n            if (port_flip_boundary)'
    replace(tail, '''            if (s_sema_waiting) {
                why = "semaphore-acquire";
                break;
            }
            s_sema_resume_arg = 0;
''' + tail)
    replace('    /* Walker watchdog.',
            '    port_renderer_flush_pending_indexed();\n\n    /* Walker watchdog.')
    return text
