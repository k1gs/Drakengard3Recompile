/* Compiled beside the interpreter so the original SDK decoder is the oracle. */
static int port_same_instruction(const spu_ins* expected, uint32_t word, uint32_t pc)
{
    if (port_opcodes[word >> 21] != expected->op ||
        port_register_index(word, 0) != expected->rt ||
        port_register_index(word, 7) != expected->ra ||
        port_register_index(word, 7) != expected->ch ||
        port_register_index(word, 14) != expected->rb ||
        port_register_index(word, 21) != expected->rc) return 0;

    const enum PortOperandFormat format = port_step_formats[expected->op];
    switch (format) {
    case PORT_REGISTERS: return 1; /* The handler does not read an immediate or target. */
    case PORT_ABSOLUTE_QUAD: return port_decode_target(word, 0, 0x3fff0u) == expected->tgt;
    case PORT_RELATIVE_QUAD: return port_decode_target(word, pc, 0x3fff0u) == expected->tgt;
    case PORT_ABSOLUTE_BRANCH: return port_decode_target(word, 0, 0x3ffffu) == expected->tgt;
    case PORT_RELATIVE_BRANCH: return port_decode_target(word, pc, 0x3ffffu) == expected->tgt;
    default: return port_decode_immediate(format, word) == expected->imm;
    }
}

int port_check_spu_interpreter_cache(void)
{
    static const uint32_t operands[] = {
        0, 1, 0x7f, 0x80, 0x1fff, 0x2000, 0x3fff, 0x4000,
        0xfffff, 0x100000, 0x1ffffe, 0x1fffff
    };
    static const uint32_t pcs[] = {0, 4, 0x1000, 0x1fffc, 0x3fff0, 0x3fffc};
    uint32_t random = 1;
    unsigned comparisons = 0;
    port_begin_decode();
    for (uint32_t prefix = 0; prefix < 2048; ++prefix) {
        for (unsigned i = 0; i < sizeof(operands) / sizeof(operands[0]) + 8; ++i) {
            random = random * 1664525u + 1013904223u;
            uint32_t low = i < sizeof(operands) / sizeof(operands[0]) ? operands[i] : random & 0x1fffffu;
            uint32_t word = (prefix << 21) | low;
            for (unsigned j = 0; j < sizeof(pcs) / sizeof(pcs[0]); ++j) {
                spu_ins expected;
                spu_decode1(word, pcs[j], &expected);
                if (!port_same_instruction(&expected, word, pcs[j])) {
                    fprintf(stderr, "[compat-check] SPU decode mismatch word=%08X pc=%05X\n", word, pcs[j]);
                    return 1;
                }
                ++comparisons;
            }
        }
    }
    u128 a, b, control;
    for (unsigned lane = 0; lane < 16; ++lane) {
        a._u8[lane] = (uint8_t)(19 + 13 * lane);
        b._u8[lane] = (uint8_t)(255 - 7 * lane);
    }
    for (unsigned selector = 0; selector < 256; ++selector) {
        for (unsigned lane = 0; lane < 16; ++lane) control._u8[lane] = (uint8_t)(selector + lane);
        u128 expected = spu_shufb(a, b, control);
        u128 actual = port_interp_shuffle(a, b, control);
        if (memcmp(&expected, &actual, sizeof(actual))) return 1;
    }
    fprintf(stderr, "[compat-check] SPU opcode and operands: %u word/PC comparisons, 4096 shuffle lanes PASS\n",
            comparisons);
    return 0;
}
