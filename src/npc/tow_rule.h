#pragma once
// THE TOW RULES (2026-12-09, the owner: "cars that stand in the middle of the highway for a long time get towed away
// ... also tow NPC cars that block the road with people inside and are stuck ... the player's own car is towed only if
// the player isn't near it"). The recovery trucks (npc/works.h Tow) take what is REPORTED as a wreck; these rules say
// what else is one. Towed cars are parked in the tow yard (the place package `tow_yard`, vk_engine/places/tow_yard.cpp)
// and stay there. Pure numbers: tests/test_tow_rule.cpp "[tow]".
#include <cmath>
#include <vector>

#include "npc/vehicle_space.h"

namespace vibe::npc {

// ---- an NPC car that is stuck in a lane with its people in it
// It has stood kTowStuck seconds in a lane where it should drive, not by the rules (a red light, a boom, giving way,
// somebody on foot), and it is the HEAD of what stands there: not behind a queue that stands (the head goes first;
// then the next moves up) and not behind a wreck (that one is towed). Its people get out and walk; the car is a wreck
// for the recovery truck. The police are never towed (they have their own way back: npc_traffic.cpp route_back), nor
// a bus.
constexpr float kTowStuck = 240.0f;
struct TowSeen {
    float stood = 0.0f;            // seconds since it last made two metres
    bool  in_lane = true;          // on a road where it should drive (not in a bay, a car park's aisle at walking pace)
    bool  by_rule = false;         // waiting by the rules
    bool  behind_queue = false;    // something that stands in the queue is close ahead of it (it is not the head)
    bool  behind_wreck = false;    // a wreck is close ahead (that one is towed first)
    bool  exempt = false;          // the police, a bus, an ambulance: never towed by this rule
};
inline bool tow_stuck(const TowSeen& s) {
    return s.in_lane && !s.by_rule && !s.behind_queue && !s.behind_wreck && !s.exempt && s.stood >= kTowStuck;
}

// ---- a player's car left in a lane
// Nobody in it, standing, in a lane, every player more than kTowAway metres from it: the clock runs; anybody near, or
// in it, or it moves - the clock is back at 0. Due after kTowLeft seconds.
constexpr float kTowLeft = 120.0f, kTowAway = 150.0f;
inline float tow_left_clock(float t, float dt, bool in_lane, bool occupied, float speed, float nearest_player) {
    return (in_lane && !occupied && std::abs(speed) < 0.5f && nearest_player > kTowAway) ? t + dt : 0.0f;
}
inline bool tow_left_due(float t) { return t >= kTowLeft; }

// ---- a bay in the tow yard
// `taken`: which of the yard's bays has a car standing in it. A player's car takes the first free bay (-1: the yard
// is full - it stands at the yard's gate); an NPC car only while kYardKeepFree bays stay free after it (the players'
// cars always find room; an NPC car that finds none goes for scrap - it leaves the world, as before).
constexpr int kYardKeepFree = 2;
inline int tow_yard_bay(const std::vector<bool>& taken, bool players_car) {
    int free = 0, first = -1;
    for (size_t i = 0; i < taken.size(); ++i) if (!taken[i]) { if (first < 0) first = int(i); ++free; }
    if (first < 0) return -1;
    if (!players_car && free <= kYardKeepFree) return -1;
    return first;
}
// Every bay NPC wrecks may take now, one after another (each leaves kYardKeepFree free after it).
inline std::vector<int> tow_yard_bays(std::vector<bool> taken) {
    std::vector<int> out;
    for (int b; (b = tow_yard_bay(taken, false)) >= 0;) { out.push_back(b); taken[size_t(b)] = true; }
    return out;
}

// ---- a wreck on the road that the recovery trucks know of: may it go "by other means"?
// (2026-12-10, the owner: "towing must be seen to work" - a wreck nobody looked at was taken off the road a minute
//  after it was reported, before the truck reached it: the yard never got a car.) With a player within kTowNear of it
// it WAITS for the truck - the others pass it (commute.cpp PASSING WHAT STANDS FOR GOOD) - until the winch has it;
// only after kTowWaitMax (no truck could come: nothing stands for ever) it goes as before. Far from every player it
// goes after `after` seconds as before - and then stands in a bay of the yard, if one is free (tow_yard_bay), once
// nobody is within kTowYardUnseen of the yard to see it put there.
constexpr float kTowNear = 400.0f, kTowWaitMax = 900.0f, kTowYardUnseen = 120.0f;
inline bool tow_may_clear(float stood, float after, bool player_near) { return stood > after && (!player_near || stood > kTowWaitMax); }
inline bool tow_yard_unseen(float nearest_player_to_yard) { return nearest_player_to_yard > kTowYardUnseen; }

// ---- is a place of the yard free? (the 2026-12-10 review: NO GHOSTING - a car is never stood into anything)
// The place's outline - a car's, with room to spare - against the outlines of what is there (every players' car as
// it stands, everybody on foot: VBox as the one space's). A car in the next bay, 3.2 m beside, does not take this one;
// a car left across the aisle with its tail in the bay does.
constexpr float kTowSpotHl = 2.6f, kTowSpotHw = 1.1f, kTowSpotMargin = 0.3f;
inline bool tow_spot_free(glm::vec3 at, float yaw, const std::vector<VBox>& there) {
    const VBox s = vs_box(0xFFFFFFFFu, at, yaw, kTowSpotHl, kTowSpotHw);
    for (const VBox& o : there) if (vs_overlap(s, o, kTowSpotMargin)) return false;
    return true;
}

}  // namespace vibe::npc
