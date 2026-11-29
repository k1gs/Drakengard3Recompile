/* These single-sample fixtures have just one uniform color conversion. FXC
 * can flatten an early return and run the power even when gamma is off. */
static int port_check_gamma_fast_path(ID3DBlob* shader)
{
    ID3DBlob* assembly = NULL;
    HRESULT hr = D3DDisassemble(shader->lpVtbl->GetBufferPointer(shader),
                                shader->lpVtbl->GetBufferSize(shader), 0, NULL, &assembly);
    if (FAILED(hr)) return 0;
    const char* code = (const char*)assembly->lpVtbl->GetBufferPointer(assembly);
    const char* branch = strstr(code, "\nif_nz ");
    const char* end = branch ? strstr(branch, "\nendif") : NULL;
    const char* logarithm = branch ? strstr(branch, "log ") : NULL;
    const char* exponent = logarithm ? strstr(logarithm, "exp ") : NULL;
    int guarded = end && exponent && exponent < end;
    assembly->lpVtbl->Release(assembly);
    return guarded;
}

static int port_check_gamma_programs(void)
{
    static char hlsl[RSX_FP_HLSL_BUFFER_SIZE];
    const unsigned opcodes[] = {0x17, 0x18, 0x31, 0x2f}; /* TEX, TXP, TXB, TXL */
    unsigned compiled = 0;
    unsigned guarded = 0;
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned cube = 0; cube < 2; ++cube) {
            u8 program[16] = {0};
            /* Read TEX0 on unit 15 and write all lanes of r0. */
            port_fp_word(program, (opcodes[i] << 24) | (15u << 17) | (4u << 13) | (15u << 9) | 1u);
            port_fp_word(program + 4, 1u | (1u << 11) | (2u << 13) | (3u << 15) | (7u << 18));
            int result = port_decompile_guest_fp(program, sizeof(program), 1, cube << 15,
                                                 hlsl, sizeof(hlsl));
            if (result != 1 || !strstr(hlsl, "port_gamma_sample(rsx_tex") ||
                !strstr(hlsl, "(port_texture_gamma[1] >> 28)")) continue;
            ID3DBlob* shader = NULL;
            HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "texture-readout", NULL, NULL,
                                    "main", "ps_5_0", 0, 0, &shader, NULL);
            if (SUCCEEDED(hr)) {
                ++compiled;
                guarded += port_check_gamma_fast_path(shader);
            }
            if (shader) shader->lpVtbl->Release(shader);
        }
    }
    fprintf(stderr, "[compat-check] gamma-aware 2D and cube programs compiled=%u/8 guarded=%u/8\n",
            compiled, guarded);
    return compiled == 8 && guarded == 8;
}

int port_check_texture_readout(void)
{
    rsx_state state;
    rsx_state_init(&state);
    int ok = port_check_gamma_programs();
    for (unsigned i = 0; i < PORT_TEXTURE_UNITS; ++i)
        ok &= state.textures[i].control1 == 0xaae4u;
    ok &= rsx_remap_to_d3d(state.textures[0].control1, 0x81) == 0x1a00u;
    rsx_process_method(&state, NV4097_SET_TEXTURE_OFFSET + 0x10, 0);
    ok &= rsx_remap_to_d3d(state.textures[0].control1, 0x81) == 0x1924u;
    ok &= rsx_remap_to_d3d(0xaae4u, 0x88) == D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    ok &= rsx_remap_to_d3d(0x55e4u, 0x81) == 0x1b6du;
    ok &= rsx_remap_to_d3d(0xaaffu, 0x81) == 0x1000u;

    D3D12DrawRecord draw = {0};
    u32 masks[2] = {0};
    for (unsigned unit = 0; unit < PORT_TEXTURE_UNITS; ++unit) {
        draw.tex[unit].set = 1;
        draw.tex[unit].fmt = 0xa8;
        draw.tex[unit].ctrl1 = 0xaae4u;
        draw.tex[unit].sampler_address = unit << 20;
    }
    port_pack_texture_gamma(&draw, masks);
    ok &= masks[0] == 0x76543210u && masks[1] == 0xfedcba98u;
    ok &= port_texture_gamma_mask(0x88, 0x60710101, 0x02042000, 0xaae4) == 7;
    ok &= port_texture_gamma_mask(0x81, 0x60010101, 0x02042000, 0xaae4) == 0;
    ok &= port_texture_gamma_mask(0xba, 0x00f00000, 0, 0xaae4) == 0;
    ok &= port_texture_gamma_mask(0x90, 0x00f00000, 0, 0xaae4) == 0;
    ok &= port_texture_gamma_mask(0x88, 0x00f00000, 0x20000000, 0xaae4) == 14;
    ok &= port_texture_gamma_mask(0x88, 0x00f00000, 0x20000000, 0xaa1b) == 13;
    fprintf(stderr, "[compat-check] texture readout 16 units, B8 crossbar, color/float/depth, signed lanes %s\n",
            ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
