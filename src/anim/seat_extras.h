#pragma once
// What a car knows of its seat, in the caller's space (the world): CharacterAnimationInput::take_seat brings it
// into the model's (character_animator.h, where it is known as CharacterAnimationInput::SeatExtras).
// A header of its own so that a function which only passes one on can name it without the whole animator
// (engine/vk_engine.h forward-declares it: docs/ARCHITECTURE.md "Build speed").
#include <glm/glm.hpp>

namespace vibe::anim {

struct SeatExtras {
    bool      wheel = false, feet = false;
    glm::vec3 hub{0.0f}, axis{0.0f, 0.0f, 1.0f};
    glm::vec3 heel_l{0.0f}, ball_l{0.0f}, heel_r{0.0f}, ball_r{0.0f};
    float     back = -1.0f, steer = 0.0f;
};

} // namespace vibe::anim
