"""Connect the per-reference RSX snapshot cache to D3D12 index submission."""
import re


def prepare(text):
    def replace(old, new, expected=1):
        nonlocal text
        if text.count(old) != expected:
            raise ValueError('Pinned vertex upload anchor changed: ' + old[:100])
        text = text.replace(old, new)

    replace('#include <initguid.h>', '#include <initguid.h>\n#include "renderer/vertices/inputs.inc"')
    replace('typedef struct { float v[4]; } VPSlot;', '')
    replace('    u32 vb_byte_offset; /*', '''    u64 cached_vb_va, cached_ib_va;
    u32 cached_vb_bytes, cached_ib_bytes;
    u32 first_index, index_count;
    u32 uploaded_snapshots;
    u16 stored_attributes;
    u8 stride_slots, last_packet_indexed, cached_ib_r16;
    u32 vb_byte_offset; /*''')
    replace('    ID3DBlob* vs;\n    int uses_c03;', '''    ID3DBlob* vs;
    PortVertexInputs inputs, upload_inputs;
    u32 input_generation;
    int uses_c03;''')
    replace('    int                   vp_ready;', '    PortVertexInputs      primary_inputs;\n    int                   vp_ready;')
    replace('static D3D12State s_d3d;', 'static D3D12State s_d3d;\n#include "renderer/vertices/index_upload.inc"')
    layout = '    D3D12_INPUT_ELEMENT_DESC il[16];'
    primary_layout = layout + '\n    for (int _e'
    replace(primary_layout, '    PortVertexInputs primary_inputs = port_reflect_vertex_inputs(vb);\n' + primary_layout)
    replace('il[_e].AlignedByteOffset = (UINT)(_e * 16);',
            'il[_e].AlignedByteOffset = port_vertex_element_offset(&primary_inputs, _e);')
    guest_layout = layout + '\n    for (int _i'
    replace(guest_layout, '''    const PortVertexInputs* shader_inputs = vs_idx >= 0
        ? &s_d3d.vp_vs[vs_idx].inputs : &s_d3d.primary_inputs;
''' + guest_layout)
    replace('il[_i].AlignedByteOffset = (UINT)(_i * 16);',
            'il[_i].AlignedByteOffset = port_vertex_element_offset(shader_inputs, _i);')
    replace('    s_d3d.vp_vs_blob = vb;', '    s_d3d.vp_vs_blob = vb;\n    s_d3d.primary_inputs = primary_inputs;')
    replace('    s_d3d.vp_vs[slot].vs   = vb;', '''    s_d3d.vp_vs[slot].vs   = vb;
    s_d3d.vp_vs[slot].inputs = port_reflect_vertex_inputs(vb);''')
    # An uncached program must still compile after its guest vertices have been read.
    replace('static int vp_get_vs(const rsx_state* st)\n{', '''static int vp_lookup_vs(const rsx_state* st, int cached_only);

static int vp_get_vs(const rsx_state* st)
{
    return vp_lookup_vs(st, 0);
}

static int vp_lookup_vs(const rsx_state* st, int cached_only)
{''')
    replace('    static char hlsl[262144];', '    if (cached_only) return -1;\n    static char hlsl[262144];')
    replace('bd.Width = (u64)MAX_VERTICES * 256 * 2;',
            'bd.Width = port_vp_index_offset(PORT_VP_PARITIES);')
    replace('MAX_VERTICES * 256 * 2 bytes and grows fast.',
            'two parity slices each of vertices and indices.')
    replace('static u32 upload_tris_vp_indexed(const rsx_state* state, u32 first, u32 count)',
            'static u32 upload_tris_vp_indexed(const rsx_state* state, u32 first, u32 count, int indexed, PortVertexUpload* upload)')
    replace('      u32 reused = port_expand_indexed_vertices(state, first, count, out);',
            '''      u32 reused;
      if (indexed) {
          u32 base = s_d3d.vp_vb_offset / VP_VERT_STRIDE;
          out = port_packet_vertices(upload->draw_start, base, upload->stride_slots);
          u32* indices = port_vp_indices(s_d3d.vp_parity) + base;
          u32 written = port_index_draw_packet(state, first, count, out, indices, base,
                                               upload->stored, upload->stride_slots, upload->continuation);
          upload->snapshots = written;
          reused = count - written;
          if (port_verify_index_references)
              port_verify_uploaded_indices(state, first, count, base, written, upload->draw_start, out, indices);
          if (port_verify_attribute_references)
              port_verify_vertex_attributes(state, first, count, base, out, indices, upload);
      } else {
          reused = port_expand_indexed_vertices(state, first, count, out);
      }''')
    replace('          s_perf_vertex_reuses += reused;', '''          s_perf_vertex_reuses += reused;
          if (indexed) {
              port_count_vertex_upload(upload);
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
    arrays = records(arrays, '0', 2)
    indexed = records(indexed, 'index_upload', 1)
    merge_start = indexed.index('    if (emitted && s_d3d.merge_prev_draw')
    merge_end = indexed.index('    if (emitted && s_d3d.draw_count < MAX_DRAWS)', merge_start)
    original_merge = indexed[merge_start:merge_end]
    append = 'port_append_geometry(pv, emitted, index_upload);\n            s_d3d.merge_first_end = first + count;\n            return;'
    if original_merge.count(append) != 1:
        raise ValueError('Pinned indexed packet concatenation changed')
    merge = original_merge.replace('if (emitted && ', 'if (', 1).replace(append, 'return pv;').replace(
        'pv->is_vp &&', 'pv->is_vp && !pv->cached_vb_va &&', 1)
    helper = 'static D3D12DrawRecord* port_vertex_merge_target(u32 primitive, u32 first, u32 rec)\n{\n' + merge + '    return NULL;\n}\n\n'
    indexed = indexed.replace(original_merge, '''    if (emitted && merge) {
        port_append_geometry(merge, emitted, index_upload);
        port_record_uploaded_inputs(merge, &upload);
        s_d3d.merge_first_end = first + count;
        return;
    }
''')
    # An indexed draw may end in a linear packet that completes a triangle.
    # Determine its owner before upload so the CPU and GPU use one stride.
    arrays_start = arrays.index('        if (emitted && s_d3d.merge_prev_draw')
    arrays_end = arrays.index('        if (emitted && s_d3d.draw_count < MAX_DRAWS)', arrays_start)
    if arrays[arrays_start:arrays_end].count('port_append_geometry(pv, emitted, 0);') != 1:
        raise ValueError('Pinned linear packet concatenation changed')
    arrays = arrays[:arrays_start] + '''        if (emitted && merge) {
            port_append_geometry(merge, emitted, 0);
            s_d3d.merge_first_end = first + count;
            return;
        }
''' + arrays[arrays_end:]
    shader = 'dr->vs_idx = vp_get_vs(s_d3d.current_rsx_state);'
    if indexed.count(shader) != 1:
        raise ValueError('Pinned indexed shader assignment changed')
    indexed = indexed.replace(shader, 'dr->vs_idx = cached_vs >= 0 ? cached_vs : vp_get_vs(s_d3d.current_rsx_state);')
    text = arrays + indexed
    arrays_entry = 'static void d3d12_draw_arrays(void* ud, u32 primitive, u32 first, u32 count)\n{'
    replace(arrays_entry, helper + arrays_entry)
    arrays_call = '        u32 emitted = (primitive == RSX_PRIMITIVE_TRIANGLES)\n            ? upload_tris_vp(s_d3d.current_rsx_state, first, count)'
    replace(arrays_call, '        D3D12DrawRecord* merge = port_vertex_merge_target(primitive, first, rec);\n' +
            arrays_call.replace('first, count)', 'first, count, merge)'))
    arrays_upload = 'static u32 upload_tris_vp(const rsx_state* state, u32 first, u32 count)'
    replace(arrays_upload, arrays_upload[:-1] + ', const D3D12DrawRecord* merge)')
    old_linear = '''      for (u32 k = 0; k < count; k++)
          read_vp_vertex(state, first + k, &out[k*16]);'''
    replace(old_linear, '''      if (merge && merge->stride_slots < 16) {
          const PortVertexInputs* inputs = port_record_input_union(merge->vs_idx, 1);
          out = port_packet_vertices(merge->first_index, s_d3d.vp_vb_offset / VP_VERT_STRIDE, merge->stride_slots);
          for (u32 k = 0; k < count; ++k) {
              VPSlot vertex[16];
              read_vp_vertex(state, first + k, vertex);
              port_store_vertex_inputs(out + (size_t)k * merge->stride_slots, vertex, inputs);
          }
      } else {
          for (u32 k = 0; k < count; ++k)
              read_vp_vertex(state, first + k, &out[k * 16]);
      }''')
    full_check = '                    && !port_needs_expanded_debug_vertices();'
    replace(full_check, full_check + '''
    D3D12DrawRecord* merge = port_vertex_merge_target(primitive, first, rec);
    int cached_vs = -1;
    PortMeshEntry* cached_entry = NULL;
    PortVertexUpload upload = {0};
    upload.draw_start = merge ? merge->first_index : rec / VP_VERT_STRIDE;
    upload.continuation = merge && merge->last_packet_indexed;
    upload.stride_slots = 16;
    if (merge && merge->stride_slots < 16) index_upload = 1;
    if (allow_cache && !merge && index_upload &&
        port_try_draw_indexed_cached(s_d3d.current_rsx_state, first, count, &cached_vs, &cached_entry)) {
        upload.required = port_record_input_union(cached_vs, 0);
        upload.stored = upload.required;
        upload.stride_slots = cached_entry->stride_slots;
        upload.snapshots = cached_entry->unique_verts;
        emitted = count;
    } else if (primitive == RSX_PRIMITIVE_TRIANGLES && count > 256) {
        u32 cur = first, rem = count;
        while (rem > 0) {
            u32 chunk = rem > 256 ? 256 : rem;
            port_d3d12_draw_indexed_impl(ud, primitive, cur, chunk, 0);
            cur += chunk;
            rem -= chunk;
        }
        return;
    } else if (index_upload) {
        if (!merge && s_d3d.draw_count < MAX_DRAWS)
            cached_vs = vp_lookup_vs(s_d3d.current_rsx_state, 1);
        upload.required = port_record_input_union(merge ? merge->vs_idx : cached_vs, merge != NULL);
        if ((port_use_vertex_attributes || (merge && merge->stride_slots < 16)) && !port_needs_full_vertex_inputs() &&
            upload.required && upload.required->known)
            upload.stored = upload.required;
        upload.stride_slots = merge ? merge->stride_slots : port_vertex_stride_slots(upload.stored);
    }''')
    record = '        port_record_geometry(dr, rec, emitted, index_upload);'
    replace(record, record + '''
        dr->stride_slots = (u8)upload.stride_slots;
        if (cached_entry) {
            dr->first_index = 0;
            dr->index_count = emitted;
            dr->cached_vb_va = cached_entry->vb_gpu_va;
            dr->cached_vb_bytes = cached_entry->vb_bytes;
            dr->cached_ib_va = cached_entry->ib_gpu_va;
            dr->cached_ib_bytes = cached_entry->ib_bytes;
            dr->cached_ib_r16 = cached_entry->ib_r16;
        }
        port_record_uploaded_inputs(dr, &upload);''')
    replace('    if (primitive == RSX_PRIMITIVE_QUADS)             emitted = upload_quads_vp_indexed(s_d3d.current_rsx_state, first, count);',
            '    if (cached_entry) { /* populated via static mesh cache */ }\n    else if (primitive == RSX_PRIMITIVE_QUADS)        emitted = upload_quads_vp_indexed(s_d3d.current_rsx_state, first, count);')
    replace('upload_tris_vp_indexed(s_d3d.current_rsx_state, first, count);',
            'upload_tris_vp_indexed(s_d3d.current_rsx_state, first, count, index_upload, &upload);')
    replace('        s_d3d.merge_prev_draw = (primitive == RSX_PRIMITIVE_TRIANGLES);',
            '        s_d3d.merge_prev_draw = (!cached_entry && primitive == RSX_PRIMITIVE_TRIANGLES);')
    replace('static void d3d12_draw_indexed(void* ud, u32 primitive, u32 first, u32 count)\n{',
            '#include "renderer/vertices/mesh_cache.inc"\n\nstatic void port_d3d12_draw_indexed_impl(void* ud, u32 primitive, u32 first, u32 count, int allow_cache)\n{')
    replace('    s_d3d.merge_first_end = first + count;\n    }\n}\n\nstatic void d3d12_bind_texture(',
            '''    s_d3d.merge_first_end = first + count;
    }
}

static void port_flush_pending_indexed_impl(void)
{
    const u32 first = port_pending_indexed.first;
    const u32 count = port_pending_indexed.count;
    port_pending_indexed.active = 0;
    port_d3d12_draw_indexed_impl(NULL, RSX_PRIMITIVE_TRIANGLES, first, count, 1);
}

void port_renderer_flush_pending_indexed(void)
{
    if (!port_pending_indexed.active) return;
    port_flush_pending_indexed_impl();
}

static void d3d12_draw_indexed(void* ud, u32 primitive, u32 first, u32 count)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    if (primitive == RSX_PRIMITIVE_TRIANGLES && s_d3d.pipeline_ready &&
        count > 0 && count <= MAX_VERTICES && s_d3d.vp_vb_mapped && s_d3d.vp_root_sig &&
        port_use_index_upload && !port_needs_expanded_debug_vertices() &&
        st && st->vertex_attribs[0].enabled) {
        if (port_pending_indexed.active) {
            if (port_pending_indexed.state == st &&
                port_pending_indexed.begin_epoch == st->begin_epoch &&
                port_pending_indexed.index_offset == st->index_array_offset &&
                port_pending_indexed.index_dma == st->index_array_dma &&
                first == port_pending_indexed.first + port_pending_indexed.count &&
                port_pending_indexed.count + count <= PORT_MESH_MAX_INDICES) {
                port_pending_indexed.count += count;
                return;
            }
            port_flush_pending_indexed_impl();
        }
        if (!port_vertex_merge_target(primitive, first, s_d3d.vp_vb_offset)) {
            port_pending_indexed.active = 1;
            port_pending_indexed.state = st;
            port_pending_indexed.begin_epoch = st->begin_epoch;
            port_pending_indexed.first = first;
            port_pending_indexed.count = count;
            port_pending_indexed.index_offset = st->index_array_offset;
            port_pending_indexed.index_dma = st->index_array_dma;
            return;
        }
    }
    port_renderer_flush_pending_indexed();
    port_d3d12_draw_indexed_impl(ud, primitive, first, count, 0);
}

static void d3d12_bind_texture(''')
    for cb in (
        'static void d3d12_draw_arrays(void* ud, u32 primitive, u32 first, u32 count)\n{',
        'static void d3d12_clear(void* ud, u32 flags, u32 color, float depth, u8 stencil)\n{',
        'static void d3d12_set_render_target(void* ud, const rsx_state* state)\n{',
        'static void d3d12_bind_texture(void* ud, u32 unit, const rsx_texture_state* tex)\n{',
    ):
        replace(cb, cb + '\n    port_renderer_flush_pending_indexed();')
    replace('    port_queue_gpu_profile_begin(s_d3d.cmd_list, port_queue_cause);',
            '    port_queue_gpu_profile_begin(s_d3d.cmd_list, port_queue_cause);\n    port_mesh_cache_flush_copies(s_d3d.cmd_list);')
    # Reused fixed-function record slots must discard the preceding VP indices.
    pattern = (r'(?m)^( +)s_d3d.draws\[s_d3d.draw_count\].vb_byte_offset = record_offset;\n'
               r'\1s_d3d.draws\[s_d3d.draw_count\].vertex_count   = (emitted|actual_count);')
    text, count = re.subn(pattern, r'\1port_record_geometry(&s_d3d.draws[s_d3d.draw_count], record_offset, \2, 0);', text)
    if count != 2:
        raise ValueError('Pinned fixed-function draw records changed')

    replace('            D3D12_VERTEX_BUFFER_VIEW vbv;\n', '')
    replace('            if(s_d3d.vp_ready && vpso) {', '''            D3D12_VERTEX_BUFFER_VIEW vbv = {0}, bound_vbv = {0};
            if(s_d3d.vp_ready && vpso) {''')
    initial_bind = '            s_d3d.cmd_list->lpVtbl->IASetVertexBuffers(s_d3d.cmd_list, 0, 1, &vbv);'
    replace(initial_bind, initial_bind + '\n            bound_vbv = vbv;')
    replace('            int cur_rt = -1; ', '            int index_buffer_bound = 0;\n            int cur_rt = -1; ')
    draw = '                port_zpass_draw(dr,dr->vb_byte_offset / 256);'
    replace(draw, '''                port_check_submitted_inputs(dr, dpso != NULL, perf_on());
                if (dr->cached_vb_va) {
                    D3D12_VERTEX_BUFFER_VIEW cvbv = { dr->cached_vb_va, dr->cached_vb_bytes, (UINT)dr->stride_slots * sizeof(VPSlot) };
                    D3D12_INDEX_BUFFER_VIEW cibv = { dr->cached_ib_va, dr->cached_ib_bytes,
                                                     dr->cached_ib_r16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT };
                    s_d3d.cmd_list->lpVtbl->IASetVertexBuffers(s_d3d.cmd_list, 0, 1, &cvbv);
                    s_d3d.cmd_list->lpVtbl->IASetIndexBuffer(s_d3d.cmd_list, &cibv);
                    bound_vbv = cvbv;
                    index_buffer_bound = 0;
                } else {
                    if (dr->stride_slots < 16 || bound_vbv.BufferLocation != vbv.BufferLocation || bound_vbv.StrideInBytes != vbv.StrideInBytes) {
                        D3D12_VERTEX_BUFFER_VIEW view = port_draw_vertex_view(&vbv, dr);
                        if (view.BufferLocation != bound_vbv.BufferLocation || view.StrideInBytes != bound_vbv.StrideInBytes) {
                            s_d3d.cmd_list->lpVtbl->IASetVertexBuffers(s_d3d.cmd_list, 0, 1, &view);
                            bound_vbv = view;
                        }
                    }
                    if (dr->index_count && !index_buffer_bound) {
                        port_bind_vp_indices(s_d3d.cmd_list);
                        index_buffer_bound = 1;
                    }
                }
''' + draw)
    replace('                const char* vb=(const char*)s_d3d.vp_vb_mapped+(u64)par*MAX_VERTICES*256+r->vb_byte_offset;\n', '')
    replace('fwrite(vb,256,r->vertex_count,f);', 'port_dump_vp_vertices(f,r,par);')
    return text + '\n#include "checks/indexed_geometry_gpu.inc"\n'
