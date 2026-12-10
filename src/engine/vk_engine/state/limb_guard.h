#pragma once
// The limb guard's state (people/limb_guard.cpp; anim/limb_guard.h): each build's shapes, measured on its own mesh at start.
// Also read by the ragdoll (people/ragdoll.cpp: each build's part sizes against the soldier's - ragdoll_joints.h part_scale).
// vk_engine.h only holds a pointer.
#include "engine/vk_engine.h"
#include "engine/vk_engine/state/people.h"      // (kPeopleBuilds)
#include "anim/limb_guard.h"
#include "engine/build_fit.h"

#include <cstdint>
#include <unordered_map>

namespace vibe {

struct VulkanEngine::LimbGuardState {
    anim::limb::Body body[kPeopleBuilds];
    build_fit::Trunk trunk[kPeopleBuilds];      // each body's trunk for build_fit's free arms ("a free arm round the body's own trunk")
    float cuff[kPeopleBuilds] = {};             // each body's forearm near the wrist (build_fit.h cuff_radius, model units; 0 unknown): the sleeve trim in the own view
    bool on = false;
    // THE CORRECTION EASED IN TIME (anim/limb_guard.h ease_correction): per body - by its animator, set by pose_finish for the
    // pose being written - what the guard changed last time, and the frame that was
    struct Kept { anim::limb::Eased e; uint64_t frame = 0; };
    std::unordered_map<const void*, Kept> kept;
    const void* key = nullptr;
    // cost (VIBE_LOG_LIMBS=1: once every 600 frames)
    double ms = 0.0; int calls = 0, moved = 0; uint64_t frame = 0; float deepest = 0.0f; int worst_build = 0, worst_limb = -1, worst_in = -1, worst_world = 0;
};

}  // namespace vibe
