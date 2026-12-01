#pragma once
#include "spu_helpers.h"
#include "runtime/spu_byte_ops.h"
#define spu_rotqby(a, b)   port_spu_rotate_bytes((a), (b)._u32[0])
#define spu_rotqbyi(a, i)  port_spu_rotate_bytes((a), (uint32_t)(i))
#define spu_rotqbybi(a, b) port_spu_rotate_bytes((a), (b)._u32[0] >> 3)
#define spu_cwd(a, i)      port_spu_word_insert_control((a)._u32[0], (i))
#ifdef PORT_SPU_SSE41_SHUFFLE
#include "runtime/spu_shuffle.h"
#define spu_shufb port_spu_shuffle
#endif
#ifdef __cplusplus
extern "C" {
#endif
void port_spu_unsupported(uint32_t pc, const char* mnemonic);
#ifdef __cplusplus
}
#endif
// The SDK otherwise logs unsupported instructions and continues with bad state.
#define spu_unsupported port_spu_unsupported
