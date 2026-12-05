// NOT-A-NUMBER AND INFINITY, TOLD BY THEIR BITS (2026-12-05; "on the AMD PC many objects have a very
// bright glow around them").
//
// What clamp(), min() and max() return for a NaN is left open by GLSL and SPIR-V, and a compiler may
// assume finite maths and fold isnan() / isinf() away. One driver then hands back a bound, another the
// NaN - so a guard written as clamp(c, 0, cap) or `if (any(isnan(c)))` works on one GPU and lets the
// NaN through on another. In the bloom's first mip a NaN is spread by the 13 taps and the upsample's
// tent over a disc many pixels wide, and compose's min(bloom, 4) makes it the cap: a bright glow round
// whatever made it. The exponent bits cannot be folded away: all ones = NaN or infinity.
#ifndef FINITE_GLSL
#define FINITE_GLSL

bool non_finite(float x) { return (floatBitsToUint(x) & 0x7f800000u) == 0x7f800000u; }
bool non_finite(vec3 c) {
    uvec3 e = floatBitsToUint(c) & uvec3(0x7f800000u);
    return any(equal(e, uvec3(0x7f800000u)));
}
// A colour with any channel not a finite number becomes 0; else clamped to [0, cap].
vec3 finite_clamp(vec3 c, float cap) { return non_finite(c) ? vec3(0.0) : clamp(c, vec3(0.0), vec3(cap)); }

#endif
