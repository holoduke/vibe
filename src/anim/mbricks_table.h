#pragma once
// MOTIONBRICKS <-> THE CANONICAL SKELETON (2026-12-10, agent "mbricks"; docs/animation/motionbricks.md).
// NVIDIA's MotionBricks model reads and writes 30 joints of its SOMA body (the order of motion-bricks.cpp's
// docs/API-SOMA.md) in SOMA's own rotation convention. The game keeps ONE animation space, the canonical 62-joint
// skeleton (every MetaHuman and MakeHuman body is a build of it). This file is the fixed table at the model's edge:
//   - 25 of the 30 have a canonical twin; five have none and are made here (Neck2 half way between Neck and Head,
//     the thumbs' and middle fingers' end markers at fixed places in the hands' frames);
//   - per joint ONE constant turn C: world_soma = world_canonical * C. Measured from clips that exist on both bodies
//     (the model's own output on SOMA, cooked onto the canonical skeleton by the game's retarget - tools/anim/
//     mbricks_table.py), so a pose goes canonical -> SOMA -> canonical through the same convention the cook uses.
// The request skeleton handed to the model is these 30 joints with the CANONICAL body's proportions (the port puts
// its result on any skeleton): positions come from our own FK, only the frames are turned. Fingers, face, twist and
// spring rows never go through the model; they stay as the animator makes them.
// No engine, no model: tests/anim/test_mbricks.cpp.

#include "anim/types.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace vibe::anim { struct SkeletonDef; }

namespace vibe::anim::mbricks {

constexpr int kJoints = 30;
extern const char* const kSomaNames[kJoints];      // Hips Spine1 Spine2 Chest Neck1 Neck2 Head Jaw LeftEye RightEye ...
extern const int kParents[kJoints];                // the request skeleton's hierarchy (parents before children)
constexpr int kRightLeg = 26, kLeftLeg = 22;       // (SOMA's "Leg" = the thigh: the heading joints)

struct Table {
    std::array<int, kJoints> canon{};              // canonical joint of each model joint, -1 = made here
    std::array<glm::quat, kJoints> turn{};         // C
    std::array<glm::vec3, kJoints> end_off{};      // the virtual hand markers: offset in the hand's (SOMA) frame
    std::array<Transform, kJoints> reference{};    // the request skeleton at the canonical rest pose (locals)
    int canon_hips = -1, canon_root = 0;
    bool ok = false;
};

// rest_model: the canonical rest pose's model matrices (IAnimationRuntime::rest_pose + local_to_model).
bool make_table(const SkeletonDef& sk, std::span<const glm::mat4> rest_model, Table& out, std::string* why = nullptr);

// A canonical pose (model matrices) placed in the world by world_from_model (rigid turn + uniform scale) -> the
// request skeleton's locals; the root (Hips) local is its world place and turn.
void to_request(const Table& t, std::span<const glm::mat4> model, const glm::mat4& world_from_model, std::span<Transform> out30);

// The request skeleton's locals (root in the world) -> canonical LOCAL turns of the 25 joints with a twin, and the
// hips' place, in the model frame given by model_from_world. Only those joints are written (`mapped` = 1 for them);
// the canonical root joint is taken as identity (as the motion matcher's pose has it).
void to_canonical(const Table& t, std::span<const Transform> req30, const glm::mat4& model_from_world,
                  std::span<const int> canon_parents, std::span<Transform> local_canon, std::span<uint8_t> mapped);

// Forward kinematics of the request skeleton (world turns and places).
void request_fk(std::span<const Transform> local30, std::span<Transform> world30);

// The facing of a request pose: game yaw (forward = (sin, 0, -cos)) from the thighs, as the model reads it.
float request_yaw(std::span<const Transform> world30);

}  // namespace vibe::anim::mbricks
