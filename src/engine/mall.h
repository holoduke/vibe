#pragma once
// KESTREL COURT: the shopping centre by the interchange (2026-12-09; the owner: "make a shopping center at the
// place where I am now. Near the intersection, big one ... various quality levels ... optimize it for large
// levels"). WHERE IT IS and the rules of what is drawn of it at which distance - numbers only (no engine types:
// tests/test_mall.cpp), for its road (highway.cpp build_mall_road), its place's record (assets/world/home.places
// `mall`, `mall_paving`: keep in step - a test holds them together) and its loader (vk_engine/places/mall.cpp).
// The model: tools/mall/make_mall.py -> assets/mall/mall.mesh | mall_in.mesh | mall_far.mesh | mall.col | mall.nav,
// its origin at the plot's middle on the terrace.
//
// WHERE, AND WHY THERE: the owner stood at (1206, 1601), 60 m south of the coast road just west of the
// interchange - in a hollow at 60 - 67 m under the power line (x = 1250). Right east of it lies the one level
// piece of land by the interchange: a plateau at 68 - 74 m between the power line, the ramp that leaves the
// coast road for the south highway (it curves round the plateau's north-east) and the south highway. The plot
// is that plateau: 156 m x 162 m, its nearest edge 66 m from where the owner stood, 30 m clear of the ramp,
// 22 m of the power line. The building stands along the south edge and looks NORTH over its car park to the
// coast road and the interchange (the pylon sign at the north-east corner is what the highways see); its road
// leaves the coast road's south side 70 m west of the ramp's nose and comes in at the north-west corner.
// Home coordinates (x east, z south), metres.

#include <algorithm>
#include <cmath>

namespace vibe::mall {

constexpr float kOriginX = 1350.0f, kOriginY = 70.5f, kOriginZ = 1685.0f;
constexpr float kHalfX = 78.0f, kHalfZ = 81.0f;                     // the plot: 156 m x 162 m, paved from edge to edge
constexpr float kSlabTop = 0.06f;                                   // the asphalt's top over the origin's height (make_mall.py TOP)
constexpr float kFloor = 0.20f;                                     // the plaza's pavers and the building's floor (make_mall.py FL)
// The building's box in the plot's frame (x east, z south from the origin; make_mall.py writes the same as `building`).
constexpr float kBuilding[4] = { -60.0f, 8.0f, 60.0f, 72.0f };      // min x, min z, max x, max z
constexpr float kRoofTop = 14.0f;                                   // the sign wall's top over the origin
// The gate: on the plot's west edge, the west end of the car park's north aisle, entered heading east.
constexpr float kGateX = kOriginX - kHalfX, kGateZ = kOriginZ - 77.5f;
// Its road (highway.cpp build_mall_road): from the coast road's point nearest kRoadFrom, square off it to the
// south, then through these points to the gate (clear of the power line's tower at (1250, 1592)).
constexpr float kRoadFrom[2] = { 1212.0f, 1556.0f };
constexpr float kRoadVia[][2] = { { 1232.0f, 1600.0f }, { 1252.0f, 1607.5f } };

// WHAT IS DRAWN. Three models of the whole place, each made by the script (the same walls with less on them,
// not a simplifier's guess), picked by the distance from the eye to the plot's box, with slack both ways:
//   kNear  the shell (walls with both skins, glazing, canopy, roof plant, the concourse's walls and floors)
//          and the car park's furniture (each group with its own distance: `@<metres>` in its name)
//   kMid   plain walls, the glazing as lit quads, the big signs, the roof's large boxes, the asphalt sheet
//   kFar   a few boxes with the front's glass as one lit band, the pylon sign's face
// Nearer still: the SHOPS' DRESSING and the concourse's furniture (their own file, read only near by). The
// PARKED CARS are instances of the game's car models with the near model, two boxes each in the mid model.
enum Level : int { kNear = 0, kMid = 1, kFar = 2 };
constexpr float kNearIn = 170.0f, kNearOut = 195.0f;
constexpr float kMidIn = 650.0f, kMidOut = 720.0f;
constexpr float kInsideIn = 75.0f, kInsideOut = 90.0f;             // the dressing: from the BUILDING's box

// The files: the far model is read within kFarRead (it is a few hundred triangles), the near and mid models
// within kRead, the dressing within kInsideRead of the building; each given back beyond its `Free`.
constexpr float kFarRead = 7000.0f, kFarFree = 8000.0f;
constexpr float kRead = 900.0f, kFree = 1150.0f;
constexpr float kInsideRead = 180.0f, kInsideFree = 260.0f;

inline int pick_level(int now, float d) {
    switch (now) {
    case kNear: return d > kMidOut ? kFar : d > kNearOut ? kMid : kNear;
    case kMid:  return d < kNearIn ? kNear : d > kMidOut ? kFar : kMid;
    case kFar:  return d < kNearIn ? kNear : d < kMidIn ? kMid : kFar;
    }
    return d < kNearIn ? kNear : d < kMidIn ? kMid : kFar;
}
// Shown within `in`, gone beyond `out` (out > in), as it was between.
inline bool shown(bool now, float d, float in, float out) { return d < in ? true : d > out ? false : now; }

// The distance from a point to a box on the ground (0 inside): x0, z0, x1, z1.
inline float rect_distance(float x, float z, float x0, float z0, float x1, float z1) {
    const float dx = (std::max)((std::max)(x0 - x, x - x1), 0.0f), dz = (std::max)((std::max)(z0 - z, z - z1), 0.0f);      // (in brackets: max is a macro where windows.h came first)
    return std::sqrt(dx * dx + dz * dz);
}
inline float plot_distance(float x, float z) { return rect_distance(x, z, kOriginX - kHalfX, kOriginZ - kHalfZ, kOriginX + kHalfX, kOriginZ + kHalfZ); }
inline float building_distance(float x, float z) { return rect_distance(x, z, kOriginX + kBuilding[0], kOriginZ + kBuilding[1], kOriginX + kBuilding[2], kOriginZ + kBuilding[3]); }

// WHICH BAYS HAVE A CAR. The same every run: by the bay's number, more of them taken near the doors than at the
// far end of the car park (`toward` 0 = the row farthest from the building, 1 = the nearest). About two in five.
inline unsigned bay_hash(int bay) { unsigned h = (unsigned(bay) + 7u) * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return h; }
inline bool bay_taken(int bay, float toward) {
    const float want = 0.18f + 0.42f * (toward < 0.0f ? 0.0f : toward > 1.0f ? 1.0f : toward);
    return float(bay_hash(bay) & 1023u) < want * 1024.0f;
}

}  // namespace vibe::mall
