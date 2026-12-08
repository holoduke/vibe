#pragma once
// CLIP AUDIT (2026-12-08, agent "animpol"; the owner: "make the animations perfect"). Numbers for what makes a motion
// look wrong, measured on a clip's poses - so the worst clips are found by a table, not by watching 280 clips:
//   feet      skate while planted (cm/s), sinking under the floor, hovering over it while standing
//   joints    knees / elbows bent the wrong way (hyper-extension) or sideways, wrists bent or twisted past a human
//             range, the head turned / bowed / tilted too far against the chest, the trunk twisted or bent too far
//   pops      a joint's step much larger than its neighbours' (one-frame spikes), peak angular speed and acceleration
//   loops     the seam: last frame against the first (joint angle, hips place)
//   jitter    the hips' and the head's high-frequency shake (mm, after the root's travel is taken out)
//   shoulders the collarbone's rise (the arm joint up against the chest from rest: shrugged), a T/A-pose left in
//   limbs     the limb guard's depth (anim/limb_guard.h) - set by the caller, who has the body's shapes
// `score` ranks them: 0 = nothing found; each unit is one clear defect. Used by `vibe_animbench <asset> audit` (the
// ranked table over every clip and build) and by tests/anim/test_audit.cpp.
//
// Skeleton-agnostic: joints are found by their Rig roles; a pose is per joint its MODEL rotation FROM REST and its
// model position (this rig's rest orientations are identity; a skeleton with rest rotations passes R x rest^-1).
// The limits assume the rest pose stands upright facing -Z (model space), arms out to the sides (T or A).
#include "anim/skeleton_def.h"

#include <glm/gtc/quaternion.hpp>

#include <span>
#include <string_view>
#include <string>
#include <vector>

namespace vibe::anim::audit {

struct PoseTrack {
    int   frames = 0, joints = 0;
    float rate = 30.0f;                 // frames a second
    std::vector<glm::quat> R;           // frames x joints: model rotation from rest
    std::vector<glm::vec3> P;           // frames x joints: model position (the root's travel included)
    const glm::quat& r(int f, int j) const { return R[size_t(f) * size_t(joints) + size_t(j)]; }
    const glm::vec3& p(int f, int j) const { return P[size_t(f) * size_t(joints) + size_t(j)]; }
    // One frame from model matrices (rotation and translation; scale 1).
    void push(std::span<const glm::mat4> model);
};

struct Limits {                         // degrees unless named otherwise (a human's range with a little margin)
    float knee_hyper = 8.0f, knee_side = 15.0f;
    float elbow_hyper = 10.0f, elbow_side = 30.0f, elbow_flex = 160.0f;
    float wrist_bend = 85.0f, wrist_twist = 75.0f;
    float head_yaw = 80.0f, head_down = 65.0f, head_up = 60.0f, head_roll = 40.0f;
    float spine_twist = 45.0f, spine_side = 35.0f, spine_bend = 80.0f;
    float planted_height = 0.03f;       // metres over the floor: a foot this low stands
    float float_height = 0.045f;        // the lower foot this far over the floor while standing up: hovering
    float pop_min_deg = 4.0f;           // a spike: a step at least this big ...
    float pop_ratio = 3.0f;             // ... and this many times its neighbours'
};

struct ClipAudit {
    std::string name;
    float seconds = 0.0f;
    // feet
    float skate_cms = 0.0f, skate_p95_cms = 0.0f;    // horizontal ankle speed while planted (mean, 95th percentile)
    float planted_share = 0.0f;                       // of the foot-frames
    float sink_cm = 0.0f;                             // deepest ankle / toe under its rest height
    float float_share = 0.0f;                         // standing frames with both feet over the floor
    // joints (worst over the clip; positive = past the range by that much would be `- limit`)
    float knee_hyper = 0.0f, knee_side = 0.0f, elbow_hyper = 0.0f, elbow_side = 0.0f, elbow_flex = 0.0f;
    float wrist_bend = 0.0f, wrist_twist = 0.0f;
    float head_yaw = 0.0f, head_down = 0.0f, head_up = 0.0f, head_roll = 0.0f;
    float spine_twist = 0.0f, spine_side = 0.0f, spine_bend = 0.0f;
    float limit_share = 0.0f;                         // frames with any joint past its range
    std::string worst_limit;                          // which one, by how much
    // pops
    int   pops = 0;
    float pop_deg = 0.0f;                             // the biggest spike's step
    std::string pop_joint;
    float peak_rads = 0.0f, peak_acc = 0.0f;          // fastest joint (rad/s), largest angular acceleration (rad/s^2)
    // loop seam (last frame against the first)
    float seam_deg = 0.0f, seam_cm = 0.0f;
    // shake (mm, high-pass residual RMS)
    float hips_jitter_mm = 0.0f, head_jitter_mm = 0.0f;
    // shoulders
    float shrug_cm = 0.0f;                            // the arm joints' mean rise against the chest from rest (the higher side)
    float tpose_share = 0.0f;                         // frames with both arms at rest
    float lean_deg = 0.0f;                            // mean trunk lean forward (hips -> neck), for reference
    float turn_deg = 0.0f;                            // how far the body turns over the clip (the hips' facing, summed frame by frame: a full circle is 360)
    // limbs in the body (filled by the caller: anim/limb_guard.h `deepest` per frame, per build)
    float limb_cm = 0.0f, limb_share = 0.0f;
    int   limb_build = -1;
    std::string limb_what;                            // which limb in which part, at the deepest
    bool  loop_played = false;                        // played as a loop (the seam counts)
    float score = 0.0f;
    std::string worst;                                // the score's biggest term
};

// Measures one clip. `rest` = the skeleton's rest joints (model space), `parents` its hierarchy.
ClipAudit audit_track(const PoseTrack& t, const Rig& rig, std::span<const int> parents, std::span<const glm::vec3> rest,
                      const Limits& lim = {});
// The ranking number (call again after filling limb_* or loop_played).
void score(ClipAudit& a, const Limits& lim = {});

// Action clips the game plays ONCE (sitting down, getting up, into a car, a death, a start or a stop): every other action
// clip is played as a loop (npc_world.cpp: time modulo its length), so its seam shows. By name; the cook closes the seams
// of the others (raw_clip.h close_loop_seam) and the audit counts their seams.
bool played_once(std::string_view clip_name);

// Helpers the tests use as well.
// Hinge angles of a two-bone limb: flexion (+ = the human way) and sideways bend of the lower bone against the upper,
// degrees, measured from a straight limb. `flex_dir` = the side the limb bends to at rest (model space: -Z for an
// elbow, +Z for a knee).
void hinge_angles(glm::quat R_upper, glm::quat R_lower, glm::vec3 upper_dir, glm::vec3 lower_dir, glm::vec3 flex_dir,
                  float& flex_deg, float& side_deg);
// Swing (bend) and twist of `q` about `axis`, degrees.
void swing_twist(glm::quat q, glm::vec3 axis, float& swing_deg, float& twist_deg);

}  // namespace vibe::anim::audit
