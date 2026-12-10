#pragma once
// GRASS BY ALTITUDE (2026-12-06, the owner: "a bit more variation in grass colour depending how high we are.
// Near the snow border grass should be a bit more yellow. But not near rivers."). The C++ twin of
// shaders/scene_ubo.glsl snow_line_start / grass_alt_dry_k / grass_alt_tint - KEEP THE TWO IN STEP (the
// constants, the order of operations). The shaders colour the grass and the ground (terrain_rm_shading_helpers.glsl
// getMaterial: the ground near and far and its baked copy; scatter.vert / scatter.frag: every blade the GPU
// places - turf, far turf, long tufts, the meadow); this side is for the tests (tests/test_grass_colour.cpp,
// `[grasscolour]`).
//
// The rule: grass is lush low down and dries toward the snow - over the 32 m of height below a point 4 m under
// where the snow starts HERE (the ground's own snow line: 138 - 158 m by a slow noise, up to 16 m lower on a face
// turned north and as much higher on one turned south), the height shifted +- 7 m by a slow noise (190 m and
// 61 m) so that the change is no contour line. Within 10 m of the stream's line it stays fresh at any height
// (all of the dryness again from 42 m), and within 1.5 m over the lakes' and the river's level too.
// The tint: toward an olive straw of nearly the same brightness, half way at the most - "a bit".
#include <algorithm>
#include <cmath>

namespace vibe::grass_colour {

inline float saturate(float v) { return std::fmin(std::fmax(v, 0.0f), 1.0f); }
inline float smoothstep(float e0, float e1, float x) {
    const float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

constexpr float kBandTop = 4.0f;        // the grass is at its driest this far under the snow's start (m of height)
constexpr float kBandFoot = 36.0f;      // ... and wholly lush this far under it
constexpr float kWobble = 14.0f;        // the slow noise shifts the height by +- half of this
constexpr float kStreamNear = 10.0f, kStreamFar = 42.0f;      // fresh within / all of the dryness from (m from the stream's line)
constexpr float kWaterNear = 1.5f, kWaterFar = 7.0f;          // the same over the water's level (m of height)
constexpr float kMix = 0.50f;           // how far the driest grass goes toward the straw

// THE SUMMER SNOW LINE (2026-12-10, agent "terr2"; shaders/snow_line.glsl - KEEP IN STEP): one rule for every
// consumer. Where the snow starts on ground whose slow snow noise is `nz` (0..1; a mesh asks with 0.5) and whose
// normal's z is `nor_z` (+z = south, toward the midday sun), and how much lies at height y: soft by height over
// kSnowBand. The airfield (67 - 76 m), the hills beside it (heath to 122 m), the coast and the low country are under
// it; home's high ridges (to ~185 m) and the far ranges carry summer snow.
constexpr float kSnowLine = 158.0f, kSnowNoise = 20.0f, kSnowBand = 20.0f, kSnowLowest = 122.0f;
inline float snow_line_start(float nz, float nor_z) { return kSnowLine - kSnowNoise * nz + std::clamp(nor_z * 30.0f, -16.0f, 16.0f); }
inline float snow_summer(float y, float nz, float nor_z) { const float s = snow_line_start(nz, nor_z); return smoothstep(s, s + kSnowBand, y); }

// The dryness 0..1 of grass at height y where the snow starts at `line`; `wob` 0..1 the slow noise there,
// `stream_d` the metres to the stream's line, `over_water` the height over the water's level.
inline float alt_dry(float y, float line, float wob, float stream_d, float over_water) {
    float d = smoothstep(line - kBandFoot, line - kBandTop, y + (wob - 0.5f) * kWobble);
    d *= smoothstep(kStreamNear, kStreamFar, stream_d);
    d *= smoothstep(kWaterNear, kWaterFar, over_water);
    return d;
}

struct Rgb { float r, g, b; };
inline float luminance(Rgb c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }
// The colour of grass of dryness d.
inline Rgb alt_tint(Rgb c, float d) {
    const float gl = luminance(c), k = kMix * saturate(d);
    return { c.r + (gl * 1.30f - c.r) * k, c.g + (gl * 1.08f - c.g) * k, c.b + (gl * 0.50f - c.b) * k };
}

} // namespace vibe::grass_colour
