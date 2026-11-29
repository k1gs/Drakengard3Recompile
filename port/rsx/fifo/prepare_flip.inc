s32 cellGcmSetPrepareFlip(void* ctx, u32 bufferId)
{
    uintptr_t address=(uintptr_t)ctx;
    if(!address || address>0xFFFFFFEFu || bufferId>=CELL_GCM_MAX_DISPLAY_BUFFER_NUM ||
       !s_display_buffer_set[bufferId]) return CELL_GCM_ERROR_INVALID_VALUE;
    u32 context=(u32)address;
    u32 current=vm_read32(context+8),end=vm_read32(context+4);
    if(current>end || end-current<8) {
        u32 callback=vm_read32(context+12);
        if(!callback) return CELL_GCM_ERROR_FAILURE;
        extern u64 ppu_guest_call(u32,u64,u64,u64,u64,u64,u64,u64,u64);
        s32 result=(s32)ppu_guest_call(callback,context,8,0,0,0,0,0,0);
        if(result) return result;
        current=vm_read32(context+8);end=vm_read32(context+4);
    }
    u32 io=gcm_ea2io(current);
    if(current>end || end-current<8 || io==0xFFFFFFFFu)
        return CELL_GCM_ERROR_FAILURE;
    /* libgcm queues head 1 here. SetFlipImmediate consumes the returned
     * queue index later, after the FIFO has finished this buffer. */
    s32 slot = port_prepare_display_slot(bufferId);
    if (slot < 0) return slot;
    vm_write32(current,0x0004E944u);
    vm_write32(current+4,bufferId);
    vm_write32(context+8,current+8);
    u32 active_default=s_gcm_ctx_out_ea ? vm_read32(s_gcm_ctx_out_ea) : s_gcm_context_ea;
    { static unsigned trace_count;
      if(getenv("GCM_CTXDBG") && trace_count++<16)
          fprintf(stderr,"[prepare-flip] ctx=%08X active=%08X queued=%08X put=%08X publish=%d\n",
                  context,active_default,io,vm_read32(GCM_CONTROL_GUEST_ADDR),context==active_default); }
    if(context==active_default) vm_write32(GCM_CONTROL_GUEST_ADDR,io+8);
    return slot;
}
