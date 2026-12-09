// SHORESIDE in the game (2026-12-03): the residential quarter between the south highway and the coast,
// half way from the interchange to the tower - eighteen houses of five designs on their plots round a
// loop of streets, a green with a playground, a small car park. Where it is and the rules of its layout:
// engine/residential.h; its ground: assets/world/home.places `shoreside`; its road down from the
// highway: engine/highway.cpp; the models: tools/residential/make_shoreside.py -> assets/residential.
//
//   resi_init          at start-up, from the .col files (a few kilobytes each): every plot's place, and
//                      carried to it its design's colliders, roofs (rain stays out), grass-free
//                      rectangles, paved pads, hedges, trees and pot plants, lamps, parking spots
//   resi_poll          every frame. NOTHING OF THE MODELS IS MADE AT START-UP:
//                        the quarter - read on a worker when the eye comes within 3.2 km (home's chart
//                        only), made into GPU parts six a frame, given back beyond 3.8 km;
//                        the rooms (furniture: 35 000 triangles for the five designs) - their own files,
//                        read within 170 m of the quarter, given back beyond 260 m.
//                      A HOUSE IS AN INSTANCE: each design (and its mirror image) is on the GPU once -
//                      vertices, index levels, ray-tracing structure - and a plot is a copy of the part
//                      records with its own matrix and colours (one draw batch per design part).
//                      WHAT IS DRAWN OF A HOUSE goes by its distance (residential.h pick_level): the whole
//                      shell within 75 m, its bins / mailbox / patio within 110 m, its rooms within 28 m of its walls;
//                      plain walls with window quads to 380 m; a box under its roof beyond. Beyond 520 m
//                      of the quarter all of it is ONE far model (the far boxes merged by colour, and the
//                      streets' two sheets) - thirty parts, 1 390 triangles for the whole place. What is not drawn is not in
//                      the ray-tracing structure either.
//   resi_parts / resi_colliders / resi_lamps_near / resi_room_lights    drawn and traced; a walker's and a
//                      car's boxes; the street lamps and porch lamps at night; the rooms' ceiling lamps
//                      (day and night, each fading out between 50 and 75 m)
//   THE PARKED CARS    the game's own car models on three drives in four and in half the car park's bays:
//                      copies of a kind's parts as the houses are, drawn within 70 m, solid, and standing
//                      in the one space of all vehicles (npc/vehicle_space.h) as parked
//
// Hooks: VIBE_NO_SHORESIDE=1 (no quarter and no road to it; the terrace stays), VIBE_LOG_SHORESIDE=1
// (streaming and every change of what is drawn, with triangle counts), VIBE_SHORESIDE_LOD=0|1|2|3 (every
// house at that level whatever the distance: 0 shell + props, 1 plain walls, 2 boxes, 3 the merged far
// model), VIBE_SHORESIDE_NO_ROOMS=1 (the rooms are never read), VIBE_SHORESIDE_NO_CARS=1 (no parked cars),
// VIBE_TEST_RESI_WALK=<designs> (resi_test_walk below: the player WALKS a design's tour - in at the front
// door, every room, up the stairs and down, out - and the log says what blocked him).
#include "engine/vk_engine/internal.h"
#include "engine/jobs.h"
#include "engine/cpu_prof.h"
#include "engine/frame_budget.h"
#include "engine/mesh_lod.h"
#include "engine/world_places.h"
#include "engine/residential.h"
#include "npc/beach_cars.h"
#include "engine/vk_engine/road_join_fit.h"
#include "engine/log.h"
#include "engine/globe.h"
#include "engine/vk_engine/state/environment.h"
#include "game/level.h"
#include "game/collision.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

namespace {
enum Set : int { kShell = 0, kProps = 1, kMidSet = 2, kFarSet = 3, kRooms = 4, kCars = 5, kSets = 6 };
enum Kind : int { kProto = 0, kStreet = 1, kTile = 2, kMerged = 3, kLamp = 4 };

// What the worker hands over: a mesh in its final coordinates (a design's parts in the plot's
// frame; everything else in the world), dressed.
struct ResiNumber { glm::vec3 at; int turns; int number; };       // a house number's place (world), the way it faces
// A PARKED CAR: one of the game's own car models (assets/<kind>: body.mesh, wheel.mesh, car.json) standing on a
// drive or in a bay of the car park - a copy of its kind's parts, as a house is of its design.
struct ResiCar { glm::vec3 pos; float yaw; int kind; glm::vec3 paint; glm::vec3 lo, hi; bool on; uint32_t first, count; };
constexpr int kCarDesign = 1000;          // (a car kind's parts: Item::design = kCarDesign + kind)
const char* const kCarDirs[] = { "saloon", "hatchback", "estate", "suv", "pickup", "muscle" };      // (2026-12-03: the muscle car, one bay in eight)
constexpr float kCarHalfL[] = { 2.40f, 2.10f, 2.40f, 2.35f, 2.65f, 2.50f };
constexpr float kCarsIn = 70.0f, kCarsOut = 82.0f;
struct Item {
    game::LevelMesh mesh;
    int kind = kProto, design = 0, mirror = 0, set = kShell;
    std::string mat;
    bool lit = false;          // a window that glows at night
    int tone = 0;              // ... in this tone (residential.h window_colour)
    float dist = 0.0f;         // kTile: drawn within this of the eye
    vibe::MeshLods lods;       // its levels of detail, made on the reading worker (stashed for make_mesh_part: no simplifying on the frame thread)
    bool has_lods = false;
};
void r_make_lods(std::vector<Item>& items);      // (below: the levels of detail on the reading worker)
}  // namespace

npc::VehicleSpace* vspace_ptr();        // (vehicle_space_world.cpp)

struct VulkanEngine::ResiState {
    glm::vec3 base{0.0f};
    std::vector<resi::Plot> plots;
    std::vector<glm::vec3> plot_lo, plot_hi;        // each plot's box in the world (its level is picked by the distance to it)
    std::vector<glm::vec3> house_lo, house_hi;      // ... and its house's under its roofs (its rooms are shown by the distance to that)
    std::vector<collision::AABB> cols;
    std::vector<glm::vec3> lamps;                   // street lamps, porch lamps: night
    std::vector<glm::vec4> room_lights;             // the rooms' ceiling lamps (position, strength)
    std::vector<int> room_light_plot;               // ... and whose they are
    std::vector<std::vector<glm::vec4>> tours;      // per plot: the walk through its house (world; w 1 = the feet's height is checked) - VIBE_TEST_RESI_WALK
    std::vector<glm::vec4> bays;                    // where a car stands: x, y, z, yaw (drives first, then the car park)
    std::vector<ResiNumber> numbers;                    // the house numbers' places (world)
    int drives = 0;
    std::vector<ResiCar> cars;                      // the parked cars (their colliders are among cols; in the vehicles' space while the quarter is in)
    bool cars_in_space = false;

    enum Stage { Out, Reading, Building, In };
    // THE QUARTER
    Stage stage = Out;
    std::future<std::vector<Item>> job;
    std::vector<Item> items;
    size_t next = 0;
    struct Part { CastleMeshGpu g; int kind, design, mirror, set; std::string mat; bool lit; float dist; bool on; glm::vec3 glow{0.0f}; };
    std::vector<Part> parts, building;              // what owns GPU buffers
    struct Inst { CastleMeshGpu g; bool lit; bool wall; glm::vec3 glow; float home = 1.0f; };      // (glow: a lit window's colour / a wall's own light; home: 1 = somebody is home at night)
    std::vector<Inst> insts;                        // the plots' copies of their design's parts (own nothing)
    std::vector<Inst> car_insts;                    // the parked cars' copies of their kind's parts
    std::vector<std::array<std::pair<uint32_t, uint32_t>, kSets>> range;     // per plot, per set: first, count in insts (kRooms: in room_insts)
    // THE ROOMS
    Stage rstage = Out;
    std::future<std::vector<Item>> rjob;
    std::vector<Item> ritems;
    size_t rnext = 0;
    std::vector<Part> rparts, rbuilding;
    std::vector<Inst> room_insts;
    // what is drawn now
    std::vector<int>  level;                        // per plot (residential.h Level)
    std::vector<uint8_t> props_on, rooms_on;
    bool merged = false;
    float night = -1.0f;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    size_t tris[kSets] = {}, street_tris = 0, tile_tris = 0, merged_tris = 0, room_tris = 0;
    bool warned = false;
    float log_t = 0.0f;
};

namespace {
constexpr float kTileDist = 110.0f, kNumberDist = 38.0f;
bool r_off() { static const bool off = std::getenv("VIBE_NO_SHORESIDE") != nullptr; return off; }
bool r_log() { static const bool on = std::getenv("VIBE_LOG_SHORESIDE") != nullptr; return on; }
bool r_no_rooms() { static const bool on = std::getenv("VIBE_SHORESIDE_NO_ROOMS") != nullptr; return on; }
int  r_force() { static const int v = [] { const char* e = std::getenv("VIBE_SHORESIDE_LOD"); return e ? std::clamp(std::atoi(e), 0, 3) : -1; }(); return v; }

struct RMat { const char* name; int tex; glm::vec3 tint; float tile; glm::vec3 emissive; bool full_emissive, by_day; };
// Slots: 13 roof tiles, 24 concrete, 26 oak, 29 fabric, 37 brick, 38 asphalt, 39 checker tile, 40 ribbed
// cladding, 41 pavers, 42 subway tile, 48 plaster, 49 ceiling tile, 50 leather, 51 painted metal,
// 52 veneer; -1 painted, -2 bare steel, -3 glass, -4 chrome. The four colour sets change brick, clad,
// render, roof, door, gdoor (r_scheme).
const RMat kRMats[] = {
    // the street
    { "asph",      38, { 0.80f, 0.80f, 0.82f }, 3.0f, {}, false, false },
    { "paver",     41, { 0.96f, 0.94f, 0.90f }, 1.8f, {}, false, false },
    { "kerb",      24, { 0.92f, 0.92f, 0.90f }, 2.0f, {}, false, false },
    { "line",      -1, { 0.78f, 0.78f, 0.74f }, 1.0f, {}, false, false },
    { "conc",      24, { 0.90f, 0.90f, 0.88f }, 2.5f, {}, false, false },
    { "conc_p",    24, { 1.02f, 1.00f, 0.96f }, 1.5f, {}, false, false },
    { "sand",      24, { 1.60f, 1.36f, 0.96f }, 1.2f, {}, false, false },
    // the shell
    { "brick",     37, { 1.05f, 1.00f, 0.97f }, 1.6f, {}, false, false },
    { "clad",      40, { 0.84f, 0.84f, 0.80f }, 1.4f, {}, false, false },
    { "render",    48, { 0.86f, 0.83f, 0.74f }, 2.0f, {}, false, false },
    { "roof",      13, { 0.62f, 0.60f, 0.60f }, 1.6f, {}, false, false },
    { "roof_flat", -1, { 0.16f, 0.16f, 0.17f }, 1.0f, {}, false, false },
    { "ridge",     -1, { 0.20f, 0.19f, 0.19f }, 1.0f, {}, false, false },
    { "fascia",    -1, { 0.86f, 0.86f, 0.83f }, 1.0f, {}, false, false },
    { "fascia_d",  -1, { 0.10f, 0.105f, 0.11f }, 1.0f, {}, false, false },
    { "soffit",    -1, { 0.80f, 0.80f, 0.77f }, 1.0f, {}, false, false },
    { "gutter",    -1, { 0.12f, 0.125f, 0.13f }, 1.0f, {}, false, false },
    { "sill",      24, { 1.05f, 1.04f, 1.00f }, 1.5f, {}, false, false },
    { "trim",      -1, { 0.88f, 0.88f, 0.85f }, 1.0f, {}, false, false },
    { "frame",     -1, { 0.90f, 0.90f, 0.87f }, 1.0f, {}, false, false },
    { "frame_d",   -1, { 0.09f, 0.095f, 0.10f }, 1.0f, {}, false, false },
    { "door",      -1, { 0.07f, 0.13f, 0.24f }, 1.0f, {}, false, false },
    { "door_in",   -1, { 0.86f, 0.85f, 0.81f }, 1.0f, { 0.05f, 0.05f, 0.045f }, false, false },
    { "gdoor",     40, { 0.86f, 0.86f, 0.83f }, 0.9f, {}, false, false },
    { "glass",     -3, { 0.055f, 0.085f, 0.095f }, 1.0f, {}, false, false },
    { "glass_f",   -3, { 0.10f, 0.13f, 0.14f }, 1.0f, {}, false, false },
    { "win_a",     -1, { 0.050f, 0.070f, 0.090f }, 1.0f, {}, false, false },       // (the mid and far levels' windows: dark by day; lit ones glow at night - resi_poll)
    { "win_b",     -1, { 0.045f, 0.065f, 0.085f }, 1.0f, {}, false, false },
    { "win_c",     -1, { 0.052f, 0.068f, 0.088f }, 1.0f, {}, false, false },
    { "win_d",     -1, { 0.046f, 0.070f, 0.086f }, 1.0f, {}, false, false },
    { "wood",      26, { 0.92f, 0.82f, 0.66f }, 1.2f, {}, false, false },
    { "wood_d",    26, { 0.50f, 0.38f, 0.27f }, 1.2f, {}, false, false },
    { "metal_d",   51, { 0.13f, 0.135f, 0.14f }, 1.0f, {}, false, false },
    { "chrome",    -4, { 0.70f, 0.71f, 0.73f }, 1.0f, {}, false, false },
    { "black",     -1, { 0.022f, 0.022f, 0.024f }, 1.0f, {}, false, false },
    { "lamp",      -1, { 1.0f, 0.93f, 0.78f }, 1.0f, { 3.4f, 3.0f, 2.3f }, true, false },
    { "lamp_in",   -1, { 1.0f, 0.95f, 0.84f }, 1.0f, { 2.6f, 2.4f, 2.0f }, true, true },
    { "pot",       -1, { 0.42f, 0.20f, 0.12f }, 1.0f, {}, false, false },
    { "soil",      -1, { 0.050f, 0.038f, 0.028f }, 1.0f, {}, false, false },
    { "plant",     -1, { 0.13f, 0.34f, 0.09f }, 1.0f, { 0.004f, 0.010f, 0.003f }, false, false },
    { "bin_g",     -1, { 0.07f, 0.20f, 0.10f }, 1.0f, {}, false, false },
    { "bin_b",     -1, { 0.06f, 0.11f, 0.26f }, 1.0f, {}, false, false },
    // the rooms (walls, ceilings and floors carry a little light of their own: a room's surfaces are
    // never as dark as the sky's share of light through its windows makes them)
    { "wall_in",   48, { 0.80f, 0.78f, 0.73f }, 2.0f, { 0.17f, 0.165f, 0.15f }, false, false },
    { "ceil",      -1, { 0.86f, 0.86f, 0.84f }, 1.0f, { 0.26f, 0.25f, 0.23f }, false, false },
    { "floor_wood",26, { 0.98f, 0.90f, 0.78f }, 1.8f, { 0.06f, 0.05f, 0.035f }, false, false },
    { "floor_tile",39, { 0.86f, 0.86f, 0.84f }, 1.2f, { 0.06f, 0.06f, 0.058f }, false, false },
    { "carpet",    29, { 0.52f, 0.50f, 0.46f }, 0.5f, { 0.045f, 0.043f, 0.04f }, false, false },
    { "tile_w",    42, { 1.02f, 1.02f, 1.02f }, 1.2f, { 0.10f, 0.10f, 0.10f }, false, false },
    { "kit",       -1, { 0.80f, 0.82f, 0.80f }, 1.0f, { 0.04f, 0.04f, 0.04f }, false, false },
    { "worktop",   -1, { 0.10f, 0.10f, 0.105f }, 1.0f, {}, false, false },
    { "white",     -1, { 0.84f, 0.84f, 0.82f }, 1.0f, { 0.04f, 0.04f, 0.04f }, false, false },
    { "veneer",    52, { 0.95f, 0.90f, 0.82f }, 0.8f, { 0.03f, 0.027f, 0.022f }, false, false },
    { "fab_a",     29, { 0.26f, 0.36f, 0.46f }, 0.45f, { 0.012f, 0.016f, 0.02f }, false, false },
    { "fab_b",     29, { 0.50f, 0.20f, 0.14f }, 0.45f, { 0.02f, 0.01f, 0.007f }, false, false },
    { "fab_c",     29, { 0.50f, 0.47f, 0.38f }, 0.45f, { 0.02f, 0.019f, 0.015f }, false, false },
    { "linen",     29, { 0.90f, 0.88f, 0.82f }, 0.6f, { 0.04f, 0.04f, 0.036f }, false, false },
    { "curtain",   29, { 0.74f, 0.70f, 0.60f }, 0.6f, { 0.05f, 0.047f, 0.04f }, false, false },
    { "rug_a",     29, { 0.56f, 0.24f, 0.18f }, 0.7f, { 0.02f, 0.01f, 0.008f }, false, false },
    { "rug_b",     29, { 0.24f, 0.34f, 0.40f }, 0.7f, { 0.01f, 0.014f, 0.016f }, false, false },
    { "screen",    -1, { 0.012f, 0.012f, 0.014f }, 1.0f, {}, false, false },
    { "book_r",    -1, { 0.50f, 0.06f, 0.05f }, 1.0f, {}, false, false },
    { "book_b",    -1, { 0.06f, 0.12f, 0.40f }, 1.0f, {}, false, false },
    { "book_g",    -1, { 0.10f, 0.30f, 0.14f }, 1.0f, {}, false, false },
    { "mirror",    -4, { 0.80f, 0.82f, 0.84f }, 1.0f, {}, false, false },
    { "porcelain", -1, { 0.90f, 0.90f, 0.89f }, 1.0f, { 0.04f, 0.04f, 0.04f }, false, false },
    { "bathwater", -1, { 0.30f, 0.50f, 0.58f }, 1.0f, {}, false, false },
    { "pic_a",     -1, { 0.60f, 0.42f, 0.22f }, 1.0f, { 0.05f, 0.035f, 0.02f }, false, false },
    { "pic_b",     -1, { 0.22f, 0.42f, 0.52f }, 1.0f, { 0.02f, 0.035f, 0.045f }, false, false },
    { "number",    -1, { 0.92f, 0.92f, 0.90f }, 1.0f, { 0.10f, 0.10f, 0.09f }, false, false },
    // the parked cars (the game's car models, as jeep.cpp dresses them; their lamps are off)
    { "s_paint",    -6, { 0.30f, 0.32f, 0.34f }, 1.0f, {}, false, false },     // (-6: the cars' paint; each car's own colour - ResiCar::paint)
    { "s_paint_dark", -1, { 0.020f, 0.020f, 0.022f }, 1.0f, {}, false, false },
    { "s_carbon",   -1, { 0.030f, 0.031f, 0.034f }, 1.0f, {}, false, false },
    { "s_glass",    -3, { 0.045f, 0.075f, 0.080f }, 1.0f, {}, false, false },
    { "s_rim",      -2, { 0.60f, 0.61f, 0.63f }, 1.0f, {}, false, false },
    { "s_tyre",     -1, { 0.016f, 0.016f, 0.017f }, 1.0f, {}, false, false },
    { "s_brake",    -2, { 0.42f, 0.42f, 0.44f }, 1.0f, {}, false, false },
    { "s_caliper",  -1, { 0.20f, 0.20f, 0.21f }, 1.0f, {}, false, false },
    { "s_seat",     35, { 0.40f, 0.38f, 0.34f }, 0.5f, {}, false, false },
    { "s_dash",     -1, { 0.022f, 0.022f, 0.024f }, 1.0f, {}, false, false },
    { "s_metal",    -4, { 0.70f, 0.71f, 0.73f }, 1.0f, {}, false, false },
    { "s_rubber",   -1, { 0.014f, 0.014f, 0.015f }, 1.0f, {}, false, false },
    { "s_light",    -1, { 0.80f, 0.80f, 0.77f }, 1.0f, {}, false, false },
    { "s_light_red", -1, { 0.42f, 0.02f, 0.02f }, 1.0f, {}, false, false },
    { "s_light_amber", -1, { 0.70f, 0.34f, 0.03f }, 1.0f, {}, false, false },
    { "s_gauge",    -1, { 0.60f, 0.59f, 0.55f }, 1.0f, {}, false, false },
};
const RMat& r_mat(const std::string& name) {
    static const RMat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false, false };
    for (const RMat& k : kRMats) if (name == k.name) return k;
    return kDefault;
}
// THE FOUR COLOUR SETS: what a house's own colour is of each material that differs (tint; a
// textured one multiplies its texture).
bool r_scheme(const std::string& mat, int s, glm::vec3& tint, int& tex) {
    static const glm::vec3 brick[4]  = { { 1.05f, 1.00f, 0.97f }, { 1.42f, 1.24f, 0.98f }, { 0.74f, 0.68f, 0.66f }, { 1.22f, 1.02f, 0.92f } };
    static const glm::vec3 render[4] = { { 0.86f, 0.83f, 0.74f }, { 0.90f, 0.90f, 0.87f }, { 0.70f, 0.74f, 0.76f }, { 0.84f, 0.74f, 0.58f } };
    static const glm::vec3 clad[4]   = { { 0.84f, 0.84f, 0.80f }, { 0.50f, 0.58f, 0.48f }, { 0.30f, 0.36f, 0.44f }, { 0.82f, 0.74f, 0.58f } };
    // (the roofs: clay tiles - the tile texture, red and brown - or slate: the concrete's grain, dark blue-grey)
    static const glm::vec3 roof[4]   = { { 0.36f, 0.37f, 0.41f }, { 0.95f, 0.62f, 0.48f }, { 0.25f, 0.26f, 0.29f }, { 0.62f, 0.44f, 0.36f } };
    static const int roof_tex[4]     = { 24, 13, 24, 13 };
    static const glm::vec3 door[4]   = { { 0.07f, 0.13f, 0.24f }, { 0.42f, 0.06f, 0.05f }, { 0.08f, 0.22f, 0.13f }, { 0.05f, 0.05f, 0.055f } };
    static const glm::vec3 gdoor[4]  = { { 0.86f, 0.86f, 0.83f }, { 0.84f, 0.82f, 0.76f }, { 0.34f, 0.38f, 0.44f }, { 0.72f, 0.64f, 0.52f } };
    s &= 3;
    if (mat == "brick") tint = brick[s];
    else if (mat == "render") tint = render[s];
    else if (mat == "clad") tint = clad[s];
    else if (mat == "roof") { tint = roof[s]; tex = roof_tex[s]; }
    else if (mat == "door") tint = door[s];
    else if (mat == "gdoor") tint = gdoor[s];
    else return false;
    return true;
}
constexpr float kWindowGlow = 2.2f;                   // (a lit window's strength x its tone: residential.h window_colour)
int r_win_group(const std::string& mat) { return mat.size() > 4 ? std::clamp(int(mat[4] - 'a'), 0, resi::kWindowGroups - 1) : 0; }
const glm::vec3 kRoomGlow(0.95f, 0.66f, 0.32f);       // (a house's walls and ceilings at night, seen through its glass)

void r_bounds(game::LevelMesh& m) {
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}
void r_dress(game::LevelMesh& m, const std::string& mat, glm::vec3 base) {
    const RMat& mt = r_mat(mat);
    m.tex_albedo = m.tex_normal = mt.tex;
    m.tint = mt.tint; m.fallback = mt.tex >= 0 ? mt.tint * 0.5f : mt.tint;
    m.emissive = mt.emissive; m.full_emissive = mt.full_emissive; m.lit_by_day = mt.by_day;
    m.relief = 0.0f;
    for (auto& v : m.verts) { v.p += base; v.u /= mt.tile; v.v /= mt.tile; }
    r_bounds(m);
}
void r_mirror(game::LevelMesh& m) {
    for (auto& v : m.verts) { v.p.x = -v.p.x; v.n.x = -v.n.x; }
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) std::swap(m.idx[t + 1], m.idx[t + 2]);
}
void r_split(const std::string& name, int& set, std::string& mat) {
    const size_t dot = name.find('.');
    const std::string pre = dot == std::string::npos ? std::string("s") : name.substr(0, dot);
    mat = dot == std::string::npos ? name : name.substr(dot + 1);
    set = pre == "p" ? kProps : pre == "l1" ? kMidSet : pre == "l2" ? kFarSet : pre == "i" ? kRooms : kShell;
}
void r_append(game::LevelMesh& dst, const game::LevelMesh& src) {
    const uint32_t i0 = uint32_t(dst.verts.size());
    dst.verts.insert(dst.verts.end(), src.verts.begin(), src.verts.end());
    for (uint32_t ix : src.idx) dst.idx.push_back(i0 + ix);
}
void r_copy_look(game::LevelMesh& d, const game::LevelMesh& s) {
    d.tex_albedo = s.tex_albedo; d.tex_normal = s.tex_normal; d.tint = s.tint; d.fallback = s.fallback;
    d.emissive = s.emissive; d.full_emissive = s.full_emissive; d.lit_by_day = s.lit_by_day; d.relief = s.relief;
}
std::string r_path(char design, const char* tail) { return std::string("assets/residential/house_") + design + tail; }

float r_box_dist(glm::vec3 eye) {
    const float dx = std::max({ resi::kBox[0] - eye.x, eye.x - resi::kBox[2], 0.0f }), dz = std::max({ resi::kBox[1] - eye.z, eye.z - resi::kBox[3], 0.0f });
    return std::sqrt(dx * dx + dz * dz);
}

// THE QUARTER, read and dressed (a worker): each design in use - and its mirror image where a plot
// wants it - as parts in the plot's frame; the street; what stands along it cut into 32 m tiles;
// the house numbers; the one far model.
// A wheel's place in car.json: "<name>": [ x, y, z ].
bool r_wheel(const std::string& json, const char* name, glm::vec3& p) {
    const size_t k = json.find(std::string(1, char(34)) + name + char(34));
    if (k == std::string::npos) return false;
    const size_t b = json.find('[', k);
    return b != std::string::npos && std::sscanf(json.c_str() + b, "[ %f , %f , %f", &p.x, &p.y, &p.z) == 3;
}
// A car kind whole in its own frame (front -z, origin on the ground under the middle of the wheelbase): the
// body and its four wheels, one mesh a material.
void r_read_car(int kind, std::vector<Item>& out) {
    const std::string dir = std::string("assets/") + kCarDirs[kind];
    const std::vector<game::MeshGroup> body = game::load_mesh_groups((dir + "/body.mesh").c_str()), whl = game::load_mesh_groups((dir + "/wheel.mesh").c_str());
    if (body.empty()) return;
    const std::vector<game::MeshGroup> whl_rear = game::load_mesh_groups((dir + "/wheel_rear.mesh").c_str());      // (a kind with larger rear wheels: the muscle car)
    std::string json;
    if (FILE* jf = std::fopen((dir + "/car.json").c_str(), "rb")) { char buf[4096]; size_t n; while ((n = std::fread(buf, 1, sizeof(buf), jf)) > 0) json.append(buf, n); std::fclose(jf); }
    std::map<std::string, game::LevelMesh> by;
    for (const auto& g : body) r_append(by[g.name], g.mesh);
    for (const char* w : { "front_left", "front_right", "rear_left", "rear_right" }) {
        glm::vec3 at;
        if (!r_wheel(json, w, at)) continue;
        for (const auto& g : (at.z > 0.0f && !whl_rear.empty() ? whl_rear : whl)) {
            game::LevelMesh m = g.mesh;          // (the wheel's outer side is +x: as it is on the right, turned half round on the left)
            for (auto& v : m.verts) { if (at.x < 0.0f) { v.p.x = -v.p.x; v.p.z = -v.p.z; v.n.x = -v.n.x; v.n.z = -v.n.z; } v.p += at; }
            r_append(by[g.name], m);
        }
    }
    for (auto& kv : by) {
        if (kv.second.idx.empty()) continue;
        Item it; it.kind = kProto; it.design = kCarDesign + kind; it.set = kCars; it.mat = kv.first;
        it.mesh = std::move(kv.second);
        r_dress(it.mesh, it.mat, glm::vec3(0.0f));
        out.push_back(std::move(it));
    }
}

std::vector<Item> r_read(glm::vec3 base, std::vector<resi::Plot> plots, std::vector<ResiNumber> numbers, unsigned car_kinds, float water_level, int octaves) {
    std::vector<Item> out;
    for (int k = 0; k < int(std::size(kCarDirs)); ++k) if (car_kinds & (1u << k)) r_read_car(k, out);
    std::map<std::string, Item> far_model;                   // the merged far model, by material and colour
    for (char d = 'a'; d <= 'z'; ++d) {
        bool use[2] = { false, false };
        for (const auto& p : plots) if (p.design == d) use[p.mirror ? 1 : 0] = true;
        if (!use[0] && !use[1]) continue;
        const std::vector<game::MeshGroup> g = game::load_mesh_groups(r_path(d, ".mesh").c_str());
        for (int mi = 0; mi < 2; ++mi) {
            if (!use[mi]) continue;
            for (const auto& src : g) {
                if (src.mesh.idx.empty()) continue;
                Item it; it.kind = kProto; it.design = d; it.mirror = mi;
                r_split(src.name, it.set, it.mat);
                it.mesh = src.mesh;
                if (mi) r_mirror(it.mesh);
                r_dress(it.mesh, it.mat, glm::vec3(0.0f));
                // the far model: this part of every plot of this design, where it stands
                if (it.set == kFarSet)
                    for (size_t pi = 0; pi < plots.size(); ++pi) {
                        const resi::Plot& P = plots[pi];
                        if (P.design != d || (P.mirror ? 1 : 0) != mi) continue;
                        const bool win = it.mat.rfind("win_", 0) == 0;
                        const bool lit = win && resi::window_lit(int(pi), r_win_group(it.mat));
                        const int tone = lit ? resi::window_tone(int(pi), r_win_group(it.mat)) : 0;
                        glm::vec3 tint = it.mesh.tint; int tex = it.mesh.tex_albedo;
                        const bool own = r_scheme(it.mat, P.colours, tint, tex);
                        const std::string key = it.mat + (own ? std::string(1, char('0' + P.colours)) : std::string()) + (lit ? std::string("*") + char('a' + tone) : std::string());
                        Item& F = far_model[key];
                        if (F.mat.empty()) { F.kind = kMerged; F.mat = lit ? std::string("win_a") : it.mat; F.lit = lit; F.tone = tone; r_copy_look(F.mesh, it.mesh); F.mesh.tint = tint; F.mesh.tex_albedo = F.mesh.tex_normal = tex; F.mesh.fallback = tex >= 0 ? tint * 0.5f : tint; }
                        game::LevelMesh w = it.mesh;
                        for (auto& v : w.verts) { v.p = base + P.at + resi::turned(v.p, P.turns); v.n = resi::turned(v.n, P.turns); }
                        r_append(F.mesh, w);
                    }
                out.push_back(std::move(it));
            }
        }
    }
    // the street
    std::map<std::pair<std::string, std::pair<int, int>>, Item> tiles;
    auto tile_in = [&](const game::LevelMesh& m, const std::string& mat, float dist) {
        const auto& V = m.verts;
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            const glm::vec3 c = (V[m.idx[t]].p + V[m.idx[t + 1]].p + V[m.idx[t + 2]].p) / 3.0f;
            Item& T = tiles[{ mat, { int(std::floor(c.x / 32.0f)), int(std::floor(c.z / 32.0f)) } }];
            if (T.mat.empty()) { T.kind = kTile; T.mat = mat; T.dist = dist; r_copy_look(T.mesh, m); }
            for (int k = 0; k < 3; ++k) { T.mesh.idx.push_back(uint32_t(T.mesh.verts.size())); T.mesh.verts.push_back(V[m.idx[t + size_t(k)]]); }
        }
    };
    for (auto& src : game::load_mesh_groups("assets/residential/street.mesh")) {
        if (src.mesh.idx.empty()) continue;
        int set = kShell; std::string mat;
        r_split(src.name, set, mat);
        r_dress(src.mesh, mat, base);
        road_joins::fit_mesh(src.mesh, water_level, octaves);      // (the street's end at the gate: under the ground's road - engine/road_joins.h)
        if (set == kFarSet) { Item& F = far_model["street." + mat]; F.kind = kMerged; F.mat = mat; r_copy_look(F.mesh, src.mesh); r_append(F.mesh, src.mesh); }
        else if (set == kProps && mat != "lamp") tile_in(src.mesh, mat, kTileDist);
        else { Item it; it.kind = mat == "lamp" ? kLamp : kStreet; it.mat = mat; it.mesh = std::move(src.mesh); out.push_back(std::move(it)); }
    }
    // the house numbers: each figure where its plate is, facing the street
    {
        const std::vector<game::MeshGroup> dg = game::load_mesh_groups("assets/residential/digits.mesh");
        game::LevelMesh all;
        for (const auto& n : numbers) {
            char txt[12]; std::snprintf(txt, sizeof(txt), "%d", n.number);
            const int len = int(std::strlen(txt));
            const glm::vec3 right = resi::turned(glm::vec3(1.0f, 0.0f, 0.0f), n.turns);
            for (int k = 0; k < len; ++k) {
                const std::string name = std::string("d") + txt[k];
                for (const auto& g : dg) {
                    if (g.name != name) continue;
                    game::LevelMesh w = g.mesh;
                    const glm::vec3 at = n.at + right * ((float(k) - 0.5f * float(len - 1)) * 0.105f);
                    for (auto& v : w.verts) { v.p = at + resi::turned(v.p, n.turns); v.n = resi::turned(v.n, n.turns); }
                    r_append(all, w);
                }
            }
        }
        if (!all.idx.empty()) { r_dress(all, "number", glm::vec3(0.0f)); tile_in(all, "number", kNumberDist); }
    }
    for (auto& kv : tiles) { r_bounds(kv.second.mesh); out.push_back(std::move(kv.second)); }
    for (auto& kv : far_model) { r_bounds(kv.second.mesh); out.push_back(std::move(kv.second)); }
    r_make_lods(out);
    return out;
}

// The items' levels of detail on the reading worker (2026-12-05): make_mesh_part made them on the frame thread
// (build_mesh_lods_cached: the mesh hashed, the cache file read or the mesh simplified) - the 50 - 90 ms
// `shoreside` frames while the quarter came in. The same test make_mesh_part makes (not what sways, not glass,
// VIBE_NO_MESH_LOD unset), so a stash is only left where it will be taken.
void r_make_lods(std::vector<Item>& items) {
    static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    // VIBE_RESI_FRAME_LODS=1: the levels made on the frame thread by make_mesh_part, as before (to compare)
    static const bool frame_lods = std::getenv("VIBE_RESI_FRAME_LODS") != nullptr;
    if (no_lod || frame_lods) return;
    for (Item& it : items) {
        if (it.mesh.idx.empty() || it.mesh.sway || it.mesh.tex_albedo == -3) continue;
        it.lods = vibe::build_mesh_lods_cached(reinterpret_cast<const vibe::Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size());
        it.has_lods = true;
    }
}

// THE ROOMS, read and dressed (a worker): the furniture of each design in use, and its mirror image.
std::vector<Item> r_read_rooms(std::vector<resi::Plot> plots) {
    std::vector<Item> out;
    for (char d = 'a'; d <= 'z'; ++d) {
        bool use[2] = { false, false };
        for (const auto& p : plots) if (p.design == d) use[p.mirror ? 1 : 0] = true;
        if (!use[0] && !use[1]) continue;
        const std::vector<game::MeshGroup> g = game::load_mesh_groups(r_path(d, "_in.mesh").c_str());
        for (int mi = 0; mi < 2; ++mi) {
            if (!use[mi]) continue;
            for (const auto& src : g) {
                if (src.mesh.idx.empty()) continue;
                Item it; it.kind = kProto; it.design = d; it.mirror = mi;
                r_split(src.name, it.set, it.mat);
                it.set = kRooms;
                it.mesh = src.mesh;
                if (mi) r_mirror(it.mesh);
                r_dress(it.mesh, it.mat, glm::vec3(0.0f));
                out.push_back(std::move(it));
            }
        }
    }
    r_make_lods(out);
    return out;
}
}  // namespace

// (mall.cpp: the shopping centre's car park has the same parked cars) A car kind whole in its own frame, one dressed
// mesh a material; how many kinds there are; a kind's half length.
int   resi_car_kinds() { return int(std::size(kCarDirs)); }
float resi_car_half_length(int kind) { return kCarHalfL[std::clamp(kind, 0, int(std::size(kCarHalfL)) - 1)]; }
void  resi_read_car_parts(int kind, std::vector<std::pair<std::string, game::LevelMesh>>& out) {
    std::vector<Item> v;
    r_read_car(std::clamp(kind, 0, int(std::size(kCarDirs)) - 1), v);
    for (Item& it : v) out.emplace_back(it.mat, std::move(it.mesh));
}

void VulkanEngine::resi_init() {
    if (r_off() || resi_) return;
    resi_ = new ResiState();
    ResiState& R = *resi_;
    R.base = places::home().origin("shoreside", glm::vec3(resi::kOriginX, resi::kOriginY, resi::kOriginZ));      // (assets/world/home.places)
    const glm::vec3 b = R.base;
    FILE* fp = std::fopen("assets/residential/street.col", "r");
    if (!fp) { log::warnf("[shoreside] assets/residential/street.col missing - no residential quarter (blender -b --python tools/residential/make_shoreside.py)"); return; }
    char line[240];
    int shelters = 0, cuts = 0, pads = 0, plants = 0;
    std::vector<glm::vec4> park_bays;
    while (std::fgets(line, sizeof(line), fp)) {
        glm::vec3 p, q; float h0 = 0.0f, h1 = 0.0f; int t = 0;
        resi::Plot P;
        if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) R.cols.push_back({ b + glm::min(p, q), b + glm::max(p, q) });
        else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) R.lamps.push_back(b + p);
        else if (std::sscanf(line, "nograss %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) { home_grass_cuts_.push_back(glm::vec4(b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z)); ++cuts; }
        else if (std::sscanf(line, "mown %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) home_grass_mown_.push_back(glm::vec4(b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z));      // (the plots' lawns and the green: short grass - veg_stream.cpp)
        else if (std::sscanf(line, "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) {
            drive_pads_.push_back({ b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z, b.y + h0, b.y + h1 }); ++pads;
            paved_colliders(R.cols, b, p.x, p.z, q.x, q.z, h0, h1, -0.7f);      // (the paving is solid: rocket.cpp paved_colliders)
        }
        else if (std::sscanf(line, "bay %f %f %f %d", &p.x, &p.y, &p.z, &t) == 4) {
            const glm::vec3 f = resi::turned(glm::vec3(0.0f, 0.0f, 1.0f), t);
            park_bays.push_back(glm::vec4(b + p, std::atan2(f.x, -f.z)));
        }
        else if (resi::parse_house(line, P)) R.plots.push_back(P);
        else if (garden_line(line, b)) ++plants;        // (the street's trees and hedges: garden_world.cpp)
    }
    std::fclose(fp);
    // every plot: its design's file, carried to where it stands
    size_t house_cols = 0;
    for (size_t pi = 0; pi < R.plots.size(); ++pi) {
        const resi::Plot& P = R.plots[pi];
        glm::vec3 lo(1e9f), hi(-1e9f), rlo(1e9f), rhi(-1e9f);
        FILE* hf = std::fopen(r_path(P.design, ".col").c_str(), "r");
        if (!hf) { log::warnf("[shoreside] %s missing - plot %zu stands empty", r_path(P.design, ".col").c_str(), pi); R.plot_lo.push_back(b + P.at - glm::vec3(9.0f)); R.plot_hi.push_back(b + P.at + glm::vec3(9.0f)); R.house_lo.push_back(R.plot_lo.back()); R.house_hi.push_back(R.plot_hi.back()); continue; }
        while (std::fgets(line, sizeof(line), hf)) {
            glm::vec3 p, q, a, c; float h0 = 0.0f, h1 = 0.0f, k = 0.0f; int t = 0; char kind[24] = {}, where[8] = {}, what[16] = {};
            if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) {
                resi::box_to_site(P, p, q, a, c);
                R.cols.push_back({ b + a, b + c }); ++house_cols;
                lo = glm::min(lo, b + a); hi = glm::max(hi, b + c);
            }
            else if (std::sscanf(line, "lightin %f %f %f %f", &p.x, &p.y, &p.z, &k) >= 3) { R.room_lights.push_back(glm::vec4(b + resi::to_site(P, p), k > 0.0f ? k : 0.5f)); R.room_light_plot.push_back(int(pi)); }
            else if (std::sscanf(line, "bed %f %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z, &k) == 7)      // (a bed: where a player lies down - player/sleep.cpp)
                sleep_bed_add(b + resi::to_site(P, p), b + resi::to_site(P, q), k);
            else if (std::sscanf(line, "walk %f %f %f", &p.x, &p.y, &p.z) == 3) {
                if (R.tours.size() <= pi) R.tours.resize(pi + 1);
                R.tours[pi].push_back(glm::vec4(b + resi::to_site(P, glm::vec3(p.x, std::max(p.y, 0.0f), p.z)), p.y > -0.5f ? 1.0f : 0.0f));
            }
            else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) R.lamps.push_back(b + resi::to_site(P, p));
            else if (std::sscanf(line, "shelter %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0) == 5) {
                p.y = q.y = 0.0f; resi::box_to_site(P, p, q, a, c);
                shelters_.push_back({ glm::vec2(b.x + a.x, b.z + a.z), glm::vec2(b.x + c.x, b.z + c.z), b.y + h0, 1.5f }); ++shelters;
                rlo = glm::min(rlo, b + glm::vec3(a.x, 0.0f, a.z)); rhi = glm::max(rhi, b + glm::vec3(c.x, h0, c.z));
            }
            else if (std::sscanf(line, "nograss %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) {
                p.y = q.y = 0.0f; resi::box_to_site(P, p, q, a, c);
                home_grass_cuts_.push_back(glm::vec4(b.x + a.x, b.z + a.z, b.x + c.x, b.z + c.z)); ++cuts;
            }
            else if (std::sscanf(line, "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) {
                p.y = q.y = 0.0f; resi::box_to_site(P, p, q, a, c);
                const float h = std::max(h0, h1);           // (a plot's pads are level: a quarter turn keeps them so)
                drive_pads_.push_back({ b.x + a.x, b.z + a.z, b.x + c.x, b.z + c.z, b.y + h, b.y + h }); ++pads;
                paved_colliders(R.cols, b, a.x, a.z, c.x, c.z, h, h, -0.7f);
            }
            else if (std::sscanf(line, "number %f %f %f %d", &p.x, &p.y, &p.z, &t) == 4) R.numbers.push_back({ b + resi::to_site(P, p), (P.turns + (P.mirror ? -t : t) + 8) & 3, P.number });
            else if (std::sscanf(line, "park %f %f %f %d", &p.x, &p.y, &p.z, &t) == 4) {
                // (a car on the drive stands nose to the house: away from the street)
                const glm::vec3 f = -resi::front(P);
                R.bays.push_back(glm::vec4(b + resi::to_site(P, p), std::atan2(f.x, -f.z))); ++R.drives;
            }
            // the garden: its lines carried to the world, then read as any building's (garden_world.cpp)
            else if (std::sscanf(line, "planter %f %f %f %f %f %7s %15s", &p.x, &p.z, &q.x, &q.z, &k, where, what) >= 6) {
                p.y = q.y = 0.0f; resi::box_to_site(P, p, q, a, c);
                char buf[200]; std::snprintf(buf, sizeof(buf), "planter %.3f %.3f %.3f %.3f %.3f %s %s", double(a.x), double(a.z), double(c.x), double(c.z), double(k), where, what);
                if (garden_line(buf, b)) ++plants;
            }
            else if (std::sscanf(line, "pot %23s %f %f %f %f %7s", kind, &p.x, &p.y, &p.z, &k, where) == 6) {
                a = resi::to_site(P, p);
                char buf[200]; std::snprintf(buf, sizeof(buf), "pot %s %.3f %.3f %.3f %.3f %s", kind, double(a.x), double(a.y), double(a.z), double(k), where);
                if (garden_line(buf, b)) ++plants;
            }
            else if (std::sscanf(line, "plant %23s %f %f %f %f %7s", kind, &p.x, &p.y, &p.z, &k, where) == 6) {
                a = resi::to_site(P, p);
                char buf[200]; std::snprintf(buf, sizeof(buf), "plant %s %.3f %.3f %.3f %.3f %s", kind, double(a.x), double(a.y), double(a.z), double(k), where);
                if (garden_line(buf, b)) ++plants;
            }
        }
        std::fclose(hf);
        if (lo.x > hi.x) { lo = b + P.at - glm::vec3(9.0f); hi = b + P.at + glm::vec3(9.0f); }
        R.plot_lo.push_back(lo); R.plot_hi.push_back(hi);
        if (rlo.x > rhi.x) { rlo = lo; rhi = hi; }
        R.house_lo.push_back(rlo); R.house_hi.push_back(rhi);
    }
    for (const glm::vec4& v : park_bays) R.bays.push_back(v);
    // THE PARKED CARS: on three drives in four and in half the car park's bays, the same every run - which
    // kind and which colour by the spot's number. (VIBE_SHORESIDE_NO_CARS=1: none.)
    if (!std::getenv("VIBE_SHORESIDE_NO_CARS")) {
        static const glm::vec3 paints[] = { { 0.30f, 0.32f, 0.34f }, { 0.62f, 0.63f, 0.64f }, { 0.035f, 0.035f, 0.04f }, { 0.05f, 0.10f, 0.24f }, { 0.36f, 0.04f, 0.035f },
                                            { 0.74f, 0.74f, 0.70f }, { 0.07f, 0.16f, 0.12f }, { 0.44f, 0.36f, 0.26f } };
        for (size_t i = 0; i < R.bays.size(); ++i) {
            const uint32_t hsh = (uint32_t(i) + 7u) * 2654435761u;
            const bool drive = int(i) < R.drives;
            if (((hsh >> 9) & 255u) > (drive ? 190u : 120u)) continue;
            // (the bays the beach's guests park in stay free: npc/beach_cars.h, residential.h THE CAR PARK)
            // (... and the bays next to them on either side: a car turning into its bay or backing out of it swings its nose over them)
            if (!drive) {
                const npc::beachcars::Park park{ b + glm::vec3(resi::kParkMouthX, resi::kStreetTop, resi::kParkMouthZ), glm::vec2(0.0f, -1.0f), resi::kParkLength };
                if (npc::beachcars::usable(park, glm::vec3(R.bays[i])) || npc::beachcars::usable(park, glm::vec3(R.bays[i]) + glm::vec3(0.0f, 0.0f, resi::kBayPitch)) || npc::beachcars::usable(park, glm::vec3(R.bays[i]) - glm::vec3(0.0f, 0.0f, resi::kBayPitch))) continue;
            }
            ResiCar c{};
            c.pos = glm::vec3(R.bays[i]); c.yaw = R.bays[i].w;
            c.kind = ((hsh >> 5) & 7u) == 3u ? 5 : int((hsh >> 17) % 5u);      // (5: the muscle car; the others as they stood before it came)
            c.paint = paints[(hsh >> 22) % uint32_t(std::size(paints))];
            const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            const glm::vec3 half = glm::abs(f) * kCarHalfL[c.kind] + glm::abs(glm::vec3(f.z, 0.0f, -f.x)) * 0.92f;
            c.lo = c.pos - half; c.hi = c.pos + half + glm::vec3(0.0f, 1.5f, 0.0f);
            R.cols.push_back({ c.lo + glm::vec3(0.0f, 0.15f, 0.0f), c.hi });
            R.cars.push_back(c);
        }
    }
    R.level.assign(R.plots.size(), resi::kFar);
    R.props_on.assign(R.plots.size(), 0); R.rooms_on.assign(R.plots.size(), 0);
    log::infof("[shoreside] at (%.0f, %.1f, %.0f): %zu plots, %zu colliders (%zu the houses'), %zu street and porch lamps, %zu room lamps, %d roofs, %d grass cuts, %d pads, %d garden lines, %zu parking spots (%d drives) - the models are streamed in within %.0f m",
               double(b.x), double(b.y), double(b.z), R.plots.size(), R.cols.size(), house_cols, R.lamps.size(), R.room_lights.size(), shelters, cuts, pads, plants, R.bays.size(), R.drives, double(resi::kRead));
}

void VulkanEngine::resi_poll() {
    if (!resi_) return;
    ResiState& R = *resi_;
    for (auto it = R.retired.begin(); it != R.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        CPU_SCOPE("+resi-free");
        destroy_mesh_parts(it->second);
        it = R.retired.erase(it);
    }
    if (!scene_desc_set_ || R.plots.empty()) return;
    const bool home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const float d = home ? r_box_dist(eye) : 1e9f;
    auto retire = [&](std::vector<ResiState::Part>& parts) {
        std::vector<CastleMeshGpu> g;
        for (auto& p : parts) g.push_back(p.g);
        parts.clear();
        if (!g.empty()) R.retired.emplace_back(12, std::move(g));
    };
    auto drop_now = [&](std::vector<ResiState::Part>& parts) {
        std::vector<CastleMeshGpu> g;
        for (auto& p : parts) g.push_back(p.g);
        parts.clear();
        destroy_mesh_parts(g);
    };
    // a plot's copies of the parts of its design in `from` (one set at a time, so that a set is a run)
    auto instances = [&](const std::vector<ResiState::Part>& from, std::vector<ResiState::Inst>& to, int set_lo, int set_hi) {
        for (size_t pi = 0; pi < R.plots.size(); ++pi) {
            const resi::Plot& P = R.plots[pi];
            const glm::mat4 M = resi::matrix(P, R.base);
            for (int set = set_lo; set <= set_hi; ++set) {
                const uint32_t first = uint32_t(to.size());
                for (const auto& pr : from) {
                    if (pr.kind != kProto || pr.set != set || pr.design != P.design || pr.mirror != (P.mirror ? 1 : 0)) continue;
                    ResiState::Inst in{ pr.g, false, false, glm::vec3(0.0f) };
                    in.g.xf = M; in.g.xf_prev = M;
                    const glm::vec3 a = R.base + P.at + resi::turned(pr.g.bmin, P.turns), c = R.base + P.at + resi::turned(pr.g.bmax, P.turns);
                    in.g.bmin = glm::min(a, c); in.g.bmax = glm::max(a, c);
                    glm::vec3 tint = in.g.tint; int tex = in.g.tex_albedo;
                    if (r_scheme(pr.mat, P.colours, tint, tex)) { in.g.tint = tint; in.g.tex_albedo = in.g.tex_normal = tex; in.g.fallback = tex >= 0 ? tint * 0.5f : tint; }
                    if (pr.mat.rfind("win_", 0) == 0 && resi::window_lit(int(pi), r_win_group(pr.mat))) { in.lit = true; in.glow = resi::window_colour(resi::window_tone(int(pi), r_win_group(pr.mat))); }
                    if (set == kShell && (pr.mat == "wall_in" || pr.mat == "ceil")) { in.wall = true; in.glow = glm::vec3(in.g.emissive); in.home = resi::house_home(int(pi)) ? 1.0f : 0.1f; }
                    to.push_back(in);
                }
                R.range[pi][size_t(set)] = { first, uint32_t(to.size()) - first };
            }
        }
    };

    // ------------------------------------------------------------------ the quarter
    switch (R.stage) {
    case ResiState::Out:
        if (d < resi::kRead) {
            unsigned kinds = 0;
            for (const auto& c : R.cars) kinds |= 1u << c.kind;
            R.job = std::async(std::launch::async, [base = R.base, plots = R.plots, numbers = R.numbers, kinds, wl = rt_.water_level, oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24)]() { jobs::Background bg; return r_read(base, plots, numbers, kinds, wl, oct); });
            R.stage = ResiState::Reading;
            if (r_log()) log::infof("[shoreside] reading the models (%.0f m from the quarter)", double(d));
        }
        break;
    case ResiState::Reading:
        if (R.job.valid() && R.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            R.items = R.job.get();
            if (R.items.empty()) {
                if (!R.warned) log::warnf("[shoreside] assets/residential/*.mesh missing - the quarter is bare ground (blender -b --python tools/residential/make_shoreside.py)");
                R.warned = true;
                R.stage = ResiState::In;
                break;
            }
            R.next = 0; R.building.clear();
            R.stage = ResiState::Building;
        }
        break;
    case ResiState::Building: {
        if (d > resi::kFree) { drop_now(R.building); R.items.clear(); R.stage = ResiState::Out; break; }
        CPU_SCOPE("+resi-build");
        const FrameBudget fb(2.0);                 // (6 parts a frame, and no more than 2 ms of them - the first always: engine/frame_budget.h)
        for (int k = 0; k < 6 && R.next < R.items.size() && (k == 0 || !fb.spent()); ++k, ++R.next) {
            Item& it = R.items[R.next];
            if (it.mesh.idx.empty()) continue;
            if (it.has_lods) stash_mesh_lods(reinterpret_cast<const Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size(), std::move(it.lods));
            std::vector<CastleMeshGpu> one;
            one.push_back(make_mesh_part(it.mesh));
            build_mesh_part_blas(one);
            R.building.push_back({ one[0], it.kind, it.design, it.mirror, it.set, it.mat, it.lit, it.dist, false });
            // (a lit window's tone; a street lamp's head: its own emissive, made four times as bright AT NIGHT below)
            R.building.back().glow = it.lit ? resi::window_colour(it.tone) : glm::vec3(one[0].emissive);
        }
        if (R.next < R.items.size()) break;
        R.parts = std::move(R.building); R.building.clear(); R.items.clear(); R.items.shrink_to_fit();
        for (size_t s = 0; s < kSets; ++s) R.tris[s] = 0;
        R.insts.clear();
        R.range.assign(R.plots.size(), {});
        instances(R.parts, R.insts, kShell, kFarSet);
        R.car_insts.clear();
        for (auto& c : R.cars) {
            c.first = uint32_t(R.car_insts.size()); c.on = false;
            const glm::mat4 M = glm::rotate(glm::translate(glm::mat4(1.0f), c.pos), -c.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
            for (const auto& pr : R.parts) {
                if (pr.kind != kProto || pr.set != kCars || pr.design != kCarDesign + c.kind) continue;
                ResiState::Inst in{ pr.g, false, false, glm::vec3(0.0f) };
                in.g.xf = M; in.g.xf_prev = M;
                in.g.bmin = c.lo; in.g.bmax = c.hi;
                if (pr.mat == "s_paint") in.g.tint = in.g.fallback = c.paint;
                R.car_insts.push_back(in);
                R.tris[kCars] += pr.g.mesh.index_count / 3;
            }
            c.count = uint32_t(R.car_insts.size()) - c.first;
        }
        R.street_tris = R.tile_tris = R.merged_tris = 0;
        for (const auto& p : R.parts) {
            const size_t t = p.g.mesh.index_count / 3;
            if (p.kind == kStreet || p.kind == kLamp) R.street_tris += t;
            else if (p.kind == kTile) R.tile_tris += t;
            else if (p.kind == kMerged) R.merged_tris += t;
        }
        for (size_t pi = 0; pi < R.plots.size(); ++pi)
            for (int s = kShell; s <= kFarSet; ++s)
                for (uint32_t i = 0; i < R.range[pi][size_t(s)].second; ++i) R.tris[s] += R.insts[R.range[pi][size_t(s)].first + i].g.mesh.index_count / 3;
        R.level.assign(R.plots.size(), -1);
        R.props_on.assign(R.plots.size(), 0); R.rooms_on.assign(R.plots.size(), 0);
        R.merged = d > resi::kMergedOut;
        R.night = -1.0f;
        R.stage = ResiState::In;
        ++hw_gen_;
        log::infof("[shoreside] the quarter is in: %zu parts on the GPU, %zu copies for %zu plots - triangles: shells %zu, props %zu, plain %zu, boxes %zu; street %zu, along it %zu; %zu parked cars %zu; the far model %zu (%.0f m from the quarter)",
R.parts.size(), R.insts.size(), R.plots.size(), R.tris[kShell], R.tris[kProps], R.tris[kMidSet], R.tris[kFarSet], R.street_tris, R.tile_tris, R.cars.size(), R.tris[kCars], R.merged_tris, double(d));
        break; }
    case ResiState::In:
        if (d > resi::kFree) {
            R.insts.clear(); R.car_insts.clear();
            retire(R.parts);
            ++hw_gen_;
            R.stage = ResiState::Out;
            log::infof("[shoreside] the quarter given back (%.0f m from it)", double(d));
        }
        break;
    }
    // the parked cars stand in the one space of all vehicles while the quarter is in (nothing is put into them)
    if (npc::VehicleSpace* V = vspace_ptr(); V && (R.stage == ResiState::In) != R.cars_in_space) {
        R.cars_in_space = R.stage == ResiState::In;
        for (size_t i = 0; i < R.cars.size(); ++i) {
            const uint32_t key = npc::vs_key(npc::VSys::Hazard, 0x800000u + uint32_t(i));
            if (R.cars_in_space) V->put(npc::vs_box(key, R.cars[i].pos, R.cars[i].yaw, kCarHalfL[R.cars[i].kind], 0.95f, 0.0f, npc::kVsParked));
            else V->drop(key);
        }
    }
    const bool in = R.stage == ResiState::In && !R.parts.empty();

    // ------------------------------------------------------------------ the rooms
    const bool rooms_wanted = in && !r_no_rooms();
    switch (R.rstage) {
    case ResiState::Out:
        if (rooms_wanted && d < resi::kRoomsRead) {
            R.rjob = std::async(std::launch::async, [plots = R.plots]() { jobs::Background bg; return r_read_rooms(plots); });
            R.rstage = ResiState::Reading;
            if (r_log()) log::infof("[shoreside] reading the rooms (%.0f m from the quarter)", double(d));
        }
        break;
    case ResiState::Reading:
        if (R.rjob.valid() && R.rjob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            R.ritems = R.rjob.get();
            R.rnext = 0; R.rbuilding.clear();
            R.rstage = R.ritems.empty() ? ResiState::In : ResiState::Building;
        }
        break;
    case ResiState::Building: {
        if (!rooms_wanted || d > resi::kRoomsFree) { drop_now(R.rbuilding); R.ritems.clear(); R.rstage = ResiState::Out; break; }
        CPU_SCOPE("+resi-rooms");
        const FrameBudget fb(2.0);
        for (int k = 0; k < 6 && R.rnext < R.ritems.size() && (k == 0 || !fb.spent()); ++k, ++R.rnext) {
            Item& it = R.ritems[R.rnext];
            if (it.mesh.idx.empty()) continue;
            if (it.has_lods) stash_mesh_lods(reinterpret_cast<const Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size(), std::move(it.lods));
            std::vector<CastleMeshGpu> one;
            one.push_back(make_mesh_part(it.mesh));
            build_mesh_part_blas(one);
            R.rbuilding.push_back({ one[0], it.kind, it.design, it.mirror, it.set, it.mat, false, 0.0f, false });
        }
        if (R.rnext < R.ritems.size()) break;
        R.rparts = std::move(R.rbuilding); R.rbuilding.clear(); R.ritems.clear(); R.ritems.shrink_to_fit();
        R.room_insts.clear();
        instances(R.rparts, R.room_insts, kRooms, kRooms);
        R.room_tris = 0;
        for (const auto& p : R.rparts) R.room_tris += p.g.mesh.index_count / 3;
        R.rstage = ResiState::In;
        ++hw_gen_;
        log::infof("[shoreside] the rooms are in: %zu parts on the GPU (%zu triangles, each design once), %zu copies (%.0f m from the quarter)", R.rparts.size(), R.room_tris, R.room_insts.size(), double(d));
        break; }
    case ResiState::In:
        if (!rooms_wanted || d > resi::kRoomsFree) {
            const bool had = !R.room_insts.empty();
            R.room_insts.clear();
            for (auto& r : R.range) r[kRooms] = { 0u, 0u };
            retire(R.rparts);
            if (had) { ++hw_gen_; log::infof("[shoreside] the rooms given back (%.0f m from the quarter)", double(d)); }
            R.rstage = ResiState::Out;
        }
        break;
    }
    if (!in) return;

    // ------------------------------------------------------------------ what is drawn now
    bool changed = false;
    const int force = r_force();
    const bool merged = force >= 0 ? force == 3 : (R.merged ? d > resi::kMergedOut : d > resi::kMergedIn);
    if (merged != R.merged) { R.merged = merged; changed = true; }
    for (size_t pi = 0; pi < R.plots.size(); ++pi) {
        const float pd = resi::box_distance(eye, R.plot_lo[pi], R.plot_hi[pi]);
        const int lv = force >= 0 ? std::min(force, 2) : resi::pick_level(R.level[pi], pd);
        const uint8_t pr = force >= 0 ? uint8_t(force == 0) : uint8_t(resi::shown(R.props_on[pi] != 0, pd, resi::kPropsIn, resi::kPropsOut));
        const uint8_t rm = uint8_t(lv == resi::kNear && resi::shown(R.rooms_on[pi] != 0, resi::box_distance(eye, R.house_lo[pi], R.house_hi[pi]), resi::kRoomsIn, resi::kRoomsOut));
        if (lv != R.level[pi] || pr != R.props_on[pi] || rm != R.rooms_on[pi]) { R.level[pi] = lv; R.props_on[pi] = pr; R.rooms_on[pi] = rm; changed = true; }
    }
    for (auto& p : R.parts) {
        if (p.kind != kTile) continue;
        const float pd = glm::distance(eye, glm::clamp(eye, p.g.bmin, p.g.bmax));
        const bool on = force >= 0 ? force == 0 : resi::shown(p.on, pd, p.dist, p.dist * 1.16f);
        if (on != p.on) { p.on = on; changed = true; }
    }
    for (auto& c : R.cars) {
        const bool on = force >= 0 ? force == 0 : resi::shown(c.on, resi::box_distance(eye, c.lo, c.hi), kCarsIn, kCarsOut);
        if (on != c.on) { c.on = on; changed = true; }
    }
    if (changed) {
        ++hw_gen_;
        if (r_log()) {
            int n[3] = {}, np = 0, nr = 0, nt = 0;
            for (size_t pi = 0; pi < R.plots.size(); ++pi) { ++n[std::clamp(R.level[pi], 0, 2)]; np += R.props_on[pi]; nr += R.rooms_on[pi]; }
            for (const auto& p : R.parts) nt += (p.kind == kTile && p.on) ? 1 : 0;
            std::vector<const CastleMeshGpu*> now;
            resi_parts(now);
            size_t tr = 0;
            for (const CastleMeshGpu* g : now) tr += g->mesh.index_count / 3;
            log::infof("[shoreside] drawn at %.0f m: %s - houses whole %d, plain %d, boxes %d; props of %d, rooms of %d, %d street tiles: %zu parts, %zu triangles",
                       double(d), R.merged ? "ONE FAR MODEL" : "houses", n[0], n[1], n[2], np, nr, nt, now.size(), tr);
        }
    }
    // the windows at night: the plain levels' lit windows glow, and a whole house's walls and ceilings
    // show through its glass as its rooms' lamps would light them
    const float night = glm::clamp(env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg), 0.0f, 1.0f);
    if (std::abs(night - R.night) > 0.01f || (night != R.night && (night == 0.0f || night == 1.0f))) {
        R.night = night;
        auto win = [&](glm::vec3 tone) { return night > 0.01f ? glm::vec4(tone * (kWindowGlow * night), 2.0f) : glm::vec4(0.0f); };
        for (auto& i : R.insts) {
            if (i.lit) i.g.emissive = win(i.glow);
            else if (i.wall) i.g.emissive = glm::vec4(i.glow + kRoomGlow * (night * i.home), 0.0f);
        }
        for (auto& p : R.parts) {
            if (p.lit) p.g.emissive = win(p.glow);
            // THE STREET LAMPS' HEADS (2026-12-03, round 2): a lamp that is off is a pale lens, not a light. By day the
            // head has the strength every other lamp's glass has (castle_mesh.cpp dims .a 1 emissives of that
            // strength to 0.12 by the same night value); only as night comes does it grow to four times that.
            // (It was four times as strong all day: 1.6 after the dimming - a lit lamp at noon.)
            else if (p.kind == kLamp) p.g.emissive = glm::vec4(p.glow * glm::mix(0.5f, 4.0f, night), 1.25f);
        }
    }
}

void VulkanEngine::resi_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!resi_ || !globe::current().home) return;
    const ResiState& R = *resi_;
    if (R.stage != ResiState::In || R.parts.empty()) return;
    for (const auto& p : R.parts) {
        if (p.kind == kLamp || (R.merged ? p.kind == kMerged : (p.kind == kStreet || (p.kind == kTile && p.on)))) out.push_back(&p.g);
    }
    if (R.merged) return;
    for (const auto& c : R.cars)
        if (c.on) for (uint32_t i = 0; i < c.count && c.first + i < R.car_insts.size(); ++i) out.push_back(&R.car_insts[c.first + i].g);
    for (size_t pi = 0; pi < R.plots.size() && pi < R.range.size(); ++pi) {
        const auto& rg = R.range[pi];
        auto run = [&](const std::vector<ResiState::Inst>& v, int set) {
            for (uint32_t i = 0; i < rg[size_t(set)].second && rg[size_t(set)].first + i < v.size(); ++i) out.push_back(&v[rg[size_t(set)].first + i].g);
        };
        const int lv = R.level[pi];
        run(R.insts, lv == resi::kNear ? kShell : lv == resi::kMid ? kMidSet : kFarSet);
        if (R.props_on[pi]) run(R.insts, kProps);
        if (R.rooms_on[pi] && R.rstage == ResiState::In) run(R.room_insts, kRooms);
    }
}

const std::vector<collision::AABB>& VulkanEngine::resi_colliders() const {
    static const std::vector<collision::AABB> none;
    // (2026-12-07, the engine round: COLLISION BEFORE THE PICTURE - the boxes are read at start-up from the
    //  sidecar and do not depend on the model being on the card. They were given only while the model was in,
    //  so a car set down there by the travel menu, the NPC systems' paths while the player was far, and the
    //  server module had no buildings here. Only a model found missing (a broken install) takes them away.)
    if (!resi_ || resi_->warned || !globe::current().home) return none;
    return resi_->cols;
}

void VulkanEngine::resi_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!resi_ || resi_->stage != ResiState::In || resi_->parts.empty() || !globe::current().home) return;
    for (const glm::vec3& p : resi_->lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
}

// The rooms' ceiling lamps, day and night (as the airfield's: descriptors.cpp): each fades out
// between 50 and 75 m - past where its house's rooms are drawn. Returns whether it added any.
bool VulkanEngine::resi_room_lights(glm::vec3 eye, std::vector<glm::vec4>& out) const {
    if (!resi_ || resi_->stage != ResiState::In || resi_->parts.empty() || !globe::current().home) return false;
    bool any = false;
    const ResiState& R = *resi_;
    for (size_t li = 0; li < R.room_lights.size(); ++li) {
        const glm::vec4& l = R.room_lights[li];
        const float dd = glm::distance(eye, glm::vec3(l));
        // (a house nobody is home in - residential.h house_home - is dark at night, until somebody walks into it)
        if (R.night > 0.5f && li < R.room_light_plot.size()) {
            const size_t pi = size_t(R.room_light_plot[li]);
            if (pi < R.house_lo.size() && !resi::house_home(int(pi)) && resi::box_distance(eye, R.house_lo[pi], R.house_hi[pi]) > 2.0f) continue;
        }
        if (dd < 75.0f) { out.push_back(glm::vec4(glm::vec3(l), l.w * (1.0f - glm::smoothstep(50.0f, 75.0f, dd)))); any = true; }
    }
    return any;
}

// VIBE_TEST_RESI_WALK=<designs>: THE PLAYER WALKS THE HOUSES (2026-12-03, round 2). Each design's .col file has a tour
// (`walk x y z`, written by make_shoreside.py beside the walls it passes): from the pavement in at the front door,
// through every room, up the stairs, the rooms upstairs, down again and out. A letter of <designs> is the first plot
// of that design (a capital: the first MIRRORED one), e.g. `abcde` or `aAbBcCdDeE`. The player is set down at the
// tour's first point and then walks it with his own movement and collision - the hook only turns him toward the next
// point and pushes the stick. A point is reached within 0.25 m (and, indoors, with his feet at its floor's height:
// that is what catches a fall through a floor or stairs that do not carry). No progress for five seconds = BLOCKED:
// the log says where, he is put on that point, and the walk goes on, so that one run lists every blocker.
// Called from loop_test_input (game_loop_test.cpp). Log lines: `[resiwalk]`.
void VulkanEngine::resi_test_walk(InputFrame& in) {
    static const char* spec = std::getenv("VIBE_TEST_RESI_WALK");
    if (!spec || !resi_) return;
    ResiState& R = *resi_;
    if (R.stage != ResiState::In || R.parts.empty() || frame_number_ < 300) return;
    struct Walk { std::vector<int> plots; size_t at = 0, k = 0; bool begun = false, placed = false, done = false; float best = 1e9f; int since = 0, ok = 0, bad = 0, settle = 0; };
    static Walk W;
    if (W.done) return;
    if (!W.begun) {
        W.begun = true;
        for (const char* c = spec; *c; ++c) {
            const char d = char(*c | 0x20); const bool mir = *c >= 'A' && *c <= 'Z';
            for (size_t pi = 0; pi < R.plots.size(); ++pi)
                if (R.plots[pi].design == d && R.plots[pi].mirror == mir && pi < R.tours.size() && !R.tours[pi].empty()) { W.plots.push_back(int(pi)); break; }
        }
        log::infof("[resiwalk] %zu houses to walk (%s)", W.plots.size(), spec);
    }
    if (W.at >= W.plots.size()) { W.done = true; log::infof("[resiwalk] ALL DONE"); return; }
    const size_t pi = size_t(W.plots[W.at]);
    const std::vector<glm::vec4>& T = R.tours[pi];
    const float half = game::Player::kHalfExtents.y;
    if (!W.placed) {
        player_.position = glm::vec3(T[0]) + glm::vec3(0.0f, half + 0.35f, 0.0f); player_.velocity = glm::vec3(0.0f);
        W.placed = true; W.k = 0; W.best = 1e9f; W.since = 0; W.ok = W.bad = 0; W.settle = 90;
        log::infof("[resiwalk] plot %zu (no. %d), design %c%s: %zu points", pi, R.plots[pi].number, R.plots[pi].design, R.plots[pi].mirror ? " mirrored" : "", T.size());
        return;
    }
    if (W.settle > 0) { --W.settle; return; }           // (the colliders near him are gathered again; he lands)
    if (W.k >= T.size()) {
        log::infof("[resiwalk] plot %zu design %c%s: %d of %zu points reached, %d BLOCKED", pi, R.plots[pi].design, R.plots[pi].mirror ? " mirrored" : "", W.ok, T.size(), W.bad);
        ++W.at; W.placed = false;
        return;
    }
    const glm::vec4 tg = T[W.k];
    const glm::vec3 pos = player_.position;
    const float dx = tg.x - pos.x, dz = tg.z - pos.z, d = std::sqrt(dx * dx + dz * dz), feet = pos.y - half;
    auto next = [&]() { ++W.k; W.best = 1e9f; W.since = 0; };
    if (d < 0.25f) {
        const bool level = tg.w < 0.5f || std::abs(feet - tg.y) < 0.30f;
        if (level) { ++W.ok; if (r_log()) log::infof("[resiwalk]   point %zu reached (feet %.2f)", W.k, double(feet - R.base.y)); }
        else { ++W.bad; log::warnf("[resiwalk]   point %zu reached but his feet are at %.2f, the floor there at %.2f - BLOCKED (fell through, or did not get up)", W.k, double(feet - R.base.y), double(tg.y - R.base.y)); }
        next();
        return;
    }
    player_.yaw = std::atan2(dx, -dz); player_.pitch = -0.15f;
    in.fwd = in.back = in.left = in.right = false;
    in.move_x = 0.0f; in.move_y = glm::clamp(d * 1.6f, 0.35f, 1.0f);
    if (d < W.best - 0.04f) { W.best = d; W.since = 0; }
    else if (++W.since > 300) {
        const resi::Plot& P = R.plots[pi];
        const glm::vec3 rel = pos - R.base - P.at;
        const glm::vec3 loc = resi::turned(rel, 4 - P.turns);
        ++W.bad;
        log::warnf("[resiwalk]   BLOCKED on the way to point %zu: stands %.2f m from it at (%.2f, %.2f, %.2f), in the plot's frame x %.2f y %.2f feet %.2f", W.k, double(d),
                   double(pos.x), double(pos.y), double(pos.z), double(P.mirror ? -loc.x : loc.x), double(-loc.z), double(feet - R.base.y));
        player_.position = glm::vec3(tg) + glm::vec3(0.0f, half + 0.3f, 0.0f); player_.velocity = glm::vec3(0.0f);
        W.settle = 30;
        next();
    }
}

// Where cars stand: the drives' spots first (`drives` of them), then the car park's bays. x, y, z, yaw.
const std::vector<glm::vec4>& VulkanEngine::resi_bays(int* drives) const {
    static const std::vector<glm::vec4> none;
    if (drives) *drives = resi_ ? resi_->drives : 0;
    return resi_ ? resi_->bays : none;
}

void VulkanEngine::resi_destroy() {
    if (!resi_) return;
    ResiState& R = *resi_;
    if (R.job.valid()) R.job.wait();
    if (R.rjob.valid()) R.rjob.wait();
    for (auto* v : { &R.parts, &R.building, &R.rparts, &R.rbuilding }) {
        std::vector<CastleMeshGpu> g;
        for (auto& p : *v) g.push_back(p.g);
        destroy_mesh_parts(g);
    }
    for (auto& r : R.retired) destroy_mesh_parts(r.second);
    delete resi_;
    resi_ = nullptr;
    sleep_destroy();                      // (the beds came with the houses)
}

}  // namespace vibe
