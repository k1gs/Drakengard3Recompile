"""Prepare native gamepad input and keyboard bindings without editing the SDK."""
from compat_source import resolve_local_includes, write_if_changed


def prepare(sdk, output):
    source = sdk / 'libs/input/cellPad.c'
    text = source.read_text(encoding='utf-8')
    changes = (
        ('#include "cellPad.h"', '#include "cellPad.h"\n#include "runtime/input_flags.h"'),
        ('    /* Digital buttons. hs->buttons packs',
         '    extern unsigned port_movie_skip_button(void);\n'
         '    const unsigned movie_start = port_movie_skip_button();\n'
         '    /* Digital buttons. hs->buttons packs'),
        ('(u16)(hs->buttons & 0xFF);', '(u16)((hs->buttons | movie_start) & 0xFF);'),
        ('{ VK_RETURN, CELL_PAD_CTRL_START },',
         '{ VK_ESCAPE, CELL_PAD_CTRL_START }, { VK_SPACE, CELL_PAD_CTRL_CROSS },\n'
         '        { VK_BACK, CELL_PAD_CTRL_CIRCLE },\n'
         '        { VK_RETURN, CELL_PAD_CTRL_START },'),
        ('if (!s_host_state[0].connected) pad_poll_keyboard();',
         'if (!s_host_state[0].connected || port_input_flag_enabled(getenv("PORT_KEYBOARD_ONLY"))) pad_poll_keyboard();'),
        ('s_st = e ? 1 : 0;\n        if (e)', 's_st = e && *e;\n        if (s_st)'),
        ('vm_write16((unsigned long long)ea + 4 + (unsigned int)_i * 2, data->button[_i]);',
         'vm_write16((unsigned long long)ea + 4 + (unsigned int)_i * 2, data->button[_i]);\n'
         '#if PAD_BACKEND_SDL2\n'
         '        port_pad_trace_report(port_no, data);\n'
         '#endif'),
    )
    for old, new in changes:
        if text.count(old) != 1:
            raise ValueError('Pinned input anchor changed: ' + old)
        text = text.replace(old, new)
    for flag in ('PAD_AUTOPRESS', 'YDKJ_INJECT_PAD', 'PAD_NO_KEYBOARD', 'PAD_ALWAYS_CHANGE'):
        value = f'getenv("{flag}")'
        old = f'{value} ? 1 : 0'
        if text.count(old) != 1:
            raise ValueError('Pinned input flag changed: ' + flag)
        text = text.replace(old, f'port_input_flag_enabled({value})')
    # The Windows keyboard fallback must also be available with SDL input.
    begin = text.index('/* Keyboard fallback for port 0.')
    end = text.index('static void pad_poll_xinput(void)', begin)
    keyboard = text[begin:end]
    text = text[:begin] + text[end:]
    marker = '#if PAD_BACKEND_XINPUT\n\n/* Deadzone'
    if text.count(marker) != 1:
        raise ValueError('Pinned XInput backend anchor changed')
    text = text.replace(marker, keyboard + marker)
    begin = text.index('static u8 pad_sdl_axis_to_u8(int raw)')
    end = text.index('#endif /* PAD_BACKEND_SDL2 */', begin)
    text = text[:begin] + '#include "runtime/gamepad_sdl.inc"\n\n' + text[end:]
    changes = (
        ('#include <SDL2/SDL.h>', '#include <SDL.h>'),
        ('static SDL_GameController* s_sdl_controllers[PAD_MAX_HOST_PORTS];\nstatic int s_sdl_inited = 0;', ''),
        ('    pad_init_backend();', '''    pad_init_backend();
#if PAD_BACKEND_SDL2
    if(!port_pad_init_ok) {
        pad_shutdown_backend();s_pad_initialized=0;
        return CELL_PAD_ERROR_FATAL;
    }
#endif'''),
    )
    for old, new in changes:
        if text.count(old) != 1:
            raise ValueError('Pinned SDL input anchor changed: ' + old)
        text = text.replace(old, new)
    begin = text.index('#if PAD_BACKEND_SDL2', text.index('s32 cellPadSetActDirect('))
    end = text.index('#endif', begin) + len('#endif')
    text = text[:begin] + '''#if PAD_BACKEND_SDL2
    return port_pad_request_rumble(port_no,
        (Uint16)(param->motor[CELL_PAD_ACTUATOR_PARAM_LARGE]*257u),
        param->motor[CELL_PAD_ACTUATOR_PARAM_SMALL]?65535u:0u);
#endif''' + text[end:]
    # A partial analog trigger retains its pressure value; injected digital
    # buttons still receive full pressure when the backend supplied none.
    old = '&& data->button[pm[k].off] < 255)'
    if text.count(old) != 1:
        raise ValueError('Pinned pressure anchor changed')
    text = text.replace(old, '&& data->button[pm[k].off] == 0)')
    text += '\n#if PAD_BACKEND_SDL2\n#include "checks/gamepad_checks.inc"\n#endif\n'
    write_if_changed(output / 'cellPad_compat.c', resolve_local_includes(text, source, sdk))
