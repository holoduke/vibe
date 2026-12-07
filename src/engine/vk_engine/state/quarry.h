#pragma once
// The sandstone quarry (vk_engine/quarry.cpp; its place and ground: engine/quarry.h; its lorries:
// npc/quarry.h): what the engine holds of it.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and
// holds a pointer to it (quarry_). Created by quarry_init(), freed by quarry_destroy().

#include "engine/vk_engine.h"
#include "game/level.h"
#include "game/collision.h"
#include "npc/quarry.h"

#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

struct CrusherSynth;

struct VulkanEngine::QuarryState {
    // Read once at start from assets/quarry/quarry.col (small): world positions.
    std::vector<collision::AABB> cols;          // colliders (given out only while the model is in)
    std::vector<glm::vec3> lamps;               // the floodlights: night
    std::vector<glm::vec4> room_lights;         // in the cabins
    struct Noise { std::string kind; glm::vec3 at; };
    std::vector<Noise> noises;                  // the crusher, the screen, the machines
    glm::vec3 base{0.0f};                       // the model's origin in the world
    // THE MODEL, STREAMED (as the airfield's): read on a worker when the eye comes within kIn of the
    // yard, made into GPU parts a few a frame, swapped in; given back beyond kOut.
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
    // THE LORRIES (npc/quarry.h): the simulation, made once the roads are there; their units this frame.
    std::unique_ptr<npc::Quarry> sim;
    bool   tried = false;
    float  send = 0.0f, log_t = 0.0f;
    std::vector<npc::Quarry::Unit> units;
    size_t view0 = 0;                           // the first lorry's view in npc_views_ (lorry k: view0 + k)
    float  gone[npc::Quarry::kFleet] = {};      // (a lorry just taken by a player: hidden while the host's state has not said so yet - jeep.cpp npc_car_make)
    // WHAT TIPS, drawn by the game (quarry_place_loads), from `first` in jeep_draw_: for each carrier (the ten
    // lorries, then every players' tipper of jeep_all_) `per` parts - the tipper body's groups
    // (assets/tipper/tipbody.mesh: `n_body`), the tailgate's (`n_gate`), the load's heap, the ram's barrel and rod;
    // then kDropHeaps heaps left where loads were tipped (a ring: `heap_next`).
    bool   parts_made = false;
    size_t first = 0, per = 0, n_body = 0, n_gate = 0, heaps0 = 0;
    int    carriers = 0, heap_next = 0;
    std::vector<uint8_t> left;                  // (lorry k has left its heap at this drop)
    bool   cam_done = false;                    // (VIBE_QUARRY_CAM: the eye has been put by a tipping lorry)
    std::vector<float> dust_acc;                // (wheel dust off the yard's ground, per lorry)
    float  plant_dust = 0.0f;
    // the crusher's sound: a stream synthesised as it plays (quarry.cpp CrusherSynth)
    std::unique_ptr<CrusherSynth> synth;
    uint32_t snd = 0;
};

} // namespace vibe
