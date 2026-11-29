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
    text = replace_once(text, '     * costs little. */\n    wait_for_gpu();',
                        '     * costs little. */\n    port_wait_for_tail(PORT_WAIT_SHARED_REUSE);')
    text = replace_once(text, '    s_present_this_frame=1;\n    wait_for_gpu();',
                        '    s_present_this_frame=1;\n    port_wait_for_tail(PORT_WAIT_COMPLETION);')
    text = replace_once(text, '        s_present_this_frame = has_display;\n        render_frame();',
                        '        s_present_this_frame = has_display;\n'
                        '        const PortQueueCause previous = port_queue_cause;\n'
                        '        port_queue_cause = PORT_QUEUE_PRESENT;\n'
                        '        render_frame();\n        port_queue_cause = previous;')
    text = prepare_queue_timestamps(text)
    return text + '''
void port_renderer_submit_for(PortQueueCause cause)
{
    const PortQueueCause previous = port_queue_cause;
    port_queue_cause = cause;
    port_renderer_submit_pending();
    port_queue_cause = previous;
}
#include "checks/queue_fence.inc"
#include "checks/screen_copy_gpu.inc"
'''
