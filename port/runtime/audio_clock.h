#pragma once
#include <stdint.h>

/* A device wake may free several guest blocks. Maintain the guest clock and
 * discard accumulated wall-clock lateness without advancing the guest ring.
 * A low device queue can trim the period by at most 1/64 for clock drift. */
static inline int64_t port_audio_next_period(int64_t due, int64_t now, int64_t period, int padding)
{
    if (now - due >= period / 2) due = now;
    const int64_t correction = padding >= 0 && padding < 256 ? period / 64 : 0;
    return due + period - correction;
}
