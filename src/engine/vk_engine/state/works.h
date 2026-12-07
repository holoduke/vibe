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
    // THE FAR STAND-IN (engine/far_model.h, 2026-12-07): the model's coarse levels merged by material, made on a worker
    // at start-up and drawn whenever the model itself is not in - before, nothing of the place was drawn out there.
    std::future<std::vector<game::LevelMesh>> far_job;
    std::vector<CastleMeshGpu> far_parts;
    bool far_asked = false;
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
    // ---- THE RECOVERY TRUCKS (2026-12-05, npc/works.h Tow): their state this frame; their views from tow_view0
    // (truck i: tow_view0 + 2 i, the wreck it carries: + 1); the wrecks reported (the NPC world's view numbers)
    std::vector<npc::Works::Tow> tows;
    size_t tow_view0 = 0;
    std::vector<uint32_t> wrecks_told;
    std::vector<npc::RoadGraph::LineIn> road_lines;     // (the highway's lines the graph was made of; the commuters' lanes are added once there)
    bool   lanes_added = false;
    size_t tow_first = 0, tow_per = 0, tow_bed_n = 0;      // (in jeep_draw_ from tow_first, per truck: its deck's parts (tow_bed_n), its light bar's)
    std::vector<int> tow_beacon;                // (... which of them flash, and in which half of the beat)
    std::vector<glm::vec3> tow_lo, tow_hi;      // (... each one's own box)
    // WHAT IS DRAWN BY THE GAME ITSELF (works_place), from `first` in jeep_draw_: per team the roller (front, rear,
    // two drums), the van's light bar and its load of cones, kCones cones, a cone in each man's hands, a rake, a
    // shovel, the loose fill in the hole. (The tipper's body, tailgate, load and ram: quarry.cpp quarry_place_loads.)
    bool   parts_made = false;
    size_t first = 0, per_team = 0;
    struct Inst { size_t at = 0, n = 0; };      // (a thing's parts, counted from a team's first part)
    std::vector<Inst> inst;
    std::vector<glm::vec3> lo, hi;              // (each part's own box, by its place in a team's parts)
    std::vector<std::pair<size_t, int>> beacons;       // (a team's parts that flash, and which half of the beat)
    glm::vec4 beacon_on{0.0f};
    std::vector<float> drum_spin;               // (radians, per team)
    // what the ground has been given so far (every machine works it out from the teams' states)
    std::vector<float> fill_shown;
    std::vector<uint32_t> fill_job;
    std::vector<glm::vec3> patch_done;          // (patches whose hole's record is gone)
    // THE PATCHES of fresh asphalt: meshes laid on the ground as it is, made again when the list or the ground changes
    std::vector<CastleMeshGpu> patch_gpu;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> patch_retired;
    uint32_t patch_rev = ~0u; size_t patch_n = ~size_t(0); glm::vec3 patch_eye{1e9f};
    // tests
    bool   cam_done = false;
    int    shot_phase = -1, shot_n = 0; float shot_t = 0.0f; bool shot_due = false;
    double cpu_ms = 0.0, cpu_peak = 0.0; int cpu_n = 0;
    std::vector<float> dust_acc;
};

} // namespace vibe
