"""Track the submission horizon of the renderer's single D3D12 queue."""
import re


def prepare(text):
    state = '    u64          fence_values[FRAME_COUNT];'
    if text.count(state) != 1:
        raise ValueError('Pinned D3D12 frame fence state changed')
    text = text.replace(state, state + '\n    u64 queue_ticket;\n    int queue_work_pending;')

    start = text.index('static void wait_for_gpu(void)\n{')
    end = text.index('\n}', text.index('static void move_to_next_frame(void)\n{', start)) + 2
    text = text[:start] + '#include "renderer_queue_fence.inc"\n' + text[end:]

    # Match only the production queue, excluding independently owned GPU tests.
    execute = r's_d3d\.cmd_queue->lpVtbl->ExecuteCommandLists\(s_d3d\.cmd_queue,\s*1,\s*(\w+)\);'
    text, count = re.subn(execute, r'port_execute_render_list(\1);', text)
    if count != 3:
        raise ValueError(f'Expected three renderer queue submissions, got {count}')
    present = 's_d3d.swap_chain->lpVtbl->Present(s_d3d.swap_chain, 1, 0);'
    if text.count(present) != 1:
        raise ValueError('Pinned swap chain Present changed')
    text = text.replace(present, present + '\n        s_d3d.queue_work_pending = 1;')
    return text + '\n#include "checks/queue_fence.inc"\n'
