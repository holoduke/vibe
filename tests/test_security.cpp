// The security centre (src/npc/security.h), holes in the road (npc/hazard.h), a placed car's ride
// (npc/car_ride.h) and a crater's shape and list (engine/crater_shape.h) - all without an engine.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "engine/crater_shape.h"
#include "npc/car_ride.h"
#include "npc/hazard.h"
#include "npc/npc.h"
#include "npc/security.h"
#include "npc/vehicle_space.h"

using namespace vibe;
using npc::Incident;
using npc::IncidentKind;
using npc::SecOrder;
using npc::SecUnit;
using npc::SecurityCentre;

namespace {
SecUnit unit(int id, float x, uint8_t state = 0, bool able = true) { SecUnit u; u.id = id; u.pos = glm::vec3(x, 0.0f, 0.0f); u.state = state; u.able = able; return u; }
// A unit that does what it is told: drives at 20 m/s to `stand_off` short of the place, holds, leaves.
struct Sim {
    std::vector<SecUnit> u;
    struct Call { bool on = false; glm::vec3 pos{0.0f}; float hold = 0.0f, off = 0.0f, t = 0.0f; };
    std::vector<Call> call;
    void order(const SecOrder& o) {
        for (size_t i = 0; i < u.size(); ++i) if (u[i].id == o.unit) { call[i] = { true, o.pos, o.hold_s, o.stand_off, 0.0f }; u[i].state = 1; }
    }
    void step(float dt) {
        for (size_t i = 0; i < u.size(); ++i) {
            Call& c = call[i];
            if (!c.on) continue;
            if (u[i].state == 1) {
                const glm::vec3 d = c.pos - u[i].pos; const float l = glm::length(d);
                if (l <= c.off + 0.5f) { u[i].state = 2; c.t = 0.0f; }
                else u[i].pos += d / l * std::min(20.0f * dt, l - c.off);
            } else if (u[i].state == 2) { c.t += dt; if (c.t >= c.hold) { u[i].state = 3; c.t = 0.0f; } }
            else if (u[i].state == 3) { c.t += dt; if (c.t >= 4.0f) { u[i].state = 0; c.on = false; } }
        }
    }
};
void run(SecurityCentre& C, Sim& S, float seconds) {
    for (float t = 0.0f; t < seconds; t += 0.2f) {
        std::vector<SecOrder> o;
        C.tick(0.2f, S.u, o);
        for (const SecOrder& x : o) S.order(x);
        S.step(0.2f);
    }
}

// The test world of test_npc.cpp: a road 2 km round whose west-most point lies at (40, 0), running toward +z there.
npc::Road ring_road() {
    npc::Road r;
    r.length = 2000.0f;
    r.at = [](float s, glm::vec3& pos, glm::vec2& dir) {
        const float R = 2000.0f / 6.2831853f;
        const float a = s / R;
        pos = glm::vec3(40.0f + R - R * std::cos(a), 0.0f, R * std::sin(a));
        dir = glm::vec2(std::sin(a), std::cos(a));
        return true;
    };
    return r;
}
void run(npc::World& w, float seconds) { for (float t = 0.0f; t < seconds; t += 0.05f) w.update(0.05f); }
}  // namespace

// ---------------------------------------------------------------------------------- the centre
TEST_CASE("an incident gets the nearest free unit, is held, and closed", "[security]") {
    SecurityCentre C;
    Sim S; S.u = { unit(5, -900.0f), unit(12, 300.0f) }; S.call.resize(2);
    const uint32_t id = C.report(IncidentKind::RoadCrater, glm::vec3(0.0f), 0.9f, 9.0f);
    REQUIRE(id != 0);
    std::vector<SecOrder> o;
    C.tick(0.2f, S.u, o);
    REQUIRE(o.size() == 1);
    REQUIRE(o[0].unit == 12);                                   // 300 m off, not 900
    REQUIRE(o[0].stand_off == 9.0f + 30.0f);                    // clear of the hole
    REQUIRE(o[0].hold_s == SecurityCentre::hold_seconds(IncidentKind::RoadCrater, 0.9f));
    REQUIRE(C.find(id)->state == Incident::Assigned);
    S.order(o[0]);
    run(C, S, 30.0f);
    REQUIRE(C.find(id)->state == Incident::OnScene);
    REQUIRE(glm::distance(S.u[1].pos, glm::vec3(0.0f)) >= 38.9f);
    run(C, S, o[0].hold_s + 10.0f);
    REQUIRE(C.find(id)->state == Incident::Closed);
    REQUIRE(C.find(id)->answered);
    REQUIRE(C.open() == 0);
    run(C, S, SecurityCentre::kKeepClosed + 5.0f);
    REQUIRE(C.find(id) == nullptr);                             // forgotten after a while
}

TEST_CASE("a bomb and the hole it leaves are one incident", "[security]") {
    SecurityCentre C;
    const uint32_t a = C.report(IncidentKind::Explosion, glm::vec3(10.0f, 0.0f, 0.0f), 0.5f, 0.0f);
    const uint32_t b = C.report(IncidentKind::RoadCrater, glm::vec3(12.0f, 0.0f, 3.0f), 0.9f, 9.0f);
    REQUIRE(a == b);
    REQUIRE(C.incidents().size() == 1);
    REQUIRE(C.incidents()[0].kind == IncidentKind::RoadCrater);
    REQUIRE(C.incidents()[0].severity == 0.9f);
    REQUIRE(C.incidents()[0].radius == 9.0f);
    // somewhere else: another incident
    REQUIRE(C.report(IncidentKind::ShotsFired, glm::vec3(500.0f, 0.0f, 0.0f), 0.4f) != a);
    REQUIRE(C.incidents().size() == 2);
}

TEST_CASE("the worst incident is served first, the other when a unit is free again", "[security]") {
    SecurityCentre C;
    Sim S; S.u = { unit(1, 0.0f) }; S.call.resize(1);
    const uint32_t shots = C.report(IncidentKind::ShotsFired, glm::vec3(200.0f, 0.0f, 0.0f), 0.3f);
    const uint32_t hole = C.report(IncidentKind::RoadCrater, glm::vec3(-400.0f, 0.0f, 0.0f), 0.9f, 8.0f);
    std::vector<SecOrder> o;
    C.tick(0.2f, S.u, o);
    REQUIRE(o.size() == 1);
    REQUIRE(o[0].incident == hole);
    REQUIRE(C.find(shots)->state == Incident::Waiting);
    S.order(o[0]);
    run(C, S, 400.0f);
    const Incident* later = C.find(shots);                       // (served by now - or served, closed and forgotten)
    REQUIRE((!later || later->state == Incident::OnScene || later->state == Incident::Closed));
}

TEST_CASE("a unit on its way to something lesser is turned to something much worse", "[security]") {
    SecurityCentre C;
    Sim S; S.u = { unit(1, 0.0f) }; S.call.resize(1);
    const uint32_t shots = C.report(IncidentKind::ShotsFired, glm::vec3(3000.0f, 0.0f, 0.0f), 0.3f);
    run(C, S, 5.0f);
    REQUIRE(C.find(shots)->state == Incident::Assigned);
    const uint32_t hole = C.report(IncidentKind::RoadCrater, glm::vec3(-300.0f, 0.0f, 0.0f), 0.9f, 8.0f);
    run(C, S, 1.0f);
    REQUIRE(C.find(hole)->state == Incident::Assigned);
    REQUIRE(C.find(hole)->unit == 1);
    REQUIRE(C.find(shots)->state == Incident::Waiting);
}

TEST_CASE("a unit lost on its way puts the incident back; nobody at all closes it in the end", "[security]") {
    SecurityCentre C;
    std::vector<SecUnit> u = { unit(1, 0.0f) };
    const uint32_t id = C.report(IncidentKind::CarWreck, glm::vec3(500.0f, 0.0f, 0.0f), 0.6f);
    std::vector<SecOrder> o;
    C.tick(0.2f, u, o);
    REQUIRE(C.find(id)->state == Incident::Assigned);
    u[0].state = 1;
    C.tick(0.2f, u, o);
    u[0].able = false; u[0].state = 0;                          // its driver was shot
    C.tick(0.2f, u, o);
    REQUIRE(C.find(id)->state == Incident::Waiting);
    o.clear();
    for (float t = 0.0f; t < SecurityCentre::kGiveUp + 2.0f; t += 0.5f) C.tick(0.5f, u, o);
    REQUIRE(o.empty());                                         // nobody can go
    REQUIRE(C.find(id)->state == Incident::Closed);
    REQUIRE(!C.find(id)->answered);
    // an order nobody can carry out
    const uint32_t far_off = C.report(IncidentKind::Explosion, glm::vec3(0.0f, 0.0f, 9000.0f), 0.5f);
    C.cannot(far_off);
    REQUIRE(C.find(far_off)->state == Incident::Closed);
}

// ---------------------------------------------------------------------------------- going round a hole
TEST_CASE("going round a hole: the side that takes the car least far, off the road when it must", "[security][hole]") {
    using npc::pass_round;
    const float hw = 1.02f, lane = 1.9f, road = 5.5f;
    // a wreck in the lane: round it on the asphalt, to the left (the right would be off the road's reach)
    npc::PassRound w = pass_round(lane, hw, 1.9f, 1.0f, road, road - hw, 0.85f);
    REQUIRE(w.ok);
    REQUIRE(w.lat < 0.0f);
    REQUIRE(!w.off_road);
    // a bomb's hole in the middle of the road, 9 m half across: no room on the asphalt - over the grass, on the right
    npc::PassRound h = pass_round(lane, hw, 0.0f, 9.0f, road, npc::kOffRoad, npc::kHoleClear);
    REQUIRE(h.ok);
    REQUIRE(h.lat > 0.0f);
    REQUIRE(h.off_road);
    REQUIRE(h.lat - hw >= 9.0f + npc::kHoleClear - 1e-3f);        // clear of it
    // ... with a wall on the right: the other side
    npc::PassRound l = pass_round(lane, hw, 0.0f, 9.0f, road, npc::kOffRoad, npc::kHoleClear, [](float lat) { return lat < 0.0f; });
    REQUIRE(l.ok);
    REQUIRE(l.lat < 0.0f);
    // ... walls on both sides, or a hole wider than a car may leave the road: no way round
    REQUIRE(!pass_round(lane, hw, 0.0f, 9.0f, road, npc::kOffRoad, npc::kHoleClear, [](float) { return false; }).ok);
    REQUIRE(!pass_round(lane, hw, 0.0f, 20.0f, road, npc::kOffRoad, npc::kHoleClear).ok);
    // a hole beside the road that does not reach the car's strip: nothing to do
    npc::PassRound n = pass_round(lane, hw, -12.0f, 5.0f, road, npc::kOffRoad, npc::kHoleClear);
    REQUIRE(n.ok);
    REQUIRE(n.lat == lane);
    // a hole toward the right edge: left of it is nearer
    npc::PassRound e = pass_round(lane, hw, 5.0f, 5.0f, road, npc::kOffRoad, npc::kHoleClear);
    REQUIRE(e.ok);
    REQUIRE(e.lat < 0.0f);
}

TEST_CASE("the traffic goes round a hole in the road over the grass, and not through it", "[security][hole]") {
    npc::World w;
    w.set_road(ring_road());
    w.populate(3, 0);
    const int car = w.add_car(100.0f, 1, 18.0f);
    REQUIRE(car >= 0);
    // a hole on the centre line 250 m on, 9 m half across (a bomb's): wider than the asphalt
    glm::vec3 hp; glm::vec2 hd;
    REQUIRE(ring_road().at(350.0f, hp, hd));
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 9.0f; hole.hole = true;
    float nearest = 1e9f; bool past = false;
    for (float t = 0.0f; t < 150.0f && !past; t += 0.05f) {
        w.set_obstacles({ hole });
        w.update(0.05f);
        const npc::View& v = w.state()[size_t(car)];
        nearest = std::min(nearest, glm::distance(glm::vec2(v.pos.x, v.pos.z), glm::vec2(hp.x, hp.z)));
        past = glm::dot(glm::vec2(v.pos.x - hp.x, v.pos.z - hp.z), hd) > 30.0f;
    }
    REQUIRE(past);                              // it got by
    REQUIRE(nearest > 9.0f + 0.9f);             // its middle never nearer than the hole's edge and most of its own half width
    // ... and is back in its lane a while later
    run(w, 25.0f);
    glm::vec3 q; glm::vec2 qd; float best = 1e9f;
    const npc::View& v = w.state()[size_t(car)];
    for (float s = 0.0f; s < 2000.0f; s += 1.0f) { ring_road().at(s, q, qd); best = std::min(best, glm::distance(glm::vec2(q.x, q.z), glm::vec2(v.pos.x, v.pos.z))); }
    REQUIRE(best < 3.2f);
}

TEST_CASE("a police car answers a call: siren on the way, lights at the scene, then on patrol again", "[security][police]") {
    npc::World w;
    w.set_road(ring_road());
    w.populate(3, 0);
    const int car = w.add_car(100.0f, 1, 19.0f, npc::kCarPolice);
    REQUIRE(car >= 0);
    std::vector<npc::World::PoliceUnit> u;
    w.police_units(u);
    REQUIRE(u.size() == 1);
    REQUIRE(u[0].state == 0);
    glm::vec3 hp; glm::vec2 hd;
    REQUIRE(ring_road().at(500.0f, hp, hd));
    REQUIRE(!w.police_send(car, glm::vec3(40.0f, 0.0f, 9000.0f), 20.0f, 30.0f));      // nowhere near its road
    REQUIRE(w.police_send(car, hp, 20.0f, 35.0f));
    run(w, 1.0f);
    REQUIRE((w.state()[size_t(car)].style & npc::kCarSiren) != 0);
    bool on_scene = false;
    for (float t = 0.0f; t < 120.0f && !on_scene; t += 0.05f) { w.update(0.05f); w.police_units(u); on_scene = u[0].state == 2; }
    REQUIRE(on_scene);
    const npc::View& v = w.state()[size_t(car)];
    REQUIRE((v.style & npc::kCarSiren) == 0);
    REQUIRE((v.style & npc::kCarLights) != 0);
    const float d = glm::distance(glm::vec2(v.pos.x, v.pos.z), glm::vec2(hp.x, hp.z));
    REQUIRE(d > 28.0f);                         // clear of the place
    REQUIRE(d < 45.0f);
    run(w, 40.0f);
    w.police_units(u);
    REQUIRE(u[0].state == 0);
    REQUIRE((w.state()[size_t(car)].style & npc::kCarLights) == 0);
    REQUIRE(std::abs(w.state()[size_t(car)].speed) > 3.0f);      // it drives on
}

TEST_CASE("a police car called to a place behind it turns round in the road", "[security][police]") {
    npc::World w;
    w.set_road(ring_road());
    w.populate(3, 0);
    const int car = w.add_car(600.0f, 1, 19.0f, npc::kCarPolice);
    glm::vec3 hp; glm::vec2 hd;
    REQUIRE(ring_road().at(300.0f, hp, hd));
    REQUIRE(w.police_send(car, hp, 10.0f, 35.0f));
    std::vector<npc::World::PoliceUnit> u;
    bool on_scene = false;
    for (float t = 0.0f; t < 180.0f && !on_scene; t += 0.05f) { w.update(0.05f); w.police_units(u); on_scene = u[0].state == 2; }
    REQUIRE(on_scene);
    const npc::View& v = w.state()[size_t(car)];
    // it came the short way: it stands on the far side of the place from where it started (s > 300)
    REQUIRE(glm::dot(glm::vec2(v.pos.x - hp.x, v.pos.z - hp.z), hd) > 20.0f);
}

// ---------------------------------------------------------------------------------- a car's ride
TEST_CASE("a car's ride: slowly it follows the ground, fast over a rim it leaves it and lands on its springs", "[security][ride]") {
    using npc::AxleRide;
    using npc::ride_step;
    // the ground along the way: flat, a rim 1.2 m high over 3 m up, then a 4 m deep bowl falling away over 4 m
    const auto ground = [](float x) {
        if (x < 20.0f) return 0.0f;
        if (x < 23.0f) return 1.2f * (x - 20.0f) / 3.0f;
        if (x < 27.0f) return 1.2f - 5.2f * (x - 23.0f) / 4.0f;
        return -4.0f;
    };
    const float dt = 1.0f / 60.0f;
    // at a walk (0.5 m/s): never in the air, never far from the ground
    {
        AxleRide a; float worst = 0.0f; bool flew = false;
        for (float x = 0.0f; x < 40.0f; x += 0.5f * dt) { ride_step(a, ground(x), dt); worst = std::max(worst, std::abs(a.y - ground(x))); flew |= a.air; }
        REQUIRE(!flew);
        REQUIRE(worst < 0.14f);
    }
    // at 20 m/s: thrown up by the rim, in the air over the bowl, down on the floor beyond with a bump
    {
        AxleRide a; float air_t = 0.0f, high = 0.0f, land_v = 0.0f; bool landed = false; float min_x = 0.0f;
        for (float x = 0.0f; x < 80.0f; x += 20.0f * dt) {
            const float sus = ride_step(a, ground(x), dt);
            REQUIRE(sus >= -0.1101f);
            REQUIRE(sus <= 0.1301f);
            REQUIRE(a.y >= ground(x) - 0.1101f);                 // never through the ground
            if (a.air) { air_t += dt; high = std::max(high, a.y - ground(x)); }
            if (a.landed) { landed = true; land_v = std::max(land_v, a.land_v); }
            min_x = std::min(min_x, a.y - ground(x));
        }
        REQUIRE(landed);
        REQUIRE(air_t > 0.4f);                                    // a real flight
        REQUIRE(high > 1.0f);
        REQUIRE(land_v > 3.0f);
        REQUIRE(std::abs(a.y - (-4.0f)) < 0.03f);                 // at rest again at the end
        REQUIRE(!a.air);
    }
    // put somewhere else: no flight from the jump
    {
        AxleRide a;
        ride_step(a, 0.0f, dt);
        ride_step(a, 30.0f, dt, npc::RideTune(), true);
        REQUIRE(a.y == 30.0f);
        REQUIRE(!a.air);
    }
}

// A step met in one frame is not a slope (2026-12-03): commuters flew 1.5 m high off the lip of every bridge's deck.
TEST_CASE("a car's ride: a step in the ground met at speed lifts the body by its height, it does not throw it", "[security][ride]") {
    using npc::AxleRide;
    using npc::ride_step;
    const float dt = 1.0f / 60.0f;
    for (float step : { 0.15f, 0.3f, 0.45f }) {
        for (float v : { 13.0f, 25.0f }) {
            AxleRide a; float high = 0.0f, air_t = 0.0f;
            npc::RideTune T; T.throw_max = std::min(6.0f, 0.35f * v);
            for (float x = 0.0f; x < 60.0f; x += v * dt) {
                const float g = x < 20.0f ? 0.0f : step;
                ride_step(a, g, dt, T);
                REQUIRE(a.y >= g - 0.1101f);
                if (a.air) { air_t += dt; high = std::max(high, a.y - g); }
            }
            REQUIRE(high < 0.30f);                 // (it was 1.1 m and more)
            REQUIRE(air_t < 0.35f);
            REQUIRE(std::abs(a.y - step) < 0.03f);
        }
    }
}

// ---------------------------------------------------------------------------------- a crater
TEST_CASE("a crater's shape: a floor, a wall, a raised rim, nothing beyond its reach", "[security][crater]") {
    const CraterDims c = crater_dims(2.3f);                       // an aircraft's bomb
    REQUIRE(std::abs(c.rc - 7.92f) < 0.01f);
    REQUIRE(std::abs(c.depth - 4.45f) < 0.01f);
    for (float phase : { 0.0f, 1.7f, 4.4f }) {
        REQUIRE(std::abs(crater_delta(0.0f, 0.0f, c, phase) + c.depth) < 1e-3f);      // the floor in the middle
        float lowest = 0.0f, highest = 0.0f, rim_r = 0.0f;
        for (float a = 0.0f; a < 6.28f; a += 0.1f)
            for (float r = 0.0f; r < c.rmax * 1.2f; r += 0.05f) {
                const float d = crater_delta(r * std::cos(a), r * std::sin(a), c, phase);
                lowest = std::min(lowest, d);
                if (d > highest) { highest = d; rim_r = r; }
                if (r >= c.rmax) REQUIRE(d == 0.0f);
                if (r > c.rmax - 0.06f) REQUIRE(std::abs(d) < 0.02f);                    // it meets the ground without a step
                if (r < 0.3f * c.rc) REQUIRE(d < -0.9f * c.depth);                      // the floor
            }
        REQUIRE(lowest >= -c.depth - 1e-3f);
        REQUIRE(highest > 0.85f * c.rim);
        REQUIRE(highest <= c.rim + 1e-3f);
        REQUIRE(rim_r > 0.8f * c.rc);
        REQUIRE(rim_r < 1.3f * c.rc);
    }
    // deep enough to be a hole no car is driven through
    REQUIRE(c.depth > npc::kHoleMinDepth);
}

TEST_CASE("the shaders' crater list: the nearest ones, each keeping its slot", "[security][crater]") {
    std::vector<CraterRec> all;
    for (int i = 0; i < 40; ++i) { CraterRec c; c.pos = glm::vec3(100.0f * float(i), 0.0f, 0.0f); c.rc = 5.0f; c.depth = 3.0f; c.id = uint32_t(i + 1); all.push_back(c); }
    std::vector<glm::vec4> slots; std::vector<uint32_t> ids;
    REQUIRE(crater_slots(all, glm::vec3(0.0f), slots, ids, 8) == 8);
    REQUIRE(slots.size() == 8);
    for (int s = 0; s < 8; ++s) { REQUIRE(ids[size_t(s)] >= 1u); REQUIRE(ids[size_t(s)] <= 8u); }
    const std::vector<uint32_t> before = ids;
    // nothing moved: nothing changes
    REQUIRE(crater_slots(all, glm::vec3(0.0f), slots, ids, 8) == 0);
    // the eye moves on: one crater leaves, one comes - the other seven stay in their slots
    const int ch = crater_slots(all, glm::vec3(449.0f, 0.0f, 0.0f), slots, ids, 8);
    REQUIRE(ch == 2);                                             // (a slot emptied, and filled again)
    int same = 0;
    for (int s = 0; s < 8; ++s) same += ids[size_t(s)] == before[size_t(s)] ? 1 : 0;
    REQUIRE(same == 7);
    // the list written and read again: only the stored ones
    all[3].stored = true; all[7].stored = true;
    const std::string path = "test_craters_list.txt";
    REQUIRE(crater_list_save(path, all) == 2);
    std::vector<CraterRec> back; uint32_t next = 1;
    REQUIRE(crater_list_load(path, back, next) == 2);
    REQUIRE(back[0].pos.x == 300.0f);
    REQUIRE(back[1].pos.x == 700.0f);
    REQUIRE(back[1].stored);
    std::remove(path.c_str());
}

// ---------------------------------------------------------------------------------- the police off the course, turning round
namespace {
const float kRingR = 2000.0f / 6.2831853f;
float off_ring(glm::vec3 p) { return std::abs(glm::distance(glm::vec2(p.x, p.z), glm::vec2(40.0f + kRingR, 0.0f)) - kRingR); }
// The ring as the course, and a side road 300 m long that leaves it at s = 400 straight outward.
std::vector<npc::RoadGraph::LineIn> ring_and_side(glm::vec3& side_end) {
    std::vector<npc::RoadGraph::LineIn> lines(2);
    glm::vec3 p; glm::vec2 d;
    for (float s = 0.0f; s < 2000.0f; s += 10.0f) { ring_road().at(s, p, d); lines[0].pts.push_back(p); }
    lines[0].closed = true; lines[0].lane = 1.9f; lines[0].half_w = 5.5f;
    ring_road().at(400.0f, p, d);
    const glm::vec3 out(-d.y, 0.0f, d.x);          // right of the driving direction: away from the ring's middle... or toward it
    const glm::vec3 mid(40.0f + kRingR, 0.0f, 0.0f);
    const glm::vec3 o = glm::dot(out, p - mid) > 0.0f ? out : -out;
    for (float t = 0.0f; t <= 300.0f; t += 10.0f) lines[1].pts.push_back(p + o * t);
    lines[1].lane = 1.4f; lines[1].half_w = 3.6f;
    side_end = lines[1].pts.back();
    return lines;
}
}  // namespace

TEST_CASE("a police car answers a call on a side road: it leaves the course, stands there, and drives back to its beat", "[security][police][route]") {
    npc::World w;
    w.set_road(ring_road());
    glm::vec3 end;
    w.set_road_lines(ring_and_side(end));
    w.populate(3, 0);
    const int car = w.add_car(100.0f, 1, 19.0f, npc::kCarPolice);
    REQUIRE(car >= 0);
    const glm::vec3 place = end - glm::normalize(end - glm::vec3(40.0f + kRingR, 0.0f, 0.0f)) * 40.0f;       // on the side road, 260 m out
    REQUIRE(w.police_send(car, place, 15.0f, 20.0f));
    std::vector<npc::World::PoliceUnit> u;
    bool on_scene = false; float t = 0.0f;
    for (; t < 240.0f && !on_scene; t += 0.05f) { w.update(0.05f); w.police_units(u); on_scene = u[0].state == 2; }
    const npc::View v = w.state()[size_t(car)];
    INFO("after " << t << " s at (" << v.pos.x << ", " << v.pos.z << "), " << off_ring(v.pos) << " m off the ring, " << glm::distance(v.pos, place) << " m from the place");
    REQUIRE(on_scene);
    REQUIRE(off_ring(v.pos) > 150.0f);                       // far up the side road
    REQUIRE(glm::distance(v.pos, place) < 60.0f);
    REQUIRE((v.style & npc::kCarLights) != 0);
    // ... and afterwards back on the course, on patrol
    bool back = false; float tb = 0.0f;
    for (; tb < 300.0f && !back; tb += 0.05f) {
        w.update(0.05f); w.police_units(u);
        const npc::View& b = w.state()[size_t(car)];
        back = u[0].state == 0 && off_ring(b.pos) < 4.0f && std::abs(b.speed) > 5.0f;
    }
    const npc::View b = w.state()[size_t(car)];
    INFO("back after " << tb << " s: (" << b.pos.x << ", " << b.pos.z << "), " << off_ring(b.pos) << " m off the ring, state " << int(u[0].state));
    REQUIRE(back);
    REQUIRE(w.sane());
}

TEST_CASE("a police car on a call passes a standing queue on a side road - the other lane or the verge, through nobody", "[security][police][route][queue]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    w.set_road(ring_road());
    glm::vec3 end;
    w.set_road_lines(ring_and_side(end));
    w.populate(3, 0);
    const int car = w.add_car(100.0f, 1, 19.0f, npc::kCarPolice);
    REQUIRE(car >= 0);
    glm::vec3 p0; glm::vec2 d0;
    ring_road().at(400.0f, p0, d0);
    const glm::vec3 along = glm::normalize(end - p0), right(-along.z, 0.0f, along.x);
    const glm::vec3 place = end - along * 40.0f;            // 260 m out
    // twelve cars stand in the outbound lane from 110 m to 190 m out
    std::vector<npc::VBox> queue;
    for (int k = 0; k < 12; ++k) queue.push_back(npc::vs_box(npc::vs_key(npc::VSys::Commute, 5000u + uint32_t(k)), p0 + along * (110.0f + 7.0f * float(k)) + right * 1.4f, std::atan2(along.x, -along.z), 2.2f, 0.95f, 0.0f));
    REQUIRE(w.police_send(car, place, 15.0f, 20.0f));
    std::vector<npc::World::PoliceUnit> u;
    bool on_scene = false; float t = 0.0f, closest = 1e9f, furthest_out = 0.0f;
    for (; t < 300.0f && !on_scene; t += 0.05f) {
        for (const npc::VBox& b : queue) space.put(b);
        w.update(0.05f); w.police_units(u); on_scene = u[0].state == 2;
        const npc::View& v = w.state()[size_t(car)];
        for (const npc::VBox& b : queue) closest = std::min(closest, glm::distance(glm::vec2(v.pos.x, v.pos.z), b.c));
        const float out = glm::dot(v.pos - p0, along);
        if (out > 100.0f && out < 200.0f) furthest_out = std::max(furthest_out, std::abs(glm::dot(v.pos - p0, right) - 1.4f));
    }
    const npc::View v = w.state()[size_t(car)];
    INFO("after " << t << " s at " << glm::dot(v.pos - p0, along) << " m out, " << glm::distance(v.pos, place) << " m from the place; nearest a queued car " << closest << " m, furthest from its lane beside the queue " << furthest_out << " m");
    REQUIRE(on_scene);
    REQUIRE(glm::distance(v.pos, place) < 60.0f);           // past the queue, at the place
    REQUIRE(closest > 1.9f);                                // through nobody (two half widths)
    REQUIRE(furthest_out > 2.0f);                           // it left its lane to pass
    REQUIRE(w.sane());
}

TEST_CASE("a police car called to a place off every road parks at the nearest road point", "[security][police][route]") {
    npc::World w;
    w.set_road(ring_road());
    glm::vec3 end;
    w.set_road_lines(ring_and_side(end));
    w.populate(3, 0);
    const int car = w.add_car(100.0f, 1, 19.0f, npc::kCarPolice);
    // 45 m beside the side road's far end: no road goes there
    const glm::vec3 along = glm::normalize(end - glm::vec3(40.0f + kRingR, 0.0f, 0.0f));
    const glm::vec3 place = end - along * 60.0f + glm::vec3(-along.z, 0.0f, along.x) * 45.0f;
    REQUIRE(w.police_send(car, place, 15.0f, 20.0f));
    std::vector<npc::World::PoliceUnit> u;
    bool on_scene = false;
    for (float t = 0.0f; t < 240.0f && !on_scene; t += 0.05f) { w.update(0.05f); w.police_units(u); on_scene = u[0].state == 2; }
    const npc::View v = w.state()[size_t(car)];
    INFO("at (" << v.pos.x << ", " << v.pos.z << "), " << glm::distance(v.pos, place) << " m from the place");
    REQUIRE(on_scene);
    REQUIRE(off_ring(v.pos) > 150.0f);
    REQUIRE(glm::distance(v.pos, place) < 90.0f);            // on the road beside it
    REQUIRE(glm::distance(v.pos, place) > 30.0f);            // ... not driven over the grass to it
}

TEST_CASE("the traffic turns round in three moves at a hole with no way round, within the road's width", "[security][hole][turn]") {
    npc::World w;
    w.set_road(ring_road());
    w.set_solid([](glm::vec3, float) { return true; });      // (walls along both sides: nothing off the asphalt)
    w.populate(3, 0);
    const int car = w.add_car(100.0f, 1, 18.0f);
    REQUIRE(car >= 0);
    glm::vec3 hp; glm::vec2 hd;
    REQUIRE(ring_road().at(350.0f, hp, hd));
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 9.0f; hole.hole = true;
    float nearest = 1e9f, furthest_off = 0.0f, turned_at = -1.0f, stood_at = -1.0f;
    for (float t = 0.0f; t < 110.0f; t += 0.05f) {
        w.set_obstacles({ hole });
        w.update(0.05f);
        const npc::View& v = w.state()[size_t(car)];
        if (v.hidden) continue;
        nearest = std::min(nearest, glm::distance(glm::vec2(v.pos.x, v.pos.z), glm::vec2(hp.x, hp.z)));
        furthest_off = std::max(furthest_off, off_ring(v.pos));
        if (stood_at < 0.0f && t > 5.0f && std::abs(v.speed) < 0.2f) stood_at = t;
        glm::vec3 q; glm::vec2 qd; ring_road().at(std::max(0.0f, 350.0f - glm::distance(v.pos, hp)), q, qd);
        const float heading = glm::dot(glm::vec2(std::sin(v.yaw), -std::cos(v.yaw)), qd);
        if (turned_at < 0.0f && heading < -0.9f && std::abs(v.speed) > 4.0f) turned_at = t;
    }
    INFO("stood at " << stood_at << " s, drove back at " << turned_at << " s; nearest the hole's middle " << nearest << " m, furthest off the centre line " << furthest_off << " m");
    REQUIRE(stood_at > 0.0f);
    REQUIRE(turned_at > stood_at + 15.0f);                    // it waited first
    REQUIRE(turned_at < stood_at + 75.0f);                    // ... and not for ever
    REQUIRE(nearest > 9.0f + 0.9f);
    REQUIRE(furthest_off < 5.5f);                             // its middle never off the asphalt
    REQUIRE(w.sane());
}
