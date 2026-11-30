/* Only the top eleven bits select an opcode. Registers, immediates, and
 * PC-relative targets always come from the current local-store word. */
#include "runtime/platform/win32_compat.h"

enum PortOperandFormat {
    PORT_REGISTERS, PORT_SIGNED7, PORT_UNSIGNED7, PORT_UNSIGNED8,
    PORT_SIGNED10, PORT_QUAD_OFFSET, PORT_SIGNED16, PORT_UNSIGNED16,
    PORT_UNSIGNED18, PORT_STOP_CODE,
    PORT_ABSOLUTE_QUAD, PORT_RELATIVE_QUAD, PORT_ABSOLUTE_BRANCH, PORT_RELATIVE_BRANCH
};

typedef struct {
    uint8_t op;
    uint8_t format;
} PortOpcode;

_Static_assert(SPU_OP_COUNT <= 256, "SPU opcode table needs a wider entry");
static PortOpcode port_opcodes[2048];
static INIT_ONCE port_opcodes_once = INIT_ONCE_STATIC_INIT;
#ifdef PORT_SPU_SSE41_SHUFFLE
extern u128 port_spu_shuffle_sse41(u128, u128, u128);
static int port_vector_shuffle;
#endif

static enum PortOperandFormat port_operand_format(spu_op op, unsigned prefix)
{
    switch (op) {
    case SPU_word: return PORT_REGISTERS;
    case SPU_stop: return PORT_STOP_CODE;
    case SPU_ila: return PORT_UNSIGNED18;
    case SPU_hbra: case SPU_hbrr: return PORT_UNSIGNED16;
    case SPU_lqa: case SPU_stqa: return PORT_ABSOLUTE_QUAD;
    case SPU_lqr: case SPU_stqr: return PORT_RELATIVE_QUAD;
    case SPU_bra: case SPU_brasl: return PORT_ABSOLUTE_BRANCH;
    case SPU_br: case SPU_brsl: case SPU_brz: case SPU_brnz:
    case SPU_brhz: case SPU_brhnz: return PORT_RELATIVE_BRANCH;
    case SPU_il: return PORT_SIGNED16;
    case SPU_lqd: case SPU_stqd: return PORT_QUAD_OFFSET;
    default: break;
    }
    if (op == spu_dec_ri16(prefix >> 2)) return PORT_UNSIGNED16;
    if (op == spu_dec_ri10(prefix >> 3)) return PORT_SIGNED10;
    if (op == spu_dec_ri8(prefix >> 1)) return PORT_UNSIGNED8;
    if (op == spu_dec_ri7(prefix)) return spu_ri7_unsigned(op) ? PORT_UNSIGNED7 : PORT_SIGNED7;
    return PORT_REGISTERS;
}

static BOOL CALLBACK port_initialize_opcodes(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
    (void)once;
    (void)parameter;
    (void)context;
    for (unsigned prefix = 0; prefix < 2048; ++prefix) {
        spu_ins reference;
        spu_decode1(prefix << 21, 0, &reference);
        port_opcodes[prefix].op = (uint8_t)reference.op;
        port_opcodes[prefix].format = (uint8_t)port_operand_format(reference.op, prefix);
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

static inline spu_ins port_decode_word(uint32_t word, uint32_t pc)
{
    const PortOpcode opcode = port_opcodes[word >> 21];
    spu_ins d = {0};
    d.op = (spu_op)opcode.op;
    d.rt = word & 127u;
    d.ra = (word >> 7) & 127u;
    d.rb = (word >> 14) & 127u;
    d.rc = (word >> 21) & 127u;
    d.ch = d.ra;

    const uint32_t immediate16 = (word >> 7) & 0xffffu;
    /* LS wraps at 256 KiB. The sign-extended and unsigned displacement have
     * identical low 18 bits after multiplying by four. */
    const uint32_t displacement = immediate16 << 2;
    switch (opcode.format) {
    case PORT_SIGNED7: d.imm = sx(d.rb, 7); break;
    case PORT_UNSIGNED7: d.imm = d.rb; break;
    case PORT_UNSIGNED8: d.imm = (word >> 14) & 255u; break;
    case PORT_SIGNED10: d.imm = sx((word >> 14) & 1023u, 10); break;
    case PORT_QUAD_OFFSET: d.imm = sx((word >> 14) & 1023u, 10) * 16; break;
    case PORT_SIGNED16: d.imm = sx(immediate16, 16); break;
    case PORT_UNSIGNED16: d.imm = immediate16; break;
    case PORT_UNSIGNED18: d.imm = (word >> 7) & 0x3ffffu; break;
    case PORT_STOP_CODE: d.imm = word & 0x3fffu; break;
    case PORT_ABSOLUTE_QUAD: d.tgt = displacement & 0x3fff0u; break;
    case PORT_RELATIVE_QUAD: d.tgt = (pc + displacement) & 0x3fff0u; break;
    case PORT_ABSOLUTE_BRANCH: d.tgt = displacement; break;
    case PORT_RELATIVE_BRANCH: d.tgt = (pc + displacement) & 0x3ffffu; break;
    case PORT_REGISTERS: break;
    }
    return d;
}
