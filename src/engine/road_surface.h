#pragma once
// road_surface.h - the rules of a road's surface that the CPU and the ground shader share
// (2026-12-03). Pure functions, no engine state: tests/test_road_surface.cpp.
//
//   * verge_edge      where a road's gravel shoulder ends and the land's cover begins - NOT a
//                     ruled line 8 m out: broad here, the grass up to the asphalt there.
//                     Shader twin: terrain_rm_main_ground.glsl `hw_vout` (keep in step). The grass
//                     is cut by the same number (veg_stream.cpp, terrain_textures.cpp), so blades
//                     stand where the shader draws the land and not on the gravel.
//   * dirt_apron      a dirt road's mouth on a highway (highway.h Junction kDirtMouth): the
//                     highway's asphalt runs a few metres into the mouth (an apron) and the dirt
//                     road's earth begins on it, ragged. Shader twin: terrain_rm_noise_road.glsl
//                     `rm_jn_dirt_apron` - the shader adds noise to the edge, this is its middle.
//   * graze_cos       the cosine a LOW lamp lights the ground by (a car's head lamps 40 m ahead
//                     meet the road at 1 degree): the surface's own cosine with the fine relief
//                     as a soft, bounded modulation. Shader twin: terrain_rm_main_gi.glsl,
//                     "LIGHT THAT GRAZES THE GROUND".

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::road_surface {

// (scene_ubo.glsl tile_h21 / tile_wrap / tile_noise2: value noise that repeats once a 6400 m tile)
inline float tile_h21(glm::vec2 p) {
    glm::vec3 p3 = glm::fract(glm::vec3(p.x, p.y, p.x) * 0.1031f);
    p3 += glm::dot(p3, glm::vec3(p3.y, p3.z, p3.x) + 19.19f);
    return glm::fract((p3.x + p3.y) * p3.z);
}
inline float tile_noise2(glm::vec2 wp, float k, glm::vec2 off) {
    constexpr float kTile = 6400.0f;
    const float n = (std::max)(std::round(kTile * k), 1.0f);
    const glm::vec2 p = wp * (n / kTile) + off;
    const glm::vec2 i = glm::floor(p), f = p - i;
    const glm::vec2 u = f * f * (3.0f - 2.0f * f);
    const auto wrap = [n](glm::vec2 id) { return id - n * glm::floor(id / n + 0.5f); };
    const glm::vec2 i0 = wrap(i), i1 = wrap(i + 1.0f);
    const float a = tile_h21(i0), b = tile_h21(glm::vec2(i1.x, i0.y)), c = tile_h21(glm::vec2(i0.x, i1.y)), d = tile_h21(i1);
    return a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y;
}

// The verge's outer edge at (x, z), in a road's own measure (5.5 = the asphalt's edge on any
// road, 8 = where the level shelf ends): between kVergeMin and kVergeMax, changing over some
// 9 m along the road, with a second, shorter wave on it.
constexpr float kVergeMin = 6.2f, kVergeMax = 9.2f;
inline float verge_edge(float x, float z) {
    const glm::vec2 wp(x, z);
    const float a = tile_noise2(wp, 0.11f, glm::vec2(13.0f)), b = tile_noise2(wp, 0.37f, glm::vec2(29.0f));
    const float w = std::clamp(0.72f * a * a * (3.0f - 2.0f * a) + 0.28f * b, 0.0f, 1.0f);
    return kVergeMin + (kVergeMax - kVergeMin) * w;
}

// A dirt road's mouth: the asphalt's share `e` metres beyond the highway's asphalt edge (1 on
// the highway, 0 where the dirt road is all earth). kDirtApron: where it is half.
constexpr float kDirtApron0 = 3.0f, kDirtApron1 = 5.5f, kDirtApron = 0.5f * (kDirtApron0 + kDirtApron1);
inline float dirt_apron(float e) {
    const float t = std::clamp((e - kDirtApron0) / (kDirtApron1 - kDirtApron0), 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

// The cosine a local lamp lights the ground by. ndl_fine: the fine normal's (scans, stones,
// the bake's texel normal), ndl_macro: the surface's without them, t: metres from the eye.
// High over the ground (macro cosine 0.45 and up) and near, the fine normal as it is; low,
// the macro cosine times (1 +- 0.30 at most), the modulation gone by 70 m.
inline float graze_cos(float ndl_fine, float ndl_macro, float t) {
    const auto ss = [](float a, float b, float x) { const float v = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return v * v * (3.0f - 2.0f * v); };
    const float w_fine = ss(0.08f, 0.45f, ndl_macro) * (1.0f - ss(40.0f, 160.0f, t));
    const float rel = std::clamp((ndl_fine - ndl_macro) / ((std::max)(ndl_macro, 0.0f) + 0.06f), -1.0f, 1.0f);
    const float low = ndl_macro > 0.0f ? ndl_macro * (1.0f + 0.30f * (1.0f - ss(25.0f, 70.0f, t)) * rel) : ndl_macro;
    return low + (ndl_fine - low) * w_fine;
}

}  // namespace vibe::road_surface
