"""Track the submission horizon of the renderer's single D3D12 queue."""
import re
from prepare_queue_timestamps import prepare as prepare_queue_timestamps


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'Pinned renderer queue boundary changed: {old!r}')
    return text.replace(old, new)


def prepare(text):
    state = '    u64          fence_values[FRAME_COUNT];'
    if text.count(state) != 1:
        raise ValueError('Pinned D3D12 frame fence state changed')
    text = text.replace(state, state + '\n    u64 queue_ticket;\n    int queue_work_pending;')

    text = replace_once(
        text,
        '#define SRV_HEAP_SIZE (DRAW_SRV_BASE + MAX_DRAWS * PORT_TEXTURE_UNITS)',
        '#define SRV_HEAP_SIZE (DRAW_SRV_BASE + 4 * MAX_DRAWS * PORT_TEXTURE_UNITS)',
    )
    text = replace_once(
        text,
        '    ID3D12CommandAllocator*    cmd_allocators[FRAME_COUNT];',
        '    ID3D12CommandAllocator*    cmd_allocators[FRAME_COUNT];\n'
        '    ID3D12CommandAllocator*    parity_allocators[4];',
    )
    text = replace_once(
        text,
        '    /* Create command allocators and command list */\n'
        '    for (u32 i = 0; i < FRAME_COUNT; i++) {\n'
        '        hr = s_d3d.device->lpVtbl->CreateCommandAllocator(\n'
        '            s_d3d.device, D3D12_COMMAND_LIST_TYPE_DIRECT,\n'
        '            &IID_ID3D12CommandAllocator, (void**)&s_d3d.cmd_allocators[i]);\n'
        '        if (FAILED(hr)) return -1;\n'
        '    }',
        '    /* Create command allocators and command list */\n'
        '    for (u32 i = 0; i < FRAME_COUNT; i++) {\n'
        '        hr = s_d3d.device->lpVtbl->CreateCommandAllocator(\n'
        '            s_d3d.device, D3D12_COMMAND_LIST_TYPE_DIRECT,\n'
        '            &IID_ID3D12CommandAllocator, (void**)&s_d3d.cmd_allocators[i]);\n'
        '        if (FAILED(hr)) return -1;\n'
        '    }\n'
        '    for (u32 i = 0; i < PORT_VP_PARITIES; i++) {\n'
        '        if (i < FRAME_COUNT) {\n'
        '            s_d3d.parity_allocators[i] = s_d3d.cmd_allocators[i];\n'
        '        } else {\n'
        '            hr = s_d3d.device->lpVtbl->CreateCommandAllocator(\n'
        '                s_d3d.device, D3D12_COMMAND_LIST_TYPE_DIRECT,\n'
        '                &IID_ID3D12CommandAllocator, (void**)&s_d3d.parity_allocators[i]);\n'
        '            if (FAILED(hr)) return -1;\n'
        '        }\n'
        '    }',
    )
    text = replace_once(
        text,
        '    for (u32 i = 0; i < FRAME_COUNT; i++) {\n'
        '        if (s_d3d.cmd_allocators[i]) s_d3d.cmd_allocators[i]->lpVtbl->Release(s_d3d.cmd_allocators[i]);\n'
        '        if (s_d3d.render_targets[i]) s_d3d.render_targets[i]->lpVtbl->Release(s_d3d.render_targets[i]);\n'
        '    }',
        '    for (u32 i = FRAME_COUNT; i < PORT_VP_PARITIES; i++) {\n'
        '        if (s_d3d.parity_allocators[i]) s_d3d.parity_allocators[i]->lpVtbl->Release(s_d3d.parity_allocators[i]);\n'
        '    }\n'
        '    for (u32 i = 0; i < FRAME_COUNT; i++) {\n'
        '        if (s_d3d.cmd_allocators[i]) s_d3d.cmd_allocators[i]->lpVtbl->Release(s_d3d.cmd_allocators[i]);\n'
        '        if (s_d3d.render_targets[i]) s_d3d.render_targets[i]->lpVtbl->Release(s_d3d.render_targets[i]);\n'
        '    }',
    )
    text = replace_once(
        text,
        'bd.Width = (u64)VP_CB_STRIDE * MAX_DRAWS * 2;',
        'bd.Width = (u64)VP_CB_STRIDE * MAX_DRAWS * PORT_VP_PARITIES;',
    )
    text = replace_once(
        text,
        'bd.Width = (u64)VP_FPCB_STRIDE * MAX_DRAWS * 2;',
        'bd.Width = (u64)VP_FPCB_STRIDE * MAX_DRAWS * PORT_VP_PARITIES;',
    )
    text = replace_once(
        text,
        '    s_d3d.vp_parity ^= 1;  /* next frame\'s records go to the other half */',
        '    s_d3d.vp_parity = (s_d3d.vp_parity + 1) & (PORT_VP_PARITIES - 1);  /* advance parity ring */',
    )
    text = replace_once(
        text,
        'u32 par=(u32)(s_d3d.vp_parity^1);unsigned shown=0;',
        'u32 par=(u32)((s_d3d.vp_parity+PORT_VP_PARITIES-1)&(PORT_VP_PARITIES-1));unsigned shown=0;',
    )
    text = replace_once(
        text,
        'u32 par = (u32)(s_d3d.vp_parity ^ 1);',
        'u32 par = (u32)((s_d3d.vp_parity + PORT_VP_PARITIES - 1) & (PORT_VP_PARITIES - 1));',
    )
    text = replace_once(
        text,
        'u32 slot=DRAW_SRV_BASE+draw*PORT_TEXTURE_UNITS+(u32)unit;',
        'u32 slot=port_draw_srv_base()+draw*PORT_TEXTURE_UNITS+(u32)unit;',
    )
    text = replace_once(
        text,
        'u32 wslot = DRAW_SRV_BASE + _d * PORT_TEXTURE_UNITS + (u32)_u;',
        'u32 wslot = port_draw_srv_base() + _d * PORT_TEXTURE_UNITS + (u32)_u;',
    )
    text = replace_once(
        text,
        'gh.ptr += (u64)(DRAW_SRV_BASE + d * PORT_TEXTURE_UNITS) * s_d3d.srv_inc;',
        'gh.ptr += (u64)(port_draw_srv_base() + d * PORT_TEXTURE_UNITS) * s_d3d.srv_inc;',
    )

    start = text.index('static void wait_for_gpu(void)\n{')
    end = text.index('\n}', text.index('static void move_to_next_frame(void)\n{', start)) + 2
    text = text[:start] + '#include "renderer/queue/fence.inc"\n' + text[end:]

    # Match only the production queue, excluding independently owned GPU tests.
    execute = r's_d3d\.cmd_queue->lpVtbl->ExecuteCommandLists\(s_d3d\.cmd_queue,\s*1,\s*(\w+)\);'
    text, count = re.subn(execute, r'port_execute_render_list(\1);', text)
    if count != 3:
        raise ValueError(f'Expected three renderer queue submissions, got {count}')
    present = 's_d3d.swap_chain->lpVtbl->Present(s_d3d.swap_chain, 1, 0);'
    if text.count(present) != 1:
        raise ValueError('Pinned swap chain Present changed')
    text = text.replace(present, present + '\n        s_d3d.queue_work_pending = 1;')
    text = replace_once(text, '    move_to_next_frame();',
                        '    move_to_next_frame(s_present_this_frame);')
    text = replace_once(
        text,
        'static void render_frame(void)\n{',
        '''static int port_allow_parity_overlap(void)
{
    static int env_checked = 0, env_blocked = 0;
    if (!env_checked) {
        env_blocked = getenv("RSX_CAP") != NULL || getenv("PORT_DISPLAY_PROBE") != NULL;
        env_checked = 1;
    }
    const int legacy_atlas = s_d3d.tex_bound && (!s_d3d.tex_ready || s_d3d.tex_dirty) &&
                             s_d3d.srv_heap && s_d3d.pipeline_state_tex;
    return port_async_1d70_enabled() && !env_blocked &&
           !s_d3d.vb_offset && !legacy_atlas && !port_zpass_queries &&
           !port_renderer_options()->save_target;
}

static void render_frame(void)
{''',
    )
    text = replace_once(
        text,
        '     * costs little. */\n    wait_for_gpu();',
        '''     * costs little. */
    const u32 alloc_idx = (u32)(s_d3d.vp_parity & (PORT_VP_PARITIES - 1));
    if (port_allow_parity_overlap()) {
        port_wait_parity(alloc_idx, PORT_WAIT_SHARED_REUSE);
    } else {
        port_wait_for_tail(PORT_WAIT_SHARED_REUSE);
    }''',
    )
    text = replace_once(text, '    s_present_this_frame=1;\n    wait_for_gpu();',
                        '    s_present_this_frame=1;\n    port_wait_for_tail(PORT_WAIT_COMPLETION);')
    text = replace_once(text, '        s_present_this_frame = has_display;\n        render_frame();',
                        '        s_present_this_frame = has_display;\n'
                        '        port_renderer_flush_pending_indexed();\n'
                        '        const PortQueueCause previous = port_queue_cause;\n'
                        '        port_queue_cause = PORT_QUEUE_PRESENT;\n'
                        '        render_frame();\n        port_queue_cause = previous;')
    text = prepare_queue_timestamps(text)
    text = replace_once(
        text,
        '''    /* Reset command allocator and list */
    s_d3d.cmd_allocators[fi]->lpVtbl->Reset(s_d3d.cmd_allocators[fi]);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, s_d3d.cmd_allocators[fi], NULL);''',
        '''    /* Reset command allocator and list */
    ID3D12CommandAllocator* active_alloc = s_d3d.parity_allocators[alloc_idx]
        ? s_d3d.parity_allocators[alloc_idx] : s_d3d.cmd_allocators[fi];
    active_alloc->lpVtbl->Reset(active_alloc);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, active_alloc, NULL);''',
    )
    text = replace_once(
        text,
        '            int seen_small_vp = 0, captured = 0;\n'
        '            for (u32 d = 0; d < s_d3d.draw_count && d < MAX_DRAWS; d++) {',
        '            int seen_small_vp = 0, captured = 0;\n'
        '            port_tex_prepass_begin();\n'
        '            for (u32 d = 0; d < s_d3d.draw_count && d < MAX_DRAWS; d++) {',
    )
    text = replace_once(
        text,
        '            if (cur_rt >= 0) {\n'
        '                s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(s_d3d.cmd_list, 1, &rtv_handle, FALSE, dsv_handle.ptr ? &dsv_handle : NULL);',
        '            port_tex_prepass_end();\n'
        '            if (cur_rt >= 0) {\n'
        '                s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(s_d3d.cmd_list, 1, &rtv_handle, FALSE, dsv_handle.ptr ? &dsv_handle : NULL);',
    )
    text = replace_once(
        text,
        '    int uses_c03;\n} VPVSEntry;',
        '''    int uses_c03;
    struct { u16 lo, cnt; } const_runs[16];
    u8 const_run_count;
    u8 const_indirect;
} VPVSEntry;

static void port_vp_analyze_consts(const char* hlsl, VPVSEntry* ve)
{
    ve->const_run_count = 0;
    ve->const_indirect = 0;
    if (!hlsl) { ve->const_indirect = 1; return; }
    u64 mask[8] = {0};
    const char* p = hlsl;
    while ((p = strstr(p, "vp_c[")) != NULL) {
        /* Skip the cbuffer declaration itself: float4 vp_c[512]; */
        if (p >= hlsl + 7 && memcmp(p - 7, "float4 ", 7) == 0) {
            p += 5;
            continue;
        }
        p += 5;
        if (*p < '0' || *p > '9') { ve->const_indirect = 1; return; }
        unsigned idx = 0;
        while (*p >= '0' && *p <= '9') {
            idx = idx * 10u + (unsigned)(*p - '0');
            if (idx >= RSX_MAX_VERTEX_CONSTANTS) { ve->const_indirect = 1; return; }
            ++p;
        }
        if (*p != ']') { ve->const_indirect = 1; return; }
        mask[idx >> 6] |= 1ull << (idx & 63u);
    }
    unsigned runs = 0, i = 0;
    while (i < RSX_MAX_VERTEX_CONSTANTS) {
        if (!(mask[i >> 6] & (1ull << (i & 63u)))) { ++i; continue; }
        unsigned lo = i;
        while (i < RSX_MAX_VERTEX_CONSTANTS && (mask[i >> 6] & (1ull << (i & 63u)))) ++i;
        if (runs >= 16u) { ve->const_indirect = 1; ve->const_run_count = 0; return; }
        ve->const_runs[runs].lo = (u16)lo;
        ve->const_runs[runs].cnt = (u16)(i - lo);
        ++runs;
    }
    ve->const_run_count = (u8)runs;
}''',
    )
    text = replace_once(
        text,
        '    s_d3d.vp_vs[slot].uses_c03 =\n'
        '        (strstr(hlsl, "vp_c[0]") || strstr(hlsl, "vp_c[1]") ||\n'
        '         strstr(hlsl, "vp_c[2]") || strstr(hlsl, "vp_c[3]")) ? 1 : 0;',
        '    s_d3d.vp_vs[slot].uses_c03 =\n'
        '        (strstr(hlsl, "vp_c[0]") || strstr(hlsl, "vp_c[1]") ||\n'
        '         strstr(hlsl, "vp_c[2]") || strstr(hlsl, "vp_c[3]")) ? 1 : 0;\n'
        '    port_vp_analyze_consts(hlsl, &s_d3d.vp_vs[slot]);',
    )
    text = replace_once(
        text,
        '    char* dst = (char*)s_d3d.vp_cb_mapped\n'
        '        + ((u64)s_d3d.vp_parity * MAX_DRAWS + slot) * VP_CB_STRIDE;\n'
        '    memcpy(dst, st->vertex_constants, RSX_MAX_VERTEX_CONSTANTS * 16);',
        '    char* dst = (char*)s_d3d.vp_cb_mapped\n'
        '        + ((u64)s_d3d.vp_parity * MAX_DRAWS + slot) * VP_CB_STRIDE;\n'
        '    if (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n && !s_d3d.vp_vs[vs_idx].const_indirect) {\n'
        '        const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];\n'
        '        for (unsigned ri = 0; ri < ve->const_run_count; ++ri) {\n'
        '            const size_t off = (size_t)ve->const_runs[ri].lo * 16u;\n'
        '            const size_t len = (size_t)ve->const_runs[ri].cnt * 16u;\n'
        '            memcpy(dst + off, (const char*)st->vertex_constants + off, len);\n'
        '        }\n'
        '    } else {\n'
        '        memcpy(dst, st->vertex_constants, RSX_MAX_VERTEX_CONSTANTS * 16);\n'
        '    }',
    )
    text = replace_once(
        text,
        '    port_queue_gpu_profile_release();',
        '    port_mesh_cache_shutdown();\n    port_async_labels_shutdown();\n    port_queue_gpu_profile_release();',
    )
    return text + '''
void port_renderer_submit_for(PortQueueCause cause)
{
    port_renderer_flush_pending_indexed();
    const PortQueueCause previous = port_queue_cause;
    port_queue_cause = cause;
    port_renderer_submit_pending();
    port_queue_cause = previous;
}

void port_renderer_submit_1d70(unsigned int guest_ea, unsigned int value)
{
    port_renderer_flush_pending_indexed();
    if (!s_d3d.initialized || !s_d3d.device || !s_d3d.fence) {
        port_async_label_publish_now(guest_ea, value);
        return;
    }
    if (!port_async_1d70_enabled() || !port_allow_parity_overlap()) {
        if (s_d3d.draw_count) {
            port_renderer_submit_for(PORT_QUEUE_SEMAPHORE_1D70);
        } else {
            port_wait_for_tail(PORT_WAIT_COMPLETION);
        }
        port_async_label_publish_now(guest_ea, value);
        return;
    }
    if (!s_d3d.draw_count) {
        const u64 completed = s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence);
        if (s_d3d.queue_work_pending || port_async_labels_pending() ||
            (s_d3d.queue_ticket && completed != UINT64_MAX && completed < s_d3d.queue_ticket)) {
            const u64 ticket = port_queue_cover_tail();
            if (!port_async_labels_enqueue(s_d3d.fence, ticket, guest_ea, value)) {
                port_queue_check(port_wait_queue_ticket(ticket, PORT_WAIT_COMPLETION),
                                 "publish fallback empty 1d70 label");
                port_async_label_publish_now(guest_ea, value);
            }
        } else {
            port_async_label_publish_now(guest_ea, value);
        }
        return;
    }
    const PortQueueCause previous = port_queue_cause;
    port_queue_cause = PORT_QUEUE_SEMAPHORE_1D70;
    port_async_batch = 1;
    port_async_label_ea = guest_ea;
    port_async_label_val = value;
    s_present_this_frame = 0;
    render_frame();
    s_present_this_frame = 1;
    port_async_batch = 0;
    port_queue_cause = previous;
}
#include "checks/queue_fence.inc"
#include "checks/screen_copy_gpu.inc"
'''
