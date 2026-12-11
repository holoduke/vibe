#pragma once
// WHICH LEVELS OF THE BAKED GROUND ARE KEPT WHILE FLYING (2026-12-11; terrain_bake.cpp, tests/test_bake_levels.cpp).
// No engine types.
//
// The baked ground texture keeps `levels` square pictures round the camera, level l with texels of texel0 x 2^l, each
// following the camera: a level's new strips are drawn as it moves, `size` texels long. Level l is read for ground
// about t0 x 2^l from the eye (a texel a pixel there), blended with the next.
//
// Measured (2026-12-11, a flight at 400 m/s - a jet with its afterburner lit - with the owner's settings): every level
// was kept from level 2 up at every height - over 100 million texels a second of the whole ground material, more
// than the GPU has: the pass took 15 - 23 ms of every frame from 130 m to 2 km up, with frames of 50 - 75 ms (the
// cost goes with the speed: half of it at 200 m/s). Two rules, both about levels nobody reads or sees:
//   * HEIGHT: ground nearer than the eye's height over it is not on screen, so a level made for less than half that
//     distance is never read (one level of margin: the ground ahead may rise).
//   * SPEED, in the air: the strips of level l and all coarser ones are about 4 x size x v / (texel0 x 2^l) texels a
//     second; the finest level kept is the one that holds this under `rate`. What is given up is ground detail finer
//     than the craft's own motion smears.
// A level left out is not drawn; the terrain pass reads the next one in use (terrain_rm_bake.glsl g_bake_lmin).

#include <algorithm>
#include <cmath>

namespace vibe::bake_levels {

struct In {
    float h = 0.0f;             // the eye over the ground or the water under it, metres
    float speed = 0.0f;         // over the ground, m/s
    float t0 = 3.2f;            // the distance level 0 is made for
    float texel0 = 0.0075f;     // level 0's texel, metres
    int   size = 2048;          // a level's side in texels
    int   levels = 10;
    float rate = 8.0e6f;        // texels a second the strips may cost in the air (5 - 7 ns each: about 5 % of the GPU)
};

constexpr float kFlyingH = 30.0f;       // higher than this over the ground is flying (a car's jump is not)

inline bool flying(float h) { return h > kFlyingH; }

// The first level worth keeping for this height and speed (0: all of them).
inline int first_level(const In& in) {
    if (!flying(in.h)) return 0;
    const int top = std::max(in.levels - 1, 0);
    const int by_h = int(std::floor(std::log2(std::max(in.h / std::max(in.t0, 1e-3f), 1.0f)))) - 1;
    const float need = 4.0f * float(in.size) * std::max(in.speed, 0.0f) / (std::max(in.rate, 1.0f) * in.texel0);
    const int by_v = need > 1.0f ? int(std::ceil(std::log2(need))) : 0;
    return std::clamp(std::max(by_h, by_v), 0, top);
}

// The same with a quarter of slack before a finer level comes back, so a height or speed at a step's edge does not
// fill and drop a level over and over. `cur`: the level in use now.
inline int next_first_level(int cur, const In& in) {
    const int now = first_level(in);
    if (now >= cur) return now;
    In slack = in;
    slack.h = in.h * 1.25f; slack.speed = in.speed * 1.25f;
    if (!flying(in.h)) slack.h = in.h;          // (landed: the fine levels come back at once)
    return std::min(cur, first_level(slack));
}

}  // namespace vibe::bake_levels
