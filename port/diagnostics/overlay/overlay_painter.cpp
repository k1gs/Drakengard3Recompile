#include "overlay_painter.h"

#include <cstdio>
#include <climits>
#include <cstring>
#include <vector>

namespace port_overlay_painter
{
namespace
{
void field(HDC dc, int x, int y, int value_x, const char *label, const char *value,
           COLORREF color)
{
    SetTextColor(dc, color);
    TextOutA(dc, x, y, label, static_cast<int>(std::strlen(label)));
    TextOutA(dc, value_x, y, value, static_cast<int>(std::strlen(value)));
}
}

void paint_hdc(HDC dc, unsigned width, unsigned height, unsigned dpi,
               const PortOverlayMetrics &metrics)
{
    RECT bounds{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    HBRUSH background = CreateSolidBrush(RGB(12, 16, 22));
    FillRect(dc, &bounds, background);
    DeleteObject(background);
    SetBkMode(dc, TRANSPARENT);
    HFONT font = CreateFontA(MulDiv(15, dpi, USER_DEFAULT_SCREEN_DPI), 0, 0, 0, FW_NORMAL,
                             FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, "Consolas");
    HGDIOBJ previous = SelectObject(dc, font);
    const int scale = static_cast<int>(dpi);
    const int x = MulDiv(10, scale, USER_DEFAULT_SCREEN_DPI);
    const int value_x = MulDiv(116, scale, USER_DEFAULT_SCREEN_DPI);
    char value[64];
    std::snprintf(value, sizeof(value), "%llu", metrics.guest_flips);
    field(dc, x, MulDiv(10, scale, USER_DEFAULT_SCREEN_DPI), value_x, "Flips", value,
          RGB(118, 206, 255));
    std::snprintf(value, sizeof(value), "%.1f", metrics.fps);
    field(dc, x, MulDiv(32, scale, USER_DEFAULT_SCREEN_DPI), value_x, "FPS", value,
          RGB(230, 236, 242));
    std::snprintf(value, sizeof(value), "%.1f ms", metrics.frametime_ms);
    field(dc, x, MulDiv(54, scale, USER_DEFAULT_SCREEN_DPI), value_x, "Frame", value,
          RGB(230, 236, 242));
    std::snprintf(value, sizeof(value), "%ux%u", metrics.guest_width, metrics.guest_height);
    field(dc, x, MulDiv(76, scale, USER_DEFAULT_SCREEN_DPI), value_x, "Guest", value,
          RGB(230, 236, 242));
    std::snprintf(value, sizeof(value), "%ux%u", metrics.output_width, metrics.output_height);
    field(dc, x, MulDiv(98, scale, USER_DEFAULT_SCREEN_DPI), value_x, "Output", value,
          RGB(230, 236, 242));
    SelectObject(dc, previous);
    DeleteObject(font);
}

bool paint_bgra(void *bits, unsigned width, unsigned height, unsigned stride,
                unsigned dpi, const PortOverlayMetrics &metrics)
{
    if (!bits || width == 0 || height == 0 || width > (UINT_MAX / 4u) ||
        stride < width * 4u)
        return false;
    if (width < kWidth * dpi / USER_DEFAULT_SCREEN_DPI ||
        height < kHeight * dpi / USER_DEFAULT_SCREEN_DPI)
        return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *dib_bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc)
        return false;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
    if (!bitmap || !dib_bits) {
        if (bitmap) DeleteObject(bitmap);
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ previous = SelectObject(dc, bitmap);
    paint_hdc(dc, width, height, dpi, metrics);
    GdiFlush();
    const unsigned source_stride = width * 4;
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(static_cast<unsigned char *>(bits) + y * stride,
                    static_cast<const unsigned char *>(dib_bits) + y * source_stride,
                    source_stride);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return true;
}
} // namespace port_overlay_painter
