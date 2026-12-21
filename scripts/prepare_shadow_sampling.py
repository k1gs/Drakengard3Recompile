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
    # Resolve all 19 RSX formats supported by rsx_texture_layout/port_mip_format
    # and never leave a prior draw's texture bound when dimensions are zero or
    # a format is unsupported.
    helper = '''static DXGI_FORMAT port_rsx_tex_dxgi_format(u32 fmt, u32 w, u32 h)
{
    if (!w || !h) return DXGI_FORMAT_UNKNOWN;
    rsx_tex_layout tl;
    rsx_texture_layout(fmt, w, h, &tl);
    return port_mip_format(&tl);
}

static u32 port_rsx_tex_remap_base(u32 base_fmt)
{
    if (base_fmt == 0x94u) return 0x81u;
    if (base_fmt == 0x8Cu || base_fmt == 0x8Du || base_fmt == 0x95u || base_fmt == 0x9Fu) return 0x8Bu;
    return base_fmt;
}

static void port_resolve_texture_unit(D3D12DrawRecord* dr,u32 _d,int _u)'''
    text = replace_once(text, 'static void port_resolve_texture_unit(D3D12DrawRecord* dr,u32 _d,int _u)', helper)
    text = replace_once(text, '    if (!vm_base || width == 0 || height == 0) return;', '''    if (!vm_base || width == 0 || height == 0) {
        memset(&s_d3d.cur_texs[unit], 0, sizeof(s_d3d.cur_texs[unit]));
        if (s_d3d.tex_bound && s_d3d.tex_bound_unit == unit)
            s_d3d.tex_bound = 0;
        return;
    }''')
    old_filter = '''    if (unit < PORT_TEXTURE_UNITS &&
        (base_fmt == 0x81 /* B8 */ || base_fmt == 0x85 /* A8R8G8B8 */ ||
         base_fmt == 0x8B /* G8B8: LBP's font atlas */ ||
         (base_fmt >= 0x86 && base_fmt <= 0x88) /* DXT1/23/45 */ ||
         base_fmt == 0x9A /* W16Z16Y16X16 half-float: RTT intermediates */)) {'''
    text = replace_once(text, old_filter,
                        '    if (unit < PORT_TEXTURE_UNITS && port_rsx_tex_dxgi_format(format, width, height) != DXGI_FORMAT_UNKNOWN) {')
    old_close = '''        s_d3d.cur_texs[unit].set = 1;
    }
    if (base_fmt == 0x81 /* B8 */) {'''
    text = replace_once(text, old_close, '''        s_d3d.cur_texs[unit].set = 1;
    } else if (unit < PORT_TEXTURE_UNITS) {
        static u32 unsupported_seen[16];
        static unsigned unsupported_count;
        const u32 key = (unit << 8) | (format & 0xFFu);
        int known = 0;
        for (unsigned k = 0; k < unsupported_count; ++k)
            if (unsupported_seen[k] == key) { known = 1; break; }
        if (!known && unsupported_count < 16u) {
            unsupported_seen[unsupported_count++] = key;
            fprintf(stderr, "[TEXFMT-UNSUPPORTED] unit=%u fmt=0x%02X base=0x%02X %ux%u off=0x%X\\n",
                    unit, format, base_fmt, width, height, offset);
        }
        memset(&s_d3d.cur_texs[unit], 0, sizeof(s_d3d.cur_texs[unit]));
        if (s_d3d.tex_bound && s_d3d.tex_bound_unit == unit)
            s_d3d.tex_bound = 0;
        return;
    }
    if (base_fmt == 0x81 /* B8 */) {''')
    # Depth cannot be inferred by the size of an unrelated reduced viewport.
    hook = 'dr->tex[_u].off && s_subvp_n'
    text = replace_once(text, hook, 'dr->tex[_u].off && (dr->tex[_u].fmt & 0x9f) != 0x90 && '
                        '(dr->tex[_u].fmt & 0x9f) != 0x92 && s_subvp_n')
    old_resolve = '''                if (dr->tex[_u].off &&
                    (_bf == 0x81 || _bf == 0x85 || _bf == 0x8B ||
                     (_bf >= 0x86 && _bf <= 0x88))) {'''
    text = replace_once(text, old_resolve, '''                DXGI_FORMAT sf = port_rsx_tex_dxgi_format(dr->tex[_u].fmt, dr->tex[_u].w, dr->tex[_u].h);
                if (dr->tex[_u].off && sf != DXGI_FORMAT_UNKNOWN) {''')
    old_sf = '''                        DXGI_FORMAT sf =
                            (_bf == 0x85) ? DXGI_FORMAT_R8G8B8A8_UNORM :
                            (_bf == 0x8B) ? DXGI_FORMAT_R8G8_UNORM :
                            (_bf == 0x86) ? DXGI_FORMAT_BC1_UNORM :
                            (_bf == 0x87) ? DXGI_FORMAT_BC2_UNORM :
                            (_bf == 0x88) ? DXGI_FORMAT_BC3_UNORM :
                                            DXGI_FORMAT_R8_UNORM;
                        srv_write_ex(wslot, s_d3d.vp_tex[ts].res, sf,
                                  rsx_remap_to_d3d(dr->tex[_u].ctrl1, _bf),
                                  _cube);'''
    text = replace_once(text, old_sf, '''                        srv_write_known(wslot, s_d3d.vp_tex[ts].res, s_d3d.vp_tex[ts].srv_uid,
                                  s_d3d.vp_tex[ts].mip_levels, sf,
                                  rsx_remap_to_d3d(dr->tex[_u].ctrl1, port_rsx_tex_remap_base(_bf)),
                                  _cube);''')
    # Extend port_check_texture_units to verify zero-size/unsupported binds clear
    # prior state and that 0x9E/0x9A are accepted and bound.
    old_check = '''    int legacy_unbound=!s_d3d.tex_bound;
    int retained=dr.tex[unit].set && dr.tex[unit].raw==tex.offset && !disabled.tex[unit].set;
    memset(s_d3d.cur_texs,0,sizeof(s_d3d.cur_texs));
    ok=ok && unbound && invalid_enabled && retained && rebound_ok && other_kept && legacy_unbound;'''
    text = replace_once(text, old_check, '''    int legacy_unbound=!s_d3d.tex_bound;
    rsx_texture_state extra={0};
    extra.control0=0x80000000u;extra.offset=0x22000u;extra.image_rect=(8u<<16)|8u;
    extra.format=(1u<<16)|(0x9Eu<<8)|1u;
    d3d12_bind_texture(NULL,unit,&extra);
    D3D12DrawRecord fmt9e={0};port_snapshot_textures(&fmt9e);
    int accept_9e=fmt9e.tex[unit].set && fmt9e.tex[unit].fmt==0x9Eu &&
        port_rsx_tex_dxgi_format(0x9Eu,8,8)==DXGI_FORMAT_R8G8B8A8_UNORM;
    extra.format=(1u<<16)|(0x9Au<<8)|1u;
    d3d12_bind_texture(NULL,unit,&extra);
    D3D12DrawRecord fmt9a={0};port_snapshot_textures(&fmt9a);
    int accept_9a=fmt9a.tex[unit].set && fmt9a.tex[unit].fmt==0x9Au &&
        port_rsx_tex_dxgi_format(0x9Au,8,8)==DXGI_FORMAT_R16G16B16A16_FLOAT;
    extra.image_rect=0;
    d3d12_bind_texture(NULL,unit,&extra);
    D3D12DrawRecord zero_dim={0};port_snapshot_textures(&zero_dim);
    int zero_cleared=!zero_dim.tex[unit].set;
    extra.image_rect=(8u<<16)|8u;extra.format=(1u<<16)|(0x9Eu<<8)|1u;
    d3d12_bind_texture(NULL,unit,&extra);
    extra.format=(1u<<16)|(0x89u<<8)|1u;
    d3d12_bind_texture(NULL,unit,&extra);
    D3D12DrawRecord bad_fmt={0};port_snapshot_textures(&bad_fmt);
    int bad_cleared=!bad_fmt.tex[unit].set;
    int retained=dr.tex[unit].set && dr.tex[unit].raw==tex.offset && !disabled.tex[unit].set;
    memset(s_d3d.cur_texs,0,sizeof(s_d3d.cur_texs));
    ok=ok && unbound && invalid_enabled && retained && rebound_ok && other_kept && legacy_unbound &&
        accept_9e && accept_9a && zero_cleared && bad_cleared &&
        port_rsx_tex_remap_base(0x94u)==0x81u && port_rsx_tex_remap_base(0x9Fu)==0x8Bu;''')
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
    u32 deferred_stencil[PORT_TEXTURE_UNITS];
    void* prepass_pso;
    u32 prepass_rtfmt;
    int prepass_nrt;
    u32 prepass_fp_samples;
    u64 prepass_unused_channels;
    int prepass_pso_valid;''')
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
                        '        dr->prepass_pso=texture_pso;\n'
                        '        dr->prepass_pso_valid=0;\n'
                        '        if(dr->fp_addr) {\n'
                        '            int prepass_count=dr_num_rts(dr);\n'
                        '            DXGI_FORMAT prepass_fmt=rsx_surface_dxgi(dr->rt_fmt);\n'
                        '            DXGI_FORMAT prepass_fmts[4]={dr->rt_off?prepass_fmt:DXGI_FORMAT_R8G8B8A8_UNORM,prepass_fmt,prepass_fmt,prepass_fmt};\n'
                        '            dr->prepass_nrt=prepass_count;\n'
                        '            dr->prepass_rtfmt=port_pso_rtv_formats(prepass_fmts,prepass_count);\n'
                        '            dr->prepass_fp_samples=texture_pso ? port_active_fp_samples : 0;\n'
                        '            dr->prepass_unused_channels=texture_pso ? port_active_unused_channels : 0;\n'
                        '            dr->prepass_pso_valid=1;\n'
                        '        }\n'
                        '        memset(dr->deferred_stencil, 0, sizeof(dr->deferred_stencil));\n'
                        '        dr->texture_samples=port_texture_prepass_mask(texture_pso);')
    old_dpso = '''                ID3D12PipelineState* dpso=dr->fp_addr?vp_get_fp_pso(dr,dr->vs_idx,dr->fp_addr,dr->blend_key,
                    count,packed,dr->fp_exp32,dr->cmask,dr->cull,dr_cube_mask(dr),dr->depth_key,&dr->stencil_key):NULL;'''
    text = replace_once(text, old_dpso, '''                ID3D12PipelineState* dpso=NULL;
                if(dr->fp_addr) {
                    if(dr->prepass_pso_valid && count==dr->prepass_nrt && packed==dr->prepass_rtfmt) {
                        dpso=(ID3D12PipelineState*)dr->prepass_pso;
                        port_active_fp_samples=dr->prepass_fp_samples;
                        port_active_unused_channels=dr->prepass_unused_channels;
                    } else {
                        dpso=vp_get_fp_pso(dr,dr->vs_idx,dr->fp_addr,dr->blend_key,
                            count,packed,dr->fp_exp32,dr->cmask,dr->cull,port_draw_texture_layout(dr),dr->depth_key,&dr->stencil_key);
                    }
                }''')
    bind = '                s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list,dpso?dpso:vpso);'
    return replace_once(text, bind, '''                // Mixed output formats or a legacy fallback can select a different
                // pixel shader at submission. Publish any newly observable stencil.
                if (dr->unused_texture_channels & ~(dpso ? port_active_unused_channels : 0ull))
                    port_finish_packed_views(dr);
''' + bind)
