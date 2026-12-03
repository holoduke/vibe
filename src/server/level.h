// THE LEVEL AS THE SERVER NEEDS IT, IN A FILE (assets/world/home.server.level).
//
// The game's engine puts its level together at start-up from the terrain's formula, the roads' centre lines
// (engine/highway.h), the places (assets/world/home.places) and code that knows where each thing stands
// (vk_engine/npc_world.cpp, signals.cpp, gates.cpp). None of that can run without the engine yet - so the
// engine WRITES DOWN what came out, and the server module reads it alone:
//   * the coast road's course (points every 2.5 m at the lane's height: npc::Road),
//   * every site's nav file with its origin, in the order they were given (the first: the service station),
//   * the soldiers' run,
//   * the junctions with their approaches, the lights' heads, the booms.
// `vibe_server assets/world/home.server.level` runs the real station, road, lights and booms with no window.
// Written by the game with VIBE_DUMP_LEVEL=<path> (vk_engine/net_audit.cpp), once the world stands; write it
// again whenever a road, a site, a light or a gate moved (the file's first line carries the count it checks).
// NOT IN IT YET (docs/ARCHITECTURE.md "The server module" lists why): the commuters' lanes, the open land
// for the hikers, the ambulances' and the lorries' ways, the taxiways, what people hear.
#pragma once

#include "npc/npc.h"
#include "server/world.h"

#include <glm/glm.hpp>

#include <string>
#include <utility>
#include <vector>

namespace vibe::server {

struct Level {
    float water_level = 0.0f;
    float road_step = 2.5f;                     // between two points of the course
    std::vector<glm::vec3> road;                // closed: after the last comes the first
    std::vector<std::pair<std::string, glm::vec3>> sites;
    std::vector<glm::vec3> run;
    std::vector<npc::TcJunction> junctions;
    std::vector<LightHead> lights;
    std::vector<GateBar> gates;
};

// What stands now, as a level (the engine's dump): the road is asked every `road_step` m.
Level level_of(const npc::World& npcw, const World& w, float water_level);
bool  save_level(const Level& l, const std::string& path);
bool  load_level(Level& l, const std::string& path);
// The course as the NPC world asks for it (the direction over a car's length, as the engine's).
npc::Road level_road(const Level& l);
// Puts the level into a fresh NPC world (road, sites, run - then populate it) and a fresh server world
// (junctions, lights, booms). False: a nav file is missing (said in `why`).
bool  build_level(const Level& l, npc::World& npcw, World& w, std::string* why = nullptr);

}  // namespace vibe::server
