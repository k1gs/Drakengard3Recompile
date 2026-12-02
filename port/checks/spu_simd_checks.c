#include "runtime/spu_simd.h"
#include <stdio.h>

static u128 test_bytes(unsigned base, unsigned stride)
{
    u128 result;
    for (unsigned lane = 0; lane < 16; ++lane)
        result._u8[lane] = (uint8_t)(base + lane * stride);
    return result;
}

int port_check_spu_simd_ops(void)
{
    if (!port_spu_simd_available()) {
        fprintf(stderr, "[compat-check] CPU uses baseline SPU byte operations\n");
        return 0;
    }

    const u128 left = test_bytes(19, 13);
    const u128 right = test_bytes(255, 7);
    for (unsigned low = 0; low < 256; ++low) {
        const uint32_t address = 0xffffff00u | low;
        const u128 shift = spu_pref_u32(address);
        const u128 rotated = port_spu_simd_rotate(left, address);
        const u128 expected = spu_rotqby(left, shift);
        if (memcmp(&rotated, &expected, sizeof(expected)) != 0) {
            fprintf(stderr, "[compat-check] SIMD rotate mismatch at %08X\n", address);
            return 1;
        }
        for (int displacement = -64; displacement <= 63; ++displacement) {
            const u128 control = port_spu_simd_byte_control(address, displacement);
            const u128 oracle = spu_cbd_pos((int)((address + (uint32_t)displacement) & 15u));
            if (memcmp(&control, &oracle, sizeof(oracle)) != 0) {
                fprintf(stderr, "[compat-check] SIMD byte insert control mismatch at %08X %+d\n",
                        address, displacement);
                return 1;
            }
        }
        const u128 selectors = test_bytes(low, 1);
        const u128 shuffled = port_spu_simd_shuffle(left, right, selectors);
        const u128 oracle = spu_shufb(left, right, selectors);
        if (memcmp(&shuffled, &oracle, sizeof(oracle)) != 0) {
            fprintf(stderr, "[compat-check] SIMD shuffle mismatch for selectors starting at %02X\n", low);
            return 1;
        }
    }
    fprintf(stderr, "[compat-check] SIMD rotate, byte insert control and shuffle PASS\n");
    return 0;
}
