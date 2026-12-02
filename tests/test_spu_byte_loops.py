import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from prepare_spu_byte_loops import BLOCKS, IMAGE, prepare


def lifted_function(pc):
    name = f'raw_{IMAGE}_spu_func_{pc:08X}'
    return (f'void {name}(spu_context* ctx) {{\n'
            '    ctx->gpr[1] = spu_rotqby(ctx->gpr[2], ctx->gpr[3]);\n'
            '    spu_ls_write128(ctx, 16, ctx->gpr[1]);\n'
            f'    ctx->pc = {pc}; g_spu_trampoline_fn = {name}; return;\n'
            '}\n')


class LiftedByteLoopTests(unittest.TestCase):
    def test_both_paths_keep_original_transfer_target_and_store(self):
        untouched = lifted_function(0x700)
        source = untouched + ''.join(lifted_function(pc) for pc in sorted(BLOCKS))
        result = prepare(source)
        self.assertIn(untouched, result)
        for pc in BLOCKS:
            name = f'raw_{IMAGE}_spu_func_{pc:08X}'
            self.assertEqual(result.count(f'g_spu_trampoline_fn = {name};'), 2)
            self.assertEqual(result.count(f'g_spu_trampoline_fn = {name}_simd;'), 0)
        self.assertEqual(result.count('spu_ls_write128('), 2 * len(BLOCKS) + 1)
        self.assertEqual(result.count('port_spu_simd_rotqby('), len(BLOCKS))
        self.assertEqual(result.count('spu_rotqby('), len(BLOCKS) + 1)

    def test_incomplete_lift_fails_preparation(self):
        with self.assertRaises(ValueError):
            prepare(lifted_function(min(BLOCKS)))
