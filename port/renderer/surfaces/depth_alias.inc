/* Packed views contain both aspects. A stencil-only update can wait until
 * the draw actually samples a channel backed by the stencil byte. */
static unsigned port_draw_sample_channels(const D3D12DrawRecord* draw, unsigned unit);

static int port_packed_reads_stencil(const D3D12DrawRecord* draw, unsigned unit)
{
    const unsigned channels = port_draw_sample_channels(draw, unit) & 15u;
    const unsigned mapping = rsx_remap_to_d3d(draw->tex[unit].ctrl1, 0x85);
    unsigned stencil_channels = 0;
    for (unsigned channel = 0; channel < 4; ++channel)
        if (((mapping >> (channel * 3)) & 7u) == 2u)
            stencil_channels |= 1u << channel;
    return (channels & stencil_channels) != 0;
}

static int port_stencil_face_keeps(u32 face)
{
    // The low three bits encode the comparison. KEEP is zero in each op field.
    return (face >> 3) == 0;
}

static int port_depth_writer_writes_stencil(const D3D12DrawRecord* draw)
{
    if (draw->is_clear)
        return (port_depth_clear_flags(draw) & D3D12_CLEAR_FLAG_STENCIL) != 0 &&
               draw->clear_stencil_mask != 0;
    if (!draw->stencil_key.enabled || !(draw->stencil_key.masks & 0xff00u)) return 0;
    return !port_stencil_face_keeps(draw->stencil_key.front) ||
           !port_stencil_face_keeps(draw->stencil_key.back);
}

static void port_depth_note_write(const D3D12DrawRecord* draw)
{
    static u64 last_write;
    if (!draw->depth_required) return;
    const int writes_depth = draw->is_clear ?
        (port_depth_clear_flags(draw) & D3D12_CLEAR_FLAG_DEPTH) != 0 :
        (draw->depth_key & 3u) == 3u;
    const int writes_stencil = port_depth_writer_writes_stencil(draw);
    if (!writes_depth && !writes_stencil) return;
    int slot = port_find_depth(port_depth_surfaces, port_depth_count, &draw->depth_surface);
    if (slot < 0) abort();
    PortDepthSurface* surface = &port_depth_surfaces[slot];
    surface->generation = ++last_write;
    if (writes_depth) surface->depth_generation = last_write;
    if (writes_stencil) surface->stencil_generation = last_write;
    surface->layout = (draw->rt_fmt >> 8) & 15u;
}

static void port_copy_depth_planes(PortDepthSurface* surface, int packed)
{
    const int copy_depth = surface->plane_depth_generation != surface->depth_generation;
    const int copy_stencil = packed && surface->plane_stencil_generation != surface->stencil_generation;
    if (!copy_depth && !copy_stencil) return;
    ID3D12Device* device = s_d3d.device;
    ID3D12GraphicsCommandList* list = s_d3d.cmd_list;
    const UINT count = surface->key.format == 2 ? 2 : 1;
    if (!surface->plane_buffer) {
        D3D12_RESOURCE_DESC desc;
        surface->resource->lpVtbl->GetDesc(surface->resource, &desc);
        UINT64 bytes = 0;
        device->lpVtbl->GetCopyableFootprints(device, &desc, 0, count, 0, surface->planes, NULL, NULL, &bytes);
        // A byte-address load of the last D16 or stencil texel reads the whole word.
        surface->plane_buffer = port_rt_buffer((bytes + 3) & ~3ull, D3D12_HEAP_TYPE_DEFAULT,
                                               D3D12_RESOURCE_STATE_COMMON, 0);
    }
    D3D12_RESOURCE_STATES depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    D3D12_RESOURCE_STATES buffer_state = D3D12_RESOURCE_STATE_COMMON;
    port_rt_buffer_state(surface->resource, &depth_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    port_rt_buffer_state(surface->plane_buffer, &buffer_state, D3D12_RESOURCE_STATE_COPY_DEST);
    // D3D12 requires a full-subresource copy from a depth/stencil attachment.
    for (UINT i = 0; i < count; ++i) {
        if ((i == 0 && !copy_depth) || (i == 1 && !copy_stencil)) continue;
        D3D12_TEXTURE_COPY_LOCATION src = {0}, dst = {0};
        src.pResource = surface->resource;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = i;
        dst.pResource = surface->plane_buffer;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = surface->planes[i];
        list->lpVtbl->CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
    }
    port_rt_buffer_state(surface->resource, &depth_state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    port_rt_buffer_state(surface->plane_buffer, &buffer_state, D3D12_RESOURCE_STATE_COMMON);
    if (copy_depth) {
        surface->plane_depth_generation = surface->depth_generation;
        ++port_depth_copy_counts[0];
    }
    if (copy_stencil && count > 1) {
        surface->plane_stencil_generation = surface->stencil_generation;
        ++port_depth_copy_counts[1];
    }
}

static ID3D12Resource* port_sample_depth_view(PortDepthSurface* surface, unsigned unit, int packed,
                                               int needs_stencil, u32 x, u32 y, u32 width, u32 height)
{
    // Two units in one draw can read different rectangles of the same producer.
    PortDepthSnapshot* view = &surface->views[unit][packed];
    const u32 surf_pw = surface->phys_width ? surface->phys_width : surface->key.width;
    const u32 surf_ph = surface->phys_height ? surface->phys_height : surface->key.height;
    const u32 px = port_scale_coord(x, surface->key.width, surf_pw);
    const u32 py = port_scale_coord(y, surface->key.height, surf_ph);
    u32 pw = port_scale_coord(x + width, surface->key.width, surf_pw) - px;
    u32 ph = port_scale_coord(y + height, surface->key.height, surf_ph) - py;
    if (!pw) pw = 1;
    if (!ph) ph = 1;
    if (px + pw > surf_pw) pw = surf_pw - px;
    if (py + ph > surf_ph) ph = surf_ph - py;
    const u64 depth_generation = surface->depth_generation;
    const u64 stencil_generation = surface->stencil_generation;
    const int resize = !view->texture || view->phys_width != pw || view->phys_height != ph;
    const int current = view->depth_generation == depth_generation &&
        (!packed || !needs_stencil || view->stencil_generation == stencil_generation);
    if (!resize && current && view->x == x && view->y == y && view->width == width && view->height == height)
        return view->texture;

    const DXGI_FORMAT format = packed ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R32_FLOAT;
    const u32 pitch = (pw * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
                      ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
    if (resize) {
        // Older command lists can still reference these resource objects and descriptors.
        port_retire_resources(view->texture, view->pixels);
        D3D12_RESOURCE_DESC desc = {0};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = pw;
        desc.Height = ph;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        D3D12_HEAP_PROPERTIES heap = {0};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        port_rt_require(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &heap,
            D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
            &IID_ID3D12Resource, (void**)&view->texture));
        view->pixels = port_rt_buffer((u64)pitch * ph, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, 1);
    }

    port_copy_depth_planes(surface, packed);
    const u32 bpp = surface->key.format == 1 ? 2u : 4u;
    const u32 depth_pitch = surface->planes[0].Footprint.RowPitch;
    const u32 stencil_pitch = surface->planes[1].Footprint.RowPitch;
    const u32 encoding = packed ? 3u : (bpp == 4 ? 4u : 5u);
    const u32 depth_at = py * depth_pitch + px * bpp;
    const u32 stencil_at = (u32)surface->planes[1].Offset + py * stencil_pitch + px;
    const u32 constants[15] = {pw, ph, stencil_pitch, depth_pitch, encoding, depth_at,
                               pitch, 0, 0, 0, stencil_at, 0, 0, 0, 0};
    D3D12_RESOURCE_STATES planes = D3D12_RESOURCE_STATE_COMMON, pixels = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES sampled = resize ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    port_rt_buffer_state(surface->plane_buffer, &planes, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    port_rt_buffer_state(view->pixels, &pixels, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    port_rt_dispatch_raw_copy(surface->plane_buffer, view->pixels, constants);
    port_rt_buffer_state(surface->plane_buffer, &planes, D3D12_RESOURCE_STATE_COMMON);
    port_rt_buffer_state(view->pixels, &pixels, D3D12_RESOURCE_STATE_COPY_SOURCE);
    port_rt_buffer_state(view->texture, &sampled, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION src = {0}, dst = {0};
    src.pResource = view->pixels;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint = (D3D12_SUBRESOURCE_FOOTPRINT){format, pw, ph, 1, pitch};
    dst.pResource = view->texture;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dst, 0, 0, 0, &src, NULL);
    port_rt_buffer_state(view->pixels, &pixels, D3D12_RESOURCE_STATE_COMMON);
    port_rt_buffer_state(view->texture, &sampled, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    view->width = width;
    view->height = height;
    view->phys_width = pw;
    view->phys_height = ph;
    view->x = x;
    view->y = y;
    view->depth_generation = depth_generation;
    view->stencil_generation = stencil_generation;
    if (packed) ++port_depth_packed_dispatch_count;
    return view->texture;
}

/* A depth prepass may resolve the alias before the final PSO proves that the
 * shader consumes memory component 2.  The caller records the owning surface
 * as index+1; refresh only those existing packed views, preserving their
 * texture identity and rectangle. */
static void port_finish_packed_views(D3D12DrawRecord* draw)
{
    for (unsigned unit = 0; unit < PORT_TEXTURE_UNITS; ++unit) {
        const u32 marker = draw->deferred_stencil[unit];
        if (!marker) continue;
        draw->deferred_stencil[unit] = 0;
        const unsigned index = marker - 1u;
        if (index >= port_depth_count) abort();
        PortDepthSurface* surface = &port_depth_surfaces[index];
        PortDepthSnapshot* view = &surface->views[unit][1];
        if (!view->texture || view->texture != draw->tex_resource[unit]) abort();
        (void)port_sample_depth_view(surface, unit, 1, 1, view->x, view->y,
                                     view->width, view->height);
    }
}

static void port_trace_depth_view(const D3D12DrawRecord* draw, u32 index, unsigned unit,
                                   const PortDepthSurface* source, const char* status, ID3D12Resource* bound)
{
    static const char* trigger;
    static int initialized, armed, render_trace;
    static unsigned counts[2];
    static u64 last_poll = UINT64_MAX;
    if (!initialized) {
        trigger = getenv("PORT_SHADOW_TRACE_TRIGGER");
        render_trace = getenv("PORT_RENDER_TRACE") != NULL;
        initialized = 1;
    }
    if (render_trace && source) {
        static unsigned shown[2];
        if (shown[bound != NULL]++ < 24)
            fprintf(stderr, "[depth-alias] %s frame=%llu draw=%u fp=%08X unit=%u ea=%08X producer=%08X %ux%u\n",
                    status, (unsigned long long)s_d3d.frame_count, index, draw->fp_addr, unit,
                    draw->tex[unit].off, source->key.address, source->key.width, source->key.height);
    }
    if (!trigger) return;
    if (!armed && last_poll != s_d3d.frame_count) {
        last_poll = s_d3d.frame_count;
        FILE* f = fopen(trigger, "rb");
        if (f) { fclose(f); armed = 1; }
    }
    const unsigned packed = (draw->tex[unit].fmt & 0x9f) == 0x85;
    if (!armed || counts[packed] >= 96) return;
    counts[packed]++;
    fprintf(stderr, "[shadow-view] frame=%llu draw=%u fp=%08X vs=%08X unit=%u ea=%08X fmt=%02X size=%ux%u pitch=%u zfunc=%u filter=%08X producer=%08X extent=%ux%u layout=%u generation=%llu result=%s srv=%p\n",
        (unsigned long long)s_d3d.frame_count, index, draw->fp_addr, draw->vs_hash, unit, draw->tex[unit].off,
        draw->tex[unit].fmt, draw->tex[unit].w, draw->tex[unit].h, draw->tex[unit].source_pitch,
        draw->tex[unit].sampler_address >> 28, draw->tex[unit].sampler_filter, source ? source->key.address : 0,
        source ? source->key.width : 0, source ? source->key.height : 0, source ? source->layout : 0,
        source ? (unsigned long long)source->generation : 0, status, (void*)bound);
    fprintf(stderr, "[shadow-copy-counts] depth=%llu stencil=%llu\n",
        (unsigned long long)port_depth_copy_counts[0],
        (unsigned long long)port_depth_copy_counts[1]);
    fprintf(stderr, "[shadow-dispatch-count] packed=%llu\n",
        (unsigned long long)port_depth_packed_dispatch_count);
}

static ID3D12Resource* port_depth_texture_alias(D3D12DrawRecord* draw, u32 index, unsigned unit)
{
    const u32 fmt = draw->tex[unit].fmt;
    const u32 base = fmt & 0x9fu;
    const int packed = (fmt & 0xbfu) == 0xa5u;
    if (!packed && base != 0x90u && base != 0x92u) return NULL;
    const u32 address = draw->tex[unit].off;
    const u32 w = draw->tex[unit].w, h = draw->tex[unit].h;
    const u32 bpp = base == 0x92u ? 2u : 4u;
    const u32 pitch = draw->tex[unit].source_pitch ? draw->tex[unit].source_pitch : w * bpp;
    if (!w || !h) return NULL;
    const u64 span = (u64)pitch * (h - 1) + (u64)w * bpp;
    PortDepthSurface* source = NULL;
    for (unsigned i = 0; i < port_depth_count; ++i) {
        PortDepthSurface* candidate = &port_depth_surfaces[i];
        const PortDepthKey* key = &candidate->key;
        const u32 row_bytes = key->width * (key->format == 1 ? 2u : 4u);
        const u32 stride = key->pitch > row_bytes ? key->pitch : row_bytes;
        if (candidate->generation && (!source || source->generation < candidate->generation) &&
            port_rt_overlap(address, span, key->address, (u64)stride * (key->height - 1) + row_bytes))
            source = candidate;
    }
    if (!source) {
        if (!packed) port_trace_depth_view(draw, index, unit, NULL, "no-producer", NULL);
        return NULL;
    }
    const PortDepthKey* key = &source->key;
    const int linear = (fmt & 0x20u) != 0;
    const u32 stride = key->pitch ? key->pitch : key->width * bpp;
    const u32 delta = address - key->address;
    const u32 x = (delta % stride) / bpp, y = delta / stride;
    const char* rejection = NULL;
    if (key->format != (base == 0x92u ? 1u : 2u) || address < key->address ||
        draw->tex[unit].cube || draw->tex[unit].mips != 1 || x >= key->width || y >= key->height ||
        w > key->width - x || h > key->height - y || delta % stride % bpp)
        rejection = "depth-layout";
    else if (linear ? (source->layout != 1 || pitch != stride || pitch < w * bpp) :
             (source->layout != 2 || delta || key->width != w || key->height != h))
        rejection = "depth-layout";
    else {
        for (unsigned i = 0; i < s_d3d.off_rt_count; ++i) {
            if (port_rt_overlap(address, span, s_d3d.off_rt[i].address, s_d3d.off_rt[i].backing_size)) {
                rejection = "color-overlap";
                break;
            }
        }
    }
    const int needs_stencil = packed && port_packed_reads_stencil(draw, unit);
    ID3D12Resource* view = rejection ? NULL :
        port_sample_depth_view(source, unit, packed, needs_stencil, x, y, w, h);
    if (view && packed && !needs_stencil &&
        source->views[unit][1].stencil_generation != source->stencil_generation)
        draw->deferred_stencil[unit] = (u32)(source - port_depth_surfaces) + 1;
    port_trace_depth_view(draw, index, unit, source, rejection ? rejection : "bound", view);
    return view;
}
