#pragma once
// A shot's sparks, sized by what was struck and how hard (2026-12-04, the owner: "sparks of shooting are
// sometimes too big. make it more realistic"). Header only, no engine types: the numbers are tested
// (tests/test_impact_sparks.cpp, tag [sparks]); combat.cpp turns them into a GPU particle burst.
//
// What a real bullet strike throws: fragments of the jacket and the target, heated by the blow, a few tenths
// of a millimetre to a millimetre across, glowing for a tenth to a third of a second while drag slows them from
// some metres a second. Seen, a fleck is a short streak that glows a little wider than it is (2 - 4 mm), never a
// ball of light: on steel a fan of ten or so; on stone and concrete a handful, most of the blow going into dust
// and chips; on earth, wood or glass none (the earth's chips and dust are their own burst in combat.cpp).
// Before: the same 45 flecks (2 x 14 x the setting spark_scale 1.63) for every strike, at 15 m/s with two of
// 38 m/s that lived a second, drawn as a 1/30 s exposure (0.5 m and 1.3 m streaks), and a fleck too thin for
// a pixel drawn a pixel wide at no less than 15 % of its glow - far away a strike was a burst of 45 bright
// stripes as wide as a hand (shaders/gpu_particles.vert: now its true share of the pixel, a 1/60 s exposure).
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::impact_sparks {

enum class Mat : uint8_t { Earth = 0, Stone = 1, Metal = 2, Wood = 3, Glass = 4 };

struct Spec {
    int   count = 0;        // ordinary flecks
    int   fast = 0;         // the odd one that leaves faster and lives a little longer
    float speed = 0.0f;     // m/s, along the spray's axis (before the cone and the jitter)
    float radius = 0.0f;    // m: how wide its glow is drawn (half of it)
    float life = 0.0f;      // s
};

// `hit_speed`: how fast the round struck (m/s; the game's bolts are faster than a real rifle's 900, so it only
// scales within limits); `head_on`: 1 square to the surface, 0 grazing (a grazing strike throws its flecks
// further along, fewer of them); `scale`: the setting spark_scale (more or fewer flecks - not faster, not bigger).
inline Spec of(Mat m, float hit_speed, float head_on, float scale = 1.0f) {
    Spec s;
    if (m == Mat::Earth || m == Mat::Wood || m == Mat::Glass) return s;      // (no sparks: dust, splinters, shards)
    const float e = std::clamp(hit_speed / 900.0f, 0.6f, 1.25f);          // (the blow's share of a rifle round's)
    const float h = std::clamp(head_on, 0.0f, 1.0f);
    const float sc = std::clamp(scale, 0.05f, 3.0f);
    const bool metal = m == Mat::Metal;
    const float base = metal ? 10.0f : 4.0f;
    s.count  = std::clamp(int(std::lround(base * e * sc * (0.7f + 0.3f * h))), metal ? 3 : 1, metal ? 14 : 6);
    s.fast   = metal ? 1 : 0;
    s.speed  = (metal ? 7.0f : 5.0f) * (1.0f - 0.35f * h) * std::sqrt(e);
    s.radius = metal ? 0.0016f : 0.0012f;
    s.life   = metal ? 0.30f : 0.18f;
    return s;
}

// The longest a fleck is drawn (m): its speed over the exposure, plus its width at both ends.
constexpr float kShutter = 1.0f / 60.0f;      // (shaders/gpu_particles.vert: the same for K_SPARK)
inline float streak_length(float speed, float radius) { return speed * kShutter + 2.0f * radius; }

}  // namespace vibe::impact_sparks
