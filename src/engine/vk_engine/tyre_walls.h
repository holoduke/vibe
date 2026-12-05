#pragma once

// THE RACE TRACK'S TYRE WALLS as the track hands them over (2026-12-05; places/tyre_walls.cpp, the rules
// engine/tyre_wall.h, docs/ARCHITECTURE.md "The tyre walls"). race_track.cpp gives each 2.4 m piece of wall at
// start-up: its middle on the ground plan, its way along the track (unit), the ground's height under a point
// (home coordinates); a walkers' box for each of its stacks is put into `walk` (taken out while the wall is loose,
// put back when it is built again).

#include "game/level.h"

#include <glm/glm.hpp>

#include <vector>

namespace vibe::tyre_walls {

using GroundFn = float (*)(float x, float z, const void* ctx);
// side: which way from the line the wall stands (-1 / +1, as race_track.cpp's out: along (-fwd.y, fwd.x) times it)
void add(glm::vec2 at, glm::vec2 fwd, float side, GroundFn ground, const void* ctx, std::vector<collision::AABB>& walk);
int  count();          // pieces handed over
bool near_one(glm::vec2 at, float r);      // a piece already handed over within r of `at` (its middle)
bool off();            // VIBE_TYRES_OLD=1: the old solid walls (race_track.cpp merges its kit's piece as before)

}  // namespace vibe::tyre_walls
