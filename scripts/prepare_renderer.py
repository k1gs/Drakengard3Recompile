"""Build-local renderer fixes, capture diagnostics and CPU contract fixtures."""
import re
from pathlib import Path
from prepare_texcoord_varyings import prepare_draw_output_mask, prepare_fragment_inputs, prepare_vertex_outputs
from prepare_fragment_precision import prepare as prepare_fragment_precision
import prepare_texture_gamma
from prepare_texture_units import prepare as prepare_texture_units
from prepare_frame_boundaries import prepare as prepare_frame_boundaries
from prepare_texture_cache import prepare as prepare_texture_cache
from prepare_vertex_fetch import prepare as prepare_vertex_fetch
from prepare_pipeline_storage import prepare as prepare_pipeline_storage, prepare_prewarm as prepare_pipeline_prewarm
from prepare_queue_fence import prepare as prepare_queue_fence
from prepare_index_upload import prepare as prepare_index_upload
from prepare_depth_surfaces import prepare as prepare_depth_surfaces
from prepare_feedback_surfaces import prepare as prepare_feedback_surfaces
from prepare_pix_capture import prepare as prepare_pix_capture
from prepare_texture_prepass import prepare as prepare_texture_prepass
from prepare_scissor import prepare as prepare_scissor
from prepare_samplers import prepare as prepare_samplers
from prepare_mip_uploads import prepare as prepare_mip_uploads
from prepare_stencil import prepare as prepare_stencil
from prepare_rt_lifetime import prepare as prepare_rt_lifetime
from prepare_clear import prepare as prepare_clear
from prepare_color_surfaces import prepare as prepare_color_surfaces
from prepare_rt_layouts import prepare as prepare_rt_layouts
from prepare_renderer_options import prepare as prepare_renderer_options
from compat_source import resolve_local_includes


def prepare(sdk, output):
    # Source and destination indices are six bits. Initialize all lanes in
    # both files without asking FXC to unroll 64 loop iterations per shader.
    fp_source=sdk/'libs/video/rsx_fp_decompiler.c'
    prepare_vertex_outputs(sdk, output)
    fp_text=prepare_fragment_inputs(fp_source.read_text(encoding='utf-8'))
    # The masked register write must select a lane without arithmetic on the
    # inactive value. A lerp can propagate NaNs/Infs or round an active value.
    for old, new in (
        ('''                        /* Per-component select gated by the CC sign test.
                         * lerp(dst, _v, mask) == mask ? _v : dst since the
                         * mask is exactly 0.0/1.0 from the bool->float cast. */''',
         '                        /* Select register lanes by the CC sign test. */'),
        (r'''                                 "      float4 _p = (float4)((cc%u).%s %s (float4)0.0);\n"
                                 "      %s[%u].%s = lerp(%s[%u].%s, _v.%s, _p.%s);\n",
                                 cc_read, cswz, cmp_op,
                                 reg, dst_idx, m, reg, dst_idx, m, m, m);''',
         r'''                                 "      bool4 _p = (cc%u).%s %s (float4)0.0;\n"
                                 "      %s[%u].%s = _p.%s ? _v.%s : %s[%u].%s;\n",
                                 cc_read, cswz, cmp_op,
                                 reg, dst_idx, m, m, m, reg, dst_idx, m);'''),
    ):
        if fp_text.count(old) != 1:
            raise ValueError('Pinned fragment predicate emission changed')
        fp_text = fp_text.replace(old, new)
    for old,new in (
        ('float4 r[48]; float4 h[48];',
         'float4 r[64] = (float4[64])0; float4 h[64] = (float4[64])0;'),
        (r'        "    [unroll] for (int _i = 0; _i < 48; _i++) { r[_i] = (float4)0; h[_i] = (float4)0; }\n"',
         ''),
    ):
        if fp_text.count(old)!=1:
            raise ValueError('Pinned fragment register declaration changed: '+old)
        fp_text=fp_text.replace(old,new)
    # DDX and DDY take the derivative of the swizzled, modified source.
    # The common writeback applies the destination mask, scale and predicate.
    arithmetic = '        case OP_FRC: snprintf(rhs, sizeof(rhs), "frac(%s)", a); break;'
    if fp_text.count(arithmetic) != 1:
        raise ValueError('Pinned fragment arithmetic anchor changed')
    fp_text = fp_text.replace(arithmetic, arithmetic + '''
        case OP_DDX: snprintf(rhs, sizeof(rhs), "ddx(%s)", a); break;
        case OP_DDY: snprintf(rhs, sizeof(rhs), "ddy(%s)", a); break;''')
    fp_text = prepare_fragment_precision(fp_text)
    fp_text = prepare_texture_gamma.fragment(fp_text)
    fp_target=output/'rsx_fp_decompiler_compat.c'
    if not fp_target.exists() or fp_target.read_text(encoding='utf-8')!=fp_text:
        fp_target.write_text(fp_text,encoding='utf-8')
    source=sdk/'libs/video/rsx_d3d12_backend.c'
    text=prepare_draw_output_mask(source.read_text(encoding='utf-8'))
    start=text.index('    /* Garbage-projection fallback (vkcube; see the original comment). */')
    end=text.index('\n}\n',start)
    old=text[start:end]
    if 'c[0]=1.358f' not in old or '!(c00 > 0.0f && c00 < 8.0f)' not in old:
        raise ValueError('Pinned projection replacement changed')
    text=text[:start]+'    /* Upload the guest constants exactly. Their sign or magnitude does not\n     * identify a projection matrix, and valid camera rows may start negative. */\n'+text[end:]
    def replace(old,new,count=1):
        nonlocal text
        if text.count(old)!=count:
            raise ValueError('Pinned renderer anchor changed: '+old[:100])
        text=text.replace(old,new)
    # Visible tests require an explicit runner opt-in; direct launches stay hidden.
    replace('WS_OVERLAPPEDWINDOW | WS_VISIBLE,',
            'WS_OVERLAPPEDWINDOW | ((getenv("PORT_VISIBLE_TEST") && !strcmp(getenv("PORT_VISIBLE_TEST"),"1")) ? WS_VISIBLE : 0),')
    replace('''        if (wp == VK_ESCAPE) {
            s_d3d.window_closed = 1;
            DestroyWindow(hwnd);
        }''', '''        /* Escape is guest Start. Emergency exit belongs to the runner's
         * focused-window F12 watchdog, not to a guest control key. */''')
    replace('static HWND create_window(u32 width, u32 height, const char* title)', r'''/* No window is created by this contract check. Keyboard Start must not
 * destroy the render window; the bounded runner owns emergency F12 exit. */
int port_check_window_input(void)
{
    int saved=s_d3d.window_closed;
    s_d3d.window_closed=0;
    d3d12_wndproc(NULL,WM_KEYDOWN,VK_ESCAPE,0);
    int escape_preserved=!s_d3d.window_closed;
    s_d3d.window_closed=0;
    d3d12_wndproc(NULL,WM_KEYDOWN,VK_RETURN,0);
    int enter_preserved=!s_d3d.window_closed;
    s_d3d.window_closed=saved;
    fprintf(stderr,"[compat-check] keyboard Start keeps window: Escape=%d Enter=%d %s\n",
        escape_preserved,enter_preserved,escape_preserved&&enter_preserved?"PASS":"FAIL");
    return escape_preserved&&enter_preserved?0:1;
}

static HWND create_window(u32 width, u32 height, const char* title)''')
    replace('    int dumping = (s_d3d.dump_frames_left > 0 && s_d3d.readback_buf\n                   && s_d3d.dump_skip_left == 0);', r'''    int dumping = (s_d3d.dump_frames_left > 0 && s_d3d.readback_buf
                   && s_d3d.dump_skip_left == 0);
    { const char* trigger=getenv("PORT_CAPTURE_TRIGGER");
      if(trigger && GetFileAttributesA(trigger)==INVALID_FILE_ATTRIBUTES) dumping=0; }''')
    replace(r'''        printf("[D3D12] dumped %s (%ux%u)\n", path, s_d3d.width, s_d3d.height);''', r'''        char ops_path[540];snprintf(ops_path,sizeof(ops_path),"%s.ops",path);
        FILE* ops=fopen(ops_path,"w");
        if(ops) {
            fprintf(ops,"frame=%llu draws=%u\n",(unsigned long long)s_d3d.frame_count,s_dbg_last_draws);
            for(u32 i=0;i<s_dbg_last_draws && i<MAX_DRAWS;i++) {
                const D3D12DrawRecord* r=&s_d3d.draws[i];
                fprintf(ops,"%u clear=%d rt=%08X verts=%u cmask=%X fp=%08X depth=%X tex0=%08X source_rt=%d\n",
                    i,r->is_clear,r->rt_off,r->vertex_count,r->cmask,r->fp_addr,r->depth_key,
                    r->tex[0].raw,r->tex_rt[0]);
            }
            fclose(ops);
        }
        printf("[D3D12] dumped %s (%ux%u)\n", path, s_d3d.width, s_d3d.height);''')
    replace('static void render_frame(void)', r'''
extern void port_note_video_frame(unsigned);
static unsigned port_is_movie_draws(const D3D12DrawRecord* draws,u32 count,u32 w,u32 h)
{
    const D3D12DrawRecord* r=NULL;
    for(u32 i=0;i<count;i++) {
        if(draws[i].is_clear) continue;
        if(r) return 0;
        r=&draws[i];
    }
    unsigned video=0;
    if(r) {
        video=r->is_vp && !r->is_clear && (!r->rt_off || r->rt_display) && r->vertex_count==6;
        for(unsigned u=0;video && u<3;u++) {
            unsigned divisor=u?2:1;
            video=r->tex[u].set && r->tex[u].fmt==0xA1 &&
                  r->tex[u].w==w/divisor && r->tex[u].h==h/divisor;
        }
    }
    return video;
}
int port_check_movie_detection(void)
{
    D3D12DrawRecord r[3]={0};r[0].is_clear=1;
    r[1].is_vp=1;r[1].vertex_count=6;
    for(unsigned u=0;u<3;u++) {
        r[1].tex[u].set=1;r[1].tex[u].fmt=0xA1;
        r[1].tex[u].w=u?640:1280;r[1].tex[u].h=u?360:720;
    }
    int video=port_is_movie_draws(r,2,1280,720);
    r[2]=r[1];int menu=!port_is_movie_draws(r,3,1280,720);
    r[1].tex[0].fmt=0xA5;int rgba=!port_is_movie_draws(r,2,1280,720);
    int clear_only=!port_is_movie_draws(r,1,1280,720);
    int ok=video&&menu&&rgba&&clear_only;
    fprintf(stderr,"[compat-check] movie detection: ordered-clear=%d menu-rejected=%d rgba-rejected=%d clear-only=%d %s\n",
        video,menu,rgba,clear_only,ok?"PASS":"FAIL");
    return ok?0:1;
}
static void port_note_movie_draws(void)
{
    static unsigned frame_draws=0,movie_only=1;
    for(u32 i=0;i<s_d3d.draw_count;i++) {
        if(s_d3d.draws[i].is_clear) continue;
        frame_draws++;
        movie_only &= port_is_movie_draws(&s_d3d.draws[i],1,s_d3d.width,s_d3d.height);
    }
    if(s_present_this_frame) {
        port_note_video_frame(frame_draws==1 && movie_only);
        frame_draws=0;movie_only=1;
    }
}
static void render_frame(void)''')
    replace('    double _rf0 = perf_on() ? perf_now() : 0.0;',
            '    port_note_movie_draws();\n    double _rf0 = perf_on() ? perf_now() : 0.0;')
    # Dimensions do not identify a texture's producer. In particular, the
    # movie's full-size B8 luma plane must sample guest memory, not the previous
    # displayed frame (which feeds old images and subtitles back into itself).
    start=text.index('            /* Display-sized sampler source -> the rendered frame. */')
    end=text.index('            /* A sampler whose guest buffer was never written,',start)
    if 'SCREEN_AS_TEX' not in text[start:end] or 's_screen_copy' not in text[start:end]:
        raise ValueError('Pinned screen-size sampler override changed')
    text=text[:start]+text[end:]
    # The only remaining reader of the synthetic screen snapshot is its
    # explicit diagnostic dump. Keep the original copy path for comparison.
    start = text.index('static void screen_copy_capture(u32 fi)\n{')
    end = text.index('\n}', start) + 2
    outside = re.sub(r'/\*.*?\*/|//[^\n]*', '', text[:start] + text[end:], flags=re.S)
    declaration = 'static ID3D12Resource* s_screen_copy = NULL;'
    if 's_screen_copy' in outside.replace(declaration, ''):
        raise ValueError('Screen snapshot has a new consumer; review its lifetime')
    replace('''static void screen_copy_capture(u32 fi)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("SCREEN_AS_TEX"); en = e ? atoi(e) : 1; }
    if (!en || !s_d3d.device) return;''', '''static void port_screen_copy_capture(u32 fi, int legacy, int dump_requested)
{
    if (!s_d3d.device || (!legacy && !(dump_requested && s_d3d.readback_buf))) return;''')
    replace('''                { static int sd = -1;
                  if (sd < 0) { const char* e = getenv("SCREENCOPY_DUMP"); sd = e ? atoi(e) : 0; }
                  if (sd && s_d3d.readback_buf) {''', '''                {
                  if (dump_requested && s_d3d.readback_buf) {''')
    copy = '                    s_screen_copy, s_d3d.render_targets[fi]);'
    replace(copy, copy + '''
                if (perf_on()) {
                    ++port_screen_copy_count;
                    port_screen_copy_bytes += (u64)s_d3d.width * s_d3d.height * 4;
                }''')
    start = text.index('static void port_screen_copy_capture(')
    end = text.index('\n}', start) + 2
    text = text[:end] + '''

static void screen_copy_capture(u32 fi)
{
    static int enabled = -1, dump_requested;
    if (enabled < 0) {
        const char* capture = getenv("SCREEN_AS_TEX");
        const char* dump = getenv("SCREENCOPY_DUMP");
        enabled = !capture || atoi(capture) != 0;
        dump_requested = dump && atoi(dump) != 0;
    }
    if (enabled) port_screen_copy_capture(fi, port_legacy_screen_copy, dump_requested);
}
''' + text[end:]
    # A 16-KiB decode window can carry at most 512 CONST instructions, each
    # consuming 16 instruction bytes and 16 payload bytes. b1 also has five
    # metadata rows; round (512+5)*16 to the D3D12 256-byte CBV alignment.
    replace('#define VP_FPCB_STRIDE    1280','#define VP_FPCB_STRIDE    8448')
    replace('VPVSEntry             vp_vs[VP_VS_CACHE];',
            'VPVSEntry*            vp_vs;\n    int                   vp_vs_capacity;')
    # Keep one owned bytecode entry per compiled program until shutdown.
    # A FIFO fence retires a batch, not the shaders used by subsequent frames.
    cache_helper=r'''
static void port_release_vs_cache(void)
{
    for(int i=0;i<s_d3d.vp_vs_n;i++)
        if(s_d3d.vp_vs[i].vs) s_d3d.vp_vs[i].vs->lpVtbl->Release(s_d3d.vp_vs[i].vs);
    free(s_d3d.vp_vs);s_d3d.vp_vs=NULL;
    s_d3d.vp_vs_n=0;s_d3d.vp_vs_capacity=0;
}

static int vp_reserve_vs_slot(void)
{
    if (s_d3d.vp_vs_n < s_d3d.vp_vs_capacity) return s_d3d.vp_vs_n++;
    int capacity=s_d3d.vp_vs_capacity+VP_VS_CACHE;
    VPVSEntry* entries=(VPVSEntry*)realloc(s_d3d.vp_vs,sizeof(VPVSEntry)*(size_t)capacity);
    if(!entries) { fprintf(stderr,"[VP] shader cache allocation failed\n");abort(); }
    memset(entries+s_d3d.vp_vs_capacity,0,sizeof(VPVSEntry)*(size_t)(capacity-s_d3d.vp_vs_capacity));
    s_d3d.vp_vs=entries;s_d3d.vp_vs_capacity=capacity;
    return s_d3d.vp_vs_n++;
}

'''
    replace('static int vp_get_vs(const rsx_state* st)',cache_helper+'static int vp_get_vs(const rsx_state* st)')
    replace('    /* Release D3D12 resources */',
            '    port_release_vs_cache();\n\n    /* Release D3D12 resources */')
    replace('''    int slot;
    if (s_d3d.vp_vs_n < VP_VS_CACHE) slot = s_d3d.vp_vs_n++;
    else {  /* evict slot 0 */
        if (s_d3d.vp_vs[0].vs) s_d3d.vp_vs[0].vs->lpVtbl->Release(s_d3d.vp_vs[0].vs);
        memmove(&s_d3d.vp_vs[0], &s_d3d.vp_vs[1], sizeof(VPVSEntry)*(VP_VS_CACHE-1));
        slot = VP_VS_CACHE - 1;
    }''','    int slot = vp_reserve_vs_slot();')

    replace('static int vp_get_vs(const rsx_state* st)', r'''
int port_check_vertex_program_identity(void)
{
    extern int rsx_vp_decompile(const uint8_t*,u32,char*,u32);
    /* Only the first terminated program is consumed by the decompiler. */
    u8 code[64]={0};code[12]=1;
    char* a=(char*)calloc(1,262144);char* b=(char*)calloc(1,262144);
    if(!a || !b) {free(a);free(b);return 2;}
    u32 first=vp_hash_ucode(code,sizeof(code));
    int na=rsx_vp_decompile(code,sizeof(code),a,262144);
    code[32]=0x51;code[48]=0xA7;
    u32 tail=vp_hash_ucode(code,sizeof(code));
    int nb=rsx_vp_decompile(code,sizeof(code),b,262144);
    int same_source=na==1 && nb==1 && !strcmp(a,b);
    int stable=first==tail;
    code[0]=4; /* Consumed instruction words must still affect the key. */
    int instruction=vp_hash_ucode(code,sizeof(code))!=tail;code[0]=0;
    code[12]=0;code[28]=1; /* Move END: the second instruction now matters. */
    u32 longer=vp_hash_ucode(code,sizeof(code));code[16]=4;
    int extended=vp_hash_ucode(code,sizeof(code))!=longer;
    code[12]=code[28]=0;code[44]=code[60]=0;
    u32 unterminated=vp_hash_ucode(code,sizeof(code));code[63]^=0x20;
    int bounded=vp_hash_ucode(code,sizeof(code))!=unterminated;
    int ok=stable&&same_source&&instruction&&extended&&bounded;
    fprintf(stderr,"[compat-check] VP program identity: tail-stable=%d source-same=%d instruction=%d extended=%d unterminated=%d %s\n",
            stable,same_source,instruction,extended,bounded,ok?"PASS":"FAIL");
    free(a);free(b);return ok?0:1;
}

static int vp_get_vs(const rsx_state* st)''')

    # Resident VP memory can contain other programs after this one's END.
    # Match the byte range consumed by the decompiler, retaining the full
    # bounded input when no END exists so malformed programs keep their key.
    replace('static u32 vp_hash_ucode(const u8* p, u32 n)\n{', r'''static u32 vp_hash_ucode(const u8* p, u32 n)
{
    extern u32 rsx_vp_program_size_instrs(const u8*,u32);
    u32 instructions=rsx_vp_program_size_instrs(p,n);
    if(instructions) n=instructions*16u;''')
    # Snapshot identity at record time so captures can detect stale bindings.
    replace('    int vs_idx;         /* VPVSEntry slot',
            '    u32 vs_hash;\n    int vs_idx;         /* VPVSEntry slot')
    replace('dr->vs_idx = vp_get_vs(s_d3d.current_rsx_state);',
            'dr->vs_idx = vp_get_vs(s_d3d.current_rsx_state);\n            dr->vs_hash = dr->vs_idx>=0 ? s_d3d.vp_vs[dr->vs_idx].hash : 0;',3)
    fp_helper=r'''
#define PORT_FP_PROGRAM_BYTES 16384u
#define PORT_FP_CONSTANT_CAPACITY (PORT_FP_PROGRAM_BYTES/32u)
static int port_collect_guest_fp(const u8* ucode,u32 bytes,float* out)
{
    rsx_fp_constant_block block;
    int count=rsx_fp_collect_constants(ucode,bytes,&block);
    if(count<0 || (u32)count>PORT_FP_CONSTANT_CAPACITY) {
        extern uint8_t* vm_base;
        uintptr_t off=(uintptr_t)ucode-(uintptr_t)vm_base;
        u32 extended=bytes;
        if(off>=0xC0000000u && off<0xCFFF0000u) extended=16384;
        fprintf(stderr,"[FP] malformed/oversized constant bank count=%d vmoff=%08llX limit=%u extended_size=%u\n",
            count,(unsigned long long)off,bytes,rsx_fp_program_size(ucode,extended));
        const char* dir=getenv("RSX_CAP_DIR");
        if(dir) {
            char path[512];CreateDirectoryA(dir,NULL);
            snprintf(path,sizeof(path),"%s/invalid_fp_%08llX.ucode",dir,(unsigned long long)off);
            FILE* f=fopen(path,"wb");if(f) { fwrite(ucode,1,extended,f);fclose(f); }
        }
        abort();
    }
    memset(out,0,PORT_FP_CONSTANT_CAPACITY*16);
    memcpy(out,block.values,(size_t)count*16);
    return count;
}
static int port_decompile_guest_fp(const u8* ucode,u32 bytes,int exp32,u32 cube_mask,char* out,u32 size)
{
    u32 count=0;
    int n=rsx_fp_decompile_buffered_ex(ucode,bytes,exp32?0x40u:0u,cube_mask,out,size,&count);
    if(n<=0) return n;
    if(count>PORT_FP_CONSTANT_CAPACITY) { fprintf(stderr,"[FP] constant bank overflow: %u slots\n",count);abort(); }
    /* Keep the existing per-draw b1 allocation: four texture-scale rows,
     * alpha-test row, then 512 exact inline-constant rows. The modern SDK
     * decompiler otherwise puts constants first in a variable-size bank. */
    char* begin=strstr(out,"cbuffer PSConstants : register(b1) {");
    char* end=begin?strstr(begin,"};\n"):NULL;
    if(!end) { fprintf(stderr,"[FP] buffered cbuffer declaration missing\n");abort(); }
    end+=3;
    const char layout[]="cbuffer PSConstants : register(b1) {\n"
        "    float4 rsx_texscale[4];\n    float4 rsx_alphatest;\n    float4 fp_constants[512];\n};\n";
    size_t tail=strlen(end)+1;
    if((size_t)(begin-out)+sizeof(layout)-1+tail>size) return -1;
    memmove(begin+sizeof(layout)-1,end,tail);memcpy(begin,layout,sizeof(layout)-1);
    return n;
}

'''
    replace('static ID3D12PipelineState* vp_get_fp_pso(',fp_helper+'static ID3D12PipelineState* vp_get_fp_pso(')
    replace('rsx_fp_extract_consts(vm_base + foff, 4096, &ts[20], 64);',
            'port_collect_guest_fp(vm_base + foff, 4096, &ts[20]);')
    replace('int n = rsx_fp_decompile(vm_base + off, 4096, RSX_FP_CTRL_AUTO, hlsl, sizeof(hlsl));',
            'int n = port_decompile_guest_fp(vm_base + off, 4096, exp32, cube_mask, hlsl, sizeof(hlsl));')
    replace('    HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "guest_fp", NULL, NULL,',r'''    static unsigned compile_seq=0;
    unsigned seq=++compile_seq;
    const char* render_trace=getenv("PORT_RENDER_TRACE");
    unsigned trace_limit=render_trace && atoi(render_trace)>1 ? (unsigned)atoi(render_trace) : 128u;
    int trace=render_trace && seq<=trace_limit;
    ULONGLONG compile_started=GetTickCount64();
    if(trace) fprintf(stderr,"[RENDER] FP compile begin seq=%u fp=%08X vs=%08X code=%08X slot=%d gen=%u blend=%08X nrt=%d fmt=%u exp=%d mask=%X cull=%X cube=%X depth=%X\n",seq,fp_addr,vs_hash,uhash,vs_idx,s_d3d.vp_gen,blend,nrt,(unsigned)rtfmt,exp32,cmask,cull,cube_mask,depth_key);
    HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "guest_fp", NULL, NULL,''')
    replace('    int n = port_decompile_guest_fp(vm_base + off, 4096, exp32, cube_mask, hlsl, sizeof(hlsl));',r'''    int n = port_decompile_guest_fp(vm_base + off, 4096, exp32, cube_mask, hlsl, sizeof(hlsl));
    const char* fp_capdir=getenv("RSX_CAP_DIR");
    if(fp_capdir && n>0) {
        char path[512];CreateDirectoryA(fp_capdir,NULL);
        snprintf(path,sizeof(path),"%s/fs_%08X_%08X.hlsl",fp_capdir,fp_addr,uhash);
        FILE* f=fopen(path,"w");
        if(f) { fprintf(f,"/* fp=%08X code_hash=%08X vmoff=%08X instrs=%d */\n%s",fp_addr,uhash,off,n,hlsl);fclose(f); }
    }''')
    replace('"main", "ps_5_0", 0, 0, &pb, &e);\n    if (FAILED(hr) || !pb)',
            '"main", "ps_5_0", 0, 0, &pb, &e);\n    if(trace) fprintf(stderr,"[RENDER] FP compile end seq=%u ms=%llu hr=%08lX\\n",seq,GetTickCount64()-compile_started,(unsigned long)hr);\n    if (FAILED(hr) || !pb)')
    replace('    hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(\n        s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&pso);',
            '    if(trace) fprintf(stderr,"[RENDER] PSO begin seq=%u\\n",seq);\n    hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(\n        s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&pso);\n    if(trace) fprintf(stderr,"[RENDER] PSO end seq=%u ms=%llu hr=%08lX\\n",seq,GetTickCount64()-compile_started,(unsigned long)hr);')
    # Depth is draw state: the renderer batches multiple guest passes before
    # submission, so reading the final rsx_state when building a PSO is too late.
    replace('    u32 cull;', '    u32 depth_key;\n    u32 cull;',2)
    replace('static u32 rsx_cull_key(',r'''static u32 rsx_depth_key(const rsx_state* st)
{
    if (!st) return 0;
    return (st->depth_test_enable ? 1u : 0u) |
           (st->depth_mask ? 2u : 0u) | ((st->depth_func & 7u) << 2);
}

static void guest_depth_state(D3D12_DEPTH_STENCIL_DESC* desc, u32 key)
{
    desc->DepthEnable = (key & 1u) ? TRUE : FALSE;
    desc->DepthWriteMask = (key & 2u) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    /* RSX NEVER..ALWAYS = 0x200..0x207; D3D12 NEVER..ALWAYS = 1..8. */
    desc->DepthFunc = (D3D12_COMPARISON_FUNC)(((key >> 2) & 7u) + 1u);
}

static u32 rsx_cull_key(''')
    replace('u32 cube_mask)\n{','u32 cube_mask, u32 depth_key)\n{')
    replace('s_d3d.vp_fp[i].cull == cull &&',
            's_d3d.vp_fp[i].cull == cull && s_d3d.vp_fp[i].depth_key == depth_key &&')
    replace('    pd.DepthStencilState.DepthEnable = TRUE;\n    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;\n    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;\n    pd.DepthStencilState.StencilEnable = FALSE;\n    /* DEPTH_OFF=1:',
            '    guest_depth_state(&pd.DepthStencilState, depth_key);\n    pd.DepthStencilState.StencilEnable = FALSE;\n    /* DEPTH_OFF=1:')
    replace('s_d3d.vp_fp[s_d3d.vp_fp_n].cube_mask = cube_mask;',
            's_d3d.vp_fp[s_d3d.vp_fp_n].cube_mask = cube_mask;\n    s_d3d.vp_fp[s_d3d.vp_fp_n].depth_key = depth_key;')
    # Guest FP addresses are transient upload locations, not shader identity.
    # Keep address-dependent SDK diagnostics isolated if explicitly enabled.
    key_helper=r'''
static u32 port_fp_address_key(u32 address)
{
    static int addressed=-1;
    if(addressed<0) addressed=getenv("FP_ONE") || getenv("FP_KILL") ||
        getenv("FP_SHOW") || getenv("FP_IDCOLOR") || getenv("FP_TEX_FP");
    return addressed ? address : 0;
}

static ID3D12PipelineState* port_find_fp_pso(const VPFPEntry* key)
{
    for(int i=0;i<s_d3d.vp_fp_n;i++) {
        const VPFPEntry* q=&s_d3d.vp_fp[i];
        /* The compiled VS identity survives relocation in the bytecode cache.
         * A recycled slot is distinguished by vs_hash, never by its index. */
        if(q->fp_addr==key->fp_addr &&
           q->vs_hash==key->vs_hash && q->gen==key->gen &&
           q->blend==key->blend && q->nrt==key->nrt && q->rtfmt==key->rtfmt &&
           q->exp32==key->exp32 && q->ucode_hash==key->ucode_hash &&
           q->cmask==key->cmask && q->cull==key->cull &&
           q->cube_mask==key->cube_mask && q->depth_key==key->depth_key) return q->pso;
    }
    return NULL;
}

int port_check_pipeline_cache(void)
{
    if(s_d3d.vp_fp_n) return 2;
    VPFPEntry key={0};key.fp_addr=port_fp_address_key(0xB781);
    key.vs_idx=19;key.vs_hash=0x32896AD6;key.gen=1;key.ucode_hash=0x9256A870;
    key.nrt=1;key.rtfmt=10;key.exp32=1;key.cmask=15;key.cull=5;key.depth_key=15;
    key.pso=(ID3D12PipelineState*)(uintptr_t)0x1234;
    s_d3d.vp_fp[0]=key;s_d3d.vp_fp_n=1;
    int ok=1;unsigned hits=0,misses=0;
    for(unsigned i=0;i<600;i++) {
        key.fp_addr=port_fp_address_key(0xB781+0x500*i);
        /* A program may return in a different slot after VS cache eviction. */
        key.vs_idx=(int)(i%64);
        if(port_find_fp_pso(&key)==key.pso) hits++;else ok=0;
    }
    /* Each compile-time state field must continue to distinguish pipelines. */
#define CHECK_KEY_FIELD(field) do { key=s_d3d.vp_fp[0];key.field++; \
    if(!port_find_fp_pso(&key)) misses++;else ok=0; } while(0)
    CHECK_KEY_FIELD(vs_hash);CHECK_KEY_FIELD(gen);
    CHECK_KEY_FIELD(blend);CHECK_KEY_FIELD(nrt);CHECK_KEY_FIELD(rtfmt);
    CHECK_KEY_FIELD(exp32);CHECK_KEY_FIELD(ucode_hash);CHECK_KEY_FIELD(cmask);
    CHECK_KEY_FIELD(cull);CHECK_KEY_FIELD(cube_mask);CHECK_KEY_FIELD(depth_key);
#undef CHECK_KEY_FIELD
    memset(&s_d3d.vp_fp[0],0,sizeof(VPFPEntry));s_d3d.vp_fp_n=0;
    fprintf(stderr,"[compat-check] pipeline cache relocated hits=%u state misses=%u %s\n",hits,misses,ok?"PASS":"FAIL");
    return ok?0:1;
}

'''
    replace('static ID3D12PipelineState* vp_get_fp_pso(',key_helper+'static ID3D12PipelineState* vp_get_fp_pso(')
    begin=text.index('    for (int i = 0; i < s_d3d.vp_fp_n; i++)',text.index('static ID3D12PipelineState* vp_get_fp_pso('))
    end=text.index('    s_perf_pso_miss++;',begin)
    original=text[begin:end]
    if 'fp_addr != fp_addr' not in original or 'depth_key == depth_key' not in original:
        raise ValueError('Pinned FP cache lookup changed')
    text=text[:begin]+'''    VPFPEntry key={0};
    key.fp_addr=port_fp_address_key(fp_addr);key.vs_idx=vs_idx;key.vs_hash=vs_hash;
    key.gen=s_d3d.vp_gen;key.blend=blend;key.nrt=nrt;key.rtfmt=(u32)rtfmt;
    key.exp32=exp32;key.ucode_hash=uhash;key.cmask=cmask;key.cull=cull;
    key.cube_mask=cube_mask;key.depth_key=depth_key;
    ID3D12PipelineState* cached=port_find_fp_pso(&key);
    if(cached) return cached;
'''+text[end:]
    replace('s_d3d.vp_fp[s_d3d.vp_fp_n].fp_addr = fp_addr;',
            's_d3d.vp_fp[s_d3d.vp_fp_n].fp_addr = port_fp_address_key(fp_addr);')
    replace('''    if (FAILED(hr)) {
        static int _e3=0;''',r'''    if (FAILED(hr)) {
        /* Capture the actual PSO rejection, before unrelated frame messages
         * exhaust the SDK's general debug-message budget. */
        static unsigned rejected=0;
        if(getenv("D3D12_DBG") && rejected++<16) {
            ID3D12InfoQueue* iq=NULL;
            if(SUCCEEDED(s_d3d.device->lpVtbl->QueryInterface(s_d3d.device,&IID_ID3D12InfoQueue,(void**)&iq)) && iq) {
                UINT64 count=iq->lpVtbl->GetNumStoredMessages(iq);
                for(UINT64 i=count>16?count-16:0;i<count;i++) {
                    SIZE_T size=0;iq->lpVtbl->GetMessage(iq,i,NULL,&size);
                    D3D12_MESSAGE* message=(D3D12_MESSAGE*)malloc(size);
                    if(message && SUCCEEDED(iq->lpVtbl->GetMessage(iq,i,message,&size)) &&
                       message->Severity<=D3D12_MESSAGE_SEVERITY_WARNING)
                        fprintf(stderr,"[PSO-REJECT] fp=%08X vs=%08X id=%d %s\n",fp_addr,vs_hash,(int)message->ID,message->pDescription);
                    free(message);
                }
                iq->lpVtbl->ClearStoredMessages(iq);iq->lpVtbl->Release(iq);
            }
        }
        static int _e3=0;''')
    replace('dr_cube_mask(dr))','dr_cube_mask(dr), dr->depth_key)',2)
    replace('dr->cull = rsx_cull_key(s_d3d.current_rsx_state);',
            'dr->depth_key = rsx_depth_key(s_d3d.current_rsx_state);\n        dr->cull = rsx_cull_key(s_d3d.current_rsx_state);',3)
    replace('r->tex[0].raw, r->tex[1].raw, r->tex[2].raw, r->tex[3].raw);',
            'r->tex[0].raw, r->tex[1].raw, r->tex[2].raw, r->tex[3].raw);\n                fprintf(mf, "      depth enable=%u write=%u func=0x%X key=0x%X\\n", r->depth_key&1u, (r->depth_key>>1)&1u, 0x200u+((r->depth_key>>2)&7u),r->depth_key);')
    # Preserve the exact source shader alongside optional captures. This is
    # diagnostic only and runs on cache misses, before any diagnostic rewrite.
    replace('    int ni = rsx_vp_decompile(vuc, vlen, hlsl, sizeof hlsl);',r'''    int ni = rsx_vp_decompile(vuc, vlen, hlsl, sizeof hlsl);
    const char* capdir=getenv("RSX_CAP_DIR");
    if (capdir && ni>0) {
        char path[512];CreateDirectoryA(capdir,NULL);
        snprintf(path,sizeof(path),"%s/vs_%08X.hlsl",capdir,hash);
        FILE* f=fopen(path,"w");
        if(f) { fprintf(f,"/* hash=%08X start=%u instrs=%d */\n%s",hash,vstart/16,ni,hlsl);fclose(f); }
        snprintf(path,sizeof(path),"%s/vs_%08X.ucode",capdir,hash);
        f=fopen(path,"wb");if(f) { fwrite(vuc,16,(size_t)ni,f);fclose(f); }
    }''')
    replace('    HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "guest_vp2", NULL, NULL,', r'''    static unsigned vp_compile_seq;
    unsigned vp_seq=++vp_compile_seq;
    const char* vp_trace=getenv("PORT_RENDER_TRACE");
    unsigned vp_trace_limit=vp_trace && atoi(vp_trace)>1 ? (unsigned)atoi(vp_trace) : 128u;
    int vp_tracing=vp_trace && vp_seq<=vp_trace_limit;
    ULONGLONG vp_started=GetTickCount64();
    if(vp_tracing) fprintf(stderr,"[RENDER] VS compile begin seq=%u hash=%08X instrs=%d\n",vp_seq,hash,ni);
    HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "guest_vp2", NULL, NULL,''')
    replace('"main", "vs_5_0", 0, 0, &vb, &e);\n    if (e)',
            '"main", "vs_5_0", 0, 0, &vb, &e);\n'
            '    if(vp_tracing) fprintf(stderr,"[RENDER] VS compile end seq=%u ms=%llu hr=%08lX\\n",vp_seq,GetTickCount64()-vp_started,(unsigned long)hr);\n    if (e)')
    replace('        /* Per-draw VP constant banks for the first few offscreen-RT geometry',r'''        /* Capture uploaded inputs for a few scene draws. cb_slot, rather
         * than draw index, is authoritative when adjacent batches merge. */
        if (s_d3d.vp_cb_mapped && s_d3d.vp_vb_mapped) {
            u32 par=(u32)(s_d3d.vp_parity^1);unsigned shown=0;
            for(u32 d=0;d<ndraws && d<MAX_DRAWS && shown<4;d++) {
                const D3D12DrawRecord* r=&s_d3d.draws[d];
                if(r->is_clear || !r->is_vp || r->vertex_count<1000 || !r->rt_off) continue;
                const char* cb=(const char*)s_d3d.vp_cb_mapped+((u64)par*MAX_DRAWS+r->cb_slot)*VP_CB_STRIDE;
                const char* vb=(const char*)s_d3d.vp_vb_mapped+(u64)par*MAX_VERTICES*256+r->vb_byte_offset;
                snprintf(path,sizeof(path),"%s/op%03u.cb",dir,d);
                FILE* f=fopen(path,"wb");if(f) { fwrite(cb,1,RSX_MAX_VERTEX_CONSTANTS*16+32,f);fclose(f); }
                if(s_d3d.vp_fpcb_mapped) {
                    const char* fp=(const char*)s_d3d.vp_fpcb_mapped+((u64)par*MAX_DRAWS+r->cb_slot)*VP_FPCB_STRIDE;
                    snprintf(path,sizeof(path),"%s/op%03u.fpcb",dir,d);
                    f=fopen(path,"wb");if(f) { fwrite(fp,1,VP_FPCB_STRIDE,f);fclose(f); }
                }
                snprintf(path,sizeof(path),"%s/op%03u.vb",dir,d);
                f=fopen(path,"wb");if(f) { fwrite(vb,256,r->vertex_count,f);fclose(f); }
                u32 hash=r->vs_idx>=0 && r->vs_idx<s_d3d.vp_vs_n ? s_d3d.vp_vs[r->vs_idx].hash : 0;
                fprintf(mf,"inputs op%03u vs_hash=%08X recorded_hash=%08X cb_slot=%u vb_byte_offset=%u vertices=%u\n",d,hash,r->vs_hash,r->cb_slot,r->vb_byte_offset,r->vertex_count);
                fprintf(mf,"      inputs fp=%08X exp32=%d alpha_ctl=%08X cull=%X\n",r->fp_addr,r->fp_exp32,r->alpha_ctl,r->cull);
                shown++;
            }
        }
        /* Per-draw VP constant banks for the first few offscreen-RT geometry''')
    # Optional capture filter selects geometry batches rather than repeatedly
    # capturing a lone fullscreen composite. It does not change rendering.
    old='if (s_d3d.frame_count >= target && s_dbg_last_draws > 0) {'
    if text.count(old)!=1: raise ValueError('Pinned RSX capture predicate changed')
    text=text.replace(old,'''int eligible = s_dbg_last_draws > 0;
            if (getenv("RSX_CAP_OFFSCREEN")) {
                eligible = 0;
                for (u32 d=0;d<s_dbg_last_draws && d<MAX_DRAWS;d++)
                    if (!s_d3d.draws[d].is_clear && s_d3d.draws[d].rt_off) { eligible=1;break; }
            }
            if (s_d3d.frame_count >= target && eligible) {''')
    # Preserve the linear B8 video planes at the same boundary as GPU readback.
    # This distinguishes stale decoder input from accumulation in the renderer.
    replace('''            } else if (dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) {''', '''            } else if (dxgi == DXGI_FORMAT_R8_UNORM) {
                rv=gv=bv=srow[x]/255.0f;
            } else if (dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) {''')
    replace('''    u32 bpp = (dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8 :''',
            '''    u32 bpp = (dxgi == DXGI_FORMAT_R8_UNORM) ? 1 :
              (dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8 :''')
    replace('''    printf("[RSXCAP] frame''', r'''    for(unsigned i=0;i<VP_TEX_SLOTS;i++) {
        const VPTexSlot* t=&s_d3d.vp_tex[i];
        if(!t->used || !t->res || t->fmt!=0xA1) continue;
        snprintf(path,sizeof(path),"%s/gpu_%08X_b8.bmp",dir,t->key);
        cap_readback_write(t->res,t->w,t->h,DXGI_FORMAT_R8_UNORM,
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,fi,path);
    }
    printf("[RSXCAP] frame''')
    replace('''        /* Per-draw VP constant banks for the first few offscreen-RT geometry''',r'''        for (u32 d=0;d<ndraws && d<MAX_DRAWS;d++) {
            const D3D12DrawRecord* r=&s_d3d.draws[d];
            if(r->is_clear) continue;
            for(unsigned u=0;u<3;u++) {
                if(!r->tex[u].set || r->tex[u].fmt!=0xA1) continue;
                u64 bytes=(u64)r->tex[u].w*r->tex[u].h;
                if(!bytes || bytes>0x100000000ULL-r->tex[u].off) continue;
                snprintf(path,sizeof(path),"%s/op%03u_t%u_b8.bin",dir,d,u);
                FILE* f=fopen(path,"wb");
                if(f) { fwrite(vm_base+r->tex[u].off,1,(size_t)bytes,f);fclose(f); }
            }
        }
        /* Per-draw VP constant banks for the first few offscreen-RT geometry''')
    # Fixture executes the same constant-upload function used for every draw.
    anchor='/* Which offscreen surface (if any) does the current RSX state render to?'
    if text.count(anchor)!=1: raise ValueError('Pinned VP fixture anchor changed')
    fixture=r'''
static void port_fp_word(u8* p,u32 word)
{
    u32 swapped=(word<<16)|(word>>16);
    p[0]=(u8)(swapped>>24);p[1]=(u8)(swapped>>16);p[2]=(u8)(swapped>>8);p[3]=(u8)swapped;
}
''' + (Path(__file__).resolve().parents[1]/'port/checks/fp_registers.inc').read_text(encoding='utf-8') + r'''
int port_check_fragment_constants(void)
{
    u8 prog[32]={0};
    port_fp_word(prog,(1u<<24)|(15u<<9)|1u); /* MOV CONST to r0, END */
    port_fp_word(prog+4,2u|(1u<<11)|(2u<<13)|(3u<<15)|(7u<<18)|(1u<<23)|(2u<<25)|(3u<<27));
    char* first=(char*)calloc(1,RSX_FP_HLSL_BUFFER_SIZE);
    char* second=(char*)calloc(1,RSX_FP_HLSL_BUFFER_SIZE);
    if(!first || !second) { free(first);free(second);return 2; }
    port_fp_word(prog+16,0x40000000u); /* 2.0 */
    int n1=port_decompile_guest_fp(prog,sizeof(prog),1,0,first,RSX_FP_HLSL_BUFFER_SIZE);
    float k1[4]={0},k2[4]={0};rsx_fp_extract_consts(prog,sizeof(prog),k1,1);
    u32 hash=rsx_fp_code_hash(prog,sizeof(prog));
    port_fp_word(prog+16,0x41100000u); /* 9.0, same instructions */
    int n2=port_decompile_guest_fp(prog,sizeof(prog),1,0,second,RSX_FP_HLSL_BUFFER_SIZE);
    rsx_fp_extract_consts(prog,sizeof(prog),k2,1);
    int stable=n1>0 && n2>0 && !strcmp(first,second) && hash==rsx_fp_code_hash(prog,sizeof(prog));
    int buffer=strstr(first,"fp_constants[0]") && strstr(first,"float4 rsx_texscale[4];") && strstr(first,"float4 fp_constants[512];");
    int values=k1[0]==2.0f && k2[0]==9.0f;
    port_decompile_guest_fp(prog,sizeof(prog),0,0,second,RSX_FP_HLSL_BUFFER_SIZE);
    int exports=strstr(first,"float4 _o = r[0];") && strstr(second,"float4 _o = h[0];");
    u8 large[151*32];
    float uploaded[PORT_FP_CONSTANT_CAPACITY*4];
    int big=1;
    const unsigned banks[]={72,151};
    for(unsigned b=0;b<2;b++) {
        unsigned slots=banks[b];memset(large,0,sizeof(large));
        for(unsigned i=0;i<slots;i++) {
            memcpy(large+i*32,prog,16);
            port_fp_word(large+i*32,(1u<<24)|(15u<<9)|(i+1==slots?1u:0u));
            float value=(float)(i+1);u32 bits;memcpy(&bits,&value,4);port_fp_word(large+i*32+16,bits);
        }
        int collected=port_collect_guest_fp(large,slots*32,uploaded);
        char needle[64];snprintf(needle,sizeof(needle),"fp_constants[%u]",slots-1);
        int bank=collected==(int)slots && uploaded[(slots-1)*4]==(float)slots &&
            port_decompile_guest_fp(large,slots*32,1,0,second,RSX_FP_HLSL_BUFFER_SIZE)>0 && strstr(second,needle);
        if(!bank) big=0;
        fprintf(stderr,"[compat-check] fragment bank bytes=%u collected=%d last=%g stride=%u %s\n",slots*32,collected,uploaded[(slots-1)*4],VP_FPCB_STRIDE,bank?"PASS":"FAIL");
    }
    int ok=port_check_fp_registers() && stable && buffer && values && exports && big;
    fprintf(stderr,"[compat-check] fragment constants source-stable=%d buffered=%d values=%d exports=%d %s\n",stable,buffer,values,exports,ok?"PASS":"FAIL");
    free(first);free(second);return ok?0:1;
}

int port_check_vertex_cache(void)
{
    if(s_d3d.vp_vs || s_d3d.vp_vs_n || s_d3d.draw_count) return 2;
    int ok=1;
    for(unsigned n=0;n<VP_VS_CACHE*2+3;n++) {
        int slot=vp_reserve_vs_slot();s_d3d.vp_vs[slot].hash=100+n;
        D3D12DrawRecord* dr=&s_d3d.draws[s_d3d.draw_count++];
        memset(dr,0,sizeof(*dr));dr->is_vp=1;dr->vs_idx=slot;dr->vs_hash=100+n;
        for(u32 d=0;d<s_d3d.draw_count;d++) {
            const D3D12DrawRecord* pending=&s_d3d.draws[d];
            if(s_d3d.vp_vs[pending->vs_idx].hash!=pending->vs_hash) ok=0;
        }
    }
    int capacity=s_d3d.vp_vs_capacity;
    /* Retirement must not throw away bytecode needed again next frame. Fill
     * the allocation, then introduce another program with no draws pinned. */
    s_d3d.draw_count=0;
    while(s_d3d.vp_vs_n<capacity) {
        int slot=vp_reserve_vs_slot();s_d3d.vp_vs[slot].hash=100+slot;
    }
    int slot=vp_reserve_vs_slot();
    int retained=slot==capacity && s_d3d.vp_vs_capacity>capacity;
    for(int i=0;i<capacity;i++) if(s_d3d.vp_vs[i].hash!=100u+(unsigned)i) retained=0;
    ok=ok && retained;
    fprintf(stderr,"[compat-check] vertex cache pending bindings=35 stable=%d retired-programs-retained=%d %s\n",ok,retained,ok?"PASS":"FAIL");
    port_release_vs_cache();
    memset(s_d3d.draws,0,sizeof(s_d3d.draws));s_d3d.draw_count=0;
    return ok?0:1;
}

int port_check_depth_state(void)
{
    rsx_state st;memset(&st,0,sizeof(st));
    unsigned cases=0;int ok=1;
    for (unsigned enable=0;enable<2;enable++)
    for (unsigned write=0;write<2;write++)
    for (unsigned func=0;func<8;func++) {
        st.depth_test_enable=enable;st.depth_mask=write;st.depth_func=0x200+func;
        D3D12DrawRecord dr;memset(&dr,0,sizeof(dr));dr.depth_key=rsx_depth_key(&st);
        /* A later state change must not affect this recorded draw. */
        st.depth_test_enable=!enable;st.depth_mask=!write;st.depth_func=0x207-func;
        D3D12_DEPTH_STENCIL_DESC desc;memset(&desc,0,sizeof(desc));
        guest_depth_state(&desc,dr.depth_key);
        if(desc.DepthEnable!=enable || (unsigned)desc.DepthWriteMask!=write ||
           (unsigned)desc.DepthFunc!=func+1 || dr.depth_key!=enable+2*write+4*func) ok=0;
        cases++;
    }
    fprintf(stderr,"[compat-check] per-draw depth state %u combinations %s\n",cases,ok?"PASS":"FAIL");
    return ok?0:1;
}

int port_check_vertex_constants(void)
{
    rsx_state* st=(rsx_state*)calloc(1,sizeof(*st));
    unsigned char* cb=(unsigned char*)calloc(3,VP_CB_STRIDE);
    if(!st || !cb) { free(st);free(cb);return 2; }
    const rsx_state* saved_state=s_d3d.current_rsx_state;
    void* saved_cb=s_d3d.vp_cb_mapped;
    void* saved_fp=s_d3d.vp_fpcb_mapped;
    int saved_uses=s_d3d.vp_uses_c03;
    u32 saved_parity=s_d3d.vp_parity;
    s_d3d.current_rsx_state=st;s_d3d.vp_cb_mapped=cb;
    s_d3d.vp_fpcb_mapped=NULL;s_d3d.vp_parity=0;s_d3d.vp_uses_c03=1;
    st->viewport_scale[2]=0.5f;st->viewport_offset[2]=0.25f;
    int ok=1;
    const float first[]={-0.831469f,0.0f,16.0f};
    const u32 masks[]={1u<<12,(1u<<13)|0x20u,0};
    for(unsigned n=0;n<3;n++) {
        float* constants=(float*)st->vertex_constants;
        for(unsigned k=0;k<RSX_MAX_VERTEX_CONSTANTS*4;k++) constants[k]=(float)(k%17)-8.0f;
        constants[0]=first[n];
        rsx_process_method(st,NV4097_SET_VERTEX_ATTRIB_OUTPUT_MASK,masks[n]);
        vp_record_cb(n,-1,NULL);
        unsigned char* slot=cb+n*VP_CB_STRIDE;
        float* viewport=(float*)(slot+RSX_MAX_VERTEX_CONSTANTS*16);
        int same=!memcmp(slot,st->vertex_constants,RSX_MAX_VERTEX_CONSTANTS*16);
        int depth=viewport[2]==0.5f && viewport[6]==0.25f;
        fprintf(stderr,"[compat-check] VP constants c00=%g exact=%d depth=%d %s\n",first[n],same,depth,same&&depth?"PASS":"FAIL");
        if(!same || !depth) ok=0;
    }
    for(unsigned n=0;n<3;n++) {
        u32 mask;
        memcpy(&mask,cb+n*VP_CB_STRIDE+(RSX_MAX_VERTEX_CONSTANTS+2)*16,sizeof(mask));
        if(mask!=masks[n]) ok=0;
        fprintf(stderr,"[compat-check] VP draw=%u output mask=%08X expected=%08X\n",n,mask,masks[n]);
    }
    s_d3d.current_rsx_state=saved_state;s_d3d.vp_cb_mapped=saved_cb;
    s_d3d.vp_fpcb_mapped=saved_fp;s_d3d.vp_parity=saved_parity;s_d3d.vp_uses_c03=saved_uses;
    free(st);free(cb);return ok?0:1;
}

'''
    text=text.replace(anchor,fixture+anchor)
    # Registered guest display buffers are distinct render targets.  Mapping
    # every registered offset to raw 0 sent all flip ids into one swapchain;
    # keep each surface in the existing off-RT pool and composite only the
    # buffer selected by the completed flip.
    marker='/* Which offscreen surface (if any) does the current RSX state render to?'
    display_helper=r'''static int port_current_rt_is_display(void)
{
    extern int cellGcmOffsetIsDisplay(u32 offset);
    const rsx_state* st=s_d3d.current_rsx_state;
    if(!st) return 0;
    const unsigned sel=st->color_target==2?1:0;
    return port_color_dma[sel]==0xFEED0000u &&
           cellGcmOffsetIsDisplay(st->surface_color_offset[sel]);
}

static int off_rt_find(u32 address);
static u32 port_color_address(u32 dma,u32 offset);
static int port_current_display_ready(void)
{
    const u32 id = cellGcmGetCurrentDisplayBufferId();
    const CellGcmDisplayInfo* display = cellGcmGetDisplayInfo(id);
    if (!display || !display->pitch) return 0;
    return off_rt_find(port_color_address(0xFEED0000u,display->offset)) >= 0;
}

'''
    if text.count(marker)!=1: raise ValueError('Display RT marker changed')
    text=text.replace(marker,display_helper+marker)
    replace('''    u32 want = s_composite_src;
    s_composite_src = 0;''', '''    u32 want = s_composite_src;
    int have_want = want != 0;
    s_composite_src = 0;
    if (!want && s_present_this_frame) {
        const u32 id = cellGcmGetCurrentDisplayBufferId();
        const CellGcmDisplayInfo* display = cellGcmGetDisplayInfo(id);
        if (display && display->pitch) { want = display->offset; have_want = 1; }
    }''')
    replace('    if (!want) return;', '    if (!have_want) return;')
    replace('vm_base + off, 4096','vm_base + off, PORT_FP_PROGRAM_BYTES',3)
    replace('port_collect_guest_fp(vm_base + foff, 4096,',
            'port_collect_guest_fp(vm_base + foff, PORT_FP_PROGRAM_BYTES,')
    replace('    const u32 key_off = off;         /* lookup key: the offset as bound */',r'''    const char* tex_capdir=getenv("RSX_CAP_DIR");
    if(tex_capdir && w>=16 && h>=16) {
        static u32 seen[64];static unsigned seen_n;
        int known=0;for(unsigned i=0;i<seen_n;i++) if(seen[i]==off) known=1;
        if(!known && seen_n<64) {
            seen[seen_n++]=off;
            u32 size=dxt?blkrow*blkrows:w*h*bpp;
            char path[512];CreateDirectoryA(tex_capdir,NULL);
            snprintf(path,sizeof(path),"%s/tex_%08X_%ux%u_%02X.bin",tex_capdir,off,w,h,fmt);
            FILE* f=fopen(path,"wb");if(f) { fwrite(vm_base+off,1,size,f);fclose(f); }
            fprintf(stderr,"[TEXCAP] off=%08X %ux%u fmt=%02X bytes=%u\n",off,w,h,fmt,size);
        }
    }
    const u32 key_off = off;         /* lookup key: the offset as bound */''')
    replace('static void read_vp_vertex(const rsx_state* state, u32 vi, VPSlot* out16)',
            prepare_vertex_fetch(sdk)+'\nstatic void read_vp_vertex(const rsx_state* state, u32 vi, VPSlot* out16)')
    replace('rsx_fetch_attrib(state, i, vi, out16[i].v);',
            'port_fetch_attrib(state, i, vi, out16[i].v);')
    replace('/* Indexed variants of the VP-path uploads. */',
            '#include "renderer_indexed_vertices.inc"\n#include "checks/indexed_vertices.inc"')
    replace('''      for (u32 k = 0; k < count; k++)
          read_vp_vertex(state, read_guest_index(state, first + k), &out[k*16]);
      if (perf_on()) { s_perf_vtx += perf_now() - _tv; s_perf_nverts += count; } }''',
            '''      u32 reused = port_expand_indexed_vertices(state, first, count, out);
      if (perf_on()) {
          double elapsed = perf_now() - _tv;
          s_perf_vtx += elapsed;
          if ((state->index_array_dma & 0xf) == 0) {
              s_perf_local_indices += count;
              s_perf_local_vertex_seconds += elapsed;
          } else {
              s_perf_main_vertex_seconds += elapsed;
          }
          s_perf_nverts += count;
          s_perf_indexed += count;
          s_perf_vertex_reuses += reused;
      }
    }''')
    replace('static u64    s_perf_nverts = 0;',
            '''static u64 s_perf_indexed, s_perf_vertex_reuses, s_perf_local_indices;
static double s_perf_local_vertex_seconds, s_perf_main_vertex_seconds;
static u64 s_perf_nverts = 0;''')
    replace('            s_perf_ntex = 0; s_perf_texbytes = 0; s_perf_nverts = 0;',
            '''            fprintf(stderr, "[VP-indexed] count=%llu reused=%llu local=%llu local_s=%.6f main_s=%.6f\\n",
                    (unsigned long long)s_perf_indexed, (unsigned long long)s_perf_vertex_reuses,
                    (unsigned long long)s_perf_local_indices, s_perf_local_vertex_seconds, s_perf_main_vertex_seconds);
            s_perf_indexed = 0;
            s_perf_vertex_reuses = 0;
            s_perf_local_indices = 0;
            s_perf_local_vertex_seconds = s_perf_main_vertex_seconds = 0.0;
            s_perf_ntex = 0; s_perf_texbytes = 0; s_perf_nverts = 0;''')
    # These are launch-time diagnostic options. File triggers remain dynamic;
    # the renderer thread snapshots environment values on their first use.
    replace('getenv("RSX_CAP_DIR")','port_renderer_capture_dir()',5)
    replace('if (!getenv("VP_ATTRS")) return;',
            'if (!port_renderer_vertex_attrs()) return;')
    options=r'''
typedef struct PortRendererOption {
    const char* value;
    int initialized;
} PortRendererOption;
static const char* port_renderer_option(PortRendererOption* option,const char* name,
                                       char* (*lookup)(const char*))
{
    if(!option->initialized) {
        option->value=lookup(name);
        option->initialized=1;
    }
    return option->value;
}
static const char* port_renderer_capture_dir(void)
{
    static PortRendererOption option;
    return port_renderer_option(&option,"RSX_CAP_DIR",getenv);
}
static const char* port_renderer_vertex_attrs(void)
{
    static PortRendererOption option;
    return port_renderer_option(&option,"VP_ATTRS",getenv);
}
static unsigned port_option_test_calls;
static char* port_option_test_value;
static char* port_option_test_lookup(const char* name)
{
    (void)name;port_option_test_calls++;return port_option_test_value;
}
int port_check_renderer_options(void)
{
    PortRendererOption off={0},on={0};
    char enabled[]="capture-directory",changed[]="changed";
    port_option_test_calls=0;port_option_test_value=NULL;
    int absent=1,present=1,snapshot=1;
    for(unsigned i=0;i<1000;i++)
        if(port_renderer_option(&off,"RSX_CAP_DIR",port_option_test_lookup)) absent=0;
    absent=absent && port_option_test_calls==1;
    port_option_test_value=enabled;port_option_test_calls=0;
    for(unsigned i=0;i<1000;i++)
        if(port_renderer_option(&on,"VP_ATTRS",port_option_test_lookup)!=enabled) present=0;
    present=present && port_option_test_calls==1;
    port_option_test_value=changed;
    if(port_renderer_option(&off,"RSX_CAP_DIR",port_option_test_lookup)!=NULL ||
       port_renderer_option(&on,"VP_ATTRS",port_option_test_lookup)!=enabled ||
       port_option_test_calls!=1) snapshot=0;
    int ok=absent&&present&&snapshot;
    fprintf(stderr,"[compat-check] renderer options: absent-once=%d enabled-once=%d snapshot=%d %s\n",
            absent,present,snapshot,ok?"PASS":"FAIL");
    return ok?0:1;
}

'''
    replace('static int perf_on(void)',options+'static int perf_on(void)')
    replace('#include <windows.h>', '#include <windows.h>\n#include "runtime/overlay_window.h"\n#include "runtime/window_bounds.h"')
    replace('static LRESULT CALLBACK d3d12_wndproc(', '''HWND port_rsx_window(void)
{
    return s_d3d.hwnd;
}

static LRESULT CALLBACK d3d12_wndproc(''')
    replace('    case WM_KEYDOWN:', '''    case WM_KEYDOWN:
        if (wp == VK_F3 && !(lp & (1L << 30))) port_overlay_toggle(hwnd);''')
    replace('    RECT wr = {0, 0, (LONG)width, (LONG)height};\n    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);',
            '    RECT wr = port_video_window_bounds(width, height);')
    text=prepare_texture_units(text)
    text=prepare_texture_cache(text)
    text=prepare_frame_boundaries(text)
    text=prepare_pipeline_storage(text)
    text=prepare_depth_surfaces(text)
    text=prepare_feedback_surfaces(text)
    text=prepare_texture_prepass(text)
    text=prepare_scissor(text)
    text=prepare_pix_capture(text)
    text=prepare_samplers(text)
    text=prepare_mip_uploads(text)
    text=prepare_stencil(text)
    text=prepare_rt_lifetime(text)
    text=prepare_clear(text)
    text=prepare_color_surfaces(text)
    replace('if (_bs && st->color_target < 0x13 &&',
            'if (_bs && !cellGcmOffsetIsDisplay(raw) && st->color_target < 0x13 &&')
    text, _display_rt_assignments = re.subn(
        r'(?m)^(\s*)dr->rt_off = current_rt_off\(&dr->rt_w, &dr->rt_h, dr->rt_mrt\);$',
        r'\1dr->rt_off = current_rt_off(&dr->rt_w, &dr->rt_h, dr->rt_mrt);\n\1dr->rt_display = port_current_rt_is_display();',
        text)
    if _display_rt_assignments != 3:
        raise ValueError('Pinned display RT assignments changed')
    text=prepare_rt_layouts(text)
    replace('    int   is_clear;', '    u64   zpass_epoch;\n    int   is_clear;')
    zpass=(Path(__file__).resolve().parents[1]/'port/renderer_zpass.inc').read_text(encoding='utf-8')
    replace('#include <d3dcompiler.h>', '#include <d3dcompiler.h>\n#include "renderer_shader_work.inc"')
    replace('            port_emit_texture_perf_window();',
            '            port_emit_texture_perf_window();\n            port_zpass_emit_perf();\n'
            '            port_emit_shader_work();\n            port_update_perf_comparisons();')
    replace('static void port_rt_storage_release(void)\n{',
            '#include "renderer_perf_comparison.inc"\n' + zpass + '\nstatic void port_rt_storage_release(void)\n{')
    for record, count in (('dr->', 3), ('s_d3d.draws[s_d3d.draw_count].', 2)):
        pattern=rf'(?m)^([ ]*)({re.escape(record)}is_clear[ ]*= 0;)'
        text, actual=re.subn(pattern, lambda match:
            f'{match[1]}{record}zpass_epoch = port_zpass_draw_epoch();\n{match[1]}{match[2]}', text)
        if actual!=count:
            raise ValueError('Pinned ZPASS draw snapshot changed: '+record)
    replace('pv->fp_addr == fpnow', 'pv->zpass_epoch == port_zpass_draw_epoch() && pv->fp_addr == fpnow', 2)
    replace('''            s_d3d.cmd_list->lpVtbl->DrawInstanced(
                s_d3d.cmd_list, dr->vertex_count, 1, start_vert, 0);''',
            '            port_zpass_draw(dr,start_vert);')
    replace('''                s_d3d.cmd_list->lpVtbl->DrawInstanced(s_d3d.cmd_list,
                    dr->vertex_count, 1, dr->vb_byte_offset / 256, 0);''',
            '                port_zpass_draw(dr,dr->vb_byte_offset / 256);')
    replace('    wait_for_gpu();\n    port_release_retired_rts();',
            '    wait_for_gpu();\n    port_zpass_collect();\n    port_release_retired_rts();')
    replace('    s_d3d.cmd_list->lpVtbl->Close(s_d3d.cmd_list);\n    ID3D12CommandList* cmd_lists[]',
            '    port_zpass_resolve();\n    s_d3d.cmd_list->lpVtbl->Close(s_d3d.cmd_list);\n    ID3D12CommandList* cmd_lists[]')
    replace('    port_rt_storage_release();\n    /* Release D3D12 resources */',
            '    port_zpass_release();\n    port_rt_storage_release();\n    /* Release D3D12 resources */')
    depth_alias=(Path(__file__).resolve().parents[1]/'port/renderer_depth_alias.inc').read_text(encoding='utf-8')
    replace('static void port_resolve_texture_unit(D3D12DrawRecord* dr,u32 _d,int _u)',
            depth_alias+'\nstatic void port_resolve_texture_unit(D3D12DrawRecord* dr,u32 _d,int _u)')
    replace('            dr->tex_rt[_u] = -1;dr->tex_resource[_u]=NULL;',
            '''            dr->tex_rt[_u] = -1;dr->tex_resource[_u]=NULL;
            if(dr->tex[_u].set) {
                ID3D12Resource* depth_alias=port_depth_texture_alias(dr,_d,(unsigned)_u);
                if(depth_alias) {
                    dr->tex_resource[_u]=depth_alias;
                    srv_write(wslot,depth_alias,DXGI_FORMAT_R8G8B8A8_UNORM,
                        rsx_remap_to_d3d(dr->tex[_u].ctrl1,0x85));
                    return;
                }
            }''')
    replace('                    if(dsv_handle.ptr) port_clear_depth_view(dr,dsv_handle);',
            '''                    if(dsv_handle.ptr) {
                        port_clear_depth_view(dr,dsv_handle);
                        port_depth_note_write(dr);
                    }''')
    replace('                port_zpass_draw(dr,dr->vb_byte_offset / 256);',
            '''                port_zpass_draw(dr,dr->vb_byte_offset / 256);
                port_depth_note_write(dr);''')
    # Record inline constants and bytecode from one version of guest memory.
    replace('    u32 cb_slot;', '    u32 cb_slot;\n    size_t fp_offset;\n    u32 fp_size;')
    fp_snapshot=(Path(__file__).resolve().parents[1]/'port/renderer_fp_snapshot.inc').read_text(encoding='utf-8')
    replace('static u32 port_fp_address_key(',fp_snapshot+'\nstatic u32 port_fp_address_key(')
    replace('    int ok=port_check_fp_registers() && stable && buffer && values && exports && big;',
            '    int ok=port_check_fp_snapshot() && port_check_fp_registers() && stable && buffer && values && exports && big;')
    replace('u32 rtfmt;              /* DXGI format of the colour targets (PSO key) */',
            'u32 rtfmt;              /* Packed DXGI format per bound colour target */')
    replace('vp_record_cb(s_d3d.draw_count, dr->vs_idx, dr);',
            'port_snapshot_fp(dr);\n                vp_record_cb(s_d3d.draw_count, dr->vs_idx, dr);',3)
    replace('    s_d3d.draw_count = 0;\n    s_d3d.vp_parity',
            '    port_fp_snapshot_used=0;\n    s_d3d.draw_count = 0;\n    s_d3d.vp_parity')
    replace('    port_zpass_release();\n    port_rt_storage_release();',
            '    port_zpass_release();\n    port_release_fp_snapshots();\n    port_rt_storage_release();')
    start=text.index('        if (dr && dr->fp_addr) {',text.index('static void vp_record_cb('))
    end=text.index('            /* FPK_DBG=',start)
    text=text[:start]+'''        if (dr && dr->fp_addr) {
            extern u8* vm_base;
            extern u32 cellGcmResolveLocated(int,u32);
            const u8* fp=port_draw_fp(dr);
            if(fp)port_collect_guest_fp(fp,dr->fp_size,&ts[20]);
            else memset(&ts[20],0,PORT_FP_CONSTANT_CAPACITY*16);
'''+text[end:]
    start=text.index('static ID3D12PipelineState* vp_get_fp_pso(')
    end=text.index('\n}\n',start)
    fp=text[start:end]
    fp=fp.replace('int vs_idx, u32 fp_addr, u32 blend, int nrt,','const D3D12DrawRecord* dr, int vs_idx, u32 fp_addr, u32 blend, int nrt,',1)
    fp=fp.replace('DXGI_FORMAT rtfmt, int exp32','u32 rtfmt, int exp32',1)
    fp=fp.replace('    if (rtfmt == 0) rtfmt = DXGI_FORMAT_R8G8B8A8_UNORM;\n','')
    fp=fp.replace('    extern uint8_t* vm_base;\n    extern u32 cellGcmResolveOffset(u32);\n    if (!fp_addr || !vm_base) return NULL;',
                  '    const u8* code=port_draw_fp(dr);\n    if(!code)return NULL;')
    fp=fp.replace('    if (off == 0xFFFFFFFFu) return NULL;\n','')
    fp=fp.replace('vm_base + off, PORT_FP_PROGRAM_BYTES','code, dr->fp_size')
    fp=fp.replace('const u8* up = vm_base + off;', 'const u8* up = code;')
    fp=fp.replace('const u8* uc = vm_base + off;', 'const u8* uc = code;')
    fp=fp.replace('_b < 32;', '_b < (int)dr->fp_size && _b < 32;')
    fp=fp.replace('pd.RTVFormats[_r] = rtfmt;', 'pd.RTVFormats[_r] = (DXGI_FORMAT)((rtfmt >> (_r*8))&255u);')
    if 'vm_base' in fp or fp.count('code, dr->fp_size')!=3 or 'pd.RTVFormats[_r] = rtfmt;' in fp:
        raise ValueError('Pinned FP replay sources changed')
    text=text[:start]+fp+text[end:]
    replace('vp_get_fp_pso(dr->vs_idx, dr->fp_addr, dr->blend_key,',
            'vp_get_fp_pso(dr, dr->vs_idx, dr->fp_addr, dr->blend_key,',2)
    replace('static int off_rt_get(','''static u32 port_pso_rtv_formats(const DXGI_FORMAT formats[4],int count)
{
    u32 packed=0;
    for(int i=0;i<count;i++) {
        if((unsigned)formats[i]>255 || formats[i]==DXGI_FORMAT_UNKNOWN)abort();
        packed|=(u32)formats[i]<<(8*i);
    }
    return packed;
}

static int off_rt_get(''')
    start=text.index('        if (dr->fp_addr) texture_pso=vp_get_fp_pso(')
    end=text.index('        if (perf_on()) s_perf_pso',start)
    text=text[:start]+'''        if(dr->fp_addr) {
            int count=dr_num_rts(dr);
            DXGI_FORMAT format=rsx_surface_dxgi(dr->rt_fmt);
            DXGI_FORMAT formats[4]={dr->rt_off?format:DXGI_FORMAT_R8G8B8A8_UNORM,format,format,format};
            texture_pso=vp_get_fp_pso(dr,dr->vs_idx,dr->fp_addr,dr->blend_key,count,
                port_pso_rtv_formats(formats,count),dr->fp_exp32,dr->cmask,dr->cull,
                dr_cube_mask(dr),dr->depth_key,&dr->stencil_key);
        }
'''+text[end:]
    text=prepare_pipeline_prewarm(text)
    start=text.index('                /* Per-draw pipeline: prefer the guest')
    end=text.index('                s_d3d.cmd_list->lpVtbl->OMSetStencilRef',start)
    text=text[:start]+'''                /* Match the actual OM descriptor list, including mixed formats. */
                DXGI_FORMAT formats[4]={cur_rt>=0?(DXGI_FORMAT)s_d3d.off_rt[cur_rt].dxgi:DXGI_FORMAT_R8G8B8A8_UNORM};
                int count=1;
                for(int i=0;i<3 && cur_m[i]>=0;i++)
                    formats[count++]=(DXGI_FORMAT)s_d3d.off_rt[cur_m[i]].dxgi;
                u32 packed=port_pso_rtv_formats(formats,count);
                ID3D12PipelineState* dpso=dr->fp_addr?vp_get_fp_pso(dr,dr->vs_idx,dr->fp_addr,dr->blend_key,
                    count,packed,dr->fp_exp32,dr->cmask,dr->cull,dr_cube_mask(dr),dr->depth_key,&dr->stencil_key):NULL;
                if(!dpso && (count!=1 || formats[0]!=DXGI_FORMAT_R8G8B8A8_UNORM ||
                            (dr->depth_required && dr->depth_surface.format!=2) || dr->stencil_key.enabled)) {
                    fprintf(stderr,"[pso-blocker] frame=%llu draw=%u fp=%08X bytes=%u vs=%08X formats=%08X count=%d depth=%u\\n",
                        (unsigned long long)s_d3d.frame_count,d,dr->fp_addr,dr->fp_size,dr->vs_hash,packed,count,
                        dr->depth_required?dr->depth_surface.format:0);
                    abort();
                }
                s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list,dpso?dpso:vpso);
'''+text[end:]
    # Warning budgets must never hide a later D3D12 validation error.
    replace('for (UINT64 mi = 0; mi < n && _printed < 80; mi++) {',
            'for (UINT64 mi = 0; mi < n; mi++) {')
    replace('if (m && SUCCEEDED(iq->lpVtbl->GetMessage(iq, mi, m, &len))) {',
            'if (m && SUCCEEDED(iq->lpVtbl->GetMessage(iq, mi, m, &len)) &&\n'
            '                    (m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR || _printed<80)) {')
    text = '#include "cellGcmSys_compat.h"\n' + text
    text=prepare_renderer_options(text)
    text=prepare_queue_fence(text)
    shutdown = '    /* Release D3D12 resources */'
    replace(shutdown, '''    if (s_screen_copy) {
        s_screen_copy->lpVtbl->Release(s_screen_copy);
        s_screen_copy = NULL;
    }
''' + shutdown)
    text=prepare_texture_gamma.renderer(text)
    text=prepare_index_upload(text)
    text='#include "runtime/fifo_profile.h"\n'+text
    replace('static void render_frame(void)\n{', '''static void render_frame_commands(void);
static void render_frame(void)
{
    PortFifoPhase previous = port_fifo_enter(PORT_FIFO_RENDER);
    render_frame_commands();
    port_fifo_leave(previous);
}

static void render_frame_commands(void)
{''')
    call = '                    port_prepare_texture_slots(dr,d,dr->texture_samples,port_resolve_texture_unit,port_null_texture_unit);'
    replace(call, '                    PortFifoPhase texture_phase = port_fifo_enter(PORT_FIFO_TEXTURES);\n'
            + call + '\n                    port_fifo_leave(texture_phase);')
    text=resolve_local_includes(text, source, sdk)
    target=output/'rsx_d3d12_backend_compat.c'
    if not target.exists() or target.read_text(encoding='utf-8')!=text:
        target.write_text(text,encoding='utf-8')
