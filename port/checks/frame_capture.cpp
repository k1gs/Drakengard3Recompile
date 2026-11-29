#include "../diagnostics/frame_capture.h"
#include "../runtime/overlay_window.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
constexpr unsigned kWidth = 321, kHeight = 200, kPitch = kWidth * 4 + 12;
constexpr unsigned kHeader = 54;

bool exists(const std::string &path)
{
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool read_file(const std::string &path, std::vector<unsigned char> &data)
{
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    if (std::fseek(file, 0, SEEK_END) || std::ftell(file) < 0) {
        std::fclose(file);
        return false;
    }
    const long size = std::ftell(file);
    if (std::fseek(file, 0, SEEK_SET)) {
        std::fclose(file);
        return false;
    }
    data.resize(static_cast<size_t>(size));
    const bool ok = std::fread(data.data(), 1, data.size(), file) == data.size();
    std::fclose(file);
    return ok;
}

unsigned u32(const std::vector<unsigned char> &data, unsigned offset)
{
    return static_cast<unsigned>(data[offset]) |
           (static_cast<unsigned>(data[offset + 1]) << 8) |
           (static_cast<unsigned>(data[offset + 2]) << 16) |
           (static_cast<unsigned>(data[offset + 3]) << 24);
}

bool bmp_pixel(const std::vector<unsigned char> &data, unsigned x, unsigned y,
               unsigned width, unsigned height, unsigned char b, unsigned char g,
               unsigned char r)
{
    const unsigned row_bytes = (width * 3u + 3u) & ~3u;
    if (x >= width || y >= height || data.size() < kHeader + row_bytes * height)
        return false;
    const unsigned row = height - 1u - y;
    const size_t at = kHeader + static_cast<size_t>(row) * row_bytes + x * 3u;
    return data[at] == b && data[at + 1] == g && data[at + 2] == r;
}

std::string test_path(const char *stem)
{
    char temp[MAX_PATH]{};
    GetTempPathA(sizeof(temp), temp);
    char name[128]{};
    std::snprintf(name, sizeof(name), "d3_%s_%lu.bmp", stem,
                  static_cast<unsigned long>(GetCurrentProcessId()));
    return std::string(temp) + name;
}
}

extern "C" bool port_check_frame_capture(const PortOverlayMetrics &before)
{
    const std::string raw = test_path("raw");
    const std::string deferred = test_path("deferred");
    const std::string pending = deferred + "." +
        std::to_string(static_cast<unsigned long>(GetCurrentProcessId())) + ".pending";
    std::remove(raw.c_str());
    std::remove(deferred.c_str());
    std::remove(pending.c_str());

    std::vector<unsigned char> pixels(static_cast<size_t>(kPitch) * kHeight, 0);
    for (unsigned y = 0; y < kHeight; ++y) {
        for (unsigned x = 0; x < kWidth; ++x) {
            unsigned char *p = pixels.data() + static_cast<size_t>(y) * kPitch + x * 4u;
            p[0] = 0x10; // R
            p[1] = static_cast<unsigned char>(y == 0 ? 0x22 : 0x30); // G
            p[2] = static_cast<unsigned char>(x == 0 ? 0x33 : 0x40); // B
            p[3] = 0xff;
        }
    }
    const bool raw_write = port_write_frame_bmp(raw.c_str(), pixels.data(), kWidth, kHeight,
                                                 kPitch, 0) != 0;
    std::vector<unsigned char> raw_bytes;
    const bool raw_read = read_file(raw, raw_bytes);
    const unsigned raw_row = (kWidth * 3u + 3u) & ~3u;
    const bool raw_shape = raw_read && raw_bytes.size() == kHeader + raw_row * kHeight &&
        u32(raw_bytes, 18) == kWidth && u32(raw_bytes, 22) == kHeight &&
        raw_bytes[28] == 24;
    const bool raw_pixels = raw_shape &&
        bmp_pixel(raw_bytes, 0, 0, kWidth, kHeight, 0x33, 0x22, 0x10) &&
        bmp_pixel(raw_bytes, 1, 1, kWidth, kHeight, 0x40, 0x30, 0x10);

    port_capture_begin_guest_present();
    const bool deferred_write = port_write_frame_bmp(deferred.c_str(), pixels.data(), kWidth,
                                                      kHeight, kPitch, 1) != 0;
    const bool hidden_before_end = deferred_write && !exists(deferred) && exists(pending);
    port_overlay_guest_flip(before.guest_width, before.guest_height);
    port_capture_end_guest_present();
    std::vector<unsigned char> deferred_bytes;
    const bool published = exists(deferred) && !exists(pending) && read_file(deferred, deferred_bytes);
    const PortOverlayPanel panel = port_overlay_capture_geometry();
    const unsigned outside_x = panel.x ? 0u : panel.width + 1u;
    const bool deferred_shape = published && deferred_bytes.size() == kHeader + raw_row * kHeight;
    const bool outside_preserved = deferred_shape &&
        bmp_pixel(deferred_bytes, outside_x, 0, kWidth, kHeight, 0x33, 0x22, 0x10);
    const bool panel_written = deferred_shape &&
        bmp_pixel(deferred_bytes, panel.x, panel.y, kWidth, kHeight, 22, 16, 12);
    const PortOverlayMetrics after = port_overlay_metrics();
    const bool count_preserved = after.guest_flips == before.guest_flips + 1;

    std::remove(raw.c_str());
    std::remove(deferred.c_str());
    std::remove(pending.c_str());
    const bool ok = raw_write && raw_pixels && hidden_before_end && published &&
                    outside_preserved && panel_written && count_preserved;
    std::fprintf(stderr,
                 "[compat-check] frame capture raw=%d pixels=%d deferred-hidden=%d published=%d "
                 "outside=%d panel=%d count=%d %s\n",
                 raw_write, raw_pixels, hidden_before_end, published, outside_preserved,
                 panel_written, count_preserved, ok ? "PASS" : "FAIL");
    return ok;
}
