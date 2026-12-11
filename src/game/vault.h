#pragma once
// VAULTING OVER A LOW OBSTACLE (2026-12-11, agent "mbricks2"; docs/animation/motionbricks.md section 6c).
// The game had no vault: a waist-high box was jumped (1.45 m straight up) or walked round. Now running into one with the
// sprint key held, or pressing jump while running at it, takes the body over it on a fixed path: on at the pace it ran,
// the feet lifted over the box's top while the body is over it, down on the far side, and the run goes on. The path is
// the CONTROLLER's (the camera follows it, collision is off while it lasts - the way was checked clear when it began);
// the body's motion over it is the animation's (MotionBricks gets the vault's target poses: anim/mbricks_planner.h).
//   What counts: an axis-aligned level box ahead in the way the body runs, its top 0.50 - 1.20 m over the feet, its depth
//   along the way under 1.5 m, standing on the ground (no gap under it to pass), nothing above it in the body's way,
//   nothing on the far side where the body comes down, and its near face 1.6 - 6.0 m ahead: the motion needs about
//   0.85 s before the crossing to get there (a call of the model writes 0.6 s at least), so a box right in front is
//   jumped as before. Pure functions: tests/test_vault.cpp ([vault]).

#include "game/collision.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace vibe::game {

struct VaultPlan {
    bool  active = false;
    int   seq = 0;                    // counts vaults (the animation sees a new one)
    glm::vec3 from{0.0f};             // the body's centre (AABB centre) when it began
    glm::vec2 dir{0.0f, -1.0f};       // the way, unit, horizontal (x, z)
    float near_d = 0.0f, far_d = 0.0f;   // the box's near and far face along the way, from `from` (centre to face)
    float top = 0.0f;                 // the box's top over the feet at `from` (m)
    float speed = 4.0f;               // m/s along the way, all through
    float t = 0.0f;                   // seconds since it began
    float ramp() const { return std::max(kLift - kHalf, 0.25f * speed); }      // the rise and the fall, m of the way (a quarter of a second at least)
    float duration() const { return (far_d + kHalf + ramp() + 0.3f) / speed; }      // (down, then 0.3 m on the ground)
    float cross_time() const { return 0.5f * (near_d + far_d) / speed; }      // the body over the box's middle
    static constexpr float kHalf = 0.3f;        // the body's half width (Player::kHalfExtents.x)
    static constexpr float kLift = 0.9f;        // the feet leave the ground this far before the near face (centre), come down as far past the far one
    static constexpr float kClear = 0.08f;      // the feet this much over the top
};

struct VaultRules {
    float min_top = 0.50f, max_top = 1.20f;     // the top over the feet (from just over a step - collision.cpp kStepHeight 0.45: the plaza's planters stand 0.55 m over its paving, at 0.60 they stopped the body dead)
    float max_depth = 1.5f;
    float min_near = 1.6f, max_near = 6.0f;     // the near face ahead of the body's centre
    float min_speed = 2.5f, max_speed = 6.8f;   // the path's pace (slower than min: no vault)
    float min_cross_s = 0.85f;                  // the crossing at least this long after it begins
};

// The feet's lift over the ground at distance s along the way (0 before the lift, top + clear over the box, back to 0).
inline float vault_lift(const VaultPlan& v, float s) {
    const float h = v.top + VaultPlan::kClear;
    // (the rise and the fall take a quarter of a second at least: at a sprint 1.7 m of the way - a step's 0.6 m snapped the
    //  camera up a metre in 0.09 s)
    const float ramp = v.ramp();
    const float a1 = v.near_d - VaultPlan::kHalf, a0 = std::max(0.0f, a1 - ramp);
    const float b0 = v.far_d + VaultPlan::kHalf, b1 = b0 + ramp;
    auto ease = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); };
    if (s <= a0 || s >= b1) return 0.0f;
    if (s < a1) return h * ease((s - a0) / (a1 - a0));
    if (s <= b0) return h;
    return h * (1.0f - ease((s - b0) / (b1 - b0)));
}

// The body's centre at time t of the plan.
inline glm::vec3 vault_center(const VaultPlan& v, float t) {
    const float s = v.speed * std::clamp(t, 0.0f, v.duration());
    return v.from + glm::vec3(v.dir.x * s, vault_lift(v, s), v.dir.y * s);
}

namespace vault_detail {
inline bool overlaps(const collision::AABB& a, glm::vec3 lo, glm::vec3 hi) {
    return a.min.x < hi.x && a.max.x > lo.x && a.min.y < hi.y && a.max.y > lo.y && a.min.z < hi.z && a.max.z > lo.z;
}
// The box swept by the body's footprint (half width kHalf) from s0 to s1 along the way, between heights y0 and y1.
inline void corridor(glm::vec3 c, glm::vec2 d, float s0, float s1, float y0, float y1, glm::vec3& lo, glm::vec3& hi) {
    const glm::vec2 p0 = glm::vec2(c.x, c.z) + d * s0, p1 = glm::vec2(c.x, c.z) + d * s1;
    const float h = VaultPlan::kHalf;
    lo = glm::vec3(std::min(p0.x, p1.x) - h, y0, std::min(p0.y, p1.y) - h);
    hi = glm::vec3(std::max(p0.x, p1.x) + h, y1, std::max(p0.y, p1.y) + h);
}
}  // namespace vault_detail

// A vault for a body whose AABB centre is `center` (half height `half_h`), running horizontally at `vel`; false: none.
// Boxes with `round` set (boulders, trunks) are not vaulted.
inline bool find_vault(glm::vec3 center, float half_h, glm::vec3 vel, std::span<const collision::AABB> boxes,
                       VaultPlan& out, const VaultRules& r = {}, const char** why = nullptr) {
    using namespace vault_detail;
    auto no = [&](const char* w) { if (why) *why = w; return false; };      // (why: the reason a vault was refused - VIBE_LOG_VAULT)
    const glm::vec2 v(vel.x, vel.z);
    const float sp = glm::length(v);
    if (sp < 1.0f) return no("slow");
    const glm::vec2 d = v / sp;
    const float feet = center.y - half_h;
    const float h = VaultPlan::kHalf;
    // the first box in the way at the body's height (above a step, below the head), nearest first
    const collision::AABB* best = nullptr;
    float bn = 1e9f, bf = 0.0f;
    for (const collision::AABB& a : boxes) {
        if (a.max.y <= feet + 0.45f || a.min.y >= feet + 2.0f * half_h) continue;
        // the slab where the footprint's line meets the box (a ray from the centre along d, widened by the half width)
        float t0 = -1e9f, t1 = 1e9f;
        const float o[2] = { center.x, center.z }, dd[2] = { d.x, d.y };
        const float mn[2] = { a.min.x - h, a.min.z - h }, mx[2] = { a.max.x + h, a.max.z + h };
        bool miss = false;
        for (int k = 0; k < 2 && !miss; ++k) {
            if (std::abs(dd[k]) < 1e-6f) { if (o[k] < mn[k] || o[k] > mx[k]) miss = true; continue; }
            float ta = (mn[k] - o[k]) / dd[k], tb = (mx[k] - o[k]) / dd[k];
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta); t1 = std::min(t1, tb);
        }
        if (miss || t1 < t0 || t1 < 0.0f) continue;
        if (t0 < bn) { bn = t0; bf = t1; best = &a; }
    }
    if (!best) return no("no box");
    if (best->round) return no("round");
    // (bn, bf: where the body's FRONT / BACK... in centre terms - widened by h - the faces are bn + h, bf - h)
    VaultPlan p;
    p.from = center;
    p.dir = d;
    p.near_d = bn + h;
    p.far_d = bf - h;
    p.top = best->max.y - feet;
    if (p.top < r.min_top || p.top > r.max_top) return no("height");
    if (p.far_d - p.near_d > r.max_depth || p.far_d <= p.near_d) return no("depth");
    if (p.near_d < r.min_near || p.near_d > r.max_near) return no("distance");
    if (best->min.y > feet + 0.30f) return no("gap under");                      // (a gap under it: a table, a barrier on legs - not a wall)
    if (sp < r.min_speed) return no("speed");                                 // (still getting going: looked for again next tick)
    p.speed = std::min(sp, r.max_speed);
    if (p.cross_time() < r.min_cross_s) p.speed = 0.5f * (p.near_d + p.far_d) / r.min_cross_s;
    if (p.speed < r.min_speed) return no("speed");
    // the way clear: before the box at the body's height (above a step), over it at the lifted body's, beyond it
    glm::vec3 lo, hi;
    corridor(center, d, 0.0f, p.near_d - h - 0.02f, feet + 0.46f, feet + 2.0f * half_h, lo, hi);
    for (const collision::AABB& a : boxes) if (&a != best && overlaps(a, lo, hi)) return no("blocked before");
    corridor(center, d, p.near_d - VaultPlan::kHalf - p.ramp(), p.far_d + VaultPlan::kHalf + p.ramp(), p.top + feet + VaultPlan::kClear + 0.01f,
             p.top + feet + VaultPlan::kClear + 2.0f * half_h, lo, hi);
    for (const collision::AABB& a : boxes) if (&a != best && overlaps(a, lo, hi)) return no("blocked over");
    corridor(center, d, p.far_d + h + 0.02f, p.far_d + h + p.ramp() + 0.3f + h, feet + 0.46f, feet + 2.0f * half_h, lo, hi);
    for (const collision::AABB& a : boxes) if (&a != best && overlaps(a, lo, hi)) return no("blocked beyond");
    p.active = true;
    p.t = 0.0f;
    out = p;
    if (why) *why = "ok";
    return true;
}

}  // namespace vibe::game
