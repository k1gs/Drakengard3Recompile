/* Capture the guest raster registers on the FIFO owner, before a primitive
 * samples them. The shadow trigger arms a bounded observation in the scene. */
static struct {
    u32 enable[3], scale, bias;
} port_shadow_offset;

static void port_observe_shadow_method(u32 method, u32 data)
{
    switch (method) {
    case 0x0a60: port_shadow_offset.enable[0] = data; break;
    case 0x0a64: port_shadow_offset.enable[1] = data; break;
    case 0x0a68: port_shadow_offset.enable[2] = data; break;
    case 0x0a78: port_shadow_offset.scale = data; break;
    case 0x0a7c: port_shadow_offset.bias = data; break;
    }
}

static void port_observe_shadow_raster(const rsx_state* state)
{
    static const char* trigger;
    static unsigned initialized, polls, armed, draws, shown;
    static u32 seen[64][9];
    if (!initialized) {
        trigger = getenv("PORT_SHADOW_TRACE_TRIGGER");
        initialized = 1;
    }
    if (!trigger || draws >= 3072) return;
    if (!armed) {
        if ((polls++ & 255u) != 0) return;
        FILE* file = fopen(trigger, "rb");
        if (!file) return;
        fclose(file);
        armed = 1;
    }
    ++draws;
    const u32 key[] = {state->surface_zeta_offset, state->surface_zeta_pitch,
        state->viewport_w, state->viewport_h, port_shadow_offset.enable[0],
        port_shadow_offset.enable[1], port_shadow_offset.enable[2], port_shadow_offset.scale, port_shadow_offset.bias};
    for (unsigned i = 0; i < shown; ++i) if (memcmp(seen[i], key, sizeof(key)) == 0) return;
    if (shown >= sizeof(seen) / sizeof(seen[0])) return;
    memcpy(seen[shown++], key, sizeof(key));
    fprintf(stderr, "[shadow-raster] begin=%u zeta=%08X pitch=%u viewport=%ux%u "
            "point=%X line=%X fill=%X scaleBits=%08X biasBits=%08X fp=%08X\n",
            draws, key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7], key[8], state->shader_program);
}
