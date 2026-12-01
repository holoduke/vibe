#pragma once
// The ambulance service in the game (vk_engine/medic_world.cpp; the service itself is npc/medic.h):
// the hospital's ways as read from hospital.col, the service, the stretchers' drawn parts, the cases
// of the bodies that fell. Private to medic_world.cpp; vk_engine.h holds a pointer (private_state.cpp
// makes and frees it).
#include "engine/vk_engine.h"

#include "npc/medic.h"

#include <memory>
#include <vector>

namespace vibe {

struct VulkanEngine::MedicState {
    npc::MedicSite site;                   // (world coordinates; filled while the hospital is placed: rocket.cpp)
    bool      placed = false;              // the hospital is there
    glm::vec3 base{0.0f};                  // its origin
    std::unique_ptr<npc::Medic> sim;       // made once the roads are built
    bool      tried = false;               // (made, or found it cannot be)
    float     send = 0.0f;                 // host: till the next state goes out
    float     log_t = 0.0f;
    float     move_t = 0.0f;               // till the cases' bodies are looked at again (they slide)
    std::vector<npc::Medic::Unit> units;
    // the stretchers: three drawn parts each (frame, mattress, the body under its sheet) from `first` in jeep_draw_
    bool      parts_made = false;
    size_t    first = 0;
    // views: where the service's first view is in npc_views_ (the ambulance k: first + 3k; its crew +1, +2)
    size_t    view0 = 0;
    float     gone[npc::Medic::kFleet] = {};   // (an ambulance just taken by a player: hidden while the host's state has not said so yet - jeep.cpp npc_car_make)
    bool      cam_done = false;            // VIBE_MEDIC_CAM: the eye has been put by the work
    int       reported = 0, fetched = 0;
};

}  // namespace vibe
