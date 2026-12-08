#pragma once
// HUMAN JOINT RANGES (2026-12-08, agent "anim2"; the owner: "do we have nice animations and not weird neck movements,
// impossible flexes etc?"). ONE table of how far a human joint goes, and ONE soft clamp that keeps a pose inside it:
//   - at COOK time on every frame of every clip (offline/cook.cpp: limit_joints) - what the capture or the generator got
//     wrong (a knee bent backward 30 degrees, a head turned 143 degrees against the chest, a wrist twisted 145);
//   - at RUN time as the very last step on the pose that is drawn (player_body.cpp body_push_pose: after the look, the aim,
//     the IKs, build_fit and the limb guard), so no procedural layer can make an impossible pose either.
// The angles are measured exactly as the clip audit measures them (anim/clip_audit.h: hinge_angles, swing_twist, the
// head's and the trunk's yaw / pitch / roll), and every limit here is inside the audit's, so a clamped pose audits clean.
//
// SOFT: a value is left as it is up to `limit - width` and eased toward the limit beyond (tanh): a continuous function of
// the pose, so a clip that moves smoothly stays smooth (no pops where the clamp starts to act). What is taken away goes
// where a body would put it, not lost:
//   head / neck   turn, nod and tilt against the chest; the excess goes to the spine (the chest turns with it), the head
//                 keeps looking where it looked; the neck takes half of the head's correction
//   spine         twist, side bend and bow of the chest against the hips, shared out over the three spine joints (1/3,
//                 2/3, 1); the upper arms keep their direction in the world (hands stay near what they hold)
//   knee / elbow  a hinge: bent sideways - the thigh / upper arm rolled about its own axis (hip / shoulder rotation, up to
//                 hip_roll / shoulder_roll) so its hinge plane holds the shin / forearm: nothing moves but that roll; beyond
//                 it eased along the cone of the same bend. Bent backward past `*_hyper` - turned to bent forward by as much
//                 (mirrored: the foot / hand as far from the hip / shoulder), then the whole limb turned about the hip /
//                 shoulder so the ankle / wrist is EXACTLY where it was (the foot / hand keeps its turn in the world)
//   wrist         twist past the limit goes first to the forearm (up to `forearm_take`: pronation lives in the forearm),
//                 what is left and the bend are eased
// Rig-agnostic: joints by their Rig roles; a pose is per joint its MODEL rotation from rest (rest orientations are identity
// on this rig) and its model position. Bones are rigid: positions below a changed joint are carried by its turn.
#include "anim/skeleton_def.h"

#include <glm/gtc/quaternion.hpp>

#include <span>
#include <vector>

namespace vibe::anim::limits {

struct Table {                      // degrees (a human's range; each one inside clip_audit.h Limits)
    float knee_hyper = 5.0f, knee_side = 12.0f;
    float elbow_hyper = 6.0f, elbow_side = 25.0f, elbow_flex = 150.0f;
    float hip_roll = 40.0f, shoulder_roll = 60.0f;  // how far a sideways knee / elbow is fixed by rolling the thigh / upper arm about itself
    float wrist_bend = 78.0f, wrist_twist = 68.0f, forearm_take = 60.0f;
    float head_yaw = 78.0f, head_up = 55.0f, head_down = 60.0f, head_roll = 36.0f;     // neck + head together, against the chest
    float head_pitch_to_spine = 0.5f;  // of a nod / tilt past the head's range, the share the chest takes (a turn: all of it)
    float spine_twist = 42.0f, spine_side = 32.0f, spine_bend = 75.0f;                // chest against the hips
    float spine_back = 30.0f;                                                          // the chest bent backward
    float width = 8.0f;             // the soft zone below each limit
};
// At run time: each limit 2 degrees past the cook's with a 2-degree soft zone - a cooked pose is never touched again, only
// what a layer adds beyond it. And the trunk may twist more: the aim keeps the chest on the target while the hips turn with
// the legs up to AnimTuning::max_hips_warp (60 degrees, by design), and a clamp there would pull the chest off the aim.
Table runtime_table();

struct Joints {
    int hips = -1, spine[3] = { -1, -1, -1 }, neck = -1, head = -1;
    int shoulder[2] = { -1, -1 }, arm[2] = { -1, -1 }, fore[2] = { -1, -1 }, hand[2] = { -1, -1 };
    int up[2] = { -1, -1 }, leg[2] = { -1, -1 }, foot[2] = { -1, -1 };
};
Joints joints_of(const Rig& rig);

// What a clamp did (for the cook's log and the tests).
struct Stats {
    int   frames = 0, changed = 0;                 // poses seen / poses changed
    float worst_deg = 0.0f;                        // the largest correction of one quantity
    const char* worst = "";                        // which
    void  note(float deg, const char* what) { if (deg > worst_deg) { worst_deg = deg; worst = what; } }
};

// Scratch memory, kept by the caller so a clamp per frame allocates nothing.
struct Scratch {
    std::vector<glm::quat> R0, D;
    std::vector<glm::vec3> P0;
    std::vector<uint8_t>   set, moved;
    std::vector<glm::quat> want;
};

// Clamps one pose in place. R: model rotations from rest; P: model positions; parents before children.
// Returns true if anything changed (then R and P are both updated, positions below every changed joint carried along).
bool clamp_pose(std::span<glm::quat> R, std::span<glm::vec3> P, std::span<const int> parents, const Joints& j,
                const Table& t, Scratch& s, Stats* st = nullptr);

// Helpers (tests).
// The soft upper limit: x below lim - w unchanged, eased to lim (never past it) above.
float soft_max(float x, float lim, float w);
// A rotation as yaw (about -Y, + right), pitch (+ up) and roll, as the audit measures a head or a chest against its base:
// q = R_y(-yaw) R_x(pitch) R_z(roll), radians.
void      to_ypr(glm::quat q, float& yaw, float& pitch, float& roll);
glm::quat from_ypr(float yaw, float pitch, float roll);

}  // namespace vibe::anim::limits
