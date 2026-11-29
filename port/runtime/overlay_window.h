#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef struct PortOverlayMetrics
{
    unsigned long long guest_flips;
    unsigned guest_width, guest_height;
    unsigned output_width, output_height;
    double fps, frametime_ms;
} PortOverlayMetrics;
typedef struct PortOverlayPanel
{
    unsigned x, y, width, height, dpi;
} PortOverlayPanel;
#ifdef __cplusplus
extern "C"
{
#endif
    int port_overlay_start(HWND target);
    void port_overlay_toggle(HWND target);
    void port_overlay_guest_flip(unsigned guest_width, unsigned guest_height);
    void port_overlay_stop(void);
    int port_overlay_is_visible(void);
    PortOverlayMetrics port_overlay_metrics(void);
    /* Read the live guest-FLIP state and paint the same F3 panel into a
     * caller-owned 32-bit BGRA frame.  The backend may call this only at the
     * exact synchronous dump boundary; no log-derived values are accepted. */
    PortOverlayPanel port_overlay_capture_geometry(void);
    int port_overlay_capture_enabled(void);
    int port_overlay_capture_panel(void *bgra, unsigned width, unsigned height,
                                   unsigned stride, PortOverlayMetrics *snapshot);
#ifdef __cplusplus
}
#endif
