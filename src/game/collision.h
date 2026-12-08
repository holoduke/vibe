#pragma once

#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace vibe::collision {

struct AABB {
    glm::vec3 min;
    glm::vec3 max;
    // 1 = the box round something ROUND (a boulder, a tree trunk): the player's walker meets the
    // upright capsule inside it instead (tri_collision.h round_in_box; props.cpp
    // rebuild_tick_aabbs). Everything else (cars, NPCs, physics) still sees the box.
    unsigned char round = 0;
};

bool aabb_overlap(const AABB& a, const AABB& b);
AABB aabb_translate(const AABB& a, glm::vec3 d);

// The segment a..b against the box mn..mx: true and t_hit (0..1 along it, 0 when a is inside) when
// it meets the box. (One copy for the bolts against players - multiplayer.cpp - and NPCs - npc_world.cpp.)
inline bool segment_aabb(glm::vec3 a, glm::vec3 b, glm::vec3 mn, glm::vec3 mx, float& t_hit) {
    const glm::vec3 d = b - a;
    float t0 = 0.0f, t1 = 1.0f;
    for (int k = 0; k < 3; ++k) {
        if (std::abs(d[k]) < 1e-7f) { if (a[k] < mn[k] || a[k] > mx[k]) return false; continue; }
        float u0 = (mn[k] - a[k]) / d[k], u1 = (mx[k] - a[k]) / d[k];
        if (u0 > u1) std::swap(u0, u1);
        t0 = std::max(t0, u0); t1 = std::min(t1, u1);
        if (t0 > t1) return false;
    }
    t_hit = t0;
    return true;
}

struct SweepResult {
    bool hit;
    float t;          // contact time in [0,1] along the displacement
    glm::vec3 normal; // surface normal of the static box at point of contact
};

// Swept AABB-vs-AABB. Treats `moving` as displaced by `displacement` over t in [0,1]
// and finds the first time it touches `fixed`. Initial overlap is reported as
// {hit=false, t=1, normal=0} — the caller should resolve penetration separately.
SweepResult sweep_aabb(const AABB& moving, glm::vec3 displacement, const AABB& fixed);

struct MoveResult {
    glm::vec3 position;
    glm::vec3 velocity;
    bool grounded;
    // Vertical distance the auto step-up logic boosted us this frame, in
    // metres. 0 when no step occurred. The renderer subtracts a decaying
    // copy of this from the eye height so a flight of stairs reads as a
    // smooth ramp rather than a per-step zigsaw.
    float step_amount;
};

// Slide-move: given a player AABB at `position`, attempt to move by `velocity * dt`
// against a list of AABBs, sliding along contact planes. Up to `max_iterations`
// slide iterations.
//
// `static_count` is the number of leading entries in `world` that are STATIC
// (level brushes / stairs). Auto step-up is only permitted over static
// obstacles — stepping onto a dynamic crate would let the player walk
// through pushable boxes. The default of npos treats every entry as static
// (back-compat for the test suite).
MoveResult slide_move(const AABB& player, glm::vec3 position, glm::vec3 velocity,
                      std::span<const AABB> world, float dt,
                      int max_iterations = 4,
                      size_t static_count = static_cast<size_t>(-1));

// STEP DOWN (2026-12-08, stairs): the floor a walker comes down onto after walking off a tread - the
// player's box at `position` swept straight down by at most `max_drop`; the distance to the first face
// that is a floor (normal up), or -1 when there is none that near (then he falls). Walking DOWN a flight
// of box treads was a fall off every tread (a hop and a landing each 0.3 m); with this he goes down it as
// he goes up it, one step at a time (player.cpp), and the eye eases over the steps (game/step_ease.h).
float step_down(const AABB& player, glm::vec3 position, std::span<const AABB> world, float max_drop);

} // namespace vibe::collision
