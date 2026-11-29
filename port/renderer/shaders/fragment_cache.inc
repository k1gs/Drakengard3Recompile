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
