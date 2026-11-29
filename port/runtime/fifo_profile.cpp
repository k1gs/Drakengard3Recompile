#include "fifo_profile.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>

__declspec(thread) PortFifoPhase port_fifo_current_phase = PORT_FIFO_OUTSIDE;

namespace {
// Only the frame clock starts a measurement window or publishes its sums.
uint64_t previous_tick;
std::array<uint64_t, PORT_FIFO_PHASE_COUNT> ticks{};
struct Boundary {
    uint32_t header;
    unsigned calls;
    uint64_t ticks;
};
std::array<Boundary, 65> boundaries{};  // Last bin counts overflow.
unsigned used;
}

extern "C" uint64_t port_fifo_profile_ticks()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

extern "C" PortFifoPhase port_fifo_change_phase(PortFifoPhase phase)
{
    const PortFifoPhase previous = port_fifo_current_phase;
    const uint64_t now = port_fifo_profile_ticks();
    ticks[previous] += now - previous_tick;
    previous_tick = now;
    port_fifo_current_phase = phase;
    return previous;
}

extern "C" void port_fifo_profile_begin()
{
    previous_tick = port_fifo_profile_ticks();
    port_fifo_current_phase = PORT_FIFO_DISPATCH;
}

extern "C" void port_fifo_profile_end()
{
    port_fifo_change_phase(PORT_FIFO_OUTSIDE);
}

extern "C" void port_fifo_profile_report_boundary(uint32_t header, uint64_t start)
{
    const uint64_t elapsed = port_fifo_profile_ticks() - start;
    unsigned i = 0;
    while (i < used && boundaries[i].header != header)
        ++i;
    if (i == used && used < boundaries.size() - 1) {
        boundaries[used++].header = header;
    }
    ++boundaries[i].calls;
    boundaries[i].ticks += elapsed;
}

extern "C" void port_fifo_profile_print(unsigned presents)
{
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    const double ms = 1000.0 / frequency.QuadPart;
    std::fprintf(stderr, "[fifo-time] presents=%u dispatch_ms=%.3f lock_ms=%.3f draw_ms=%.3f "
                 "vertices_ms=%.3f render_ms=%.3f textures_ms=%.3f fence_ms=%.3f\n",
                 presents, ticks[PORT_FIFO_DISPATCH] * ms, ticks[PORT_FIFO_LOCK] * ms,
                 ticks[PORT_FIFO_DRAW] * ms, ticks[PORT_FIFO_VERTICES] * ms, ticks[PORT_FIFO_RENDER] * ms,
                 ticks[PORT_FIFO_TEXTURES] * ms, ticks[PORT_FIFO_FENCE] * ms);
    std::sort(boundaries.begin(), boundaries.begin() + used,
              [](const Boundary& a, const Boundary& b) { return a.ticks > b.ticks; });
    for (unsigned i = 0; i < used; ++i)
        std::fprintf(stderr, "[fifo-report-boundary] header=%08X groups=%u ms=%.3f\n",
                     boundaries[i].header, boundaries[i].calls, boundaries[i].ticks * ms);
    if (boundaries.back().calls)
        std::fprintf(stderr, "[fifo-report-boundary] overflow groups=%u ms=%.3f\n",
                     boundaries.back().calls, boundaries.back().ticks * ms);
    boundaries = {};
    used = 0;
    ticks.fill(0);
}
