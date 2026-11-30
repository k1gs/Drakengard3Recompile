#pragma once
#include "audio_clock.h"

typedef struct {
    HANDLE waitable;
    int64_t frequency, period, next;
} PortAudioTimer;

typedef struct {
    int64_t last, shortest, longest;
    unsigned full, empty;
    uint64_t mixed_blocks, accepted_frames;
} PortAudioTiming;

static PortAudioTimer port_audio_timer_start(void)
{
    LARGE_INTEGER frequency, now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    PortAudioTimer timer = {0};
    timer.frequency = frequency.QuadPart;
    timer.period = (frequency.QuadPart * CELL_AUDIO_BLOCK_SAMPLES + CELL_AUDIO_SAMPLE_RATE / 2)
                 / CELL_AUDIO_SAMPLE_RATE;
    timer.next = now.QuadPart;
    timer.waitable = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                           TIMER_MODIFY_STATE | SYNCHRONIZE);
    if (!timer.waitable) timer.waitable = CreateWaitableTimerW(NULL, FALSE, NULL);
    return timer;
}

static void port_audio_timer_stop(PortAudioTimer* timer)
{
    if (timer->waitable) CloseHandle(timer->waitable);
}

static void port_audio_sleep_until(const PortAudioTimer* timer, int64_t now)
{
    LARGE_INTEGER relative;
    const int64_t duration = (timer->next - now) * 10000000 / timer->frequency;
    relative.QuadPart = duration > 0 ? -duration : -1;
    if (timer->waitable && SetWaitableTimer(timer->waitable, &relative, 0, NULL, NULL, FALSE)) {
        // Recheck both shutdown and the deadline even if the timer fails.
        if (WaitForSingleObject(timer->waitable, 10) != WAIT_FAILED) return;
    }
    Sleep(1);
}

static void port_audio_note_period(PortAudioTiming* timing, int64_t now, int padding)
{
    if (timing->last) {
        const int64_t ticks = now - timing->last;
        if (!timing->shortest || ticks < timing->shortest) timing->shortest = ticks;
        if (ticks > timing->longest) timing->longest = ticks;
    }
    timing->last = now;
    if (padding == 0) timing->empty++;
}

static void port_audio_report_timing(PortAudioTiming* timing, int64_t frequency)
{
    fprintf(stderr, "[audio-clock] interval_us=%lld..%lld empty_device=%u full_waits=%u mixed_blocks=%llu accepted_frames=%llu\n",
            (long long)(timing->shortest * 1000000 / frequency),
            (long long)(timing->longest * 1000000 / frequency), timing->empty, timing->full,
            (unsigned long long)timing->mixed_blocks, (unsigned long long)timing->accepted_frames);
    timing->shortest = timing->longest = 0;
    timing->full = timing->empty = 0;
}
