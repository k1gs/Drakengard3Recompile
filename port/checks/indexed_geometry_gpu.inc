/* Exercise the gameplay VB, IB and draw call with a start beyond R16 and a
 * parity change. The first packet split falls inside a triangle, the second after it. */
enum { GEOMETRY_SIZE = 16, GEOMETRY_REFERENCES = 12 };

static int port_geometry_check_reflection(ID3DBlob* shader, PortVertexInputs* output)
{
    const PortVertexInputs inputs = port_reflect_vertex_inputs(shader);
    *output = inputs;
    const u16 expected = (u16)((1u << 0) | (1u << 7) | (1u << 13));
    const int ok = inputs.known && inputs.attributes == expected &&
                   inputs.lanes[0] == 0xf && inputs.lanes[7] == 0xf &&
                   inputs.lanes[13] == 0xf && inputs.lanes[5] == 0;
    fprintf(stderr, "[compat-check] indexed GPU VS ATTR mask=0x%04x lanes={0:%x,7:%x,13:%x} unused5:%x known=%d %s\n",
            inputs.attributes, inputs.lanes[0], inputs.lanes[7], inputs.lanes[13], inputs.lanes[5], inputs.known,
            ok ? "PASS" : "FAIL");
    return ok;
}

static int port_geometry_check_partial_store(ID3DBlob* shader, const PortVertexInputs* draw)
{
    const PortVertexInputs inputs = port_reflect_vertex_inputs(shader);
    VPSlot src[16], dst[16], before[16];
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned lane = 0; lane < 4; ++lane) {
            src[i].v[lane] = 2000.0f + (float)(i * 4 + lane);
            dst[i].v[lane] = -2000.0f - (float)(i * 4 + lane);
        }
    memcpy(before, dst, sizeof(before));
    port_store_vertex_inputs(dst, src, &inputs);
    int ok = inputs.known && inputs.attributes == ((1u << 0) | (1u << 11)) &&
             inputs.lanes[0] == 0xf && inputs.lanes[11] == 1 && inputs.lanes[5] == 0;
    for (unsigned i = 0; i < 16; ++i) {
        const VPSlot* expected = (i == 0 || i == 11) ? &src[i] : &before[i];
        if (memcmp(&dst[i], expected, sizeof(*expected))) ok = 0;
    }
    PortVertexInputs both = port_union_vertex_inputs(draw, &inputs);
    ok = ok && both.known && both.attributes == 0x2881 && both.lanes[11] == 1;
    fprintf(stderr, "[compat-check] partial input and fallback union slots=%04X lanes=%u %s\n",
            both.attributes, both.lane_count, ok ? "PASS" : "FAIL");
    return ok;
}

static void port_geometry_fixture_vertex(unsigned point, VPSlot src[16])
{
    static const float positions[][4] = {
        {-0.75f,-0.75f,0.75f,1}, {-0.75f,0.75f,0.75f,1}, {0.75f,0.75f,0.75f,1}, {0.75f,-0.75f,0.75f,1},
        {-0.50f,-0.50f,0.25f,1}, {0,0.50f,0.25f,1}, {0.50f,-0.50f,0.25f,1}
    };
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned lane = 0; lane < 4; ++lane)
            src[i].v[lane] = 1000.0f + (float)(i * 4 + lane);
    memcpy(src[0].v, positions[point], sizeof(src[0]));
    src[7] = (VPSlot){{point < 4, point >= 4, 0, 1}};
    src[13] = (VPSlot){{0.125f, 0.25f, 0.375f, 0.5f}};
}

static int port_geometry_fixture_upload(u32 base, u32 vertex, unsigned point, unsigned stride_slots, int compact,
                                        const PortVertexInputs* inputs)
{
    VPSlot src[16], dst[16];
    port_geometry_fixture_vertex(point, src);
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned lane = 0; lane < 4; ++lane)
            dst[i].v[lane] = -1000.0f - (float)(i * 4 + lane);
    VPSlot* mapped = port_packet_vertices(base, vertex, stride_slots);
    if (compact) {
        /* Reserve only the compact physical stride; ATTR13 is the last live
         * slot for this VS and therefore still fits at byte offset 208. */
        memcpy(mapped, dst, stride_slots * sizeof(VPSlot));
        port_store_vertex_inputs(mapped, src, inputs);
        return memcmp(mapped[0].v, src[0].v, sizeof(mapped[0])) == 0 &&
               memcmp(mapped[7].v, src[7].v, sizeof(mapped[7])) == 0 &&
               memcmp(mapped[13].v, src[13].v, sizeof(mapped[13])) == 0 &&
               memcmp(mapped[5].v, dst[5].v, sizeof(mapped[5])) == 0;
    }
    memcpy(mapped, src, sizeof(src));
    return memcmp(mapped, src, sizeof(src)) == 0;
}

static int port_geometry_fixture_record(D3D12DrawRecord* draw, u32 base, int indexed,
                                        unsigned stride_slots, int compact,
                                        const PortVertexInputs* inputs)
{
    const unsigned order[GEOMETRY_REFERENCES] = {0,1,2,0,2,3,4,5,6,0,1,2};
    int ok = 1;
    if (!indexed) {
        for (unsigned i = 0; i < GEOMETRY_REFERENCES; ++i)
            ok &= port_geometry_fixture_upload(base, base+i, order[i], stride_slots, compact, inputs);
        port_record_geometry(draw, base * PORT_VP_VERTEX_BYTES, GEOMETRY_REFERENCES, 0);
        return ok;
    }
    for (unsigned i = 0; i < 2; ++i)
        ok &= port_geometry_fixture_upload(base, base+i, order[i], stride_slots, compact, inputs);
    port_record_geometry(draw, base * PORT_VP_VERTEX_BYTES, 2, 0);
    rsx_state* state = calloc(1, sizeof(*state));
    if (!state) return 0;
    state->index_array_offset = 0x31f00;
    state->index_array_dma = 0x10;
    u8* guest_indices = vm_base + cellGcmResolveLocated(1, state->index_array_offset);
    for (unsigned i = 0; i < GEOMETRY_REFERENCES; ++i) {
        guest_indices[i * 2] = 0;
        guest_indices[i * 2 + 1] = (u8)order[i];
    }
    const unsigned live[] = {0, 7, 13};
    for (unsigned field = 0; field < 3; ++field) {
        rsx_vertex_attrib* attr = &state->vertex_attribs[live[field]];
        attr->enabled = 1;
        attr->type = 2;
        attr->size = 4;
        attr->stride = 48;
        attr->offset = 0x32000 + field * 16;
        for (unsigned point = 0; point < 7; ++point) {
            VPSlot src[16];
            port_geometry_fixture_vertex(point, src);
            const u32 ea = cellGcmResolveLocated(1, attr->offset + point * attr->stride);
            for (unsigned lane = 0; lane < 4; ++lane) {
                u32 bits;
                memcpy(&bits, &src[live[field]].v[lane], sizeof(bits));
                u8* destination = vm_base + ea + 4 * lane;
                for (unsigned byte = 0; byte < 4; ++byte)
                    destination[byte] = (u8)(bits >> (24 - 8 * byte));
            }
        }
    }
    /* Each indexed packet writes three snapshots. The second reuses vertex 0
     * from the first while completing the near triangle and starting the far one. */
    u32* ia = port_vp_indices(s_d3d.vp_parity) + base;
    for (unsigned first = 2; first <= 6; first += 4) {
        VPSlot* vertices = port_packet_vertices(base, base + first, stride_slots);
        u32 written = port_index_draw_packet(state, first, 4, vertices, ia + first, base + first,
                                             inputs, stride_slots, draw->last_packet_indexed);
        ok &= written == 3;
        port_append_geometry(draw, 4, 1);
    }
    for (unsigned i = 10; i < GEOMETRY_REFERENCES; ++i)
        ok &= port_geometry_fixture_upload(base, base+i, order[i], stride_slots, compact, inputs);
    port_append_geometry(draw, 2, 0);
    const u8 slots[] = {0,1,2,3,2,4,6,7,8,3,10,11};
    for (unsigned i = 0; i < GEOMETRY_REFERENCES; ++i) ok &= ia[i] == base + slots[i];
    port_packet_stream.state = NULL;
    free(state);
    return ok;
}

static ID3D12PipelineState* port_geometry_fixture_pipeline(ID3D12RootSignature** root,
                                                           PortVertexInputs* geometry_inputs,
                                                           int* reflection_ok)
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
        "V vs(float4 p:ATTR0,float4 c:ATTR7,float4 control:ATTR13){ V o;"
        /* All four control lanes are live, but this fixture's chosen values
         * sum to zero so the established depth assertions remain unchanged. */
        "o.p=p; o.p.z += control.w>0 ? dot(control.xyz,float3(1,-2,1)) : 0.125;"
        "o.c=c; return o; }"
        "float4 ps(V v):SV_Target { return v.c; }";
    ID3DBlob *vs = NULL, *ps = NULL;
    port_rt_require(D3DCompile(program,sizeof(program)-1,NULL,NULL,NULL,"vs","vs_5_0",0,0,&vs,NULL));
    port_rt_require(D3DCompile(program,sizeof(program)-1,NULL,NULL,NULL,"ps","ps_5_0",0,0,&ps,NULL));
    *reflection_ok = port_geometry_check_reflection(vs, geometry_inputs);
    {
        const char partial_program[] =
            "struct V { float4 p:SV_Position; };"
            "V vs(float4 p:ATTR0,float4 unused:ATTR5,float4 partial:ATTR11){ V o;"
            "o.p=float4(p.x,p.y,p.z+partial.x*0.000001,p.w); return o; }";
        ID3DBlob* partial = NULL;
        port_rt_require(D3DCompile(partial_program,sizeof(partial_program)-1,NULL,NULL,NULL,
                                   "vs","vs_5_0",0,0,&partial,NULL));
        *reflection_ok &= port_geometry_check_partial_store(partial, geometry_inputs);
        partial->lpVtbl->Release(partial);
        const char other_semantic[] = "float4 vs(float4 p:POSITION):SV_Position { return p; }";
        ID3DBlob* other = NULL;
        port_rt_require(D3DCompile(other_semantic, sizeof(other_semantic)-1, NULL, NULL, NULL,
                                   "vs", "vs_5_0", 0, 0, &other, NULL));
        PortVertexInputs unknown = port_reflect_vertex_inputs(other);
        PortVertexInputs fallback = port_union_vertex_inputs(geometry_inputs, &unknown);
        *reflection_ok &= !unknown.known && port_vertex_attribute_mask(&fallback) == UINT16_MAX;
        other->lpVtbl->Release(other);
    }
    D3D12_INPUT_ELEMENT_DESC inputs[16];
    for (unsigned attr = 0; attr < 16; ++attr)
        inputs[attr] = (D3D12_INPUT_ELEMENT_DESC){"ATTR", attr, DXGI_FORMAT_R32G32B32A32_FLOAT, 0,
            port_vertex_element_offset(geometry_inputs, attr), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {0};
    desc.pRootSignature = *root;
    desc.VS = (D3D12_SHADER_BYTECODE){vs->lpVtbl->GetBufferPointer(vs), vs->lpVtbl->GetBufferSize(vs)};
    desc.PS = (D3D12_SHADER_BYTECODE){ps->lpVtbl->GetBufferPointer(ps), ps->lpVtbl->GetBufferSize(ps)};
    desc.InputLayout = (D3D12_INPUT_LAYOUT_DESC){inputs, sizeof(inputs) / sizeof(inputs[0])};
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

static int port_check_mesh_cache_gpu(ID3D12CommandAllocator* allocator,
                                     ID3D12GraphicsCommandList* list,
                                     ID3D12RootSignature* root,
                                     ID3D12PipelineState* pipeline,
                                     const PortVertexInputs* geometry_inputs,
                                     PortGeometryTarget* color,
                                     PortGeometryTarget* depth,
                                     ID3D12Resource* readback,
                                     const u8* ref_bytes)
{
    int prev_mode = s_mesh_cache.mode;
    s_mesh_cache.mode = 1;
    s_mesh_cache.hits = s_mesh_cache.misses = 0;
    s_mesh_cache.ww_invalidations = s_mesh_cache.iomap_invalidations = 0;

    rsx_state* state = (rsx_state*)calloc(1, sizeof(*state));
    if (!state) return 0;
    state->index_array_offset = 0x35000u;
    state->index_array_dma = 0x10u; /* LOCAL, u16 */
    const unsigned order[GEOMETRY_REFERENCES] = {0,1,2,0,2,3,4,5,6,0,1,2};
    const u32 local_base = cellGcmResolveLocated(1, 0);
    u8* guest_indices = vm_base + local_base + state->index_array_offset;
    for (unsigned i = 0; i < GEOMETRY_REFERENCES; ++i) {
        guest_indices[i * 2] = 0;
        guest_indices[i * 2 + 1] = (u8)order[i];
    }
    const unsigned live[] = {0, 7, 13};
    for (unsigned field = 0; field < 3; ++field) {
        rsx_vertex_attrib* attr = &state->vertex_attribs[live[field]];
        attr->enabled = 1;
        attr->type = 2;
        attr->size = 4;
        attr->stride = 48;
        attr->offset = 0x36000u + field * 16u;
        for (unsigned point = 0; point < 7; ++point) {
            VPSlot src[16];
            port_geometry_fixture_vertex(point, src);
            const u32 ea = local_base + attr->offset + point * attr->stride;
            for (unsigned lane = 0; lane < 4; ++lane) {
                u32 bits;
                memcpy(&bits, &src[live[field]].v[lane], sizeof(bits));
                u8* dst = vm_base + ea + 4 * lane;
                for (unsigned byte = 0; byte < 4; ++byte)
                    dst[byte] = (u8)(bits >> (8 * (3 - byte)));
            }
        }
    }

    int ok = port_mesh_cache_ensure_device();
    const unsigned stride_slots = port_vertex_stride_slots(geometry_inputs);
    PortMeshKey key;
    ok &= port_mesh_build_key(&key, state, 0, GEOMETRY_REFERENCES, local_base, geometry_inputs, stride_slots);
    const u64 hash = port_mesh_key_hash(&key);

    /* 1. Cold miss -> build deduplicated VRAM VB+IB (7 unique verts, R16 IB). */
    ok &= (port_mesh_cache_lookup(&key, hash) == NULL);
    PortMeshEntry* e1 = port_mesh_cache_build(&key, hash, state, geometry_inputs);
    ok &= (e1 != NULL && e1->unique_verts == 7 && e1->ib_r16 == 1 && s_mesh_cache.copy_count == 1);

    /* Draw cached mesh on hardware GPU and verify 256/256 color+depth match. */
    const float clear_color[] = {0,0,0,0};
    const D3D12_VIEWPORT viewport = {0,0,GEOMETRY_SIZE,GEOMETRY_SIZE,0,1};
    const D3D12_RECT scissor = {0,0,GEOMETRY_SIZE,GEOMETRY_SIZE};
    ID3D12CommandList* lists[] = {(ID3D12CommandList*)list};
    if (ok) {
        port_rt_require(allocator->lpVtbl->Reset(allocator));
        port_rt_require(list->lpVtbl->Reset(list, allocator, NULL));
        port_mesh_cache_flush_copies(list);
        list->lpVtbl->SetGraphicsRootSignature(list, root);
        list->lpVtbl->SetPipelineState(list, pipeline);
        list->lpVtbl->IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->lpVtbl->RSSetViewports(list, 1, &viewport);
        list->lpVtbl->RSSetScissorRects(list, 1, &scissor);
        D3D12_VERTEX_BUFFER_VIEW cvbv = { e1->vb_gpu_va, e1->vb_bytes, (UINT)stride_slots * sizeof(VPSlot) };
        D3D12_INDEX_BUFFER_VIEW cibv = { e1->ib_gpu_va, e1->ib_bytes, DXGI_FORMAT_R16_UINT };
        list->lpVtbl->IASetVertexBuffers(list, 0, 1, &cvbv);
        list->lpVtbl->IASetIndexBuffer(list, &cibv);
        list->lpVtbl->OMSetRenderTargets(list, 1, &color->handle, FALSE, &depth->handle);
        list->lpVtbl->ClearRenderTargetView(list, color->handle, clear_color, 0, NULL);
        list->lpVtbl->ClearDepthStencilView(list, depth->handle, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, NULL);
        list->lpVtbl->DrawIndexedInstanced(list, GEOMETRY_REFERENCES, 1, 0, 0, 0);
        port_geometry_copy(color, 1, readback);
        port_geometry_copy(depth, 1, readback);
        port_rt_require(list->lpVtbl->Close(list));
        port_execute_render_list(lists);
        const u64 t = port_queue_cover_tail();
        port_mesh_cache_stamp_used(t);
        wait_for_gpu();
        port_mesh_cache_begin_parity(s_d3d.vp_parity);

        const u8* got = NULL;
        D3D12_RANGE range = {0, (SIZE_T)(depth->copy[1].Offset + GEOMETRY_SIZE * depth->copy[1].Footprint.RowPitch)};
        D3D12_RANGE no_writes = {0, 0};
        port_rt_require(readback->lpVtbl->Map(readback, 0, &range, (void**)&got));
        unsigned mm = 0;
        for (unsigned y = 0; y < GEOMETRY_SIZE; ++y) {
            for (unsigned x = 0; x < GEOMETRY_SIZE; ++x) {
                const u8* r_c = ref_bytes + color->copy[0].Offset + y * color->copy[0].Footprint.RowPitch + x * 4;
                const u8* r_z = ref_bytes + depth->copy[0].Offset + y * depth->copy[0].Footprint.RowPitch + x * 4;
                const u8* c_c = got + color->copy[1].Offset + y * color->copy[1].Footprint.RowPitch + x * 4;
                const u8* c_z = got + depth->copy[1].Offset + y * depth->copy[1].Footprint.RowPitch + x * 4;
                mm += memcmp(r_c, c_c, 4) != 0 || memcmp(r_z, c_z, 4) != 0;
            }
        }
        readback->lpVtbl->Unmap(readback, 0, &no_writes);
        ok &= (mm == 0);
    }

    /* 2. Repeat lookup on untouched memory -> hit with 0 copies. */
    PortMeshEntry* e2 = port_mesh_cache_lookup(&key, hash);
    ok &= (e2 == e1 && s_mesh_cache.hits == 1 && s_mesh_cache.copy_count == 0);

    /* 3. Modify foreground triangle vertex color (green -> blue): WriteWatch must invalidate! */
    for (unsigned point = 4; point < 7; ++point) {
        const u32 ea = local_base + state->vertex_attribs[7].offset + point * state->vertex_attribs[7].stride;
        const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        for (unsigned lane = 0; lane < 4; ++lane) {
            u32 bits;
            memcpy(&bits, &blue[lane], sizeof(bits));
            u8* dst = vm_base + ea + 4 * lane;
            for (unsigned byte = 0; byte < 4; ++byte)
                dst[byte] = (u8)(bits >> (8 * (3 - byte)));
        }
    }
    ok &= (port_mesh_cache_lookup(&key, hash) == NULL && s_mesh_cache.ww_invalidations == 1);
    PortMeshEntry* e3 = port_mesh_cache_build(&key, hash, state, geometry_inputs);
    ok &= (e3 != NULL);
    if (ok) {
        port_rt_require(allocator->lpVtbl->Reset(allocator));
        port_rt_require(list->lpVtbl->Reset(list, allocator, NULL));
        port_mesh_cache_flush_copies(list);
        list->lpVtbl->SetGraphicsRootSignature(list, root);
        list->lpVtbl->SetPipelineState(list, pipeline);
        list->lpVtbl->IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->lpVtbl->RSSetViewports(list, 1, &viewport);
        list->lpVtbl->RSSetScissorRects(list, 1, &scissor);
        D3D12_VERTEX_BUFFER_VIEW cvbv = { e3->vb_gpu_va, e3->vb_bytes, (UINT)stride_slots * sizeof(VPSlot) };
        D3D12_INDEX_BUFFER_VIEW cibv = { e3->ib_gpu_va, e3->ib_bytes, DXGI_FORMAT_R16_UINT };
        list->lpVtbl->IASetVertexBuffers(list, 0, 1, &cvbv);
        list->lpVtbl->IASetIndexBuffer(list, &cibv);
        list->lpVtbl->OMSetRenderTargets(list, 1, &color->handle, FALSE, &depth->handle);
        list->lpVtbl->ClearRenderTargetView(list, color->handle, clear_color, 0, NULL);
        list->lpVtbl->ClearDepthStencilView(list, depth->handle, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, NULL);
        list->lpVtbl->DrawIndexedInstanced(list, GEOMETRY_REFERENCES, 1, 0, 0, 0);
        port_geometry_copy(color, 1, readback);
        port_rt_require(list->lpVtbl->Close(list));
        port_execute_render_list(lists);
        const u64 t = port_queue_cover_tail();
        port_mesh_cache_stamp_used(t);
        wait_for_gpu();
        port_mesh_cache_begin_parity(s_d3d.vp_parity);

        const u8* got = NULL;
        D3D12_RANGE range = {0, (SIZE_T)(color->copy[1].Offset + GEOMETRY_SIZE * color->copy[1].Footprint.RowPitch)};
        D3D12_RANGE no_writes = {0, 0};
        port_rt_require(readback->lpVtbl->Map(readback, 0, &range, (void**)&got));
        unsigned blue_px = 0, green_px = 0;
        for (unsigned y = 0; y < GEOMETRY_SIZE; ++y) {
            for (unsigned x = 0; x < GEOMETRY_SIZE; ++x) {
                const u8* c = got + color->copy[1].Offset + y * color->copy[1].Footprint.RowPitch + x * 4;
                if (c[2] == 255 && c[1] == 0) ++blue_px;
                if (c[1] == 255) ++green_px;
            }
        }
        readback->lpVtbl->Unmap(readback, 0, &no_writes);
        ok &= (blue_px == 32 && green_px == 0);
    }

    /* 4. Modify 2 bytes of guest index buffer: WriteWatch must invalidate! */
    guest_indices[0] = 0;
    guest_indices[1] = 1;
    ok &= (port_mesh_cache_lookup(&key, hash) == NULL && s_mesh_cache.ww_invalidations == 2);

    /* 5. MAIN memory IO-map generation invalidation. */
    const u32 main_io = 0x03500000u, main_ea_a = 0x29000000u, main_ea_b = 0x29100000u;
    if (cellGcmMapEaIoAddress(main_ea_a, main_io, 0x100000u) == 0) {
        memcpy(vm_base + main_ea_a, vm_base + local_base + 0x36000u, 7 * 48);
        state->vertex_attribs[0].offset = 0x80000000u | main_io;
        PortMeshKey mkey;
        ok &= port_mesh_build_key(&mkey, state, 0, GEOMETRY_REFERENCES, local_base, geometry_inputs, stride_slots);
        const u64 mhash = port_mesh_key_hash(&mkey);
        PortMeshEntry* me = port_mesh_cache_build(&mkey, mhash, state, geometry_inputs);
        ok &= (me != NULL && me->has_main == 1);
        ok &= (port_mesh_cache_lookup(&mkey, mhash) == me && s_mesh_cache.hits == 2);
        cellGcmUnmapIoAddress(main_io);
        ok &= (cellGcmMapEaIoAddress(main_ea_b, main_io, 0x100000u) == 0);
        ok &= (port_mesh_cache_lookup(&mkey, mhash) == NULL && s_mesh_cache.iomap_invalidations == 1);
        cellGcmUnmapIoAddress(main_io);
    } else {
        ok = 0;
    }

    fprintf(stderr, "[compat-check] mesh cache GPU hits=%llu misses=%llu ww_inv=%llu io_inv=%llu %s\n",
            (unsigned long long)s_mesh_cache.hits, (unsigned long long)s_mesh_cache.misses,
            (unsigned long long)s_mesh_cache.ww_invalidations,
            (unsigned long long)s_mesh_cache.iomap_invalidations,
            ok ? "PASS" : "FAIL");
    port_mesh_cache_shutdown();
    s_mesh_cache.mode = prev_mode;
    free(state);
    return ok;
}

int port_check_indexed_geometry_gpu(void)
{
    if (s_d3d.device) return 2;
    ID3D12Debug* debug = NULL;
    int debug_enabled = SUCCEEDED(D3D12GetDebugInterface(&IID_ID3D12Debug, (void**)&debug));
    if (debug_enabled) {
        debug->lpVtbl->EnableDebugLayer(debug);
        debug->lpVtbl->Release(debug);
    }
    port_rt_require(D3D12CreateDevice(NULL,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,(void**)&s_d3d.device));
    ID3D12Device* device = s_d3d.device;
    ID3D12InfoQueue* info = NULL;
    if (debug_enabled) {
        port_rt_require(device->lpVtbl->QueryInterface(device, &IID_ID3D12InfoQueue, (void**)&info));
        D3D12_MESSAGE_SEVERITY severities[] = {D3D12_MESSAGE_SEVERITY_CORRUPTION, D3D12_MESSAGE_SEVERITY_ERROR};
        D3D12_INFO_QUEUE_FILTER filter = {0};
        filter.AllowList.NumSeverities = 2;
        filter.AllowList.pSeverityList = severities;
        port_rt_require(info->lpVtbl->PushStorageFilter(info, &filter));
    }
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
    PortVertexInputs geometry_inputs = {0};
    int fixture_ok = 0;
    ID3D12PipelineState* pipeline = port_geometry_fixture_pipeline(&root, &geometry_inputs, &fixture_ok);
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
        const unsigned stride_slots = mode ? port_vertex_stride_slots(&geometry_inputs) : 16;
        D3D12DrawRecord draw = {0};
        fixture_ok &= stride_slots == (mode ? 14u : 16u);
        fixture_ok &= port_vertex_element_offset(&geometry_inputs, 0) == 0 &&
                      port_vertex_element_offset(&geometry_inputs, 7) == 7 * 16 &&
                      port_vertex_element_offset(&geometry_inputs, 13) == 13 * 16;
        fixture_ok &= port_geometry_fixture_record(&draw, base, mode, stride_slots,
                                                   mode != 0, &geometry_inputs);
        draw.stride_slots = stride_slots;
        /* The logical draw remains at base*256; only the bound view translates
         * that reserved address to the compact physical stream. */
        D3D12_VERTEX_BUFFER_VIEW full;
        full.BufferLocation = s_d3d.vp_vb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_vb)
                            + (u64)mode * MAX_VERTICES * PORT_VP_VERTEX_BYTES;
        full.SizeInBytes = MAX_VERTICES * PORT_VP_VERTEX_BYTES;
        full.StrideInBytes = PORT_VP_VERTEX_BYTES;
        D3D12_VERTEX_BUFFER_VIEW vb = port_draw_vertex_view(&full, &draw);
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
    u8* ref_copy = (u8*)malloc((size_t)size);
    if (!ref_copy) abort();
    memcpy(ref_copy, bytes, (size_t)size);
    readback->lpVtbl->Unmap(readback,0,&no_reads);
    fixture_ok &= port_check_mesh_cache_gpu(allocator, list, root, pipeline, &geometry_inputs,
                                            &color, &depth, readback, ref_copy);
    free(ref_copy);
    if (info) {
        UINT64 errors = info->lpVtbl->GetNumStoredMessages(info);
        fprintf(stderr, "[compat-check] indexed GPU validation errors=%llu\n", (unsigned long long)errors);
        fixture_ok &= errors == 0;
        info->lpVtbl->Release(info);
    }
    int ok = fixture_ok && !mismatches && foreground && far_surface && background;
    fprintf(stderr,"[compat-check] indexed GPU color/depth pixels=%u mismatches=%u near=%u far=%u background=%u fixture=%d %s\n",
            GEOMETRY_SIZE*GEOMETRY_SIZE,mismatches,foreground,far_surface,background,
            fixture_ok,ok ? "PASS" : "FAIL");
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
