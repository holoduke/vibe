// THE SHARED WORLD STATE: the part of the world the presentation READS and never decides - which light is
// green, how far up a boom is, where the flares burn, where the sharks swim. On the machine that runs the
// server module (the host, or a machine alone) server::Server writes it each step; on a client
// server::show() fills it from what the host sent (views.h). The game draws from it either way.
// The level's set-up (where the lights and the booms stand) is the same on every machine and is put in by
// whoever loads the level (the game: vk_engine/signals.cpp, gates.cpp).
#pragma once

#include "npc/crossing.h"
#include "npc/door.h"
#include "npc/gate.h"
#include "npc/shark.h"
#include "npc/traffic_centre.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace vibe::server {

// A light's junction and a boom are known on the wire by their NAME (12 bits of its hash): the order the
// level's loader happened to make them in differs between machines and must not matter.
inline uint16_t name_id(const std::string& name) {
    uint32_t h = 2166136261u;
    for (unsigned char c : name) { h ^= c; h *= 16777619u; }
    return uint16_t((h ^ (h >> 12) ^ (h >> 24)) & 0xFFFu);
}

// One traffic light: the head a stream looks at, and the bar that holds vehicles at its stop line.
struct LightHead {
    glm::vec3 foot{0.0f};     // the pole's foot
    glm::vec3 bar{0.0f};      // the bar's middle (2 m past the stop line, in the lane)
    float     yaw = 0.0f;     // the way the traffic it faces drives (as a View's)
    int       junction = 0, approach = 0;      // the traffic centre's
    bool      barred = false; // (the server's: the bar is down)
    float     half_w = 0.5f;  // the bar's half width (kLightBarW; wider where a slip lane runs beside the lane)
    int       kind = 0;       // 0 a pole with a mast arm, 1 the bar alone (a head on another approach's pole), 2 a walkers' head (no bar; junction = its crossing)
};
// One gate's boom (npc/gate.h) and the bar on its lane while it is down.
struct GateBar {
    npc::GateBarrier g;
    std::string name;
    glm::vec3 bar{0.0f};
    float     yaw = 0.0f;
    bool      barred = false; // (the server's)
};

// Keys for things known by their names when the names are many (the doors: 171): name_id's 12 bits, and where two
// names meet, the next free one - given in the names' sorted order, so a machine that read the files in another
// order (a building placed later there) keys them alike. 0xFFFF: no key left (more names than 4096).
inline std::vector<uint16_t> unique_name_ids(const std::vector<std::string>& names) {
    std::vector<size_t> order(names.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return names[a] < names[b] || (names[a] == names[b] && a < b); });
    std::vector<uint16_t> out(names.size(), 0xFFFFu);
    std::vector<uint8_t> used(4096, 0);
    size_t n_used = 0;
    for (size_t i : order) {
        if (n_used >= used.size()) break;
        uint16_t id = name_id(names[i]);
        while (used[id]) id = uint16_t((id + 1u) & 0xFFFu);
        used[id] = 1; ++n_used; out[i] = id;
    }
    return out;
}

// One door (npc/door.h): what it is and how it stands. The host's Server steps it (step_doors); a client's
// follows what it is told (views.cpp show). On the wire a door is known by its key (unique_name_ids of the
// doors' names, vk_engine/doors.cpp), not by its place in the list (2026-12-05 review: a building placed later
// on one machine - the chapel, the launch site's - shifted every door after it).
struct DoorEnt {
    door::Def   def;
    door::State st;
    uint16_t    key = 0xFFFFu;   // its id on the wire (0xFFFF: none - not sent)
    glm::vec3   mid{0.0f};    // the doorway's middle (relevance, who is near)
    bool        at_it = false; // (the server's) somebody stands at an automatic door / one of the NPC world at a door on his way
    bool        blocked = false;
};

struct World {
    npc::TrafficCentre     centre;       // the junctions and their phases (a client: only the phases, as told)
    std::vector<LightHead> lights;
    npc::Crossings         crossings;    // every zebra of the world (npc/crossing.h; the level's loader puts them in: vk_engine/places/crossings.cpp)
    std::vector<GateBar>   gates;
    std::vector<DoorEnt>   doors;        // every door of the world (2026-12-04)
    std::vector<glm::vec3> flares;       // on the road before a scene the police hold
    npc::shark::World      sharks;

    // 0 green, 1 amber, 2 red
    int light(const LightHead& h) const { return centre.light(h.junction, h.approach); }
    // the door of a key on the wire (DoorEnt::key), -1 none
    int door_of(uint16_t key) const { for (size_t k = 0; k < doors.size(); ++k) if (doors[k].key == key) return int(k); return -1; }
};

// The bars' numbers as things that stand on the road (npc::Obstacle::id) and in the one space of all vehicles.
constexpr uint32_t kLightBarObstacle = 62000u, kGateBarObstacle = 63000u, kCrossBarObstacle = 64000u;
constexpr uint32_t kLightBarKey = 0xFFF000u, kGateBarKey = 0xFFE000u;
// The bar is narrow and in the outer half of its lane: whoever drives in that lane meets it, and the lane beside it
// stays free (a commuter brakes for what lies within its half width + the thing's + 0.3 m of its path: a bar as
// wide as the lane stopped the cars turning in past it, in the other lane - the junction locked again).
constexpr float kLightBarW = 0.5f;

}  // namespace vibe::server
