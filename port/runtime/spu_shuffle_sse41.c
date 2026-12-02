#include "spu_helpers.h"
#include "spu_shuffle.h"
#include "spu_simd.h"

__m128i __vectorcall port_spu_shuffle_vector(__m128i a, __m128i b, __m128i selectors)
{
    if (port_spu_simd_available())
        return port_spu_shuffle_sse41(a, b, selectors);

    u128 left, right, control;
    memcpy(&left, &a, sizeof(left));
    memcpy(&right, &b, sizeof(right));
    memcpy(&control, &selectors, sizeof(control));
    const u128 out = spu_shufb(left, right, control);
    __m128i result;
    memcpy(&result, &out, sizeof(result));
    return result;
}
