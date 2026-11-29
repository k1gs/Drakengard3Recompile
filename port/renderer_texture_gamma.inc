/* The address register's four gamma bits select RGBA *after* filtering
 * and channel mapping. The filter register's signed bits describe ARGB
 * source channels, where signed conversion takes precedence. */
static u32 port_texture_gamma_mask(u32 format, u32 address, u32 filter, u32 remap)
{
    u32 gamma = (address >> 20) & 15u;
    if (!gamma) return 0;
    switch (format & 0x9fu) {
    case 0x81: case 0x82: case 0x83: case 0x84: case 0x85:
    case 0x86: case 0x87: case 0x88: case 0x8b: case 0x8d:
    case 0x8e: case 0x8f: case 0x97: case 0x9d: case 0x9e:
        break;
    default:
        return 0;
    }
    u32 signed_sources = filter >> 28;
    if (!signed_sources) return gamma;
    for (unsigned rgba = 0; rgba < 4; ++rgba) {
        unsigned shift = ((rgba + 1) % 4) * 2;
        unsigned source = (remap >> shift) & 3u;
        unsigned operation = (remap >> (8 + shift)) & 3u;
        if (operation == 2 && (signed_sources & (1u << source)))
            gamma &= ~(1u << rgba);
    }
    return gamma;
}

static void port_pack_texture_gamma(const D3D12DrawRecord* draw, u32 masks[2])
{
    for (unsigned unit = 0; unit < PORT_TEXTURE_UNITS; ++unit) {
        if (!draw->tex[unit].set) continue;
        u32 gamma = port_texture_gamma_mask(draw->tex[unit].fmt, draw->tex[unit].sampler_address,
                                            draw->tex[unit].sampler_filter, draw->tex[unit].ctrl1);
        masks[unit / 8] |= gamma << (4 * (unit % 8));
    }
}
