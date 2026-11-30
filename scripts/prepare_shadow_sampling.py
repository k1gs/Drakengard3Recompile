"""Specialize 2D depth instructions while preserving the SDK decompiler entry points."""
import json

from compat_source import read_port_source
from prepare_texture_gamma import replace_once


def fragment(text):
    shader = json.dumps(read_port_source('shaders/shadow_compare.hlsl'))
    decl = 'static int rsx_fp_decompile_internal('
    text = replace_once(text, decl, 'static const char shadow_source[] = ' + shader + ';\n'
                        'const char* port_check_shadow_hlsl(void) { return shadow_source; }\n\n' + decl)
    text = replace_once(text, 'int buffered, char* out, u32 out_size, u32* out_constant_count)',
                        'u32 shadow_units, int buffered, char* out, u32 out_size, u32* out_constant_count)')
    for buffered in (0, 1):
        call = f'ucode, max_bytes, ctrl, tex_cube_mask, {buffered}, out, out_size,'
        text = replace_once(text, call, call.replace('tex_cube_mask,', 'tex_cube_mask, 0,'))
    text += '''
int port_fp_decompile_texture_layout(const u8* code, u32 size, u32 ctrl, u32 layout,
                                    char* out, u32 capacity, u32* constants)
{
    return rsx_fp_decompile_internal(code, size, ctrl, layout & 0xffffu,
                                     layout >> 16, 1, out, capacity, constants);
}
'''
    hook = '        if (buffered && (opcode == OP_TEX || opcode == OP_TXP ||'
    text = replace_once(text, hook, '''        if ((shadow_units & (1u << tex_unit)) &&
            (opcode == OP_TEX || opcode == OP_TXP || opcode == OP_TXB || opcode == OP_TXL)) {
            char texture[32];
            snprintf(texture, sizeof(texture), tex_cube_mask ? "rsx_tex%u" : "rsx_tex[%u]", tex_unit);
            const char* lod = (opcode == OP_TXB || opcode == OP_TXL) ? b : "float4(0,0,0,0)";
            int length = snprintf(rhs, sizeof(rhs),
                "port_shadow_lookup(%s, rsx_samp[%u], (%s), (port_shadow_state[%u] >> %u) & 255u, %s, %s, (%s).x)",
                texture, tex_unit, a, tex_unit / 4, (tex_unit % 4) * 8,
                opcode == OP_TXP ? "true" : "false", opcode == OP_TXL ? "true" : "false", lod);
            if (length < 0 || (size_t)length >= sizeof(rhs)) return -1;
        } else ''' + hook.lstrip())
    text = replace_once(text, '+ sizeof(gamma_source)];', '+ sizeof(gamma_source) + sizeof(shadow_source)];')
    field = r'            "    uint2 port_texture_gamma;\n"'
    text = replace_once(text, field, field + '\n' + r'            "    uint4 port_shadow_state;\n"')
    hook = '    if (strstr(out, "port_gamma_sample("))'
    return replace_once(text, hook, '    if (shadow_units && strstr(out, "port_shadow_lookup("))\n'
                        '        out_puts(&p, shadow_source);\n' + hook)


def renderer(text):
    # The legacy recorder ignores new formats, leaving the previous texture on
    # this unit. Accept depth here so the draw sees its real address and state.
    hook = '         base_fmt == 0x8B /* G8B8:'
    text = replace_once(text, hook, '         base_fmt == 0x90 || base_fmt == 0x92 ||\n' + hook)
    # Depth cannot be inferred by the size of an unrelated reduced viewport.
    hook = 'dr->tex[_u].off && s_subvp_n'
    text = replace_once(text, hook, 'dr->tex[_u].off && (dr->tex[_u].fmt & 0x9f) != 0x90 && '
                        '(dr->tex[_u].fmt & 0x9f) != 0x92 && s_subvp_n')
    hook = '(_bf == 0x81 || _bf == 0x85 || _bf == 0x8B ||'
    text = replace_once(text, hook, '(_bf == 0x90 || _bf == 0x92 || ' + hook[1:])
    hook = '                            (_bf == 0x85) ? DXGI_FORMAT_R8G8B8A8_UNORM :'
    text = replace_once(text, hook,
                        '                            (_bf == 0x90) ? DXGI_FORMAT_R32_FLOAT :\n'
                        '                            (_bf == 0x92) ? DXGI_FORMAT_R16_UNORM :\n' + hook)
    hook = '    if((u64)off+span>0x100000000ull || span>SIZE_MAX) return -1;'
    text = replace_once(text, hook, hook + '''
    extern int port_renderer_guest_range_owned(u32, u32);
    const u32 base_format = fmt & 0x9fu;
    if ((base_format == 0x90 || base_format == 0x92) &&
        (span > UINT32_MAX || port_renderer_guest_range_owned(off, (u32)span))) return -1;''')
    # Use the same key on the serial PSO path, the prewarm path and shader captures.
    text = text.replace('dr_cube_mask(dr)', 'port_draw_texture_layout(dr)')
    for check in (' >> unit)', ' & (1u << _u)'):
        text = text.replace('port_draw_texture_layout(dr)' + check, 'dr_cube_mask(dr)' + check)
    hook = '#define PORT_FP_PROGRAM_BYTES'
    text = replace_once(text, hook, read_port_source('renderer/textures/shadow_state.inc') + '\n'
                        'extern int port_fp_decompile_texture_layout(const u8*,u32,u32,u32,char*,u32,u32*);\n' + hook)
    text = replace_once(text, 'int n=rsx_fp_decompile_buffered_ex(ucode,bytes,',
                        'int n=port_fp_decompile_texture_layout(ucode,bytes,')
    field = r'uint2 port_texture_gamma;\n};\n";'
    text = replace_once(text, field, r'uint2 port_texture_gamma;\n    uint4 port_shadow_state;\n};\n";')
    hook = '        memcpy((char*)ts + gamma_offset, masks, sizeof(masks));'
    return replace_once(text, hook, hook + '''
        _Static_assert(VP_FPCB_STRIDE >= (7 + PORT_FP_CONSTANT_CAPACITY) * 16,
                       "shadow sampler state must fit the recorded draw");
        port_write_shadow_state(dr, (char*)ts + gamma_offset + 16);''')
