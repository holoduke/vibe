#pragma once
// THE AIRFIELD: a military airbase in the green valley west of the coast road, a kilometre north
// of the river's bridge (the owner: "if you go over the bridge from the launchpad, continue for
// about a km. then on the left we have a large green area. make the airfield there. single
// strip. the airstrip goes in the direction of the sea.").
//
// Home coordinates (x east, z south). Everything is laid out on the axes: the runway runs east -
// west, toward the sea (runway 09 takes off over the coast; 27 lands from the sea).
//
//   the runway        x 180 .. 1380 (1200 m), 45 m wide, its centre line at z = -330; paved
//                     blast pads 60 m beyond each end
//   taxiways          two connectors north to a parallel taxiway at z -450 (x 1050 .. 1310)
//   the apron         x 1070 .. 1300, z -570 .. -460; the hangar north of it, the tower, the
//                     operations building (briefing, waiting) and the car park east of it
//   the gate          on the east fence at z -430; a short road east to the coast road
//
// THE GROUND (the landscape formula: shaders/world_map.glsl wm_airfield - KEEP IN STEP):
//   * a level terrace over the union of three rectangles (the runway's strip, the base, the
//     access road's corridor), at 66 m (the coast road's own height beside it) east of x = 1000
//     and rising 1 % westward from there (the western hills: 75 m at the far end);
//   * met by the natural ground over 60 m round it (cuttings into the hills, fill over the
//     hollows);
//   * under the paving (runway, taxiways, apron, roads, car park) the ground lies 40 cm DOWN:
//     the paved meshes (tools/airfield/make_airfield.py) lie 4 cm over the terrace level, and
//     neither the ground's close relief nor the grass reaches through them.
// The ground in the home tile (|x|, |z| < 1024: the runway's western two thirds) is the baked
// height map: world.cpp cuts this same rule into it and into its baseline (as a road's shelf).
//
// The rest - the model, its colliders, lights, the people, the aircraft - is vk_engine/airfield.cpp.
#include <algorithm>
#include <cmath>
#include <functional>

namespace vibe {
namespace airfield {

// The runway (m): its centre line's z, its ends' x, its half width, the blast pads' length.
constexpr float kRwyZ = -330.0f, kRwyX0 = 180.0f, kRwyX1 = 1380.0f, kRwyHalfW = 22.5f, kBlast = 60.0f;
// The terrace's level east of kLevelX; rising kRise per metre west of it.
constexpr float kLevel = 66.0f, kLevelX = 1000.0f, kRise = 0.01f, kLevelXMin = 100.0f;
constexpr float kBlend = 60.0f;            // natural ground back by here (0.6 - 1.4 x this: the broken edge below)
constexpr float kRough = 22.0f;            // the broken edge (2026-12-08; home.places airfield_terrace `rough`, world_places.h ground_rough): the level up to this far out
constexpr float kDip = 0.40f;              // the ground under the paving, below the terrace level
constexpr float kPaveTop = 0.04f;          // the paving's top over the terrace level
// The terrace: three rectangles (x0, z0, x1, z1).
constexpr float kTerrace[3][4] = {
    { 100.0f, -410.0f, 1455.0f, -250.0f },     // the runway's strip
    { 1030.0f, -625.0f, 1455.0f, -410.0f },    // the base: apron, hangar, tower, operations, car park
    { 1455.0f, -444.0f, 1510.0f, -420.0f },    // the access road to the coast road (to z -444 for the staff lane: 2026-12-07)
};
// The paved rectangles (the ground 40 cm under them). Where two slabs meet, one rectangle runs 2 m INTO the other
// (2026-12-10; assets/places/airfield/airfield.places has the same numbers): the sink fades out inside each
// rectangle's own edge, and two that only touched left a band of unsunk ground through the paving at the joint.
// The area they cover together is what it was.
constexpr int kPavedN = 11;
constexpr float kPaved[kPavedN][4] = {
    { 120.0f, -352.5f, 1440.0f, -307.5f },     // the runway and its blast pads
    { 1290.0f, -460.0f, 1310.0f, -350.0f },    // taxiway A (east connector)
    { 1050.0f, -460.0f, 1070.0f, -350.0f },    // taxiway B (west connector)
    { 1050.0f, -460.0f, 1310.0f, -440.0f },    // the parallel taxiway
    { 1070.0f, -570.0f, 1300.0f, -458.0f },    // the apron
    { 1300.0f, -436.0f, 1505.0f, -424.0f },    // the road from the gate (in through the base; its last 18 m to the coast road lie on the ground: airfield.cpp)
    { 1298.0f, -490.6f, 1440.0f, -434.0f },    // the car park and the forecourt of the tower and the operations building (to its slab: 2026-12-07)
    // ... and under the buildings' floors (2026-11-29: a floor is 20 cm over the terrace, and the
    // ground's close relief - rills, clods, stones to 17 cm - and its plants came up through it)
    { 1139.0f, -616.0f, 1217.0f, -568.0f },    // the hangar
    { 1349.6f, -513.4f, 1430.4f, -488.6f },    // the operations building
    { 1433.0f, -421.0f, 1448.0f, -410.0f },    // the guard house
    { 1438.0f, -442.5f, 1485.0f, -434.0f },    // the staff lane outside the forecourt (2026-12-07; its taper to x 1500 lies on the ground unsunk)
};
// THE STAFF CAR PARK on the forecourt (2026-12-07; tools/airfield/make_airfield.py staff_car_park - KEEP IN STEP).
// Model space (X east, Y north from the origin below; game x = kOriginX + X, z = kOriginZ - Y): one way round - in
// from the road's lane in at X kStaffInX (the east end), north to the aisle at Y kStaffAisleY, west along it, out at X
// kStaffOutX to the lane out: the way out crosses the lane in DOWNSTREAM of the way in, where no queue for the car
// park stands (in at the west end and out at the east, the first layout, the way out crossed that queue and locked). kStaffBays bays a row from X kStaffBay0 every kStaffPitch, the north row's noses north, the south
// row's south, kStaffRow from the aisle's middle; none in the north row within 2 m of X kStaffWalkX (the walk to
// the operations building's door). The commuters who live at the airfield park here (npc_world.cpp).
constexpr float kStaffAisleY = 12.0f, kStaffInX = 210.0f, kStaffOutX = 128.0f, kStaffRow = 5.25f;
constexpr float kStaffBay0 = 138.0f, kStaffPitch = 2.6f, kStaffWalkX = 189.1f;
constexpr int kStaffBays = 24;
// What the formula needs to look at all (terrace + blend): x0, z0, x1, z1.
constexpr float kBox[4] = { 40.0f, -685.0f, 1570.0f, -190.0f };
// The model's origin (tools/airfield/make_airfield.py: everything of the base is laid out from
// here; x, z in home coordinates, y the terrace level there).
constexpr float kOriginX = 1200.0f, kOriginZ = -450.0f;
// The gate (on the east fence) and where its road meets the coast road.
constexpr float kGateX = 1451.0f, kGateZ = -430.0f;
// THE STAFF LANE (2026-12-07; tools/airfield/make_airfield.py staff_lane - KEEP IN STEP): a second lane in, north of
// the road, its middle at z kStaffLaneZ, kStaffLaneHalfW either side; it leaves the road's lane in over a taper from
// x kStaffTaper1X to kStaffTaper0X, has its own booth and boom at x kStaffBoomX (a badge check of kStaffCheckS), and
// runs on over the forecourt into the staff car park (npc_world.cpp; the boom: vk_engine/places/gates.cpp).
constexpr float kStaffLaneZ = -440.0f, kStaffLaneHalfW = 1.75f, kStaffBoomX = 1438.0f;
constexpr float kStaffTaper0X = 1485.0f, kStaffTaper1X = 1500.0f, kStaffCheckS = 3.5f;
// The boom's hinge (on its housing on the island, 0.3 m in from it, 0.95 m up; it lies across the lane to the north).
constexpr float kStaffHingeZ = -438.0f;

inline float sstep(float a, float b, float x) { float t = (std::clamp)((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
// The terrace's level at x.
inline float level(float x) { return kLevel + kRise * (std::max)(0.0f, kLevelX - (std::max)(x, kLevelXMin)); }
// Metres outside a rectangle (0 on and inside it); signed: negative inside.
inline float rect_out(float x, float z, const float* r) {
    const float qx = (std::max)((std::max)(r[0] - x, x - r[2]), 0.0f), qz = (std::max)((std::max)(r[1] - z, z - r[3]), 0.0f);
    return std::sqrt(qx * qx + qz * qz);
}
inline float rect_sd(float x, float z, const float* r) {
    const float ex = (std::max)(r[0] - x, x - r[2]), ez = (std::max)(r[1] - z, z - r[3]);
    return (std::max)(ex, ez) > 0.0f ? rect_out(x, z, r) : (std::max)(ex, ez);
}
inline bool in_box(float x, float z) { return x > kBox[0] && x < kBox[2] && z > kBox[1] && z < kBox[3]; }
// Metres from the terrace (0 on it; 1e9 far away).
inline float terrace_dist(float x, float z) {
    if (!in_box(x, z)) return 1e9f;
    return (std::min)((std::min)(rect_out(x, z, kTerrace[0]), rect_out(x, z, kTerrace[1])), rect_out(x, z, kTerrace[2]));
}
// Signed metres to the nearest paved rectangle's edge (negative inside).
inline float paved_sd(float x, float z) {
    float d = 1e9f;
    for (int i = 0; i < kPavedN; ++i) d = (std::min)(d, rect_sd(x, z, kPaved[i]));
    return d;
}
// While set (on the calling thread) the ground is worked out without the dip under the paving
// (what the paving itself is laid on: vk_engine/airfield.cpp).
inline thread_local bool t_no_dip = false;
inline thread_local bool t_off = false;        // (and without the airfield at all: the highway plans its route from the land as it was)
// THE RULE "the natural ground -> the ground with the airfield" was a function here (ground) and
// again in shaders/world_map.glsl (wm_airfield). It is DATA now: the places airfield_terrace (a
// `ground slope` over the three rectangles) and airfield_paving (a `ground sink` under the ten)
// in assets/world/home.places, applied by the one rule of engine/world_places.h. The two
// switches above are read where the level's shapes are asked for (terrain.cpp wm::stamps).
// (The rectangles above are still what clear_of, grass_free and woods read: they go to the
//  file with the claims - tests/test_world_places.cpp holds the two to each other meanwhile.)
// Where the floors of the buildings, the guard house and the road's mouth on the coast road
// stand (x0, z0, x1, z1; tools/airfield/make_airfield.py's "nograss" rectangles - keep in step).
constexpr int kFloorsN = 5;
constexpr float kFloors[kFloorsN][4] = {
    { 1137.0f, -618.0f, 1219.0f, -572.0f },    // the hangar
    { 1349.0f, -515.0f, 1431.0f, -486.0f },    // the operations building, its steps
    { 1432.0f, -422.0f, 1449.0f, -409.0f },    // the guard house and the sandbag post
    { 1503.0f, -441.0f, 1530.0f, -419.0f },    // the road's last stretch and its mouth on the coast road
    { 1519.0f, -444.5f, 1528.5f, -436.0f },    // the mouth's north corner (airfield.cpp: rounded, 6 m; the south one lies in the rectangle above)
};
// NO GRASS: on the paving and 1.2 m round it, and under the floors. THE one rule every kind of
// grass and small plant reads at the airfield: the home tile's lawn mask (terrain_textures.cpp),
// the rules picture of the long tufts and every scattered plant (ScatterParams::blocked,
// scatter.h), the near ground's bake beyond the home tile (veg_stream.cpp wv_nf_poll) - from
// which the GPU tufts, the turf, the flowers and the raymarched lawn all take "may grow here".
inline bool grass_free(float x, float z) {
    if (!in_box(x, z)) return false;
    if (paved_sd(x, z) < 1.2f) return true;
    for (int i = 0; i < kFloorsN; ++i)
        if (x > kFloors[i][0] && x < kFloors[i][2] && z > kFloors[i][1] && z < kFloors[i][3]) return true;
    return false;
}
// No woods, rocks or bushes here: on the terrace and within `margin` of it.
inline bool clear_of(float x, float z, float margin) { return terrace_dist(x, z) < margin; }
// What woods are left (0 .. 1) round the terrace (shaders: wm_forest).
inline float woods(float x, float z) { const float d = terrace_dist(x, z); return d > 1e8f ? 1.0f : sstep(15.0f, 45.0f, d); }

}  // namespace airfield

// VIBE_AIRFIELD_SEARCH=1: logs where an east-west runway fits (vk_engine/airfield.cpp).
void airfield_site_search(const std::function<float(float, float)>& ground, float water_level);

}  // namespace vibe
