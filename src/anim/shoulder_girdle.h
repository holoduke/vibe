#pragma once
// THE SHOULDERS STAY UP WHEN A GUN IS HELD (2026-12-10, agent "shoulder"; the owner, on a guard at the low ready: "The
// shoulders of that soldier are way too low. You can see it at the clothing: there is floating."; docs/ARCHITECTURE.md
// "Shoulders at their height").
// Three steps turn a collarbone (the Left/RightShoulder joint) so the shoulder joint comes toward a held hand: the
// animator's girdle (character_animator.cpp arms: 18 % of the way to the wrist always, more for a far reach), its
// shouldered pose (the shoulder up to the butt) and build_fit::clav_reach (a build's arm too short; twice). Each turned the
// collarbone straight toward its target - at the low ready the hands are well BELOW the shoulder, so the shoulder joint was
// swung DOWN, the steps adding up, while the jacket and vest, skinned mostly to the chest, stayed where they were: the
// garment stood above the shoulder. A real shoulder girdle reaches FORWARD (protraction) and may rise (a shrug); it hardly
// drops. So a turn keeps its forward and sideways part, and the collarbone's elevation (its direction root -> shoulder
// joint against the horizontal, model y up) never goes under a floor: the pose's own (the clip's, before any reach) less
// kMaxDrop. What the hand still cannot reach is the arm's, the elbow's and the gun's (the support hand slides on the
// fore-end, the hold bends the arm). No engine, no skeleton: tests/anim/test_animator.cpp "[girdle]".
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::anim::girdle {

constexpr float kMaxDrop = 0.05f;      // radians (about 3 degrees) a collarbone may sink under the pose's own
constexpr float kNoFloor = -10.0f;     // a floor that never holds (the turn as before 2026-12-10: VIBE_TEST_SHOULDER)
constexpr float kStyleDrop = 0.02f;   // radians (about 1 degree) a person's own posture (anim/person_style.h shoulders, shoulder_tilt) may drop a shoulder

// The collarbone's elevation: the angle of `d` (root -> shoulder joint) over the horizontal plane (model y up), radians.
inline float elevation(glm::vec3 d) {
    const float l = glm::length(d);
    return l < 1e-8f ? 0.0f : std::asin(std::clamp(d.y / l, -1.0f, 1.0f));
}

// The direction `d1` (unit) with its elevation raised to `floor_e` when it is under it: its horizontal heading kept
// (`d0`'s when d1 points straight up or down).
inline glm::vec3 limit_drop(glm::vec3 d0, glm::vec3 d1, float floor_e) {
    if (elevation(d1) >= floor_e) return d1;
    glm::vec2 h(d1.x, d1.z);
    if (glm::dot(h, h) < 1e-10f) h = glm::vec2(d0.x, d0.z);
    if (glm::dot(h, h) < 1e-10f) return d0;
    h = glm::normalize(h);
    const float e = std::clamp(floor_e, -1.5f, 1.5f);
    return glm::vec3(h.x * std::cos(e), std::sin(e), h.y * std::cos(e));
}

// The turn (model space) that takes a collarbone's direction `d0` (root -> shoulder joint) `ang` radians of the way toward
// `want` (root -> where the shoulder joint should come), its elevation kept at or over min(floor_e, elevation(d0)) - a
// collarbone already under the floor is not lowered further, nor lifted by a reach. The identity when nothing is left.
inline glm::mat3 turn(glm::vec3 d0, glm::vec3 want, float ang, float floor_e) {
    if (glm::dot(d0, d0) < 1e-12f || glm::dot(want, want) < 1e-12f || ang <= 0.0f) return glm::mat3(1.0f);
    d0 = glm::normalize(d0); want = glm::normalize(want);
    const float full = std::acos(std::clamp(glm::dot(d0, want), -1.0f, 1.0f));
    if (full < 1e-5f) return glm::mat3(1.0f);
    // (d0 turned in the plane of d0 and want by min(ang, full))
    const glm::vec3 perp = glm::normalize(want - d0 * glm::dot(d0, want));
    const float a = std::min(ang, full);
    glm::vec3 d1 = d0 * std::cos(a) + perp * std::sin(a);
    d1 = glm::normalize(limit_drop(d0, d1, std::min(floor_e, elevation(d0))));
    // (the smallest turn d0 -> d1: Rodrigues)
    const glm::vec3 ax = glm::cross(d0, d1);
    const float s = glm::length(ax), c = glm::dot(d0, d1);
    if (s < 1e-7f) return glm::mat3(1.0f);
    const glm::vec3 k = ax / s;
    const glm::mat3 K(glm::vec3(0.0f, k.z, -k.y), glm::vec3(-k.z, 0.0f, k.x), glm::vec3(k.y, -k.x, 0.0f));
    return glm::mat3(1.0f) + s * K + (1.0f - c) * (K * K);
}

// How far (degrees, + = lower) a collarbone is dropped from a reference: its elevation (root -> shoulder joint) against the
// reference direction's (the pose before any reach, or the skeleton at rest).
inline float drop_deg(glm::vec3 root, glm::vec3 joint, glm::vec3 ref_root, glm::vec3 ref_joint) {
    return glm::degrees(elevation(ref_joint - ref_root) - elevation(joint - root));
}

}  // namespace vibe::anim::girdle
