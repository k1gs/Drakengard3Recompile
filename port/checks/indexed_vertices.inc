/* Exercise the same indexed upload loop as a triangle-list draw and compare
 * every slot, including disabled attributes, to the scalar fetch path. */
static int port_check_index_stream(rsx_state* state, int short_indices)
{
    const u32 collision = short_indices ? 35 : 0x10003;
    const u32 indices[] = {9, 3, 4, 3, collision, 3, 4, 3, 5, 3};
    enum { count = sizeof(indices) / sizeof(indices[0]) - 1 };
    state->index_array_offset = 0x8001; /* RSX indices may be unaligned on the host. */
    state->index_array_dma = short_indices ? 0x10 : 0;
    u8* data = vm_base + cellGcmResolveLocated(1, state->index_array_offset);

    for (unsigned i = 0; i <= count; ++i) {
        u32 index = indices[i];
        unsigned width = short_indices ? 2 : 4;
        for (unsigned byte = 0; byte < width; ++byte)
            data[i * width + byte] = (u8)(index >> (8 * (width - byte - 1)));
        for (unsigned attr = 0; attr < 8; ++attr) {
            u8* src = (u8*)port_vertex_source(state, attr, index);
            for (unsigned k = 0; k < 16; ++k)
                src[k] = (u8)(0x31 + attr + k + index + (index >> 16));
        }
    }

    VPSlot actual[count * 16];
    u32 reused = port_expand_indexed_vertices(state, 1, count, actual);
    for (unsigned i = 0; i < count; ++i) {
        VPSlot expected[16];
        read_vp_vertex(state, indices[i + 1], expected);
        if (memcmp(expected, &actual[i * 16], sizeof(expected))) return 0;
    }
    /* 3 and collision replace each other; all 32 index bits participate. */
    return reused == 4;
}

static int port_check_filtered_vertex_inputs(rsx_state* state)
{
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    rsx_vertex_attrib* used = &state->vertex_attribs[7];
    used->enabled = 1;
    used->size = 1;
    used->type = 7;
    used->offset = 0x6600;
    state->vertex_attribs[2] = *used;
    state->vertex_attribs[2].offset = 0x6700;
    for (unsigned i = 0; i < 4; ++i) {
        state->vertex_data4f[7][i] = (float)(10 + i);
        state->vertex_data4f[11][i] = (float)(20 + i);
    }
    u8* active = (u8*)port_vertex_source(state, 7, 3);
    u8* unused = (u8*)port_vertex_source(state, 2, 3);
    *active = 1;
    *unused = 0;
    PortVertexInputs inputs = {0};
    inputs.lanes[7] = 15;
    inputs.lanes[11] = 15;
    port_finish_vertex_inputs(&inputs);
    PortIndexedVertices cache;
    port_setup_indexed_vertices(&cache, state, &inputs);
    VPSlot vertices[3 * 16], expected[2][16];
    memset(vertices, 0xa6, sizeof(vertices));
    u32 written = 0, indices[3];
    read_vp_vertex(state, 3, expected[0]);
    port_index_vertex(&cache, state, 3, vertices, 40, &written, &indices[0]);
    ++*unused;
    port_index_vertex(&cache, state, 3, vertices, 40, &written, &indices[1]);
    ++*active;
    read_vp_vertex(state, 3, expected[1]);
    port_index_vertex(&cache, state, 3, vertices, 40, &written, &indices[2]);
    if (written != 2 || indices[0] != 40 || indices[1] != 40 || indices[2] != 41) return 0;
    for (unsigned version = 0; version < 2; ++version) {
        for (unsigned attr = 0; attr < 16; ++attr) {
            const VPSlot* wanted = (attr == 7 || attr == 11) ? &expected[version][attr] : &vertices[32 + attr];
            if (memcmp(&vertices[version * 16 + attr], wanted, sizeof(*wanted))) return 0;
        }
    }
    return 1;
}

/* Keep immutable uploads alive when a changed vertex and a cache-slot collision
 * arrive in the same draw.  The two enabled attributes deliberately use
 * different context DMAs, so this also exercises mixed LOCAL/MAIN fetches. */
static int port_check_index_upload_mid_draw(rsx_state* state)
{
    const u32 main_io = 0x03400000u, main_ea = 0x28000000u;
    if (cellGcmMapEaIoAddress(main_ea, main_io, 0x100000)) return 0;
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    for (unsigned attr = 0; attr < 2; ++attr) {
        rsx_vertex_attrib* a = &state->vertex_attribs[attr];
        a->enabled = 1;
        a->type = 2;
        a->size = 4;
        a->stride = 16;
        a->offset = attr == 0 ? 0x6000 : (0x80000000u | (main_io + 0x7000));
    }
    const u32 a_index = 3, b_index = 35, base = 100;
    VPSlot uploads[6 * 16];
    u8 guard[16 * sizeof(VPSlot)];
    memset(uploads, 0xa6, sizeof(uploads));
    memset(guard, 0xa6, sizeof(guard));
    VPSlot* out = uploads + 16;
    u32 guarded_indices[7] = {~0u,0,0,0,0,0,~0u};
    u32* indices = guarded_indices + 1;
    VPSlot expected[5][16];
    PortIndexedVertices cache;
    port_begin_indexed_vertices(&cache, state);
    u8* local_a = vm_base + cellGcmResolveLocated(1, 0x6000 + a_index * 16);
    u8* main_a = vm_base + main_ea + 0x7000 + a_index * 16;
    u8* local_b = vm_base + cellGcmResolveLocated(1, 0x6000 + b_index * 16);
    u8* main_b = vm_base + main_ea + 0x7000 + b_index * 16;
    for (unsigned i = 0; i < 16; ++i) {
        local_a[i] = (u8)(0x10 + i);
        main_a[i] = (u8)(0x40 + i);
        local_b[i] = (u8)(0x70 + i);
        main_b[i] = (u8)(0xa0 + i);
    }
    u32 written = 0;
    port_index_vertex(&cache, state, a_index, out, base, &written, &indices[0]);
    read_vp_vertex(state, a_index, expected[0]);
    port_index_vertex(&cache, state, a_index, out, base, &written, &indices[1]);
    read_vp_vertex(state, a_index, expected[1]);
    main_a[0] ^= 0x27;
    port_index_vertex(&cache, state, a_index, out, base, &written, &indices[2]);
    read_vp_vertex(state, a_index, expected[2]);
    port_index_vertex(&cache, state, b_index, out, base, &written, &indices[3]);
    read_vp_vertex(state, b_index, expected[3]);
    port_index_vertex(&cache, state, a_index, out, base, &written, &indices[4]);
    read_vp_vertex(state, a_index, expected[4]);
    int ok = written == 4 && indices[0] == base && indices[1] == base &&
             indices[2] == base + 1 && indices[3] == base + 2 &&
             indices[4] == base + 3;
    for (unsigned i = 0; ok && i < 5; ++i) {
        u32 slot = indices[i] - base;
        ok = slot < written && memcmp(&out[slot * 16], expected[i], sizeof(expected[i])) == 0;
    }
    return !cellGcmUnmapIoAddress(main_io) && ok &&
           guarded_indices[0] == ~0u && guarded_indices[6] == ~0u &&
           !memcmp(uploads, guard, sizeof(guard)) && !memcmp(uploads + 5 * 16, guard, sizeof(guard));
}

/* The same index can acquire new bytes after a MAIN remap. Earlier indices
 * must still address their original ATTR5, including its immediate W lane. */
static int port_check_float3_packet_upload(rsx_state* state)
{
    enum { slot = 5, stride = slot + 1, base = 65539, count = 6 };
    const u32 io = 0x03600000u, page = 0x100000u, ea_a = 0x2a000000u, ea_b = 0x2b000000u;
    const u8 guests[count] = {3, 3, 35, 3, 3, 3};
    const u32 expected_indices[count] = {base, base, base + 1, base + 2, base + 4, base + 4};
    PortVertexInputs inputs = {0};
    inputs.lanes[slot] = 15;
    port_finish_vertex_inputs(&inputs);
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    rsx_vertex_attrib* attr = &state->vertex_attribs[slot];
    attr->enabled = 1;
    attr->type = 2;
    attr->size = 3;
    attr->stride = 12;
    attr->offset = 0x80000000u | (io + 1);
    const u32 negative_zero = 0x80000000u;
    memcpy(&state->vertex_data4f[slot][3], &negative_zero, sizeof(negative_zero));
    state->index_array_offset = 0x9000;
    state->index_array_dma = 0;
    u8* index_bytes = vm_base + cellGcmResolveLocated(1, state->index_array_offset);
    for (unsigned k = 0; k < count; ++k) {
        memset(index_bytes + k * 4, 0, 3);
        index_bytes[k * 4 + 3] = guests[k];
    }
    if (cellGcmMapEaIoAddress(ea_a, io, page)) return 0;
    for (unsigned k = 0; k < 36 * 12; ++k) {
        vm_base[ea_a + 1 + k] = (u8)(k * 13);
        vm_base[ea_b + 1 + k] = (u8)(k * 17 + 5);
    }
    VPSlot vertices[count * stride], expected[count * stride], scalar[16];
    u32 indices[count];
    memset(vertices, 0xa6, sizeof(vertices));
    memset(expected, 0xa6, sizeof(expected));
    u32 written = port_index_draw_packet(state, 0, 4, vertices, indices, base, &inputs, stride, 0);
    int ok = written == 3 && port_packet_stream.float3_attribute == slot;
    for (unsigned k = 0; k < 4; ++k) {
        read_vp_vertex(state, guests[k], scalar);
        expected[(expected_indices[k] - base) * stride + slot] = scalar[slot];
    }
    if (cellGcmUnmapIoAddress(io) || cellGcmMapEaIoAddress(ea_b, io, page)) return 0;
    written = port_index_draw_packet(state, 4, 2, vertices + 4 * stride, indices + 4, base + 4, &inputs, stride, 1);
    read_vp_vertex(state, guests[4], scalar);
    expected[4 * stride + slot] = scalar[slot];
    port_packet_stream.state = NULL;
    return !cellGcmUnmapIoAddress(io) && ok && written == 1 &&
           !memcmp(indices, expected_indices, sizeof(indices)) && !memcmp(vertices, expected, sizeof(vertices));
}

static int port_check_index_locations(rsx_state* state)
{
    const u32 io = 0x03200000, page = 0x100000;
    const u32 ea_a = 0x28000000, ea_b = 0x29000000;
    const u32 vertices = 0x2000;
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    rsx_vertex_attrib* position = &state->vertex_attribs[0];
    position->enabled = 1;
    position->type = 7;
    position->size = 1;
    position->stride = 1;
    position->offset = vertices;
    u8* values = vm_base + cellGcmResolveLocated(1, vertices);
    values[1] = 19;
    values[2] = 37;
    values[3] = 53;

    /* The LOCAL and MAIN arrays have the same numeric offset. An unknown
     * index type retains the scalar reader's four-byte interpretation. */
    state->index_array_offset = io + 1;
    state->index_array_dma = 0x20;
    u8* local = vm_base + cellGcmResolveLocated(1, io + 1);
    memset(local, 0, 4);
    local[3] = 1;
    VPSlot out[16];
    port_expand_indexed_vertices(state, 0, 1, out);
    int ok = out[0].v[0] == 19;
    local[3] = 2;
    port_expand_indexed_vertices(state, 0, 1, out);
    ok = ok && out[0].v[0] == 37;

    state->index_array_dma = 0x11;
    const u8 indices_a[2] = {0, 1}, indices_b[2] = {0, 3};
    memcpy(vm_base + ea_a + 1, indices_a, sizeof(indices_a));
    memcpy(vm_base + ea_b + 1, indices_b, sizeof(indices_b));
    if (cellGcmMapEaIoAddress(ea_a, io, page)) return 0;
    port_expand_indexed_vertices(state, 0, 1, out);
    ok = ok && out[0].v[0] == 19;
    if (cellGcmUnmapIoAddress(io) || cellGcmMapEaIoAddress(ea_b, io, page)) return 0;
    port_expand_indexed_vertices(state, 0, 1, out);
    ok = ok && out[0].v[0] == 53;
    return !cellGcmUnmapIoAddress(io) && ok;
}

static int port_check_interleaved_vertices(rsx_state* state)
{
    const u32 base = 0x1800000;
    const u32 offsets[] = {8, 0, 4, 16, 4};
    const u32 index = 3;
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    for (unsigned i = 0; i < 5; ++i) {
        rsx_vertex_attrib* attr = &state->vertex_attribs[i];
        attr->enabled = 1;
        attr->offset = base + offsets[i];
        attr->stride = 24;
        attr->type = i == 4 ? 5 : 7;
        attr->size = i == 4 ? 2 : 4;
    }
    u8* record = vm_base + cellGcmResolveLocated(1, base + index * 24);
    for (unsigned i = 0; i < 24; ++i) record[i] = (u8)(i + 1);
    PortIndexedVertices cache;
    VPSlot before[16], after[16], expected[16];
    port_begin_indexed_vertices(&cache, state);
    if (cache.span_count != 2 || cache.spans[0].bytes != 12 || cache.spans[1].bytes != 4) return 0;
    port_expand_vertex(&cache, state, index, before);
    read_vp_vertex(state, index, expected);
    if (memcmp(before, expected, sizeof(before))) return 0;
    record[13] ^= 0xff; /* No enabled attribute covers this byte. */
    if (!port_expand_vertex(&cache, state, index, after)) return 0;
    record[5] ^= 0xff;  /* Attributes 2 and 4 interpret these bytes differently. */
    if (port_expand_vertex(&cache, state, index, after)) return 0;
    read_vp_vertex(state, index, expected);
    return memcmp(after, expected, sizeof(after)) == 0 &&
           memcmp(&before[2], &after[2], sizeof(VPSlot)) != 0 &&
           memcmp(&before[4], &after[4], sizeof(VPSlot)) != 0;
}

static int port_check_vertex_remap(rsx_state* state)
{
    const u32 io = 0x03000000, page = 0x100000;
    const u32 ea_a = 0x22000000, ea_b = 0x24000000, ea_c = 0x26000000;
    if (cellGcmMapEaIoAddress(ea_a, io, page)) return 0;
    if (cellGcmMapEaIoAddress(ea_b, io + page, page)) {
        cellGcmUnmapIoAddress(io);
        return 0;
    }
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    for (unsigned i = 0; i < 2; ++i) {
        rsx_vertex_attrib* attr = &state->vertex_attribs[i];
        attr->enabled = 1;
        attr->offset = 0x80000000u | (io + page - 4 + i * 4);
        attr->stride = 8;
        attr->type = 7;
        attr->size = 4;
    }
    state->vertex_attribs[2] = state->vertex_attribs[0];
    state->vertex_attribs[2].offset = 0x8000;
    memset(vm_base + cellGcmResolveLocated(1, 0x8000), 0x44, 4);
    memset(vm_base + ea_a + page - 4, 0x11, 4);
    memset(vm_base + ea_b, 0x22, 4);
    memset(vm_base + ea_c + page - 4, 0x33, 4);
    PortIndexedVertices cache;
    VPSlot out[16];
    port_begin_indexed_vertices(&cache, state);
    port_expand_vertex(&cache, state, 0, out);
    int ok = out[0].v[0] == 0x11 && out[1].v[0] == 0x22 && out[2].v[0] == 0x44;
    if (cellGcmUnmapIoAddress(io) || cellGcmMapEaIoAddress(ea_c, io, page)) ok = 0;
    else {
        ok = !port_expand_vertex(&cache, state, 0, out) && ok;
        ok = out[0].v[0] == 0x33 && out[1].v[0] == 0x22 && out[2].v[0] == 0x44 && ok;
        if (cellGcmUnmapIoAddress(io)) ok = 0;
    }
    if (cellGcmUnmapIoAddress(io + page)) ok = 0;
    return ok;
}

static int port_check_local_vertex_wrap(rsx_state* state)
{
    const u32 last_word = UINT32_MAX - 3;
    const u32 index = last_word - cellGcmResolveLocated(1, 0);
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    for (unsigned i = 0; i < 2; ++i) {
        rsx_vertex_attrib* attr = &state->vertex_attribs[i];
        attr->enabled = 1;
        attr->offset = 4 * i;
        attr->stride = 1;
        attr->type = 7;
        attr->size = 4;
    }
    memset(vm_base + last_word, 0x5a, 4);
    memset(vm_base, 0xa5, 4);
    PortIndexedVertices cache;
    VPSlot out[16];
    port_begin_indexed_vertices(&cache, state);
    port_expand_vertex(&cache, state, index, out);
    if (out[0].v[3] != 0x5a || out[1].v[0] != 0xa5) return 0;
    vm_base[0] = 0x42;
    port_expand_vertex(&cache, state, index, out);
    return out[0].v[3] == 0x5a && out[1].v[0] == 0x42;
}

/* Put both ends of the snapshot at guard pages. A spill into the next guest
 * field can otherwise go unnoticed when two neighboring fields happen to match. */
static int port_check_snapshot_vertex_bytes(void)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const size_t page = info.dwPageSize;
    u8* region = VirtualAlloc(NULL, 4 * page, MEM_RESERVE, PAGE_NOACCESS);
    if (!region) return 0;
    int ok = VirtualAlloc(region, page, MEM_COMMIT, PAGE_READWRITE) != NULL &&
             VirtualAlloc(region + 2 * page, page, MEM_COMMIT, PAGE_READWRITE) != NULL;
    for (u32 bytes = 1; ok && bytes <= 256; ++bytes) {
        u8* source = region + page - bytes;
        u8* saved = region + 3 * page - bytes;
        for (u32 i = 0; i < bytes; ++i) source[i] = (u8)(bytes + i * 17);
        saved[-1] = 0xa6;
        memset(saved, 0x35, bytes);
        ok = !port_snapshot_vertex_bytes(saved, source, bytes, 0) && !memcmp(saved, source, bytes) &&
             !port_snapshot_vertex_bytes(saved, source, bytes, 0) &&
             port_snapshot_vertex_bytes(saved, source, bytes, 1);
        for (u32 i = 0; ok && i < bytes; ++i) {
            source[i] ^= 0x80;
            ok = !port_snapshot_vertex_bytes(saved, source, bytes, 1) && !memcmp(saved, source, bytes) &&
                 port_snapshot_vertex_bytes(saved, source, bytes, 1);
        }
        ok = ok && saved[-1] == 0xa6;
    }
    VirtualFree(region, 0, MEM_RELEASE);
    return ok;
}

/* Put the final source byte next to an inaccessible page. A three-float
 * position and a pair of halfs may end at the last byte of a guest mapping. */
static int port_check_vertex_decoders(void)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    u8* allocation = VirtualAlloc(NULL, 2 * info.dwPageSize, MEM_RESERVE, PAGE_NOACCESS);
    if (!allocation) return 0;
    int ok = VirtualAlloc(allocation, info.dwPageSize, MEM_COMMIT, PAGE_READWRITE) != NULL;
    static const u32 immediate[] = {0x7fc01234, 0x80000000, 0xff800000, 0x3f99999a};
    for (u32 type = 1; ok && type <= 7; ++type) {
        for (u32 lanes = 1; ok && lanes <= 4; ++lanes) {
            PortVertexDecoder decode = port_vertex_decoder(type, lanes);
            if (!decode) continue;
            rsx_vertex_attrib attr = {0};
            attr.type = type;
            attr.size = lanes;
            u32 bytes = port_vertex_input_bytes(type, lanes);
            u8* src = allocation + info.dwPageSize - bytes;
            for (u32 bits = 0; bits <= UINT16_MAX; ++bits) {
                for (u32 i = 0; i < bytes; i += 2) {
                    u16 word = (u16)(bits + 0x371b * i);
                    src[i] = (u8)(word >> 8);
                    src[i + 1] = (u8)word;
                }
                float expected[4], actual[4];
                memcpy(expected, immediate, sizeof(expected));
                memcpy(actual, immediate, sizeof(actual));
                port_decode_attrib(&attr, 0, lanes, src, expected);
                decode(src, actual);
                if (memcmp(expected, actual, sizeof(expected))) {
                    ok = 0;
                    break;
                }
            }
        }
    }
    VirtualFree(allocation, 0, MEM_RELEASE);
    return ok;
}

/* Compare each packet's absolute index and scalar value as guest bytes, immediate
 * lanes and the input layout change. Earlier upload reservations stay immutable. */
static int port_check_index_draw_packet_contract(rsx_state* state)
{
    enum { packets = 6, refs = 3, base = 100 };
    const u8 order[refs] = {2, 3, 2};
    const u32 expected_indices[packets][refs] = {
        {100, 101, 100}, {103, 101, 103}, {106, 107, 106},
        {109, 110, 109}, {112, 113, 112}, {115, 116, 115}
    };
    VPSlot vertices[packets * refs * 16], first_snapshot[refs * 16];
    u32 indices[refs];
    memset(vertices, 0xa6, sizeof(vertices));
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    rsx_vertex_attrib* attr = &state->vertex_attribs[0];
    attr->enabled = 1;
    attr->size = 1;
    attr->stride = 4;
    attr->type = 7;
    attr->offset = 0x5200;
    state->index_array_offset = 0x5100;
    state->index_array_dma = 0x10;
    u8* index_bytes = vm_base + cellGcmResolveLocated(1, state->index_array_offset);
    for (unsigned k = 0; k < packets * refs; ++k) {
        index_bytes[k * 2] = 0;
        index_bytes[k * 2 + 1] = order[k % refs];
    }
    u8* data = vm_base + cellGcmResolveLocated(1, attr->offset);
    memset(data, 0x35, 32);
    data[3 * attr->stride] = 0x68;
    for (unsigned packet = 0; packet < packets; ++packet) {
        if (packet == 1) data[2 * attr->stride] ^= 0x55;
        if (packet == 2) state->vertex_data4f[1][0] = 7.25f; /* Disabled attribute. */
        if (packet == 3) state->vertex_data4f[0][2] = 8.5f;  /* Unsupplied lane. */
        if (packet == 4) attr->size = 2;
        const unsigned first = packet * refs;
        const u32 written = port_index_draw_packet(state, first, refs, &vertices[first * 16], indices,
                                                  base + first, NULL, 16, packet > 0 && packet < 5);
        if (written != (packet == 1 ? 1u : 2u) ||
            memcmp(indices, expected_indices[packet], sizeof(indices))) return 0;
        for (unsigned k = 0; k < refs; ++k) {
            VPSlot expected[16];
            read_vp_vertex(state, order[k], expected);
            if (memcmp(vertices + (indices[k] - base) * 16, expected, sizeof(expected))) return 0;
        }
        if (!packet) memcpy(first_snapshot, vertices, sizeof(first_snapshot));
        else if (memcmp(first_snapshot, vertices, sizeof(first_snapshot))) return 0;
    }
    return 1;
}

#include "checks/packed_vertices.inc"

int port_check_indexed_vertices(void)
{
    rsx_state* state = (rsx_state*)calloc(1, sizeof(*state));
    if (!state) return 1;
    for (unsigned attr = 0; attr < 16; ++attr) {
        for (unsigned lane = 0; lane < 4; ++lane)
            state->vertex_data4f[attr][lane] = 10.0f * attr + lane + 0.25f;
    }
    const unsigned types[] = {2, 3, 4, 1, 5, 6, 7, 2};
    const unsigned sizes[] = {3, 2, 4, 1, 0, 1, 3, 4};
    for (unsigned i = 0; i < 8; ++i) {
        rsx_vertex_attrib* attr = &state->vertex_attribs[i];
        attr->enabled = 1;
        attr->type = types[i];
        attr->size = sizes[i];
        attr->stride = i == 7 ? 0 : 16;
        attr->offset = (i + 1) * 0x200000;
    }
    state->vertex_attribs[2].frequency = 2;
    state->vertex_attribs[3].frequency = 3;
    state->frequency_divider_op = 1u << 2;
    int selected = port_fast_vertex_expansion;
    int short_ok = 1, wide_ok = 1;
    for (int mode = 0; mode <= 1; ++mode) {
        port_fast_vertex_expansion = mode;
        short_ok &= port_check_index_stream(state, 1);
        wide_ok &= port_check_index_stream(state, 0);
    }
    port_fast_vertex_expansion = selected;

    PortIndexedVertices cache;
    VPSlot before[16], after[16], expected[16];
    port_begin_indexed_vertices(&cache, state);
    port_expand_vertex(&cache, state, 3, before);
    u8* source = (u8*)port_vertex_source(state, 2, 3);
    source[1] ^= 0xff;
    int changed = !port_expand_vertex(&cache, state, 3, after);
    read_vp_vertex(state, 3, expected);
    changed = changed && memcmp(before, after, sizeof(after)) != 0
                      && memcmp(expected, after, sizeof(after)) == 0;

    state->vertex_attribs[0].enabled = 0;
    state->vertex_data4f[0][0] = -10.5f;
    port_begin_indexed_vertices(&cache, state);
    int fresh = !port_expand_vertex(&cache, state, 3, after);
    read_vp_vertex(state, 3, expected);
    fresh = fresh && memcmp(expected, after, sizeof(after)) == 0;
    int interleaved = port_check_interleaved_vertices(state);
    int upload_mid_draw = port_check_index_upload_mid_draw(state);
    int float3_packet = port_check_float3_packet_upload(state);
    int remap = port_check_vertex_remap(state);
    int wrap = port_check_local_vertex_wrap(state);
    int locations = port_check_index_locations(state);
    int filtered = port_check_filtered_vertex_inputs(state);
    int snapshots = port_check_snapshot_vertex_bytes();
    int packet_contract = port_check_index_draw_packet_contract(state);
    int packed = port_check_packed_vertex_stream(state);
    free(state);

    int decoders = port_check_vertex_decoders();
    int ok = short_ok && wide_ok && changed && fresh && interleaved && upload_mid_draw && float3_packet &&
             remap && wrap && locations && decoders && filtered && snapshots && packet_contract && packed;
    fprintf(stderr, "[compat-check] indexed vertices: BE16=%d BE32=%d in-draw write=%d "
                    "new draw=%d interleaved=%d MAIN remap=%d LOCAL wrap=%d index locations=%d guarded decode=%d snapshot=%d %s\n",
            short_ok, wide_ok, changed, fresh, interleaved, remap, wrap, locations, decoders, snapshots, ok ? "PASS" : "FAIL");
    fprintf(stderr, "[compat-check] indexed upload mid-draw: %s\n", upload_mid_draw ? "PASS" : "FAIL");
    fprintf(stderr, "[compat-check] single FLOAT3 packet remap/poison: %s\n", float3_packet ? "PASS" : "FAIL");
    fprintf(stderr, "[compat-check] filtered vertices live bytes and immediate lanes: %s\n", filtered ? "PASS" : "FAIL");
    fprintf(stderr, "[compat-check] indexed packet continuation contract: %s\n", packet_contract ? "PASS" : "FAIL");
    fprintf(stderr, "[compat-check] packed vertex IO boundary and remap: %s\n", packed ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

/* One opt-in scene sample, taken before the performance comparison. Re-read
 * the guest stream with the scalar fetcher and inspect the actual upload
 * by its R32 index. Never use the reread to change a submitted vertex. */
static void port_verify_uploaded_indices(const rsx_state* state, u32 first, u32 count,
                                         u32 base, u32 written, u32 draw_start,
                                         const VPSlot* vertices, const u32* indices)
{
    static unsigned draws, references, mismatches;
    u32 sample = count < port_verify_index_references ? count : port_verify_index_references;
    ++draws;
    for (u32 i = 0; i < sample; ++i) {
        VPSlot expected[16];
        u32 guest = read_guest_index(state, first + i);
        read_vp_vertex(state, guest, expected);
        u32 index = indices[i];
        if (index < draw_start || index >= base + written ||
            memcmp(vertices + ((ptrdiff_t)index - base) * 16, expected, sizeof(expected))) {
            if (!mismatches)
                fprintf(stderr, "[index-verify] first mismatch draw=%u guest=%u reference=%u index=%u base=%u\n",
                        draws, guest, i, indices[i], base);
            ++mismatches;
        }
    }
    references += sample;
    port_verify_index_references -= sample;
    if (!port_verify_index_references)
        fprintf(stderr, "[index-verify] draws=%u references=%u bytes=%llu mismatches=%u\n",
                draws, references, (unsigned long long)references * sizeof(VPSlot) * 16, mismatches);
}

typedef struct {
    unsigned draws, references, sparse, mismatches;
    u64 bytes, mask_union;
    u32 width_references[17];
    int active;
} PortAttributeVerifyState;
static PortAttributeVerifyState port_attribute_verify;

static unsigned port_attribute_width(u16 mask)
{
    unsigned width = 0;
    for (unsigned i = 0; i < 16; ++i) width += (mask >> i) & 1u;
    return width;
}

static void port_finish_vertex_attribute_verification(void)
{
    if (!port_attribute_verify.active) return;
    fprintf(stderr, "[attribute-verify] draws=%u references=%u bytes=%llu sparse=%u mismatches=%u\n",
            port_attribute_verify.draws, port_attribute_verify.references,
            (unsigned long long)port_attribute_verify.bytes, port_attribute_verify.sparse,
            port_attribute_verify.mismatches);
    for (unsigned slots = 0; slots <= 16; ++slots)
        if (port_attribute_verify.width_references[slots])
            fprintf(stderr, "[attribute-verify-width] slots=%u references=%u\n",
                    slots, port_attribute_verify.width_references[slots]);
    fprintf(stderr, "[attribute-verify-mask] attributes=%04llX\n",
            (unsigned long long)port_attribute_verify.mask_union);
    port_attribute_verify.active = 0;
    port_verify_attribute_references = 0;
}

static void port_begin_vertex_attribute_verification(void)
{
    memset(&port_attribute_verify, 0, sizeof(port_attribute_verify));
    port_attribute_verify.active = 1;
    port_verify_attribute_references = 65536;
}

/* Sample at most 16 evenly spaced references per packet, capped independently
 * for each active attribute width. The physical upload stride is authoritative. */
static void port_verify_vertex_attributes(const rsx_state* state, u32 first, u32 count, u32 base,
                                          const VPSlot* vertices, const u32* indices,
                                          const PortVertexUpload* upload)
{
    if (!port_attribute_verify.active || !port_verify_attribute_references) return;
    u16 mask = port_vertex_attribute_mask(upload->stored);
    unsigned width = port_attribute_width(mask);
    u32 sample = count < 16 ? count : 16;
    if (sample > port_verify_attribute_references) sample = port_verify_attribute_references;
    if (port_attribute_verify.width_references[width] >= 16384) return;
    u32 room = 16384 - port_attribute_verify.width_references[width];
    if (sample > room) sample = room;
    ++port_attribute_verify.draws;
    port_attribute_verify.mask_union |= mask;
    for (u32 selected = 0; selected < sample; ++selected) {
        u32 i = sample == 1 ? 0 : (u32)(((u64)selected * (count - 1)) / (sample - 1));
        VPSlot expected[16];
        u32 guest = read_guest_index(state, first + i);
        read_vp_vertex(state, guest, expected);
        u32 index = indices[i];
        int same = index >= upload->draw_start && index < base + upload->snapshots;
        if (same) {
            const VPSlot* actual = vertices + ((ptrdiff_t)index - base) * upload->stride_slots;
            for (unsigned attr = 0; attr < 16; ++attr) {
                if (!(mask & (1u << attr))) continue;
                port_attribute_verify.bytes += sizeof(VPSlot);
                if (memcmp(actual + attr, expected + attr, sizeof(VPSlot))) same = 0;
            }
        }
        if (!same) {
            if (!port_attribute_verify.mismatches)
                fprintf(stderr, "[attribute-verify] first mismatch guest=%u reference=%u mask=%04X\n", guest, i, mask);
            ++port_attribute_verify.mismatches;
        }
    }
    if (mask != UINT16_MAX) port_attribute_verify.sparse += sample;
    port_attribute_verify.references += sample;
    port_attribute_verify.width_references[width] += sample;
    port_verify_attribute_references -= sample;
    if (!port_verify_attribute_references) port_finish_vertex_attribute_verification();
}
