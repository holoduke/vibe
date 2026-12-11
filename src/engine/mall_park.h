// THE SHOPPING CENTRE'S CAR PARK as the commuters drive it (2026-12-10; the model: tools/mall/make_mall.py car_park,
// in the place's frame - x east, z south from the plot's middle; vk_engine/npc_world.cpp commute_setup lays the lanes).
// Three aisles, each cut in two by the middle lane. Since the place's third round (2026-12-10) every aisle is OPEN at both
// ends - each block of bays ends in a kerbed cap with 1.5 m corners - and a half is entered from the ring road through
// its outer opening, by a lane in and a lane out (their curves keep 1.85 m between a car's middle and the caps' kerbs).
// The openings onto the middle lane are left to the walkers (the east half's drivers walk down it to the doors). The ring road is driven one way: the north leg
// westward, the west leg south, the road before the front eastward, the east leg north.
// Of every five bays along a row three are kept free of the package's own parked cars (place_bay_reserved): the middle
// one is a commuter's, the two beside it stay empty - a car turning in from a lane 1.4 m off the aisle's middle sweeps them.
// THE LAYOUT IS TURNED HALF ROUND IN THE PLOT (2026-12-11, agent "mall4"; the owner: the centre moved 50 m south and its
// main entrance at the road works depot's crossroads on the south highway): the building stands along the plot's NORTH
// edge and faces SOUTH over the car park. The numbers below are the layout as it was drawn (building south, front north);
// a point (x, z) of them lies at the plot's (-x, -z): to_plot / from_plot. Directions turn the same way.
#pragma once
#include <cmath>

namespace vibe::mall_park {

constexpr float kTurn = -1.0f;                                           // plot = kTurn * layout (both axes)
inline float to_plot(float v) { return kTurn * v; }
inline float from_plot(float v) { return kTurn * v; }

constexpr float kAisleZ[3] = { -63.75f, -44.5f, -25.25f };
constexpr float kRingN = -77.35f, kRingX = 74.75f, kFrontZ = -10.5f;      // the ring's north leg, its west / east legs (-/+), the road before the front
constexpr float kLaneOff = 1.4f;                                         // a half aisle's lanes, either side of its middle
constexpr float kBay0 = 6.78f, kBayPitch = 2.56f;                        // the first bay's middle from the plot's axis, a bay's width
constexpr float kBayMid = 5.75f;                                        // a bay's middle from its aisle's (5 m bays, a 6.5 m aisle)
// Where a commuter's car stands, nose in: 15 cm nearer the aisle than the bay's middle - its nose clear of the island's
// kerb (the longest car is 5.3 m in a 5 m bay), its tail on the bay's line, never over it.
constexpr float kCarFromAisle = kBayMid - 0.15f;
// THE WEST GATE (the layout's EAST edge, x = +78): the middle of the place's road `mall/west` where it meets the plot.
// 2026-12-11, agent "mall5": it lies NORTH of the front road in the plot (the layout: 11.6 m beyond it toward the building;
// it was at -9.9, in line with the front road), so that a car coming in joins the leg (kRingX) before aisle 3's way in -
// kWestInJoinZ - with all three aisles of that half ahead: it runs down the leg's outer side (kWestInX, 1.5 m beside the
// ring's own line, so that aisle 3's way in still begins on the RING - the lanes' joins go by the nearest lane) with a branch of its own into aisle 3, and merges with the ring
// past that aisle's mouth. Who leaves comes off the front road and up the leg's inner side (kWestOutX, against the
// leg's way but beside it: the leg is 8.5 m of asphalt there) to the gate.
constexpr float kWestGateZ = 1.1f;
constexpr float kWestInJoinZ = kWestGateZ - 9.6f;                        // where the way in has turned onto the leg (z of the layout)
constexpr float kWestInX = 74.75f + 1.5f;                                // its line down the leg (kRingX + 1.5; the asphalt's edge is at 78)
constexpr float kWestOutX = 71.6f;                                       // the way out's line up the leg (1.9 m from the plaza's kerb at 69.5)
constexpr float kWalkX = -52.86f;                                        // the marked walkway from the main gate to the plaza (the plot's x +52.86)
constexpr float kTop = 0.06f, kPlaza = 0.20f;

inline int  bay_slot(float x) { return int(std::lround((std::abs(x) - kBay0) / kBayPitch)); }
inline bool in_park(float x, float z) { return std::abs(x) < 70.0f && z > -73.0f && z < -16.0f; }
// A commuter's bay / a bay kept free of the package's parked cars.
// (not the group nearest the aisle's mouth, slot 22: a car turning into a bay 7 m inside the mouth held the cars behind it
//  out on the ring road - the first visitor's bay is 20 m in)
// (nor a bay beside the marked walkway, slot 18 of the west half: a car backing out of it sweeps the walkway, where the
//  drivers walk to the doors - one stood waiting for a walker who waited for it, and the aisle's queue behind it; 2026-12-11)
inline bool beside_walk(float x) { return x < 0.0f && std::abs(bay_slot(x) - bay_slot(kWalkX)) <= 1; }
inline bool bay_commuter(float x, float z) { return in_park(x, z) && bay_slot(x) % 5 == 2 && bay_slot(x) < 20 && !beside_walk(x); }
// (... and the two outermost of a row: a car turning in over the end island swings past them)
inline bool bay_reserved(float x, float z) { const int s = bay_slot(x) % 5; return in_park(x, z) && ((s >= 1 && s <= 3) || bay_slot(x) >= 23); }
// The aisle a bay opens to (0..2), -1: none.
inline int  bay_aisle(float z) { for (int k = 0; k < 3; ++k) if (std::abs(std::abs(z - kAisleZ[k]) - kBayMid) < 0.6f) return k; return -1; }

}  // namespace vibe::mall_park
