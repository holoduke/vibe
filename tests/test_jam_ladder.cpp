// THE JAM LADDER (npc/jam_ladder.h, 2026-12-05): patience per driver, the rungs a driver in a queue takes by how long
// he has stood and what the road lets him do, the turn tokens (one turns at a time), and the rule that a closed lane is
// reopened only by somebody who got round the same thing in its own direction (npc/manoeuvre.h rounds_since).
#include <catch2/catch_test_macros.hpp>

#include "npc/jam_ladder.h"
#include "npc/manoeuvre.h"
#include "npc/vehicle_space.h"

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

// (2026-12-05, follow-up) THE CAR WITH ITS NOSE IN THE CRATER'S EDGE: the bomb fell beside it, so where it stands the
// hole's no-go reaches deep under its bonnet. The search allowed a move from a pose that touches only when the pose was
// at most 0.35 m in - from deeper, not one move was taken and every search ended at its first node; after six such
// searches the car was left in the lane as a wreck. Now a move that gives it more room is a move however deep it
// starts (never one that takes room away): it backs out of the edge and goes where it was asked.
TEST_CASE("jam ladder: a car with its nose deep in a crater's edge backs out - the search takes its first move", "[jam][plan]") {
    npc::CarGeom car;
    npc::PlanGrid G; G.reset(glm::vec2(1.9f, 0.0f), 24.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : std::abs(p.x) < 5.5f ? npc::kSurfVerge : npc::kSurfGrass; });
    const glm::vec2 hole(1.9f, -7.0f);
    G.block_disc(hole, 6.0f);                                   // (its edge 1 m under the car's front: the nose is 2.3 m from its middle)
    G.free_box(glm::vec2(1.9f, 0.0f), 0.0f, car.hl + 0.2f, car.hw + 0.1f);      // (as every system paints: its own outline free)
    G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f };
    rq.goal = { glm::vec2(1.9f, 10.0f), 0.0f }; rq.end_any_gear = true; rq.max_nodes = 16000;      // (straight back 10 m, as the ladder's back-up)
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("ok " << P.ok << ", " << P.expanded << " nodes, backed " << P.backed << " m, length " << P.length);
    REQUIRE(P.ok);
    REQUIRE(P.expanded > 1);
    REQUIRE(P.pts.front().rev);                                  // (the first move is backward: out of the edge)
    REQUIRE(P.backed > 5.0f);
    // every pose of the plan: never deeper in the hole than where it began (the nose's distance from the hole grows)
    const float nose0 = glm::distance(glm::vec2(1.9f, -car.hl), hole);
    for (const npc::PlanPt& p : P.pts) {
        const glm::vec2 fw(std::sin(p.yaw), -std::cos(p.yaw));
        REQUIRE(glm::distance(p.mid + fw * car.hl, hole) >= nose0 - 0.05f);
    }
    // and a car boxed in for real (a wall of no-go round the whole of it): still no way - said, not driven through
    npc::PlanGrid B; B.reset(glm::vec2(1.9f, 0.0f), 24.0f);
    B.fill([](glm::vec2 p) { return std::abs(p.x - 1.9f) < 1.4f && std::abs(p.y) < 3.0f ? npc::kSurfRoad : npc::kSurfNoGo; });
    B.finish();
    rq.max_nodes = 6000;
    REQUIRE_FALSE(npc::plan_now(B, rq).ok);
}

// (2026-12-05, follow-up) ... and the car INSIDE the hole's box (the traffic's crater at the forest road: its middle 6 m from
// the hole's, the box 7.9 m each way). free_box hollows a pocket round it, so by the clearance every move looked worse - the
// search took none (1 node, 21 times in one test). By the depth (PlanGrid::depth) a move out of the box is a move.
TEST_CASE("jam ladder: a car whose whole outline stands in a crater's box backs out of it by the depth", "[jam][plan]") {
    npc::CarGeom car;
    npc::PlanGrid G; G.reset(glm::vec2(1.9f, 4.0f), 26.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : std::abs(p.x) < 5.5f ? npc::kSurfVerge : npc::kSurfGrass; });
    G.block_box(glm::vec2(1.9f, -6.0f), 0.0f, 7.9f, 7.9f);
    G.free_box(glm::vec2(1.9f, 0.0f), 0.0f, car.hl + 0.2f, car.hw + 0.1f);
    G.finish();
    REQUIRE(G.depth(glm::vec2(1.9f, 0.0f)) < -1.0f);             // (deep in: the pocket does not count)
    REQUIRE(G.depth(glm::vec2(1.9f, 8.0f)) > 1.0f);              // (out behind it: free)
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f };
    rq.goal = { glm::vec2(1.9f, 14.0f), 0.0f }; rq.end_any_gear = true; rq.max_nodes = 16000;
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("ok " << P.ok << ", " << P.expanded << " nodes, backed " << P.backed << " m");
    REQUIRE(P.ok);
    REQUIRE(P.pts.front().rev);
    // never deeper than it began: every pose's least depth at least the start's
    float d0 = 1e9f;
    for (size_t i = 0; i < P.pts.size(); ++i) {
        const npc::PlanPt& p = P.pts[i];
        const glm::vec2 fw(std::sin(p.yaw), -std::cos(p.yaw));
        float dmin = 1e9f;
        for (float o : { -car.hl * 0.7f, 0.0f, car.hl * 0.7f }) dmin = std::min(dmin, G.depth(p.mid + fw * o));
        if (i == 0) d0 = dmin;
        REQUIRE(dmin >= d0 - 0.3f);
    }
}

// (2026-12-05, follow-up) TWO CARS CORNER TO CORNER (the forest jam: commuters 33 and 9). free_box hollowed the
// moving car's outline and a margin round it - and with it the other car's corner, so the search planned straight
// on past it and the guard (which knows the corner) refused the first move, 96 plans in a row. The other's cells are
// no longer hollowed: the car starts "in no-go" and every move must leave it less deep - what the guard lets through.
TEST_CASE("jam ladder: a car touching another's corner is planned out of it the way the guard lets it go", "[jam][plan]") {
    npc::CarGeom car;
    const uint32_t me = npc::vs_key(npc::VSys::Commute, 1), other = npc::vs_key(npc::VSys::Commute, 2);
    npc::VehicleSpace S;
    S.put(npc::vs_box(other, glm::vec3(0.05f, 0.0f, -4.4f), 0.0f, car.hl, car.hw));       // (its rear corner at our front left one)
    S.put(npc::vs_box(me, glm::vec3(1.9f, 0.0f, 0.0f), 0.0f, car.hl, car.hw));
    const float g0 = npc::vs_gap(*S.get(me), *S.get(other));
    REQUIRE(g0 < 0.0f); REQUIRE(g0 > -0.1f);                      // (just in: touching)
    npc::PlanGrid G; G.reset(glm::vec2(1.9f, -6.0f), 24.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : std::abs(p.x) < 5.5f ? npc::kSurfVerge : npc::kSurfGrass; });
    G.block_space(S, me, 0.0f);
    G.free_box(glm::vec2(1.9f, 0.0f), 0.0f, car.hl + 0.2f, car.hw + 0.1f);
    G.finish();
    REQUIRE(G.surface(glm::vec2(0.9f, -2.2f)) == npc::kSurfNoGo);  // (the other's corner is still on the square)
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f };
    rq.goal = { glm::vec2(1.9f, -14.0f), 0.0f }; rq.end_any_gear = true; rq.max_nodes = 16000;
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("ok " << P.ok << ", " << P.expanded << " nodes, length " << P.length);
    REQUIRE(P.ok);
    // driven pose by pose through the guard: never refused
    for (const npc::PlanPt& p : P.pts) {
        const npc::VBox b = npc::vs_box(me, glm::vec3(p.mid.x, 0.0f, p.mid.y), p.yaw, car.hl, car.hw);
        INFO("at (" << p.mid.x << ", " << p.mid.y << ") gap " << npc::vs_gap(b, *S.get(other)));
        REQUIRE(S.may_move(b));
        S.put(b);
    }
}
