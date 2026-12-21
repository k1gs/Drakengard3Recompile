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
    if(count>0) memcpy(out,block.values,(size_t)count*16);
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
    /* Map D3D12 SV_Position.xy (scaled physical pixels) back to guest RSX WPOS
     * pixels using rsx_alphatest.w = 1 / render_scale (default 1.0 when unset). */
    {
        const char wpos_from[]="input.position";
        const char wpos_to[]="(float4(input.position.xy*(rsx_alphatest.w>0.0?rsx_alphatest.w:1.0),input.position.zw))";
        const size_t from_len=sizeof(wpos_from)-1, to_len=sizeof(wpos_to)-1;
        char* cur=out;
        while((cur=strstr(cur,wpos_from))!=NULL) {
            size_t len=strlen(out);
            if(len-from_len+to_len+1>size) return -1;
            memmove(cur+to_len,cur+from_len,strlen(cur+from_len)+1);
            memcpy(cur,wpos_to,to_len);
            cur+=to_len;
        }
    }
    return (int)strlen(out);
}
