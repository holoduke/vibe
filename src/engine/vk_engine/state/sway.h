#pragma once
// SWAY in the engine (people/sway_people.cpp; the rule: engine/sway.h; docs/ARCHITECTURE.md "Sway"). Whoever writes a
// MetaHuman's pose (body_push_pose) may say WHO it is and where it stands: then its loose cloth and long hair are
// simulated; without, they are carried rigidly, as before.
#include <glm/glm.hpp>

#include <cstdint>

namespace vibe {

struct SwayCtx {
    uint32_t  key = 0;              // who (the avatar's id); 0: nobody - never simulated
    int       outfit = 0;           // which outfit is worn: 0 the identity's first, k = its k-th further one (mhp::Outfits)
    glm::mat4 model{ 1.0f };        // the drawn model matrix (with the person's own height and width)
    float     wide = 1.0f;          // the person's width (people_look)
    float     dt = 0.0f;            // seconds since this person's last pose
    bool      near_eye = false;     // simulated (animation level 0); else eased back onto the body
};

}  // namespace vibe
