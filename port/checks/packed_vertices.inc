/* Two adjacent IO pages deliberately map to separate host ranges. A vertex
 * straddles that boundary, and a later packet observes a remap and a write
 * to an earlier index. Already uploaded vertices must keep their old bits. */
static int port_check_packed_vertex_stream(rsx_state* state)
{
    enum { stride = 12, refs = 10, base = 65539 };
    const u32 page = 0x100000u, io = 0x03800000u;
    const u32 ea_a = 0x24000000u, ea_b = 0x26000000u, ea_c = 0x29000000u;
    const u8 guest[refs] = {0, 1, 1, 33, 1, 0, 1, 1, 1, 1};
    const unsigned slots[] = {7, 1, 5, 11, 3, 8};
    const unsigned types[] = {2, 7, 4, 7, 3, 3};
    const unsigned sizes[] = {3, 4, 4, 4, 2, 2};
    const unsigned offsets[] = {0, 12, 16, 20, 24, 28};
    PortVertexInputs inputs = {0};
    memset(state->vertex_attribs, 0, sizeof(state->vertex_attribs));
    for (unsigned i = 0; i < 6; ++i) {
        unsigned slot = slots[i];
        rsx_vertex_attrib* a = &state->vertex_attribs[slot];
        a->enabled = 1;
        a->type = types[i];
        a->size = sizes[i];
        a->stride = 32;
        a->offset = 0x80000000u | (io + page - 16 + offsets[i]);
        inputs.lanes[slot] = 15;
    }
    port_finish_vertex_inputs(&inputs);
    state->index_array_offset = 0x9800;
    state->index_array_dma = 0x10;
    u8* ib = vm_base + cellGcmResolveLocated(1, state->index_array_offset);
    for (unsigned k = 0; k < refs; ++k) {
        ib[2 * k] = 0;
        ib[2 * k + 1] = guest[k];
    }
    if (cellGcmMapEaIoAddress(ea_a, io, page)) return 0;
    if (cellGcmMapEaIoAddress(ea_b, io + page, page)) {
        cellGcmUnmapIoAddress(io);
        return 0;
    }
    for (unsigned k = 0; k < 16; ++k) vm_base[ea_a + page - 16 + k] = (u8)(k + 3);
    for (unsigned k = 0; k < 34 * 32; ++k) {
        vm_base[ea_b + k] = (u8)(k * 7);
        vm_base[ea_c + k] = (u8)(k * 11 + 13);
    }
    VPSlot vertices[refs * stride], expected[refs * stride], scalar[16];
    memset(vertices, 0xa6, sizeof(vertices));
    memset(expected, 0xa6, sizeof(expected));
    u32 indices[refs], first = 0;
    int ok = 1, mapped = 1;
    const unsigned counts[] = {7, 1, 2};
    for (unsigned packet = 0; packet < 3; ++packet) {
        if (packet == 1) {
            if (cellGcmUnmapIoAddress(io + page)) { ok = 0; break; }
            mapped = cellGcmMapEaIoAddress(ea_c, io + page, page) == 0;
            if (!mapped) { ok = 0; break; }
        }
        if (packet == 2) vm_base[ea_c + 16] ^= 0x5a;
        u32 count = counts[packet];
        u32 written = port_index_draw_packet(state, first, count, vertices + first * stride,
            indices + first, base + first, &inputs, stride, packet != 0);
        ok &= port_packet_stream.packed_enabled && written <= count;
        if (packet == 0) ok &= indices[1] == indices[2];
        if (packet == 1) ok &= indices[7] != indices[6];
        if (packet == 2) ok &= indices[8] != indices[7] && indices[8] == indices[9];
        for (u32 k = first; k < first + count; ++k) {
            u32 physical = indices[k] - base;
            if (physical >= first + written) { ok = 0; break; }
            read_vp_vertex(state, guest[k], scalar);
            for (unsigned j = 0; j < 6; ++j) {
                unsigned slot = slots[j];
                /* For a continued index, the earlier phase already supplied
                 * its reference bytes. Never replace that expectation. */
                if (physical >= first) expected[physical * stride + slot] = scalar[slot];
                else ok &= !memcmp(&expected[physical * stride + slot], &scalar[slot], sizeof(VPSlot));
            }
        }
        ok &= !memcmp(vertices, expected, sizeof(vertices));
        first += count;
    }
    port_packet_stream.state = NULL;
    if (mapped && cellGcmUnmapIoAddress(io + page)) ok = 0;
    if (cellGcmUnmapIoAddress(io)) ok = 0;
    return ok;
}
