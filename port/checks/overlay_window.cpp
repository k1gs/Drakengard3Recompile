#include "../runtime/overlay_window.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

extern "C" bool port_check_frame_capture(const PortOverlayMetrics &before);

static bool has_text(const unsigned char* bits, int width, int height, int row)
{
    if (!bits) return false;
    for (int y = row * height / 126; y < (row + 20) * height / 126; ++y) {
        for (int x = 116 * width / 196; x < width; ++x) {
            const unsigned char* pixel = bits + (y * width + x) * 4;
            if (pixel[0] > 100 && pixel[1] > 100) return true;
        }
    }
    return false;
}

struct OverlaySearch
{
    HWND owner;
    HWND found;
};
static BOOL CALLBACK find_overlay(HWND window, LPARAM data)
{
    auto *search = reinterpret_cast<OverlaySearch *>(data);
    char class_name[64]{};
    GetClassNameA(window, class_name, sizeof(class_name));
    if (GetWindow(window, GW_OWNER) == search->owner &&
        std::strcmp(class_name, "D3NativePortOverlay") == 0)
    {
        search->found = window;
        return FALSE;
    }
    return TRUE;
}

extern "C" int port_check_overlay(void)
{
    HWND target = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 640, 360, nullptr, nullptr,
                                  GetModuleHandleA(nullptr), nullptr);
    if (!target || !port_overlay_start(target))
        return 1;
    PortOverlayMetrics first = port_overlay_metrics();
    bool first_zero = first.guest_flips == 0 && first.fps == 0.0 && first.frametime_ms == 0.0;
    for (unsigned i = 0; i < 8; i++)
    {
        Sleep(20);
        port_overlay_guest_flip(1280, 720);
    }
    PortOverlayMetrics m = port_overlay_metrics();
    bool rate = m.fps > 0.0 && m.frametime_ms > 0.0;
    bool clock = m.guest_width == 1280 && m.guest_height == 720 && m.fps * m.frametime_ms > 990.0 &&
                 m.fps * m.frametime_ms < 1010.0;
    OverlaySearch search{target, nullptr};
    EnumThreadWindows(GetCurrentThreadId(), find_overlay, reinterpret_cast<LPARAM>(&search));
    RECT panel{};
    if (!search.found || !GetClientRect(search.found, &panel)) return 1;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = panel.right;
    info.bmiHeader.biHeight = -panel.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC memory_dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(memory_dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old_bitmap = SelectObject(memory_dc, bitmap);
    SendMessageA(search.found, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(memory_dc), PRF_CLIENT);
    GdiFlush();
    bool painted_rows = m.output_width == 640 && m.output_height == 360 && m.guest_flips == 8;
    for (int row : {10, 32, 54, 76, 98})
        painted_rows &= has_text(static_cast<const unsigned char*>(bits), panel.right, panel.bottom, row);
    const PortOverlayPanel geometry = port_overlay_capture_geometry();
    std::vector<unsigned char> capture_bits(static_cast<size_t>(geometry.width) * geometry.height * 4u);
    _putenv_s("PORT_OVERLAY_CAPTURE", "1");
    PortOverlayMetrics capture_metrics{};
    const bool captured = port_overlay_capture_panel(capture_bits.data(), geometry.width,
                                                     geometry.height, geometry.width * 4,
                                                     &capture_metrics) != 0;
    const bool geometry_ok = geometry.x == MulDiv(8, geometry.dpi, USER_DEFAULT_SCREEN_DPI) &&
                             geometry.y == geometry.x &&
                             geometry.width == MulDiv(196, geometry.dpi, USER_DEFAULT_SCREEN_DPI) &&
                             geometry.height == MulDiv(126, geometry.dpi, USER_DEFAULT_SCREEN_DPI) &&
                             geometry.dpi != 0;
    const bool capture_state = capture_metrics.guest_flips == m.guest_flips &&
                               capture_metrics.guest_width == m.guest_width;
    const bool frame_capture = port_check_frame_capture(m);
    bool capture_rows = captured;
    for (int row : {10, 32, 54, 76, 98})
        capture_rows &= has_text(capture_bits.data(), geometry.width, geometry.height, row);
    SelectObject(memory_dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(memory_dc);
    Sleep(1600);
    m = port_overlay_metrics();
    bool stall = m.fps == 0.0 && m.frametime_ms == 0.0;
    port_overlay_guest_flip(1920, 1080);
    stall &= port_overlay_metrics().fps == 0.0;
    Sleep(18);
    port_overlay_guest_flip(1920, 1080);
    stall &= port_overlay_metrics().fps > 0.0 && port_overlay_metrics().guest_width == 1920;
    port_overlay_toggle(target);
    bool hidden_while_target_hidden = !port_overlay_is_visible();
    port_overlay_toggle(target);
    bool still_hidden = !port_overlay_is_visible();
    port_overlay_stop();
    DestroyWindow(target);
    bool stopped = !port_overlay_is_visible();
    HWND second = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 320, 200, nullptr, nullptr,
                                  GetModuleHandleA(nullptr), nullptr);
    bool restarted = second && port_overlay_start(second);
    PortOverlayMetrics restart = port_overlay_metrics();
    bool fresh = restart.guest_flips == 0 && restart.fps == 0.0 && restart.frametime_ms == 0.0;
    port_overlay_stop();
    if (second)
        DestroyWindow(second);
    std::fprintf(stderr,
                 "[compat-check] overlay fps=%d clock=%d paint=%d stall=%d hidden=%d stop=%d "
                 "capture=%d restart=%d %s\n",
                 rate && first_zero, clock, painted_rows && capture_rows && geometry_ok && capture_state, stall,
                 hidden_while_target_hidden && still_hidden, stopped, captured, restarted && fresh,
                 (rate && first_zero && clock && painted_rows && capture_rows && geometry_ok && capture_state && frame_capture && stall &&
                  hidden_while_target_hidden && still_hidden && stopped && restarted && fresh)
                     ? "PASS"
                     : "FAIL");
    return (rate && first_zero && clock && painted_rows && capture_rows && geometry_ok && capture_state && frame_capture && stall && hidden_while_target_hidden &&
            still_hidden && stopped && restarted && fresh)
               ? 0
               : 1;
}
