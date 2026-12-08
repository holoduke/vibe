#pragma once
// Enemy aircraft (combat.cpp): its state.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct
// and holds a pointer to it (spacejet_), so a change here rebuilds those files and not the
// whole engine. Created and freed in vk_engine/private_state.cpp.

#include "engine/vk_engine.h"
#include "game/air_traffic.h"

namespace vibe {

struct VulkanEngine::SpacejetState {
    std::vector<SpacejetMesh>   meshes;
    std::vector<SpacejetFlight> flights;
    glm::vec3 centre_offset{0.0f};      // gltf bbox-centre, applied per draw
    float     base_scale      = 1.0f;   // gltf-bbox-derived scale
    float     half_h          = 0.6f;   // half the model's height at scale 1 (an aircraft on the ground: airfield.cpp)
    std::vector<JetChunk> chunks;
    float     spawn_timer     = 1.0f;   // first wave after 2s
    uint32_t  rng_state       = 0xC0DEFEEDu;
    uint32_t  next_id         = 0;
    // Where the aircraft patrol (x, z, radius m): the castle, the launch site (the base with the
    // pad, the pavilion and the station) and the open sea beyond the coast east of it. Made once
    // (props.cpp jet_zones), [0] is the castle.
    std::vector<glm::vec3> zones;
    glm::vec2 zone_mid{0.0f};
    float     zone_reach = 1350.0f;   // waves come in from this far beyond the middle

    // THE AIR TRAFFIC (2026-12-08; game/air_traffic.h): the schedule's clock and where it stands, the coast the routes
    // are made from, each flight's route (by its id), and the airfield's movements waiting for the runway.
    game::air::Coast coast;
    bool      coast_ready = false;
    double    air_t = 0.0;            // the schedule's clock (s): the session's clock in multiplayer, else the game's
    uint32_t  air_seed = 0;
    game::air::Clock air_clock;
    struct Route {
        uint32_t id = 0;              // the flight that flies it (its leader)
        uint32_t seed = 0;
        game::air::Kind kind = game::air::Kind::Patrol;
        int      sortie = -1;         // the schedule's number (for the log)
        std::vector<game::air::Wp> wps;
        size_t   next = 0;
        glm::vec2 exit_dir{1.0f, 0.0f};
        float    speed = 125.0f;
        bool     leaving = false;
    };
    std::vector<Route> routes;
    Route* route_of(uint32_t id) { for (Route& r : routes) if (r.id == id) return &r; return nullptr; }
    struct FieldMove { game::air::Sortie s; double since = 0.0; };
    std::vector<FieldMove> field_moves;      // the airfield's arrivals and departures due (airfield.cpp airfield_jets_tick)
};

} // namespace vibe
