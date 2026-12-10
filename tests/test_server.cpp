// The server module (src/server): what goes on the wire and comes back ([net]), who is told what by
// distance and under a budget ([net]), and the module stepped alone, without a game round it ([server]).
#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "server/level.h"
#include "server/replication.h"
#include "server/server.h"
#include "server/views.h"
#include "server/world.h"

using namespace vibe;
using namespace vibe::server;

namespace {

Ent car_ent(uint16_t id, glm::vec3 pos, float yaw = 0.0f, float speed = 0.0f) {
    npc::View v;
    v.id = id; v.kind = npc::Kind::Car; v.pose = speed != 0.0f ? npc::Pose::Drive : npc::Pose::Park;
    v.pos = pos; v.yaw = yaw; v.speed = speed; v.look = uint8_t(id * 7);
    Ent e; pack_view(v, e);
    return e;
}

// the server's packets to a client and its acknowledgements back, with every `drop`-th packet lost
struct Link {
    ClientRep rep;
    Replica   rx;
    int       n = 0, drop = 0;
    size_t    bytes = 0, largest = 0, packets = 0;
    bool tick(const std::vector<Ent>& ents, glm::vec3 eye, uint32_t t_ms, size_t budget = kBudget) {
        std::vector<uint8_t> pk, ack;
        if (!rep.build(ents, eye, t_ms, double(t_ms), pk, budget)) return false;
        bytes += pk.size(); largest = std::max(largest, pk.size()); ++packets;
        if (drop && (++n % drop) == 0) return true;                 // lost on the way
        REQUIRE(rx.receive(pk.data(), pk.size(), ack));
        REQUIRE(rep.ack(ack.data(), ack.size()));
        return true;
    }
};

const Shown* find(const std::vector<Shown>& s, uint16_t id) { for (const Shown& x : s) if (x.id == id) return &x; return nullptr; }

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
const char* kSite =
    "node w_a -6 0 0\nnode w_b -6 0 10\nnode shop -12 0 10\nnode till -14 0 6\nnode fc 3 0 0\nnode pump13a 10 0 -3\nnode pump13b 10 0 2\n"
    "link w_a w_b\nlink w_b shop\nlink shop till\nlink w_a fc\nlink fc pump13a\nlink fc pump13b\n"
    "seat booth -13 0.5 12 0\nseat booth -13 0.5 13 3.1416\nseat stool -15 0.8 11 1.57\nseat picnic -8 0.5 -6 0\nseat bench -7 0.5 -8 0\nseat chair -14 0.5 14 0\n"
    "spot browse -12 0 8 0\nspot browse -11 0 8 0\nspot pay -14 0 6 1.57\nspot cashier -16 0 6 -1.57\nspot cook -18 0 12 0\nspot serve -16 0 12 0\n"
    "bay -1.25 0 -4 -1.5708\nbay -1.25 0 0 -1.5708\nbay -1.25 0 4 -1.5708\n"
    "stop pump13a 13 0 -2.4 3.1416\nstop pump13b 13 0 2.4 3.1416\n"
    "path in13 38.1 0 -16\npath in13 30 0 -6\npath in13 22 0 -8\npath in13 14 0 -8\npath in13 13 0 -2.4\n"
    "path mid13 13 0 -2.4\npath mid13 13 0 2.4\n"
    "path out13 13 0 2.4\npath out13 14 0 9\npath out13 24 0 8\npath out13 30 0 6\npath out13 38.1 0 17\n"
    "path inpark 38.1 0 -16\npath inpark 30 0 -6\npath inpark 20 0 -12\npath inpark 4 0 -12\npath inpark 3.3 0 -9\n"
    "path aisle 3.3 0 -9\npath aisle 3.3 0 9\n"
    "path outpark 3.3 0 9\npath outpark 8 0 12\npath outpark 24 0 9\npath outpark 30 0 6\npath outpark 38.1 0 17\n";

}  // namespace

TEST_CASE("wire: a place, a heading and a speed come back as they went", "[net]") {
    std::vector<uint8_t> b;
    Writer w(b);
    w.s24(q_cm(-1234.56f)); w.s24(q_cm(15999.99f)); w.u16(q_yaw(-1.0f)); w.s16(q_speed(-12.34f)); w.u32(0xDEADBEEFu); w.u8(7);
    Reader r(b.data(), b.size());
    CHECK(std::abs(cm_m(r.s24()) + 1234.56f) < 0.006f);
    CHECK(std::abs(cm_m(r.s24()) - 15999.99f) < 0.006f);
    CHECK(std::abs(yaw_r(uint16_t(r.u16())) + 1.0f) < 0.0002f);
    CHECK(std::abs(float(r.s16()) * 0.01f + 12.34f) < 0.006f);
    CHECK(r.u32() == 0xDEADBEEFu);
    CHECK(r.u8() == 7u);
    CHECK(r.ok());
    CHECK(r.u8() == 0u);                 // past the end: nothing, and it says so
    CHECK_FALSE(r.ok());
}

TEST_CASE("a view of the NPC world comes back as it went", "[net]") {
    npc::View v;
    v.id = 517; v.kind = npc::Kind::Person; v.pose = npc::Pose::Sit; v.look = 0x53; v.seat = 2; v.car = 233;
    v.pos = glm::vec3(1880.25f, 66.13f, 4096.5f); v.yaw = 2.5f; v.speed = 1.37f;
    v.act = npc::Act::SitDown; v.act_t = 1.25f; v.style = 3; v.aim = glm::vec3(1881.0f, 66.5f, 4097.0f); v.item = 0x31; v.mood = 0x0A;
    Ent e; pack_view(v, e);
    CHECK(e.has_dyn);
    Shown s; s.cls = Cls::View; s.id = e.id; s.has_dyn = true; s.pos = e.pos; s.yaw = e.yaw; s.speed = e.speed;
    s.slow_n = e.slow_n; std::memcpy(s.slow, e.slow, kSlowMax); s.slow_tick = e.slow_tick; s.slow_age = 0.5f;
    npc::View o;
    REQUIRE(unpack_view(s, o));
    CHECK(o.id == v.id); CHECK(o.kind == v.kind); CHECK(o.pose == v.pose); CHECK(o.look == v.look); CHECK(o.seat == v.seat); CHECK(o.car == v.car);
    CHECK(o.act == v.act); CHECK(o.style == v.style); CHECK(o.item == v.item); CHECK(o.mood == v.mood);
    CHECK(glm::distance(o.aim, v.aim) < 0.01f);
    CHECK(std::abs(o.act_t - 1.75f) < 0.03f);          // the act went on for the half second since it was told
    // somebody who sits in a car has no place of his own
    v.hidden = true; pack_view(v, e);
    CHECK_FALSE(e.has_dyn);
    // a car's style is flags up to 64: an ambulance with its siren, a police car whose light bar flashes at a scene
    for (uint8_t style : { uint8_t(npc::kCarAmbulance | npc::kCarSiren), uint8_t(npc::kCarPolice | npc::kCarLights), uint8_t(npc::kCarBus | npc::kCarBusDoors) }) {
        npc::View c; c.id = 34; c.kind = npc::Kind::Car; c.pose = npc::Pose::Drive; c.pos = glm::vec3(10.0f, 0.0f, 5.0f); c.style = style; c.look = 7;
        Ent ce; pack_view(c, ce);
        Shown cs; cs.cls = Cls::View; cs.id = ce.id; cs.has_dyn = true; cs.pos = ce.pos; cs.yaw = ce.yaw; cs.speed = ce.speed;
        cs.slow_n = ce.slow_n; std::memcpy(cs.slow, ce.slow, kSlowMax);
        npc::View co;
        REQUIRE(unpack_view(cs, co));
        CHECK(co.style == style); CHECK(co.kind == npc::Kind::Car); CHECK(co.act == npc::Act::None); CHECK(co.look == 7);
    }
    // a car that is not out is nothing at all
    npc::View c; c.kind = npc::Kind::Car; c.hidden = true;
    CHECK(view_absent(c));
}

TEST_CASE("a band is entered at its radius and left only a little beyond it", "[net]") {
    const Rule& R = rule(Cls::View, 1);
    CHECK(band_of(R, 10.0f, 3) == 0);
    CHECK(band_of(R, R.near_r + 1.0f, 3) == 1);
    CHECK(band_of(R, R.near_r + 1.0f, 0) == 0);                    // was near: still near just outside
    CHECK(band_of(R, R.near_r * kHyst + 1.0f, 0) == 1);
    CHECK(band_of(R, R.near_r - 1.0f, 1) == 0);                    // inward at once
    CHECK(band_of(R, R.far_r + 1.0f, 3) == 3);
    CHECK(band_of(R, R.far_r + 1.0f, 2) == 2);
    CHECK(band_of(R, R.far_r * kHyst + 1.0f, 2) == 3);
    // somebody on foot is told less far than a car
    CHECK(rule(Cls::View, 0).far_r < rule(Cls::View, 1).far_r);
}

TEST_CASE("what stands is told once; what is far is not told; who goes away is told to forget", "[net]") {
    std::vector<Ent> ents;
    for (uint16_t i = 0; i < 30; ++i) ents.push_back(car_ent(i, glm::vec3(float(i) * 8.0f, 0.0f, 0.0f)));          // 0 .. 232 m: one packet's worth
    ents.push_back(car_ent(100, glm::vec3(5000.0f, 0.0f, 0.0f)));                                                  // far away
    Link L;
    uint32_t t = 1000;
    REQUIRE(L.tick(ents, glm::vec3(0.0f), t));
    std::vector<Shown> sh;
    L.rx.advance(double(t)); L.rx.sample(double(t), Cls::View, sh);
    CHECK(sh.size() == 30);
    CHECK(find(sh, 100) == nullptr);
    const Shown* s7 = find(sh, 7);
    REQUIRE(s7);
    CHECK(glm::distance(s7->pos, glm::vec3(56.0f, 0.0f, 0.0f)) < 0.01f);
    // acknowledged and nothing moves: nothing more is sent
    for (int k = 0; k < 20; ++k) { t += 100; CHECK_FALSE(L.tick(ents, glm::vec3(0.0f), t)); }
    const size_t before = L.bytes;
    // one of them moves: only that one is told
    ents[3].pos.x += 1.0f; ents[3].at = ents[3].pos;
    t += 100; REQUIRE(L.tick(ents, glm::vec3(0.0f), t));
    CHECK(L.bytes - before == 7 + 3 + kDynBytes);
    // the client goes 3 km away: it is told to forget them all, and then hears nothing
    t += 100; REQUIRE(L.tick(ents, glm::vec3(0.0f, 0.0f, 3000.0f), t));
    L.rx.advance(double(t)); L.rx.sample(double(t), Cls::View, sh);
    CHECK(sh.empty());
    CHECK(L.rx.known() == 0);
    t += 100; CHECK_FALSE(L.tick(ents, glm::vec3(0.0f, 0.0f, 3000.0f), t));
    // and back: all of it again
    t += 100; REQUIRE(L.tick(ents, glm::vec3(0.0f), t));
    L.rx.advance(double(t)); L.rx.sample(double(t), Cls::View, sh);
    CHECK(sh.size() == 30);
}

TEST_CASE("a lost packet delays what it said, it does not lose it", "[net]") {
    std::vector<Ent> ents;
    for (uint16_t i = 0; i < 30; ++i) ents.push_back(car_ent(i, glm::vec3(float(i) * 3.0f, 0.0f, 0.0f)));
    Link L;
    L.drop = 1;                               // every packet is lost
    uint32_t t = 1000;
    for (int k = 0; k < 5; ++k) { L.tick(ents, glm::vec3(0.0f), t); t += 100; }
    CHECK(L.rx.known() == 0);
    CHECK(L.packets >= 2);                    // it was sent again (after kResendMs), not every step
    CHECK(L.packets <= 3);
    L.drop = 0;
    for (int k = 0; k < 5; ++k) { L.tick(ents, glm::vec3(0.0f), t); t += 100; }
    CHECK(L.rx.known() == 30);
    // a change of the slow part alone (the pose) gets through a lossy link too
    L.drop = 2;
    { npc::View v; v.id = 5; v.kind = npc::Kind::Car; v.pose = npc::Pose::Drive; v.pos = ents[5].pos; Ent e; pack_view(v, e); ents[5] = e; }
    for (int k = 0; k < 12; ++k) { L.tick(ents, glm::vec3(0.0f), t); t += 100; }
    std::vector<Shown> sh;
    L.rx.advance(double(t)); L.rx.sample(double(t), Cls::View, sh);
    const Shown* s5 = find(sh, 5);
    REQUIRE(s5);
    npc::View o; REQUIRE(unpack_view(*s5, o));
    CHECK(o.pose == npc::Pose::Drive);
}

TEST_CASE("a crowd goes through the budget: no packet over it, the near first, everybody in the end", "[net]") {
    // 600 cars that all move, in rings round the client: 200 near, 200 mid, 200 far
    std::vector<Ent> ents;
    auto place = [](uint16_t i, float phase) {
        const float r = i < 200 ? 60.0f : i < 400 ? 250.0f : 700.0f, a = float(i) * 0.37f + phase;
        return glm::vec3(r * std::cos(a), 0.0f, r * std::sin(a));
    };
    for (uint16_t i = 0; i < 600; ++i) ents.push_back(car_ent(i, place(i, 0.0f)));
    Link L;
    uint32_t t = 1000;
    const size_t budget = 1200;
    uint32_t waited = 0;
    for (int k = 0; k < 100; ++k) {
        for (uint16_t i = 0; i < 600; ++i) { ents[i].pos = place(i, float(k) * 0.0002f); ents[i].at = ents[i].pos; }
        REQUIRE(L.tick(ents, glm::vec3(0.0f), t, budget));
        waited += L.rep.stats().waiting;
        t += 100;
    }
    CHECK(L.largest <= budget);
    CHECK(waited > 0);                                   // the budget did bind
    CHECK(L.rx.known() == 600);                          // and yet everybody is known
    CHECK(L.rep.stats().band[0] == 200);
    CHECK(L.rep.stats().band[1] == 200);
    CHECK(L.rep.stats().band[2] == 200);
    CHECK(L.bytes <= budget * 100);                      // 12 kB/s at most, whatever the scene
    // nobody is left behind for long: every car's place as the client has it is at most a few seconds old
    std::vector<Shown> sh;
    L.rx.advance(double(t)); L.rx.sample(double(t) + 5000.0, Cls::View, sh);       // (the newest state of each)
    float worst = 0.0f;
    for (const Shown& s : sh) worst = std::max(worst, glm::distance(glm::vec2(s.pos.x, s.pos.z), glm::vec2(ents[s.id].pos.x, ents[s.id].pos.z)));
    CHECK(worst < 12.0f);
}

TEST_CASE("a car told ten times a second moves evenly on the client, and one put elsewhere does not slide there", "[net]") {
    std::vector<Ent> ents{ car_ent(1, glm::vec3(0.0f), 1.5707963f, 20.0f) };        // east at 20 m/s
    Link L;
    Replica& R = L.rx;
    float last_x = 0.0f, worst_step = 0.0f, least_step = 1e9f;
    bool have = false;
    for (int ms = 0; ms <= 4000; ms += 10) {
        const uint32_t t = 1000u + uint32_t(ms);
        if (ms % 100 == 0) { ents[0].pos.x = 20.0f * float(ms) * 0.001f; ents[0].at = ents[0].pos; L.tick(ents, glm::vec3(0.0f), t); }
        R.advance(double(t));
        std::vector<Shown> sh; R.sample(double(t), Cls::View, sh);
        if (ms < 1000 || sh.empty()) continue;
        if (have) { worst_step = std::max(worst_step, sh[0].pos.x - last_x); least_step = std::min(least_step, sh[0].pos.x - last_x); }
        last_x = sh[0].pos.x; have = true;
        // where it was kDelayMs ago, to a few centimetres
        CHECK(std::abs(sh[0].pos.x - 20.0f * float(ms - int(kDelayMs)) * 0.001f) < 0.08f);
    }
    CHECK(worst_step < 0.23f);               // 20 m/s x 10 ms = 0.2 m a sample: no jumps ...
    CHECK(least_step > 0.17f);               // ... and no standing still
    // put somewhere else in one go (the server flags it): never seen between the two places
    npc::View v; v.id = 1; v.kind = npc::Kind::Car; v.pose = npc::Pose::Park; v.pos = glm::vec3(500.0f, 0.0f, 0.0f);
    Ent e; pack_view(v, e); e.cut_ms = 5100; ents[0] = e;
    L.tick(ents, glm::vec3(0.0f), 5100);
    for (int ms = 5100; ms < 5600; ms += 10) {
        R.advance(double(ms));
        std::vector<Shown> sh; R.sample(double(ms), Cls::View, sh);
        REQUIRE(sh.size() == 1);
        CHECK((sh[0].pos.x < 90.0f || sh[0].pos.x > 499.0f));
    }
}

TEST_CASE("the server module steps a world alone: lights, a gate, people and cars", "[server]") {
    npc::World npcw;
    REQUIRE(npcw.load_site_text(kSite, glm::vec3(0.0f)));
    npcw.set_road(ring_road());
    npcw.populate(7);
    World w;
    Server srv(w);
    srv.attach(&npcw);
    // a junction: a main road along +z and a side road that comes in from -x
    npc::TcJunction J; J.name = "test"; J.centre = glm::vec2(500.0f, 500.0f); J.n_phase = 2;
    { npc::TcApproach a; a.name = "main"; a.stop = glm::vec2(502.0f, 482.0f); a.dir = glm::vec2(0.0f, 1.0f); a.phase = 0; J.app.push_back(a); }
    { npc::TcApproach a; a.name = "side"; a.stop = glm::vec2(482.0f, 498.0f); a.dir = glm::vec2(1.0f, 0.0f); a.phase = 1; J.app.push_back(a); }
    const int ji = w.centre.add(J);
    for (int a = 0; a < 2; ++a) {
        LightHead h; h.junction = ji; h.approach = a;
        h.bar = a == 0 ? glm::vec3(502.0f, 0.0f, 484.0f) : glm::vec3(484.0f, 0.0f, 498.0f);
        h.yaw = a == 0 ? 3.14159265f : 1.5707963f; h.foot = h.bar;
        w.lights.push_back(h);
    }
    // a gate on a lane along +z at (700, 700)
    { GateBar g; g.name = "test gate"; g.g.at = glm::vec2(700.0f, 700.0f); g.g.dir = glm::vec2(0.0f, 1.0f); g.g.check_s = 1.0f; g.bar = glm::vec3(700.0f, 0.0f, 700.0f); g.yaw = 3.14159265f; w.gates.push_back(g); }

    // nobody waits: the main stream has green, the side road red with its bar down; the boom is down
    std::vector<PlayerIn> players(1);
    players[0].id = 1; players[0].eye = glm::vec3(500.0f, 2.0f, 470.0f); players[0].look = glm::vec2(0.0f, 1.0f);
    srv.set_players(players);
    for (int i = 0; i < 100; ++i) srv.step(0.05f);
    CHECK(w.light(w.lights[0]) == 0);
    CHECK(w.light(w.lights[1]) == 2);
    CHECK(w.lights[1].barred);
    CHECK_FALSE(w.lights[0].barred);
    CHECK(w.gates[0].g.st == npc::GateBarrier::Down);
    CHECK(w.gates[0].barred);
    CHECK(npcw.step_count() >= 49);                      // the NPC world was stepped by it: 5 s in steps of 0.1 s
    CHECK(npcw.sane());

    // a players' car stands on the side road before its line: the side road gets green
    std::vector<CarIn> cars(2);
    cars[0].index = 0; cars[0].c = glm::vec3(476.0f, 0.0f, 498.0f); cars[0].yaw = 1.5707963f;
    // ... and another stands before the boom: checked, and the boom rises
    cars[1].index = 1; cars[1].c = glm::vec3(700.0f, 0.0f, 695.0f); cars[1].yaw = 3.14159265f;
    srv.set_cars(cars);
    bool side_green = false, boom_up = false;
    for (int i = 0; i < 600 && !(side_green && boom_up); ++i) {
        srv.step(0.05f);
        side_green = side_green || w.light(w.lights[1]) == 0;
        boom_up = boom_up || w.gates[0].g.st == npc::GateBarrier::Up;
    }
    CHECK(side_green);
    CHECK(boom_up);
    CHECK(srv.take_log().find("test gate: rising") != std::string::npos);

    // the bars are told to the NPC world as things that stand on the road, the lights and the boom are entities
    std::vector<Ent> ents;
    srv.entities(ents, 60000);
    int n_view = 0, n_light = 0, n_gate = 0;
    for (const Ent& e : ents) { n_view += e.cls == Cls::View; n_light += e.cls == Cls::Light; n_gate += e.cls == Cls::Gate; }
    CHECK(n_view > 20);
    CHECK(n_light == 1);
    CHECK(n_gate == 1);
}

TEST_CASE("a client is shown what the server module decided: the same light, the same boom, the same people", "[server]") {
    npc::World npcw;
    REQUIRE(npcw.load_site_text(kSite, glm::vec3(0.0f)));
    npcw.set_road(ring_road());
    npcw.populate(7);
    World w, cw;                        // the server's, and a client's copy with the same set-up
    Server srv(w);
    srv.attach(&npcw);
    for (World* x : { &w, &cw }) {
        npc::TcJunction J; J.name = "test"; J.centre = glm::vec2(20.0f, 60.0f); J.n_phase = 2;
        { npc::TcApproach a; a.stop = glm::vec2(22.0f, 42.0f); a.dir = glm::vec2(0.0f, 1.0f); a.phase = 0; J.app.push_back(a); }
        { npc::TcApproach a; a.stop = glm::vec2(2.0f, 58.0f); a.dir = glm::vec2(1.0f, 0.0f); a.phase = 1; J.app.push_back(a); }
        x->centre.add(J);
        for (int a = 0; a < 2; ++a) { LightHead h; h.approach = a; h.bar = a == 0 ? glm::vec3(22.0f, 0.0f, 44.0f) : glm::vec3(4.0f, 0.0f, 58.0f); h.yaw = a == 0 ? 3.14159265f : 1.5707963f; x->lights.push_back(h); }
        GateBar g; g.name = "gate"; g.g.at = glm::vec2(-40.0f, 40.0f); g.g.dir = glm::vec2(0.0f, 1.0f); g.g.check_s = 1.0f; g.bar = glm::vec3(-40.0f, 0.0f, 40.0f); g.yaw = 3.14159265f;
        x->gates.push_back(g);
    }
    std::vector<PlayerIn> players(1);
    players[0].id = 1; players[0].eye = glm::vec3(0.0f, 1.7f, 0.0f);
    srv.set_players(players);
    std::vector<CarIn> cars(2);
    cars[0].index = 0; cars[0].c = glm::vec3(-4.0f, 0.0f, 58.0f); cars[0].yaw = 1.5707963f;       // waits on the side road
    cars[1].index = 1; cars[1].c = glm::vec3(-40.0f, 0.0f, 35.0f); cars[1].yaw = 3.14159265f;     // stands before the boom
    srv.set_cars(cars);

    ClientRep rep;
    Replica rx;
    const glm::vec3 eye(0.0f, 1.7f, 0.0f);
    double now = 1000.0;
    int last_steps = -1;
    size_t bytes = 0;
    int differ_light = 0, differ_gate = 0, frames = 0;
    float worst_boom = 0.0f;
    for (int f = 0; f < 60 * 60; ++f) {            // a minute at 60 frames a second
        srv.step(1.0f / 60.0f);
        now += 1000.0 / 60.0;
        if (npcw.step_count() != last_steps) {
            last_steps = npcw.step_count();
            std::vector<Ent> ents; srv.entities(ents, uint32_t(now));
            std::vector<uint8_t> pk, ack;
            if (rep.build(ents, eye, srv.stamp_ms(uint32_t(now)), now, pk)) {
                bytes += pk.size();
                REQUIRE(rx.receive(pk.data(), pk.size(), ack));
                REQUIRE(rep.ack(ack.data(), ack.size()));
            }
        }
        rx.advance(now);
        show(cw, rx, now, 1.0f / 60.0f);
        if (f < 120) continue;
        ++frames;
        // the client is a quarter second behind: a change shows that much later, never differently
        differ_light += cw.light(cw.lights[1]) != w.light(w.lights[1]);
        differ_gate += cw.gates[0].g.st != w.gates[0].g.st;
        worst_boom = std::max(worst_boom, std::abs(cw.gates[0].g.up - w.gates[0].g.up));
    }
    CHECK(differ_light < frames / 10);
    CHECK(differ_gate < frames / 10);
    CHECK(worst_boom < 0.45f);                    // (0.25 s of a 1.3 s swing, and a frame or two)
    // the people and the cars: everybody the server has near the client, the client has, where the server had him
    std::vector<Shown> sh;
    rx.sample(now, Cls::View, sh);
    std::vector<npc::View> cv;
    views_from_shown(sh, cv);
    REQUIRE(cv.size() == size_t(npc::kMaxViews));
    int near_people = 0, shown_people = 0;
    for (const npc::View& v : npcw.state()) {
        if (view_absent(v) || v.hidden || glm::distance(v.pos, eye) > 45.0f) continue;
        ++near_people;
        const npc::View& c = cv[v.id];
        if (c.hidden) continue;
        ++shown_people;
        CHECK(c.kind == v.kind);
        CHECK(c.look == v.look);
        CHECK(glm::distance(c.pos, v.pos) < std::max(1.0f, std::abs(v.speed) * 0.6f + 0.5f));      // (where he was a moment ago)
    }
    CHECK(near_people > 5);
    CHECK(shown_people >= near_people - 1);          // (somebody who got out of a car this very moment may not be shown yet)
    // and what that cost: a quiet station with one client is told in well under 2 kB a second
    std::printf("[server test] a station, one client: %zu bytes a second\n", bytes / 60);
    CHECK(bytes / 60 < 6000);
}

// Protocol 27: a light is known by its junction's NAME. Two machines that set their junctions up in another
// order (a level file read differently, a site that came later) still mean the same one.
TEST_CASE("a light is told by its junction's name: the order they were set up in does not matter", "[server][net]") {
    World w, cw;
    auto junction = [](const char* name, float x) { npc::TcJunction J; J.name = name; J.centre = glm::vec2(x, 0.0f); J.n_phase = 2; { npc::TcApproach a; a.stop = glm::vec2(x, -10.0f); a.dir = glm::vec2(0.0f, 1.0f); J.app.push_back(a); } return J; };
    w.centre.add(junction("tower", 0.0f));   w.centre.add(junction("harbour", 40.0f));
    cw.centre.add(junction("harbour", 40.0f)); cw.centre.add(junction("tower", 0.0f));
    w.centre.set(0, 1, 2);       // the tower's: phase 1, stage 2
    w.centre.set(1, 0, 1);       // the harbour's: phase 0, stage 1
    CHECK(name_id("tower") != name_id("harbour"));
    CHECK(name_id("tower") == name_id(std::string("tower")));
    std::vector<Ent> ents;
    world_to_ents(w, ents);
    REQUIRE(ents.size() == 2);
    Link l;
    const glm::vec3 eye(0.0f, 1.7f, 0.0f);
    for (int k = 0; k < 6; ++k) { l.tick(ents, eye, uint32_t(1000 + k * 100)); l.rx.advance(double(1000 + k * 100)); }
    show(cw, l.rx, 1600.0, 0.1f);
    const auto& J = cw.centre.junctions();
    REQUIRE(J[1].name == "tower");
    CHECK(J[1].phase == 1); CHECK(J[1].stage == 2);
    CHECK(J[0].phase == 0); CHECK(J[0].stage == 1);
}

// The level's file for the headless server (server/level.h): what the engine wrote is what the server reads.
TEST_CASE("a level written to its file comes back the same, and its road is the road that was asked", "[server]") {
    npc::World npcw;
    REQUIRE(npcw.load_site_text(kSite, glm::vec3(0.0f)));
    npcw.set_road(ring_road());
    npcw.set_run_path({ glm::vec3(1.0f, 0.0f, 2.0f), glm::vec3(30.0f, 0.5f, 2.0f) });
    World w;
    npc::TcJunction J; J.name = "the tower's"; J.centre = glm::vec2(20.0f, 60.0f); J.n_phase = 2; J.box_r = 9.0f;
    { npc::TcApproach a; a.name = "side road"; a.stop = glm::vec2(22.0f, 42.0f); a.dir = glm::vec2(0.0f, 1.0f); a.phase = 1; J.app.push_back(a); }
    w.centre.add(J);
    { LightHead h; h.junction = 0; h.approach = 0; h.foot = glm::vec3(24.0f, 1.0f, 43.0f); h.bar = glm::vec3(22.5f, 1.0f, 44.0f); h.yaw = 3.14159265f; w.lights.push_back(h); }
    { GateBar g; g.name = "the car park, in"; g.g.at = glm::vec2(-40.0f, 40.0f); g.g.dir = glm::vec2(0.6f, 0.8f); g.g.check_s = 1.5f; g.g.tailgate = true; g.g.after = 3; g.bar = glm::vec3(-40.0f, 2.0f, 40.0f); g.yaw = 1.0f; w.gates.push_back(g); }

    Level l = level_of(npcw, w, 20.9f);
    l.sites.push_back({ "assets/some place/site.nav", glm::vec3(5.0f, 6.0f, 7.0f) });       // (a path with a blank in it)
    l.sites.push_back({ "assets/places/works_depot/depot.nav", glm::vec3(1.0f, 2.0f, 3.0f) });      // (and one with an underscore: it came back "works depot" until 2026-12-09, and the server did not start)
    REQUIRE(l.road.size() > 100);
    const std::string path_s = vibe::test::tmp_path("server_level.tmp").string(); const char* path = path_s.c_str();      // (this process's own: test_tmp.h)
    REQUIRE(save_level(l, path));
    Level b;
    REQUIRE(load_level(b, path));
    std::remove(path);
    CHECK(b.water_level == Catch::Approx(20.9f));
    REQUIRE(b.road.size() == l.road.size());
    REQUIRE(b.sites.size() == 2);
    CHECK(b.sites[0].first == "assets/some place/site.nav");
    CHECK(b.sites[1].first == "assets/places/works_depot/depot.nav");
    CHECK(b.sites[0].second.z == Catch::Approx(7.0f));
    REQUIRE(b.run.size() == 2);
    REQUIRE(b.junctions.size() == 1);
    CHECK(b.junctions[0].name == "the tower's");
    CHECK(b.junctions[0].box_r == Catch::Approx(9.0f));
    REQUIRE(b.junctions[0].app.size() == 1);
    CHECK(b.junctions[0].app[0].name == "side road");
    CHECK(b.junctions[0].app[0].phase == 1);
    REQUIRE(b.lights.size() == 1);
    CHECK(b.lights[0].bar.x == Catch::Approx(22.5f));
    REQUIRE(b.gates.size() == 1);
    CHECK(b.gates[0].name == "the car park, in");
    CHECK(b.gates[0].g.tailgate);
    CHECK(b.gates[0].g.after == 3);
    CHECK(b.gates[0].g.dir.y == Catch::Approx(0.8f));
    // the road from the file: where the ring is, the way it is driven
    const npc::Road ring = ring_road(), got = level_road(b);
    CHECK(got.length == Catch::Approx(ring.length).margin(0.5));
    float worst = 0.0f, worst_dir = 0.0f;
    for (float s = 0.0f; s < 2000.0f; s += 13.7f) {
        glm::vec3 p0, p1; glm::vec2 d0, d1;
        REQUIRE(ring.at(s, p0, d0)); REQUIRE(got.at(s, p1, d1));
        worst = std::max(worst, glm::distance(p0, p1));
        worst_dir = std::max(worst_dir, glm::distance(d0, d1));
    }
    CHECK(worst < 0.05f);
    CHECK(worst_dir < 0.03f);
    // a file cut short is refused
    { std::FILE* f = std::fopen(path, "wb"); REQUIRE(f); std::fputs("vibe-server-level 1\nwater 20\nroad 3 2.5\n1 2 3\n", f); std::fclose(f); }
    CHECK_FALSE(load_level(b, path));
    std::remove(path);
}

// Round 2, seen with two instances: a car that changed band was held and then put 20 m on in one frame
// (far -> middle: a second between its two states was taken for "it stood"), and stood between its tellings
// for seconds after middle -> far (shown 0.4 s in the past while told once a second).
TEST_CASE("a car that drives past through every band never jumps on the client and never stands", "[net]") {
    const float v = 22.0f;
    std::vector<Ent> ents{ car_ent(1, glm::vec3(-800.0f, 0.0f, 30.0f), 1.5707963f, v) };       // east, 30 m off the eye at its nearest
    Link L;
    Replica& R = L.rx;
    float last_x = 0.0f, worst_step = 0.0f, least_step = 1e9f;
    bool have = false;
    int stood = 0;
    for (int ms = 0; ms <= 72000; ms += 10) {
        const uint32_t t = 1000u + uint32_t(ms);
        if (ms % 100 == 0) { ents[0].pos.x = -800.0f + v * float(ms) * 0.001f; ents[0].at = ents[0].pos; L.tick(ents, glm::vec3(0.0f), t); }
        R.advance(double(t));
        std::vector<Shown> sh; R.sample(double(t), Cls::View, sh);
        if (sh.empty()) { have = false; continue; }
        if (have) {
            const float step = sh[0].pos.x - last_x;
            INFO("at " << ms << " ms, x " << sh[0].pos.x << ", band " << int(sh[0].band));
            CHECK(step < 3.0f * v * 0.01f + 1.5f);                // (the picture's own check, net_audit.cpp)
            worst_step = std::max(worst_step, step); least_step = std::min(least_step, step);
            if (step < 0.02f) ++stood;
        }
        last_x = sh[0].pos.x; have = true;
    }
    CHECK(worst_step < 0.6f);                // 22 m/s x 10 ms = 0.22 m a sample; catching up after a change of band may double it
    CHECK(least_step > -0.05f);              // never backwards
    CHECK(stood < 130);                      // (only when it first appears, 900 m off: shown at its first state until the moment shown reaches it - 1.15 s)
}

TEST_CASE("doors on the wire: a key by name, unique, the same in any load order", "[net]") {
    // (2026-12-05 review: a door was known by its place in the list - a building placed later on one machine shifted
    //  every door after it. server/world.h unique_name_ids: name_id's 12 bits, the next free one where names meet.)
    std::vector<std::string> names;
    for (int h = 0; h < 40; ++h) for (int d = 0; d < 6; ++d) names.push_back("shoreside " + std::to_string(h) + " #" + std::to_string(d));
    const std::vector<uint16_t> a = unique_name_ids(names);
    std::vector<uint16_t> seen(a);
    std::sort(seen.begin(), seen.end());
    CHECK(std::adjacent_find(seen.begin(), seen.end()) == seen.end());      // (no two alike: 240 names in 4096 keys meet a few times)
    for (uint16_t k : a) CHECK(k < uint16_t(kIdMax));
    std::vector<std::string> rev(names.rbegin(), names.rend());
    const std::vector<uint16_t> b = unique_name_ids(rev);
    for (size_t i = 0; i < names.size(); ++i) CHECK(a[i] == b[names.size() - 1 - i]);      // (another order, the same keys)
    int moved = 0;
    for (size_t i = 0; i < names.size(); ++i) moved += a[i] != name_id(names[i]);
    WARN(moved << " of " << names.size() << " names met another and took the next key");
}
