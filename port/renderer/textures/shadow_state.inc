/* The low half of the pipeline texture key selects cube declarations.
 * The high half selects instructions that sample a one-level depth view.
 * Each recorded draw supplies its own comparison and filter parameters. */
static unsigned port_shadow_unit_state(const D3D12DrawRecord* draw, unsigned unit)
{
    if (!draw->tex[unit].set || draw->tex[unit].cube || draw->tex[unit].mips != 1) return 0;
    const u32 format = draw->tex[unit].fmt & 0x9fu;
    if (format != 0x90u && format != 0x92u) return 0;
    const u32 function = draw->tex[unit].sampler_address >> 28;
    if (!function || function > 7) return 0;
    const u32 filter = draw->tex[unit].sampler_filter;
    const u32 min_filter = (filter >> 16) & 7u;
    const u32 mag_filter = (filter >> 24) & 7u;
    return function | (format == 0x92u ? 8u : 0u)
        | (mag_filter == 2 ? 16u : 0u)
        | (min_filter == 2 || min_filter == 4 || min_filter == 6 ? 32u : 0u)
        | (draw->tex[unit].fmt & 0x40u);
}

static u32 port_draw_texture_layout(const D3D12DrawRecord* draw)
{
    u32 layout = dr_cube_mask(draw);
    for (unsigned unit = 0; unit < PORT_TEXTURE_UNITS; ++unit) {
        if (port_shadow_unit_state(draw, unit)) layout |= 1u << (16 + unit);
    }
    return layout;
}

static void port_write_shadow_state(const D3D12DrawRecord* draw, void* destination)
{
    u32 packed[4] = {0};
    if (draw) {
        for (unsigned unit = 0; unit < PORT_TEXTURE_UNITS; ++unit)
            packed[unit / 4] |= port_shadow_unit_state(draw, unit) << (8 * (unit % 4));
    }
    memcpy(destination, packed, sizeof(packed));
}
