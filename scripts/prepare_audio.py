"""Keep one guest audio period per block on the Windows output path."""
from compat_source import resolve_local_includes, write_if_changed


def prepare(sdk, output):
    path = sdk / 'libs/audio/cellAudio.c'
    source = path.read_text(encoding='utf-8')
    mix = 'static void audio_mix_one_block(void)'
    slot = '        float* src = port->buffer + block_offset;'
    if source.count(mix) != 1 or source.count(slot) != 1:
        raise ValueError('Pinned cellAudio ring read changed')
    source = source.replace(mix, '#include "runtime/audio_ring_profile.h"\n' + mix)
    source = source.replace(slot, slot + '\n        port_audio_profile_ring((unsigned)p, port, block_idx);')

    # Muting the device must keep its clock and all guest mixer work active.
    start = '    s_wasapi_client->lpVtbl->Start(s_wasapi_client);'
    flags = 'static UINT32               s_wasapi_buf_frames = 0;'
    if source.count(start) != 1 or source.count(flags) != 1:
        raise ValueError('Pinned WASAPI startup changed')
    source = source.replace(flags, flags + '\nstatic DWORD s_wasapi_submit_flags;')
    source = source.replace(start, '''    const char* silent = getenv("PORT_AUDIO_OUTPUT_SILENT");
    s_wasapi_submit_flags = silent && strcmp(silent, "1") == 0 ? AUDCLNT_BUFFERFLAGS_SILENT : 0;
    if (s_wasapi_submit_flags) fprintf(stderr, "[cellAudio] WASAPI output muted\\n");
''' + start)

    # Expose the number of frames actually handed to the Windows device.
    wasapi = source.index('static void audio_backend_submit(const float* stereo_samples, u32 num_samples)\n'
                          '{\n    if (!s_wasapi_render) return;')
    finish = source.index('#endif /* AUDIO_BACKEND_WASAPI */', wasapi)
    section = source[wasapi:finish]
    changes = (
        ('static void audio_backend_submit(', 'static u32 audio_backend_submit('),
        ('if (!s_wasapi_render) return;', 'if (!s_wasapi_render) return 0;'),
        ('if (num_samples == 0) return;', 'if (num_samples == 0) return 0;'),
        ('        s_wasapi_render->lpVtbl->ReleaseBuffer(s_wasapi_render, num_samples, 0);\n    }',
         '        hr = s_wasapi_render->lpVtbl->ReleaseBuffer(s_wasapi_render, num_samples, s_wasapi_submit_flags);\n'
         '        if (SUCCEEDED(hr)) return num_samples;\n    }\n    return 0;'),
    )
    for old, new in changes:
        if section.count(old) != 1:
            raise ValueError('Pinned WASAPI submission changed: ' + old)
        section = section.replace(old, new)
    source = source[:wasapi] + section + source[finish:]

    begin = source.index('    /* Pace to the device clock.')
    end = source.index('        /* Mix and submit one block */', begin)
    if source[begin:end].count('const int room = audio_backend_room();') != 1:
        raise ValueError('Pinned Windows cellAudio period loop changed')
    source = source[:begin] + '''    PortAudioTimer timer = port_audio_timer_start();
    PortAudioTiming timing = {0};
    const int measure = getenv("AUDIO_RATE") != NULL;
    while (s_mix_thread_running) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (now.QuadPart < timer.next) {
            port_audio_sleep_until(&timer, now.QuadPart);
            continue;
        }
        const int room = audio_backend_room();
        if (room >= 0 && room < CELL_AUDIO_BLOCK_SAMPLES) {
            if (measure) timing.full++;
            audio_backend_wait();
            continue;
        }
        int padding = -1;
#if AUDIO_BACKEND_WASAPI
        if (room >= 0) padding = (int)s_wasapi_buf_frames - room;
#endif
        if (measure) port_audio_note_period(&timing, now.QuadPart, padding);
        timer.next = port_audio_next_period(timer.next, now.QuadPart, timer.period, padding);
''' + source[end:]
    scope = '#ifdef _WIN32\nstatic unsigned __stdcall audio_mix_thread_func'
    if source.count(scope) != 1:
        raise ValueError('Pinned Windows cellAudio thread changed')
    source = source.replace(scope, '#ifdef _WIN32\n#include "runtime/audio_timer_win.h"\n'
                            'static unsigned __stdcall audio_mix_thread_func')
    submit = ('        audio_backend_submit(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);\n'
              '        /* AUDIO_RATE=1: blocks mixed vs real time, and frames dropped. */')
    if source.count(submit) != 1:
        raise ValueError('Pinned Windows cellAudio submission changed')
    source = source.replace(submit, '''#if AUDIO_BACKEND_WASAPI
        const u32 accepted = audio_backend_submit(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
        if (measure) timing.accepted_frames += accepted;
#else
        audio_backend_submit(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
#endif
        if (measure) timing.mixed_blocks++;
        /* AUDIO_RATE=1: blocks mixed vs real time, and frames dropped. */''')
    report = '                n = z = 0; d0 = g_audio_dropped; t0 = now;'
    if source.count(report) != 1:
        raise ValueError('Pinned Windows cellAudio statistics changed')
    source = source.replace(report, '                port_audio_report_timing(&timing, timer.frequency);\n' + report)
    exit_log = '    printf("[cellAudio] Mixing thread stopped\\n");'
    source = source.replace(exit_log, '    port_audio_timer_stop(&timer);\n' + exit_log, 1)
    write_if_changed(output / 'cellAudio_compat.c', resolve_local_includes(source, path, sdk))
