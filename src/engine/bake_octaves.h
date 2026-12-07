#pragma once
// WHAT THE CAMERA'S HEIGHT CHANGES IN THE BAKED GROUND (2026-12-07, the engine round; docs/ARCHITECTURE.md
// "The engine round"). No engine types: tests/test_bake_octaves.cpp.
//
// The formula's detail distances grow with the camera's height over the water (world_render.cpp rm_air_lod_k_: 1 at
// 80 m, 41 at 350 m). The baked ground texture (terrain_bake.cpp, shaders/terrain_rm_bake.glsl) is made with them, so
// the bake's signature had the height factor in it, in 11 steps - and every step threw all ten levels away: flying
// between 90 and 350 m nearly every hitch was the bake made again (74 times on one low flight).
//
// But the factor reaches the bake's pictures ONLY through the number of octaves each level is made with: every
// level is made standing over the ground at ONE distance (t0 x 2^level), and there the shader takes
//   lod_f = smoothstep(near k, far k, t),   octaves = full - lod_f (full - min),
// capped by what a pixel resolves at that distance (the height: 1.5 px, terrainM_lod; the normal: the setting
// "normal detail limit", terrainB_*), and the far normal (screen derivatives) beyond far k. Those are the KEY: the
// octave counts of every level in whole octaves and the far-normal switch: a level whose key moves is drawn again IN
// PLACE, a sixteenth of it a frame, and read all the while (terrain_bake.cpp). With the owner's distances (136 / 2000
// m) the pixel's cap is below the distance rule for the height at every baked distance but the last level's, and the
// normal (no detail limit set) changes on the three far levels only: a climb redraws those, the near seven never.
// With short distances (a low quality row) it changes where it really changes the pictures.
// Keep in step with shaders/terrain_rm_heightfield.glsl terrainM_lod / terrainB_lod_pw / terrainB_slope and
// terrain_rm_shading_helpers.glsl (t > pc.emissive.z).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace vibe::bake_octaves {

struct In {
    float k = 1.0f;                     // the height factor (rm_air_lod_k_)
    float near_m = 136.0f, far_m = 2000.0f;     // terrain_raymarch_lod_near_m / _far_m
    int   octaves = 18, normal_octaves = 18, min_octaves = 5;
    float t0 = 3.2f;                    // the distance level 0 is made for (terrain_bake.cpp S.t0)
    float pixel = 1.0f / 720.0f;        // scene.viewport.w: 1 / the render height
    float normal_px = 0.0f;             // scene.rm_perf.w: the normal's detail limit in pixels (0: none)
};

template <int Levels>
std::array<int16_t, 3 * Levels> key(const In& in) {
    std::array<int16_t, 3 * Levels> out{};
    const auto smooth = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    const float k = std::max(in.k, 1.0f);
    const float ey = std::max(1.0f, in.near_m * k), ez = std::max(in.near_m * k + 1.0f, in.far_m * k);      // (pc.emissive.y, .z: terrain_bake.cpp)
    const int full_h = std::clamp(in.octaves, 4, 24), full_n = std::clamp(in.normal_octaves, 4, 32);
    const float mset = float(std::clamp(in.min_octaves, 2, 8));
    for (int l = 0; l < Levels; ++l) {
        const float t = in.t0 * float(1 << l);
        const float lod_f = smooth(ey, ez, t);
        const float fp = std::max(t, 1.0f) * 1.68f * in.pixel;
        const float min_h = std::max(2.0f, std::min(float(full_h), mset));
        float oh = float(full_h) - lod_f * (float(full_h) - min_h);
        oh = std::min(oh, std::max(std::log2(333.333f / (1.5f * fp)) + 1.0f, min_h));
        const float min_n = std::max(2.0f, std::min(float(full_n), mset));
        float on = float(full_n) - lod_f * (float(full_n) - min_n);
        if (in.normal_px > 0.0f) on = std::min(on, std::max(std::log2(333.333f / (in.normal_px * fp)) + 1.0f, min_n));
        out[size_t(3 * l)]     = int16_t(std::lround(oh));
        out[size_t(3 * l + 1)] = int16_t(std::lround(on));
        out[size_t(3 * l + 2)] = int16_t(t > ez ? 1 : 0);
    }
    return out;
}

}  // namespace vibe::bake_octaves
