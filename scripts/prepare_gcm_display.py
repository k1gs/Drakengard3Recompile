"""Display-buffer and scanout queue preparation for the GCM compatibility source."""

from compat_source import resolve_local_includes, write_if_changed


def prepare_display_queue(text, source, sdk, output):
    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError('Pinned display queue anchor changed: ' + old[:80])
        text = text.replace(old, new)

    # The guest export returns a signed buffer ID, including -1 for a stale
    # index. The upstream declaration returns a host pointer to display info.
    header = source.with_suffix('.h')
    decl = 'CellGcmDisplayInfo* cellGcmGetDisplayBufferByFlipIndex(u32 index)'
    contents = header.read_text(encoding='utf-8')
    if contents.count(decl) != 1:
        raise ValueError('Pinned flip-index return type changed')
    contents = contents.replace(decl, 's32 cellGcmGetDisplayBufferByFlipIndex(u32 index)')
    write_if_changed(output / 'cellGcmSys_compat.h', resolve_local_includes(contents, header, sdk))
    replace('#include "libs/video/cellGcmSys.h"', '#include "cellGcmSys_compat.h"')

    for signature in (decl, 's32 cellGcmSetFlipImmediate(u32 bufferId)'):
        begin = text.index(signature + '\n{')
        end = text.index('\n}\n', begin) + len('\n}\n')
        text = text[:begin] + text[end:]

    anchor = 'static u32 s_sema_resume_arg;'
    replace(anchor, '#include "rsx/fifo/display_queue.inc"\n' + anchor)
    replace('static void port_sema_reset(void)\n{',
            'static void port_sema_reset(void)\n{\n    port_display_queue_reset();')
    replace('void port_gcm_contract_begin(u32 ea) {',
            'void port_gcm_contract_begin(u32 ea) {\n    port_display_queue_reset();')
    # E940/E944 queue scanout for a head. E920/E924 actually flip it.
    anchor = '                } else if (mfull == 0xE920u || mfull == 0xE924u) {'
    replace(anchor, '''                } else if (mfull == 0xE940u || mfull == 0xE944u) {
                    const u32 buffer = vm_read32(dea);
                    if (buffer < CELL_GCM_MAX_DISPLAY_BUFFER_NUM) {
                        extern void port_rsx_display_queued(u32, u32);
                        port_renderer_submit_for(PORT_QUEUE_DISPLAY);
                        if (mfull == 0xE944u) port_display_packet_ready(buffer);
                        port_rsx_display_queued((mfull - 0xE940u) / 4, buffer);
                    }
''' + anchor)
    return text
