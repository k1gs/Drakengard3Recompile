static u32 port_fp_address_key(u32 address)
{
    static int addressed=-1;
    if(addressed<0) addressed=getenv("FP_ONE") || getenv("FP_KILL") ||
        getenv("FP_SHOW") || getenv("FP_IDCOLOR") || getenv("FP_TEX_FP");
    return addressed ? address : 0;
}

#define PORT_PSO_HASH_BUCKETS 4096u
static int s_port_pso_buckets[PORT_PSO_HASH_BUCKETS];
static int* s_port_pso_next;
static int s_port_pso_next_cap;
static int s_port_pso_indexed;
static int s_port_pso_hash_ready;

static void port_pso_hash_reset(void)
{
    for(unsigned i=0;i<PORT_PSO_HASH_BUCKETS;i++) s_port_pso_buckets[i]=-1;
    s_port_pso_indexed=0;
    s_port_pso_hash_ready=1;
}

static void port_pso_hash_release(void)
{
    free(s_port_pso_next);
    s_port_pso_next=NULL;
    s_port_pso_next_cap=0;
    s_port_pso_indexed=0;
    s_port_pso_hash_ready=0;
}

static u32 port_pso_key_hash(const VPFPEntry* k)
{
    const u32 fields[12]={
        k->fp_addr, k->vs_hash, (u32)k->gen, k->blend, (u32)k->nrt, k->rtfmt,
        (u32)k->exp32, k->ucode_hash, k->cmask, k->cull, k->cube_mask, k->depth_key
    };
    u32 hash=2166136261u;
    for(unsigned i=0;i<12;i++) { hash^=fields[i]; hash*=16777619u; }
    return hash^(hash>>16);
}

static void port_pso_hash_index_pending(void)
{
    if(!s_port_pso_hash_ready || s_port_pso_indexed>s_d3d.vp_fp_n || !s_d3d.vp_fp_n)
        port_pso_hash_reset();
    if(s_port_pso_indexed>=s_d3d.vp_fp_n) return;
    if(s_d3d.vp_fp_n>s_port_pso_next_cap) {
        int cap=s_port_pso_next_cap?s_port_pso_next_cap:256;
        while(cap<s_d3d.vp_fp_n) cap*=2;
        int* grown=(int*)realloc(s_port_pso_next,(size_t)cap*sizeof(int));
        if(!grown) abort();
        s_port_pso_next=grown;
        s_port_pso_next_cap=cap;
    }
    for(int i=s_port_pso_indexed;i<s_d3d.vp_fp_n;i++) {
        const unsigned b=port_pso_key_hash(&s_d3d.vp_fp[i])&(PORT_PSO_HASH_BUCKETS-1u);
        s_port_pso_next[i]=s_port_pso_buckets[b];
        s_port_pso_buckets[b]=i;
    }
    s_port_pso_indexed=s_d3d.vp_fp_n;
}

static ID3D12PipelineState* port_find_fp_pso(const VPFPEntry* key)
{
    if(s_d3d.vp_fp_n<=0) return NULL;
    port_pso_hash_index_pending();
    const unsigned b=port_pso_key_hash(key)&(PORT_PSO_HASH_BUCKETS-1u);
    for(int i=s_port_pso_buckets[b];i>=0;i=s_port_pso_next[i]) {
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
