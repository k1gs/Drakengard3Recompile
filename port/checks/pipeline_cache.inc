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
