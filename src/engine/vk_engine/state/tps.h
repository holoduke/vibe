#pragma once
// Third person (tps.cpp): its state.
//
// Private to tps.cpp - vk_engine.h only knows the name of this struct and holds a pointer to it
// (tps_). Made on first use, freed by tps_destroy() (destroy_player_body).

#include "engine/vk_engine.h"

namespace vibe {

struct VulkanEngine::TpsState {
    bool      prev_key = false, prev_shoulder = false;   // T and the shoulder key, last frame (edges)
    bool      on = false;                 // this frame's camera is the one behind the body
    glm::vec3 cam{0.0f};                  // where the camera is
    glm::vec3 eye{0.0f};                  // the player's own eye it was placed from
    float     dist = -1.0f;               // the camera's distance behind the shoulder, eased (-1: not yet placed)
    float     side = 1.0f;                // +1 over the right shoulder, -1 over the left, eased between
    float     ads = 0.0f;                 // aiming down the sights, 0..1 eased: the camera comes in closer
    // where the crosshair is: the first thing the ray from the camera meets beyond the body
    glm::vec3 aim_point{0.0f};
    // which way the body faces (it turns to the aim when aiming or shooting, else to where it goes)
    float     body_yaw = 0.0f;
    bool      body_yaw_set = false;
    float     aim_w = 0.0f;               // 0..1: how far the body is turned to the aim (its pitch follows)
    uint32_t  shot_seq = 0;               // body_shot_seq_ last seen
    double    shot_t = -1e9;              // when the last shot was fired (s)
    // the body as it is drawn: another player's draw path (draw_viewmodel with mp_->draw), our own palette
    MpAvatar  av;
    glm::mat4 prev_model{1.0f};
    bool      have_prev = false;
    bool      body_ok = false;            // av was filled this frame
};

} // namespace vibe
