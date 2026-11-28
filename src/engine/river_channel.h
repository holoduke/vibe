#pragma once
// The river's natural channel (terrain.cpp): a light header - no Vulkan - for the placement code.
#include <glm/vec2.hpp>

namespace vibe {

// The river's natural channel at (x, z) (terrain.cpp river_section / river_profile; shaders/
// world_map.glsl wm_riv_sec): s = metres down the course (weighted over the nearest reaches),
// y = across it (bent metres, + = left of the flow), W = the waterline's half width, Dt = the
// deepest line's depth, P = pool (1) / riffle (0), b = the bend (-1..1, + turning left: the inside
// is + y), Dm / U = the section's mean depth and speed (m/s), pool = the stone bridge's pool weight
// (there the old channel stands). False more than 60 m from it or off home's chart.
struct RiverChannel { float s = 0.0f, y = 0.0f, W = 12.0f, Dt = 2.0f, P = 0.5f, b = 0.0f, Dm = 1.5f, U = 1.0f, pool = 0.0f, drop = 0.0f; };   // (drop: how far the water stands under the datum here)
bool world_river_channel(float x, float z, RiverChannel& out);
// A point on the channel's world centre line s metres down the course (the course point less the
// wander, solved by Newton: the wander moves it up to 17 m), and the way it flows there.
glm::vec2 world_river_centre(float s, glm::vec2* dir = nullptr);

} // namespace vibe
