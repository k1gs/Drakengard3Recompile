"""Wire internal D3D12 resolution scaling while keeping guest RSX state native."""
from pathlib import Path


def prepare(text):
    def once(old, new, count=1):
        nonlocal text
        if text.count(old) != count:
            raise ValueError('Pinned render-scale anchor changed: ' + old[:110])
        text = text.replace(old, new)

    root = Path(__file__).resolve().parents[1]
    helper = (root / 'port/renderer/surfaces/render_scale.inc').read_text(encoding='utf-8')
    once('static void subvp_note(u32 x, u32 y, u32 w, u32 h)',
         helper + '\nstatic void subvp_note(u32 x, u32 y, u32 w, u32 h)')

    once('        depth_desc.Width              = 2048;\n'
         '        depth_desc.Height             = 2048;',
         '        depth_desc.Width              = width > 2048 ? width : 2048;\n'
         '        depth_desc.Height             = height > 2048 ? height : 2048;')

    once('    if (!w || !h || w > s_d3d.width || h > s_d3d.height) return;\n'
         '    if (w == s_d3d.width && h == s_d3d.height) return;      /* full-screen pass */',
         '    const u32 gw = port_guest_display_w(), gh = port_guest_display_h();\n'
         '    if (!w || !h || w > gw || h > gh) return;\n'
         '    if (w == gw && h == gh) return;      /* full-screen pass */')

    once('            td.Width = s_subvp[i].w; td.Height = s_subvp[i].h;',
         '            td.Width = port_scale_dim(s_subvp[i].w); td.Height = port_scale_dim(s_subvp[i].h);')

    once('        D3D12_BOX box; box.left = s_subvp[i].x; box.top = s_subvp[i].y;\n'
         '        box.front = 0; box.right = s_subvp[i].x + s_subvp[i].w;\n'
         '        box.bottom = s_subvp[i].y + s_subvp[i].h; box.back = 1;',
         '        const u32 gw = port_guest_display_w(), gh = port_guest_display_h();\n'
         '        D3D12_BOX box;\n'
         '        box.left = port_scale_coord(s_subvp[i].x, gw, s_d3d.width);\n'
         '        box.top = port_scale_coord(s_subvp[i].y, gh, s_d3d.height);\n'
         '        box.front = 0;\n'
         '        box.right = box.left + port_scale_dim(s_subvp[i].w);\n'
         '        box.bottom = box.top + port_scale_dim(s_subvp[i].h);\n'
         '        box.back = 1;')

    once('            ts[19] = 0.0f;\n'
         '        } else {\n'
         '            ts[16] = 0.0f; ts[17] = 0.0f; ts[18] = 7.0f; ts[19] = 0.0f;\n'
         '        }',
         '            ts[19] = port_render_inv_scale();\n'
         '        } else {\n'
         '            ts[16] = 0.0f; ts[17] = 0.0f; ts[18] = 7.0f; ts[19] = port_render_inv_scale();\n'
         '        }')

    once('    u32 cw = r->w < s_d3d.width  ? r->w : s_d3d.width;\n'
         '    u32 ch = r->h < s_d3d.height ? r->h : s_d3d.height;',
         '    u32 rw = r->phys_w ? r->phys_w : r->w;\n'
         '    u32 rh = r->phys_h ? r->phys_h : r->h;\n'
         '    u32 cw = rw < s_d3d.width  ? rw : s_d3d.width;\n'
         '    u32 ch = rh < s_d3d.height ? rh : s_d3d.height;')

    once('        movie_only &= port_is_movie_draws(&s_d3d.draws[i],1,s_d3d.width,s_d3d.height);',
         '        movie_only &= port_is_movie_draws(&s_d3d.draws[i],1,port_guest_display_w(),port_guest_display_h());')

    once('              if (dr->tex[_u].set && dr->tex[_u].w == s_d3d.width &&\n'
         '                  dr->tex[_u].h == s_d3d.height) {',
         '              if (dr->tex[_u].set && dr->tex[_u].w == port_guest_display_w() &&\n'
         '                  dr->tex[_u].h == port_guest_display_h()) {')

    once('                    if (dr->vp_w && dr->vp_w < s_d3d.width) {',
         '                    if (dr->vp_w && dr->vp_w < port_guest_display_w()) {')

    once('                             dr->vp_w == s_d3d.width && dr->rt_off == 0) {',
         '                             dr->vp_w == port_guest_display_w() && dr->rt_off == 0) {')

    once('                        vp.Width  = (float)s_d3d.off_rt[want].w;\n'
         '                        vp.Height = (float)s_d3d.off_rt[want].h;',
         '                        vp.Width  = (float)(s_d3d.off_rt[want].phys_w ? s_d3d.off_rt[want].phys_w : s_d3d.off_rt[want].w);\n'
         '                        vp.Height = (float)(s_d3d.off_rt[want].phys_h ? s_d3d.off_rt[want].phys_h : s_d3d.off_rt[want].h);')

    once('''                    float tw = (cur_rt >= 0) ? (float)s_d3d.off_rt[cur_rt].w : (float)s_d3d.width;
                    float th = (cur_rt >= 0) ? (float)s_d3d.off_rt[cur_rt].h : (float)s_d3d.height;
                    D3D12_VIEWPORT dvp = {0, 0, tw, th, 0.0f, 1.0f};
                    if (dr->vp_w >= 2 && dr->vp_h >= 2 &&
                        (float)(dr->vp_x + dr->vp_w) <= tw + 0.5f &&
                        (float)(dr->vp_y + dr->vp_h) <= th + 0.5f) {
                        dvp.TopLeftX = (float)dr->vp_x;
                        dvp.TopLeftY = (float)dr->vp_y;
                        dvp.Width    = (float)dr->vp_w;
                        dvp.Height   = (float)dr->vp_h;
                    }
                    D3D12_RECT dsc=port_draw_scissor(dr,(u32)tw,(u32)th);''',
         '''                    u32 gtw = (cur_rt >= 0) ? s_d3d.off_rt[cur_rt].w : port_guest_display_w();
                    u32 gth = (cur_rt >= 0) ? s_d3d.off_rt[cur_rt].h : port_guest_display_h();
                    float tw = (cur_rt >= 0) ? (float)(s_d3d.off_rt[cur_rt].phys_w ? s_d3d.off_rt[cur_rt].phys_w : s_d3d.off_rt[cur_rt].w) : (float)s_d3d.width;
                    float th = (cur_rt >= 0) ? (float)(s_d3d.off_rt[cur_rt].phys_h ? s_d3d.off_rt[cur_rt].phys_h : s_d3d.off_rt[cur_rt].h) : (float)s_d3d.height;
                    D3D12_VIEWPORT dvp = {0, 0, tw, th, 0.0f, 1.0f};
                    if (dr->vp_w >= 2 && dr->vp_h >= 2 &&
                        (float)(dr->vp_x + dr->vp_w) <= (float)gtw + 0.5f &&
                        (float)(dr->vp_y + dr->vp_h) <= (float)gth + 0.5f) {
                        float sx = gtw ? (tw / (float)gtw) : 1.0f;
                        float sy = gth ? (th / (float)gth) : 1.0f;
                        dvp.TopLeftX = (float)dr->vp_x * sx;
                        dvp.TopLeftY = (float)dr->vp_y * sy;
                        dvp.Width    = (float)dr->vp_w * sx;
                        dvp.Height   = (float)dr->vp_h * sy;
                    }
                    D3D12_RECT dsc=port_draw_scissor_scaled(dr,gtw,gth,(u32)tw,(u32)th);''')

    text += '\n' + (root / 'port/checks/render_scale_gpu.inc').read_text(encoding='utf-8')
    return text
