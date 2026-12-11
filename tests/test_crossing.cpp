// Pedestrian crossings (src/npc/crossing.h): the yield decision, the gap acceptance, the fairness, the signal phases,
// and the controller on a small road. Also the marks of a place's sidecar (engine/place_marks.h).
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

#include "engine/place_marks.h"
#include "npc/crossing.h"
#include "npc/traffic_centre.h"
#include "npc/vehicle_space.h"

using namespace vibe;
using npc::Crossings;
using npc::CxFair;
using npc::TcApproach;
using npc::TcJunction;
using npc::TrafficCentre;
using npc::VehicleSpace;
using npc::VSys;

namespace {
// A zebra at the origin over a road that runs along z: one walks along +x (yaw pi / 2), 7 m over the road, 3 m wide.
// Its road axis is (walk.y, -walk.x) = (0, -1): approach 0 drives toward -z (it comes from +z), approach 1 toward +z.
npc::CrossingDef zebra(float across = 7.0f) {
    npc::CrossingDef d; d.name = "test"; d.c = glm::vec3(0.0f); d.walk = glm::vec2(1.0f, 0.0f); d.across = across; d.width = 3.0f;
    return d;
}
// a car that drives toward +z (yaw pi) / toward -z (yaw 0), its middle at z
npc::VBox car_up(uint32_t i, float z, float v, uint8_t flags = 0, float x = 0.0f) { return npc::vs_box(npc::vs_key(VSys::Commute, i), glm::vec3(x, 0.0f, z), 3.14159265f, 2.35f, 1.0f, v, flags); }
npc::VBox car_down(uint32_t i, float z, float v, float x = 0.0f) { return npc::vs_box(npc::vs_key(VSys::Commute, i), glm::vec3(x, 0.0f, z), 0.0f, 2.35f, 1.0f, v); }
npc::VBox person(uint32_t i, float x, float z) { return npc::vs_box(npc::vs_key(VSys::People, i), glm::vec3(x, 0.0f, z), 0.0f, 0.22f, 0.22f, 0.0f, npc::kVsPerson); }
const glm::vec3 kKerb(-3.6f, 0.0f, 0.0f), kOff(-3.2f, 0.0f, 0.0f);      // at the kerb, and the first step on to the road
}  // namespace

TEST_CASE("the yield decision: a car stops for a walker only when it still can", "[crossing]") {
    // 14 m/s: 0.7 s to react, 14 x 14 / 6.4 = 30.6 m of braking, 2 m to spare = 42.4 m
    REQUIRE(npc::cx_stop_dist(14.0f) > 42.0f);
    REQUIRE(npc::cx_stop_dist(14.0f) < 43.0f);
    REQUIRE(npc::cx_can_stop(50.0f, 14.0f));
    REQUIRE_FALSE(npc::cx_can_stop(30.0f, 14.0f));
    REQUIRE(npc::cx_can_stop(1.0f, 0.3f));                 // (it stands before the line)
    REQUIRE_FALSE(npc::cx_can_stop(-1.0f, 3.0f));          // (over the line)
    REQUIRE(npc::cx_yield(50.0f, 14.0f, true, false));
    REQUIRE_FALSE(npc::cx_yield(50.0f, 14.0f, false, false));      // nobody there: nobody is held
    REQUIRE_FALSE(npc::cx_yield(30.0f, 14.0f, true, false));       // too near to stop: it is let through
    REQUIRE_FALSE(npc::cx_yield(50.0f, 14.0f, true, true));        // a siren: nobody is held
    REQUIRE_FALSE(npc::cx_yield(50.0f, 14.0f, true, false, true)); // the cars' turn
}

TEST_CASE("gap acceptance: nobody steps out before a car that is not held unless it is far enough off", "[crossing]") {
    const float cross = npc::cx_cross_time(7.0f);          // 7 m at 1.7 m/s: 4.1 s
    REQUIRE(cross > 4.0f);
    REQUIRE(cross < 4.3f);
    REQUIRE_FALSE(npc::cx_gap_ok(30.0f, 14.0f, cross));    // 2.1 s away
    REQUIRE_FALSE(npc::cx_gap_ok(80.0f, 14.0f, cross));    // 5.7 s: not the 6.1 he needs
    REQUIRE(npc::cx_gap_ok(100.0f, 14.0f, cross));         // 7.1 s
    REQUIRE(npc::cx_gap_ok(-3.0f, 14.0f, cross));          // past the line
    REQUIRE(npc::cx_gap_ok(6.0f, 0.0f, cross));            // stands back from it
    // (a car that cannot stop and is too near: neither held nor safe - the walker waits for it)
    REQUIRE_FALSE(npc::cx_yield(30.0f, 14.0f, true, false));
    REQUIRE_FALSE(npc::cx_gap_ok(30.0f, 14.0f, cross));
}

TEST_CASE("fairness: a platoon crosses, then the cars have their run, and nobody waits past the limit", "[crossing]") {
    CxFair F;
    CxFair::In in; in.waiting = true; in.safe = true;
    F.step(0.1f, in);
    REQUIRE(F.mode == 1);                                  // the walkers have it at once: nobody has crossed yet
    REQUIRE(F.open(in));
    // walkers keep coming and a car waits: after kCxWalkMax nobody new steps off
    in.on = true; in.cars_wait = true;
    for (float t = 0.0f; t < npc::kCxWalkMax + 0.5f; t += 0.1f) F.step(0.1f, in);
    REQUIRE(F.mode == 1);
    REQUIRE_FALSE(F.open(in));
    // the road empties: the cars' turn - though somebody waits at the kerb and the road is safe
    in.on = false;
    F.step(0.1f, in);
    REQUIRE(F.mode == 0);
    REQUIRE(F.cars_turn(in));
    for (float t = 0.0f; t < npc::kCxCarRun - 0.5f; t += 0.1f) F.step(0.1f, in);
    REQUIRE(F.mode == 0);
    // ... for kCxCarRun seconds; then the walkers again
    for (float t = 0.0f; t < 1.0f; t += 0.1f) F.step(0.1f, in);
    REQUIRE(F.mode == 1);
    // nobody waits for the cars: the walkers keep it without a limit
    CxFair G; CxFair::In q; q.waiting = true; q.safe = true; q.on = true;
    for (float t = 0.0f; t < 60.0f; t += 0.1f) G.step(0.1f, q);
    REQUIRE(G.open(q));
    // a walker who has waited kCxWaitMax gets the next gap whatever the cars' run
    CxFair H; H.ran_ = true; CxFair::In w; w.waiting = true; w.cars_wait = true; w.safe = false;
    for (float t = 0.0f; t < 3.0f; t += 0.1f) H.step(0.1f, w);
    REQUIRE(H.cars_turn(w));
    H.waited = npc::kCxWaitMax + 1.0f;
    REQUIRE_FALSE(H.cars_turn(w));
    // a siren: nobody steps off
    CxFair S; CxFair::In s; s.waiting = true; s.safe = true; s.siren = true;
    S.step(0.1f, s);
    REQUIRE(S.mode == 0);
}

TEST_CASE("the walkers' light is green with the main road's green only", "[crossing][traffic_centre]") {
    REQUIRE(npc::cx_walk_green(npc::kPhMain, 0));
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhMain, 1));      // its amber: nobody steps off any more
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhMain, 2));
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhTurn, 0));      // the protected turn drives over the zebra
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhSide, 0));
}

namespace {
// A junction as the shopping centre's: the main road along z through (0, 0) - the near way drives +z (stop line at
// z = -20), the far way -z (stop line at z = +20; its turn crosses the near way) - and a side road's way out along +x.
TrafficCentre mall_like() {
    TrafficCentre C;
    TcJunction J; J.name = "mall"; J.centre = glm::vec2(0.0f); J.box_r = 14.0f; J.n_phase = 3;
    TcApproach n; n.name = "near"; n.stop = glm::vec2(-1.9f, -20.0f); n.dir = glm::vec2(0.0f, 1.0f); n.phase = npc::kPhMain;
    TcApproach f; f.name = "far"; f.stop = glm::vec2(1.9f, 20.0f); f.dir = glm::vec2(0.0f, -1.0f); f.phase = npc::kPhMain; f.also = 1u << npc::kPhTurn; f.turn = npc::kPhTurn;
    TcApproach s; s.name = "out"; s.stop = glm::vec2(-22.0f, 0.0f); s.dir = glm::vec2(1.0f, 0.0f); s.phase = npc::kPhSide;
    J.app = { n, f, s };
    C.add(J);
    return C;
}
void run(TrafficCentre& C, const VehicleSpace& V, float seconds) { for (float t = 0.0f; t < seconds; t += 0.1f) C.tick(0.1f, V); }
}  // namespace

TEST_CASE("three phases: the main road rests on green both ways, the side road is called", "[crossing][traffic_centre]") {
    TrafficCentre C = mall_like();
    VehicleSpace V;
    run(C, V, 60.0f);
    REQUIRE(C.light(0, 0) == 0);
    REQUIRE(C.light(0, 1) == 0);
    REQUIRE(C.light(0, 2) == 2);
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-26.0f, 0.0f, 0.0f), 1.5707963f, 2.35f, 1.0f, 0.0f));      // waits on the way out
    run(C, V, 6.0f + 3.0f + 2.0f + 1.0f);
    REQUIRE(C.light(0, 2) == 0);
    REQUIRE(C.light(0, 0) == 2);
    REQUIRE(C.light(0, 1) == 2);
    V.drop(npc::vs_key(VSys::Commute, 1));
    run(C, V, 25.0f);
    REQUIRE(C.light(0, 0) == 0);
    REQUIRE(C.light(0, 1) == 0);
}

TEST_CASE("the protected turn: a lane that stands at green gets a phase of its own, the oncoming way red", "[crossing][traffic_centre]") {
    TrafficCentre C = mall_like();
    VehicleSpace V;
    // the far way's head stands before its line at green (he waits to turn across the near way's stream)
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(1.9f, 0.0f, 24.0f), 0.0f, 2.35f, 1.0f, 0.0f));
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 2), glm::vec3(-1.9f, 0.0f, -60.0f), 3.14159265f, 2.35f, 1.0f, 12.0f));     // the near way's stream
    run(C, V, 6.0f + 3.0f + 2.0f + 1.5f);
    REQUIRE(C.junctions()[0].phase == npc::kPhTurn);
    REQUIRE(C.light(0, 1) == 0);      // the far way goes on
    REQUIRE(C.light(0, 0) == 2);      // the near way waits
    REQUIRE(C.light(0, 2) == 2);
    // he has turned: back to the rest, both ways green
    V.drop(npc::vs_key(VSys::Commute, 1));
    run(C, V, 30.0f);
    REQUIRE(C.junctions()[0].phase == npc::kPhMain);
    REQUIRE(C.light(0, 0) == 0);
    REQUIRE(C.light(0, 1) == 0);
}

TEST_CASE("the all red waits for somebody on the zebra, and a walker waiting calls the main phase back", "[crossing][traffic_centre]") {
    TrafficCentre C = mall_like();
    VehicleSpace V;
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-26.0f, 0.0f, 0.0f), 1.5707963f, 2.35f, 1.0f, 0.0f));
    C.ped(0, 1, false);                                    // somebody is on the zebra
    run(C, V, 6.0f + 3.0f + 2.0f + 4.0f);
    REQUIRE(C.junctions()[0].stage == 2);                  // still all red
    C.ped(0, 0, false);
    run(C, V, 1.0f);
    REQUIRE(C.light(0, 2) == 0);
    // the side road stays busy; a walker waits: phase 0 is called and comes at the side's longest green at the latest
    C.ped(0, 0, true);
    bool walk = false;
    for (float t = 0.0f; t < 25.0f && !walk; t += 0.1f) { C.tick(0.1f, V); walk = npc::cx_walk_green(C.junctions()[0].phase, C.junctions()[0].stage); }
    REQUIRE(walk);
}

TEST_CASE("a zebra: a walker is let off the kerb when no car comes, and counted", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    X.tick(0.1f, V, nullptr);
    REQUIRE_FALSE(X.may_step(1, kKerb, kOff));             // (first he is seen waiting)
    X.tick(0.1f, V, nullptr);
    REQUIRE(X.may_step(1, kKerb, kOff));
    REQUIRE(X.stat(0).walked == 1);
    REQUIRE(X.may_step(1, kOff, glm::vec3(-2.0f, 0.0f, 0.0f)));      // in the road: he walks on
    REQUIRE(X.on_road(glm::vec3(0.0f)));
    REQUIRE_FALSE(X.on_road(glm::vec3(-4.5f, 0.0f, 0.0f)));
    REQUIRE(X.may_step(2, glm::vec3(-6.0f, 0.0f, 9.0f), glm::vec3(-5.5f, 0.0f, 9.0f)));      // beside the road, not at the zebra
}

TEST_CASE("a zebra: a car that can stop is held by a bar and the walker goes; one that cannot is let through first", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    // 60 m off at 10 m/s, coming toward +z: it can stop (0.7 x 10 + 100 / 6.4 + 2 = 24.6 m)
    V.put(car_up(1, -60.0f, 10.0f));
    X.tick(0.1f, V, nullptr);
    REQUIRE_FALSE(X.may_step(1, kKerb, kOff));
    X.tick(0.1f, V, nullptr);
    REQUIRE(X.bars()[1].down);                             // the bar of its approach (it drives along -road)
    REQUIRE_FALSE(X.bars()[0].down);
    REQUIRE(X.may_step(1, kKerb, kOff));
    // the bar lies before the zebra on the car's side, across the road
    REQUIRE(X.bars()[1].pos.z < -1.5f);
    REQUIRE(X.bars()[1].pos.z > -4.5f);
    // another crossing, a car 15 m off at 14 m/s: it cannot stop - no bar, and nobody steps off
    Crossings Y; Y.add(zebra());
    VehicleSpace W;
    W.put(car_up(1, -22.0f, 14.0f));
    for (int k = 0; k < 5; ++k) { Y.tick(0.1f, W, nullptr); REQUIRE_FALSE(Y.may_step(1, kKerb, kOff)); }
    REQUIRE_FALSE(Y.bars()[0].down);
    REQUIRE_FALSE(Y.bars()[1].down);
    // it has passed: he goes
    W.put(car_up(1, 30.0f, 14.0f));
    Y.tick(0.1f, W, nullptr); Y.may_step(1, kKerb, kOff); Y.tick(0.1f, W, nullptr);
    REQUIRE(Y.may_step(1, kKerb, kOff));
}

TEST_CASE("a zebra: the bar stays down while somebody is on it and lifts when he is over", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    V.put(car_up(1, -9.0f, 0.0f));                         // stands before the line
    V.put(person(7, 0.0f, 0.0f));                          // somebody in the road (the player, an NPC)
    for (int k = 0; k < 10; ++k) X.tick(0.1f, V, nullptr);
    REQUIRE(X.bars()[1].down);
    V.drop(npc::vs_key(VSys::People, 7));
    for (int k = 0; k < 3; ++k) X.tick(0.1f, V, nullptr);
    REQUIRE_FALSE(X.bars()[1].down);
}

TEST_CASE("a zebra: a player at the kerb is somebody waiting - the cars stop for him", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    V.put(car_down(1, 50.0f, 8.0f));
    V.put(npc::vs_box(npc::vs_key(VSys::Walker, 0), glm::vec3(4.0f, 0.0f, 0.3f), 0.0f, 0.35f, 0.35f, 0.0f, npc::kVsPerson));
    for (int k = 0; k < 3; ++k) X.tick(0.1f, V, nullptr);
    REQUIRE(X.bars()[0].down);
}

TEST_CASE("a zebra: a siren coming holds nobody, and nobody steps off", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    V.put(car_up(1, -80.0f, 20.0f, npc::kVsSiren));
    for (int k = 0; k < 5; ++k) { X.tick(0.1f, V, nullptr); REQUIRE_FALSE(X.may_step(1, kKerb, kOff)); }
    REQUIRE_FALSE(X.bars()[1].down);
}

TEST_CASE("a zebra: nobody is let on to it while the lane beyond is full - no car stops on a crossing", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    V.put(car_up(1, 6.0f, 0.0f));                          // stands just beyond the zebra (its tail 2.1 m past it)
    V.put(car_up(2, -30.0f, 6.0f));                        // comes up behind
    for (int k = 0; k < 3; ++k) X.tick(0.1f, V, nullptr);
    REQUIRE(X.bars()[1].down);
    V.put(car_up(1, 30.0f, 8.0f));                         // the queue moved on
    for (int k = 0; k < 3; ++k) X.tick(0.1f, V, nullptr);
    REQUIRE_FALSE(X.bars()[1].down);
}

TEST_CASE("a zebra: a vehicle stuck on it is reported, and the walkers are let go round it", "[crossing]") {
    Crossings X; X.add(zebra());
    VehicleSpace V;
    V.put(car_up(1, 0.0f, 0.0f));                          // stands on the zebra
    for (float t = 0.0f; t < 3.0f; t += 0.1f) { X.tick(0.1f, V, nullptr); REQUIRE_FALSE(X.may_step(1, kKerb, kOff)); }
    for (float t = 0.0f; t < npc::kCxStuck; t += 0.1f) { X.tick(0.1f, V, nullptr); X.may_step(1, kKerb, kOff); }
    REQUIRE(X.stat(0).stuck == 1);
    REQUIRE(X.take_log().find("stands on it") != std::string::npos);
    X.tick(0.1f, V, nullptr);
    REQUIRE(X.may_step(1, kKerb, kOff));
}

TEST_CASE("a zebra with lights: nobody steps off on red, and a car turning over it gives way to who is on it", "[crossing][traffic_centre]") {
    TrafficCentre C = mall_like();
    npc::CrossingDef d = zebra(11.0f); d.junction = 0;
    Crossings X; X.add(d);
    VehicleSpace V;
    const glm::vec3 kerb(-5.6f, 0.0f, 0.0f), off(-5.2f, 0.0f, 0.0f);
    C.set(0, npc::kPhSide, 0);
    for (int k = 0; k < 5; ++k) { X.tick(0.1f, V, &C); REQUIRE_FALSE(X.may_step(1, kerb, off)); }
    REQUIRE(C.junctions()[0].ped_wait);                    // the centre knows somebody waits
    C.set(0, npc::kPhMain, 0);
    X.tick(0.1f, V, &C); X.may_step(1, kerb, off); X.tick(0.1f, V, &C);
    REQUIRE(X.may_step(1, kerb, off));
    REQUIRE(X.walk(0));
    // somebody on it, a car turning in slowly: held
    V.put(person(7, 0.0f, 0.0f));
    V.put(car_up(1, -16.0f, 4.0f, 0, 2.7f));
    for (int k = 0; k < 3; ++k) X.tick(0.1f, V, &C);
    REQUIRE(X.bars()[1].down);
    REQUIRE(C.junctions()[0].walkers >= 1);                // ... and the centre's all red would wait for him
}

TEST_CASE("the marks of a sidecar are read, carried to the place's origin", "[crossing][package]") {
    const std::string text =
        "box 0 0 0 1 1 1\n"
        "mark crossing -52.86 0.06 -77.35 0.0000 6.70 2.56 park:ring\n"
        "mark stopline -78.34 -1.66 -128.93 -0.2861 5.10 main\n"
        "mark signal -74.75 -1.75 -129.68 2.8555 main:out\n"
        "mark crossing 10 0 0 1.5708 12 3 island refuge\n"
        "mark busstop -303.88 -15.30 -113.51 -1.7648 coast:with\n"
        "mark nonsense 1 2 3 4 x\n";
    const std::vector<place_marks::Mark> m = place_marks::parse(text, glm::vec3(1350.0f, 70.5f, 1685.0f));
    REQUIRE(m.size() == 5);
    const place_marks::Mark* c = place_marks::find(m, "crossing", "park:ring");
    REQUIRE(c);
    REQUIRE(std::abs(c->p.x - 1297.14f) < 0.01f);
    REQUIRE(std::abs(c->p.z - 1607.65f) < 0.01f);
    REQUIRE(std::abs(c->a - 6.7f) < 1e-4f);
    REQUIRE(std::abs(c->fwd().y + 1.0f) < 1e-4f);          // one walks north-south over it
    REQUIRE(place_marks::find(m, "crossing", "island")->refuge);
    REQUIRE(place_marks::find(m, "stopline", "main")->a == 5.1f);
    REQUIRE(place_marks::find(m, "signal", "main:out"));
    REQUIRE_FALSE(place_marks::find(m, "signal", "main:out", 1));
}

// ---- REFUGES (2026-12-10, `mark crossing .. refuge`): an island in the middle makes two halves. On the test zebra
// (one walks +x) half 0 is x < 0, where approach 1 drives (toward +z), half 1 is x > 0, approach 0's (toward -z).
namespace {
npc::CrossingDef refuge(float across = 12.0f) { npc::CrossingDef d = zebra(across); d.refuge = true; return d; }
const glm::vec3 kKerbR(-6.2f, 0.0f, 0.0f), kOffR(-5.8f, 0.0f, 0.0f);          // at the kerb of half 0, the first step on to it
const glm::vec3 kIsle(0.4f, 0.0f, 0.0f), kIsleOff(0.7f, 0.0f, 0.0f);         // on the island, the first step into half 1
}  // namespace

TEST_CASE("a refuge: who steps off asks for the near half only - a car in the far half does not keep him at the kerb", "[crossing]") {
    Crossings X; X.add(refuge());
    VehicleSpace V;
    V.put(car_down(1, 22.0f, 14.0f, 2.2f));                // the far half's traffic, 16 m off at 14 m/s: it cannot stop
    X.tick(0.1f, V, nullptr);
    REQUIRE_FALSE(X.may_step(1, kKerbR, kOffR));           // (first he is seen waiting)
    X.tick(0.1f, V, nullptr);
    REQUIRE(X.walk_half(0, 0));
    REQUIRE_FALSE(X.walk_half(0, 1));
    REQUIRE(X.may_step(1, kKerbR, kOffR));                 // the near half is clear: he goes
    REQUIRE(X.may_step(1, glm::vec3(-3.0f, 0.0f, 0.0f), glm::vec3(-0.5f, 0.0f, 0.0f)));      // over it to the island
    // on the island: the far half's car is too near - he waits there; no bar is laid before a car that cannot stop
    X.tick(0.1f, V, nullptr);
    REQUIRE_FALSE(X.may_step(1, kIsle, kIsleOff));
    for (int k = 0; k < 3; ++k) { X.tick(0.1f, V, nullptr); REQUIRE_FALSE(X.may_step(1, kIsle, kIsleOff)); }
    REQUIRE_FALSE(X.bars()[0].down);
    REQUIRE_FALSE(X.bars()[1].down);
    // it has passed: the far half is his
    V.put(car_down(1, -30.0f, 14.0f, 2.2f));
    X.tick(0.1f, V, nullptr);
    REQUIRE(X.may_step(1, kIsle, kIsleOff));
    REQUIRE(X.stat(0).walked == 1);                        // (one crossing, counted once - not again at the island)
}

TEST_CASE("a refuge: each carriageway's cars are held only for their own half", "[crossing]") {
    Crossings X; X.add(refuge());
    VehicleSpace V;
    V.put(car_up(1, -60.0f, 10.0f, 0, -2.2f));             // the near half's traffic (approach 1): it can stop
    V.put(car_down(2, 60.0f, 10.0f, 2.2f));                // the far half's (approach 0): it can stop too
    X.tick(0.1f, V, nullptr);
    X.may_step(1, kKerbR, kOffR);                          // somebody waits for the near half
    for (int k = 0; k < 3; ++k) { X.tick(0.1f, V, nullptr); X.may_step(1, kKerbR, kOffR); }
    REQUIRE(X.bars()[1].down);                             // approach 1 is held for him
    REQUIRE_FALSE(X.bars()[0].down);                       // approach 0 drives on: nobody waits for its half
    // the far half's bar is laid for somebody who waits on the island, and the near half's is lifted when its half is empty
    Crossings Y; Y.add(refuge());
    VehicleSpace W;
    W.put(car_up(1, -60.0f, 10.0f, 0, -2.2f));
    W.put(car_down(2, 60.0f, 10.0f, 2.2f));
    Y.tick(0.1f, W, nullptr);
    REQUIRE_FALSE(Y.may_step(7, kIsle, kIsleOff));
    for (int k = 0; k < 3; ++k) { Y.tick(0.1f, W, nullptr); Y.may_step(7, kIsle, kIsleOff); }
    REQUIRE(Y.bars()[0].down);
    REQUIRE_FALSE(Y.bars()[1].down);
}

TEST_CASE("a refuge: a player on the island is somebody waiting for both halves; the halves' fairness runs apart", "[crossing]") {
    Crossings X; X.add(refuge());
    VehicleSpace V;
    V.put(car_up(1, -50.0f, 8.0f, 0, -2.2f));
    V.put(car_down(2, 50.0f, 8.0f, 2.2f));
    V.put(npc::vs_box(npc::vs_key(VSys::Walker, 0), glm::vec3(0.1f, 0.0f, 0.2f), 0.0f, 0.35f, 0.35f, 0.0f, npc::kVsPerson));
    for (int k = 0; k < 3; ++k) X.tick(0.1f, V, nullptr);
    REQUIRE(X.bars()[0].down);
    REQUIRE(X.bars()[1].down);
    // the near half busy with walkers for longer than a platoon's time while its cars wait: it closes - the far half stays open
    Crossings Y; Y.add(refuge());
    VehicleSpace W;
    W.put(car_up(1, -8.0f, 0.0f, 0, -2.2f));               // stands before the near half's line
    W.put(person(9, -3.0f, 0.0f));                         // somebody on the near half
    for (float t = 0.0f; t < npc::kCxWalkMax + 1.0f; t += 0.1f) { Y.tick(0.1f, W, nullptr); Y.may_step(1, kKerbR, kOffR); Y.may_step(2, kIsle, kIsleOff); }
    REQUIRE_FALSE(Y.walk_half(0, 0));
    REQUIRE(Y.walk_half(0, 1));
}

TEST_CASE("keep the box clear: a junction's way is held at green while the lane beyond the middle is full", "[crossing][traffic_centre]") {
    auto make = [] {
        TrafficCentre C = mall_like();
        TcJunction J = C.junctions()[0];
        for (TcApproach& A : J.app) A.keep_clear = A.name != "out";
        TrafficCentre D; D.add(J);
        return D;
    };
    TrafficCentre C = make();
    VehicleSpace V;
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-1.9f, 0.0f, 17.0f), 3.14159265f, 2.35f, 1.0f, 0.0f));      // stands just beyond the box in the near way's lane
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 2), glm::vec3(-1.9f, 0.0f, -60.0f), 3.14159265f, 2.35f, 1.0f, 10.0f));    // comes up, can stop
    run(C, V, 1.0f);
    REQUIRE(C.light(0, 0) == 0);                           // green ...
    REQUIRE(C.keep_clear(0, 0));                           // ... and held at its line
    REQUIRE_FALSE(C.keep_clear(0, 1));                     // the far way's lane beyond is empty
    REQUIRE(C.junctions()[0].app[0].blocked == 0.0f);      // (held for the box: no protected turn called for it)
    // the queue beyond moves on: let go
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-1.9f, 0.0f, 40.0f), 3.14159265f, 2.35f, 1.0f, 8.0f));
    run(C, V, 0.3f);
    REQUIRE_FALSE(C.keep_clear(0, 0));
    // a car too near to stop when the exit fills is not held: it goes through
    TrafficCentre E = make();
    VehicleSpace W;
    W.put(npc::vs_box(npc::vs_key(VSys::Commute, 2), glm::vec3(-1.9f, 0.0f, -24.0f), 3.14159265f, 2.35f, 1.0f, 14.0f));
    run(E, W, 0.3f);
    W.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-1.9f, 0.0f, 17.0f), 3.14159265f, 2.35f, 1.0f, 0.0f));
    run(E, W, 0.2f);
    REQUIRE_FALSE(E.keep_clear(0, 0));
}

// ---------------------------------------------------------------------------------------------------------
// THE CROSSROADS (2026-12-11, agent "mallx": the shopping centre's main road and the road works depot's road leave the
// south highway at one point; npc/crossing.h cx_plan, places/signals.cpp). The main road along z through (0, 0): the near
// way drives +z (from the north; the first side road, west, on its right), the far way -z; the first side road's way out
// drives +x, the second's (east) -x.
namespace {
TrafficCentre crossroads() {
    TrafficCentre C;
    TcJunction J; J.name = "cross"; J.centre = glm::vec2(0.0f); J.box_r = 14.0f;
    TcApproach n; n.name = "near"; n.stop = glm::vec2(-1.9f, -20.0f); n.dir = glm::vec2(0.0f, 1.0f); n.keep_clear = true;
    TcApproach f; f.name = "far"; f.stop = glm::vec2(1.9f, 20.0f); f.dir = glm::vec2(0.0f, -1.0f); f.keep_clear = true;
    TcApproach w; w.name = "out west"; w.stop = glm::vec2(-20.0f, 2.0f); w.dir = glm::vec2(1.0f, 0.0f); w.half = 1.6f;
    TcApproach e; e.name = "out east"; e.stop = glm::vec2(20.0f, -1.5f); e.dir = glm::vec2(-1.0f, 0.0f); e.half = 1.4f;
    J.app = { n, f, w, e };
    J.n_phase = npc::cx_plan(J.app);
    C.add(J);
    return C;
}
// THE CONFLICTS, from the arms' order round the middle (no geometry beyond it): arm k (0 north, 1 south, 2 west, 3 east)
// at the angle of its way out of the middle (x east, z south); traffic drives on the right, so a lane INTO the middle
// lies on the arm's side at angle - d and the lane out of it at angle + d. A movement is a chord from where it comes
// in to where it goes out; two cross when their ends interleave round the circle, and meet when they go out by one arm.
// A zebra over arm k is the chord over both its lanes (wider than d): what comes in or goes out by that arm crosses it.
constexpr float kArm[4] = { -90.0f, 90.0f, 180.0f, 0.0f };
float wrap360(float a) { a = std::fmod(a, 360.0f); return a < 0.0f ? a + 360.0f : a; }
bool between(float a, float b, float x) { a = wrap360(a); b = wrap360(b); x = wrap360(x); return a < b ? (x > a && x < b) : (x > a || x < b); }
bool chords_cross(float a, float b, float c, float d) { return between(a, b, c) != between(a, b, d); }
struct Move { int from, to; };
float m_in(const Move& m) { return kArm[m.from] - 8.0f; }
float m_out(const Move& m) { return kArm[m.to] + 8.0f; }
bool moves_conflict(const Move& p, const Move& q) {
    if (p.from == q.from) return false;                              // (one lane: they follow each other)
    if (p.to == q.to) return true;                                   // (they go out by one lane: they merge)
    return chords_cross(m_in(p), m_out(p), m_in(q), m_out(q));
}
bool zebra_crossed(int arm, const Move& m) { return chords_cross(kArm[arm] - 20.0f, kArm[arm] + 20.0f, m_in(m), m_out(m)); }
// The turn: -90 right, +90 left, 180 straight on
float turn_of(const Move& m) { float t = wrap360(kArm[m.to] - kArm[m.from]); return t > 180.0f ? t - 360.0f : t; }
// What may be green together: everything that does not conflict, and where two meet, the main road's ways in its own
// phase with one of them turning left (it gives way: the commuters' lanes `minor`, npc_world.cpp mouth). A zebra's walkers
// with the movements that cross it only if those turn (a car turning in gives way to who is on the zebra).
std::string plan_fault(const TrafficCentre& C, int phase) {
    std::vector<Move> green;
    for (int a = 0; a < 4; ++a)
        if (TrafficCentre::green_in(C.junctions()[0].app[size_t(a)], phase))
            for (int to = 0; to < 4; ++to) if (to != a) green.push_back({ a, to });
    for (size_t i = 0; i < green.size(); ++i)
        for (size_t j = i + 1; j < green.size(); ++j) {
            const Move& p = green[i]; const Move& q = green[j];
            if (!moves_conflict(p, q)) continue;
            const bool main_pair = p.from <= 1 && q.from <= 1;
            const bool a_left_yields = std::abs(turn_of(p) - 90.0f) < 1.0f || std::abs(turn_of(q) - 90.0f) < 1.0f;
            if (main_pair && phase == npc::kPhMain && a_left_yields) continue;
            return "phase " + std::to_string(phase) + ": " + std::to_string(p.from) + "->" + std::to_string(p.to) + " meets " + std::to_string(q.from) + "->" + std::to_string(q.to);
        }
    // the zebras: over the west and the east road (the side roads' walk: with phase 0), over the main road's north arm
    // (the main road's walk: with the side roads' phases)
    struct Z { int arm; uint32_t walk; };
    for (const Z& z : { Z{ 2, npc::kCxWalkSide }, Z{ 3, npc::kCxWalkSide }, Z{ 0, npc::kCxWalkMain } }) {
        if (!npc::cx_walk_green(phase, 0, z.walk)) continue;
        for (const Move& m : green)
            if (zebra_crossed(z.arm, m) && std::abs(std::abs(turn_of(m)) - 90.0f) > 1.0f)
                return "phase " + std::to_string(phase) + ": the walkers over arm " + std::to_string(z.arm) + " have green with " + std::to_string(m.from) + "->" + std::to_string(m.to) + " driving straight over them";
    }
    return "";
}
npc::VBox at_stop(uint32_t i, const TcApproach& A, float back, float v) {
    const glm::vec2 p = A.stop - A.dir * back;
    return npc::vs_box(npc::vs_key(VSys::Commute, i), glm::vec3(p.x, 0.0f, p.y), std::atan2(A.dir.x, -A.dir.y), 2.35f, 1.0f, v);
}
}  // namespace

TEST_CASE("the crossroads' plan: no two greens that cross, the walkers' green only with traffic that turns and gives way", "[crossing][traffic_centre][crossroads]") {
    // (the model first: it knows a conflict when it sees one)
    REQUIRE(moves_conflict({ 0, 1 }, { 2, 3 }));                     // north-south straight on, west-east straight on
    REQUIRE(moves_conflict({ 0, 1 }, { 1, 2 }));                     // the far way's left turn across the near way
    REQUIRE_FALSE(moves_conflict({ 0, 3 }, { 1, 2 }));               // the two left turns pass each other
    REQUIRE_FALSE(moves_conflict({ 0, 2 }, { 1, 3 }));               // the two right turns
    REQUIRE(moves_conflict({ 2, 0 }, { 3, 2 }));                     // a side road's left turn out, the other side road straight on
    REQUIRE_FALSE(moves_conflict({ 2, 0 }, { 3, 1 }));               // (their two left turns out pass each other)
    REQUIRE(turn_of({ 0, 2 }) == -90.0f); REQUIRE(turn_of({ 0, 3 }) == 90.0f); REQUIRE(turn_of({ 2, 1 }) == -90.0f);
    REQUIRE(zebra_crossed(0, { 2, 0 })); REQUIRE(zebra_crossed(0, { 1, 0 })); REQUIRE_FALSE(zebra_crossed(0, { 1, 2 }));
    // the plan
    TrafficCentre C = crossroads();
    REQUIRE(C.junctions()[0].n_phase == 5);
    for (int p = 0; p < 5; ++p) { INFO(plan_fault(C, p)); REQUIRE(plan_fault(C, p).empty()); }
    // every way has a green, each side road and each protected turn its own
    for (int a = 0; a < 4; ++a) { bool any = false; for (int p = 0; p < 5; ++p) any = any || TrafficCentre::green_in(C.junctions()[0].app[size_t(a)], p); REQUIRE(any); }
    REQUIRE(C.junctions()[0].app[0].turn == npc::kPhTurn2);
    REQUIRE(C.junctions()[0].app[1].turn == npc::kPhTurn);
    // ... and a T keeps its three
    std::vector<TcApproach> t(3);
    REQUIRE(npc::cx_plan(t) == 3);
    REQUIRE(t[0].turn == -1); REQUIRE(t[1].turn == npc::kPhTurn); REQUIRE(t[2].phase == npc::kPhSide);
}

TEST_CASE("the crossroads runs: every way and every zebra gets its green, and what moves at once never crosses", "[crossing][traffic_centre][crossroads]") {
    TrafficCentre C = crossroads();
    const std::vector<TcApproach> A = C.junctions()[0].app;
    VehicleSpace V;
    // a queue on every approach, standing; the walkers: one waits at the north zebra (the main road's walk) all along
    for (int a = 0; a < 4; ++a) for (int k = 0; k < 3; ++k) V.put(at_stop(uint32_t(10 * a + k), A[size_t(a)], 3.0f + 7.0f * float(k), 0.0f));
    int green_s[4] = { 0, 0, 0, 0 }; bool north_walk = false;
    std::string fault;
    for (float t = 0.0f; t < 600.0f; t += 0.1f) {
        const npc::TcJunction& J = C.junctions()[0];
        C.ped(0, 0, !npc::cx_walk_green(J.phase, J.stage, npc::kCxWalkMain), 1u << npc::cx_walk_call(npc::kCxWalkMain));
        C.tick(0.1f, V);
        // what may move now (green or amber) must be a phase's green
        std::vector<Move> moving;
        for (int a = 0; a < 4; ++a) if (C.light(0, a) != 2) { for (int to = 0; to < 4; ++to) if (to != a) moving.push_back({ a, to }); if (C.light(0, a) == 0) ++green_s[a]; }
        for (size_t i = 0; i < moving.size() && fault.empty(); ++i)
            for (size_t j = i + 1; j < moving.size(); ++j)
                if (moves_conflict(moving[i], moving[j]) && !(moving[i].from <= 1 && moving[j].from <= 1 && J.phase == npc::kPhMain)) { fault = "at " + std::to_string(t) + " s: " + std::to_string(moving[i].from) + " and " + std::to_string(moving[j].from) + " both move"; break; }
        north_walk = north_walk || npc::cx_walk_green(J.phase, J.stage, npc::kCxWalkMain);
    }
    INFO(fault);
    REQUIRE(fault.empty());
    for (int a = 0; a < 4; ++a) { INFO("approach " << a); REQUIRE(green_s[a] > 10 * 10); }      // (more than 10 s of green in 10 minutes, each)
    REQUIRE(north_walk);
}

TEST_CASE("the crossroads' protected turns: whose lane stands at green gets its own phase - the right one", "[crossing][traffic_centre][crossroads]") {
    for (int who : { 0, 1 }) {
        TrafficCentre C = crossroads();
        const std::vector<TcApproach> A = C.junctions()[0].app;
        VehicleSpace V;
        V.put(at_stop(1, A[size_t(who)], 4.0f, 0.0f));                     // stands at its line at green (waits to turn across)
        V.put(at_stop(2, A[size_t(1 - who)], 40.0f, 12.0f));               // the oncoming stream
        run(C, V, 6.0f + 3.0f + 2.0f + 1.5f);
        INFO("the " << (who == 0 ? "near" : "far") << " way stands");
        REQUIRE(C.junctions()[0].phase == (who == 0 ? npc::kPhTurn2 : npc::kPhTurn));
        REQUIRE(C.light(0, who) == 0);
        REQUIRE(C.light(0, 1 - who) == 2);
    }
    // somebody standing IN the middle, turning: his own way's turn is called (not the oncoming one's)
    for (int who : { 0, 1 }) {
        TrafficCentre C = crossroads();
        const std::vector<TcApproach> A = C.junctions()[0].app;
        VehicleSpace V;
        const glm::vec2 d = A[size_t(who)].dir, left(d.y, -d.x);
        const glm::vec2 f = glm::normalize(d + left);                     // (half way round his left turn)
        V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(2.0f * f.x, 0.0f, 2.0f * f.y), std::atan2(f.x, -f.y), 2.35f, 1.0f, 0.0f));
        V.put(at_stop(2, A[size_t(1 - who)], 40.0f, 12.0f));
        run(C, V, 6.0f + 3.0f + 2.0f + 1.5f);
        INFO("a turner of the " << (who == 0 ? "near" : "far") << " way in the middle");
        REQUIRE(C.junctions()[0].phase == (who == 0 ? npc::kPhTurn2 : npc::kPhTurn));
    }
}

TEST_CASE("the crossroads' zebras: over the main road walk with the side roads, a walker there calls a side road's phase; all its zebras tell the centre together", "[crossing][traffic_centre][crossroads]") {
    REQUIRE(npc::cx_walk_green(npc::kPhSide, 0, npc::kCxWalkMain));
    REQUIRE(npc::cx_walk_green(npc::kPhSide2, 0, npc::kCxWalkMain));
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhMain, 0, npc::kCxWalkMain));
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhTurn2, 0, npc::kCxWalkMain));
    REQUIRE_FALSE(npc::cx_walk_green(npc::kPhSide, 1, npc::kCxWalkMain));      // (its amber)
    REQUIRE(npc::cx_walk_call(npc::kCxWalkMain) == npc::kPhSide);
    REQUIRE(npc::cx_walk_call(npc::kCxWalkSide) == npc::kPhMain);
    // two zebras of one junction: one with somebody on it, the other with somebody waiting - the centre hears both
    TrafficCentre C = crossroads();
    npc::CrossingDef side = zebra(11.0f); side.junction = 0;                                    // over a side road (at x 0)
    npc::CrossingDef main = zebra(10.0f); main.junction = 0; main.walk_phases = npc::kCxWalkMain; main.c = glm::vec3(0.0f, 0.0f, 60.0f);
    Crossings X; X.add(side); X.add(main);
    VehicleSpace V;
    V.put(person(7, 0.0f, 0.0f));                                                               // on the side road's zebra
    const glm::vec3 kerb(-5.4f, 0.0f, 60.0f), off(-4.5f, 0.0f, 60.0f);
    X.tick(0.1f, V, &C); REQUIRE_FALSE(X.may_step(1, kerb, off)); X.tick(0.1f, V, &C);     // (phase 0: the main road's walk is red)
    REQUIRE(C.junctions()[0].walkers == 1);
    REQUIRE(C.junctions()[0].ped_wait);
    REQUIRE(C.junctions()[0].ped_call == (1u << npc::kPhSide));
    // the call brings a side road's phase (nobody else waits), and he goes
    V.drop(npc::vs_key(VSys::People, 7));
    bool went = false;
    for (float t = 0.0f; t < 40.0f && !went; t += 0.1f) { C.tick(0.1f, V); X.tick(0.1f, V, &C); went = X.may_step(1, kerb, off); }
    REQUIRE(went);
    REQUIRE(npc::cx_walk_green(C.junctions()[0].phase, C.junctions()[0].stage, npc::kCxWalkMain));
}

TEST_CASE("the crossroads keeps its box clear: a main-road way is held at green while its exit is full, the other is not", "[crossing][traffic_centre][crossroads]") {
    TrafficCentre C = crossroads();
    const std::vector<TcApproach> A = C.junctions()[0].app;
    VehicleSpace V;
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-1.9f, 0.0f, 17.0f), 3.14159265f, 2.35f, 1.0f, 0.0f));      // stands just past the box, south: the near way's exit
    V.put(at_stop(2, A[0], 40.0f, 10.0f));                                                                                    // the near way comes up, can stop
    V.put(at_stop(3, A[1], 40.0f, 10.0f));                                                                                    // the far way too
    run(C, V, 1.0f);
    REQUIRE(C.light(0, 0) == 0); REQUIRE(C.light(0, 1) == 0);
    REQUIRE(C.keep_clear(0, 0));
    REQUIRE_FALSE(C.keep_clear(0, 1));
    REQUIRE_FALSE(C.keep_clear(0, 2)); REQUIRE_FALSE(C.keep_clear(0, 3));      // (the side roads' ways out: their own phases, never held for it)
    V.put(npc::vs_box(npc::vs_key(VSys::Commute, 1), glm::vec3(-1.9f, 0.0f, 45.0f), 3.14159265f, 2.35f, 1.0f, 9.0f));      // it drove on
    run(C, V, 0.3f);
    REQUIRE_FALSE(C.keep_clear(0, 0));
}
