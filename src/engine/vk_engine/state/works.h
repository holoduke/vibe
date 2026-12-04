#pragma once
// The road works (its depot: vk_engine/works_depot.cpp, engine/works_depot.h; its teams in the game:
// vk_engine/works_world.cpp, npc/works.h): what the engine holds of them.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and holds a
// pointer to it (works_). Created by works_init(), freed by works_destroy().

#include "engine/vk_engine.h"
#include "game/level.h"
#include "game/collision.h"
#include "npc/works.h"

#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::WorksState {
    // ---- THE DEPOT. Read once at start from assets/works/depot.col (small): world positions.
    std::vector<collision::AABB> cols;          // colliders (given out only while the model is in)
    std::vector<glm::vec3> lamps;               // the floodlights: night
    std::vector<glm::vec4> room_lights;         // in the office, the shed, the cabin
    std::vector<glm::vec4> bays;                // where the teams' vehicles stand, and their yaw
    glm::vec3 gate{0.0f};
    glm::vec3 base{0.0f};                       // the model's origin in the world
    bool   col_ok = false;
    // THE MODEL, STREAMED (as the quarry's): read on a worker when the eye comes near, made into GPU parts
    // a few a frame, swapped in; given back beyond.
    enum Stage { Out, Reading, Building, In };
    Stage stage = Out;
    std::future<std::vector<game::MeshGroup>> job;
    std::vector<game::MeshGroup> groups;
    size_t next = 0;
    std::vector<CastleMeshGpu> parts, building;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    size_t tris = 0;
    bool   warned = false;
    // ---- THE TEAMS (npc/works.h): the simulation, made once the roads are there; their units this frame.
    std::unique_ptr<npc::Works> sim;
    bool   tried = false;
    float  send = 0.0f, log_t = 0.0f, scan = 0.0f;
    std::vector<npc::Works::Unit> units;
    std::vector<npc::Works::Patch> patches;
    size_t view0 = 0;                           // the first view of theirs in npc_views_ (team t: view0 + 6 t + 0 tipper, 1 van, 2 roller's driver, 3..5 the crew)
    size_t n_views = 0;
    std::vector<uint32_t> reported;             // the craters already given to the queue (their ids)
    // WHAT IS DRAWN BY THE GAME ITSELF (works_place), from `first` in jeep_draw_: per team the roller (front, rear,
    // two drums), the tipper's body, tailgate, load and ram (as the quarry's lorries have), the van's light bar and
    // its load of cones, kCones cones, the crew's tools, the heap in the hole; then the patches.
    bool   parts_made = false;
    size_t first = 0;
    struct Slot { size_t at = 0, n = 0; };
    Slot   s_front, s_rear, s_drum, s_body, s_gate, s_load, s_ram, s_bar, s_stack, s_cone, s_rake, s_shovel, s_heap;
    size_t per_team = 0, patch0 = 0;
    std::vector<float> drum_spin;               // (radians, per team)
    std::vector<float> fill_shown;              // (per team: the fill the ground has been given so far - a copy of the host's works it out from the state)
    std::vector<uint32_t> fill_job;
    size_t patches_laid = 0; uint64_t patch_sig = 0;
    bool   cam_done = false;
    float  cpu_ms = 0.0f, cpu_peak = 0.0f; int cpu_n = 0;
};

} // namespace vibe
