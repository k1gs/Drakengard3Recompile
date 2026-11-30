// RSX compares the stored depth against the projection reference before filtering.
float4 port_shadow_compare(float4 depths, float reference, uint state)
{
    float scale = (state & 8u) ? 65535.0f : 16777215.0f;
    uint4 stored = (uint4)round(saturate(depths) * scale);
    uint refDepth = (uint)round(saturate(reference) * scale);
    switch (state & 7u) {
        case 1: return (float4)(stored < refDepth);
        case 2: return (float4)(stored == refDepth);
        case 3: return (float4)(stored <= refDepth);
        case 4: return (float4)(stored > refDepth);
        case 5: return (float4)(stored != refDepth);
        case 6: return (float4)(stored >= refDepth);
        case 7: return 1.0f;
        default: return 0.0f;
    }
}
// The bound snapshot contains one mip. LOD can still select the minification
// or magnification filter. Gather preserves the sampler's wrap and border.
float4 port_shadow_lookup(Texture2D<float4> tex, SamplerState samp, float4 coord,
                          uint state, bool projected, bool explicitLod, float lodOrBias)
{
    uint w, h;
    tex.GetDimensions(w, h);
    float2 size = float2(w, h);
    float3 position = projected ? coord.xyz / coord.w : coord.xyz;
    float2 uv = (state & 64u) ? position.xy / size : position.xy;
    float2 texel = uv * size - 0.5f;
    float2 weight = frac(texel);
    float2 gatherUV = (floor(texel) + 1.0f) / size;
    float4 coverage = port_shadow_compare(tex.GatherRed(samp, gatherUV), position.z, state);
    bool linearFilter = (state & 16u) != 0;
    if (linearFilter != ((state & 32u) != 0)) {
        float lod = explicitLod ? lodOrBias : tex.CalculateLevelOfDetailUnclamped(samp, uv) + lodOrBias;
        if (lod > 0.0f) linearFilter = !linearFilter;
    }
    if (!linearFilter) weight = step(0.5f, weight);
    // GatherRed returns bottom-left, bottom-right, top-right, top-left.
    return lerp(lerp(coverage.w, coverage.z, weight.x),
                lerp(coverage.x, coverage.y, weight.x), weight.y);
}
