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

TEST_CASE("tow: a place of the yard is free only when its outline touches nothing - no car is stood into another", "[tow]") {
    // the yard's bays are 3.2 m apart, a car in each faces -z (yaw pi)
    const glm::vec3 bay(0.0f, 0.0f, 7.0f);
    const float yaw = 3.14159f;
    std::vector<npc::VBox> there;
    REQUIRE(npc::tow_spot_free(bay, yaw, there));
    there.push_back(npc::vs_box(1u, glm::vec3(3.2f, 0.0f, 7.0f), yaw, 2.3f, 0.95f));       // a car in the next bay
    there.push_back(npc::vs_box(1u, glm::vec3(-3.2f, 0.0f, 7.0f), yaw, 2.3f, 0.95f));      // ... and the other one
    REQUIRE(npc::tow_spot_free(bay, yaw, there));
    // a car left across the aisle, its middle 3.5 m from the bay's (the old rule: 2 m between middles - "free")
    { auto t = there; t.push_back(npc::vs_box(1u, glm::vec3(0.5f, 0.0f, 3.5f), 1.5708f, 2.3f, 0.95f)); REQUIRE_FALSE(npc::tow_spot_free(bay, yaw, t)); }
    // somebody standing in the bay
    { auto t = there; t.push_back(npc::vs_box(2u, glm::vec3(0.4f, 0.0f, 8.5f), 0.0f, 0.35f, 0.35f)); REQUIRE_FALSE(npc::tow_spot_free(bay, yaw, t)); }
    // ... and beside the fence behind it, well clear
    { auto t = there; t.push_back(npc::vs_box(2u, glm::vec3(0.0f, 0.0f, 11.5f), 0.0f, 0.35f, 0.35f)); REQUIRE(npc::tow_spot_free(bay, yaw, t)); }
    // the gate's one place: the second car there finds it taken
    const glm::vec3 gate(0.0f, 0.0f, -6.0f);
    REQUIRE(npc::tow_spot_free(gate, yaw, there));
    there.push_back(npc::vs_box(1u, gate, yaw, 2.3f, 0.95f));
    REQUIRE_FALSE(npc::tow_spot_free(gate, yaw, there));
}

TEST_CASE("tow: a reported wreck near a player waits for the truck; far from everybody it goes - into a bay of the yard", "[tow]") {
    // a player within 400 m: not taken off the road by other means, however long ago it was reported ...
    REQUIRE_FALSE(npc::tow_may_clear(61.0f, 60.0f, true));
    REQUIRE_FALSE(npc::tow_may_clear(600.0f, 60.0f, true));
    // ... until no truck came for a quarter of an hour (nothing stands for ever)
    REQUIRE(npc::tow_may_clear(npc::kTowWaitMax + 1.0f, 60.0f, true));
    // far from every player: as before, after its minute - not earlier
    REQUIRE_FALSE(npc::tow_may_clear(59.0f, 60.0f, false));
    REQUIRE(npc::tow_may_clear(61.0f, 60.0f, false));
    // ... and then it stands in a bay of the yard: the first free one, two kept for the players; a full yard - scrap
    std::vector<bool> taken(8, false);
    taken[0] = true;
    REQUIRE(npc::tow_yard_bay(taken, false) == 1);
    REQUIRE(npc::tow_yard_bays(taken) == std::vector<int>{ 1, 2, 3, 4, 5 });      // (five more NPC cars; 6 and 7 stay free)
    for (int b = 1; b <= 5; ++b) taken[size_t(b)] = true;
    REQUIRE(npc::tow_yard_bay(taken, false) == -1);
    REQUIRE(npc::tow_yard_bays(taken).empty());
    // ... put there only while nobody is near the yard to see it appear
    REQUIRE_FALSE(npc::tow_yard_unseen(60.0f));
    REQUIRE(npc::tow_yard_unseen(300.0f));
}
