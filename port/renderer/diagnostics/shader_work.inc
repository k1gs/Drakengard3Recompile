/* A prewarm worker can stay in D3DCompile across a PERF boundary. Count the
 * call in every window it overlaps, including attempts that ultimately fail. */
enum { PORT_COMPILE_VS, PORT_COMPILE_FP, PORT_COMPILE_CS, PORT_COMPILE_OTHER, PORT_COMPILE_STAGES };
static SRWLOCK port_compile_lock = SRWLOCK_INIT;
static unsigned port_compile_active[PORT_COMPILE_STAGES], port_compile_window[PORT_COMPILE_STAGES];
static int port_last_window_compiled_shaders;

static HRESULT port_counted_d3d_compile(const void* source, SIZE_T bytes, LPCSTR name,
                                        const D3D_SHADER_MACRO* defines, ID3DInclude* includes,
                                        LPCSTR entry, LPCSTR target, UINT flags, UINT effect_flags,
                                        ID3DBlob** code, ID3DBlob** errors)
{
    unsigned stage = PORT_COMPILE_OTHER;
    if (target && strncmp(target, "vs_", 3) == 0) stage = PORT_COMPILE_VS;
    else if (target && strncmp(target, "ps_", 3) == 0) stage = PORT_COMPILE_FP;
    else if (target && strncmp(target, "cs_", 3) == 0) stage = PORT_COMPILE_CS;
    AcquireSRWLockExclusive(&port_compile_lock);
    ++port_compile_active[stage];
    ++port_compile_window[stage];
    ReleaseSRWLockExclusive(&port_compile_lock);
    HRESULT result = D3DCompile(source, bytes, name, defines, includes, entry, target,
                                flags, effect_flags, code, errors);
    AcquireSRWLockExclusive(&port_compile_lock);
    --port_compile_active[stage];
    ReleaseSRWLockExclusive(&port_compile_lock);
    return result;
}

static void port_emit_shader_work(void)
{
    unsigned window[PORT_COMPILE_STAGES];
    AcquireSRWLockExclusive(&port_compile_lock);
    memcpy(window, port_compile_window, sizeof(window));
    memcpy(port_compile_window, port_compile_active, sizeof(port_compile_window));
    ReleaseSRWLockExclusive(&port_compile_lock);
    port_last_window_compiled_shaders = window[PORT_COMPILE_VS] || window[PORT_COMPILE_FP] ||
                                        window[PORT_COMPILE_CS] || window[PORT_COMPILE_OTHER];
    fprintf(stderr, "[shader-work] vs=%u fp=%u cs=%u other=%u\n",
            window[PORT_COMPILE_VS], window[PORT_COMPILE_FP], window[PORT_COMPILE_CS], window[PORT_COMPILE_OTHER]);
}

#define D3DCompile port_counted_d3d_compile
