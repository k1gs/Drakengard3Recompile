#include "spu_helpers.h"
#include "spu_shuffle.h"
#include <smmintrin.h>
#include <windows.h>

static __m128i __vectorcall __attribute__((target("sse4.1")))
shuffle_sse41(__m128i a, __m128i b, __m128i selectors)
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

__m128i __vectorcall port_spu_shuffle_vector(__m128i a, __m128i b, __m128i selectors)
{
    static volatile LONG implementation;
    LONG current = ReadAcquire(&implementation);
    if (!current) {
        current = IsProcessorFeaturePresent(PF_SSE4_1_INSTRUCTIONS_AVAILABLE) ? 1 : -1;
        WriteRelease(&implementation, current);
    }
    if (current > 0)
        return shuffle_sse41(a, b, selectors);

    u128 left, right, control;
    memcpy(&left, &a, sizeof(left));
    memcpy(&right, &b, sizeof(right));
    memcpy(&control, &selectors, sizeof(control));
    const u128 out = spu_shufb(left, right, control);
    __m128i result;
    memcpy(&result, &out, sizeof(result));
    return result;
}
