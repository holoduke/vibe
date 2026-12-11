#pragma once

// THE ROAD NETWORK AS A FILE (2026-12-10, planet-scale loading step 4 "highways as data"; docs/ARCHITECTURE.md
// "Highways as data: the bake").
//
// highway::build used to FIND every road at every start: dynamic programmes over the land for the course, the
// castle lane, the south highway and its interchange, the package roads' searches, the tracks - 774 ms on the
// home level, 2.7 s with 5 000 places (the searches ask the ground, the ground asks the places). The roads do not
// change between starts unless what they are made from changes, so they are found ONCE, at the author's desk
// (`vibe_roadbake`, which runs the same builder), and the game reads the result:
//
//   assets/world/home.roadnet   every piece of state highway::build makes - each line's points, metres, width
//                               class and flags, the bridges and flyovers, the junction records in the shaders'
//                               order, the roads' ids, the special points (the lane's end, the tower's gate, the
//                               mine's stop, the pull-out, the south highway's stations ..) - as their exact bits.
//                               NOT the cell index (made from the lines when they are read) nor the GPU field
//                               (baked from the lines, as before).
//
// A bake holds the SIGNATURE of its inputs (inputs() below): the builder's version (kBuilderVersion in highway.cpp:
// bump it when the builder or the land's formula changes what a road is), the water level, home.places, every place
// package's places and roads text, the race track's file, and the values of the hooks that change what build makes.
// When the game's inputs differ, the file is not used: one log line says so and the roads are searched as before -
// an old file costs start-up time, never a wrong road. VIBE_ROAD_BAKE=0: never read it (always search).
// VIBE_ROAD_BAKE_VERIFY=1: search, then compare the state bit for bit with the file and log the answer.
//
// The test (tests/test_road_bake.cpp, [roadbake]): a searched network written and read back is the same state bit
// for bit and answers every query alike; the shipped file, when its inputs are today's, IS the searched network.

#include <cstdint>
#include <string>
#include <vector>

namespace vibe::highway::roadnet {

constexpr const char* kFile = "asset:world/home.roadnet";
constexpr float kWaterLevel = 20.9f;          // the level the shipped bake is made for (the settings' default)

// The signature of what build() would make at this water level (cheap: a hash of a few texts).
uint64_t inputs(float water_level);
// The network that is built now, as a file's bytes (empty when there is none).
std::vector<uint8_t> save(float water_level);
// Makes the network from a file's bytes: false (and why) when the bytes are not a bake of these inputs - nothing is
// changed then. The network must not be built yet (reset() first).
bool load(const std::vector<uint8_t>& file, float water_level, std::string* why = nullptr, bool any_inputs = false);
// (any_inputs: also a bake of other inputs - an older builder's, to look at what it made: vibe_roadbake --baked. Never in the game.)
// The state alone as bytes (what save() writes after its head): the tests compare two networks with it.
std::string state();
// Builds by searching, whatever lies on disk (the tool, the tests).
void search(float water_level);
// Forgets the network (the tool, the tests): ready() is false after it.
void reset();
// How the network now held was made: "bake", "search" or "" (none).
const char* source();
// The hooks whose values are part of the signature (the test holds highway.cpp's getenv calls to this list).
const std::vector<const char*>& hooks();

}  // namespace vibe::highway::roadnet
