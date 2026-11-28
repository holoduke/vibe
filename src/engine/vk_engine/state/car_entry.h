#pragma once
// Getting into and out of a car, the engine's side (vk_engine/car_entry.cpp; the sequence: engine/car_entry.h).
// The local player's run and the runs other players are seen doing. vk_engine.h holds a pointer
// (private_state.cpp makes and frees it).
#include "engine/vk_engine.h"
#include "engine/car_entry.h"

#include <cstdint>
#include <unordered_map>

namespace vibe {

struct VulkanEngine::CarEntryState {
    struct Run {
        bool       active = false;
        JeepState* car = nullptr;
        int        car_index = -1;
        car_entry::Plan plan;
        float      t = 0.0f;              // seconds into it
        float      rate = 1.0f;           // 1; quicker when the key is pressed again or a shot strikes
        glm::vec3  last_feet{0.0f};       // (the feet's speed)
        bool       has_last = false;
        car_entry::Phase logged = car_entry::Phase::Done;
    };
    Run local;
    std::unordered_map<uint32_t, Run> remote;      // by player id
    // the camera: last frame's head (world), and the view as it eases
    glm::vec3 head{0.0f};
    bool      head_ok = false;
    glm::vec3 eye{0.0f}, start_eye{0.0f};
    float     yaw = 0.0f, pitch = 0.0f;
    uint32_t  hit_seen = 0;
};

}  // namespace vibe
