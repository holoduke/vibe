// The visibility pass's rules, in C++ (2026-12-05; vk_engine/render/light_vis.cpp, docs/ARCHITECTURE.md
// "The visibility pass"). The shaders' text is shaders/light_vis_common.glsl - KEEP THE TWO IN STEP.
// Here so that the rules can be unit-tested (tests/test_light_vis_rule.cpp, tag [lightvis]) and so that
// the engine sizes its tile list by the same numbers the shaders index it with.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::lv {

// scene.lp_flags.x bits
constexpr int kOn      = 2048;       // the lighting pass takes its sun shadow / occlusion from the pass's pictures
constexpr int kQuarter = 16384;      // one pixel of each 2 x 2 is traced a frame
constexpr int kSet1    = 32768;      // this frame's pictures are the second pair

// A pixel the deferred pass lights with rays (1 solid, 2 wood / leaf cards, 3 the mesh ground, 4 skin,
// 9 hair, 10 an eye, 11 cloth, 12 / 13 car paint, 14 a sign's face, 15 brushed metal, 16 asphalt on a mesh).
// 0 is "nothing written", 5..8 are self-lit or lit by their own pass (8: the raymarched ground).
constexpr bool lit_material(int m) { return (m >= 1 && m <= 4) || (m >= 9 && m <= 16); }
constexpr bool lit_pixel(int m, float albedo_sum, float z_std) {
    return z_std < 0.9999999f && lit_material(m) && albedo_sum >= 1e-4f;
}

// The pixel of every 2 x 2 block that is traced in frame f.
struct Px { int x, y; };
constexpr Px   phase(int f) { return { f & 1, (f >> 1) & 1 }; }
constexpr bool traced(Px p, int f) { return (p.x & 1) == phase(f).x && (p.y & 1) == phase(f).y; }
// The traced pixel at or before p on each axis (may be one pixel off the screen: -1).
constexpr Px   base(Px p, int f) { return { p.x - ((p.x - phase(f).x) & 1), p.y - ((p.y - phase(f).y) & 1) }; }

// Tiles: 8 x 8 pixels at the full rate, 16 x 16 at the quarter rate (8 x 8 traced pixels either way).
constexpr uint32_t kTileLit = 1u, kTileSun = 2u;
constexpr uint32_t kRow = 256u;      // a list is dispatched as rows of this many work groups
constexpr int  tile_shift(bool quarter) { return quarter ? 4 : 3; }
constexpr int  tiles_across(int pixels, int shift) { return (pixels + (1 << shift) - 1) >> shift; }
constexpr uint32_t tile_pack(int tx, int ty, uint32_t cls) { return uint32_t(tx) | (uint32_t(ty) << 12) | (cls << 24); }
constexpr int  tile_x(uint32_t e) { return int(e & 4095u); }
constexpr int  tile_y(uint32_t e) { return int((e >> 12) & 4095u); }
constexpr uint32_t tile_class(uint32_t e) { return e >> 24; }
// The class of a tile from what its pixels are: lit (any pixel the pass lights), sun (any of those the sun
// can reach: a leaf, or a normal not turned from the sun by more than the margin).
constexpr uint32_t pixel_class(bool lit, bool leafy, float n_dot_l, bool sun_on) {
    return !lit ? 0u : (kTileLit | ((sun_on && (leafy || n_dot_l > -0.2f)) ? kTileSun : 0u));
}
// The rows of work groups a list of n tiles needs.
constexpr uint32_t rows(uint32_t n) { return n == 0 ? 0u : (n - 1) / kRow + 1u; }
// The pixel a thread of the tracing step handles.
constexpr Px trace_pixel(int tx, int ty, int lx, int ly, bool quarter, int f) {
    return quarter ? Px{ tx * 16 + lx * 2 + phase(f).x, ty * 16 + ly * 2 + phase(f).y } : Px{ tx * 8 + lx, ty * 8 + ly };
}

// The key picture's stamp: the frame (mod 64) + 64 x the value's age in frames.
constexpr float kMaxAge = 6.0f;
inline float stamp(int frame, float age) { return float(frame & 63) + 64.0f * std::min(age, 15.0f); }
inline int   stamp_frame(float s) { return int(s + 0.5f) & 63; }
inline float stamp_age(float s) { return std::floor((s + 0.5f) / 64.0f); }

// May last frame's value at the reprojected place stand in for this pixel?
inline bool history_ok(float key_prev, float key_expected, int stamp_fr, int frame, float age, float n_dot, bool moving) {
    if (stamp_fr != ((frame - 1) & 63) || age >= kMaxAge) return false;
    if (!(key_prev > 0.0f)) return false;
    const float tol = moving ? 0.015f * key_expected + 0.03f : 0.03f * key_expected + 0.05f;
    return std::fabs(key_prev - key_expected) <= tol && n_dot >= 0.9f;
}
// A carried value is held between the least and the most of this frame's samples round the pixel.
inline float clamp_carried(float h, float mn, float mx) { return std::clamp(h, mn, mx); }
// The share of a carried value that is kept while its surface moves on the screen (pixels a frame).
inline float carry_share(float motion_px) {
    const float t = std::clamp((motion_px - 0.75f) / (2.5f - 0.75f), 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}
// The weight of one of this frame's samples for a pixel.
inline float join_w(float d_px, float d_s, float n_dot) {
    const float wz = std::exp(-std::fabs(d_s - d_px) / (0.02f * d_px + 0.05f));
    float c = std::max(n_dot, 0.0f); c *= c; c *= c;
    return wz * c * c;
}

} // namespace vibe::lv
