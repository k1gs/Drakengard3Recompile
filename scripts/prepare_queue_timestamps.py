"""Install opt-in GPU timestamp hooks around the renderer's draw list."""


def prepare(text):
    def append(anchor, addition):
        nonlocal text
        if text.count(anchor) != 1:
            raise ValueError('Pinned GPU timestamp boundary changed: ' + anchor)
        text = text.replace(anchor, anchor + '\n    ' + addition)

    append('''    if (init_d3d12(width, height) != 0) {
        printf("[D3D12] ERROR: D3D12 initialization failed\\n");
        return -1;
    }''', 'port_queue_gpu_profile_init();')
    append('''    /* Reset command allocator and list */
    s_d3d.cmd_allocators[fi]->lpVtbl->Reset(s_d3d.cmd_allocators[fi]);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, s_d3d.cmd_allocators[fi], NULL);''',
           'port_queue_gpu_profile_begin(s_d3d.cmd_list, port_queue_cause);')
    append('    /* Close and execute */\n    port_zpass_resolve();',
           'port_queue_gpu_profile_end(s_d3d.cmd_list);')
    append('    ID3D12CommandList* cmd_lists[] = {(ID3D12CommandList*)s_d3d.cmd_list};',
           'port_queue_gpu_profile_execute();')
    append('''void rsx_d3d12_backend_shutdown(void)
{
    if (!s_d3d.initialized) return;

    wait_for_gpu();''', 'port_queue_gpu_profile_release();')
    return text
