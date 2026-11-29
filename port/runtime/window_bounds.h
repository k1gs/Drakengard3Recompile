#pragma once
#include <windows.h>

/* Fit a windowed 16:9 client to the work area. DXGI keeps the negotiated
 * scanout size even on a desktop too small for a full-size window. */
static inline RECT port_video_window_bounds(unsigned width, unsigned height)
{
    RECT frame = {0};
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    const LONG border_w = frame.right - frame.left;
    const LONG border_h = frame.bottom - frame.top;
    RECT work;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) && width && height) {
        LONG available_w = work.right - work.left - border_w;
        LONG available_h = work.bottom - work.top - border_h;
        if (available_w > 0 && available_h > 0) {
            unsigned fitted_w = width < (unsigned)available_w ? width : (unsigned)available_w;
            unsigned fitted_h = (unsigned)((unsigned long long)height * fitted_w / width);
            if (fitted_h > (unsigned)available_h) {
                fitted_h = (unsigned)available_h;
                fitted_w = (unsigned)((unsigned long long)width * fitted_h / height);
            }
            width = fitted_w;
            height = fitted_h;
        }
    }
    frame.right += (LONG)width;
    frame.bottom += (LONG)height;
    return frame;
}
