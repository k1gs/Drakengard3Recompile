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
    text = packed_sample_channels(text)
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


def packed_sample_channels(text):
    text = replace_once(text, '    u32 texture_samples;', '''    u32 texture_samples;
    u64 unused_texture_channels;
    u32 deferred_stencil[PORT_TEXTURE_UNITS];''')
    text = replace_once(text, '    u32 sample_mask;\n} VPFPEntry;',
                        '    u32 sample_mask;\n    u64 unused_channels;\n} VPFPEntry;')
    text = replace_once(text, 'static u32 port_active_fp_samples;', '''static u32 port_active_fp_samples;
static u64 port_active_unused_channels;
#include "renderer/shaders/sample_channels.h"

static unsigned port_draw_sample_channels(const D3D12DrawRecord* draw, unsigned unit)
{
    return 15u & ~(unsigned)(draw->unused_texture_channels >> (unit * 4));
}

static u64 port_unused_packed_channels(const D3D12DrawRecord* draw, u32 layout, ID3DBlob* shader)
{
    // Limit the cold-path disassembly to pipelines combining a shadow map
    // and a packed surface. Every other shader retains all four channels.
    if (!(layout >> 16)) return 0;
    u64 unused = 0;
    ID3DBlob* assembly = NULL;
    for (unsigned unit = 0; unit < PORT_TEXTURE_UNITS; ++unit) {
        if (!draw->tex[unit].set || (draw->tex[unit].fmt & 0xbfu) != 0xa5u) continue;
        if (!assembly && FAILED(D3DDisassemble(shader->lpVtbl->GetBufferPointer(shader),
                shader->lpVtbl->GetBufferSize(shader), 0, NULL, &assembly))) return 0;
        const char* code = (const char*)assembly->lpVtbl->GetBufferPointer(assembly);
        unused |= (u64)(15u ^ port_sampled_channels(code, unit)) << (unit * 4);
    }
    if (assembly) assembly->lpVtbl->Release(assembly);
    return unused;
}''')
    text = replace_once(text, 'port_active_fp_samples=q->sample_mask;return q->pso;',
                        'port_active_unused_channels=q->unused_channels;\n'
                        '            port_active_fp_samples=q->sample_mask;return q->pso;')
    text = replace_once(text, '    pb->lpVtbl->Release(pb);\n    if (FAILED(hr)) {\n        /* Capture the actual',
                        '    u64 unused_channels = SUCCEEDED(hr) ? port_unused_packed_channels(dr, cube_mask, pb) : 0;\n'
                        '    pb->lpVtbl->Release(pb);\n    if (FAILED(hr)) {\n        /* Capture the actual')
    text = replace_once(text, '    port_active_fp_samples=port_fp_sample_mask(hlsl);',
                        '    port_active_unused_channels=unused_channels;\n'
                        '    s_d3d.vp_fp[s_d3d.vp_fp_n].unused_channels=unused_channels;\n'
                        '    port_active_fp_samples=port_fp_sample_mask(hlsl);')
    text = replace_once(text, '        dr->texture_samples=port_texture_prepass_mask(texture_pso);',
                        '        dr->unused_texture_channels=texture_pso ? port_active_unused_channels : 0;\n'
                        '        memset(dr->deferred_stencil, 0, sizeof(dr->deferred_stencil));\n'
                        '        dr->texture_samples=port_texture_prepass_mask(texture_pso);')
    bind = '                s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list,dpso?dpso:vpso);'
    return replace_once(text, bind, '''                // Mixed output formats or a legacy fallback can select a different
                // pixel shader at submission. Publish any newly observable stencil.
                if (dr->unused_texture_channels & ~(dpso ? port_active_unused_channels : 0ull))
                    port_finish_packed_views(dr);
''' + bind)
