#pragma once
// WHAT STANDS ROUND THE DIRT RACE TRACK (2026-12-06; the owner: "can you add much more objects to the dirt track.
// also destructable objects. maybe also a ramp on some places"). docs/ARCHITECTURE.md "The race track dressed".
//
// The first kit (race_track.cpp: tyre walls, corner boards, round bales, marker posts, the gantry, the paddock's
// sheds) left the lap bare. This header says WHERE the dressing goes - rules over the track's own data (its
// corners, its ramps, its spectators' banks, its start), no engine types, tested by tests/test_track_dress.cpp
// [track][dress]. vk_engine/places/race_track.cpp puts the kit's pieces there (tools/track/make_track_dress.py ->
// assets/track/dress.mesh); the loose ones are handed to what breaks beside the road (engine/prop_break.h,
// places/roadside_break.cpp) - they are streamed, drawn by 128 m cell, and scatter or snap when a car, a shot or a
// blast meets them.
//
// The rules, as a grass-roots circuit is dressed:
//   every bend            cones along the inside edge; oil drums at its entry and exit on the inside; a marshal's
//                         post (with a crate and a drum) before it on the outside; advertising hoardings behind
//                         its outside
//   a fast bend (r >= 30) walls of small straw bales along the outside (the tight ones have the tyre walls)
//   a tight bend (r < 30) distance boards 3 - 2 - 1 before it
//   the start straight    a row of straw bales between the track and the paddock, flag poles either side
//   a spectators' bank    a wooden fence along its foot
//   a half-width ramp     cones along its foot on the track, low red and white boards up its side, flag poles at its
//                         face and lip
//   round the lap         wooden light poles, on alternate sides
//   the file's `prop`s    clusters: `pallets`, `crates`, `barrels`, `cones`, `bales` (cluster()); any other name is
//                         one piece of the kit that stands (a tent, the stand, a toilet ...)
// NOTHING stands on the firm dirt but the ramps' cones, nothing in the access road or the pit lane (nor between the lane and its wall), nothing in another thing
// (make() refuses a place that is taken: the first kit's pieces, the tyre walls' line, the file's props).
#include "engine/race_track.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace vibe::track_dress {

enum class What : uint8_t { Stand = 0, Cone, Barrel, StrawBale, Hoarding, Fence, Crate, Pallet, FlagPole, LightPole, DistBoard, kCount };

struct Thing {
    std::string piece;              // the kit's piece
    What  what = What::Stand;
    glm::vec2 p{0.0f};              // on the ground plan (home coordinates: x, z)
    glm::vec2 fwd{1.0f, 0.0f};      // the piece's +X (unit); its face (+Y, the driver's left of it) looks at the track
    float lift = 0.0f;              // over the ground: one that lies on another
    float r = 0.3f;                 // the round its foot takes (m)
    bool  walk = false;             // solid for a walker while it stands
    bool  on_track = false;         // (a ramp's cones and side boards: on the firm dirt on purpose)
};

// Everything the rules place along the lap, in a fixed order (the same on every machine: a thing's number is its id
// on the network).
std::vector<Thing> make(const race_track::Track& t);
// A `prop` of the file that is a cluster of loose things: true and the things added, false for a piece that stands.
bool cluster(const race_track::Prop& p, std::vector<Thing>& out);

}  // namespace vibe::track_dress
