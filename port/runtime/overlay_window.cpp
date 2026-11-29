#include "overlay_window.h"
#include <cstdio>
#include <cstring>

namespace
{
constexpr UINT kTimer = 1, kWidth = 196, kHeight = 126, kCapacity = 32;
constexpr double kStallSeconds = 1.5;
HWND g_target = nullptr, g_overlay = nullptr;
bool g_requested_visible = false;
LARGE_INTEGER g_frequency{};
LARGE_INTEGER g_flip_times[kCapacity]{};
PortOverlayMetrics g_metrics{};
unsigned g_sample_count = 0, g_sample_head = 0;

double seconds(LARGE_INTEGER value)
{
    return g_frequency.QuadPart
               ? static_cast<double>(value.QuadPart) / static_cast<double>(g_frequency.QuadPart)
               : 0.0;
}
double now_seconds()
{
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return seconds(q);
}
LARGE_INTEGER newest_flip()
{
    return g_flip_times[(g_sample_head + kCapacity - 1) % kCapacity];
}
void clear_stall()
{
    if (g_sample_count && now_seconds() - seconds(newest_flip()) > kStallSeconds)
    {
        g_metrics.fps = g_metrics.frametime_ms = 0.0;
        g_sample_count = 0;
        g_sample_head = 0;
    }
}
bool target_is_foreground()
{
    if (!g_target || !IsWindowVisible(g_target) || IsIconic(g_target))
        return false;
    HWND front = GetForegroundWindow();
    return front && GetAncestor(front, GA_ROOT) == GetAncestor(g_target, GA_ROOT);
}
void position_panel()
{
    if (!g_target || !g_overlay)
        return;
    RECT client{};
    if (!GetClientRect(g_target, &client))
        return;
    UINT dpi = GetDpiForWindow(g_target);
    if (!dpi)
        dpi = USER_DEFAULT_SCREEN_DPI;
    POINT origin{MulDiv(8, dpi, USER_DEFAULT_SCREEN_DPI), MulDiv(8, dpi, USER_DEFAULT_SCREEN_DPI)};
    ClientToScreen(g_target, &origin);
    SetWindowPos(g_overlay, nullptr, origin.x, origin.y,
                 MulDiv(kWidth, dpi, USER_DEFAULT_SCREEN_DPI),
                 MulDiv(kHeight, dpi, USER_DEFAULT_SCREEN_DPI),
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    g_metrics.output_width = static_cast<unsigned>(client.right - client.left);
    g_metrics.output_height = static_cast<unsigned>(client.bottom - client.top);
}
void update_visibility()
{
    if (g_overlay)
        ShowWindow(g_overlay,
                   g_requested_visible && target_is_foreground() ? SW_SHOWNOACTIVATE : SW_HIDE);
}
void draw_field(HDC dc, int x, int y, int value_x, const char *label, const char *value,
                COLORREF color)
{
    SetTextColor(dc, color);
    TextOutA(dc, x, y, label, static_cast<int>(std::strlen(label)));
    TextOutA(dc, value_x, y, value, static_cast<int>(std::strlen(value)));
}
void draw_panel(HDC dc, UINT dpi)
{
    RECT bounds{0, 0, MulDiv(kWidth, dpi, USER_DEFAULT_SCREEN_DPI),
                MulDiv(kHeight, dpi, USER_DEFAULT_SCREEN_DPI)};
    HBRUSH background = CreateSolidBrush(RGB(12, 16, 22));
    FillRect(dc, &bounds, background);
    DeleteObject(background);
    SetBkMode(dc, TRANSPARENT);
    HFONT font = CreateFontA(MulDiv(15, dpi, USER_DEFAULT_SCREEN_DPI), 0, 0, 0, FW_NORMAL, FALSE,
                             FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, "Consolas");
    HGDIOBJ previous = SelectObject(dc, font);
    clear_stall();
    const int x = MulDiv(10, dpi, USER_DEFAULT_SCREEN_DPI);
    const int value_x = MulDiv(116, dpi, USER_DEFAULT_SCREEN_DPI);
    char value[64];
    std::snprintf(value, sizeof(value), "%llu", g_metrics.guest_flips);
    draw_field(dc, x, MulDiv(10, dpi, USER_DEFAULT_SCREEN_DPI), value_x, "Flips", value,
               RGB(118, 206, 255));
    std::snprintf(value, sizeof(value), "%.1f", g_metrics.fps);
    draw_field(dc, x, MulDiv(32, dpi, USER_DEFAULT_SCREEN_DPI), value_x, "FPS", value,
               RGB(230, 236, 242));
    std::snprintf(value, sizeof(value), "%.1f ms", g_metrics.frametime_ms);
    draw_field(dc, x, MulDiv(54, dpi, USER_DEFAULT_SCREEN_DPI), value_x, "Frame", value,
               RGB(230, 236, 242));
    std::snprintf(value, sizeof(value), "%ux%u", g_metrics.guest_width, g_metrics.guest_height);
    draw_field(dc, x, MulDiv(76, dpi, USER_DEFAULT_SCREEN_DPI), value_x, "Guest", value,
               RGB(230, 236, 242));
    std::snprintf(value, sizeof(value), "%ux%u", g_metrics.output_width, g_metrics.output_height);
    draw_field(dc, x, MulDiv(98, dpi, USER_DEFAULT_SCREEN_DPI), value_x, "Output", value,
               RGB(230, 236, 242));
    SelectObject(dc, previous);
    DeleteObject(font);
}
void paint_panel(HWND window)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(window, &ps);
    draw_panel(dc, GetDpiForWindow(window));
    EndPaint(window, &ps);
}
LRESULT CALLBACK overlay_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message)
    {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        position_panel();
        update_visibility();
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_PAINT:
        paint_panel(window);
        return 0;
    case WM_PRINTCLIENT:
        draw_panel(reinterpret_cast<HDC>(wparam), GetDpiForWindow(window));
        return 0;
    case WM_DESTROY:
        KillTimer(window, kTimer);
        g_overlay = nullptr;
        return 0;
    default:
        return DefWindowProcA(window, message, wparam, lparam);
    }
}
} // namespace

extern "C" int port_overlay_start(HWND target)
{
    if (!target || g_overlay)
        return 0;
    QueryPerformanceFrequency(&g_frequency);
    g_target = target;
    g_requested_visible = true;
    g_sample_count = g_sample_head = 0;
    g_metrics = {};
    WNDCLASSA window_class{};
    window_class.hInstance = GetModuleHandleA(nullptr);
    window_class.lpfnWndProc = overlay_window_proc;
    window_class.lpszClassName = "D3NativePortOverlay";
    if (!RegisterClassA(&window_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return 0;
    g_overlay = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                                window_class.lpszClassName, "", WS_POPUP, 0, 0, kWidth, kHeight,
                                target, nullptr, window_class.hInstance, nullptr);
    if (!g_overlay)
    {
        g_target = nullptr;
        return 0;
    }
    SetTimer(g_overlay, kTimer, 250, nullptr);
    position_panel();
    update_visibility();
    return 1;
}
extern "C" void port_overlay_toggle(HWND target)
{
    if (target != g_target || !g_overlay)
        return;
    g_requested_visible = !g_requested_visible;
    update_visibility();
}
extern "C" void port_overlay_guest_flip(unsigned guest_width, unsigned guest_height)
{
    if (!g_overlay)
        return;
    clear_stall();
    LARGE_INTEGER current{};
    QueryPerformanceCounter(&current);
    g_flip_times[g_sample_head] = current;
    g_sample_head = (g_sample_head + 1) % kCapacity;
    if (g_sample_count < kCapacity)
        ++g_sample_count;
    g_metrics.guest_flips++;
    g_metrics.guest_width = guest_width;
    g_metrics.guest_height = guest_height;
    if (g_sample_count < 2)
    {
        g_metrics.fps = g_metrics.frametime_ms = 0.0;
        return;
    }
    unsigned oldest = (g_sample_head + kCapacity - g_sample_count) % kCapacity;
    double span = seconds(current) - seconds(g_flip_times[oldest]);
    double interval =
        seconds(current) - seconds(g_flip_times[(g_sample_head + kCapacity - 2) % kCapacity]);
    if (span <= 0.0 || interval > kStallSeconds)
        g_metrics.fps = g_metrics.frametime_ms = 0.0;
    else
    {
        g_metrics.fps = (g_sample_count - 1) / span;
        g_metrics.frametime_ms = span * 1000.0 / (g_sample_count - 1);
    }
}
extern "C" void port_overlay_stop(void)
{
    if (g_overlay)
        DestroyWindow(g_overlay);
    g_overlay = nullptr;
    g_target = nullptr;
    g_requested_visible = false;
    g_sample_count = 0;
    g_metrics = {};
}
extern "C" int port_overlay_is_visible(void)
{
    return g_requested_visible && g_overlay && IsWindowVisible(g_overlay);
}
extern "C" PortOverlayMetrics port_overlay_metrics(void)
{
    clear_stall();
    return g_metrics;
}
