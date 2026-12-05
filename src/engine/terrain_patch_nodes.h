#pragma once
// The patch terrain's quadtree nodes: their key, their lowest / highest ground, and the rules that keep
// sampling that ground off the frame thread (2026-12-05, "stall2"; docs/ARCHITECTURE.md "Video memory and
// RAM, and loading stalls"). Pure logic: vk_engine/terrain/terrain_patches.cpp uses it, tests/test_stream_budget.cpp
// tests it.
//
// A node's box was 5 x 5 samples of the CPU's ground, made on the frame thread the first time the node was
// looked at. Away from home that is the 9-octave world formula: a few hundred new nodes a frame in fast
// travel (and every node at once after a chart change) were the 20 - 130 ms `+terrain-patches` frames. Now:
//   * a node never seen is given its PARENT's box (the parent's samples plus its larger margin hold the
//     child's ground: a box that is too big only keeps a patch that could have been culled or splits a node
//     a little early - never a hole);
//   * its key is queued, and a worker samples the queue (jobs::run_long); the frame takes the results;
//   * the queue is also fed AHEAD of the camera: the same tree is walked from where the camera will be in
//     `kLeadS` seconds (no view test), so in steady travel the boxes are there before they are looked at.
//   * the top level (2 km nodes, at most a few dozen) is always sampled at once: it has no parent.
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace tpnodes {

struct Bounds { float lo, hi; };

inline uint64_t key(int level, int ix, int iz) {
    return (uint64_t(uint32_t(level)) << 56) ^ (uint64_t(uint32_t(ix) & 0xFFFFFFFu) << 28) ^ uint64_t(uint32_t(iz) & 0xFFFFFFFu);
}

// The margin a node's box gets over its samples: the CPU's ground is not the drawn one to the centimetre and
// the samples miss what lies between them.
inline float margin(float size) { return 2.5f + 0.2f * size; }

// 5 x 5 samples of `ground(x, z)` over the node (ix, iz) of side `size`, with the margin.
template <class G>
Bounds sample(const G& ground, int ix, int iz, float size) {
    float lo = 1e30f, hi = -1e30f;
    for (int j = 0; j <= 4; ++j)
        for (int i = 0; i <= 4; ++i) {
            const float h = ground((float(ix) + 0.25f * float(i)) * size, (float(iz) + 0.25f * float(j)) * size);
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const float m = margin(size);
    return { lo - m, hi + m };
}

// Where to walk the tree ahead from: the camera `lead_s` seconds on at its ground speed, at most `max_m` away.
// Standing (under 3 m/s) there is no lead: the point is the eye.
inline glm::vec3 lead_point(const glm::vec3& eye, const glm::vec3& vel, float lead_s, float max_m) {
    const glm::vec3 v(vel.x, 0.0f, vel.z);
    const float s = glm::length(v);
    if (!(s > 3.0f)) return eye;
    const float d = std::min(s * lead_s, max_m);
    return eye + v * (d / s);
}

constexpr float kLeadS    = 2.0f;     // seconds ahead the boxes are asked for
constexpr float kLeadMax  = 700.0f;   // m: at most this far (half the patches' reach)
constexpr int   kJobMax   = 512;      // nodes a worker job samples (it is started again while some are asked)

}  // namespace tpnodes
