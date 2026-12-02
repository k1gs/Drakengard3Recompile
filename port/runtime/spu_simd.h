#pragma once

#include "spu_helpers.h"
#include <smmintrin.h>
#include <windows.h>

#define PORT_SPU_SIMD __attribute__((target("ssse3,sse4.1")))

static inline int port_spu_simd_available(void)
{
    static volatile LONG cached;
    LONG available = ReadAcquire(&cached);
    if (available == 0) {
        available = IsProcessorFeaturePresent(PF_SSSE3_INSTRUCTIONS_AVAILABLE) &&
                    IsProcessorFeaturePresent(PF_SSE4_1_INSTRUCTIONS_AVAILABLE) ? 1 : -1;
        WriteRelease(&cached, available);
    }
    return available > 0;
}

static inline PORT_SPU_SIMD __m128i
port_spu_shuffle_sse41(__m128i a, __m128i b, __m128i selectors)
{
    /* SPU_W maps within each word by XOR with 3. Each selector stays in its
     * output lane, so only the low bits of its source index need remapping. */
    const __m128i index = _mm_xor_si128(selectors, _mm_set1_epi8(3));
    const __m128i source_b = _mm_slli_epi64(selectors, 3);
    const __m128i selected = _mm_blendv_epi8(
        _mm_shuffle_epi8(a, index), _mm_shuffle_epi8(b, index), source_b);

    /* With bit 7 set, signed selectors -64..-33 fill with FF,
     * -32..-1 fill with 80, and all others fill with zero. */
    const __m128i fill_ff = _mm_cmpgt_epi8(selectors, _mm_set1_epi8(-65));
    const __m128i fill_80 = _mm_cmpgt_epi8(selectors, _mm_set1_epi8(-33));
    const __m128i fill = _mm_blendv_epi8(fill_ff, _mm_set1_epi8(-128), fill_80);
    return _mm_blendv_epi8(selected, fill, selectors);
}

/* Host byte j holds guest byte (j ^ 3) in each big-endian word. */
static inline PORT_SPU_SIMD __m128i port_spu_guest_byte_indices(void)
{
    return _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

static inline PORT_SPU_SIMD u128 port_spu_simd_rotate(u128 value, uint32_t count)
{
    const __m128i guest = _mm_add_epi8(port_spu_guest_byte_indices(), _mm_set1_epi8(count & 15u));
    /* PSHUFB uses the low nibble, which also wraps the rotated index at 16. */
    const __m128i selectors = _mm_xor_si128(guest, _mm_set1_epi8(3));
    __m128i data;
    memcpy(&data, &value, sizeof(data));
    data = _mm_shuffle_epi8(data, selectors);
    memcpy(&value, &data, sizeof(value));
    return value;
}

static inline PORT_SPU_SIMD u128 port_spu_simd_byte_control(uint32_t address, int displacement)
{
    const __m128i guest = port_spu_guest_byte_indices();
    const __m128i insert = _mm_cmpeq_epi8(guest, _mm_set1_epi8((address + (uint32_t)displacement) & 15u));
    /* CBD keeps every byte of the second input except the selected destination,
     * which takes byte 3 (the low byte of the preferred word) from the first. */
    const __m128i selectors = _mm_blendv_epi8(_mm_or_si128(guest, _mm_set1_epi8(16)),
                                              _mm_set1_epi8(3), insert);
    u128 result;
    memcpy(&result, &selectors, sizeof(result));
    return result;
}

static inline PORT_SPU_SIMD u128 port_spu_simd_shuffle(u128 a, u128 b, u128 selectors)
{
    __m128i left, right, control;
    memcpy(&left, &a, sizeof(left));
    memcpy(&right, &b, sizeof(right));
    memcpy(&control, &selectors, sizeof(control));
    const __m128i data = port_spu_shuffle_sse41(left, right, control);
    u128 result;
    memcpy(&result, &data, sizeof(result));
    return result;
}

static inline PORT_SPU_SIMD u128 port_spu_simd_rotqby(u128 value, u128 shift)
{
    return port_spu_simd_rotate(value, shift._u32[0]);
}

static inline PORT_SPU_SIMD u128 port_spu_simd_cbd(u128 address, int displacement)
{
    return port_spu_simd_byte_control(address._u32[0], displacement);
}
