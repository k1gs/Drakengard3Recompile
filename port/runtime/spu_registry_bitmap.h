#pragma once
#include <stdatomic.h>
#include <stdint.h>

/* One bit per aligned instruction in the 256 KiB local store. Registration
 * sets the bit before publishing the entry. A set bit still requires lookup
 * by image, including eviction and the DSP's byte-identity checks. */
enum { PORT_SPU_REGISTRY_WORDS = 0x40000 / (4 * 32) };
extern _Atomic uint32_t port_registered_pc[PORT_SPU_REGISTRY_WORDS];

static inline int port_pc_may_be_registered(uint32_t pc)
{
    if ((pc & 3u) || pc >= 0x40000u) return 1;
    return (atomic_load_explicit(&port_registered_pc[pc >> 7], memory_order_relaxed)
            & (1u << ((pc >> 2) & 31u))) != 0;
}
