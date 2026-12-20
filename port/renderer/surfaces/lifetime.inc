/* An open command list owns neither its resources nor its upload buffers.
 * Retire replaced targets until the batch has been submitted and fenced. */
typedef struct {
    ID3D12Resource* resource;
    ID3D12Resource* upload;
    u64 ticket;
} PortRetiredRT;
static PortRetiredRT* port_retired_rts;
static unsigned port_retired_rt_count,port_retired_rt_capacity;

static void port_retire_resources(ID3D12Resource* resource,ID3D12Resource* upload)
{
    if(!resource && !upload) return;
    if(port_retired_rt_count==port_retired_rt_capacity) {
        unsigned capacity=port_retired_rt_capacity ? port_retired_rt_capacity*2 : 8;
        if(capacity<=port_retired_rt_capacity || (size_t)capacity>SIZE_MAX/sizeof(*port_retired_rts)) abort();
        PortRetiredRT* grown=(PortRetiredRT*)realloc(port_retired_rts,(size_t)capacity*sizeof(*grown));
        if(!grown) abort();
        port_retired_rts=grown;port_retired_rt_capacity=capacity;
    }
    port_retired_rts[port_retired_rt_count++]=(PortRetiredRT){resource,upload,0};
}

static void port_stamp_retired_rts(u64 ticket)
{
    if(!ticket) return;
    for(unsigned i=0;i<port_retired_rt_count;i++)
        if(!port_retired_rts[i].ticket) port_retired_rts[i].ticket=ticket;
}

/* Called only after the queue fence, never from the allocation prepass. */
static void port_release_retired_rts(void)
{
    if(!port_retired_rt_count) return;
    if(!s_d3d.fence) {
        fprintf(stderr,"[render-target] retirement before GPU completion\n");abort();
    }
    const u64 completed=s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence);
    if(completed==UINT64_MAX) {
        fprintf(stderr,"[render-target] retirement after device removal\n");abort();
    }
    const u64 fallback=s_d3d.fence_values[s_d3d.frame_index];
    unsigned keep=0;
    for(unsigned i=0;i<port_retired_rt_count;i++) {
        const u64 req=port_retired_rts[i].ticket ? port_retired_rts[i].ticket : fallback;
        if(completed<req) {
            if(!port_retired_rts[i].ticket) {
                fprintf(stderr,"[render-target] retirement before GPU completion\n");abort();
            }
            port_retired_rts[keep++]=port_retired_rts[i];
            continue;
        }
        if(port_retired_rts[i].resource) port_retired_rts[i].resource->lpVtbl->Release(port_retired_rts[i].resource);
        if(port_retired_rts[i].upload) port_retired_rts[i].upload->lpVtbl->Release(port_retired_rts[i].upload);
    }
    port_retired_rt_count=keep;
}

static void port_destroy_retired_rts(void)
{
    port_release_retired_rts();
    free(port_retired_rts);port_retired_rts=NULL;port_retired_rt_capacity=0;
}
