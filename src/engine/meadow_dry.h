#pragma once
// DRY AREAS of the meadow (2026-12-04): the C++ twin of shaders/scene_ubo.glsl `meadow_dry_area` /
// `meadow_dry_tint` - keep the numbers in step. The owner: "random places with just slight different
// colours to make the impression of a dryer area ... a specific area, not random per grass item".
// Whole areas a hundred to a few hundred metres across, where the grass's blades and the ground under
// them are a little yellower and browner. Used by the tests (tests/test_meadow_dry.cpp: the share of
// the land that is dry, how smooth the field is, how small the tint is); the GPU has its own copy.
// No engine types.

#include <cmath>

namespace vibe::meadow_dry {

constexpr float kTile = 6400.0f;   // scene_ubo.glsl kTile

inline float h21(float x, float y) {                    // scene_ubo.glsl tile_h21
    auto fr = [](float v) { return v - std::floor(v); };
    float p0 = fr(x * 0.1031f), p1 = fr(y * 0.1031f), p2 = fr(x * 0.1031f);
    const float d = p0 * (p1 + 19.19f) + p1 * (p2 + 19.19f) + p2 * (p0 + 19.19f);
    p0 += d; p1 += d; p2 += d;
    return fr((p0 + p1) * p2);
}
inline float wrap(float id, float n) { return id - n * std::floor(id / n + 0.5f); }
inline float tile_noise2(float x, float z, float k, float ox, float oz) {    // scene_ubo.glsl tile_noise2
    const float n = std::fmax(std::round(kTile * k), 1.0f);
    const float px = x * (n / kTile) + ox, pz = z * (n / kTile) + oz;
    const float ix = std::floor(px), iz = std::floor(pz), fx = px - ix, fz = pz - iz;
    const float ux = fx * fx * (3.0f - 2.0f * fx), uz = fz * fz * (3.0f - 2.0f * fz);
    const float x0 = wrap(ix, n), z0 = wrap(iz, n), x1 = wrap(ix + 1.0f, n), z1 = wrap(iz + 1.0f, n);
    const float a = h21(x0, z0), b = h21(x1, z0), c = h21(x0, z1), d = h21(x1, z1);
    return a + (b - a) * ux + (c - a) * uz + (a - b - c + d) * ux * uz;
}
inline float smoothstep(float e0, float e1, float x) {
    const float t = std::fmin(std::fmax((x - e0) / (e1 - e0), 0.0f), 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 0 (the usual green) .. 1 (the middle of a dry area) at world (x, z).
inline float area(float x, float z) {
    const float wx = tile_noise2(x, z, 1.0f / 520.0f, 3.0f, 3.0f) - 0.5f;
    const float wz = tile_noise2(x, z, 1.0f / 520.0f, 11.0f, 11.0f) - 0.5f;
    const float px = x + wx * 160.0f, pz = z + wz * 160.0f;
    const float n = tile_noise2(px, pz, 1.0f / 240.0f, 71.0f, 71.0f) * 0.7f + tile_noise2(px, pz, 1.0f / 95.0f, 23.0f, 23.0f) * 0.3f;
    return smoothstep(0.53f, 0.72f, n);
}

// The tint of a dry area of strength a on a colour (linear rgb).
struct Rgb { float r, g, b; };
inline Rgb tint(Rgb c, float a) {
    const float k = 0.30f * a;
    return { c.r * (1.0f + 0.35f * k), c.g * (1.0f + 0.03f * k), c.b * (1.0f - 0.32f * k) };
}

} // namespace vibe::meadow_dry
