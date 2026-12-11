#pragma once
// THE BASE POSE OVERRIDE (2026-12-10, agent "mbricks"; docs/animation/motionbricks.md "In the game").
// CharacterAnimationInput::base_override: a pose made elsewhere (MotionBricks, anim/mbricks_planner.h) takes the
// place of the motion matcher's pose, joint by joint and by `weight`, right after the matcher (lower_body) and before
// every layer the animator puts on top: the crouch's and the landing's hips, the lean, the aim and look, the feet (foot
// lock and ground fit, on the model's own contacts), the arms on the weapon, hands, face, fingers. The matcher keeps
// running under it, so a switch either way is a blend of two live poses, never a jump. While it holds the body
// (weight >= 0.5): its foot contacts drive the foot lock, the matcher's orientation and stride warps are let go (the
// model already walks the way the body goes) and turning in place is the model's.

#include "anim/types.h"

#include <cstdint>
#include <span>

namespace vibe::anim {

struct BaseOverride {
    std::span<const Transform> local;          // canonical locals (only the `mapped` joints are read)
    std::span<const uint8_t>   mapped;         // 1 = this joint comes from the override (without the hips: the legs only, on the matcher's hips)
    float weight = 0.0f;                       // 0 = the matcher's pose, 1 = the override's
    bool  contact[2] = { false, false };       // left, right foot on the ground
    // (2026-12-11, step 2) the override's hips held within this far below / above the matcher's height (m; huge: free). On stairs
    // the model's hips sank 0.3 - 0.4 m under the matcher's and its feet went into the treads (offline); a vault, a landing, a seat
    // leave them free.
    float hips_below = 1e9f, hips_above = 1e9f;
};

}  // namespace vibe::anim
