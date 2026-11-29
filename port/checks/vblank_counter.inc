/* Polling must not advance guest time. No ticker or guest callback is started. */
int port_check_vblank_counter(void)
{
    u32 saved=s_vblank_count;
    long pending=(long)GCM_PENDING_TAKE();
    s_vblank_count=42;
    int stable=1;
    for(unsigned i=0;i<1024;i++) if(cellGcmGetVBlankCount()!=42) stable=0;
    cellGcmTickVBlank();
    int tick=cellGcmGetVBlankCount()==43 && cellGcmGetVBlankCount()==43;
    cellGcm_request_tick();
    int request=cellGcmGetVBlankCount()==44 && cellGcmGetVBlankCount()==44;
    s_vblank_count=0xFFFFFFFFu;cellGcmTickVBlank();
    int wrap=cellGcmGetVBlankCount()==0 && cellGcmGetVBlankCount()==0;
    s_vblank_count=saved;GCM_PENDING_TAKE();GCM_PENDING_SET(pending);
    int ok=stable && tick && request && wrap;
    fprintf(stderr,"[compat-check] vblank polling=%d tick=%d request=%d wrap=%d %s\n",
            stable,tick,request,wrap,ok?"PASS":"FAIL");
    return ok?0:1;
}
