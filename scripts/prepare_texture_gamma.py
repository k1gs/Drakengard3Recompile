"""Carry fragment texture gamma from the recorded draw to the sampled value."""
import json
from pathlib import Path


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Pinned texture gamma anchor changed: ' + old[:80])
    return text.replace(old, new)


def fragment(text):
    shader = Path(__file__).resolve().parents[1] / 'port/shaders/texture_gamma.hlsl'
    storage = '    char preamble[2048 + sizeof(half_source)];'
    text = replace_once(text, storage,
                        '    static const char gamma_source[] = ' + json.dumps(shader.read_text(encoding='utf-8')) + ';\n'
                        '    char preamble[2048 + sizeof(half_source) + sizeof(gamma_source)];')
    hook = '    if (strstr(out, "rsx_round_half("))'
    text = replace_once(text, hook, '    if (strstr(out, "port_gamma_sample("))\n'
                        '        out_puts(&p, gamma_source);\n' + hook)
    field = r'            "    float4 fp_alpha;\n"'
    text = replace_once(text, field, field + '\n' + r'            "    uint2 port_texture_gamma;\n"')
    hook = '        int has_dest = !(w0 & FP_OUT_NONE);'
    return replace_once(text, hook, '''        if (buffered && (opcode == OP_TEX || opcode == OP_TXP ||
                         opcode == OP_TXB || opcode == OP_TXL)) {
            char original[sizeof(rhs)];
            memcpy(original, rhs, strlen(rhs) + 1);
            int length = snprintf(rhs, sizeof(rhs),
                "port_gamma_sample(%s, (port_texture_gamma[%u] >> %u) & 15u)",
                original, tex_unit / 8, 4 * (tex_unit % 8));
            if (length < 0 || (size_t)length >= sizeof(rhs)) return -1;
        }
''' + hook)


def renderer(text):
    shortcut = '''(_bf == 0x81) ? 0x1000
                                                : rsx_remap_to_d3d(dr->tex[_u].ctrl1, _bf)'''
    text = replace_once(text, shortcut, 'rsx_remap_to_d3d(dr->tex[_u].ctrl1, _bf)')
    remap = '    rsx_texture_component_remap(c1, basef, out);'
    text = replace_once(text, remap,
                        '    /* Explicit zero selects the constant-zero operation on every lane. */\n'
                        '    if (!(c1 & 0xffffu)) c1 = 0x00e4u;\n' + remap)
    field = r'    float4 fp_constants[512];\n};\n";'
    text = replace_once(text, field, r'    float4 fp_constants[512];\n    uint2 port_texture_gamma;\n};\n";')
    write = '        for (int _u = 0; _u < 4; _u++) {\n            float sx = 1.0f, sy = 1.0f;'
    text = replace_once(text, write,
                        '''        const size_t gamma_offset = (5 + PORT_FP_CONSTANT_CAPACITY) * 16;
        _Static_assert(VP_FPCB_STRIDE >= (5 + PORT_FP_CONSTANT_CAPACITY) * 16 + 8,
                       "texture gamma masks must fit in the per-draw constant buffer");
        u32 masks[2] = {0};
        if (dr) port_pack_texture_gamma(dr, masks);
        memcpy((char*)ts + gamma_offset, masks, sizeof(masks));
''' + write)
    hook = 'static void vp_record_cb(u32 slot, int vs_idx, const D3D12DrawRecord* dr)\n{'
    text = replace_once(text, hook, '#include "renderer/textures/gamma.inc"\n\n' + hook)
    return text + '\n#include "checks/texture_readout.inc"\n'


def commands(text):
    anchor = '    /* Default viewport */'
    return replace_once(text, anchor,
                        '    for (unsigned i = 0; i < RSX_MAX_TEXTURES; ++i)\n'
                        '        state->textures[i].control1 = 0xaae4u;\n\n' + anchor)
