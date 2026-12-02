"""Emit CPU-dispatched implementations of the measured integer SPU blocks."""
import argparse
import re
from pathlib import Path

from compat_source import write_if_changed


# Literal and back-reference loops and their token decoding blocks in raw job 100.
IMAGE = '27E63EA06003D416'
BLOCKS = {0x4F0, 0x500, 0x528, 0x560, 0x588, 0x5D8, 0x638}
OPERATIONS = {
    'spu_rotqby': 'port_spu_simd_rotqby',
    'spu_cbd': 'port_spu_simd_cbd',
    'spu_shufb': 'port_spu_simd_shuffle',
}


def prepare(source):
    functions = re.compile(
        rf'^void (?P<name>raw_{IMAGE}_spu_func_(?P<pc>[0-9A-F]{{8}}))'
        r'\(spu_context\* ctx\) \{\n(?P<body>.*?)^\}', re.MULTILINE | re.DOTALL)
    operations = re.compile(r'\b(' + '|'.join(OPERATIONS) + r')(?=\()')
    found = set()

    def specialize(match):
        pc = int(match['pc'], 16)
        if pc not in BLOCKS:
            return match[0]
        if pc in found:
            raise ValueError(f'Duplicate lifted block at {pc:#x}')
        found.add(pc)
        name = match['name']
        body = match['body']
        fast = operations.sub(lambda op: OPERATIONS[op[0]], body)
        # Both bodies retain the lift's original transfer targets. All entries
        # still pass through the registered symbol and ordinary SPU dispatch.
        return (f'static PORT_SPU_SIMD void {name}_simd(spu_context* ctx) {{\n{fast}}}\n\n'
                f'void {name}(spu_context* ctx) {{\n'
                f'    if (port_spu_simd_available()) {{\n        {name}_simd(ctx);\n        return;\n    }}\n'
                f'{body}}}')

    output = functions.sub(specialize, source)
    if found != BLOCKS:
        raise ValueError(f'Expected SPU blocks missing from the lift: {sorted(BLOCKS - found)}')
    return '#include "runtime/spu_simd.h"\n' + output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    write_if_changed(args.output, prepare(args.source.read_text(encoding='utf-8')))
