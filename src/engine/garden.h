#pragma once

// Garden and house plants: what grows in the planters, pots and beds of the buildings.
//
// The buildings' Blender scripts (tools/*/make_*.py) build the CONTAINERS only - a planter's box and
// its soil, a pot - and write where they are into the building's .col file:
//   planter <x0> <z0> <x1> <z1> <soil y> <in|out> [mixed|hedge|grass]   a bed (box planter, island, hedge line)
//   pot     <kind|any> <x> <y> <z> <radius> <in|out>                    a pot; y = its soil
//   plant   <kind> <x> <y> <z> <height> <in|out>                        one plant of a kind, standing at (x, y, z)
// (game space from the building's origin: x east, y up, z south). This file is the rule that fills
// them: which plants, how big, where in the bed. The plants themselves are grown by the foliage
// generator (eztree.h: topiary for the clipped shrubs, leaf blades and clumps for grasses and house
// plants) as vegetation archetypes (world_props.cpp build_veg_archetypes, flagged `garden`) and drawn
// by the vegetation system like the woods - culled and given their level of detail on the GPU, ray
// traced, shadowed; leaves lit as leaves (material id 2). Indoors they stand still (no wind).
//
// No engine types: tests/test_garden.cpp.

#include "engine/eztree.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace vibe::garden {

enum Kind : int {
    BoxBlock = 0,    // clipped boxwood, a block (rows of them read as a clipped hedge)
    BoxBall,         // clipped boxwood, a ball
    Grass,           // ornamental grass: a fountain of arching blades
    Tree,            // a small tree for a large planter (a young birch or maple)
    Ficus,           // weeping fig, a small indoor tree
    Fiddle,          // fiddle-leaf fig: upright stems, big leaves
    Monstera,        // broad split leaves on long stalks
    Snake,           // snake plant: stiff upright swords
    Palm,            // a house palm: fronds on stalks from a short stem
    kKinds
};
constexpr int kVariants = 2;     // archetypes per kind

const char* kind_name(int k);
int         kind_from_name(const char* s);      // -1: not a kind ("any" too)
bool        indoor_kind(int k);

// The generator's settings for a kind's variant; `height` = what it is grown to (m, scale 1).
EzTreeOptions options(int kind, int variant, float& height);

struct Spot {
    int       kind = 0;
    int       variant = 0;
    glm::vec3 pos{0.0f};        // its foot (world)
    float     height = 1.0f;    // wanted height (m)
    float     width = 0.0f;     // wanted width (m), 0 = as grown (the clipped shrubs are sized to the planter)
    float     yaw = 0.0f;
    bool      indoor = false;
};

// One line of a .col file; `base` = the building's origin in the world. Appends the plants it
// describes and returns true when it was a planter / pot / plant line.
bool parse_line(const char* line, glm::vec3 base, std::vector<Spot>& out);

// The rule behind a planter line (exposed for the tests). World coordinates.
void fill_planter(float x0, float z0, float x1, float z1, float y, bool indoor, int style, std::vector<Spot>& out);
void fill_pot(int kind, glm::vec3 p, float r, bool indoor, std::vector<Spot>& out);

}  // namespace vibe::garden
