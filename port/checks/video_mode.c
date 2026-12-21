#include "cellVideoOut.h"
#include "runtime/video_mode.h"
#include "ppu_memory.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

extern s32 cellVideoOutGetResolutionAvailability(u32, u32, u32, u32);

int port_check_video_mode(void)
{
    const uint32_t table = 0x0199ec10;
    const uint32_t entry = table + 36;
    vm_write32(table, 2);
    vm_write32(table + 4, 2);
    vm_write32(table + 8, 2);
    vm_write32(entry, 1);
    vm_write32(entry + 4, 4);
    vm_write32(entry + 8, 2);
    for (unsigned i = 0; i < 3; ++i) vm_write32(table + 120 + i * 4, UINT32_MAX);
    port_prepare_video_mode();
    const PortVideoMode mode = port_video_mode();
    const PortRenderScale scale = port_render_scale();
    const char* requested_scale = getenv("PORT_RENDER_SCALE");
    const char* requested_mode = getenv("PORT_VIDEO_MODE");
    uint32_t expected_num = 3, expected_den = 2;
    if (requested_scale && *requested_scale) {
        if (strcmp(requested_scale, "1") == 0 || strcmp(requested_scale, "1.0") == 0 ||
            strcmp(requested_scale, "1x") == 0 || strcmp(requested_scale, "1.0x") == 0) {
            expected_num = 1; expected_den = 1;
        } else if (strcmp(requested_scale, "1.5") == 0 || strcmp(requested_scale, "1.5x") == 0) {
            expected_num = 3; expected_den = 2;
        } else if (strcmp(requested_scale, "2") == 0 || strcmp(requested_scale, "2.0") == 0 ||
                   strcmp(requested_scale, "2x") == 0 || strcmp(requested_scale, "2.0x") == 0) {
            expected_num = 2; expected_den = 1;
        } else if (strcmp(requested_scale, "3") == 0 || strcmp(requested_scale, "3.0") == 0 ||
                   strcmp(requested_scale, "3x") == 0 || strcmp(requested_scale, "3.0x") == 0) {
            expected_num = 3; expected_den = 1;
        }
    } else if (requested_mode && *requested_mode) {
        if (strcmp(requested_mode, "720p") == 0) { expected_num = 1; expected_den = 1; }
        else if (strcmp(requested_mode, "1440p") == 0) { expected_num = 2; expected_den = 1; }
        else if (strcmp(requested_mode, "2160p") == 0 || strcmp(requested_mode, "4k") == 0 ||
                 strcmp(requested_mode, "4K") == 0) { expected_num = 3; expected_den = 1; }
    }
    const int chosen = mode.resolution_id == CELL_VIDEO_OUT_RESOLUTION_720 &&
                       mode.width == 1280 && mode.height == 720 &&
                       vm_read32(entry + 4) == 4u &&
                       vm_read32(entry) == 1 && vm_read32(entry + 8) == 2 &&
                       scale.num == expected_num && scale.den == expected_den &&
                       scale.output_width == (uint16_t)(1280u * expected_num / expected_den) &&
                       scale.output_height == (uint16_t)(720u * expected_num / expected_den);
    const uintptr_t ea = 0x12000;
    uint8_t* info = vm_base + ea;
    memset(info - 1, 0xbe, 458);
    int ok = chosen && cellVideoOutGetDeviceInfo(0, 0, (CellVideoOutDeviceInfo*)ea) == 0;
    ok &= info[-1] == 0xbe && info[456] == 0xbe && info[455] == 0;
    ok &= info[0] == 1 && info[4] == 1 && info[5] == 1;
    ok &= info[32] == mode.resolution_id && info[33] == 1 && info[35] == 2;
    ok &= info[38] == 0 && info[39] == 5;
    ok &= cellVideoOutGetResolutionAvailability(0, info[32], info[35], 0) == 1;
    ok &= cellVideoOutGetResolutionAvailability(0, 0, 0, 0) == 0;
    uint8_t* size = vm_base + ea + 512;
    memset(size, 0xcc, 4);
    CellVideoOutResolution* guest_size = (CellVideoOutResolution*)(ea + 512);
    ok &= (u32)cellVideoOutGetResolution(0, guest_size) == 0x8002b222u && size[0] == 0xcc;
    ok &= cellVideoOutGetResolution(info[32], guest_size) == 0;
    ok &= (size[0] << 8 | size[1]) == mode.width && (size[2] << 8 | size[3]) == mode.height;
    vm_write32(entry + 4, 4);
    vm_write32(table, 0xff);
    port_prepare_video_mode();
    ok &= port_video_mode().resolution_id == 2 && vm_read32(entry + 4) == 4;
    port_set_render_scale_for_test(2, 1);
    ok &= port_render_scale().output_width == 2560 && port_render_scale().output_height == 1440;
    port_set_render_scale_for_test(3, 1);
    ok &= port_render_scale().output_width == 3840 && port_render_scale().output_height == 2160;
    port_set_render_scale_for_test(1, 1);
    ok &= port_render_scale().output_width == 1280 && port_render_scale().output_height == 720;
    fprintf(stderr, "[compat-check] video mode guest=%ux%u id=%u scale=%u/%u out=%ux%u offset=32 size=456 %s\n",
            mode.width, mode.height, mode.resolution_id,
            scale.num, scale.den, scale.output_width, scale.output_height, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
