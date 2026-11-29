#pragma once

#include <stdint.h>

typedef struct PortVideoMode {
    uint16_t width;
    uint16_t height;
    uint8_t resolution_id;
} PortVideoMode;

#ifdef __cplusplus
extern "C" {
#endif
PortVideoMode port_video_mode(void);
void port_prepare_video_mode(void);
#ifdef __cplusplus
}
#endif
