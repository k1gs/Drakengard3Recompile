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
    report = '                n = z = 0; d0 = g_audio_dropped; t0 = now;'
    if source.count(report) != 1:
        raise ValueError('Pinned Windows cellAudio statistics changed')
    source = source.replace(report, '                port_audio_report_timing(&timing, timer.frequency);\n' + report)
    exit_log = '    printf("[cellAudio] Mixing thread stopped\\n");'
    source = source.replace(exit_log, '    port_audio_timer_stop(&timer);\n' + exit_log, 1)
    write_if_changed(output / 'cellAudio_compat.c', resolve_local_includes(source, path, sdk))
