#pragma once
// FINGERS CLOSED ON A ROUND THING (2026-12-10, agent "grip4"; the owner: "fix the grip"; docs/ARCHITECTURE.md "The support
// fingers wrap the fore-end"). One finger - knuckle, middle and last joint, and its tip - is curled by ONE number `s` that
// scales its pose's bends (bend_j = c_j + s * share_j) until any part of it (each joint, each bone's middle, the tip) comes
// `touch` off the axis of a cylinder (the fore-end: its axis through p along d; touch = its radius + half a finger):
// a hand closing on what it holds, every finger by the same rule - the index included (it was bent joint by joint, each
// bone laid on the surface, and the index came out straight along the gun: "pointing"). Already touching or inside at s0:
// opened (s down) until nothing is inside. Pure glm: the animator (canonical skeleton) and build_fit (a build's own
// finger lengths, as drawn) use the same rule. Tests: vibe_anim_tests "[grip]", vibe_tests "[buildfit]".
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::anim::wrap {

struct Cyl {
    glm::vec3 p{0.0f}, d{0.0f, 0.0f, 1.0f};      // a point on the axis, its direction (unit)
    float touch = 0.0f;                          // how far the fingertip's centre stays off the axis (radius + half a finger)
    float press = 0.0f;                          // ... and the joints and bones (0: touch) - a finger lies on what it holds a little pressed in
    float off(glm::vec3 q) const { glm::vec3 v = q - p; v -= d * glm::dot(v, d); return glm::length(v); }
};

// A finger as a chain: the knuckle's parent frame (model rotation) and the knuckle's place; per joint the turn before its
// bend (`pre`: a fan, or the rest of the joint's turn that is not about the bend axis), the bend axis `b` (joint axes), the
// bend it has now (`c`) and the share of `s` it takes; `bone[j]`: from joint j to the next (j = 2: to the tip), joint axes.
struct Finger {
    glm::mat3 parent{1.0f};
    glm::vec3 knuckle{0.0f};
    glm::quat pre[3] = { glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0) };
    glm::vec3 b{1.0f, 0.0f, 0.0f};
    float c[3] = { 0.0f, 0.0f, 0.0f }, share[3] = { 1.0f, 1.0f, 1.0f };
    float lo[3] = { -0.10f, -0.10f, -0.10f }, hi[3] = { 1.50f, 1.75f, 1.30f };      // (a finger's joints bend no further)
    glm::vec3 bone[3]{};
};

inline float bend_at(const Finger& f, int j, float s) { return std::clamp(f.c[j] + s * f.share[j], f.lo[j], f.hi[j]); }

// The points of the finger curled by s: joints 0..2, the tip (out[3]); rotations of joints 0..2 in rot.
inline void pose(const Finger& f, float s, glm::vec3 out[4], glm::quat rot[3]) {
    glm::quat R = glm::quat_cast(f.parent);
    glm::vec3 P = f.knuckle;
    for (int j = 0; j < 3; ++j) {
        out[j] = P;
        R = R * f.pre[j] * glm::angleAxis(bend_at(f, j, s), f.b);
        rot[j] = R;
        P += R * f.bone[j];
    }
    out[3] = P;
}

// Whether the finger curled by s touches: its tip `touch` or less off the axis, its middle or last joint or the middle
// of a bone after the first `press` or less (the knuckle and its first bone not counted: the palm puts them where they are).
inline bool touches(const Finger& f, const Cyl& c, float s) {
    glm::vec3 x[4]; glm::quat r[3];
    pose(f, s, x, r);
    const float joint = c.press > 0.0f ? c.press : c.touch;
    if (c.off(x[3]) <= c.touch) return true;
    for (int k = 1; k <= 2; ++k) if (c.off(x[k]) <= joint) return true;
    for (int k = 2; k <= 3; ++k) if (c.off(0.5f * (x[k - 1] + x[k])) <= joint) return true;
    return false;
}

// Whether the finger curled by s is IN the gun: its tip more than `tol` inside `touch`, its last joint or the middle of its
// outer bones more than `tol` inside `press` (what opening the finger can take out).
// depth: how far the deepest of them is in (m; <= 0 none).
inline float depth(const Finger& f, const Cyl& c, float s) {
    glm::vec3 x[4]; glm::quat r[3];
    pose(f, s, x, r);
    const float joint = c.press > 0.0f ? c.press : c.touch;
    return std::max({ c.touch - c.off(x[3]), joint - c.off(x[2]), joint - c.off(0.5f * (x[1] + x[2])), joint - c.off(0.5f * (x[2] + x[3])) });
}
inline bool inside(const Finger& f, const Cyl& c, float s, float tol = 0.003f) { return depth(f, c, s) > tol; }

// The curl that closes the finger on the cylinder: in the gun at s0, down (opened) until it is not (s_lo at least);
// standing off, up to the first touch (s_hi at most); touching, s0. `step`: the search's step.
inline float close(const Finger& f, const Cyl& c, float s0, float s_lo, float s_hi, float step = 0.02f) {
    if (inside(f, c, s0)) {          // (never out: the least deep, the nearest such)
        float best = s0, best_d = depth(f, c, s0);
        for (float s = s0 - step; s >= s_lo; s -= step) {
            if (!inside(f, c, s)) return s;
            const float d = depth(f, c, s);
            if (d < best_d - 0.001f) { best_d = d; best = s; }
        }
        return best;
    }
    if (touches(f, c, s0)) return s0;
    for (float s = s0 + step; s <= s_hi; s += step) if (touches(f, c, s)) return s;
    return s_hi;
}

}  // namespace vibe::anim::wrap
