// THE JAM LADDER (npc/jam_ladder.h, 2026-12-05): patience per driver, the rungs a driver in a queue takes by how long
// he has stood and what the road lets him do, the turn tokens (one turns at a time), and the rule that a closed lane is
// reopened only by somebody who got round the same thing in its own direction (npc/manoeuvre.h rounds_since).
#include <catch2/catch_test_macros.hpp>

#include "npc/jam_ladder.h"
#include "npc/manoeuvre.h"

#include <set>

using namespace vibe;
using npc::JamRung;
using npc::JamSeen;

TEST_CASE("jam ladder: every driver his own patience, the same every run, within 0.6 - 1.6", "[jam]") {
    float lo = 9.0f, hi = 0.0f;
    std::set<int> buckets;
    for (uint32_t id = 0; id < 2000; ++id) {
        const float p = npc::jam_patience(id);
        REQUIRE(p >= 0.6f); REQUIRE(p <= 1.6f);
        REQUIRE(p == npc::jam_patience(id));
        lo = std::min(lo, p); hi = std::max(hi, p);
        buckets.insert(int((p - 0.6f) * 10.0f));
    }
    REQUIRE(lo < 0.65f); REQUIRE(hi > 1.55f);         // (the whole range is used)
    REQUIRE(buckets.size() >= 10);                     // (and spread over it)
}

TEST_CASE("jam ladder: nothing before its time; round what stands for good when a way is there", "[jam]") {
    JamSeen s; s.patience = 1.0f; s.forgood = true; s.can_round = true; s.can_turn = true; s.can_park = true;
    s.stood = 1.0f; REQUIRE(npc::jam_choose(s) == JamRung::Wait);
    s.stood = 4.0f; REQUIRE(npc::jam_choose(s) == JamRung::Round);
    s.can_round = false;                               // (no way round: a turn - but only after the turn's wait)
    REQUIRE(npc::jam_choose(s) == JamRung::Wait);
    s.stood = 31.0f; REQUIRE(npc::jam_choose(s) == JamRung::Turn);
}

TEST_CASE("jam ladder: no turn where it stands - the last backs up to where one fits, the others park off the lane in the end", "[jam]") {
    JamSeen s; s.patience = 1.0f; s.forgood = true; s.can_turn = false;
    s.stood = 50.0f; s.can_back = true;
    REQUIRE(npc::jam_choose(s) == JamRung::Back);
    s.can_back = false; s.can_park = true;
    REQUIRE(npc::jam_choose(s) == JamRung::Wait);      // (parking is the LAST rung)
    s.stood = 151.0f; REQUIRE(npc::jam_choose(s) == JamRung::Park);
    s.can_park = false;                                // (no free place off the lane: never in the lane - it waits)
    REQUIRE(npc::jam_choose(s) == JamRung::Wait);
}

TEST_CASE("jam ladder: patience scales every wait; a queue of unknown cause waits four times as long before a turn", "[jam]") {
    JamSeen s; s.forgood = true; s.can_turn = true; s.stood = 25.0f;
    s.patience = 0.6f; REQUIRE(npc::jam_choose(s) == JamRung::Turn);      // (18 s: in a hurry)
    s.patience = 1.6f; REQUIRE(npc::jam_choose(s) == JamRung::Wait);      // (48 s: calm)
    s.patience = 1.0f; s.forgood = false; s.stood = 100.0f;
    REQUIRE(npc::jam_choose(s) == JamRung::Wait);                         // (a queue that may move: 120 s)
    s.stood = 121.0f; REQUIRE(npc::jam_choose(s) == JamRung::Turn);
    // the bound: whatever the patience, a driver with a rung open has taken one by park x 1.6 = 240 s
    for (uint32_t id = 0; id < 500; ++id) {
        JamSeen t; t.patience = npc::jam_patience(id); t.forgood = true; t.can_park = true; t.stood = 241.0f;
        REQUIRE(npc::jam_choose(t) != JamRung::Wait);
    }
}

TEST_CASE("jam ladder: a car that cannot move at all is left - only after failed searches and past park x 1.25 (at most 300 s)", "[jam]") {
    REQUIRE_FALSE(npc::jam_leave(400.0f, 1.0f, 2));      // (searches not yet failed enough: it keeps looking)
    REQUIRE_FALSE(npc::jam_leave(180.0f, 1.0f, 5));      // (not yet past 187.5 s)
    REQUIRE(npc::jam_leave(188.0f, 1.0f, 3));
    REQUIRE_FALSE(npc::jam_leave(200.0f, 1.0f, 5, 6));   // (the commuters ask six)
    for (uint32_t id = 0; id < 500; ++id) REQUIRE(npc::jam_leave(300.0f, npc::jam_patience(id), 6, 6));      // (the bound)
}

TEST_CASE("jam ladder: turn tokens - one at a time within 30 m, either direction; held while turning, free when let go", "[jam]") {
    npc::JamTokens T;
    REQUIRE(T.ask(1, glm::vec2(0.0f), 0));
    REQUIRE_FALSE(T.ask(2, glm::vec2(10.0f, 0.0f), 1));     // (the next car of the queue gives way)
    REQUIRE_FALSE(T.ask(3, glm::vec2(-8.0f, 3.0f), 1));     // (and the head of the other direction's queue too)
    REQUIRE(T.ask(4, glm::vec2(200.0f, 0.0f), 1));          // (far off: its own stretch)
    for (int t = 2; t < 100; ++t) { T.hold(1, t); T.hold(4, t); }
    REQUIRE_FALSE(T.ask(2, glm::vec2(10.0f, 0.0f), 100));   // (held all the while it turns)
    T.drop(1);
    REQUIRE(T.ask(2, glm::vec2(10.0f, 0.0f), 101));         // (turned: the next one)
    REQUIRE(T.ask(2, glm::vec2(11.0f, 0.0f), 102));         // (asking again is holding)
    // a turn given up without a word: the token is free after its lease
    REQUIRE_FALSE(T.ask(3, glm::vec2(-8.0f, 3.0f), 110));
    REQUIRE(T.ask(3, glm::vec2(-8.0f, 3.0f), 102 + T.lease + 1));
}

TEST_CASE("jam ladder: a closed lane is reopened only by a round of the same thing in the same direction", "[jam]") {
    using R = npc::Manoeuvre::Round;
    std::vector<R> rs;
    const glm::vec2 hole(100.0f, 50.0f), north(0.0f, -1.0f), south(0.0f, 1.0f);
    REQUIRE(npc::Manoeuvre::rounds_since(rs, 10, hole, 15.0f, north) > 100000);
    rs.push_back({ hole + glm::vec2(40.0f, 0.0f), 5, north });      // (somebody went round something else, 40 m off)
    REQUIRE(npc::Manoeuvre::rounds_since(rs, 10, hole, 15.0f, north) > 100000);
    rs.push_back({ hole + glm::vec2(2.0f, 1.0f), 6, south });       // (round the same hole, in the other lane)
    REQUIRE(npc::Manoeuvre::rounds_since(rs, 10, hole, 15.0f, north) > 100000);
    REQUIRE(npc::Manoeuvre::rounds_since(rs, 10, hole, 15.0f, south) == 4);
    rs.push_back({ hole, 8, glm::vec2(0.0f) });                      // (a round of unknown direction counts for both)
    REQUIRE(npc::Manoeuvre::rounds_since(rs, 10, hole, 15.0f, north) == 2);
    // and the old call - no direction - still finds any
    npc::Manoeuvre m;
    m.note_round(hole, north);
    REQUIRE(m.since_round(hole, 15.0f) == 0);
    REQUIRE(m.since_round(hole, 15.0f, south) > 100000);
}
