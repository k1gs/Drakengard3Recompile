"""Prepare the CellVideoOut wire layout and report the selected PC video mode."""
from compat_source import resolve_local_includes, write_if_changed


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'Pinned cellVideoOut anchor changed: {old[:70]}')
    return text.replace(old, new)


def prepare(sdk, output):
    directory = sdk / 'libs/video'
    header_path = directory / 'cellVideoOut.h'
    header = header_path.read_text(encoding='utf-8')
    for old, new in (
        ('CELL_VIDEO_OUT_OUTPUT_HDMI   5', 'CELL_VIDEO_OUT_OUTPUT_HDMI   1'),
        ('FORMAT_X8R8G8B8  1', 'FORMAT_X8R8G8B8  0'),
        ('FORMAT_X8B8G8R8  2', 'FORMAT_X8B8G8R8  1'),
        ('FORMAT_R16G16B16X16_FLOAT  10', 'FORMAT_R16G16B16X16_FLOAT  2'),
        ('    CellVideoOutDisplayMode availableModes[32];', '''    struct {
        u16 redX, redY, greenX, greenY, blueX, blueY, whiteX, whiteY;
        u32 gamma;
    } colorInfo;
    CellVideoOutDisplayMode availableModes[32];
    struct {
        u8 ksv[32 * 5], reserved[4];
        u32 count;
    } ksvList;'''),
    ):
        header = replace_once(header, old, new)
    for index in range(8):
        old = f'(CELL_ERROR_BASE_VIDEO | 0x{index + 1:02X})'
        header = replace_once(header, old, f'0x{0x8002B220 + index:08X}u')
    write_if_changed(output / 'cellVideoOut_compat.h',
                     resolve_local_includes(header, header_path, sdk))

    path = directory / 'cellVideoOut.c'
    source = path.read_text(encoding='utf-8')
    source = replace_once(source, '#include "cellVideoOut.h"', '''#include "cellVideoOut_compat.h"
#include "runtime/video_mode.h"
#include <stddef.h>
_Static_assert(offsetof(CellVideoOutDeviceInfo, availableModes) == 32, "video mode table offset");
_Static_assert(sizeof(CellVideoOutDeviceInfo) == 456, "video device info size");''')
    source = replace_once(source, 'default:\n        *w = 1280; *h = 720;', 'default:\n        *w = 0; *h = 0;')
    source = replace_once(source, '    resolution = GUEST_PTR(resolution, CellVideoOutResolution*);',
                          '    if (!w) return CELL_VIDEO_OUT_ERROR_ILLEGAL_PARAMETER;\n'
                          '    resolution = GUEST_PTR(resolution, CellVideoOutResolution*);')
    source = replace_once(source, '    info = GUEST_PTR(info, CellVideoOutDeviceInfo*);',
                          '    if (deviceIndex != 0) return CELL_VIDEO_OUT_ERROR_DEVICE_NOT_FOUND;\n'
                          '    info = GUEST_PTR(info, CellVideoOutDeviceInfo*);')
    source = replace_once(source, 'info->state          = 2; /* connected */', 'info->state          = 1; /* available */')
    start = source.index('    /* Report supported modes */')
    end = source.index('    return CELL_OK;', start)
    source = source[:start] + '''    info->availableModeCount = 1;
    info->availableModes[0].resolutionId = port_video_mode().resolution_id;
    info->availableModes[0].scanMode = CELL_VIDEO_OUT_SCAN_MODE_PROGRESSIVE;
    info->availableModes[0].aspect = CELL_VIDEO_OUT_ASPECT_16_9;
    info->availableModes[0].refreshRates = ps3_bswap16(0x0005); /* 59.94 and 60 Hz */
''' + source[end:]
    source = replace_once(source, 'state->state = 0; /* disabled */', 'state->state = 1; /* disabled */')
    source = replace_once(source, '    s_resolution_id = config->resolutionId;', '''    if (config->resolutionId != port_video_mode().resolution_id)
        return CELL_VIDEO_OUT_ERROR_UNSUPPORTED_DISPLAY_MODE;
    if (!config->pitch)
        return CELL_VIDEO_OUT_ERROR_PARAMETER_OUT_OF_RANGE;
    s_resolution_id = config->resolutionId;''')
    source = replace_once(source, '''    (void)aspect; (void)option;
    printf("[cellVideoOut] GetResolutionAvailability(out=%u, res=%u) -> 1\\n",
           videoOut, resolutionId);
    return (videoOut == CELL_VIDEO_OUT_PRIMARY) ? 1 : 0;''', '''    (void)option;
    if (videoOut == CELL_VIDEO_OUT_SECONDARY) return 0;
    if (videoOut != CELL_VIDEO_OUT_PRIMARY) return CELL_VIDEO_OUT_ERROR_UNSUPPORTED_VIDEO_OUT;
    int available = resolutionId == port_video_mode().resolution_id &&
                    (aspect == CELL_VIDEO_OUT_ASPECT_AUTO || aspect == CELL_VIDEO_OUT_ASPECT_16_9);
    printf("[cellVideoOut] GetResolutionAvailability(out=%u, res=%u) -> %d\\n",
           videoOut, resolutionId, available);
    return available;''')
    write_if_changed(output / 'cellVideoOut_compat.c', resolve_local_includes(source, path, sdk))
