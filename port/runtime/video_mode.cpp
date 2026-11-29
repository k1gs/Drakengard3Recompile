#include "video_mode.h"
#include "cellVideoOut.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" uint32_t vm_read32(uint64_t);
extern "C" void vm_write32(uint64_t, uint32_t);

namespace
{
constexpr PortVideoMode hd{1280, 720, CELL_VIDEO_OUT_RESOLUTION_720};
constexpr PortVideoMode full_hd{1920, 1080, CELL_VIDEO_OUT_RESOLUTION_1080};
PortVideoMode active = hd;

// The title copies its (display mode, render mode, aspect) table to the stack
// at 0x008c5044. Its 1080p display entry selects the console's 480p fallback.
// Only the render preference changes. The title still negotiates the mode,
// computes its own pitches and allocates its own color and depth surfaces.
constexpr uint32_t table = 0x0199ec10;
constexpr uint32_t full_hd_entry = table + 3 * 12;
bool matches_preference(uint32_t row, uint32_t display, uint32_t render, uint32_t aspect)
{
    return vm_read32(row) == display && vm_read32(row + 4) == render && vm_read32(row + 8) == aspect;
}
}

extern "C" PortVideoMode port_video_mode() { return active; }

extern "C" void port_prepare_video_mode()
{
    const char* value = std::getenv("PORT_VIDEO_MODE");
    active = hd;
    if (!value || std::strcmp(value, "720p") != 0) {
        if (value && *value && std::strcmp(value, "1080p") != 0)
            std::fprintf(stderr, "[video] Unknown PORT_VIDEO_MODE '%s', using the default\n", value);
        if (matches_preference(table, 2, 2, 2) && matches_preference(full_hd_entry, 1, 4, 2) &&
            matches_preference(table + 10 * 12, UINT32_MAX, UINT32_MAX, UINT32_MAX)) {
            vm_write32(full_hd_entry + 4, CELL_VIDEO_OUT_RESOLUTION_1080);
            active = full_hd;
        } else {
            std::fprintf(stderr, "[video] Unrecognized display preferences, using 720p\n");
        }
    }
    cellVideoOut_set_resolution(active.resolution_id);
    std::fprintf(stderr, "[video] Selected display and render preference %ux%u\n", active.width, active.height);
}
