/* The input layout keeps its original ATTRn offsets. Reflect the DXBC actually
 * passed to the PSO, including any diagnostic shader edits made before compilation. */
#include <d3d12shader.h>

typedef struct { float v[4]; } VPSlot;

typedef struct {
    u16 attributes;
    u8 lanes[16];
    u8 slots[16];
    u8 slot_count, lane_count;
    int known;
} PortVertexInputs;

static const PortVertexInputs port_unknown_vertex_inputs = {0};

static void port_finish_vertex_inputs(PortVertexInputs* inputs)
{
    for (unsigned attr = 0; attr < 16; ++attr) {
        unsigned lanes = inputs->lanes[attr];
        if (!lanes) continue;
        inputs->attributes |= (u16)(1u << attr);
        inputs->slots[inputs->slot_count++] = (u8)attr;
        for (; lanes; lanes &= lanes - 1) ++inputs->lane_count;
    }
    inputs->known = 1;
}

static PortVertexInputs port_reflect_vertex_inputs(ID3DBlob* shader)
{
    if (!shader) return port_unknown_vertex_inputs;
    ID3D12ShaderReflection* reflection = NULL;
    if (FAILED(D3DReflect(shader->lpVtbl->GetBufferPointer(shader),
                          shader->lpVtbl->GetBufferSize(shader),
                          &IID_ID3D12ShaderReflection, (void**)&reflection)))
        return port_unknown_vertex_inputs;

    PortVertexInputs inputs = {0};
    D3D12_SHADER_DESC desc;
    int valid = SUCCEEDED(reflection->lpVtbl->GetDesc(reflection, &desc)) &&
                D3D12_SHVER_GET_TYPE(desc.Version) == D3D12_SHVER_VERTEX_SHADER;
    for (UINT i = 0; valid && i < desc.InputParameters; ++i) {
        D3D12_SIGNATURE_PARAMETER_DESC p;
        if (FAILED(reflection->lpVtbl->GetInputParameterDesc(reflection, i, &p))) {
            valid = 0;
            break;
        }
        if (p.SystemValueType == D3D_NAME_VERTEX_ID || p.SystemValueType == D3D_NAME_INSTANCE_ID)
            continue;
        valid = p.SystemValueType == D3D_NAME_UNDEFINED && p.SemanticName &&
                !_stricmp(p.SemanticName, "ATTR") && p.SemanticIndex < 16 &&
                p.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 && p.Mask == 0xf &&
                !(p.ReadWriteMask & ~p.Mask);
        if (valid) inputs.lanes[p.SemanticIndex] |= p.ReadWriteMask;
    }
    reflection->lpVtbl->Release(reflection);
    if (!valid) return port_unknown_vertex_inputs;
    port_finish_vertex_inputs(&inputs);
    return inputs;
}

/* At record time either a guest-FP pipeline or the primary pipeline can win.
 * Their compiled vertex programs may read different attributes. */
static PortVertexInputs port_union_vertex_inputs(const PortVertexInputs* draw, const PortVertexInputs* primary)
{
    if (!draw->known || !primary->known) return port_unknown_vertex_inputs;
    PortVertexInputs both = {0};
    for (unsigned i = 0; i < 16; ++i) both.lanes[i] = draw->lanes[i] | primary->lanes[i];
    port_finish_vertex_inputs(&both);
    return both;
}

static u16 port_vertex_attribute_mask(const PortVertexInputs* inputs)
{
    return inputs && inputs->known ? inputs->attributes : UINT16_MAX;
}

/* Active ATTRn still lives at n * 16. An unused declaration can alias slot 0
 * so the input layout also fits a view trimmed after its last live slot. */
static unsigned port_vertex_element_offset(const PortVertexInputs* inputs, unsigned attr)
{
    return (port_vertex_attribute_mask(inputs) & (1u << attr)) ? attr * sizeof(VPSlot) : 0;
}

static unsigned port_vertex_stride_slots(const PortVertexInputs* inputs)
{
    if (!inputs || !inputs->known) return 16;
    return inputs->slot_count ? inputs->slots[inputs->slot_count - 1] + 1 : 1;
}

static void port_store_vertex_inputs(VPSlot* dst, const VPSlot* src, const PortVertexInputs* inputs)
{
    u16 mask = port_vertex_attribute_mask(inputs);
    if (mask == 1) {
        *dst = *src;
        return;
    }
    if (mask == UINT16_MAX) {
        memcpy(dst, src, 16 * sizeof(*src));
        return;
    }
    for (unsigned i = 0; i < inputs->slot_count; ++i) {
        unsigned attr = inputs->slots[i];
        memcpy(dst + attr, src + attr, sizeof(*src));
    }
}
