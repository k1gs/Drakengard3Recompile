// Convert each destination lane to binary16 with round-to-nearest-even.
// SM5 f32tof16 truncates, including finite overflow on the tested hardware.
float4 rsx_round_half(float4 value)
{
    uint4 bits = asuint(value);
    uint4 magnitude = bits & 0x7fffffffu;
    uint4 exponent = magnitude >> 23;
    uint4 significand = (magnitude & 0x7fffffu) | 0x800000u;

    // Below the smallest normal half, each exponent uses one fewer mantissa bit.
    uint4 shift = 126u - clamp(exponent, 102u, 113u);
    uint4 halfway = 1u << (shift - 1u);
    uint4 least_bit = (significand >> shift) & 1u;
    uint4 rounded = (significand + halfway - 1u + least_bit) >> shift;
    uint4 half_bits = rounded + ((max(exponent, 113u) - 113u) << 10);
    half_bits = exponent < 102u ? 0u : min(half_bits, 0x7c00u);
    uint4 widened = asuint(f16tof32(half_bits | ((bits >> 16) & 0x8000u)));
    // f16tof32 can canonicalize NaNs. Keep the sign and surviving payload bits.
    uint4 quiet_nan = (bits & 0xffffe000u) | 0x00400000u;
    return asfloat(magnitude > 0x7f800000u ? quiet_nan : widened);
}
