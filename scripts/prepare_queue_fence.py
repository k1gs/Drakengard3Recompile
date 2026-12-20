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
        '#define SRV_HEAP_SIZE (DRAW_SRV_BASE + 2 * MAX_DRAWS * PORT_TEXTURE_UNITS)',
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
    const u32 alloc_idx = (u32)(s_d3d.vp_parity & 1);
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
    s_d3d.cmd_allocators[alloc_idx]->lpVtbl->Reset(s_d3d.cmd_allocators[alloc_idx]);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, s_d3d.cmd_allocators[alloc_idx], NULL);''',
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
