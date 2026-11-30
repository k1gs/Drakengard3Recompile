/* Focused production-helper GPU fixture.  The helper source is supplied by
 * the generated fragment translation unit; this test only checks its D3D12
 * resource/sampler contract and the depth FUNC reference operand order. */
int port_check_shadow_compare_gpu(void)
{
    extern const char *port_check_shadow_hlsl(void);
    if (s_d3d.device)
        return 2;
    ID3D12Device *device = NULL;
    IDXGIFactory4 *factory = NULL;
    IDXGIAdapter *warp = NULL;
    ID3D12CommandQueue *queue = NULL;
    ID3D12CommandAllocator *allocator = NULL;
    ID3D12GraphicsCommandList *list = NULL;
    ID3D12Fence *fence = NULL;
    ID3D12Resource *depth_texture = NULL;
    ID3D12Resource *target = NULL;
    ID3D12Resource *readback = NULL;
    ID3D12Resource *upload = NULL;
    ID3D12DescriptorHeap *targets = NULL;
    ID3D12DescriptorHeap *views = NULL;
    ID3D12DescriptorHeap *samplers = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pso = NULL;
    ID3DBlob *signature = NULL, *vs = NULL, *ps = NULL, *error = NULL;
    HANDLE event = NULL;
    HRESULT result = S_OK;
    int ok = 0;
    char *source = NULL;
#define SHADOW_TRY(call) do { result = (call); if (FAILED(result)) { \
    fprintf(stderr, "[shadow-test] %s returned %08lX\n", #call, (unsigned long)result); goto done; } } while (0)
    const char *helper = port_check_shadow_hlsl();
    if (!helper || !*helper)
        goto done;
    if (FAILED(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device))) {
        SHADOW_TRY(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory));
        SHADOW_TRY(factory->lpVtbl->EnumWarpAdapter(factory, &IID_IDXGIAdapter, (void **)&warp));
        SHADOW_TRY(D3D12CreateDevice((IUnknown *)warp, D3D_FEATURE_LEVEL_11_0,
                                      &IID_ID3D12Device, (void **)&device));
    }
    D3D12_COMMAND_QUEUE_DESC queue_desc = {0};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    SHADOW_TRY(device->lpVtbl->CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, &queue));
    SHADOW_TRY(device->lpVtbl->CreateCommandAllocator(device, queue_desc.Type, &IID_ID3D12CommandAllocator,
                                                      &allocator));
    SHADOW_TRY(device->lpVtbl->CreateCommandList(device, 0, queue_desc.Type, allocator, NULL,
                                                 &IID_ID3D12GraphicsCommandList, &list));
    SHADOW_TRY(device->lpVtbl->CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, &fence));
    event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!event)
        goto done;
    D3D12_DESCRIPTOR_RANGE ranges[2] = {{0}, {0}};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 1;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    ranges[1].NumDescriptors = 16;
    D3D12_ROOT_PARAMETER parameters[3] = {{0}, {0}, {0}};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants.Num32BitValues = 8;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable.NumDescriptorRanges = 1;
    parameters[1].DescriptorTable.pDescriptorRanges = &ranges[0];
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[2].DescriptorTable.NumDescriptorRanges = 1;
    parameters[2].DescriptorTable.pDescriptorRanges = &ranges[1];
    D3D12_ROOT_SIGNATURE_DESC root_desc = {0};
    root_desc.NumParameters = 3;
    root_desc.pParameters = parameters;
    SHADOW_TRY(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error));
    SHADOW_TRY(device->lpVtbl->CreateRootSignature(device, 0, signature->lpVtbl->GetBufferPointer(signature),
                                                   signature->lpVtbl->GetBufferSize(signature),
                                                   &IID_ID3D12RootSignature, (void **)&root));
    source = (char *)malloc(strlen(helper) + 1024);
    if (!source)
        goto done;
    sprintf(source,
            "%s\ncbuffer C:register(b0){float2 uv;float reference;uint unit;uint state;};Texture2D<float4> "
            "tex:register(t0);SamplerState samp[16]:register(s0);float4 vs(uint "
            "i:SV_VertexID):SV_Position{return float4(i==2?3:-1,i==1?3:-1,0,1);}float4 ps():SV_Target{return "
            "unit == 15 ? port_shadow_lookup(tex,samp[15],float4(uv,reference,1),state,false,true,0) : "
            "port_shadow_lookup(tex,samp[0],float4(uv,reference,1),state,false,true,0);}",
            helper);
    SHADOW_TRY(
        D3DCompile(source, strlen(source), "shadow-fixture", NULL, NULL, "vs", "vs_5_0", 0, 0, &vs, &error));
    SHADOW_TRY(
        D3DCompile(source, strlen(source), "shadow-fixture", NULL, NULL, "ps", "ps_5_0", 0, 0, &ps, &error));
    free(source);
    source = NULL;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {0};
    pipeline.pRootSignature = root;
    pipeline.VS.pShaderBytecode = vs->lpVtbl->GetBufferPointer(vs);
    pipeline.VS.BytecodeLength = vs->lpVtbl->GetBufferSize(vs);
    pipeline.PS.pShaderBytecode = ps->lpVtbl->GetBufferPointer(ps);
    pipeline.PS.BytecodeLength = ps->lpVtbl->GetBufferSize(ps);
    pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pipeline.RasterizerState.DepthClipEnable = TRUE;
    pipeline.SampleMask = UINT_MAX;
    pipeline.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT;
    pipeline.SampleDesc.Count = 1;
    SHADOW_TRY(device->lpVtbl->CreateGraphicsPipelineState(device, &pipeline, &IID_ID3D12PipelineState,
                                                           (void **)&pso));
    D3D12_HEAP_PROPERTIES hp = {0};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC texture_desc = {0};
    texture_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texture_desc.Width = 2;
    texture_desc.Height = 2;
    texture_desc.DepthOrArraySize = 1;
    texture_desc.MipLevels = 1;
    texture_desc.Format = DXGI_FORMAT_R32_FLOAT;
    texture_desc.SampleDesc.Count = 1;
    SHADOW_TRY(device->lpVtbl->CreateCommittedResource(device, &hp, D3D12_HEAP_FLAG_NONE, &texture_desc,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                       &IID_ID3D12Resource, (void **)&depth_texture));
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT tf;
    UINT64 total = 0;
    device->lpVtbl->GetCopyableFootprints(device, &texture_desc, 0, 1, 0, &tf, NULL, NULL, &total);
    D3D12_RESOURCE_DESC bd = {0};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = total;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    SHADOW_TRY(device->lpVtbl->CreateCommittedResource(device, &hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                       D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                       &IID_ID3D12Resource, (void **)&upload));
    void *mapped = NULL;
    SHADOW_TRY(upload->lpVtbl->Map(upload, 0, NULL, &mapped));
    float depth[2][2] = {{.25f, .5f}, {.75f, 1.0f}};
    for (int y = 0; y < 2; y++)
        memcpy((char *)mapped + tf.Offset + y * tf.Footprint.RowPitch, depth[y], sizeof(depth[y]));
    upload->lpVtbl->Unmap(upload, 0, NULL);
    D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
    dst.pResource = depth_texture;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = upload;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint = tf;
    list->lpVtbl->CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
    D3D12_RESOURCE_BARRIER bar = {0};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    bar.Transition.pResource = depth_texture;
    bar.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    bar.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    bar.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    list->lpVtbl->ResourceBarrier(list, 1, &bar);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 1;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    SHADOW_TRY(device->lpVtbl->CreateDescriptorHeap(device, &hd, &IID_ID3D12DescriptorHeap, &views));
    D3D12_CPU_DESCRIPTOR_HANDLE vh;
    views->lpVtbl->GetCPUDescriptorHandleForHeapStart(views, &vh);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.Format = DXGI_FORMAT_R32_FLOAT;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    device->lpVtbl->CreateShaderResourceView(device, depth_texture, &sv, vh);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hd.NumDescriptors = 1;
    SHADOW_TRY(device->lpVtbl->CreateDescriptorHeap(device, &hd, &IID_ID3D12DescriptorHeap, &targets));
    D3D12_CPU_DESCRIPTOR_HANDLE rh;
    targets->lpVtbl->GetCPUDescriptorHandleForHeapStart(targets, &rh);
    D3D12_RESOURCE_DESC od = texture_desc;
    od.Width = 8;
    od.Height = 1;
    od.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    od.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    SHADOW_TRY(device->lpVtbl->CreateCommittedResource(device, &hp, D3D12_HEAP_FLAG_NONE, &od,
                                                       D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                       &IID_ID3D12Resource, (void **)&target));
    device->lpVtbl->CreateRenderTargetView(device, target, NULL, rh);
    D3D12_RESOURCE_DESC rdback = od;
    rdback.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rdback.Format = DXGI_FORMAT_UNKNOWN;
    rdback.Flags = D3D12_RESOURCE_FLAG_NONE;
    device->lpVtbl->GetCopyableFootprints(device, &od, 0, 1, 0, &tf, NULL, NULL, &total);
    rdback.Width = total;
    rdback.Height = 1;
    rdback.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    SHADOW_TRY(device->lpVtbl->CreateCommittedResource(device, &hp, D3D12_HEAP_FLAG_NONE, &rdback,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                       &IID_ID3D12Resource, (void **)&readback));
    D3D12_SAMPLER_DESC sd = {0};
    sd.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sd.MaxLOD = D3D12_FLOAT32_MAX;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    hd.NumDescriptors = 16;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    SHADOW_TRY(device->lpVtbl->CreateDescriptorHeap(device, &hd, &IID_ID3D12DescriptorHeap, &samplers));
    D3D12_CPU_DESCRIPTOR_HANDLE sc;
    samplers->lpVtbl->GetCPUDescriptorHandleForHeapStart(samplers, &sc);
    UINT si = device->lpVtbl->GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    for (int i = 0; i < 16; i++)
    {
        sd.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        device->lpVtbl->CreateSampler(device, &sd, sc);
        sc.ptr += si;
    }
    ID3D12DescriptorHeap *heaps[2] = {views, samplers};
    list->lpVtbl->SetDescriptorHeaps(list, 2, heaps);
    list->lpVtbl->SetGraphicsRootSignature(list, root);
    list->lpVtbl->SetPipelineState(list, pso);
    list->lpVtbl->OMSetRenderTargets(list, 1, &rh, FALSE, NULL);
    D3D12_VIEWPORT vp = {0, 0, 8, 1, 0, 1};
    D3D12_RECT clip = {0, 0, 8, 1};
    list->lpVtbl->RSSetViewports(list, 1, &vp);
    list->lpVtbl->RSSetScissorRects(list, 1, &clip);
    list->lpVtbl->IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_GPU_DESCRIPTOR_HANDLE vg;
    views->lpVtbl->GetGPUDescriptorHandleForHeapStart(views, &vg);
    D3D12_GPU_DESCRIPTOR_HANDLE sg;
    samplers->lpVtbl->GetGPUDescriptorHandleForHeapStart(samplers, &sg);
    list->lpVtbl->SetGraphicsRootDescriptorTable(list, 1, vg);
    list->lpVtbl->SetGraphicsRootDescriptorTable(list, 2, sg);
    const struct {
        float u, v, reference;
        uint32_t unit, state;
    } cases[] = {
        {.25f, .25f, .25f,  0, 2},            /* EQUAL */
        {.25f, .25f,  .3f,  0, 2},
        {.25f, .25f,  .5f,  0, 6},            /* GEQUAL */
        {.25f, .75f,  .5f,  0, 6},
        { .5f,  .5f,  .6f,  0, 1 | 16 | 32}, /* filter four LESS results */
        { .5f,  .5f,  .6f,  0, 4 | 16 | 32}, /* filter four GREATER results */
        { .5f,  .5f, .25f, 15, 7},            /* ALWAYS and NEVER */
        { .5f,  .5f, .25f, 15, 0},
    };
    const float expected[] = {1, 0, 0, 1, .5f, .5f, 1, 0};
    for (unsigned i = 0; i < ARRAYSIZE(cases); i++) {
        list->lpVtbl->SetGraphicsRoot32BitConstants(list, 0, 5, &cases[i], 0);
        D3D12_RECT one = {(LONG)i, 0, (LONG)i + 1, 1};
        list->lpVtbl->RSSetScissorRects(list, 1, &one);
        list->lpVtbl->DrawInstanced(list, 3, 1, 0, 0);
    }
    bar.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    bar.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    bar.Transition.pResource = target;
    list->lpVtbl->ResourceBarrier(list, 1, &bar);
    D3D12_TEXTURE_COPY_LOCATION cd = {0}, cs = {0};
    cd.pResource = readback;
    cd.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    cd.PlacedFootprint = tf;
    cs.pResource = target;
    cs.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->lpVtbl->CopyTextureRegion(list, &cd, 0, 0, 0, &cs, NULL);
    SHADOW_TRY(list->lpVtbl->Close(list));
    ID3D12CommandList *cls[] = {(ID3D12CommandList *)list};
    queue->lpVtbl->ExecuteCommandLists(queue, 1, cls);
    SHADOW_TRY(queue->lpVtbl->Signal(queue, fence, 1));
    SHADOW_TRY(fence->lpVtbl->SetEventOnCompletion(fence, 1, event));
    if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0)
        goto done;
    float *values = NULL;
    D3D12_RANGE rr = {0, (SIZE_T)total};
    SHADOW_TRY(readback->lpVtbl->Map(readback, 0, &rr, (void **)&values));
    ok = 1;
    for (unsigned i = 0; i < ARRAYSIZE(cases); i++) {
        for (unsigned lane = 0; lane < 4; lane++) {
            const float value = values[i * 4 + lane];
            if (!(fabsf(value - expected[i]) <= 1e-5f)) {
                fprintf(stderr, "[shadow-test] case=%u lane=%u result=%g expected=%g\n",
                        i, lane, value, expected[i]);
                ok = 0;
            }
        }
    }
    readback->lpVtbl->Unmap(readback, 0, NULL);
done:
    free(source);
    if (error && !ok)
        fprintf(stderr, "%.*s\n", (int)error->lpVtbl->GetBufferSize(error),
                (const char *)error->lpVtbl->GetBufferPointer(error));
    fprintf(stderr, "[compat-check] shadow comparison, 8 pixels x 4 lanes %s hr=%08lX\n",
            ok ? "PASS" : "FAIL", (unsigned long)result);
    if (event)
        CloseHandle(event);
#define RELEASE(p) do { if (p) (p)->lpVtbl->Release(p); } while (0)
    RELEASE(readback);
    RELEASE(target);
    RELEASE(targets);
    RELEASE(views);
    RELEASE(samplers);
    RELEASE(upload);
    RELEASE(depth_texture);
    RELEASE(root);
    RELEASE(pso);
    RELEASE(signature);
    RELEASE(vs);
    RELEASE(ps);
    RELEASE(error);
    RELEASE(list);
    RELEASE(allocator);
    RELEASE(queue);
    RELEASE(fence);
    RELEASE(device);
    RELEASE(warp);
    RELEASE(factory);
#undef RELEASE
    return ok ? 0 : 1;
#undef SHADOW_TRY
}
