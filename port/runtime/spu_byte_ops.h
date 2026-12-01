#pragma once

#include "spu_helpers.h"

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif

static inline u128 port_spu_rotate_bytes(u128 value, uint32_t count)
{
#if defined(_M_X64) || defined(__x86_64__)
    __m128i words;
    memcpy(&words, &value, sizeof(words));
    switch (count & 12u) {
    case 4:  words = _mm_shuffle_epi32(words, _MM_SHUFFLE(0, 3, 2, 1)); break;
    case 8:  words = _mm_shuffle_epi32(words, _MM_SHUFFLE(1, 0, 3, 2)); break;
    case 12: words = _mm_shuffle_epi32(words, _MM_SHUFFLE(2, 1, 0, 3)); break;
    }

    /* The most significant byte comes first in each guest word. A rotation
     * between word boundaries takes the incoming low bits from the next word. */
    const int bits = (int)(count & 3u) * 8;
    if (bits) {
        const __m128i next = _mm_shuffle_epi32(words, _MM_SHUFFLE(0, 3, 2, 1));
        words = _mm_or_si128(_mm_sll_epi32(words, _mm_cvtsi32_si128(bits)),
                             _mm_srl_epi32(next, _mm_cvtsi32_si128(32 - bits)));
    }
    memcpy(&value, &words, sizeof(value));
    return value;
#else
    return spu_rotqbyi(value, (int)(count & 15u));
#endif
}

static inline u128 port_spu_word_insert_control(uint32_t address, int displacement)
{
    /* SHUFB takes bytes 0..3 from the first input for the addressed word.
     * Each other word keeps its original four bytes from the second input. */
    enum {
        insert = 0x00010203, keep0 = 0x10111213, keep1 = 0x14151617,
        keep2 = 0x18191a1b, keep3 = 0x1c1d1e1f
    };
    static const u128 selectors[] = {
        { ._u32 = { insert, keep1, keep2, keep3 } },
        { ._u32 = { keep0, insert, keep2, keep3 } },
        { ._u32 = { keep0, keep1, insert, keep3 } },
        { ._u32 = { keep0, keep1, keep2, insert } }
    };
    const uint32_t word = ((address + (uint32_t)displacement) >> 2) & 3u;
    return selectors[word];
}
