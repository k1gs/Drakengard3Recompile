#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../../runtime/overlay_window.h"

/* The production F3 panel and an optional synchronous capture use this same
 * layout/painter.  The capture entry point is deliberately synchronous: the
 * caller owns the destination and must invoke it at the exact frame-dump
 * boundary, after the real guest-FLIP metrics have been snapshotted. */
namespace port_overlay_painter
{
    constexpr unsigned kWidth = 196;
    constexpr unsigned kHeight = 126;

    void paint_hdc(HDC dc, unsigned width, unsigned height, unsigned dpi,
                   const PortOverlayMetrics &metrics);
    bool paint_bgra(void *bits, unsigned width, unsigned height, unsigned stride,
                    unsigned dpi, const PortOverlayMetrics &metrics);
}
