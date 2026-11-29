#pragma once
#include <stdint.h>

/* Exclusive wall times on the frame clock's FIFO walk. Nested renderer
 * calls charge only the innermost phase. Other threads keep OUTSIDE. */
typedef enum PortFifoPhase {
    PORT_FIFO_OUTSIDE, PORT_FIFO_DISPATCH, PORT_FIFO_LOCK, PORT_FIFO_DRAW,
    PORT_FIFO_VERTICES, PORT_FIFO_RENDER, PORT_FIFO_TEXTURES, PORT_FIFO_FENCE,
    PORT_FIFO_PHASE_COUNT
} PortFifoPhase;

#ifdef __cplusplus
extern "C" {
#endif
extern __declspec(thread) PortFifoPhase port_fifo_current_phase;
PortFifoPhase port_fifo_change_phase(PortFifoPhase phase);
void port_fifo_profile_begin(void);
void port_fifo_profile_end(void);
void port_fifo_profile_print(unsigned presents);
uint64_t port_fifo_profile_ticks(void);
void port_fifo_profile_report_boundary(uint32_t header, uint64_t start);
#ifdef __cplusplus
}
#endif

static inline PortFifoPhase port_fifo_enter(PortFifoPhase phase)
{
    if (port_fifo_current_phase == PORT_FIFO_OUTSIDE)
        return PORT_FIFO_OUTSIDE;
    return port_fifo_change_phase(phase);
}

static inline void port_fifo_leave(PortFifoPhase previous)
{
    if (previous != PORT_FIFO_OUTSIDE)
        port_fifo_change_phase(previous);
}
