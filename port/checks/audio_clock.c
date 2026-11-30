#include "runtime/audio_clock.h"
#include <stdio.h>

int port_check_audio_clock(void)
{
    // Synthetic QPC ticks at 48 MHz. One guest block lasts 256,000 ticks.
    const int64_t period = 256000;
    const int64_t start = period * 10;
    int64_t due = start;
    for (int i = 0; i < 1000; ++i)
        due = port_audio_next_period(due, due + 1000, period, 512);
    const int steady = due == start + 1000 * period;
    const int64_t late = due + 5 * period;
    const int no_burst = port_audio_next_period(due, late, period, 512) == late + period;
    const int drift = port_audio_next_period(due, due, period, 64) == due + period - period / 64;
    const int no_device = port_audio_next_period(due, due, period, -1) == due + period;
    const int ok = steady && no_burst && drift && no_device;
    fprintf(stderr, "[compat-check] audio clock steady=%d late=%d low_queue=%d no_device=%d\n",
            steady, no_burst, drift, no_device);
    return ok ? 0 : 1;
}
