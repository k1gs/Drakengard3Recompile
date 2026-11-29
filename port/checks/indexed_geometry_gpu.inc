/* Exercise the gameplay VB, IB and draw call with a start beyond R16 and a
 * parity change. The first packet split falls inside a triangle, the second after it. */
enum { GEOMETRY_SIZE = 16, GEOMETRY_REFERENCES = 12 };

static void port_geometry_fixture_upload(u32 vertex, unsigned point)
{
    static const float positions[][4] = {
        {-0.75f,-0.75f,0.75f,1}, {-0.75f,0.75f,0.75f,1}, {0.75f,0.75f,0.75f,1}, {0.75f,-0.75f,0.75f,1},
        {-0.50f,-0.50f,0.25f,1}, {0,0.50f,0.25f,1}, {0.50f,-0.50f,0.25f,1}
    };
    VPSlot* mapped = (VPSlot*)s_d3d.vp_vb_mapped + ((size_t)s_d3d.vp_parity * MAX_VERTICES + vertex) * 16;
    memcpy(mapped[0].v, positions[point], sizeof(mapped[0]));
    mapped[1] = (VPSlot){{point < 4, point >= 4, 0, 1}};
}

static void port_geometry_fixture_record(D3D12DrawRecord* draw, u32 base, int indexed)
{
    const unsigned order[GEOMETRY_REFERENCES] = {0,1,2,0,2,3,4,5,6,0,1,2};
    if (!indexed) {
        for (unsigned i = 0; i < GEOMETRY_REFERENCES; ++i) port_geometry_fixture_upload(base+i, order[i]);
        port_record_geometry(draw, base * PORT_VP_VERTEX_BYTES, GEOMETRY_REFERENCES, 0);
        return;
    }
    for (unsigned i = 0; i < 2; ++i) port_geometry_fixture_upload(base+i, order[i]);
    port_record_geometry(draw, base * PORT_VP_VERTEX_BYTES, 2, 0);
    /* Middle packet [2,0,2,3] needs three snapshots. Its first reference
     * completes a triangle started in the preceding linear packet. */
    port_geometry_fixture_upload(base+2, 2);
    port_geometry_fixture_upload(base+3, 0);
    port_geometry_fixture_upload(base+4, 3);
    const u32 middle[] = {base+2, base+3, base+2, base+4};
    memcpy(port_vp_indices(s_d3d.vp_parity) + base + 2, middle, sizeof(middle));
    port_append_geometry(draw, 4, 1);
    for (unsigned i = 6; i < GEOMETRY_REFERENCES; ++i) port_geometry_fixture_upload(base+i, order[i]);
    port_append_geometry(draw, 6, 0);
}

static ID3D12PipelineState* port_geometry_fixture_pipeline(ID3D12RootSignature** root)
{
    ID3D12Device* device = s_d3d.device;
    D3D12_ROOT_SIGNATURE_DESC signature = {0};
    signature.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob* blob = NULL;
    port_rt_require(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL));
    port_rt_require(device->lpVtbl->CreateRootSignature(device, 0, blob->lpVtbl->GetBufferPointer(blob),
                    blob->lpVtbl->GetBufferSize(blob), &IID_ID3D12RootSignature, (void**)root));
    blob->lpVtbl->Release(blob);

    const char program[] =
        "struct V { float4 p:SV_Position; float4 c:COLOR; };"
        "V vs(float4 p:POSITION,float4 c:COLOR){ V o; o.p=p; o.c=c; return o; }"
        "float4 ps(V v):SV_Target { return v.c; }";
    ID3DBlob *vs = NULL, *ps = NULL;
    port_rt_require(D3DCompile(program,sizeof(program)-1,NULL,NULL,NULL,"vs","vs_5_0",0,0,&vs,NULL));
    port_rt_require(D3DCompile(program,sizeof(program)-1,NULL,NULL,NULL,"ps","ps_5_0",0,0,&ps,NULL));
    const D3D12_INPUT_ELEMENT_DESC inputs[] = {
        {"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {0};
    desc.pRootSignature = *root;
    desc.VS = (D3D12_SHADER_BYTECODE){vs->lpVtbl->GetBufferPointer(vs), vs->lpVtbl->GetBufferSize(vs)};
    desc.PS = (D3D12_SHADER_BYTECODE){ps->lpVtbl->GetBufferPointer(ps), ps->lpVtbl->GetBufferSize(ps)};
    desc.InputLayout = (D3D12_INPUT_LAYOUT_DESC){inputs, 2};
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.SampleMask = UINT_MAX;
    desc.SampleDesc.Count = 1;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.DepthStencilState.DepthEnable = TRUE;
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState* pipeline = NULL;
    port_rt_require(device->lpVtbl->CreateGraphicsPipelineState(device, &desc, &IID_ID3D12PipelineState,
                                                               (void**)&pipeline));
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    return pipeline;
}

typedef struct {
    ID3D12Resource* resource;
    ID3D12DescriptorHeap* heap;
    D3D12_CPU_DESCRIPTOR_HANDLE handle;
    D3D12_RESOURCE_STATES state;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT copy[2];
} PortGeometryTarget;

static PortGeometryTarget port_geometry_fixture_target(int depth, u64* readback_size)
{
    PortGeometryTarget target = {0};
    ID3D12Device* device = s_d3d.device;
    D3D12_RESOURCE_DESC desc = {0};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = GEOMETRY_SIZE;
    desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = depth ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    target.state = depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES properties = {0};
    properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    port_rt_require(device->lpVtbl->CreateCommittedResource(device, &properties, D3D12_HEAP_FLAG_NONE,
                    &desc, target.state, NULL, &IID_ID3D12Resource, (void**)&target.resource));
    D3D12_DESCRIPTOR_HEAP_DESC heap = {0};
    heap.Type = depth ? D3D12_DESCRIPTOR_HEAP_TYPE_DSV : D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = 1;
    port_rt_require(device->lpVtbl->CreateDescriptorHeap(device, &heap, &IID_ID3D12DescriptorHeap,
                                                        (void**)&target.heap));
    target.heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(target.heap, &target.handle);
    if (depth) device->lpVtbl->CreateDepthStencilView(device, target.resource, NULL, target.handle);
    else device->lpVtbl->CreateRenderTargetView(device, target.resource, NULL, target.handle);
    for (unsigned i = 0; i < 2; ++i) {
        device->lpVtbl->GetCopyableFootprints(device, &desc, 0, 1, *readback_size, &target.copy[i], NULL,NULL,NULL);
        *readback_size = target.copy[i].Offset + (u64)target.copy[i].Footprint.RowPitch * GEOMETRY_SIZE;
    }
    return target;
}

static void port_geometry_copy(PortGeometryTarget* target, unsigned mode, ID3D12Resource* readback)
{
    D3D12_RESOURCE_STATES render_state = target->state;
    port_rt_buffer_state(target->resource, &target->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION source = {0}, destination = {0};
    source.pResource = target->resource;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.pResource = readback;
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = target->copy[mode];
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &destination, 0,0,0, &source, NULL);
    port_rt_buffer_state(target->resource, &target->state, render_state);
}

int port_check_indexed_geometry_gpu(void)
{
    if (s_d3d.device) return 2;
    port_rt_require(D3D12CreateDevice(NULL,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,(void**)&s_d3d.device));
    ID3D12Device* device = s_d3d.device;
    D3D12_COMMAND_QUEUE_DESC queue = {0};
    queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    port_rt_require(device->lpVtbl->CreateCommandQueue(device,&queue,&IID_ID3D12CommandQueue,(void**)&s_d3d.cmd_queue));
    ID3D12CommandAllocator* allocator = NULL;
    port_rt_require(device->lpVtbl->CreateCommandAllocator(device,queue.Type,&IID_ID3D12CommandAllocator,(void**)&allocator));
    port_rt_require(device->lpVtbl->CreateCommandList(device,0,queue.Type,allocator,NULL,&IID_ID3D12GraphicsCommandList,
                                                      (void**)&s_d3d.cmd_list));
    port_rt_require(device->lpVtbl->CreateFence(device,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void**)&s_d3d.fence));
    s_d3d.fence_event = CreateEvent(NULL,FALSE,FALSE,NULL);
    if (!s_d3d.fence_event) abort();

    ID3D12GraphicsCommandList* list = s_d3d.cmd_list;
    ID3D12RootSignature* root = NULL;
    ID3D12PipelineState* pipeline = port_geometry_fixture_pipeline(&root);
    list->lpVtbl->SetGraphicsRootSignature(list,root);
    list->lpVtbl->SetPipelineState(list,pipeline);
    list->lpVtbl->IASetPrimitiveTopology(list,D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_VIEWPORT viewport = {0,0,GEOMETRY_SIZE,GEOMETRY_SIZE,0,1};
    const D3D12_RECT scissor = {0,0,GEOMETRY_SIZE,GEOMETRY_SIZE};
    list->lpVtbl->RSSetViewports(list,1,&viewport);
    list->lpVtbl->RSSetScissorRects(list,1,&scissor);

    s_d3d.vp_vb = port_rt_buffer(port_vp_index_offset(PORT_VP_PARITIES), D3D12_HEAP_TYPE_UPLOAD,
                                 D3D12_RESOURCE_STATE_GENERIC_READ, 0);
    D3D12_RANGE no_reads = {0,0};
    port_rt_require(s_d3d.vp_vb->lpVtbl->Map(s_d3d.vp_vb,0,&no_reads,&s_d3d.vp_vb_mapped));
    u64 size = 0;
    PortGeometryTarget color = port_geometry_fixture_target(0,&size);
    PortGeometryTarget depth = port_geometry_fixture_target(1,&size);
    ID3D12Resource* readback = port_rt_buffer(size,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,0);
    const float clear_color[] = {0,0,0,0};
    for (unsigned mode = 0; mode < 2; ++mode) {
        s_d3d.vp_parity = mode;
        const u32 base = 65539;
        D3D12DrawRecord draw = {0};
        port_geometry_fixture_record(&draw,base,mode);
        D3D12_VERTEX_BUFFER_VIEW vb;
        vb.BufferLocation = s_d3d.vp_vb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_vb)
                          + (u64)mode * MAX_VERTICES * PORT_VP_VERTEX_BYTES;
        vb.SizeInBytes = MAX_VERTICES * PORT_VP_VERTEX_BYTES;
        vb.StrideInBytes = PORT_VP_VERTEX_BYTES;
        list->lpVtbl->IASetVertexBuffers(list,0,1,&vb);
        if (mode) port_bind_vp_indices(list);
        list->lpVtbl->OMSetRenderTargets(list,1,&color.handle,FALSE,&depth.handle);
        list->lpVtbl->ClearRenderTargetView(list,color.handle,clear_color,0,NULL);
        list->lpVtbl->ClearDepthStencilView(list,depth.handle,D3D12_CLEAR_FLAG_DEPTH,1,0,0,NULL);
        port_issue_geometry(list,&draw,base);
        port_geometry_copy(&color,mode,readback);
        port_geometry_copy(&depth,mode,readback);
    }
    port_rt_require(list->lpVtbl->Close(list));
    ID3D12CommandList* lists[] = {(ID3D12CommandList*)list};
    port_execute_render_list(lists);
    wait_for_gpu();

    const u8* bytes = NULL;
    D3D12_RANGE range = {0,(SIZE_T)size};
    port_rt_require(readback->lpVtbl->Map(readback,0,&range,(void**)&bytes));
    unsigned mismatches = 0, foreground = 0, background = 0, far_surface = 0;
    for (unsigned y = 0; y < GEOMETRY_SIZE; ++y) {
        for (unsigned x = 0; x < GEOMETRY_SIZE; ++x) {
            const u8* rgba = bytes + color.copy[0].Offset + y*color.copy[0].Footprint.RowPitch + x*4;
            const u8* z = bytes + depth.copy[0].Offset + y*depth.copy[0].Footprint.RowPitch + x*4;
            const u8* indexed_rgba = bytes + color.copy[1].Offset + y*color.copy[1].Footprint.RowPitch + x*4;
            const u8* indexed_z = bytes + depth.copy[1].Offset + y*depth.copy[1].Footprint.RowPitch + x*4;
            mismatches += memcmp(rgba,indexed_rgba,4) != 0 || memcmp(z,indexed_z,4) != 0;
            float value;
            memcpy(&value,z,sizeof(value));
            foreground += rgba[1] == 255 && value == 0.25f;
            far_surface += rgba[0] == 255 && value == 0.75f;
            background += rgba[3] == 0 && value == 1.0f;
        }
    }
    readback->lpVtbl->Unmap(readback,0,&no_reads);
    int ok = !mismatches && foreground && far_surface && background;
    fprintf(stderr,"[compat-check] indexed GPU color/depth pixels=%u mismatches=%u near=%u far=%u background=%u %s\n",
            GEOMETRY_SIZE*GEOMETRY_SIZE,mismatches,foreground,far_surface,background,ok ? "PASS" : "FAIL");
    readback->lpVtbl->Release(readback);
    color.heap->lpVtbl->Release(color.heap);
    depth.heap->lpVtbl->Release(depth.heap);
    color.resource->lpVtbl->Release(color.resource);
    depth.resource->lpVtbl->Release(depth.resource);
    s_d3d.vp_vb->lpVtbl->Unmap(s_d3d.vp_vb,0,NULL);
    s_d3d.vp_vb->lpVtbl->Release(s_d3d.vp_vb);
    pipeline->lpVtbl->Release(pipeline);
    root->lpVtbl->Release(root);
    list->lpVtbl->Release(list);
    allocator->lpVtbl->Release(allocator);
    s_d3d.fence->lpVtbl->Release(s_d3d.fence);
    CloseHandle(s_d3d.fence_event);
    s_d3d.cmd_queue->lpVtbl->Release(s_d3d.cmd_queue);
    device->lpVtbl->Release(device);
    memset(&s_d3d,0,sizeof(s_d3d));
    return ok ? 0 : 1;
}
