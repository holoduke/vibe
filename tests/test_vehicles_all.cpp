// EVERY VEHICLE WITH WHEELS IS DRIVABLE (2026-12-05, the owner: "drive all cars"; docs/ARCHITECTURE.md): the machines'
// drawing (engine/machine_drive.h), the new cars' files (assets/roller, tug, refueller, crashtender), a works team's
// roller taken by a player (npc/works.h), the wire (net_state.h protocol 40, car keys), and the paved places that are no
// road line (engine/soil_tracks.h Paving: no tyre-mark tile there).
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/machine_drive.h"
#include "engine/net/net_state.h"
#include "engine/soil_tracks.h"
#include "npc/car_kinds.h"
#include "npc/vehicle_space.h"
#include "npc/works.h"

using namespace vibe;

namespace {
std::string read_file(const std::string& rel) {
    std::ifstream f(std::string(VIBE_SOURCE_DIR) + "/" + rel, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}
bool exists(const std::string& rel) { return std::ifstream(std::string(VIBE_SOURCE_DIR) + "/" + rel).good(); }
// The numbers after "key": in a car.json (a number or a list of them), as jeep.cpp json_nums reads them.
std::vector<float> nums(const std::string& js, const std::string& key) {
    std::vector<float> out;
    const size_t at = js.find("\"" + key + "\"");
    if (at == std::string::npos) return out;
    size_t p = js.find(':', at) + 1;
    while (p < js.size() && (js[p] == ' ' || js[p] == '\n' || js[p] == '\r')) ++p;
    const bool list = js[p] == '[';
    const size_t end = list ? js.find(']', p) : js.find_first_of(",}\n", p);
    std::stringstream ss(js.substr(list ? p + 1 : p, end - (list ? p + 1 : p)));
    std::string tok;
    while (std::getline(ss, tok, ',')) { try { out.push_back(std::stof(tok)); } catch (...) {} }
    return out;
}
glm::vec3 v3(const std::string& js, const std::string& key) { const auto n = nums(js, key); REQUIRE(n.size() >= 3); return { n[0], n[1], n[2] }; }
}  // namespace

TEST_CASE("machines: the articulation drives the circle the front-steered wheels do; the drawn wheels follow", "[machines][vehicles]") {
    CHECK(machine::artic_angle(0.0f) == 0.0f);
    for (float d : { 0.05f, 0.2f, 0.4f, 0.55f }) {
        const float g = machine::artic_angle(d), L = 2.9f;
        CHECK(std::abs(L / std::tan(d) - 0.5f * L / std::tan(0.5f * g)) < 1e-3f * L / std::tan(d));      // (the same turning circle)
        CHECK(g > d);                                                                                     // (a hinge turns further than a wheel)
        CHECK(machine::artic_angle(-d) == -g);
    }
    // a front wheel steered by d on a level body: drawn turned by g about the pivot, its own steer taken back
    const glm::mat4 B = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 2.0f, -5.0f)) * glm::rotate(glm::mat4(1.0f), 0.7f, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 c(-0.375f, 0.6f, -1.45f);
    const float d = 0.4f, g = machine::artic_angle(d);
    const glm::mat4 m = B * glm::translate(glm::mat4(1.0f), c) * glm::rotate(glm::mat4(1.0f), d, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 f = machine::front_wheel_m(B, m, d, glm::vec3(0.0f), g);
    CHECK(std::abs(machine::wheel_yaw(B, m) - d) < 1e-4f);
    CHECK(std::abs(machine::wheel_yaw(B, f) - g) < 1e-4f);
    const glm::vec3 want = glm::vec3(B * glm::rotate(glm::mat4(1.0f), g, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::vec4(c, 1.0f));
    CHECK(glm::distance(glm::vec3(f[3]), want) < 1e-4f);
    // the front half's frame turns about the pivot, which stays where it is
    const glm::vec3 pv(0.0f, 0.0f, 0.3f);
    CHECK(glm::distance(glm::vec3(machine::artic_m(B, pv, g) * glm::vec4(pv, 1.0f)), glm::vec3(B * glm::vec4(pv, 1.0f))) < 1e-4f);
    // a third axle: the rear wheel moved dz along the body's +z, turning as it does
    const glm::mat4 r = B * glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.5f, 1.45f));
    const glm::mat4 x = machine::extra_axle_m(B, r, 1.35f);
    CHECK(glm::distance(glm::vec3(glm::inverse(B) * x[3]), glm::vec3(1.0f, 0.5f, 2.8f)) < 1e-4f);
    CHECK(std::abs(machine::wheel_yaw(B, x)) < 1e-4f);
}

TEST_CASE("the new drivable vehicles: their files, the seat inside, the ways out outside, wheels on the ground", "[machines][vehicles]") {
    struct Want { const char* dir; bool front; int extra; };
    for (const Want w : { Want{ "roller", true, 0 }, Want{ "tug", false, 0 }, Want{ "refueller", false, 1 }, Want{ "crashtender", false, 1 } }) {
        const std::string dir = std::string("assets/") + w.dir;
        INFO(dir);
        const std::string js = read_file(dir + "/car.json");
        REQUIRE(!js.empty());
        CHECK(exists(dir + "/body.mesh"));
        CHECK(exists(dir + "/wheel.mesh"));
        CHECK(exists(std::string("assets/sounds/engines/") + w.dir + ".txt"));          // (its engine's sound set: jeep.cpp)
        CHECK(exists(dir + "/front.mesh") == w.front);
        CHECK((nums(js, "front_pivot").size() == 3) == w.front);
        CHECK(int(nums(js, "axles_extra").size()) == w.extra);
        const float R = nums(js, "wheel_radius").at(0);
        const glm::vec3 lo = v3(js, "bounds_min"), hi = v3(js, "bounds_max");
        for (const char* k : { "front_left", "front_right", "rear_left", "rear_right" }) {
            const glm::vec3 p = v3(js, k);
            CHECK(std::abs(p.y - R) < 0.05f);                                               // (its middle a radius over the ground)
            CHECK(p.x > lo.x - 0.05f); CHECK(p.x < hi.x + 0.05f);
        }
        CHECK(v3(js, "front_left").z < v3(js, "rear_left").z);                              // (front = -z)
        for (float dz : nums(js, "axles_extra")) { CHECK(dz > 0.5f); CHECK(v3(js, "rear_left").z + dz + R < hi.z + 0.3f); }
        const glm::vec3 seat = v3(js, "seat_driver");
        CHECK(glm::all(glm::greaterThan(seat, lo))); CHECK(glm::all(glm::lessThan(seat, hi)));
        const glm::vec3 hub = v3(js, "steering_hub");
        CHECK(glm::all(glm::greaterThan(hub, lo))); CHECK(glm::all(glm::lessThan(hub, hi)));
        CHECK(v3(js, "exit_left").x < lo.x); CHECK(v3(js, "exit_right").x > hi.x);         // (the ways out beside it)
        CHECK(nums(js, "doors").at(0) == 0.0f);                                              // (no hinged doors of the cars' kind)
        CHECK(nums(js, "toughness").at(0) > 1.0f);
    }
}

TEST_CASE("the airfield's vehicles stand where they stood; every players' car keeps a key of its own", "[vehicles][net]") {
    const std::string sp = read_file("assets/airfield/vehicles.spots");
    std::istringstream ss(sp); std::string line;
    std::map<std::string, int> n;
    std::vector<uint16_t> keys;
    const float olive[3] = { 0.17f, 0.19f, 0.10f }, yellow[3] = { 0.80f, 0.60f, 0.05f }, red[3] = { 0.62f, 0.035f, 0.025f };
    while (std::getline(ss, line)) {
        std::istringstream ls(line); std::string w, kind; float x = 0, y = 0, hd = 0;
        if (!(ls >> w) || w != "car" || !(ls >> kind >> x >> y >> hd)) continue;
        ++n[kind];
        CHECK(std::abs(x) < 600.0f); CHECK(std::abs(y) < 600.0f); CHECK(std::abs(hd) <= 3.15f);
        const std::string dir = "assets/" + kind;
        CHECK(exists(dir + "/car.json"));
        const float* p = kind == "tug" ? yellow : kind == "crashtender" ? red : olive;
        keys.push_back(net::car_key_startup(dir.c_str(), "car.json", p, 0));
    }
    CHECK(n["crashtender"] == 1); CHECK(n["refueller"] == 2); CHECK(n["tug"] == 1); CHECK(n["truck"] == 2);
    // (init_jeep: two alike are told apart by how many came before - car_key_nth)
    std::set<uint16_t> seen;
    for (size_t i = 0; i < keys.size(); ++i) {
        int nth = 0; for (size_t j = 0; j < i; ++j) nth += keys[j] == keys[i] ? 1 : 0;
        CHECK(seen.insert(net::car_key_nth(keys[i], nth)).second);
    }
    // the players' own truck (another paint) is another car
    const float truck_paint[3] = { 0.10f, 0.12f, 0.06f };
    CHECK(seen.count(net::car_key_startup("assets/truck", "car.json", truck_paint, 0)) == 0);
    CHECK(net::kMaxCars >= 40);                                                              // (33 at the start, room to take more)
    CHECK(net::kProtocolVersion >= 40);
}

TEST_CASE("a taken roller goes over the wire as its own kind, under a key of a taken car", "[vehicles][net]") {
    net::NpcCarTaken t;
    t.agent = uint16_t(npc::kMaxViews + 14); t.car = 33; t.kind = uint8_t(npc::kRoller); t.look = 0;
    t.p[0] = 10.0f; t.p[1] = 20.0f; t.p[2] = -30.0f; t.yaw = 0.5f; t.taker = 7;
    CHECK(net::taken_is_sane(t, net::kMaxCars));
    const net::NpcCarTaken u = net::unpack_taken(net::pack_taken(t));
    CHECK(int(u.kind) == npc::kRoller); CHECK(u.car == 33); CHECK(u.agent == t.agent);
    CHECK((net::car_key_taken(u) & 0x8000u) != 0);
    // the other shown kinds stay off the wire; the roller is no kind of the traffic's looks
    net::NpcCarTaken bad = t; bad.kind = uint8_t(npc::kMuscle); CHECK_FALSE(net::taken_is_sane(bad, net::kMaxCars));
    bad.kind = uint8_t(npc::kTow); CHECK_FALSE(net::taken_is_sane(bad, net::kMaxCars));
    CHECK(npc::kRoller > npc::kTow);
    for (int look = 0; look < 256; ++look) CHECK(npc::car_show_kind(uint8_t(look)) != npc::kRoller);
}

namespace {
// test_recovery.cpp's depot: a road north-south at x = 100, a side road west at z = 300 to the gate.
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
}  // namespace

TEST_CASE("a works team's roller taken from its bay: the team waits for a new one, then goes to its job", "[vehicles][works]") {
    npc::Works w; npc::VehicleSpace space;
    depot(w, space, 1);
    const int roller = 2 * npc::Works::kTeams + npc::Works::kTows + 0;
    CHECK(w.can_take(roller));
    CHECK_FALSE(w.can_take(roller + 1));                                     // (no second team)
    REQUIRE(w.take(roller));
    CHECK_FALSE(w.can_take(roller));
    std::vector<npc::Works::Unit> u; w.units(u);
    REQUIRE(u.size() == 1);
    CHECK(u[0].car[npc::Works::Roller].gone);
    CHECK(!u[0].car[npc::Works::Tipper].gone);
    // a hole: the team does not go out without its roller
    REQUIRE(w.report(glm::vec3(98.0f, 0.0f, 700.0f), 4.0f, 3, 1) != 0);
    for (int i = 0; i < 600; ++i) w.update(0.1f);
    w.units(u);
    CHECK(u[0].phase == npc::Works::Phase::Ready);
    // kTakenBack later a new one stands in its bay (nobody looks), and the team goes to the hole
    bool out = false;
    for (int i = 0; i < int((npc::Works::kTakenBack + 120.0f) / 0.1f) && !out; ++i) { w.update(0.1f); w.units(u); out = u[0].phase != npc::Works::Phase::Ready; }
    INFO(w.take_log());
    CHECK(!u[0].car[npc::Works::Roller].gone);
    CHECK(out);
    CHECK_FALSE(w.can_take(roller));                                         // (out on a job: not to be taken)
}

TEST_CASE("paving: no tyre-mark tile on a drive pad, an apron, the launch pad or a car park; a dirt road through a cut is soil", "[paving][tracks]") {
    using namespace soil_tracks;
    // the old rule unchanged with no paving
    CHECK(claims_tile(false, 50.0f, false));
    CHECK_FALSE(claims_tile(false, 3.0f, false));
    CHECK(claims_tile(true, 3.0f, false));
    CHECK_FALSE(claims_tile(true, 50.0f, true));
    Paving pv;
    pv.pads.push_back({ 0.0f, 0.0f, 40.0f, 30.0f });                // (the service station's terrace)
    pv.cuts.push_back({ 100.0f, -50.0f, 400.0f, 50.0f });           // (an apron and its runway)
    pv.cuts.push_back({ -200.0f, -200.0f, -57.0f, -57.0f });        // (the launch pad)
    CHECK(pv.pad_at(20.0f, 10.0f)); CHECK_FALSE(pv.pad_at(50.0f, 10.0f));
    CHECK(pv.cut_at(250.0f, 0.0f)); CHECK(pv.cut_at(-100.0f, -100.0f)); CHECK_FALSE(pv.cut_at(0.0f, 500.0f));
    auto claims = [&](float x, float z, bool dirt, float road_d) { return claims_tile(dirt, road_d, false, pv.pad_at(x, z), pv.cut_at(x, z)); };
    CHECK_FALSE(claims(20.0f, 10.0f, false, 80.0f));                // (the terrace, far from a road line: paving)
    CHECK_FALSE(claims(250.0f, 0.0f, false, 300.0f));               // (the apron)
    CHECK_FALSE(claims(-100.0f, -100.0f, false, 300.0f));           // (the launch pad)
    CHECK(claims(0.0f, 500.0f, false, 300.0f));                     // (a field: soil)
    CHECK(claims(250.0f, 0.0f, true, 0.0f));                        // (a dirt road through a cut stays a dirt road)
    CHECK_FALSE(claims(20.0f, 10.0f, true, 0.0f));                  // (a pad is paving even where a dirt road's line runs)
    // the kind of ground: no rut on paving
    CHECK(hard_ground(false, false, 300.0f, false, true));
    CHECK(press_of(ground_kind(hard_ground(false, false, 300.0f, true, false), false, 1.0f), 0.0f).press == 0.0f);
    CHECK(press_of(ground_kind(hard_ground(false, false, 300.0f, false, false), false, 1.0f), 0.0f).press > 0.0f);
}

TEST_CASE("a car of the tow yard goes over the wire as nobody's view", "[vehicles][net][tow]") {
    net::NpcCarTaken t;
    t.agent = uint16_t(net::kNoTakeView); t.car = 20; t.kind = uint8_t(npc::kSaloon); t.look = 3;
    t.p[0] = 1524.0f; t.p[1] = 53.0f; t.p[2] = 2043.0f; t.yaw = -3.14159f;
    CHECK(net::taken_is_sane(t, net::kMaxCars));
    CHECK(net::kNoTakeView >= npc::kMaxViews);          // (no view of the NPC world is hidden for it on a client: npc_gone_)
    CHECK(int(net::unpack_taken(net::pack_taken(t)).agent) == net::kNoTakeView);
}
