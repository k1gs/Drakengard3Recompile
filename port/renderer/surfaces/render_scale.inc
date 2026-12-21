#include "runtime/video_mode.h"

/* Exact rational internal render scaling (1.0x / 1.5x / 2.0x / 3.0x).
 * Guest surfaces retain their native PS3 1280x720 dimensions, pitches, and
 * RSX addresses; D3D12 Texture2D attachments, viewports, scissors, clears,
 * depth planes, and feedback snapshots scale proportionally. */
static inline u32 port_scale_dim(u32 v)
{
    const PortRenderScale s = port_render_scale();
    if (!v || (s.num == 1 && s.den == 1)) return v;
    u64 scaled = ((u64)v * s.num + (s.den / 2u)) / s.den;
    if (scaled < 1u) scaled = 1u;
    if (scaled > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        scaled = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    return (u32)scaled;
}

static inline u32 port_scale_coord(u32 v, u32 guest_max, u32 phys_max)
{
    if (!guest_max || !phys_max) return 0;
    if (guest_max == phys_max) return v < phys_max ? v : phys_max;
    if (v >= guest_max) return phys_max;
    u64 scaled = ((u64)v * phys_max + (guest_max / 2u)) / guest_max;
    return scaled < phys_max ? (u32)scaled : phys_max;
}

static inline u32 port_guest_display_w(void)
{
    const PortRenderScale s = port_render_scale();
    if (s_d3d.width && (s.num != 1 || s.den != 1)) {
        u32 gw = (u32)(((u64)s_d3d.width * s.den + (s.num / 2u)) / s.num);
        if (gw) return gw;
    }
    return s_d3d.width ? s_d3d.width : port_video_mode().width;
}

static inline u32 port_guest_display_h(void)
{
    const PortRenderScale s = port_render_scale();
    if (s_d3d.height && (s.num != 1 || s.den != 1)) {
        u32 gh = (u32)(((u64)s_d3d.height * s.den + (s.num / 2u)) / s.num);
        if (gh) return gh;
    }
    return s_d3d.height ? s_d3d.height : port_video_mode().height;
}

static inline float port_render_inv_scale(void)
{
    const PortRenderScale s = port_render_scale();
    return (s.num && s.den) ? ((float)s.den / (float)s.num) : 1.0f;
}
