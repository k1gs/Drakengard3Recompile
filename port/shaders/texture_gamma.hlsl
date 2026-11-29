// SET_TEXTURE_ADDRESS enables sRGB decoding independently on the sampled lanes.
float4 port_gamma_sample(float4 value, uint mask)
{
    // The mask is constant across a draw. Keep raw samples off the power path.
    [branch] if (mask != 0u) {
        float4 decoded = value <= 0.04045f ? value / 12.92f
                                           : pow((value + 0.055f) / 1.055f, 2.4f);
        value = (mask & uint4(1u, 2u, 4u, 8u)) != 0u ? decoded : value;
    }
    return value;
}
