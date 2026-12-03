// Aircraft that live on the ground (src/npc/taxi.h): the network, the ways, the steering, the reservations,
// the runway, the shared space, a flight - without an engine. The network is the airfield's own file.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "npc/taxi.h"
#include "npc/vehicle_space.h"

using namespace vibe;
using npc::TaxiKind;
using npc::TaxiNet;
using npc::TaxiPath;
using npc::TaxiPlane;
using npc::TaxiSim;

namespace {
const glm::vec2 kOrigin(1200.0f, -450.0f);
TaxiNet the_net() {
    TaxiNet n;
    REQUIRE(n.load(std::string(VIBE_SOURCE_DIR) + "/assets/airfield/taxi.net", kOrigin));
    return n;
}
npc::VBox outline(const TaxiSim& S, int k) {
    const TaxiPlane& w = S.planes()[size_t(k)];
    return npc::vs_box(npc::vs_key(npc::VSys::Aircraft, uint32_t(k)), glm::vec3(w.pos.x, 0.0f, w.pos.z), w.yaw, S.params().half_len, S.params().half_span);
}
bool on_ground(const TaxiPlane& w) { return w.phase != TaxiPlane::Gone && w.agl < 1.0f; }
}  // namespace

TEST_CASE("the airfield's taxi network is sound and its routes are the ways one would taxi", "[taxi]") {
    const TaxiNet N = the_net();
    INFO(N.check());
    CHECK(N.check().empty());
    CHECK(N.has_runway);
    CHECK(N.of_kind(TaxiKind::Stand).size() >= 3);
    CHECK(N.of_kind(TaxiKind::Fuel).size() == 1);
    CHECK(N.of_kind(TaxiKind::Hangar).size() == 1);
    CHECK(N.of_kind(TaxiKind::Hold).size() == 1);
    // one way: no edge is driven both ways
    for (const npc::TaxiEdge& e : N.edges()) CHECK(N.edge(e.b, e.a) < 0);
    auto names = [&](const std::vector<int>& r) { std::string s; for (int n : r) { s += N.nodes()[size_t(n)].name; s += ' '; } return s; };
    // from a stand out ahead onto the taxiway, round by the entry lane and the back lane to the hangar's doors
    CHECK(names(N.route(N.find("S3"), N.find("H1"))) == "S3 P3 P4 PL E1 B4 B3 H1 ");
    // the fuel point lies beyond the hangar stop on the same lane
    CHECK(names(N.route(N.find("H1"), N.find("F1"))) == "H1 BW F1 ");
    // to the holding point: along the taxiway east and down connector A
    CHECK(names(N.route(N.find("F1"), N.find("HA"))) == "F1 PW P3 P4 PL P6 PA HA ");
    // and back: only by the runway and connector B
    CHECK(names(N.route(N.find("HA"), N.find("S6"))) == "HA RA RB PB PW P3 P4 PL E1 B6 S6 ");
    // a stand back to itself: the whole way round
    CHECK(N.route(N.find("S4"), N.find("S4")).size() > 4);
    CHECK(N.route(N.find("LU"), N.find("S3")).empty());        // (from the line-up point the only way is up)
    TaxiNet bad;
    CHECK_FALSE(bad.parse("node A 0 0 way 12\nedge A B 5\n"));
    CHECK(bad.parse("node A 0 0 stand 12\nnode B 30 0 way 12\nnode C 30 30 stand 12\nedge A B 5\nedge B C 5\n"));
    CHECK_FALSE(bad.check().empty());                           // (no way back, no way round)
}

TEST_CASE("a way is legs joined by arcs that never take more than half a leg", "[taxi]") {
    TaxiPath p;
    // north 100 m, then east 100 m: a right turn of radius 12
    p.build({ { glm::vec2(0.0f, 0.0f), 12.0f }, { glm::vec2(0.0f, -100.0f), 12.0f }, { glm::vec2(100.0f, -100.0f), 12.0f } });
    CHECK(std::abs(p.length() - (200.0f - 24.0f + 0.5f * 3.14159265f * 12.0f)) < 0.01f);
    CHECK(std::abs(p.corner_radius(1) - 12.0f) < 1e-3f);
    glm::vec2 q; float yaw, k;
    p.at(10.0f, q, yaw, k);
    CHECK(glm::distance(q, glm::vec2(0.0f, -10.0f)) < 1e-3f); CHECK(std::abs(yaw) < 1e-4f); CHECK(k == 0.0f);
    p.at(p.corner_s(1), q, yaw, k);                             // the middle of the arc: heading north-east, turning right
    CHECK(std::abs(yaw - 0.785398f) < 1e-3f); CHECK(std::abs(k - 1.0f / 12.0f) < 1e-4f);
    CHECK(std::abs(glm::distance(q, glm::vec2(12.0f, -88.0f)) - 12.0f) < 1e-3f);
    p.at(p.length(), q, yaw, k);
    CHECK(glm::distance(q, glm::vec2(100.0f, -100.0f)) < 1e-2f); CHECK(std::abs(yaw - 1.570796f) < 1e-3f);
    // it is one unbroken line: no step in place or heading anywhere along it
    glm::vec2 q0; float y0; p.at(0.0f, q0, y0, k);
    for (float s = 0.1f; s <= p.length(); s += 0.1f) {
        p.at(s, q, yaw, k);
        REQUIRE(std::abs(glm::distance(q, q0) - 0.1f) < 2e-3f);
        REQUIRE(std::abs(std::remainder(yaw - y0, 6.2831853f)) < 0.1f / 12.0f + 1e-3f);
        q0 = q; y0 = yaw;
    }
    CHECK(std::abs(p.project(glm::vec2(1.0f, -40.0f), 30.0f, 5.0f, 20.0f) - 40.0f) < 0.06f);
    // two corners 17.5 m apart: each arc may take half of that leg - a turn round 17.5 m wide
    p.build({ { glm::vec2(0.0f, 0.0f), 12.0f }, { glm::vec2(0.0f, -100.0f), 12.0f }, { glm::vec2(17.5f, -100.0f), 12.0f }, { glm::vec2(17.5f, 0.0f), 12.0f } });
    CHECK(std::abs(p.corner_radius(1) - 8.75f) < 1e-3f);
    CHECK(std::abs(p.corner_radius(2) - 8.75f) < 1e-3f);
    // a left turn curves the other way
    p.build({ { glm::vec2(0.0f, 0.0f), 12.0f }, { glm::vec2(0.0f, -100.0f), 12.0f }, { glm::vec2(-100.0f, -100.0f), 12.0f } });
    p.at(p.corner_s(1), q, yaw, k);
    CHECK(k < 0.0f);
}

TEST_CASE("an aircraft steers like a tricycle: within its nose wheel's limits, never turning on the spot, on its line", "[taxi]") {
    const TaxiNet N = the_net();
    TaxiSim S(N);
    S.set_flights(false);
    S.populate(7u, 1);
    for (int k = 0; k < int(S.planes().size()); ++k) S.set_idle(k, 1e9f);
    REQUIRE(S.send(0, TaxiSim::Full));
    const npc::TaxiParams P = S.params();
    const float dt = 0.02f;
    float max_steer = 0.0f, max_rate = 0.0f, max_off = 0.0f, max_lat = 0.0f, max_v = 0.0f, max_acc = 0.0f, turned = 0.0f;
    TaxiPlane prev = S.planes()[0];
    bool was_taxi = false;
    int steps = 0;
    for (; steps < 200000 && !(was_taxi && S.planes()[0].phase == TaxiPlane::Parked); ++steps) {
        S.step(dt);
        const TaxiPlane& w = S.planes()[0];
        if (w.phase == TaxiPlane::Taxi && prev.phase == TaxiPlane::Taxi) {
            was_taxi = true;
            max_steer = std::max(max_steer, std::abs(w.steer));
            max_rate = std::max(max_rate, std::abs(w.steer - prev.steer) / dt);
            max_off = std::max(max_off, S.off_track(0));
            max_v = std::max(max_v, w.speed);
            max_acc = std::max(max_acc, std::abs(w.speed - prev.speed) / dt);
            const float dyaw = std::abs(std::remainder(w.yaw - prev.yaw, 6.2831853f));
            turned += dyaw;
            // it turns only as it rolls: the heading's change is the nose wheel's angle times the way rolled
            REQUIRE(dyaw <= prev.speed * dt * std::tan(P.max_steer) / P.wheelbase + 1e-4f);
            REQUIRE(dyaw <= glm::distance(glm::vec2(w.pos.x, w.pos.z), glm::vec2(prev.pos.x, prev.pos.z)) / (P.wheelbase / std::tan(P.max_steer)) + 2e-3f);
            max_lat = std::max(max_lat, w.speed * dyaw / dt);
        }
        prev = w;
    }
    INFO("steps " << steps << " steer " << max_steer << " rate " << max_rate << " off " << max_off << " lat " << max_lat << " v " << max_v << " turned " << turned);
    REQUIRE(was_taxi);
    CHECK(S.planes()[0].phase == TaxiPlane::Parked);
    CHECK(S.movements() == 1);
    CHECK(max_steer <= P.max_steer + 1e-4f);
    CHECK(max_steer < 0.60f);                       // (the tightest turn of the network, 8.75 m, needs 24 degrees: the limit is never what steers)
    CHECK(max_rate <= P.steer_rate + 1e-2f);
    CHECK(max_off < 0.6f);                          // on the painted line
    CHECK(max_lat < P.lat_acc * 1.5f);              // slow in the turns
    CHECK(max_v <= 14.01f);
    CHECK(max_v > 9.0f);
    CHECK(max_acc <= P.brake + 0.05f);
    CHECK(turned > 6.0f);                           // it went round
}

TEST_CASE("aircraft reserve their way: none meets another, none waits for ever, whatever they do for an hour", "[taxi]") {
    const TaxiNet N = the_net();
    for (int with_space = 0; with_space < 2; ++with_space) {
        npc::VehicleSpace V;
        TaxiSim S(N);
        if (with_space) S.set_space(&V);
        S.set_fast(true);
        S.set_flights(with_space != 0);
        S.populate(2026u + uint32_t(with_space), 3);
        REQUIRE(S.planes().size() == 3);
        const float dt = 0.05f;
        float least = 1e9f, longest = 0.0f;
        int on_rwy_most = 0;
        for (int i = 0; i < int(3600.0f / dt); ++i) {
            S.step(dt);
            // the runway is one aircraft's
            int on_rwy = 0;
            for (int k = 0; k < 3; ++k) {
                const TaxiPlane& w = S.planes()[size_t(k)];
                longest = std::max(longest, S.waited(k));
                if (on_ground(w) && std::abs(w.pos.z - N.rwy_z) < N.rwy_hw + 4.0f) { ++on_rwy; REQUIRE(S.runway_owner() == k); }
                for (int j = k + 1; j < 3; ++j)
                    if (on_ground(w) && on_ground(S.planes()[size_t(j)])) least = std::min(least, npc::vs_gap(outline(S, k), outline(S, j)));
            }
            on_rwy_most = std::max(on_rwy_most, on_rwy);
            REQUIRE(least > 0.5f);
            REQUIRE(longest < 240.0f);
            // what is held is held by one: an edge's holder is under way or stands at its end
            if (i % 200 == 0)
                for (size_t n = 0; n < N.nodes().size(); ++n) { const int o = S.node_owner(int(n)); REQUIRE((o >= -1 && o < 3)); }
        }
        INFO("space " << with_space << ": movements " << S.movements() << ", least gap " << least << " m, longest wait " << longest << " s");
        CHECK(S.movements() >= 20);
        CHECK(on_rwy_most == 1);
        CHECK(least > 0.5f);
        if (with_space) CHECK(V.overlaps() == 0);
        std::string log = S.take_log();
        CHECK(log.find("gives way") != std::string::npos);
    }
}

TEST_CASE("the runway: an aircraft holds short while it is not free, and has it alone while it is on it", "[taxi]") {
    const TaxiNet N = the_net();
    TaxiSim S(N);
    S.set_flights(false);
    S.populate(3u, 2);
    for (int k = 0; k < 2; ++k) S.set_idle(k, 1e9f);
    S.set_runway_busy(true);
    REQUIRE(S.send(0, TaxiSim::RunwayLoop));
    const int ha = N.find("HA");
    for (int i = 0; i < int(300.0f / 0.05f); ++i) S.step(0.05f);
    // it stands at the holding point, 83 m from the centre line, and has not been given the runway
    const TaxiPlane& w = S.planes()[0];
    CHECK(glm::distance(glm::vec2(w.pos.x, w.pos.z), N.nodes()[size_t(ha)].p) < 1.5f);
    CHECK(std::abs(w.pos.z - N.rwy_z) > 75.0f);
    CHECK(w.speed == 0.0f);
    CHECK(w.wait == TaxiPlane::Runway);
    CHECK_FALSE(S.runway_held());
    CHECK(S.take_log().find("holds short of the runway") != std::string::npos);
    S.set_runway_busy(false);
    bool held = false, vacated = false, crossed = false;
    for (int i = 0; i < int(600.0f / 0.05f) && S.planes()[0].phase != TaxiPlane::Parked; ++i) {
        S.step(0.05f);
        if (std::abs(S.planes()[0].pos.z - N.rwy_z) < N.rwy_hw) { crossed = true; REQUIRE(S.runway_owner() == 0); }
        if (S.runway_held()) held = true;
        else if (held) vacated = true;
    }
    CHECK(crossed); CHECK(held); CHECK(vacated);
    CHECK(S.planes()[0].phase == TaxiPlane::Parked);
    CHECK(N.nodes()[size_t(S.planes()[0].at)].kind == TaxiKind::Stand);
    CHECK(S.planes()[0].at != N.of_kind(TaxiKind::Stand)[0]);       // another stand than the one it left
}

TEST_CASE("an aircraft stops for what is in its way and goes on when it has gone", "[taxi]") {
    const TaxiNet N = the_net();
    npc::VehicleSpace V;
    TaxiSim S(N);
    S.set_space(&V);
    S.set_flights(false);
    S.populate(5u, 1);
    S.set_idle(0, 1e9f);
    // a car parked on the taxiway's centre line 20 m east of P4, across it
    const glm::vec2 p4 = N.nodes()[size_t(N.find("P4"))].p;
    const npc::VBox car = npc::vs_box(npc::vs_key(npc::VSys::Player, 1), glm::vec3(p4.x + 20.0f, 0.0f, p4.y), 0.0f, 2.3f, 1.0f, 0.0f, npc::kVsPhysical);
    V.put(car);
    REQUIRE(S.send(0, TaxiSim::RunwayLoop));
    float least = 1e9f;
    for (int i = 0; i < int(200.0f / 0.05f); ++i) {
        S.step(0.05f);
        least = std::min(least, npc::vs_gap(outline(S, 0), car));
        REQUIRE(least > 0.0f);
    }
    CHECK(S.planes()[0].speed == 0.0f);
    CHECK(S.planes()[0].wait == TaxiPlane::Traffic);
    CHECK(least < 12.0f);                            // it came up to it
    CHECK(least > 1.0f);                             // and kept off it
    V.drop(car.key);
    for (int i = 0; i < int(8.0f / 0.05f); ++i) S.step(0.05f);
    CHECK(S.planes()[0].pos.x > p4.x + 22.0f);       // on its way again
    // a person who steps in front of it while it rolls: it brakes and does not reach him
    const TaxiPlane w = S.planes()[0];
    REQUIRE(w.phase == TaxiPlane::Taxi);
    REQUIRE(w.speed > 5.0f);
    {
        const glm::vec2 ahead = glm::vec2(w.pos.x, w.pos.z) + glm::vec2(std::sin(w.yaw), -std::cos(w.yaw)) * (w.speed * w.speed / (2.0f * S.params().brake * 0.8f) + 14.0f);
        const npc::VBox man = npc::vs_box(npc::vs_key(npc::VSys::Walker, 0), glm::vec3(ahead.x, 0.0f, ahead.y), 0.0f, 0.35f, 0.35f, 0.0f, npc::kVsPerson);
        V.put(man);
        // (its nose to him, along the taxiway: vs_gap is exact only once two outlines are near)
        auto nose_gap = [&] { return man.c.x - 0.35f - (S.planes()[0].pos.x + S.params().half_len); };
        float gap = 1e9f;
        for (int i = 0; i < int(10.0f / 0.05f); ++i) { S.step(0.05f); gap = std::min(gap, nose_gap()); }
        CHECK(gap > 2.0f);                           // stopped well short of him
        CHECK(S.planes()[0].speed < 0.2f);
        // he does not move: after a while it rolls up to him, slowly (the guard then asks him aside), and never touches him
        for (int i = 0; i < int(25.0f / 0.05f); ++i) { S.step(0.05f); gap = std::min(gap, nose_gap()); REQUIRE(S.planes()[0].speed <= 0.61f); REQUIRE(npc::vs_gap(outline(S, 0), man) > 0.0f); }
        CHECK(gap > 0.0f);
        CHECK(gap < 1.5f);
    }
}

TEST_CASE("a flight: take-off, a circuit, the landing, back to a stand; and round again while the runway is not free", "[taxi]") {
    const TaxiNet N = the_net();
    TaxiSim S(N);
    S.populate(11u, 1);
    S.set_idle(0, 1e9f);
    REQUIRE(S.send(0, TaxiSim::Fly));
    const npc::TaxiParams P = S.params();
    float top = 0.0f, max_bank = 0.0f, max_pitch = 0.0f, min_pitch = 0.0f, touch_x = 0.0f, max_sink = 0.0f;
    bool flew = false, busy_done = false;
    TaxiPlane prev = S.planes()[0];
    int i = 0;
    for (; i < int(2400.0f / 0.05f); ++i) {
        S.step(0.05f);
        const TaxiPlane& w = S.planes()[0];
        if (w.phase == TaxiPlane::Flight) {
            flew = true;
            top = std::max(top, w.agl); max_bank = std::max(max_bank, std::abs(w.bank));
            max_pitch = std::max(max_pitch, w.pitch); min_pitch = std::min(min_pitch, w.pitch);
            if (prev.phase == TaxiPlane::Flight && w.agl < 30.0f) max_sink = std::max(max_sink, (prev.agl - w.agl) / 0.05f);
            // the runway is not free the first time it comes to its turn to final: it goes round
            if (!busy_done && w.agl > P.circuit_h - 1.0f && w.pos.x > N.rwy_x1 + 1000.0f) { S.set_runway_busy(true); busy_done = true; }
        }
        if (busy_done && S.take_log().find("goes round") != std::string::npos) S.set_runway_busy(false);
        if (prev.phase == TaxiPlane::Flight && w.phase == TaxiPlane::Rollout) touch_x = w.pos.x;
        if (w.phase == TaxiPlane::Rollout) REQUIRE(w.gear < 0.01f);          // on its wheels
        if (w.phase == TaxiPlane::Flight && w.agl > P.circuit_h - 1.0f) REQUIRE(w.gear > 0.99f);
        if (flew && w.phase == TaxiPlane::Parked) break;
        prev = w;
    }
    INFO("seconds " << i * 0.05f << " top " << top << " bank " << max_bank << " pitch " << min_pitch << " .. " << max_pitch << " touch-down x " << touch_x << " sink " << max_sink);
    REQUIRE(flew);
    CHECK(busy_done);
    CHECK(S.planes()[0].phase == TaxiPlane::Parked);
    CHECK(N.nodes()[size_t(S.planes()[0].at)].kind == TaxiKind::Stand);
    CHECK(std::abs(top - P.circuit_h) < 1.0f);
    CHECK(max_bank > 0.5f); CHECK(max_bank < 1.06f);
    CHECK(max_pitch < 0.36f); CHECK(min_pitch > -0.12f);
    CHECK(std::abs(touch_x - (N.rwy_x1 - P.aim_in)) < 8.0f);        // on the aiming point
    CHECK(max_sink < 6.0f);
    CHECK_FALSE(S.runway_held());
}

TEST_CASE("another machine follows what the authority sends", "[taxi]") {
    const TaxiNet N = the_net();
    TaxiSim A(N), B(N);
    A.set_fast(true);
    A.populate(9u, 3);
    B.populate(1u, 0);
    std::vector<uint8_t> m;
    for (int i = 0; i < 4000; ++i) {
        A.step(0.05f);
        if (i % 2 == 0) { A.serialize(m); REQUIRE(B.apply(m.data(), m.size())); }
        B.step(0.05f);
    }
    REQUIRE(B.replica());
    REQUIRE(B.planes().size() == 3);
    for (size_t k = 0; k < 3; ++k) {
        CHECK(glm::distance(A.planes()[k].pos, B.planes()[k].pos) < 1.0f + 0.11f * A.planes()[k].speed);      // (a step's way ahead or behind at most)
        CHECK(A.planes()[k].phase == B.planes()[k].phase);
        CHECK(A.planes()[k].lights == B.planes()[k].lights);
    }
    CHECK_FALSE(B.apply(m.data(), m.size() - 1));
    m[0] = 9;
    CHECK_FALSE(B.apply(m.data(), m.size()));
}
