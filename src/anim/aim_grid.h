#pragma once
// THE AIM POSE GRID (2026-12-12, agent "aimgrid"; docs/animation/aim_grid.md). Nine poses of the upper body for a rifle held
// at the shoulder with the cheek on the stock - aim pitch -60 / 0 / +60 degrees by aim yaw (from the hips) -60 / 0 / +60 -
// authored by script in Blender on the player's own skeleton (tools/anim/aim_grid.py writes aim_grid_data.inc; nothing
// in them comes from a capture). Each pose is, per joint, the turn of that joint in MODEL space from the centre pose (pitch
// 0, yaw 0): the centre is the identity, so the grid is ADDITIVE - put on top of whatever the body does (locomotion, a
// strafe, the captured aim) it bends only what an aim off the centre bends: the spine winds up and leans back or over,
// the neck and head carry the face onto the stock, the collarbones lift and come forward with the gun.
//
// Blended bilinearly by the aim's pitch and yaw (clamped to the grid; what lies beyond is the procedural spine's, as
// before): weights() and sample(). CharacterAnimator::upper_body puts it on by the aim's own weight (aim_w_, eased) - so it
// comes and goes with the aim without a pop - and arms() fits the rifle to the eye and the butt to the shoulder after it,
// as before (the barrel is put on the crosshair last).
//
// The arms are not in the grid: the hands are fitted to the grips (arms()) and the elbows put where the forearms line up
// with them (arm_swivel.h); the grid moves the shoulders they hang from.
#include "anim/skeleton_def.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::anim::aimgrid {

constexpr int   kJoints = 7;
constexpr Role  kRole[kJoints] = { Role::Spine, Role::Spine1, Role::Spine2, Role::Neck, Role::Head, Role::LeftShoulder, Role::RightShoulder };
constexpr int   kParent[kJoints] = { -1, 0, 1, 2, 3, 2, 2 };      // (within the grid's joints: whose turn each one's includes)
constexpr float kPitchMax = 1.04719755f;                          // 60 degrees: the grid's rows are -kPitchMax, 0, +kPitchMax
constexpr float kYawMax = 1.04719755f;                            // ... and its columns

// One pose: per grid joint its model-space turn from the centre pose (w, x, y, z; model axes +x right, +y up, -z forward).
struct Pose { glm::quat q[kJoints]; };

// The nine poses, [pitch row: -60, 0, +60][yaw column: -60, 0, +60]. Generated: tools/anim/aim_grid.py.
inline const Pose& cell(int pitch_row, int yaw_col) {
    static const Pose kCells[3][3] = {
#include "anim/aim_grid_data.inc"
    };
    return kCells[std::clamp(pitch_row, 0, 2)][std::clamp(yaw_col, 0, 2)];
}

// The aim the grid covers (radians, + up / + right): the aim clamped to the grid. The rest is the procedural spine's.
inline float covered_pitch(float pitch) { return std::clamp(pitch, -kPitchMax, kPitchMax); }
inline float covered_yaw(float yaw) { return std::clamp(yaw, -kYawMax, kYawMax); }

// The nine cells' weights for an aim (index row * 3 + column): bilinear on the covered aim - continuous, never negative,
// summing to 1, at most four of them non-zero.
inline void weights(float pitch, float yaw, float w[9]) {
    const float u = (covered_pitch(pitch) / kPitchMax + 1.0f), v = (covered_yaw(yaw) / kYawMax + 1.0f);      // 0 .. 2
    const int i = std::min(int(u), 1), j = std::min(int(v), 1);
    const float fu = std::clamp(u - float(i), 0.0f, 1.0f), fv = std::clamp(v - float(j), 0.0f, 1.0f);
    for (int k = 0; k < 9; ++k) w[k] = 0.0f;
    w[i * 3 + j] = (1.0f - fu) * (1.0f - fv);
    w[i * 3 + j + 1] = (1.0f - fu) * fv;
    w[(i + 1) * 3 + j] = fu * (1.0f - fv);
    w[(i + 1) * 3 + j + 1] = fu * fv;
}

// The grid's pose for an aim, scaled by `k` (0: the identity - nothing - .. 1: all of it). Per joint the weighted sum of
// the cells' turns (all within 90 degrees of the identity: one hemisphere), normalised, then taken k of the way from the
// identity. Continuous in pitch, yaw and k.
inline Pose sample(float pitch, float yaw, float k = 1.0f) {
    float w[9];
    weights(pitch, yaw, w);
    Pose p;
    const glm::quat id(1.0f, 0.0f, 0.0f, 0.0f);
    for (int j = 0; j < kJoints; ++j) {
        glm::quat s(0.0f, 0.0f, 0.0f, 0.0f);
        for (int c = 0; c < 9; ++c) {
            if (w[c] <= 0.0f) continue;
            glm::quat q = cell(c / 3, c % 3).q[j];
            if (glm::dot(q, id) < 0.0f) q = -q;
            s = s + q * w[c];
        }
        const float l = glm::length(s);
        s = l > 1e-6f ? s / l : id;
        p.q[j] = glm::normalize(glm::slerp(id, s, std::clamp(k, 0.0f, 1.0f)));
    }
    return p;
}

// What joint j's own turn adds to its parent's (model space): put on in the grid's order with a rotation about the
// model's axes (CharacterAnimator::rotate_in_model), each joint ends turned by exactly its pose's q.
inline glm::quat increment(const Pose& p, int j) {
    return kParent[j] < 0 ? p.q[j] : glm::normalize(p.q[j] * glm::inverse(p.q[kParent[j]]));
}

}  // namespace vibe::anim::aimgrid
