#pragma once
// The surroundings as the ear has them (vk_engine/sound_env.cpp): how much echo there is where
// the listener stands, and what stands near that sound does not go through.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct
// and holds a pointer to it (sound_env_), so a change here rebuilds those files and not the
// whole engine. Created and freed in vk_engine/private_state.cpp.

#include "engine/sound_space.h"
#include "engine/sound_occlusion.h"
#include "engine/vk_engine.h"

#include <vector>

namespace vibe {

struct VulkanEngine::SoundEnvState {
    float wait = 0.0f;                        // until the surroundings are looked at again (s)
    bool  cabin = false;                      // as it was at the last look
    bool  room = false;                       // the ear is in a room (its walls are in every line: Space::outside_* is what they do)
    bool  probe_set = false;                  // the audio engine has been given sound_occlusion
    int   looks = 0;
    sound_space::Space space;                 // the last look's result
    // ... and its measures, for a far shot's echoes (engine/gun_sound.h echo_amount): 0 open .. 1 closed in
    float echo_land = 0.0f;                      // the horizon round the ear within 160 m (a valley, a cutting)
    float echo_walls = 0.0f;                     // buildings round it within 40 m
    float close = 0.0f;                          // (2026-12-12) hard surfaces close round the ear, 0..1 (sound_space::Space::close)
    float echo_hills = 0.0f;                     // the relief out to a kilometre (slopes that send a shot back), once a second
    float hills_wait = 0.0f;
    glm::vec2 hills_at{1.0e9f};
    std::vector<collision::AABB> walls;       // the big boxes near the ear: walls, buildings (not trunks, kerbs, parapets)
    glm::vec3 walls_at{1.0e9f};               // where they were gathered
    // beyond them (to kFarReach): the level's big boxes merged per 32 m cell - coarse, one box a
    // block - gathered with them; the grid itself is made again when the level's boxes change
    std::vector<collision::AABB> far_walls, grid;
    size_t    grid_sig = 0;
    float     grid_wait = 0.0f;
    // every box at least 1.8 m high within 60 m (a glass pane, a stretch of wall): the room test's
    std::vector<collision::AABB> room_boxes;
    // WHAT IS BETWEEN (sound_occlusion.h; sound_env.cpp sound_occlusion): the listener's enclosure ...
    glm::vec2 room_lo{0.0f}, room_hi{0.0f};   // the room's roof in plan (room or roof: true)
    bool      roof = false;                   // a roof over the ear (a room, or a hall too wide for the room test, or a canopy)
    float     cabin_open = 0.0f;              // the cabin's openings: 0 shut .. 1 every door and window open (or gone)
    // ... and the listener's own vehicle (the car driven, in any view): its sources are in the cabin with
    // the listener (never enclosure-muffled), its body never between. Its bounds in its own frame (+0.15 m).
    bool      own_car = false;
    glm::mat4 own_inv{1.0f};
    glm::vec3 own_lo{0.0f}, own_hi{0.0f};
    // ... boxes the game adds itself (sound_occluder_add: a prop, a wall that has no collision box),
    // each with its material
    struct Occluder { uint32_t id; collision::AABB box; sound_occl::Mat mat; };
    std::vector<Occluder> occluders;
    uint32_t  next_occluder = 1;
    bool      occl_off = false;               // VIBE_NO_SOUND_OCCL=1
    // the cost: probes and the time they took since the last log
    int       probes = 0; double probe_us = 0.0, probe_us_max = 0.0; float cost_log_wait = 2.0f;
};

} // namespace vibe
