#pragma once
// A HOLE IN THE ROAD (2026-12-03, the owner: "when a hole is made by a bomb on the road the cars are
// driving through it like nothing happened ... when the hole is really big let cars drive around it,
// even through grass").
//
// A bomb's crater that is too deep to drive through is a HAZARD: something that stands for good where it
// is, and that no vehicle is driven into. The engine keeps the list (vk_engine/security_world.cpp), puts
// each one in the one space of all vehicles (npc/vehicle_space.h, VSys::Hazard: a parked outline - so the
// guard keeps every system's vehicles out of it, and the commuters' "stands for good" is true of it) and
// hands it to the traffic as an Obstacle with `hole` set.
//
// What is different about a hole: a wreck is gone round on the asphalt (the other lane, a little of the
// verge); a hole can be wider than the road. So for a hole - and only for a hole - a driver may leave the
// asphalt: over the verge and the grass beside it, as far out as kOffRoad from the road's centre line,
// where the ground lets a car drive (the caller's `drivable`). Which side, and how far over, is ONE
// decision for every system that steers by a distance from a line: pass_round below
// (tests/test_security.cpp "going round a hole").
#include <algorithm>
#include <cmath>
#include <functional>

namespace vibe::npc {

constexpr float kHoleMinDepth = 0.6f;     // a crater deeper than this is not driven through (shallower: a jolt)
constexpr float kOffRoad = 15.5f;         // how far from the road's centre line a car may go to get round a hole (m)
constexpr float kHoleClear = 1.1f;        // room kept between the car's side and the hole's edge (its raised rim is beyond the outline)
constexpr float kHoleSpeed = 4.5f;        // m/s over the grass round a hole

struct PassRound {
    bool  ok = false;
    float lat = 0.0f;        // where the car's middle goes: metres right of the line (left: < 0)
    bool  off_road = false;  // it leaves the asphalt
};

// A car `hw` half wide that drives `lat_me` right of a line, and something `hw_o` half wide whose middle
// lies `lat_o` right of that line. The asphalt reaches from -road_half to +road_half; `reach`: how far from
// the line the car's MIDDLE may go at all (kOffRoad for a hole; road_half - hw, about, for a wreck).
// `clear`: room between the two. `drivable(lat)`: may the car drive with its middle there (the caller looks
// at the ground and at what stands there; null: yes). `right_first`: try the right-hand side first (traffic
// that drives on the right keeps out of the oncoming lane when both sides are as good).
// The side that takes the car least far from where it drives is taken; a side that is not drivable, or
// further out than `reach`, is not. Nothing to go round (it does not lie on the car's strip): ok, lat = lat_me.
inline PassRound pass_round(float lat_me, float hw, float lat_o, float hw_o, float road_half, float reach, float clear,
                            const std::function<bool(float)>& drivable = nullptr, bool right_first = true) {
    PassRound r;
    const float need = hw + hw_o + clear;
    if (std::abs(lat_o - lat_me) >= need) { r.ok = true; r.lat = lat_me; r.off_road = std::abs(lat_me) + hw > road_half; return r; }
    const float cand[2] = { lat_o + need, lat_o - need };       // right of it, left of it
    float best = 1e9f;
    for (int k = 0; k < 2; ++k) {
        const float lat = cand[k];
        if (std::abs(lat) > reach) continue;
        if (drivable && !drivable(lat)) continue;
        // (how far it has to move over; a tie goes to the side asked for first)
        const float cost = std::abs(lat - lat_me) - ((k == 0) == right_first ? 0.01f : 0.0f);
        if (cost < best) { best = cost; r.ok = true; r.lat = lat; }
    }
    if (r.ok) r.off_road = std::abs(r.lat) + hw > road_half;
    return r;
}

}  // namespace vibe::npc
