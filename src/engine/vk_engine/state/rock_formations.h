#pragma once
// Rock formations (vk_engine/rock_formations_gpu.cpp): what the engine holds of them.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and
// holds a pointer to it (rockf_). Created on first use and freed by rockf_destroy().

#include "engine/vk_engine.h"
#include "engine/vk_engine/rock_formations.h"

#include <array>
#include <future>
#include <memory>
#include <unordered_map>
#include <vector>

namespace vibe {

struct VulkanEngine::RockfState {
    bool tried = false, ok = false;
    // The kit on the GPU: one mesh and one ray-tracing structure per piece and level, made
    // when a formation first needs it, given back when none has for a while.
    struct Level { CastleMeshGpu part; bool made = false; uint32_t last_used = 0; uint32_t tris = 0; };
    std::vector<std::array<Level, rockf::kLevels>> kit;
    std::vector<int8_t> level;                  // per formation: the level it is drawn at now, -1 = not drawn
    std::vector<uint8_t> traced;                // per formation: 1 = in the ray-tracing structure (near: its shadow, bounce light), 0 = drawn only (far)
    // What is drawn and traced this frame: a copy of the level's part per formation, with its
    // place (the copies share the kit's buffers and own nothing).
    std::vector<CastleMeshGpu> draw;
    uint32_t tris = 0;                          // triangles in `draw`
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;      // kit levels given back, waiting out the frames in flight
    // Collision is the rock's own surface (rockf::collision_triangles). The physics world holds
    // one mesh per piece (built once on a worker) and a static body per formation near the
    // player - the car, crates and debris touch the rock itself; the walker has the world-space
    // triangles of the formations very near (game/tri_collision.h).
    bool phys_requested = false;
    std::unordered_map<int, uint32_t> bodies;                             // formation -> PhysicsWorld::add_mesh_instance
    std::unordered_map<int, std::unique_ptr<tricol::Mesh>> walk;          // formation -> its triangles in the world
    std::vector<const tricol::Mesh*> walk_near;                           // those near the player now
    // The walker's triangles of the formations coming near, made on a worker (rockf_poll); a result of an
    // older epoch (a slot replaced, the colliders dropped meanwhile) is not taken.
    struct WalkBatch { uint32_t epoch = 0; std::vector<std::pair<int, std::unique_ptr<tricol::Mesh>>> meshes; };
    std::future<WalkBatch> walk_job;
    uint32_t walk_epoch = 0;
    glm::vec3 cols_at{1e9f};
    // The tops picture (rockf_tops_poll): where its window stands, what was in it.
    glm::ivec2 tops_c{INT32_MAX, INT32_MAX};
    uint64_t   tops_sig = 0;
    bool       tops_empty = true;
    std::vector<float> tops_px;
    // The cliff walls (rock_cliffs.cpp): the rule's ground and keep-out kept from placement; ALL
    // formations = the fixed list, then the cliff slots (index = fixed count + slot); each slot's
    // generation as last seen (a change: that formation was given back or replaced).
    rockf::Env env;
    bool env_ok = false;
    // the keep-out (roads, station, castle, airfield, ...) given the boxes to keep clear of
    std::function<bool(float, float, float, const std::vector<collision::AABB>&)> keep_out;
    std::vector<rockf::Inst> all;
    std::vector<uint32_t> slot_gen;
    bool all_dirty = true, force_draw = false;
};

} // namespace vibe
