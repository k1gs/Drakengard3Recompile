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
