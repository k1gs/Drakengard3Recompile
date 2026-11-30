#pragma once

#ifdef PORT_SPU_SSE41_SHUFFLE
#include <emmintrin.h>

__m128i __vectorcall port_spu_shuffle_vector(__m128i a, __m128i b, __m128i selectors);

static inline u128 port_spu_shuffle(u128 a, u128 b, u128 selectors)
{
    __m128i left, right, control;
    memcpy(&left, &a, sizeof(left));
    memcpy(&right, &b, sizeof(right));
    memcpy(&control, &selectors, sizeof(control));
    const __m128i result = port_spu_shuffle_vector(left, right, control);
    u128 out;
    memcpy(&out, &result, sizeof(out));
    return out;
}
#else
#define port_spu_shuffle spu_shufb
#endif
