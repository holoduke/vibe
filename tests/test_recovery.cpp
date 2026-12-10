// The owner's list of 2026-12-05 (npc/works.h recovery trucks, works vehicles passing a queue, engine/car_engine.h,
// npc/car_kinds.h jeeps and the recovery truck's look, npc/npc.h desk_aim).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "engine/car_engine.h"
#include "npc/car_kinds.h"
#include "npc/npc.h"
#include "npc/works.h"
#include "npc/vehicle_space.h"

using namespace vibe;

namespace {
float engine_at(float kmh, float tough = 1.0f) { const float c = car_engine::crush_of(kmh / 3.6f, tough); return car_engine::health(c, c); }
}  // namespace

TEST_CASE("the engine: a 30 km/h hit leaves it running, a 60 km/h one stops it or leaves it rough", "[car_engine]") {
    for (float k = 0.0f; k <= 100.0f; k += 5.0f) std::printf("engine after a %3.0f km/h front hit: %3.0f %%\n", double(k), double(100.0f * engine_at(k)));
    CHECK(engine_at(30.0f) > car_engine::kSmoke);             // (runs, not even smoking)
    CHECK(engine_at(40.0f) > car_engine::kSmoke);
    CHECK(engine_at(45.0f) > car_engine::kDead);
    CHECK(engine_at(50.0f) > car_engine::kDead);
    CHECK(engine_at(60.0f) < 0.3f);                           // (stopped, or rough)
    CHECK(engine_at(90.0f) < car_engine::kDead);
    // two hits of 30 km/h in the same place: running, smoking
    const float two = 2.0f * car_engine::crush_of(30.0f / 3.6f);
    CHECK(car_engine::health(two, two) > car_engine::kDead);
    // never better for a harder hit
    for (float k = 5.0f; k <= 100.0f; k += 5.0f) CHECK(engine_at(k) <= engine_at(k - 5.0f) + 1e-6f);
    // the jeep is tougher: 60 km/h and it runs
    CHECK(engine_at(60.0f, 1.4f) > car_engine::kDead);
}

TEST_CASE("the jeeps are a third of the SUVs; the recovery truck's look is its own", "[car_kinds]") {
    int suv = 0, jeep = 0, tow = 0;
    for (int look = 0; look < 21 * npc::kCarKinds; ++look) {
        const uint8_t l = uint8_t(look);
        const int show = npc::car_show_kind(l);
        CHECK(npc::car_wire_kind(show) == npc::car_kind(l));      // (on the wire it is what the NPC engine knows)
        suv += npc::car_kind(l) == npc::kSuv;
        jeep += show == npc::kJeep;
        tow += show == npc::kTow;
        // the traffic never makes a recovery truck out of a look
        CHECK(npc::car_show_kind(npc::car_look(npc::kTruck, l)) != npc::kTow);
        if (npc::car_kind(l) == npc::kSuv) { CHECK(npc::car_show_kind(npc::car_look_jeep(l)) == npc::kJeep); CHECK(npc::car_kind(npc::car_look_jeep(l)) == npc::kSuv); }
    }
    CHECK(jeep * 3 == suv);
    CHECK(tow == 1);
    CHECK(npc::car_show_kind(npc::kTowLook) == npc::kTow);
    CHECK(npc::car_kind(npc::kTowLook) == npc::kTruck);
}

TEST_CASE("a man at a desk: his hands on its top before him", "[npc][desk]") {
    const glm::vec3 seat(10.0f, 0.45f, 20.0f);
    for (float yaw : { 0.0f, 1.2f, -2.5f }) {
        const glm::vec3 a = npc::desk_aim(seat, yaw);
        const glm::vec2 f(std::sin(yaw), -std::cos(yaw)), d(a.x - seat.x, a.z - seat.z);
        CHECK(std::abs(glm::dot(d, f) - npc::kDeskReach) < 1e-4f);
        CHECK(std::abs(d.x * f.y - d.y * f.x) < 1e-4f);           // (straight before him)
        CHECK(a.y > seat.y);
    }
}

TEST_CASE("the recovery truck's bed: level on the chassis, tilted with its tail on the road", "[works][tow]") {
    const npc::Works::BedPose a = npc::Works::tow_bed(0.0f), b = npc::Works::tow_bed(1.0f);
    CHECK(std::abs(a.slope) < 1e-5f);
    CHECK(std::abs(a.tail_h - 1.30f) < 1e-4f);
    CHECK(b.tail_h < 0.1f);
    CHECK(b.tail_along < a.tail_along - 0.5f);
    // (its front stays on the sub-frame's height when tilted)
    CHECK(std::abs(b.tail_h + npc::Works::kBedLen * std::sin(b.slope) - 1.30f) < 0.03f);
    // in between: no jumps
    for (float t = 0.0f; t < 1.0f; t += 0.01f) {
        const npc::Works::BedPose p = npc::Works::tow_bed(t), q = npc::Works::tow_bed(t + 0.01f);
        CHECK(std::abs(p.tail_h - q.tail_h) < 0.05f);
        CHECK(std::abs(p.tail_along - q.tail_along) < 0.05f);
    }
}

namespace {
// test_works.cpp's depot: a road north-south at x = 100, a side road west at z = 300 to the gate; two recovery bays.
void depot(npc::Works& w, npc::VehicleSpace& space, int teams) {
    npc::WorksSite s;
    for (int k = 0; k < 6; ++k) s.bays.push_back(glm::vec4(20.0f - 6.0f * float(k), 0.0f, 318.0f, 0.0f));
    s.tow_bays = { glm::vec4(-20.0f, 0.0f, 312.0f, 0.0f), glm::vec4(-26.0f, 0.0f, 312.0f, 0.0f) };
    s.gate = glm::vec3(38.0f, 0.0f, 300.0f);
    s.road = glm::vec3(52.0f, 0.0f, 300.0f);
    s.yard = glm::vec4(-40.0f, 270.0f, 38.0f, 330.0f);
    REQUIRE(w.set_site(s));
    std::vector<npc::RoadGraph::LineIn> lines(2);
    for (float z = -200.0f; z <= 1600.0f; z += 25.0f) lines[0].pts.push_back(glm::vec3(100.0f, 0.0f, z));
    lines[0].lane = 1.9f; lines[0].half_w = 5.5f;
    for (float x = 93.0f; x >= 40.0f; x -= 5.0f) lines[1].pts.push_back(glm::vec3(x, 0.0f, 300.0f));
    lines[1].lane = 1.5f; lines[1].half_w = 3.0f;
    w.set_roads(lines);
    w.set_space(&space);
    w.set_pace(4.0f);
    w.populate(teams);
}
// vehicles in each other (not a man at his own vehicle; not the recovery truck and the wreck on its own winch)
int overlaps(const npc::VehicleSpace& space, float t) {
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    space.overlaps(&pairs);
    pairs.erase(std::remove_if(pairs.begin(), pairs.end(), [](const std::pair<uint32_t, uint32_t>& pr) {
        const npc::VSys a = npc::vs_sys(pr.first), b = npc::vs_sys(pr.second);
        if (a == npc::VSys::People || b == npc::VSys::People) return true;
        if ((a == npc::VSys::Hazard && b == npc::VSys::Works) || (a == npc::VSys::Works && b == npc::VSys::Hazard)) return true;
        if (a == npc::VSys::Works && b == npc::VSys::Works) { const uint32_t i = npc::vs_index(pr.first), j = npc::vs_index(pr.second); return (i >= 100 && i < 140) && (j >= 100 && j < 140) && (i % 20) == (j % 20); }
        return false; }), pairs.end());
    for (const auto& pr : pairs) std::printf("overlap at %.1f s: %s / %s\n", double(t), npc::VehicleSpace::name(pr.first).c_str(), npc::VehicleSpace::name(pr.second).c_str());
    return int(pairs.size());
}
}  // namespace

TEST_CASE("a recovery truck: out to a wreck in the lane, past it, backs up, winches it up, home - the road open", "[works][tow]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 0);
    const glm::vec3 wreck(98.1f, 0.0f, 800.0f);
    const float wyaw = 3.14159265f;                                 // (it faced up the lane, +z)
    const uint32_t wkey = npc::vs_key(npc::VSys::Commute, 5);
    space.put(npc::vs_box(wkey, wreck, wyaw, 2.35f, 1.02f, 0.0f, npc::kVsParked));
    bool taken = false, gone = false; int ov = 0; float t_taken = -1.0f, t_gone = -1.0f, rep = 0.0f;
    float bed_most = 0.0f, pitch_most = 0.0f;
    std::vector<npc::Works::Tow> tows;
    float t = 0.0f;
    for (; t < 3000.0f && !gone; t += 0.1f) {
        if (!taken && (rep -= 0.1f) <= 0.0f) { rep = 1.0f; REQUIRE(w.report_wreck(77u, wreck, wyaw, 2.35f, 1.02f, uint8_t(npc::kSaloon)) != 0); }
        w.update(0.1f);
        for (const npc::Works::Event& e : w.take_events()) {
            if (e.what == npc::Works::Event::WreckTaken) { CHECK(e.hole == 77u); taken = true; t_taken = t; space.drop(wkey); }
            if (e.what == npc::Works::Event::WreckGone) { CHECK(e.hole == 77u); gone = true; t_gone = t; }
        }
        w.tows(tows);
        for (const auto& u : tows) { bed_most = std::max(bed_most, u.bed); if (u.carrying) pitch_most = std::max(pitch_most, std::abs(u.wpitch)); }
        ov = std::max(ov, overlaps(space, t));
    }
    INFO(w.take_log());
    INFO(w.describe());
    std::printf("recovery truck: the wreck on its winch %.0f s after it was reported, back in its bay with it %.0f s after\n", double(t_taken), double(t_gone));
    CHECK(taken);
    CHECK(gone);
    CHECK(w.towed() == 1);
    CHECK(ov == 0);
    CHECK(bed_most > 0.99f);
    CHECK(pitch_most > 0.15f);                                     // (it went up the tilted bed)
    CHECK(w.gave_up() == 0);
    REQUIRE(tows.size() == 2);
    CHECK(tows[0].car.parked);
    CHECK(!tows[0].carrying);
    CHECK(glm::distance(tows[0].car.pos, glm::vec3(-20.0f, 0.0f, 312.0f)) < 0.6f);
    CHECK(tows[1].car.parked);
    // what a client is sent holds the trucks
    std::vector<uint8_t> m; w.serialize(m);
    npc::Works copy; REQUIRE(copy.apply(m.data(), m.size()));
    std::vector<npc::Works::Tow> ct; copy.update(1.0f); copy.tows(ct);
    REQUIRE(ct.size() == 2);
    CHECK(glm::distance(ct[0].car.pos, tows[0].car.pos) < 0.5f);
}

TEST_CASE("a recovery truck: a wreck that goes by other means calls it home; a taken truck comes back unseen", "[works][tow]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 1);
    REQUIRE(w.can_take(2 * npc::Works::kTeams));
    for (int i = 0; i < 300; ++i) {      // (the game tells of it every second while it stands)
        if (i % 10 == 0) REQUIRE(w.report_wreck(9u, glm::vec3(98.1f, 0.0f, 900.0f), 3.14159265f, 2.35f, 1.02f, 0) != 0);
        w.update(0.1f);
    }
    std::vector<npc::Works::Tow> tows; w.tows(tows);
    REQUIRE(tows.size() == 2);
    CHECK(tows[0].phase == npc::Works::TowPhase::Out);
    CHECK(!w.can_take(2 * npc::Works::kTeams));                    // (out on a job: not to be taken)
    w.cancel_wreck(9u);
    for (int i = 0; i < 6000 && !(tows[0].car.parked && tows[0].phase == npc::Works::TowPhase::Ready); ++i) { w.update(0.1f); w.tows(tows); }
    INFO(w.take_log());
    CHECK(tows[0].car.parked);
    CHECK(w.towed() == 0);
    // the second truck and a team's tipper taken by players: gone, back after kTakenBack
    REQUIRE(w.take(2 * npc::Works::kTeams + 1));
    REQUIRE(w.take(0));
    w.tows(tows); CHECK(tows[1].car.gone);
    std::vector<npc::Works::Unit> u; w.units(u); CHECK(u[0].car[npc::Works::Tipper].gone);
    CHECK(!w.can_take(0));
    for (int i = 0; i < int((npc::Works::kTakenBack + 10.0f) / 0.1f); ++i) w.update(0.1f);
    w.tows(tows); w.units(u);
    CHECK(!tows[1].car.gone);
    CHECK(!u[0].car[npc::Works::Tipper].gone);
}

TEST_CASE("works vehicles on their way to a job pass a queue that stands in their lane", "[works][pass]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 1);
    // a queue of six cars that stand in the southbound lane 120..160 m before the hole (they wait for nothing the
    // team can see - in the game they would make way; here they stand: the team must go round them)
    for (int k = 0; k < 6; ++k) space.put(npc::vs_box(npc::vs_key(npc::VSys::Traffic, uint32_t(k)), glm::vec3(98.1f, 0.0f, 640.0f + 7.0f * float(k)), 3.14159265f, 2.35f, 1.02f, 0.0f, 0));
    const glm::vec3 hole(98.1f, 0.0f, 820.0f);
    REQUIRE(w.report(hole, 4.0f, 3, 3) != 0);
    space.put(npc::vs_box(npc::vs_key(npc::VSys::Hazard, 3u), hole, 0.0f, 3.4f, 3.4f, 0.0f, npc::kVsParked));
    int ov = 0, repaired = 0; bool siren = false;
    for (float t = 0.0f; t < 4000.0f && repaired == 0; t += 0.1f) {
        w.update(0.1f);
        for (const npc::Works::Event& e : w.take_events()) if (e.what == npc::Works::Event::Repaired) { ++repaired; space.drop(npc::vs_key(npc::VSys::Hazard, e.hole)); }
        for (int v = 0; v < npc::Works::kVehicles; ++v) if (const npc::VBox* b = space.get(npc::vs_key(npc::VSys::Works, uint32_t(v)))) siren = siren || (b->flags & npc::kVsSiren);
        ov = std::max(ov, overlaps(space, t));
    }
    INFO(w.take_log());
    CHECK(repaired == 1);
    CHECK(siren);                                                   // (the others are told to make way)
    CHECK(ov == 0);
    CHECK(w.gave_up() == 0);
}

TEST_CASE("a recovery truck reaches a wreck on a one-way side lane (the commuters' lanes added to its graph)", "[works][tow]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 0);
    // the main road and the depot's road again, and a one-way loop west off the main road at z = 1000 (in, then back out)
    std::vector<npc::RoadGraph::LineIn> lines(4);
    for (float z = -200.0f; z <= 1600.0f; z += 25.0f) lines[0].pts.push_back(glm::vec3(100.0f, 0.0f, z));
    lines[0].lane = 1.9f; lines[0].half_w = 5.5f;
    for (float x = 93.0f; x >= 40.0f; x -= 5.0f) lines[1].pts.push_back(glm::vec3(x, 0.0f, 300.0f));
    lines[1].lane = 1.5f; lines[1].half_w = 3.0f;
    for (float x = 96.0f; x >= 30.0f; x -= 3.0f) lines[2].pts.push_back(glm::vec3(x, 0.0f, 998.0f));
    for (float x = 30.0f; x <= 96.0f; x += 3.0f) lines[3].pts.push_back(glm::vec3(x, 0.0f, 1004.0f));
    for (int k = 2; k < 4; ++k) { lines[size_t(k)].oneway = true; lines[size_t(k)].lane = 0.0f; lines[size_t(k)].half_w = 2.5f; }
    lines[2].pts.push_back(glm::vec3(27.0f, 0.0f, 1001.0f)); lines[3].pts.insert(lines[3].pts.begin(), glm::vec3(27.0f, 0.0f, 1001.0f));
    w.set_roads(lines);
    const glm::vec3 wreck(70.0f, 0.0f, 998.0f);
    const float wyaw = -1.5707963f;                                 // (it faced west, the lane's way)
    bool taken = false, gone = false; int ov = 0; float rep = 0.0f;
    for (float t = 0.0f; t < 3000.0f && !gone; t += 0.1f) {
        if (!taken && (rep -= 0.1f) <= 0.0f) { rep = 1.0f; REQUIRE(w.report_wreck(5u, wreck, wyaw, 2.35f, 1.02f, 0) != 0); }
        w.update(0.1f);
        for (const npc::Works::Event& e : w.take_events()) { if (e.what == npc::Works::Event::WreckTaken) taken = true; if (e.what == npc::Works::Event::WreckGone) gone = true; }
        ov = std::max(ov, overlaps(space, t));
    }
    INFO(w.take_log());
    CHECK(taken);
    CHECK(gone);
    CHECK(ov == 0);
}

// 2026-12-10 (the owner: "towing must be seen to work"): with a tow yard the truck brings the wreck THERE - by road
// past the yard's drive, backing through the gate - and sets it down in the bay it was given; then home, empty.
TEST_CASE("a recovery truck brings the wreck to the tow yard and sets it down in a free bay", "[works][tow]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 0);
    // the yard south of the side road (z = 300), its drive at x = 70: the gate 14 m from the road, bays 20 m inside it
    const glm::vec3 top(70.0f, 0.0f, 302.0f), gate(70.0f, 0.0f, 314.0f), stand(70.0f, 0.0f, 317.5f);
    const glm::vec4 bay(69.0f, 0.0f, 333.0f, 3.14159265f), bay2(72.2f, 0.0f, 333.0f, 3.14159265f);
    w.set_tow_yard(top, gate, stand);
    w.set_tow_bays({ bay, bay2 });
    const glm::vec3 wreck(98.1f, 0.0f, 800.0f);
    const float wyaw = 3.14159265f;
    const uint32_t wkey = npc::vs_key(npc::VSys::Commute, 5);
    space.put(npc::vs_box(wkey, wreck, wyaw, 2.35f, 1.02f, 0.0f, npc::kVsParked));
    bool taken = false, set = false, gone = false, home = false, in_yard = false; int ov = 0; glm::vec3 at(0.0f); float at_yaw = 0.0f, rep = 0.0f;
    std::vector<npc::Works::Tow> tows;
    float t = 0.0f;
    for (; t < 4000.0f && !home; t += 0.1f) {
        if (!taken && (rep -= 0.1f) <= 0.0f) { rep = 1.0f; REQUIRE(w.report_wreck(77u, wreck, wyaw, 2.35f, 1.02f, uint8_t(npc::kSaloon)) != 0); }
        w.update(0.1f);
        for (const npc::Works::Event& e : w.take_events()) {
            if (e.what == npc::Works::Event::WreckTaken) { taken = true; space.drop(wkey); }
            if (e.what == npc::Works::Event::WreckGone) gone = true;
            if (e.what == npc::Works::Event::WreckSet) { CHECK(e.hole == 77u); set = true; at = e.pos; at_yaw = e.yaw; }
        }
        w.tows(tows);
        for (const auto& u : tows) {
            if (u.phase == npc::Works::TowPhase::Set) in_yard = in_yard || glm::distance(glm::vec2(u.car.pos.x, u.car.pos.z), glm::vec2(stand.x, stand.z)) < 2.5f;
            if (set && u.wreck == 0 && u.car.parked) home = true;
        }
        ov = std::max(ov, overlaps(space, t));
    }
    INFO(w.take_log());
    INFO(w.describe());
    CHECK(taken);
    CHECK(in_yard);                                               // (it unloaded standing inside the gate)
    CHECK(set);
    CHECK_FALSE(gone);                                            // (not taken to the depot)
    CHECK(glm::distance(at, glm::vec3(bay)) < 0.01f);             // (the bay nearest first, as given)
    CHECK(std::abs(at_yaw - bay.w) < 0.01f);
    CHECK(home);                                                  // (and the truck is back in its own bay, empty)
    CHECK(w.towed() == 1);
    CHECK(ov == 0);
}

TEST_CASE("a recovery truck with no bay free in the tow yard takes the wreck home to the depot as before", "[works][tow]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 0);
    w.set_tow_yard(glm::vec3(70.0f, 0.0f, 302.0f), glm::vec3(70.0f, 0.0f, 314.0f), glm::vec3(70.0f, 0.0f, 317.5f));
    w.set_tow_bays({});
    const glm::vec3 wreck(98.1f, 0.0f, 800.0f);
    bool taken = false, set = false, gone = false; float rep = 0.0f;
    for (float t = 0.0f; t < 3000.0f && !gone; t += 0.1f) {
        if (!taken && (rep -= 0.1f) <= 0.0f) { rep = 1.0f; REQUIRE(w.report_wreck(78u, wreck, 3.14159265f, 2.35f, 1.02f, uint8_t(npc::kSaloon)) != 0); }
        w.update(0.1f);
        for (const npc::Works::Event& e : w.take_events()) { taken = taken || e.what == npc::Works::Event::WreckTaken; gone = gone || e.what == npc::Works::Event::WreckGone; set = set || e.what == npc::Works::Event::WreckSet; }
    }
    CHECK(gone);
    CHECK_FALSE(set);
}
