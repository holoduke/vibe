#pragma once
// What breaks beside the road (places/roadside_break.cpp): its state. Private to that file - vk_engine.h only
// knows the name and holds a pointer (rbreak_), made on first use and freed in rbreak_destroy.

#include "engine/vk_engine.h"
#include "engine/prop_break.h"
#include "engine/vk_engine/roadside_props.h"

#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::RoadBreakState {
    // A thing that does not stand whole in its chunk: standing loose (shot - it swings on its post) or fallen
    // (a body of the physics while it moves, then still where it came to lie). Drawn as parts of its own.
    struct Piece {
        uint32_t id = 0;
        roadside::Item it;
        bool     fallen = false;
        uint32_t body = 0, ground = 0;           // the physics' body while it moves, and the ground patch under it
        float    t = 0.0f;                       // seconds since it fell
        glm::mat4 xf{1.0f}, xf_prev{1.0f};
        std::vector<CastleMeshGpu> parts;
        uint32_t rev = ~0u;                      // the session's State::rev its parts were made at
        std::vector<PhysicsWorld::StaticBox> boxes;      // own frame
        glm::vec3 lo{0.0f}, hi{0.0f};            // own frame bounds of its meshes
        bool     moved = false;
        float    knock_t = 0.0f;                 // (a lying piece a car knocked on: not again for this long)
    };
    std::vector<Piece> pieces;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;     // frames left, parts waiting to be destroyed
    std::vector<int> remake;                     // roadside chunks to make again (something in them broke)
    std::vector<int> remake_slow;                // (chunks whose things were put on the ground again: made again one a frame - track_seat)
    std::vector<roadside::Item> scratch;
    std::vector<uint32_t> keep_clear;            // (this frame: what stays out of the car's way - prop_break::Session car_clear, rbreak_tick)
    float scan_t = 0.0f;                         // the session's list is looked through for pieces to bring back twice a second
    float hole_t = 0.0f;                         // (a piece's mesh with new holes: made again at most ten times a second)
    // counts for the log (VIBE_LOG_BREAK)
    int n_car = 0, n_shot = 0, n_blast = 0, n_told = 0;

    // (roadside_break.cpp; members of this struct so that they may use the engine's own parts)
    static Piece* piece_of(RoadBreakState& R, uint32_t id, bool make);
    static void piece_mesh(Piece& P, std::vector<game::LevelMesh>& lms);
    static void fall(VulkanEngine& E, uint32_t id, glm::vec3 v, glm::vec3 spin, uint8_t why, bool tell, const char* what);
    static void launch(VulkanEngine& E, Piece& P, glm::vec3 v, glm::vec3 spin);      // (its body of the physics, where it is drawn now, and its ground)
    static void track_seat(VulkanEngine& E);                                         // (the track's things on the ground as drawn)

    // THE TYRE WALLS (places/tyre_walls.cpp, engine/tyre_wall.h; their state is that file's): called from the
    // rbreak_* calls of the same names.
    struct Tyres;
    static void tyres_tick(VulkanEngine& E, float dt);
    static void tyres_parts(std::vector<const CastleMeshGpu*>& out);
    static bool tyres_bolt(VulkanEngine& E, glm::vec3 a, glm::vec3 seg, float& t_best, uint8_t* mat);
    static void tyres_blast(VulkanEngine& E, glm::vec3 pos, float radius);
    static void tyres_told(VulkanEngine& E, uint32_t to, const float* a, const float* b, float v, uint32_t from);
    static void tyres_destroy(VulkanEngine& E);
};

}  // namespace vibe
