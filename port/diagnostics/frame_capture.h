#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Called on the presentation thread. A display dump inside this interval
 * receives the overlay once the frame clock has recorded its guest FLIP. */
void port_capture_begin_guest_present(void);
void port_capture_end_guest_present(void);

int port_write_frame_bmp(const char *path, const unsigned char *rgba,
                         unsigned width, unsigned height, unsigned pitch, int display_frame);

#ifdef __cplusplus
}
#endif
