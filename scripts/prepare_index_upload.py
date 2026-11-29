"""Connect the per-reference RSX snapshot cache to D3D12 index submission."""
import re


def prepare(text):
    def replace(old, new, expected=1):
        nonlocal text
        if text.count(old) != expected:
            raise ValueError('Pinned vertex upload anchor changed: ' + old[:100])
        text = text.replace(old, new)

    replace('    u32 vb_byte_offset; /*', '    u32 first_index, index_count;\n    u32 vb_byte_offset; /*')
    replace('static D3D12State s_d3d;', 'static D3D12State s_d3d;\n#include "renderer_index_upload.inc"')
    replace('bd.Width = (u64)MAX_VERTICES * 256 * 2;',
            'bd.Width = port_vp_index_offset(PORT_VP_PARITIES);')
    replace('MAX_VERTICES * 256 * 2 bytes and grows fast.',
            'two parity slices each of vertices and indices.')
    replace('static u32 upload_tris_vp_indexed(const rsx_state* state, u32 first, u32 count)',
            'static u32 upload_tris_vp_indexed(const rsx_state* state, u32 first, u32 count, int indexed)')
    replace('      u32 reused = port_expand_indexed_vertices(state, first, count, out);',
            '''      u32 reused;
      if (indexed) {
          u32 base = s_d3d.vp_vb_offset / VP_VERT_STRIDE;
          u32* indices = port_vp_indices(s_d3d.vp_parity) + base;
          u32 written = port_index_vertices(state, first, count, out, indices, base);
          reused = count - written;
          if (port_verify_index_references)
              port_verify_uploaded_indices(state, first, count, base, written, out, indices);
      } else {
          reused = port_expand_indexed_vertices(state, first, count, out);
      }''')
    replace('          s_perf_vertex_reuses += reused;', '''          s_perf_vertex_reuses += reused;
          if (indexed) {
              port_upload_stats.indices += count;
              port_upload_stats.vertices += count - reused;
          } else {
              port_upload_stats.expanded += count;
          }''')
    # Match only the indexed callback. All other primitive uploaders still
    # supply their complete linear vertex stream to the same record code.
    split = text.index('static void d3d12_draw_indexed(void* ud, u32 primitive, u32 first, u32 count)\n{')
    arrays, indexed = text[:split], text[split:]
    setup = '    u32 emitted = 0;\n    u32 rec = s_d3d.vp_vb_offset;'
    if indexed.count(setup) != 1:
        raise ValueError('Pinned indexed draw recording changed')
    indexed = indexed.replace(setup, setup + '''
    int index_upload = primitive == RSX_PRIMITIVE_TRIANGLES && port_use_index_upload
                    && !port_needs_expanded_debug_vertices();''')
    def records(source, mode, expected):
        pattern = r'(?m)^( +)dr->vb_byte_offset = rec;\n\1dr->vertex_count   = emitted;'
        source, count = re.subn(pattern, r'\1port_record_geometry(dr, rec, emitted, ' + mode + ');', source)
        if count != expected or source.count('pv->vertex_count += emitted;') != 1:
            raise ValueError('Pinned VP record or merge changed')
        return source.replace('pv->vertex_count += emitted;', 'port_append_geometry(pv, emitted, ' + mode + ');')
    text = records(arrays, '0', 2) + records(indexed, 'index_upload', 1)
    replace('upload_tris_vp_indexed(s_d3d.current_rsx_state, first, count);',
            'upload_tris_vp_indexed(s_d3d.current_rsx_state, first, count, index_upload);')
    # Reused fixed-function record slots must discard the preceding VP indices.
    pattern = (r'(?m)^( +)s_d3d.draws\[s_d3d.draw_count\].vb_byte_offset = record_offset;\n'
               r'\1s_d3d.draws\[s_d3d.draw_count\].vertex_count   = (emitted|actual_count);')
    text, count = re.subn(pattern, r'\1port_record_geometry(&s_d3d.draws[s_d3d.draw_count], record_offset, \2, 0);', text)
    if count != 2:
        raise ValueError('Pinned fixed-function draw records changed')

    replace('            int cur_rt = -1; ', '            int index_buffer_bound = 0;\n            int cur_rt = -1; ')
    draw = '                port_zpass_draw(dr,dr->vb_byte_offset / 256);'
    replace(draw, '''                if (dr->index_count && !index_buffer_bound) {
                    port_bind_vp_indices(s_d3d.cmd_list);
                    index_buffer_bound = 1;
                }
''' + draw)
    replace('                const char* vb=(const char*)s_d3d.vp_vb_mapped+(u64)par*MAX_VERTICES*256+r->vb_byte_offset;\n', '')
    replace('fwrite(vb,256,r->vertex_count,f);', 'port_dump_vp_vertices(f,r,par);')
    return text + '\n#include "checks/indexed_geometry_gpu.inc"\n'
