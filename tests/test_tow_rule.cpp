// THE TOW RULES (npc/tow_rule.h, 2026-12-09): which stuck NPC car is towed (the head of what stands, never the
// police), when a player's car left in a lane is towed (2 minutes with every player 150 m away), and a bay in the
// tow yard (the players' cars always find one; NPC cars leave two free).
#include <catch2/catch_test_macros.hpp>

#include "npc/tow_rule.h"

using namespace vibe;

TEST_CASE("tow: a stuck NPC car is towed only as the head of what stands, after four minutes", "[tow]") {
    npc::TowSeen s;
    s.stood = npc::kTowStuck - 1.0f;
    REQUIRE_FALSE(npc::tow_stuck(s));                 // not yet
    s.stood = npc::kTowStuck;
    REQUIRE(npc::tow_stuck(s));                       // the head, stuck four minutes
    { npc::TowSeen t = s; t.behind_queue = true; REQUIRE_FALSE(npc::tow_stuck(t)); }      // in the queue: the head goes first
    { npc::TowSeen t = s; t.behind_wreck = true; REQUIRE_FALSE(npc::tow_stuck(t)); }      // behind a wreck: that is towed
    { npc::TowSeen t = s; t.by_rule = true; REQUIRE_FALSE(npc::tow_stuck(t)); }           // a red light, a boom, giving way
    { npc::TowSeen t = s; t.in_lane = false; REQUIRE_FALSE(npc::tow_stuck(t)); }          // in a bay, an aisle
    { npc::TowSeen t = s; t.exempt = true; REQUIRE_FALSE(npc::tow_stuck(t)); }            // the police, a bus
}

TEST_CASE("tow: a player's car left in a lane - two minutes with everybody 150 m away", "[tow]") {
    float t = 0.0f;
    const float dt = 0.5f;
    // everybody far, in a lane, standing, empty: due after two minutes
    for (float s = 0.0f; s < npc::kTowLeft - 1.0f; s += dt) t = npc::tow_left_clock(t, dt, true, false, 0.0f, 400.0f);
    REQUIRE_FALSE(npc::tow_left_due(t));
    for (int i = 0; i < 4; ++i) t = npc::tow_left_clock(t, dt, true, false, 0.0f, 400.0f);
    REQUIRE(npc::tow_left_due(t));
    // a player comes within 150 m: the clock starts again
    REQUIRE(npc::tow_left_clock(t, dt, true, false, 0.0f, 120.0f) == 0.0f);
    REQUIRE(npc::tow_left_clock(t, dt, true, true, 0.0f, 400.0f) == 0.0f);      // somebody in it
    REQUIRE(npc::tow_left_clock(t, dt, false, false, 0.0f, 400.0f) == 0.0f);    // off the road: never
    REQUIRE(npc::tow_left_clock(t, dt, true, false, 3.0f, 400.0f) == 0.0f);     // it rolls
}

TEST_CASE("tow: the yard - players' cars always find a bay, NPC cars leave two free", "[tow]") {
    std::vector<bool> taken(6, false);
    REQUIRE(npc::tow_yard_bay(taken, false) == 0);
    taken[0] = taken[1] = taken[2] = true;
    REQUIRE(npc::tow_yard_bay(taken, false) == 3);     // three free: one more NPC car
    taken[3] = true;
    REQUIRE(npc::tow_yard_bay(taken, false) == -1);    // two free: kept for the players
    REQUIRE(npc::tow_yard_bay(taken, true) == 4);
    taken[4] = taken[5] = true;
    REQUIRE(npc::tow_yard_bay(taken, true) == -1);     // full: it stands at the gate
    taken[1] = false;                                  // a player fetched his car
    REQUIRE(npc::tow_yard_bay(taken, true) == 1);
}
