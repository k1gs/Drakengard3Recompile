#include "frame_capture.h"
#include "runtime/overlay_window.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr unsigned kBmpHeader = 54;

struct FrameFile {
    std::string path;
    std::string temporary;
    unsigned width;
    unsigned height;
    unsigned row_bytes;
};

// The renderer and the FLIP clock share the presentation thread.
bool inside_guest_present = false;
std::vector<FrameFile> pending_frames;

void store_u32(unsigned char *dst, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        dst[i] = static_cast<unsigned char>(value >> (8 * i));
}

bool write_pixels(FILE *file, const FrameFile &frame, const unsigned char *rgba, unsigned pitch)
{
    const unsigned image_bytes = frame.row_bytes * frame.height;
    unsigned char header[kBmpHeader] = {'B', 'M'};
    store_u32(header + 2, kBmpHeader + image_bytes);
    store_u32(header + 10, kBmpHeader);
    store_u32(header + 14, 40);
    store_u32(header + 18, frame.width);
    store_u32(header + 22, frame.height);
    header[26] = 1;
    header[28] = 24;
    store_u32(header + 34, image_bytes);
    if (std::fwrite(header, 1, sizeof(header), file) != sizeof(header))
        return false;

    std::vector<unsigned char> row(frame.row_bytes, 0);
    for (unsigned y = frame.height; y > 0; --y) {
        const auto *src = rgba + static_cast<size_t>(y - 1) * pitch;
        for (unsigned x = 0; x < frame.width; ++x) {
            row[x * 3] = src[x * 4 + 2];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4];
        }
        if (std::fwrite(row.data(), 1, row.size(), file) != row.size())
            return false;
    }
    return true;
}

bool write_panel(FILE *file, const FrameFile &frame, const PortOverlayPanel &panel,
                 PortOverlayMetrics &metrics)
{
    if (!panel.width || !panel.height || panel.x >= frame.width || panel.y >= frame.height)
        return false;
    // The panel is a top-down BGRA DIB. The screenshot is a bottom-up 24-bit BMP.
    std::vector<unsigned char> tile(static_cast<size_t>(panel.width) * panel.height * 4);
    if (!port_overlay_capture_panel(tile.data(), panel.width, panel.height, panel.width * 4, &metrics))
        return false;
    const unsigned width = (std::min)(panel.width, frame.width - panel.x);
    const unsigned height = (std::min)(panel.height, frame.height - panel.y);
    std::vector<unsigned char> row(static_cast<size_t>(width) * 3);
    for (unsigned y = 0; y < height; ++y) {
        const auto *src = tile.data() + static_cast<size_t>(y) * panel.width * 4;
        for (unsigned x = 0; x < width; ++x)
            std::memcpy(row.data() + x * 3, src + x * 4, 3);
        const auto bottom_row = static_cast<std::int64_t>(frame.height - 1 - panel.y - y);
        const auto offset = kBmpHeader + bottom_row * frame.row_bytes + panel.x * 3;
        if (_fseeki64(file, offset, SEEK_SET) ||
            std::fwrite(row.data(), 1, row.size(), file) != row.size())
            return false;
    }
    return true;
}

void finish_frame(const FrameFile &frame)
{
    PortOverlayMetrics metrics{};
    const auto panel = port_overlay_capture_geometry();
    FILE *file = std::fopen(frame.temporary.c_str(), "r+b");
    bool painted = false;
    if (file) {
        painted = write_panel(file, frame, panel, metrics);
        if (std::fclose(file)) painted = false;
    }
    if (!painted || !MoveFileExA(frame.temporary.c_str(), frame.path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::fprintf(stderr, "[frame-overlay] could not publish %s\n", frame.path.c_str());
        std::remove(frame.temporary.c_str());
        return;
    }
    std::fprintf(stderr, "[frame-overlay] file=\"%s\" flips=%llu fps=%.1f frame_ms=%.1f "
                 "guest=%ux%u output=%ux%u panel=%u,%u,%u,%u\n",
                 frame.path.c_str(), metrics.guest_flips, metrics.fps, metrics.frametime_ms,
                 metrics.guest_width, metrics.guest_height, metrics.output_width, metrics.output_height,
                 panel.x, panel.y, panel.width, panel.height);
}
} // namespace

extern "C" void port_capture_begin_guest_present(void)
{
    inside_guest_present = true;
}

extern "C" void port_capture_end_guest_present(void)
{
    inside_guest_present = false;
    for (const auto &frame : pending_frames)
        finish_frame(frame);
    pending_frames.clear();
}

extern "C" int port_write_frame_bmp(const char *path, const unsigned char *rgba,
                                    unsigned width, unsigned height, unsigned pitch, int display_frame)
{
    if (!path || !rgba || !width || !height || static_cast<std::uint64_t>(width) * 4 > pitch)
        return 0;
    const std::uint64_t row_bytes = (static_cast<std::uint64_t>(width) * 3 + 3) & ~std::uint64_t(3);
    if (row_bytes * height + kBmpHeader > (std::numeric_limits<std::uint32_t>::max)() ||
        height > static_cast<unsigned>((std::numeric_limits<int>::max)()))
        return 0;
    FrameFile frame{path, {}, width, height, static_cast<unsigned>(row_bytes)};
    const bool annotate = inside_guest_present && display_frame;
    if (annotate)
        frame.temporary = frame.path + "." + std::to_string(GetCurrentProcessId()) + ".pending";
    const char *destination = annotate ? frame.temporary.c_str() : frame.path.c_str();
    FILE *file = std::fopen(destination, annotate ? "wbx" : "wb");
    if (!file) return 0;
    bool ok = write_pixels(file, frame, rgba, pitch);
    if (std::fclose(file)) ok = false;
    if (!ok) {
        std::remove(destination);
        return 0;
    }
    if (annotate) pending_frames.push_back(std::move(frame));
    return 1;
}
