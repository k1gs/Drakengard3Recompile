#pragma once

/* The FIFO consumer that requires the work submitted so far to be complete. */
typedef enum {
    PORT_QUEUE_PRESENT,
    PORT_QUEUE_SEMAPHORE_1D70,
    PORT_QUEUE_SEMAPHORE_1D74,
    PORT_QUEUE_REFERENCE_50,
    PORT_QUEUE_SEMAPHORE_6C,
    PORT_QUEUE_ZPASS,
    PORT_QUEUE_COPY,
    PORT_QUEUE_DISPLAY,
    PORT_QUEUE_OTHER,
    PORT_QUEUE_CAUSES
} PortQueueCause;

void port_renderer_submit_for(PortQueueCause cause);
void port_renderer_submit_pending(void);
void port_renderer_submit_1d70(unsigned int guest_ea, unsigned int value);
void port_renderer_flush_pending_indexed(void);
unsigned long long port_gcm_io_map_generation(void);
