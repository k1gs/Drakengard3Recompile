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
    const char* requested = getenv("PORT_VIDEO_MODE");
    const int wants_hd = requested && strcmp(requested, "720p") == 0;
    const int chosen = mode.resolution_id == (wants_hd ? 2 : 1) &&
                       vm_read32(entry + 4) == (wants_hd ? 4u : 1u) &&
                       vm_read32(entry) == 1 && vm_read32(entry + 8) == 2;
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
    fprintf(stderr, "[compat-check] video mode id=%u %ux%u guest mode offset=32 size=456 %s\n",
            mode.resolution_id, mode.width, mode.height, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
