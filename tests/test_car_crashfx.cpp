// THE CRASH SPECTACLE's rules (2026-12-05; src/engine/car_crashfx.h, applied by src/engine/car_damage.cpp): wheels torn
// off and the loose wheel's body, the panes' cracks and bursts, the sparks' rates, the engine fire's timeline, the wire.
#include "engine/car_crashfx.h"
#include "engine/car_damage.h"
#include "engine/net/net_state.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <glm/geometric.hpp>

#include <cmath>
#include <cstdint>
#include <vector>

using namespace vibe;
using namespace vibe::car_damage;

namespace {
// a box-shaped car 1.8 x 1.4 x 4.4 m (as tests/test_car_damage.cpp), its windows and wheels where the game cuts them
std::vector<glm::vec3> box_points() {
    std::vector<glm::vec3> p;
    for (int i = 0; i <= 10; ++i) for (int j = 0; j <= 6; ++j) for (int k = 0; k <= 22; ++k) {
        const glm::vec3 q(-0.9f + 0.18f * float(i), 0.2f + 0.2333f * float(j), -2.2f + 0.2f * float(k));
        if (i == 0 || i == 10 || j == 0 || j == 6 || k == 0 || k == 22) p.push_back(q);
    }
    return p;
}
State fresh() {
    const auto p = box_points();
    State s; s.reset(build_cage(p.data(), p.size(), glm::vec3(-0.9f, 0.2f, -2.2f), glm::vec3(0.9f, 1.6f, 2.2f)));
    return s;
}
Pieces box_pieces() {
    Pieces pc;
    pc.whas[kWinFront] = true; pc.wc[kWinFront] = { 0.0f, 1.3f, -0.6f }; pc.wh[kWinFront] = { 0.7f, 0.25f, 0.15f };
    pc.whas[kWinRear] = true;  pc.wc[kWinRear] = { 0.0f, 1.3f, 1.3f };   pc.wh[kWinRear] = { 0.7f, 0.25f, 0.12f };
    pc.whas[kWinDoorL] = true; pc.wc[kWinDoorL] = { -0.88f, 1.3f, 0.0f }; pc.wh[kWinDoorL] = { 0.02f, 0.25f, 0.45f };
    pc.whas[kWinDoorR] = true; pc.wc[kWinDoorR] = { 0.88f, 1.3f, 0.0f };  pc.wh[kWinDoorR] = { 0.02f, 0.25f, 0.45f };
    pc.wheel[0] = { -0.78f, 0.34f, -1.4f }; pc.wheel[1] = { 0.78f, 0.34f, -1.4f };
    pc.wheel[2] = { -0.78f, 0.34f, 1.4f };  pc.wheel[3] = { 0.78f, 0.34f, 1.4f };
    pc.wheel_r = 0.33f;
    return pc;
}
bool off(const State& s, int w) { return (s.lost & (1u << (kWheelBit + w))) != 0; }
}  // namespace

TEST_CASE("wheels: a blow on the wheel's face costs more; a corner landing tears a wheel off; a weak one goes sooner", "[crashfx]") {
    CHECK(crashfx::wheel_blow_factor({ 1.0f, 0.0f, 0.0f }) == Catch::Approx(crashfx::kAxialBlow));
    CHECK(crashfx::wheel_blow_factor({ 0.0f, 0.0f, 1.0f }) == Catch::Approx(1.0f));
    CHECK(crashfx::wheel_blow_factor({ 0.0f, 0.0f, 0.0f }) == Catch::Approx(1.0f));
    // the corner landing: nothing under 11 m/s, nothing on three or four wheels, two wheels share it
    CHECK(crashfx::corner_landing_cost(10.0f, 1) == 0.0f);
    CHECK(crashfx::corner_landing_cost(20.0f, 3) == 0.0f);
    CHECK(crashfx::corner_landing_cost(14.0f, 1) == Catch::Approx(135.0f));
    CHECK(crashfx::corner_landing_cost(14.0f, 2) == Catch::Approx(81.0f));
    CHECK(crashfx::corner_landing_cost(14.0f, 1, 2.0f) == Catch::Approx(67.5f));      // (a tougher car)
    // a fresh wheel survives a 13 m/s landing on it alone (90 of 150); at 15 m/s it comes off
    {
        State s = fresh();
        CHECK(corner_landing(s, 13.0f, 0x1u) == 0);
        CHECK(s.wheel_hp[0] == Catch::Approx(kWheelHp - 90.0f));
        State t = fresh();
        const uint16_t o = corner_landing(t, 15.0f, 0x1u);
        CHECK((o & (1u << kWheelBit)) != 0);
        CHECK(off(t, 0));
        for (int w = 1; w < 4; ++w) CHECK_FALSE(off(t, w));
        // a full landing (four wheels) is car_damage::landing's: no wheel off here
        State u = fresh();
        CHECK(corner_landing(u, 30.0f, 0xFu) == 0);
    }
    // a wheel weakened by a side blow on its face (12 m/s: 14 x 4 x 1.6 = 90 hp) comes off at the 13 m/s landing a fresh one takes
    {
        const Pieces pc = box_pieces();
        State s = fresh();
        hit(s, pc, pc.wheel[0] + glm::vec3(-0.15f, 0.0f, 0.0f), { 1.0f, 0.0f, 0.0f }, 12.0f, 0.0f);
        CHECK_FALSE(off(s, 0));
        CHECK(s.wheel_hp[0] == Catch::Approx(kWheelHp - 89.6f).margin(0.5f));
        corner_landing(s, 13.0f, 0x1u);
        CHECK(off(s, 0));
    }
}

TEST_CASE("the loose wheel: a tyre on a rim, its mass and inertia, rolling as it left", "[crashfx]") {
    const crashfx::WheelBody b = crashfx::wheel_body(0.32f, 0.22f, 1300.0f);
    CHECK(b.mass == Catch::Approx(17.0f));
    CHECK(b.hh == Catch::Approx(0.11f));
    // about its axle: between a disc (m r^2 / 2) and a ring (m r^2)
    CHECK(b.inertia.x > 0.5f * b.mass * b.r * b.r * 0.7f);
    CHECK(b.inertia.x < b.mass * b.r * b.r);
    CHECK(b.inertia.y < b.inertia.x);                  // (a flat wheel turns more easily about a diameter)
    CHECK(b.inertia.y > 0.5f * b.inertia.x);
    // a lorry's wheel is heavier, a tiny one has a floor
    CHECK(crashfx::wheel_body(0.50f, 0.3f, 9000.0f).mass > 60.0f);
    CHECK(crashfx::wheel_body(0.10f, 0.05f, 300.0f).mass >= 10.0f);
    // rolling with no slip: the foot's velocity is nothing
    const glm::vec3 v(3.0f, 0.0f, -12.0f), up(0.0f, 1.0f, 0.0f);
    const glm::vec3 w = crashfx::rolling_spin(v, up, b.r);
    const glm::vec3 foot = v + glm::cross(w, -b.r * up);
    CHECK(glm::length(foot) < 1e-4f);
    // thrown out along its axle, more by a harder blow, up a little, with most of the car's speed
    const glm::vec3 axle(-1.0f, 0.0f, 0.0f);
    const glm::vec3 t0 = crashfx::throw_velocity(v, axle, up, 0.0f), t1 = crashfx::throw_velocity(v, axle, up, 30.0f);
    CHECK(glm::dot(t0 - v * 0.9f, axle) > 1.0f);
    CHECK(glm::dot(t1, axle) > glm::dot(t0, axle));
    CHECK(t0.y > 0.5f);
}

TEST_CASE("panes: toughened glass crazes then crumbles, the windscreen cracks and stays in; a roll costs more", "[crashfx]") {
    CHECK(crashfx::pane_kind(kWinFront) == crashfx::Pane::Laminated);
    for (int w = 1; w < kWindows; ++w) CHECK(crashfx::pane_kind(w) == crashfx::Pane::Tempered);
    CHECK(window_hp(kWinFront) == Catch::Approx(crashfx::kLaminatedHp));
    CHECK(window_hp(kWinDoorL) == Catch::Approx(crashfx::kTemperedHp));
    // costs: nothing at a touch, more near, the roll's factor
    CHECK(crashfx::pane_cost(kWinDoorL, 3.0f, 0.0f, true, false, false) == 0.0f);
    CHECK(crashfx::pane_cost(kWinDoorL, 8.0f, 0.0f, true, false, false) == Catch::Approx(30.0f));
    CHECK(crashfx::pane_cost(kWinDoorL, 8.0f, 0.2f, true, false, false) < crashfx::pane_cost(kWinDoorL, 8.0f, 0.0f, true, false, false));
    CHECK(crashfx::pane_cost(kWinDoorL, 6.0f, 0.1f, true, false, true) == Catch::Approx(2.5f * crashfx::pane_cost(kWinDoorL, 6.0f, 0.1f, true, false, false)));
    CHECK(crashfx::pane_cost(kWinFront, 16.0f, 2.0f, false, true, false) == Catch::Approx(15.0f));      // (a front hit cracks the windscreen from afar)
    CHECK(crashfx::pane_cost(kWinFront, 16.0f, 2.0f, false, false, false) == 0.0f);
    // crack levels: none when whole, a star at the first blow, a web edge to edge at the end; and back
    CHECK(crashfx::crack_level(kWinFront, crashfx::kLaminatedHp) == 0);
    CHECK(crashfx::crack_level(kWinFront, crashfx::kLaminatedHp - 1.0f) >= 48);
    CHECK(crashfx::crack_level(kWinFront, 0.0f) == 255);
    CHECK(crashfx::crack_level(kWinFront, 30.0f) < crashfx::crack_level(kWinFront, 10.0f));
    for (float hp : { 80.0f, 45.0f, 5.0f }) CHECK(crashfx::hp_of_crack(kWinFront, crashfx::crack_level(kWinFront, hp)) == Catch::Approx(hp).margin(0.6f));

    const Pieces pc = box_pieces();
    // a light side blow at the left door's window (5 m/s): it crazes where it was struck, it stays
    State s = fresh();
    hit(s, pc, { -0.9f, 1.25f, 0.1f }, { 1.0f, 0.0f, 0.0f }, 5.0f, 0.0f);
    CHECK(s.crack[kWinDoorL] > 0);
    CHECK((s.windows & (1u << kWinDoorL)) == 0);
    CHECK(s.crack[kWinDoorR] == 0);
    // a hard one there: gone
    hit(s, pc, { -0.9f, 1.25f, 0.1f }, { 1.0f, 0.0f, 0.0f }, 12.0f, 0.0f);
    CHECK((s.windows & (1u << kWinDoorL)) != 0);
    // a hard front hit (18 m/s at the nose): the windscreen cracks and stays in
    State f = fresh();
    hit(f, pc, { 0.0f, 0.6f, -2.2f }, { 0.0f, 0.0f, 1.0f }, 18.0f, 0.0f);
    CHECK(f.crack[kWinFront] > 0);
    CHECK((f.windows & (1u << kWinFront)) == 0);
    // the same light side blow while the car rolls bursts the window
    State r = fresh();
    r.tumble = 1.0f;
    hit(r, pc, { -0.9f, 1.25f, 0.1f }, { 1.0f, 0.0f, 0.0f }, 6.0f, 0.0f);
    State q = fresh();
    hit(q, pc, { -0.9f, 1.25f, 0.1f }, { 1.0f, 0.0f, 0.0f }, 6.0f, 0.0f);
    CHECK(r.win_hp[kWinDoorL] < q.win_hp[kWinDoorL]);
}

TEST_CASE("sparks: none under the slide speed, more by speed and pressure, a cap; showers by the blow", "[crashfx]") {
    CHECK(crashfx::spark_rate(1.0f, 1.0f) == 0.0f);
    CHECK(crashfx::spark_rate(crashfx::kScrapeMin, 1.0f) == 0.0f);
    CHECK(crashfx::spark_rate(5.0f, 0.5f) > crashfx::spark_rate(3.0f, 0.5f));
    CHECK(crashfx::spark_rate(5.0f, 1.0f) > crashfx::spark_rate(5.0f, 0.1f));
    CHECK(crashfx::spark_rate(60.0f, 1.0f) == Catch::Approx(crashfx::kSparksMax));
    CHECK(crashfx::shower_count(4.0f) == 0);
    CHECK(crashfx::shower_count(10.0f) == 30);
    CHECK(crashfx::shower_count(60.0f) == 90);
    CHECK(crashfx::spark_light(0.0f) == 0.0f);
    CHECK(crashfx::spark_light(1000.0f) == 1.0f);
}

TEST_CASE("fire: a dead engine sometimes, a hard front hit always; smoulder, grow, burn, die down, out; a total wreck spreads", "[crashfx]") {
    // about two in five dead engines catch fire; the delay 3 .. 6 s
    int n = 0;
    for (uint32_t k = 0; k < 4000; ++k) {
        n += crashfx::fire_from_dead_engine(k) ? 1 : 0;
        const float d = crashfx::ignite_delay(k);
        REQUIRE(d >= 3.0f); REQUIRE(d <= 6.0f);
    }
    CHECK(n > 1400); CHECK(n < 1800);
    // the timeline
    const crashfx::FireLook sm = crashfx::fire_look(-2.0f, false);
    CHECK(sm.stage == crashfx::kSmoulder); CHECK(sm.flame == 0.0f); CHECK(sm.smoke > 0.4f);
    const crashfx::FireLook a = crashfx::fire_look(0.5f, false), b = crashfx::fire_look(crashfx::kFireGrow, false);
    CHECK(a.stage == crashfx::kBurning);
    CHECK(a.flame > 0.1f); CHECK(b.flame > a.flame); CHECK(b.flame == Catch::Approx(1.0f));
    CHECK(b.light > 0.5f); CHECK(b.smoke > sm.smoke);
    CHECK(crashfx::fire_look(50.0f, false).cabin == 0.0f);            // (an engine fire stays in the bay)
    CHECK(crashfx::fire_look(crashfx::kEngineBurn + 10.0f, false).flame < 1.0f);
    const crashfx::FireLook dn = crashfx::fire_look(crashfx::fire_end(false) + 5.0f, false);
    CHECK(dn.stage == crashfx::kFireOut); CHECK(dn.flame == 0.0f); CHECK(dn.smoke > 0.0f); CHECK_FALSE(dn.out);
    CHECK(crashfx::fire_look(crashfx::fire_end(false) + crashfx::kSmokeAfter + 1.0f, false).out);
    // the whole car: the cabin from kSpreadAt, charred, burns longer
    CHECK(crashfx::fire_look(crashfx::kSpreadAt - 1.0f, true).cabin == 0.0f);
    CHECK(crashfx::fire_look(crashfx::kSpreadAt + crashfx::kSpreadGrow, true).cabin == Catch::Approx(1.0f));
    CHECK(crashfx::fire_look(crashfx::kSpreadAt + crashfx::kSpreadGrow, true).charred);
    CHECK(crashfx::fire_end(true) > crashfx::fire_end(false));
    CHECK(crashfx::total_wreck(4, 0.0f, false)); CHECK(crashfx::total_wreck(0, 0.5f, false)); CHECK(crashfx::total_wreck(0, 0.0f, true));
    CHECK_FALSE(crashfx::total_wreck(2, 0.2f, false));
    CHECK_FALSE(crashfx::kFireExplodes);
    // in the damage: once only; an 86 km/h front hit lights it, a 20 m/s one does not
    State s = fresh();
    CHECK(start_fire(s, 4.0f));
    CHECK(s.fire == crashfx::kSmoulder); CHECK(s.fire_age == Catch::Approx(-4.0f));
    CHECK_FALSE(start_fire(s, 1.0f));
    const Pieces pc = box_pieces();
    State h = fresh();
    hit(h, pc, { 0.0f, 0.6f, -2.2f }, { 0.0f, 0.0f, 1.0f }, 20.0f, 0.0f);
    CHECK(h.fire == crashfx::kNoFire);
    State g = fresh();
    hit(g, pc, { 0.0f, 0.6f, -2.2f }, { 0.0f, 0.0f, 1.0f }, 26.0f, 0.0f);
    CHECK(g.fire == crashfx::kSmoulder);
    CHECK(g.fire_age < -2.9f);
    State back = fresh();
    hit(back, pc, { 0.0f, 0.6f, 2.2f }, { 0.0f, 0.0f, -1.0f }, 26.0f, 0.0f);      // (a rear hit: not the engine)
    CHECK(back.fire == crashfx::kNoFire);
}

TEST_CASE("the wire: format 6 carries the panes' cracks and the fire; Event::CarFx packs and checks", "[crashfx]") {
    const Pieces pc = box_pieces();
    State a = fresh();
    hit(a, pc, { -0.9f, 1.25f, 0.1f }, { 1.0f, 0.0f, 0.0f }, 5.0f, 0.0f);
    hit(a, pc, { 0.0f, 0.6f, -2.2f }, { 0.0f, 0.0f, 1.0f }, 26.0f, 0.0f);
    a.fire = crashfx::kBurning; a.fire_age = 37.25f; a.fire_total = true;
    REQUIRE(a.crack[kWinDoorL] > 0);
    const std::vector<uint8_t> w = encode(a, 4);
    CHECK(w[0] == 6);
    State b = fresh();
    uint8_t car = 0;
    REQUIRE(decode(w.data(), w.size(), car, b));
    CHECK(car == 4);
    for (int k = 0; k < kWindows; ++k) {
        CHECK(b.crack[k] == a.crack[k]);
        CHECK(b.crack_uv[k][0] == a.crack_uv[k][0]); CHECK(b.crack_uv[k][1] == a.crack_uv[k][1]);
        CHECK(b.crack_seed[k] == a.crack_seed[k]);
        CHECK(b.win_hp[k] == Catch::Approx(a.win_hp[k]).margin(0.6f));
    }
    CHECK(b.fire == crashfx::kBurning);
    CHECK(b.fire_age == Catch::Approx(37.25f).margin(0.25f));
    CHECK(b.fire_total);
    CHECK_FALSE(decode(w.data(), w.size() - 1, car, b));
    // the event: key, what, which, value; refused when it names nothing
    const uint32_t to = crashfx::pack_to(0x8123, crashfx::kPane, kWinDoorR, 200);
    const crashfx::Unpacked u = crashfx::unpack_to(to);
    CHECK(u.key == 0x8123); CHECK(u.what == crashfx::kPane); CHECK(u.index == kWinDoorR); CHECK(u.value == 200);
    CHECK(crashfx::event_ok(u));
    CHECK_FALSE(crashfx::event_ok(crashfx::unpack_to(crashfx::pack_to(0, crashfx::kWheelOff, 1, 1))));
    CHECK_FALSE(crashfx::event_ok(crashfx::unpack_to(crashfx::pack_to(5, crashfx::kWheelOff, 4, 1))));
    CHECK_FALSE(crashfx::event_ok(crashfx::unpack_to(crashfx::pack_to(5, crashfx::kFire, 0, 9))));
    CHECK_FALSE(crashfx::event_ok(crashfx::unpack_to(crashfx::pack_to(5, crashfx::What(7), 0, 0))));
    net::Event e{}; e.kind = net::Event::CarFx; e.to = to;
    CHECK(net::event_is_sane(e));
    CHECK(net::kProtocolVersion >= 41);
}
