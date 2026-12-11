#pragma once
// ROCKS KEEP OFF EVERY ROAD (2026-12-11, the owner: "near fuelstation in direction of airport there are rocks on the
// road").
//
// THE RULE: no rock - a boulder of the home tile, a formation, a cliff wall, a sandstone piece, a scree stone - stands
// with any of its footprint within a road's carriageway + shoulder (the verge: highway::kVerge in the road's own
// measure, so 8 m of a highway, 2.9 m of the castle lane) + kMargin. Every road of the network counts, by its own
// width: the coast highway, the south highway and its interchange's ramps, the side roads, the package roads
// (works_depot/access, mall/access ..), the castle lane, the dirt and cut tracks, the race track; a bridge's deck and a
// ramp at their height; the airfield's paving.
//
// Every rock placer asks `on_road` (or rockf::clear_of_roads, which samples a formation's whole box by the same rule)
// before a rock is stood; what it refuses is counted here by system, and the total is logged once
// ("[rocks] rocks removed from roads: N", rock_formations_gpu.cpp). VIBE_ROCKS_ON_ROADS=1: they are counted and
// logged with their places but kept (to see what was there).
//
// No placement is cached on disk: every rock list is made from the road network at start-up or as its cell streams
// in, so a changed network (assets/world/home.roadnet) moves the rocks with it.
// tests/test_road_clear.cpp holds the rule to every line of the shipped network.
#include "engine/airfield.h"
#include "engine/highway.h"

#include <atomic>
#include <cmath>
#include <cstdlib>

namespace vibe::road_clear {

constexpr float kMargin = 1.0f;         // m beyond the verge's edge

// The rule as numbers: a thing of footprint radius r (m) whose middle lies `ad` from a road's centre line in that
// road's own measure (highway::nearest's |d|), on a road of width class k - does it reach the road?
inline bool reaches(float ad, float k, float r, float margin = kMargin) {
    return ad * k < highway::kVerge * k + margin + r;
}
// The surface's height window a rock must keep out of: from just under the road (a root under it is not in the way)
// to 5 m over it (under a bridge's deck, or on the top of a cut, it is not on the road).
inline bool in_height(float y_lo, float y_hi, float road_y) { return y_hi > road_y - 0.4f && y_lo < road_y + 5.0f; }

// Does a rock of footprint radius r at (x, z), from y_lo to y_hi, stand on a road (as above)? Home coordinates.
inline bool on_road(float x, float z, float r, float y_lo = -1e9f, float y_hi = 1e9f, float margin = kMargin) {
    if (!highway::ready()) return false;
    float d, h, s; int ln = 0;
    if (highway::nearest(x, z, 64.0f, d, h, s, ln) && reaches(std::abs(d), highway::line_width(ln), r, margin) && in_height(y_lo, y_hi, h)) return true;
    float dk;
    if ((highway::deck(x, z, dk) || highway::ramp_at(x, z, 14.0f + r, dk)) && y_hi > dk - 2.5f && y_lo < dk + 6.0f) return true;
    if (airfield::in_box(x, z) && airfield::paved_sd(x, z) < margin + r) return true;
    return false;
}

// ---- the count of what the rule took off a road ----
// kColumn: a formation, cliff wall or sandstone piece that rockf::clear_of_roads used to let stand (it tested each point
// of the piece's box at its own height; a piece let into the ground could have no point in the road's height window).
enum System { kHomeRocks = 0, kFormations, kColumn, kScree, kSystems };
inline const char* system_name(int s) {
    static const char* n[kSystems] = { "home boulders and pavements", "formations moved after their test", "formations, cliff walls and sandstone seen by the column test", "scree" };
    return s >= 0 && s < kSystems ? n[s] : "?";
}
inline std::atomic<int> g_removed[kSystems]{};
inline void count(System s) { g_removed[s].fetch_add(1, std::memory_order_relaxed); }
inline int removed(int s) { return g_removed[s].load(std::memory_order_relaxed); }
inline int removed_total() { int n = 0; for (int s = 0; s < kSystems; ++s) n += removed(s); return n; }
// VIBE_ROCKS_ON_ROADS=1: count them, but keep them standing.
inline bool keep() { static const bool k = std::getenv("VIBE_ROCKS_ON_ROADS") != nullptr; return k; }      // rocks on a road counted and logged, but left standing (road_clear.h)

}  // namespace vibe::road_clear
