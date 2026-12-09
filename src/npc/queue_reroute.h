#pragma once
// ANOTHER ROUTE OUT OF A LONG QUEUE (2026-12-09, the owner: "cars waiting in a long queue still don't plan an
// alternative route"). Until now a commuter took another way only when the road ahead was KNOWN closed or busy
// (a hole, a closed lane: commute.cpp "A ROAD CLOSED FURTHER ON"); a queue of unknown cause - a car that will not
// move, a jam at a join, a slow crawl - was waited out until the jam ladder's turn in the road. Now a car that has
// stood (or crawled) a while in a queue LOOKS for a route to its goal that does not pass where the queue is held
// (the queue's head: the road graph's plan with that place banned) and takes it when the detour is the quicker.
// The route is the road graph's: it leaves at a junction (a legal turn-off, giving way as at any join) - no U-turn
// is added here (the turn in the road stays the jam ladder's rung), nothing passes through anything.
// Pure numbers: tests/test_queue_reroute.cpp "[reroute]".
#include <algorithm>

namespace vibe::npc {

struct RerouteSeen {
    float stood = 0.0f;          // seconds since it last made two metres
    float slow = 0.0f;           // seconds it has crawled (under 3 m/s on a road where it should drive)
    int   queue = 0;             // vehicles before it in the queue (the ones it follows, standing or crawling)
    float patience = 1.0f;       // its driver's (jam_ladder.h jam_patience: 0.6 .. 1.6)
    int   tries = 0;             // routes it already took out of a queue on this trip
    float detour_s = -1.0f;      // seconds more by the other route than by its own (< 0: there is none)
    float per_car = 8.0f;        // seconds a vehicle of the queue takes to get through, as far as known
    bool  head_moves = true;     // the head of the queue made two metres lately
};

constexpr float kRerouteStood = 25.0f;     // stood this long (x patience): look for another route
constexpr float kRerouteCrawl = 40.0f;     // ... or crawled this long (x patience) behind kRerouteQueue cars or more
constexpr int   kRerouteQueue = 6;
constexpr float kRerouteMax = 480.0f;      // a detour of more than eight minutes is never taken
constexpr int   kRerouteTries = 3;         // at most three new routes on one trip (no going round in circles)

// Is it time to look for another route?
inline bool reroute_look(const RerouteSeen& s) {
    if (s.tries >= kRerouteTries) return false;
    const float p = std::clamp(s.patience, 0.3f, 3.0f);
    return s.stood >= kRerouteStood * p || (s.queue >= kRerouteQueue && s.slow >= kRerouteCrawl * p);
}

// What waiting on is expected to cost: the queue at its pace, and - when its head has not moved - at least as long
// again as it has stood already, and a minute.
inline float reroute_wait(const RerouteSeen& s) {
    const float q = float(std::max(s.queue, 0)) * std::max(s.per_car, 1.0f);
    return s.head_moves ? q : std::max(q, s.stood + 60.0f);
}

// Take the other route?
inline bool reroute_take(const RerouteSeen& s) {
    return s.detour_s >= 0.0f && s.detour_s <= kRerouteMax && s.detour_s < reroute_wait(s);
}

}  // namespace vibe::npc
