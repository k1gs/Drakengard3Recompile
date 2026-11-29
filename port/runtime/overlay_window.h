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
#ifdef __cplusplus
}
#endif
