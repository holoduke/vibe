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
    // ... and as the body aims at it: the same ray, its depth eased (log of the distance, a
    // critically damped spring) so a jump of the distance - past a wall's edge - is no pop
    glm::vec3 aim_smooth{0.0f};
    float     depth_log = 0.0f, depth_v = 0.0f;
    bool      depth_set = false;
    // the aim's angles from the eye to aim_smooth (world), critically damped springs
    float     aim_yaw = 0.0f, aim_yaw_v = 0.0f, aim_pitch = 0.0f, aim_pitch_v = 0.0f;
    bool      aim_set = false;
    // which way the hips face: they stay while the chest twists to the aim (up to kTurnAt), then
    // turn in place to it; when moving they go to the aim (aiming) or the way the body goes
    float     body_yaw = 0.0f, body_yaw_v = 0.0f;
    bool      body_yaw_set = false;
    bool      turning = false;            // a turn in place is under way
    bool      faces_view = true;          // this frame the body faces the aim (third_person_strafe, aiming, a fresh shot) - else its travel
    float     aim_w = 0.0f, aim_w_v = 0.0f;   // 0..1: how far the body is on the aim (a spring)
    float     out_yaw = 0.0f, out_pitch = 0.0f;   // the aim the body was given this frame (world yaw = hips + twist): sent to the others
    // VIBE_TEST_TPS_AIM=<pitch>,<yaw> (degrees): the view held there, the hips on the starting yaw, aiming
    bool      test_aim = false;
    float     test_pitch = 0.0f, test_yaw = 0.0f, test_base = 0.0f;
    bool      test_up = true;             // ... aiming (right mouse); false: the same view at the hip
    std::string test_orbit;               // VIBE_TEST_STAGES: this stage's VIBE_TEST_TPS_ORBIT (empty: the hook's own, if any)
    uint32_t  shot_seq = 0;               // body_shot_seq_ last seen
    double    shot_t = -1e9;              // when the last shot was fired (s)
    // the body as it is drawn: another player's draw path (draw_viewmodel with mp_->draw), our own palette
    MpAvatar  av;
    glm::mat4 prev_model{1.0f};
    bool      have_prev = false;
    bool      body_ok = false;            // av was filled this frame
};

} // namespace vibe
