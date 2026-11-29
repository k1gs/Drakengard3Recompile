"""Preserve RSX fp16 temporary round-to-half semantics in generated HLSL."""

import json
from pathlib import Path


def prepare(text):
    helper = (Path(__file__).resolve().parents[1] / 'port/shaders/fragment_half.hlsl').read_text(encoding='utf-8')
    storage = '    char preamble[2048];'
    if text.count(storage) != 1:
        raise ValueError('Pinned fragment shader preamble storage changed')
    text = text.replace(storage, '    static const char half_source[] = ' + json.dumps(helper) + ';\n'
                        '    char preamble[2048 + sizeof(half_source)];')
    anchor = '    if (targets == 1) {\n        out_puts(&p, "float4 main'
    if text.count(anchor) != 1:
        raise ValueError('Pinned fragment shader preamble changed')
    text = text.replace(anchor, '    if (strstr(out, "rsx_round_half("))\n'
                        '        out_puts(&p, half_source);\n' + anchor)
    old = '            const char* reg = dst_half ? "h" : "r";\n'
    new = old + ('            const char* half_round = (has_dest && dst_half)\n'
                 '                ? " _v = rsx_round_half(_v);" : "";\n')
    if text.count(old) != 1:
        raise ValueError('Pinned fragment destination register changed')
    text = text.replace(old, new)

    old = '"    { float4 _v = (float4)(%s)%s;%s %s[%u].%s = _v.%s; }\\n",\n                         rhs, scale_txt[res_scale], sat, reg, dst_idx, m, m);'
    new = '"    { float4 _v = (float4)(%s)%s;%s%s %s[%u].%s = _v.%s; }\\n",\n                         rhs, scale_txt[res_scale], sat, half_round, reg, dst_idx, m, m);'
    if text.count(old) != 1:
        raise ValueError('Pinned fragment unconditional destination changed')
    text = text.replace(old, new)

    old = '"    { float4 _v = (float4)(%s)%s;%s\\n",\n                         rhs, scale_txt[res_scale], sat);'
    new = '"    { float4 _v = (float4)(%s)%s;%s%s\\n",\n                         rhs, scale_txt[res_scale], sat, half_round);'
    if text.count(old) != 1:
        raise ValueError('Pinned fragment conditional destination changed')
    return text.replace(old, new)
