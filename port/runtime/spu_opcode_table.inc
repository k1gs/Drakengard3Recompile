/* Only the top eleven bits select an opcode. Registers, immediates, and
 * PC-relative targets always come from the current local-store word. */
#include "runtime/platform/win32_compat.h"

enum PortOperandFormat {
    PORT_REGISTERS, PORT_SIGNED7, PORT_UNSIGNED7, PORT_UNSIGNED8,
    PORT_SIGNED10, PORT_QUAD_OFFSET, PORT_SIGNED16, PORT_UNSIGNED16,
    PORT_UNSIGNED18, PORT_STOP_CODE, PORT_IMMEDIATE_NONE,
    PORT_ABSOLUTE_QUAD, PORT_RELATIVE_QUAD, PORT_ABSOLUTE_BRANCH, PORT_RELATIVE_BRANCH
};

_Static_assert(SPU_OP_COUNT <= 256, "SPU opcode table needs a wider entry");
static uint8_t port_opcodes[2048];
static INIT_ONCE port_opcodes_once = INIT_ONCE_STATIC_INIT;
#ifdef PORT_SPU_SSE41_SHUFFLE
extern u128 port_spu_shuffle_sse41(u128, u128, u128);
static int port_vector_shuffle;
#endif

static BOOL CALLBACK port_initialize_opcodes(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
    (void)once;
    (void)parameter;
    (void)context;
    for (unsigned prefix = 0; prefix < 2048; ++prefix) {
        spu_ins reference;
        spu_decode1(prefix << 21, 0, &reference);
        port_opcodes[prefix] = (uint8_t)reference.op;
    }
#ifdef PORT_SPU_SSE41_SHUFFLE
    port_vector_shuffle = IsProcessorFeaturePresent(PF_SSE4_1_INSTRUCTIONS_AVAILABLE);
#endif
    return TRUE;
}

static void port_begin_decode(void)
{
    InitOnceExecuteOnce(&port_opcodes_once, port_initialize_opcodes, NULL, NULL);
}

static inline u128 port_interp_shuffle(u128 a, u128 b, u128 selectors)
{
#ifdef PORT_SPU_SSE41_SHUFFLE
    if (port_vector_shuffle) return port_spu_shuffle_sse41(a, b, selectors);
#endif
    return spu_shufb(a, b, selectors);
}

static inline unsigned port_register_index(uint32_t word, unsigned shift)
{
    return (word >> shift) & 127u;
}

static inline int32_t port_decode_immediate(enum PortOperandFormat format, uint32_t word)
{
    switch (format) {
    case PORT_SIGNED7: return sx((word >> 14) & 127u, 7);
    case PORT_UNSIGNED7: return (word >> 14) & 127u;
    case PORT_UNSIGNED8: return (word >> 14) & 255u;
    case PORT_SIGNED10: return sx((word >> 14) & 1023u, 10);
    case PORT_QUAD_OFFSET: return sx((word >> 14) & 1023u, 10) * 16;
    case PORT_SIGNED16: return sx((word >> 7) & 0xffffu, 16);
    case PORT_UNSIGNED16: return (word >> 7) & 0xffffu;
    case PORT_UNSIGNED18: return (word >> 7) & 0x3ffffu;
    case PORT_STOP_CODE: return word & 0x3fffu;
    default: return 0;
    }
}

static inline uint32_t port_decode_target(uint32_t word, uint32_t base, uint32_t mask)
{
    /* LS wraps at 256 KiB. The sign-extended and unsigned displacement have
     * identical low 18 bits after multiplying by four. */
    const uint32_t displacement = (word >> 5) & 0x3fffcu;
    return (base + displacement) & mask;
}
