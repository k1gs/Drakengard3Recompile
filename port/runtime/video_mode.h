#pragma once

#include <stdint.h>

typedef struct PortVideoMode {
    uint16_t width;
    uint16_t height;
    uint8_t resolution_id;
} PortVideoMode;

typedef struct PortRenderScale {
    uint32_t num;
    uint32_t den;
    uint16_t output_width;
    uint16_t output_height;
} PortRenderScale;

#ifdef __cplusplus
extern "C" {
#endif
PortVideoMode port_video_mode(void);
PortRenderScale port_render_scale(void);
void port_set_render_scale_for_test(uint32_t num, uint32_t den);
void port_prepare_video_mode(void);
#ifdef __cplusplus
}
#endif
