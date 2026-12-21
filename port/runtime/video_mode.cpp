#include "video_mode.h"
#include "cellVideoOut.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
constexpr PortVideoMode hd{1280, 720, CELL_VIDEO_OUT_RESOLUTION_720};
constexpr PortRenderScale scale_1x{1, 1, 1280, 720};
constexpr PortRenderScale scale_1_5x{3, 2, 1920, 1080};
constexpr PortRenderScale scale_2x{2, 1, 2560, 1440};
constexpr PortRenderScale scale_3x{3, 1, 3840, 2160};

PortVideoMode active = hd;
PortRenderScale active_scale = scale_1x;

bool parse_render_scale(const char* value, PortRenderScale& out)
{
    if (!value || !*value) return false;
    if (std::strcmp(value, "1") == 0 || std::strcmp(value, "1.0") == 0 ||
        std::strcmp(value, "1x") == 0 || std::strcmp(value, "1.0x") == 0) {
        out = scale_1x;
        return true;
    }
    if (std::strcmp(value, "1.5") == 0 || std::strcmp(value, "1.5x") == 0) {
        out = scale_1_5x;
        return true;
    }
    if (std::strcmp(value, "2") == 0 || std::strcmp(value, "2.0") == 0 ||
        std::strcmp(value, "2x") == 0 || std::strcmp(value, "2.0x") == 0) {
        out = scale_2x;
        return true;
    }
    if (std::strcmp(value, "3") == 0 || std::strcmp(value, "3.0") == 0 ||
        std::strcmp(value, "3x") == 0 || std::strcmp(value, "3.0x") == 0) {
        out = scale_3x;
        return true;
    }
    return false;
}
}

extern "C" PortVideoMode port_video_mode() { return active; }

extern "C" PortRenderScale port_render_scale() { return active_scale; }

extern "C" void port_set_render_scale_for_test(uint32_t num, uint32_t den)
{
    if (!num || !den) {
        active_scale = scale_1x;
        return;
    }
    const uint32_t ow = (uint32_t)(((uint64_t)hd.width * num + (den / 2u)) / den);
    const uint32_t oh = (uint32_t)(((uint64_t)hd.height * num + (den / 2u)) / den);
    active_scale = PortRenderScale{num, den, (uint16_t)ow, (uint16_t)oh};
}

extern "C" void port_prepare_video_mode()
{
    // Keep the guest on its native PS3 1280x720 mode so Scaleform UI, menus,
    // loading fades, and clipping stay 100% native, while scaling internal
    // D3D12 render targets, depth buffers, viewports, and scanout cleanly.
    active = hd;
    active_scale = scale_1_5x;

    const char* scale_env = std::getenv("PORT_RENDER_SCALE");
    PortRenderScale parsed = scale_1_5x;
    if (scale_env && *scale_env) {
        if (parse_render_scale(scale_env, parsed)) {
            active_scale = parsed;
        } else {
            std::fprintf(stderr, "[video] Unknown PORT_RENDER_SCALE '%s', using auto selection\n", scale_env);
            scale_env = nullptr;
        }
    }
    if (!scale_env || !*scale_env) {
        const char* mode_env = std::getenv("PORT_VIDEO_MODE");
        if (mode_env && *mode_env) {
            if (std::strcmp(mode_env, "720p") == 0) {
                active_scale = scale_1x;
            } else if (std::strcmp(mode_env, "1080p") == 0) {
                active_scale = scale_1_5x;
            } else if (std::strcmp(mode_env, "1440p") == 0) {
                active_scale = scale_2x;
            } else if (std::strcmp(mode_env, "2160p") == 0 || std::strcmp(mode_env, "4k") == 0 ||
                       std::strcmp(mode_env, "4K") == 0) {
                active_scale = scale_3x;
            } else {
                std::fprintf(stderr, "[video] Unknown PORT_VIDEO_MODE '%s', using default 1080p (1.5x)\n", mode_env);
            }
        }
    }

    cellVideoOut_set_resolution(active.resolution_id);
    std::fprintf(stderr, "[video] Guest %ux%u (id=%u), internal render scale %.2fx -> output %ux%u\n",
                 active.width, active.height, active.resolution_id,
                 (double)active_scale.num / (double)active_scale.den,
                 active_scale.output_width, active_scale.output_height);
}
