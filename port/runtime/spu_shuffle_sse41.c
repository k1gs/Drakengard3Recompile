#include "spu_helpers.h"

/* Keep the SDK's vector implementation in its own translation unit so the
 * interpreter can also run on CPUs with the original x64 feature set. */
u128 port_spu_shuffle_sse41(u128 a, u128 b, u128 selectors)
{
    return spu_shufb(a, b, selectors);
}
