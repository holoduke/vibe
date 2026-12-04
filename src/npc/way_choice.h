#pragma once
// THE CHOICE AT A BLOCKAGE (2026-12-04, the owner: "I want more alternative roads ... assess the situation more
// often"). Until now a vehicle at something that stands for good went through a fixed order: a way round, then
// (after so many failures and so many seconds) a turn in the road; and a car further back took another route only
// where a rule said so. Here every way out is WEIGHED, each time the vehicle looks (the head of a queue twice a
// second, a car further back every two seconds), with the vehicle's own size and turning circle:
//
//   round it on the right     over its own lane's edge, the verge, the grass - when the ground there is wide enough
//   round it on the left      over the other lane (a gap in what comes, or its turn at the passage), the far verge
//   wait                      for a queue that moves, for its turn at the passage - never for a thing that stands for good
//   back up and re-approach   too near the thing to swing out and nobody close behind: the same ways from further back
//   turn round in the road    where the road is wider than the vehicle is long, and there is somewhere to go
//   another route             leave at a junction before the place (the road network: the caller's plan gives the detour)
//
// The measure is SECONDS LOST against driving straight on. What is not possible has no price (ok false, and why).
// The geometry is the planner's (npc/manoeuvre.h): the way out and back round something `lat` metres to the side is
// two S-curves on the vehicle's planning circle - a lorry needs 20 m to swing out where a car needs 9, and three
// metres more ground beside the thing. The choice only RANKS: the way itself is still planned and driven by the
// planner and the guard, the route by the system's own route plan. Pure numbers: tests/test_way_choice.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::npc {

enum class Way : uint8_t { RoundRight, RoundLeft, Wait, BackUp, UTurn, Reroute, Count };
inline const char* way_name(Way w) {
    static const char* k[] = { "round it on the right", "round it on the left", "wait", "back up and come again", "turn round in the road", "another route", "none" };
    return k[std::min<int>(int(w), 6)];
}

struct WayIn {
    // the vehicle (as the planner knows it: CarGeom)
    float hl = 2.28f, hw = 0.94f, min_radius = 3.95f;
    float cruise = 14.0f;              // m/s it would drive here with nothing in its way
    // the thing, against the vehicle's own line (metres right of it; the thing's half width across the road)
    float thing_off = 0.0f, thing_hw = 2.0f, thing_len = 4.0f;
    float room_ahead = 12.0f;          // metres from its nose to the thing's near edge
    // the ground: how far right / left of its line a vehicle's SIDE may go (asphalt, verge, grass up to whatever
    // stands: a wall, a bank, water), and how much of that is asphalt (the rest is driven slowly)
    float reach_right = 3.0f, reach_left = 5.7f;
    float paved_right = 1.9f, paved_left = 5.7f;
    // the traffic
    float oncoming_s = 1e9f;           // seconds until something comes down the other lane (1e9: nothing in sight)
    bool  contraflow = false;          // the thing takes both lanes: one direction at a time (TcPassages)
    float passage_wait = 0.0f;         // ... seconds until its direction is let in, as far as known
    int   queue_ahead = 0;             // vehicles before it at the place
    float per_car = 6.0f;              // seconds a vehicle of the queue takes to get through, as measured there
    bool  queue_moves = true;          // the queue ahead made way lately (somebody gets through)
    bool  behind = false;              // something stands close behind it
    // the road
    float road_width = 7.6f;           // asphalt from edge to edge (the turn in the road)
    bool  closed = false;              // the place is known closed: nobody got round
    int   failed = 0;                  // ways round this vehicle tried here and gave up
    float turn_detour = -1.0f;         // seconds more by the way it would drive after turning round (< 0: nowhere to go)
    float route_detour = -1.0f;        // seconds more by another route from the next junction before the place (< 0: none)
};

struct WayScore { bool ok = false; float cost = 1e9f; const char* why = ""; float lat = 0.0f, swing = 0.0f; };
struct WayOut {
    WayScore s[size_t(Way::Count)];
    Way best = Way::Count;             // Count: nothing to do but stand (and be taken for stuck by the caller's rules)
    const WayScore& of(Way w) const { return s[size_t(w)]; }
};

// How long is the S-curve that takes a vehicle `lat` metres to the side on a circle of radius R (two arcs)?
inline float way_swing(float lat, float R) {
    lat = std::abs(lat);
    if (lat >= 2.0f * R) return 2.0f * R + (lat - 2.0f * R);      // (two quarter circles and a straight across)
    return std::sqrt(std::max(4.0f * R * lat - lat * lat, 0.0f));
}

inline WayOut way_choose(const WayIn& in) {
    WayOut o;
    const float R = in.min_radius / 0.88f;                         // (the planner's circle: manoeuvre.cpp kmax)
    const float kClear = 0.6f, kGear = 1.5f, kBackV = 1.3f;
    const float queue_wait = float(std::max(in.queue_ahead, 0)) * in.per_car;
    // ---- round it, each side: far enough over to clear it, on ground that is there
    auto round_side = [&](bool right) {
        WayScore w;
        // (the vehicle's middle must go this far to that side of its line)
        const float edge = right ? in.thing_off + in.thing_hw : -(in.thing_off - in.thing_hw);
        const float lat = std::max(edge + in.hw + kClear, 0.0f);
        const float reach = right ? in.reach_right : in.reach_left, paved = right ? in.paved_right : in.paved_left;
        w.lat = right ? lat : -lat;
        w.swing = way_swing(lat, R);
        if (in.closed) { w.why = "known closed: nobody got round"; return w; }
        if (lat + in.hw > reach) { w.why = "not wide enough for it there"; return w; }
        // out, along the thing, back: the way's length against the straight one, at the pace of the ground
        const float out = w.swing, along = in.thing_len + 2.0f * in.hl;
        const float len = 2.0f * std::sqrt(out * out + lat * lat) + along;
        const float off_paved = std::clamp((lat + in.hw - paved) / std::max(in.hw * 2.0f, 0.1f), 0.0f, 1.0f);
        const float v = 4.5f - 1.5f * off_paved;                   // (man_step: 4.5 m/s on asphalt, 3 on grass)
        w.cost = len / v - (2.0f * out + along) / std::max(in.cruise, 1.0f);
        if (!right) {
            // (the other lane: a gap long enough, or it waits for one; at a passage, its turn)
            const float need = len / v + 2.0f;
            if (!in.contraflow && in.oncoming_s < need) w.cost += in.oncoming_s + 4.0f;
        }
        if (in.contraflow) w.cost += in.passage_wait;
        w.cost += queue_wait + 10.0f * float(std::max(in.failed, 0));
        w.ok = true; w.why = off_paved > 0.0f ? "over the verge" : "on the asphalt";
        return w;
    };
    WayScore right = round_side(true), left = round_side(false);
    // (too near the thing to swing out: it has to back up first - with nobody behind; else that side is no way now)
    WayScore& back = o.s[size_t(Way::BackUp)];
    for (WayScore* w : { &right, &left }) {
        if (!w->ok || in.room_ahead >= w->swing * 0.75f) continue;
        const float more = w->swing * 0.75f - in.room_ahead;
        if (in.behind) { w->ok = false; w->cost = 1e9f; w->why = "too near to swing out, and somebody close behind"; continue; }
        const float c = w->cost + 2.0f * kGear + more / kBackV + more / 4.5f;
        if (c < back.cost) { back.ok = true; back.cost = c; back.why = "too near to swing out"; back.lat = w->lat; back.swing = w->swing; }
        w->ok = false; w->cost = 1e9f; w->why = "too near to swing out: back up first";
    }
    o.s[size_t(Way::RoundRight)] = right; o.s[size_t(Way::RoundLeft)] = left;
    // ---- wait: only for what will move - a queue that gets through
    {
        WayScore& w = o.s[size_t(Way::Wait)];
        if (in.queue_ahead > 0 && in.queue_moves && !in.closed) { w.ok = true; w.cost = queue_wait + (in.contraflow ? in.passage_wait : 0.0f); w.why = "the queue ahead gets through"; }
        else w.why = in.queue_ahead > 0 ? "the queue ahead does not move" : "what stands there stands for good";
    }
    // ---- turn round in the road (npc/turn_round.h turn_fits: wider than the vehicle is long, and 1.2 m)
    {
        WayScore& w = o.s[size_t(Way::UTurn)];
        if (in.turn_detour < 0.0f) w.why = "nowhere to go from the other lane";
        else if (in.road_width < 2.0f * in.hl + 1.2f) w.why = "the road is narrower than it is long";
        else {
            // (moves: the road's width against the circle - three for a car on a two-lane road, more for a long one)
            const int moves = std::clamp(int(std::ceil(2.0f * R / std::max(in.road_width - 2.0f * in.hl * 0.5f, 1.0f))) | 1, 1, 9);
            w.ok = true; w.cost = float(moves) * (3.1416f * R / float(moves) / 1.6f + kGear) + in.turn_detour + (in.oncoming_s < 8.0f ? in.oncoming_s + 4.0f : 0.0f);
            w.why = "room to turn";
        }
    }
    // ---- another route
    {
        WayScore& w = o.s[size_t(Way::Reroute)];
        if (in.route_detour < 0.0f) w.why = "no junction before it, or no other way";
        else { w.ok = true; w.cost = in.route_detour; w.why = "a junction before the place"; }
    }
    float best = 1e9f;
    for (int i = 0; i < int(Way::Count); ++i) if (o.s[i].ok && o.s[i].cost < best) { best = o.s[i].cost; o.best = Way(i); }
    return o;
}

}  // namespace vibe::npc
