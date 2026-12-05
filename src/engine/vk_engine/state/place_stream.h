#pragma once
// PLACES STREAM (2026-12-04; docs/ARCHITECTURE.md "Places stream"). The owner: "every object has a
// simplified version loaded at start, replaced by higher detail through the streaming engine, and
// unloaded when not needed".
//
// The level's own buildings - the launch site, the station, the tower, the hospital, the pavilion,
// the villas, whatever a content function pushes into world_.meshes - were all put on the graphics
// card whole at start-up, each part with its ray-tracing structure, and stayed there. Now:
//   WHICH   every mesh of world_.meshes whose box's middle lies in the outline of a PLACE of the
//           level's file (assets/world/<level>.places, engine/world_places.h) belongs to that
//           place's stream. Nothing names a place in code: a place that is registered and whose
//           content is in world_.meshes streams. What stands in no place (the castle on its rock,
//           bridges, lamp posts, gravestones) is resident as before; so are glass (the glass pass
//           holds on to its part), what sways, and plants.
//   FAR     at start-up a streamed part is only its FAR VERSION: the coarsest of its levels made
//           beforehand (engine/mesh_lod.h) that is still within kFarError of the surface, with only
//           the corners that level uses - a few per cent of the part - and that version's own
//           ray-tracing structure (a far building still throws its shadow). A part that is fine
//           detail (LevelMesh::show_m) has none: it is not drawn from far anyway.
//   NEAR    within r_in of the place's box (all its parts' boxes) the levels of every part are
//           read on a worker (jobs::Background), then the parts are made on the main thread, a
//           budget of triangles a frame, uploads and BLAS builds not waited for (mesh.h
//           "asynchronous uploads"). A part is shown in place of its far version once its
//           ray-tracing structure is built. Beyond r_out the parts are given back (freed a few
//           frames later) and the far versions stand again.
//   NOT STREAMED: colliders (world_.aabbs: boxes in 128 m cells, a body only near something -
//           static_cells.h), lamps, doors (their own kit, near the eye: doors.cpp), nav files.
//           They never depended on a mesh being on the card: a walker, a car, an NPC or a late
//           joiner finds the place solid whatever is drawn. COLLISION IS THERE BEFORE THE PICTURE.
//   START   the places within r_in of where the player stands are made whole before the first
//           frame (prime, from build_castle_mesh_blas: the saved position is known by then).
// The parts keep their slot in castle_meshes_ (an unloaded one has no vertex buffer and is not
// in mesh_parts_now): indices and pointers into it stay good (glass, loose objects, the static
// clusters - whose index lists are over the part's own corners and fit the part made again).
// Hooks: VIBE_NO_PLACE_STREAM=1 (everything whole at start, as before), VIBE_PLACE_IN=<m> /
// VIBE_PLACE_OUT=<m>, VIBE_LOG_PLACES=1 (every load and give-back with its time and triangles,
// and a line every 600 frames: parts and megabytes resident). VIBE_PLACE_FAR_ONLY=1: never load
// (a picture of the far versions from close by).

#include "engine/mesh_lod.h"
#include "engine/vk_engine.h"

#include <future>
#include <string>
#include <vector>

namespace vibe {

struct VulkanEngine::PlaceStreamState {
    enum Stage : uint8_t { Out, Preparing, Building, In };
    struct Place {
        std::string id;
        glm::vec3 bmin{1e9f}, bmax{-1e9f};
        std::vector<int> parts;                 // castle_meshes_ slots
        std::vector<int> lmi;                   // their world_.meshes
        Stage stage = Out;
        size_t next = 0, tris = 0;
        std::future<std::vector<MeshLods>> job;
        std::vector<MeshLods> lods;
        double t_ask = 0.0;
    };
    std::vector<Place> places;
    // (start-up only: a streamed mesh's far version before it is on the card - prep_far, then make_far)
    struct FarPrep { game::LevelMesh fm; bool fine = false, whole = false, done = false; };
    std::vector<FarPrep> prep;                  // by world_.meshes index
    std::vector<int> lm_place;                  // by world_.meshes index: its place, -1 = resident
    std::vector<CastleMeshGpu> far_ver;             // by castle_meshes_ slot (no vertex buffer: no far version)
    std::vector<uint8_t> fresh;                 // by slot: made just now, its ray-tracing structure perhaps not built yet
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    float r_in = 420.0f, r_out = 560.0f;
    bool off = false, log = false, far_only = false;
    size_t far_tris = 0, full_tris = 0;         // of the streamed parts: their far versions, the parts whole
    uint64_t ticked = ~0ull;

    static constexpr float kFarError = 0.45f;   // (m: at 420 m about a pixel of a 1080-line picture)
    static constexpr size_t kFrameTris = 60000; // made a frame while a place comes in
    static constexpr double kFrameMs = 2.0;     // ... and at most this long a frame (engine/frame_budget.h; the first part always)

    static void setup(VulkanEngine& E);                                         // which mesh belongs to which place
    static void prep_far(VulkanEngine& E, size_t lmi);                          // the far version's corners and triangles (no GPU work)
    static CastleMeshGpu make_far(VulkanEngine& E, size_t lmi, int place);      // the far version + the slot's empty part
    static void prime(VulkanEngine& E);                                         // the places round the player, whole, now
    static void tick(VulkanEngine& E);                                          // once a frame
    static const CastleMeshGpu* shown(VulkanEngine& E, size_t slot);            // what stands in the slot now (nullptr: nothing)
    static void destroy(VulkanEngine& E);
    static bool load_part(VulkanEngine& E, Place& P, size_t k);
    static void give_back(VulkanEngine& E, Place& P);
};

}  // namespace vibe
