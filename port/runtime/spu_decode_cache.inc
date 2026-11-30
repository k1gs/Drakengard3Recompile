/* Local store is writable, including code. Fetch the instruction for every
 * step and also key its decode by PC for PC-relative branches and loads. */
enum { PORT_DECODE_SLOTS = 256 };
typedef struct {
    uint32_t pc, instruction;
    spu_ins decoded;
} PortDecodeEntry;

typedef struct {
    uint32_t valid[PORT_DECODE_SLOTS / 32];
    PortDecodeEntry entries[PORT_DECODE_SLOTS];
    int vector_shuffle;
} PortDecodeCache;

#ifdef PORT_SPU_SSE41_SHUFFLE
extern u128 port_spu_shuffle_sse41(u128, u128, u128);
#endif

static void port_begin_decode(PortDecodeCache* cache)
{
    memset(cache->valid, 0, sizeof(cache->valid));
#ifdef PORT_SPU_SSE41_SHUFFLE
    cache->vector_shuffle = IsProcessorFeaturePresent(PF_SSE4_1_INSTRUCTIONS_AVAILABLE);
#else
    cache->vector_shuffle = 0;
#endif
}

static inline u128 port_interp_shuffle(const PortDecodeCache* cache, u128 a, u128 b, u128 selectors)
{
#ifdef PORT_SPU_SSE41_SHUFFLE
    if (cache->vector_shuffle) return port_spu_shuffle_sse41(a, b, selectors);
#endif
    return spu_shufb(a, b, selectors);
}

static inline spu_ins port_decode_instruction(PortDecodeCache* cache, uint32_t pc, uint32_t instruction)
{
    unsigned slot = (pc >> 2) & (PORT_DECODE_SLOTS - 1);
    uint32_t bit = 1u << (slot % 32);
    PortDecodeEntry* entry = &cache->entries[slot];
    if (!(cache->valid[slot / 32] & bit) || entry->pc != pc || entry->instruction != instruction) {
        spu_decode1(instruction, pc, &entry->decoded);
        entry->pc = pc;
        entry->instruction = instruction;
        cache->valid[slot / 32] |= bit;
    }
    return entry->decoded;
}

int port_check_spu_interpreter_cache(void)
{
    PortDecodeCache cache;
    port_begin_decode(&cache);
    for (uint32_t op = 0; op < 2048; ++op) {
        uint32_t pc = (op * 4) & 0x3ffu;
        uint32_t word = (op << 21) | ((op * 0x1743u) & 0x1fffffu);
        const uint32_t addresses[] = {pc, pc, pc + 1024, pc, pc};
        const uint32_t words[] = {word, word, word, word ^ 0x781u, word};
        for (unsigned i = 0; i < 5; ++i) {
            spu_ins expected;
            spu_decode1(words[i], addresses[i], &expected);
            const spu_ins actual = port_decode_instruction(&cache, addresses[i], words[i]);
            if (actual.op != expected.op || actual.rt != expected.rt || actual.ra != expected.ra ||
                actual.rb != expected.rb || actual.rc != expected.rc || actual.ch != expected.ch ||
                actual.imm != expected.imm || actual.tgt != expected.tgt) return 1;
        }
    }
    u128 a, b, control;
    for (unsigned i = 0; i < 16; ++i) {
        a._u8[i] = (uint8_t)(19 + 13 * i);
        b._u8[i] = (uint8_t)(255 - i * 7);
    }
    for (unsigned selector = 0; selector < 256; ++selector) {
        for (unsigned lane = 0; lane < 16; ++lane) control._u8[lane] = (uint8_t)(selector + lane);
        u128 expected = spu_shufb(a, b, control);
        u128 actual = port_interp_shuffle(&cache, a, b, control);
        if (memcmp(&expected, &actual, sizeof(actual))) return 1;
    }
    fprintf(stderr, "[compat-check] SPU decode, 2048 patterns, collisions, rewrites, 4096 shuffle lanes, SIMD=%d PASS\n",
            cache.vector_shuffle);
    return 0;
}
