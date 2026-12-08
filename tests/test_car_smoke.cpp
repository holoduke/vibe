// Car smoke, the rules (engine/car_smoke.h): a tyre's heat from how it slides and the smoke that
// comes of it, the exhaust by what the engine does, the vortons the smoke rolls with.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "engine/car_smoke.h"

using namespace vibe;
using Catch::Approx;

namespace {
car_smoke::WheelIn rolling(float speed) {
    car_smoke::WheelIn w; w.contact = true; w.wheel_speed = speed; w.v_long = speed; return w;
}
float run(car_smoke::Tyre& t, const car_smoke::WheelIn& w, float seconds, float* particles = nullptr, int quality = 2) {
    float smoke = 0.0f, n = 0.0f;
    for (int i = 0; i < int(seconds * 120.0f); ++i) { const auto o = car_smoke::tyre_step(t, w, 1.0f / 120.0f, quality); smoke = o.smoke; n += o.rate / 120.0f; }
    if (particles) *particles = n;
    return smoke;
}
}  // namespace

TEST_CASE("tyre smoke: a tyre that rolls and grips makes none, at any speed", "[smoke]") {
    for (float v : { 0.0f, 8.0f, 30.0f, 55.0f }) {
        car_smoke::Tyre t;
        float n = 0.0f;
        CHECK(run(t, rolling(v), 20.0f, &n) == 0.0f);
        CHECK(n == 0.0f);
        // cornering inside its grip: 5 degrees of slip angle at that speed
        car_smoke::WheelIn w = rolling(v); w.v_lat = 0.087f * v;
        car_smoke::Tyre t2;
        CHECK(run(t2, w, 20.0f, &n) == 0.0f);
        CHECK(n == 0.0f);
    }
}

TEST_CASE("tyre smoke: a burnout smokes after a moment, more the longer and the harder", "[smoke]") {
    car_smoke::WheelIn w; w.contact = true; w.wheel_speed = 22.0f; w.v_long = 0.0f;
    car_smoke::Tyre t;
    float n = 0.0f;
    CHECK(run(t, w, 0.08f, &n) == 0.0f);                 // (a chirp: nothing yet)
    const float s1 = run(t, w, 0.6f, &n);
    CHECK(s1 > 0.3f);
    const float s2 = run(t, w, 2.0f, &n);
    CHECK(s2 >= s1);
    CHECK(s2 > 0.95f);
    CHECK(n > 100.0f);
    // half the wheel speed: less smoke
    car_smoke::Tyre h; car_smoke::WheelIn wh = w; wh.wheel_speed = 7.0f;
    CHECK(run(h, wh, 3.0f) < s2);
    // let go: the heat goes, the smoke stops at once (it comes off while it slides)
    CHECK(run(t, rolling(10.0f), 0.1f) == 0.0f);
    run(t, rolling(10.0f), 8.0f);
    CHECK(t.heat < 0.1f);
}

TEST_CASE("tyre smoke: a locked wheel from speed and a long slide smoke; a short one does not", "[smoke]") {
    car_smoke::WheelIn lock; lock.contact = true; lock.wheel_speed = 0.0f; lock.v_long = 25.0f;
    car_smoke::Tyre t;
    CHECK(run(t, lock, 1.0f) > 0.5f);
    car_smoke::WheelIn slide = rolling(20.0f); slide.v_lat = 9.0f;      // 24 degrees
    car_smoke::Tyre s;
    CHECK(run(s, slide, 0.1f) == 0.0f);
    CHECK(run(s, slide, 1.5f) > 0.3f);
}

TEST_CASE("tyre smoke: the surface - less on a wet road with spray, none on earth, in the air or switched off", "[smoke]") {
    car_smoke::WheelIn w; w.contact = true; w.wheel_speed = 22.0f; w.v_long = 0.0f;
    car_smoke::Tyre dry, wet, earth, air, off;
    float nd = 0.0f, nw = 0.0f, ne = 0.0f, na = 0.0f, no = 0.0f;
    run(dry, w, 3.0f, &nd);
    car_smoke::WheelIn ww = w; ww.wet = 1.0f;
    run(wet, ww, 3.0f, &nw);
    CHECK(nw < 0.45f * nd);
    CHECK(car_smoke::tyre_step(wet, ww, 0.01f).spray > 0.0f);
    CHECK(car_smoke::tyre_step(dry, w, 0.01f).spray == 0.0f);
    car_smoke::WheelIn we = w; we.surface = car_smoke::Earth;
    run(earth, we, 3.0f, &ne);
    CHECK(ne == 0.0f);
    car_smoke::WheelIn wa = w; wa.contact = false;
    run(air, wa, 3.0f, &na);
    CHECK(na == 0.0f);
    run(off, w, 3.0f, &no, 0);
    CHECK(no == 0.0f);
    float nl = 0.0f; car_smoke::Tyre low;
    run(low, w, 3.0f, &nl, 1);
    CHECK(nl < 0.6f * nd);
    CHECK(nl > 0.0f);
}

TEST_CASE("tyre smoke: the heat is the same whatever the frame rate", "[smoke]") {
    car_smoke::WheelIn w; w.contact = true; w.wheel_speed = 15.0f; w.v_long = 2.0f;
    car_smoke::Tyre a, b;
    for (int i = 0; i < 240; ++i) car_smoke::tyre_step(a, w, 1.0f / 240.0f);
    for (int i = 0; i < 20; ++i) car_smoke::tyre_step(b, w, 1.0f / 20.0f);
    CHECK(a.heat == Approx(b.heat).epsilon(0.01));
    // never beyond what that slide can heat it to
    for (int i = 0; i < 2000; ++i) car_smoke::tyre_step(a, w, 0.05f);
    CHECK(a.heat <= car_smoke::slide_power(w) * car_smoke::kHeatGain / car_smoke::kHeatLoss + 1e-3f);
}

TEST_CASE("tyre smoke: thrown backwards by a spinning wheel, forwards by a locked one", "[smoke]") {
    const glm::vec3 fw(0, 0, -1), up(0, 1, 0), out(1, 0, 0);
    glm::vec3 pos, vel;
    car_smoke::tyre_throw(fw, up, out, glm::vec3(0.0f), 20.0f, 0.4f, glm::vec3(0.0f), pos, vel);
    CHECK(glm::dot(vel, fw) < -2.0f);
    CHECK(vel.y > 0.0f);
    CHECK(glm::dot(vel, out) > 0.0f);
    CHECK(glm::dot(pos, fw) < 0.0f);
    car_smoke::tyre_throw(fw, up, out, fw * 25.0f, 0.0f, 0.4f, glm::vec3(0.0f), pos, vel);
    CHECK(glm::dot(vel, fw) > 6.0f);              // (dragged along by the road under a locked tyre, less than the car's speed)
    CHECK(glm::dot(vel, fw) < 25.0f);
}

namespace {
uint32_t puffs_over(car_smoke::Exhaust& e, car_smoke::ExhaustIn in, float seconds, float* shimmer = nullptr, bool* pop = nullptr) {
    uint32_t n = 0;
    for (int i = 0; i < int(seconds * 60.0f); ++i) {
        const auto o = car_smoke::exhaust_step(e, in, 1.0f / 60.0f);
        n += o.puffs;
        if (shimmer) *shimmer = o.shimmer;
        if (pop && o.pop) *pop = true;
    }
    return n;
}
}  // namespace

TEST_CASE("exhaust: a warm modern engine at a steady speed shows nothing, and no hot air at speed", "[smoke]") {
    car_smoke::Exhaust e;
    car_smoke::ExhaustIn in; in.running = true; in.rpm = 0.2f; in.load = 0.0f; in.gear = 1;
    float sh = 0.0f;
    puffs_over(e, in, 2.0f, &sh);                       // (the start's puff)
    CHECK(puffs_over(e, in, 30.0f, &sh) == 0);          // idling
    CHECK(sh > 0.1f); CHECK(sh < 0.5f);                 // a faint shimmer at the pipe
    for (float kmh : { 30.0f, 80.0f, 130.0f }) {
        in.speed = kmh / 3.6f; in.rpm = 0.45f; in.load = 0.35f; in.gear = 4;
        puffs_over(e, in, 1.0f, &sh);
        CHECK(puffs_over(e, in, 60.0f, &sh) == 0);      // a minute at that speed: nothing gathers behind it
        CHECK(sh < (kmh < 50.0f ? 0.20f : 0.04f));
    }
    // (before 2026-12-03 the shimmer was 0.55 + 0.9 rpm + 0.5 load at any speed: 1.13 here)
}

TEST_CASE("exhaust: a stab of the throttle puffs once - little from a modern engine, more from an old one, dark from a diesel", "[smoke]") {
    uint32_t n[3] = {};
    for (int k = 0; k < 3; ++k) {
        car_smoke::Exhaust e;
        car_smoke::ExhaustIn in; in.running = true; in.rpm = 0.3f; in.load = 0.05f; in.gear = 2; in.speed = 8.0f; in.engine = car_smoke::Engine(k == 2 ? 0 : k);
        if (k == 2) in.engine = car_smoke::Old;
        puffs_over(e, in, 3.0f);
        in.load = 1.0f;
        n[k] = puffs_over(e, in, 1.0f);
        if (in.engine != car_smoke::Diesel) CHECK(puffs_over(e, in, 20.0f) == 0);      // held down: no more comes (emission by what it does, not by time)
    }
    car_smoke::Exhaust d;
    car_smoke::ExhaustIn in; in.running = true; in.rpm = 0.5f; in.load = 0.05f; in.gear = 2; in.speed = 8.0f; in.engine = car_smoke::Diesel;
    puffs_over(d, in, 3.0f);
    in.load = 1.0f;
    const uint32_t nd = puffs_over(d, in, 1.0f);
    const auto o = car_smoke::exhaust_step(d, in, 1.0f / 60.0f);
    CHECK(n[0] <= 2);
    CHECK(n[1] > n[0]);
    CHECK(nd > n[1]);
    CHECK(o.color.r < 0.2f);                            // dark
    CHECK(puffs_over(d, in, 5.0f) > 20);                // a diesel pulling hard trails smoke
    in.load = 0.1f;
    puffs_over(d, in, 1.0f);
    CHECK(puffs_over(d, in, 10.0f) <= 2);               // ... and not when it does not
}

TEST_CASE("exhaust: thinner and shorter-lived the faster the car goes; steam only from a cold engine in cold air", "[smoke]") {
    car_smoke::Exhaust a, b;
    car_smoke::ExhaustIn in; in.running = true; in.rpm = 0.5f; in.load = 1.0f; in.gear = 3; in.engine = car_smoke::Diesel;
    in.speed = 0.0f;  const auto slow = car_smoke::exhaust_step(a, in, 1.0f / 60.0f);
    in.speed = 30.0f; const auto fast = car_smoke::exhaust_step(b, in, 1.0f / 60.0f);
    CHECK(fast.opacity < 0.5f * slow.opacity);
    CHECK(fast.life < 0.6f * slow.life);
    CHECK(car_smoke::wake_keep(0.0f) == 1.0f);
    CHECK(car_smoke::wake_keep(22.0f) < 0.07f);
    car_smoke::Exhaust c;
    car_smoke::ExhaustIn idle; idle.running = true; idle.rpm = 0.15f; idle.cold = true;
    CHECK(puffs_over(c, idle, 10.0f) > 20);             // steam for the first half minute
    puffs_over(c, idle, 30.0f);
    CHECK(puffs_over(c, idle, 30.0f) == 0);             // warm: none
}

TEST_CASE("exhaust: the boost pops at a change of gear and where the foot comes off", "[smoke]") {
    car_smoke::Exhaust e;
    car_smoke::ExhaustIn in; in.running = true; in.rpm = 0.8f; in.load = 1.0f; in.gear = 2; in.boost = true; in.speed = 20.0f;
    bool pop = false;
    puffs_over(e, in, 1.0f, nullptr, &pop);
    CHECK_FALSE(pop);
    in.gear = 3;
    puffs_over(e, in, 0.1f, nullptr, &pop);
    CHECK(pop);
    pop = false; in.load = 0.0f;
    puffs_over(e, in, 0.1f, nullptr, &pop);
    CHECK(pop);
    // a modern engine without the boost never does
    car_smoke::Exhaust m; in.boost = false; in.load = 1.0f; pop = false;
    puffs_over(m, in, 1.0f, nullptr, &pop); in.gear = 4; puffs_over(m, in, 0.2f, nullptr, &pop); in.load = 0.0f; puffs_over(m, in, 0.2f, nullptr, &pop);
    CHECK_FALSE(pop);
}

TEST_CASE("vortons: the air turns about the axis, hardest at the core's edge, not at all far off; they fade and go", "[smoke]") {
    car_smoke::Vorton q; q.axis = glm::vec3(0, 1, 0); q.gamma = 2.0f; q.core = 0.5f; q.life = 4.0f;
    const glm::vec3 v = car_smoke::vorton_velocity(q, glm::vec3(0.5f, 0.0f, 0.0f));
    CHECK(std::abs(glm::dot(v, glm::vec3(1, 0, 0))) < 1e-5f);          // round, not out
    CHECK(v.y == 0.0f);
    CHECK(glm::length(v) == Approx(2.0f * (1.0f - 1.0f / 16.0f) * (1.0f - 1.0f / 16.0f)).epsilon(0.01));
    CHECK(glm::length(car_smoke::vorton_velocity(q, glm::vec3(0.1f, 0, 0))) < glm::length(v));
    CHECK(glm::length(car_smoke::vorton_velocity(q, glm::vec3(1.5f, 0, 0))) < glm::length(v));
    CHECK(glm::length(car_smoke::vorton_velocity(q, glm::vec3(2.1f, 0, 0))) == 0.0f);
    CHECK(glm::length(car_smoke::vorton_velocity(q, glm::vec3(0, 1.0f, 0))) == 0.0f);     // on the axis: none
    std::vector<car_smoke::Vorton> vs{ q };
    for (int i = 0; i < 60; ++i) car_smoke::vortons_step(vs, glm::vec3(1.0f, 0.0f, 0.0f), 1.0f / 60.0f);
    REQUIRE(vs.size() == 1);
    CHECK(vs[0].p.x > 0.2f);                            // carried by the wind
    CHECK(vs[0].core > 0.5f);
    CHECK(vs[0].gamma < 2.0f);
    CHECK(glm::length(car_smoke::vorton_velocity(vs[0], vs[0].p + glm::vec3(0.5f, 0, 0))) < glm::length(v));
    for (int i = 0; i < 240; ++i) car_smoke::vortons_step(vs, glm::vec3(0.0f), 1.0f / 60.0f);
    CHECK(vs.empty());
    // a full list: the weakest goes
    std::vector<car_smoke::Vorton> full;
    for (int i = 0; i < 4; ++i) { car_smoke::Vorton a; a.gamma = float(i + 1); car_smoke::vorton_add(full, a, 4); }
    car_smoke::Vorton strong; strong.gamma = 9.0f;
    car_smoke::vorton_add(full, strong, 4);
    REQUIRE(full.size() == 4);
    float least = 1e9f; for (const auto& a : full) least = std::min(least, a.gamma);
    CHECK(least == 2.0f);
}

#include "engine/smoke_volume.h"

TEST_CASE("a wheel's load from its spring: 1 at rest, 0 hanging, more pressed down", "[smoke]") {
    using namespace vibe::car_smoke;
    const float hz = 1.5f, rest = 0.30f;
    const float w = 6.2831853f * hz, sag = 9.81f / (w * w);
    CHECK(wheel_load(rest, rest, hz) == Catch::Approx(1.0f).margin(1e-4));
    CHECK(wheel_load(rest, rest + sag, hz) == Catch::Approx(0.0f).margin(1e-4));
    CHECK(wheel_load(rest, rest + sag + 0.05f, hz) == 0.0f);                 // (hanging in the air)
    CHECK(wheel_load(rest, rest - 0.6f * sag, hz) == Catch::Approx(1.6f).margin(1e-3));
    CHECK(wheel_load(rest, -10.0f, hz) == 3.0f);
    // the lighter wheel of two that slide alike gets less hot
    Tyre a, b;
    WheelIn in; in.contact = true; in.wheel_speed = 14.0f; in.v_long = 2.0f;
    WheelIn light = in; light.load = 0.4f;
    for (int i = 0; i < 120; ++i) { tyre_step(a, in, 1.0f / 60.0f); tyre_step(b, light, 1.0f / 60.0f); }
    CHECK(b.heat < a.heat);
}

TEST_CASE("a wheel that smokes at all gives puffs enough to overlap, thinner ones", "[smoke]") {
    using namespace vibe::car_smoke;
    Tyre t; t.heat = kSmokePoint + 0.12f * (kSmokeFull - kSmokePoint);      // just over the smoke point
    WheelIn in; in.contact = true; in.wheel_speed = 9.0f; in.v_long = 2.0f;
    Tyre hot; hot.heat = kSmokeFull + 2.0f;
    const TyreOut thin = tyre_step(t, in, 1e-4f), full = tyre_step(hot, in, 1e-4f);
    REQUIRE(thin.smoke > 0.0f);
    REQUIRE(thin.smoke < 0.2f);
    CHECK(thin.rate >= 0.35f * 95.0f - 0.01f);
    CHECK(thin.opacity < 0.6f * full.opacity);
    CHECK(full.rate == Catch::Approx(95.0f * full.smoke).margin(0.5));
}

TEST_CASE("the smoke volume lies in whole outer cells and keeps three to six of its own under the road", "[smoke]") {
    using namespace vibe::smokevol;
    const glm::ivec3 c = origin_cell(glm::vec3(100.03f, 0.0f, -50.07f), 12.31f);
    const glm::vec3 o = origin_world(c);
    CHECK(o.y <= 12.31f - 3.0f * kCell + 1e-4f);
    CHECK(o.y > 12.31f - 7.0f * kCell);
    CHECK(std::abs((o.x + 0.5f * kNX * kCell) - 100.03f) <= kCellOuter);
    CHECK(std::abs((o.z + 0.5f * kNZ * kCell) - (-50.07f)) <= kCellOuter);
    // its corner is a corner of the outer grid's cells: an outer cell is always exactly 4 x 4 x 4 inner ones
    CHECK(c.x % kOuterMul == 0); CHECK(c.y % kOuterMul == 0); CHECK(c.z % kOuterMul == 0);
    // a move of less than an outer cell: the same corner or the next - never a fraction
    const glm::ivec3 d = origin_cell(glm::vec3(100.03f + 0.9f * kCellOuter, 0.0f, -50.07f), 12.31f) - c;
    CHECK((d.x == 0 || d.x == kOuterMul));
    CHECK(d.y == 0);
}

TEST_CASE("the outer smoke grid moves in steps of the ground lattice and always holds the inner one", "[smoke]") {
    using namespace vibe::smokevol;
    const int per = int(kFloorCell / kCellOuter + 0.5f);
    CHECK(float(per) * kCellOuter == Catch::Approx(kFloorCell));
    CHECK(float(kFloorN) * kFloorCell == Catch::Approx(extent_outer().x));
    const float reach = 2.8f;
    for (const glm::vec3 car : { glm::vec3(10.0f, 5.0f, 20.0f), glm::vec3(-733.3f, 41.7f, 1912.9f), glm::vec3(1689.5f, 35.96f, 837.2f) })
        for (const glm::vec3 off : { glm::vec3(0.0f), glm::vec3(60.0f, 0.0f, -45.0f), glm::vec3(-9.0f, 0.0f, 80.0f) }) {
            // the smoke is thought far off: both grids go that way as far as the car lets them
            const glm::vec3 f1 = focus_for(car + off, car, reach);
            const glm::vec3 f2 = focus_for(car + off * 2.0f, car, reach, 10.0f, extent_outer());
            const glm::ivec3 c1 = origin_cell(f1, car.y), c2 = origin_cell_outer(f2, car.y);
            CHECK(c2.x % per == 0); CHECK(c2.z % per == 0);
            const glm::vec3 lo1 = origin_world(c1), hi1 = lo1 + extent(), lo2 = origin_world_outer(c2), hi2 = lo2 + extent_outer();
            CHECK(lo1.x >= lo2.x + kOuterFadeSide); CHECK(lo1.z >= lo2.z + kOuterFadeSide);
            CHECK(hi1.x <= hi2.x - kOuterFadeSide); CHECK(hi1.z <= hi2.z - kOuterFadeSide);
            CHECK(lo1.y >= lo2.y); CHECK(hi1.y <= hi2.y - kOuterFadeTop);
            // the lattice's first point lies in the outer grid's first column
            const glm::vec2 p = FloorMap::place(floor_first(c2).x, floor_first(c2).y);
            CHECK(p.x == Catch::Approx(lo2.x + 0.5f * kFloorCell).margin(1e-3));
            CHECK(p.y == Catch::Approx(lo2.z + 0.5f * kFloorCell).margin(1e-3));
        }
    // the volume's share against the particles': all of it round the car, none at the outer grid's sides and top
    CHECK(outer_weight(glm::vec3(0.5f, 0.2f, 0.5f)) == Catch::Approx(1.0f));
    CHECK(outer_weight(glm::vec3(0.5f, 0.01f, 0.5f)) == Catch::Approx(1.0f));
    CHECK(outer_weight(glm::vec3(1.0f, 0.2f, 0.5f)) == 0.0f);
    CHECK(outer_weight(glm::vec3(1.0f - 0.5f * kOuterFadeSide / extent_outer().x, 0.2f, 0.5f)) == Catch::Approx(0.5f).margin(0.02));
}

TEST_CASE("the ground under the smoke: asked for once a point, a few a frame, round the car first", "[smoke]") {
    using namespace vibe::smokevol;
    FloorMap m;
    int asked = 0;
    std::vector<glm::vec2> order;
    auto ground = [&](float x, float z) { ++asked; order.push_back(glm::vec2(x, z)); return 0.1f * x - 0.05f * z; };
    const glm::vec2 car(30.0f, -12.0f);
    const int x0 = -8, z0 = -24;                       // (the footprint: x -12.8 .. 38.4, z -38.4 .. 12.8)
    int left = m.fill(x0, z0, car, 48, ground);
    CHECK(asked == 48);
    CHECK(left == kFloorN * kFloorN - 48);
    // the first ones asked for are the ones round the car
    for (int i = 0; i < 9; ++i) CHECK(glm::distance(order[size_t(i)], car) < 2.5f * kFloorCell);
    int frames = 1;
    while (left > 0 && frames < 100) { left = m.fill(x0, z0, car, 48, ground); ++frames; }
    CHECK(left == 0);
    CHECK(asked == kFloorN * kFloorN);
    CHECK(frames == (kFloorN * kFloorN + 47) / 48);
    // known now: nothing more is asked for, and each point holds its own place's height
    CHECK(m.fill(x0, z0, car, 48, ground) == 0);
    CHECK(asked == kFloorN * kFloorN);
    for (const glm::ivec2 k : { glm::ivec2(0, 0), glm::ivec2(31, 31), glm::ivec2(7, 19) }) {
        float h = -1.0f;
        REQUIRE(m.get(x0 + k.x, z0 + k.y, h));
        const glm::vec2 p = FloorMap::place(x0 + k.x, z0 + k.y);
        CHECK(h == Catch::Approx(0.1f * p.x - 0.05f * p.y));
    }
    // the grid moves one lattice step: one new row of points, the rest is kept
    CHECK(m.fill(x0 + 1, z0, car, 48, ground) == 0);
    CHECK(asked == kFloorN * kFloorN + kFloorN);
    float h = 0.0f;
    CHECK_FALSE(m.get(x0, z0 + 3, h));                 // (the row that went out of the footprint gave its slots to the new one)
    CHECK(m.get(x0 + kFloorN, z0 + 3, h));
}

TEST_CASE("the ground as the smoke grids take it: the car's own plane at the car, the lattice further off", "[smoke]") {
    using namespace vibe::smokevol;
    // a hillside that falls 1 in 10 towards +x, and a car standing level on a terrace at x = 20
    std::vector<float> h(size_t(kFloorN * kFloorN));
    const glm::ivec2 first(0, 0);
    for (int j = 0; j < kFloorN; ++j) for (int i = 0; i < kFloorN; ++i) h[size_t(j * kFloorN + i)] = 50.0f - 0.1f * FloorMap::place(i, j).x;
    const glm::vec3 car(20.0f, 48.0f, 20.0f), n(0.0f, 1.0f, 0.0f);
    const float d = 48.0f;
    CHECK(floor_height(h.data(), first, glm::vec2(20.5f, 21.0f), car, n, d) == Catch::Approx(48.0f));          // at the wheels: the plane
    CHECK(floor_height(h.data(), first, glm::vec2(23.0f, 20.0f), car, n, d) == Catch::Approx(48.0f));
    CHECK(floor_height(h.data(), first, glm::vec2(40.0f, 20.0f), car, n, d) == Catch::Approx(46.0f).margin(1e-3));     // 20 m on: the hillside
    CHECK(floor_height(h.data(), first, glm::vec2(5.0f, 30.0f), car, n, d) == Catch::Approx(49.5f).margin(1e-3));
    // between the two it goes over steadily
    float last = floor_height(h.data(), first, glm::vec2(24.0f, 20.0f), car, n, d);
    for (float x = 24.0f; x <= 28.0f; x += 0.25f) { const float v = floor_height(h.data(), first, glm::vec2(x, 20.0f), car, n, d); CHECK(v <= last + 1e-4f); last = v; }
    // beyond the lattice: its edge's height, not a jump
    CHECK(floor_height(h.data(), first, glm::vec2(200.0f, 20.0f), car, n, d) == Catch::Approx(50.0f - 0.1f * FloorMap::place(kFloorN - 1, 0).x).margin(1e-3));
}

TEST_CASE("the sun on smoke: bounded at any angle, a bright rim only where it is thin, shade that is never black", "[smoke]") {
    using namespace vibe::smokevol;
    // never more than a white wall facing the sun would send, but for the thin rim against the sun
    for (float mu = -1.0f; mu <= 1.0f; mu += 0.05f) {
        for (float od = 0.0f; od <= 30.0f; od += 0.5f) {
            const float s = sun_share(mu, od);
            CHECK(s > 0.0f);
            CHECK(s <= 1.90f);
            if (od >= 2.0f) CHECK(s <= 1.0f);
            if (od > 0.0f) CHECK(s < sun_share(mu, od - 0.5f));       // deeper in: darker
        }
    }
    // the lit flank of a thick billow (the sun behind the viewer, little smoke towards it): near white
    CHECK(sun_share(-0.8f, 0.3f) > 0.70f);
    CHECK(sun_share(-0.8f, 0.3f) < 1.0f);
    // its shaded side (five optical depths towards the sun): a third to two thirds of that - grey, not black
    const float ratio = sun_share(0.3f, 5.0f) / sun_share(-0.8f, 0.3f);
    CHECK(ratio > 0.33f);
    CHECK(ratio < 0.67f);
    // looking at the sun through thin smoke: the rim is brighter than the lit flank, but held
    CHECK(sun_share(1.0f, 0.2f) > sun_share(-0.8f, 0.3f));
    CHECK(sun_share(1.0f, 0.0f) == Catch::Approx(1.0f + 0.85f));
    // a thick billow keeps its lit side white: twenty optical depths in, still a fifth of the light (it was a twelfth: a grey cloud)
    CHECK(sun_share(-0.5f, 20.0f) > 0.20f);
}

TEST_CASE("the smoke volume lies over the smoke, but a smoking wheel is never near one of its faces", "[smoke]") {
    using namespace vibe::smokevol;
    const glm::vec3 car(10.0f, 5.0f, 20.0f);
    const float reach = 2.0f, margin = 2.2f;
    // the smoke is where the car is: the grid's middle is there
    CHECK(glm::distance(focus_for(car + glm::vec3(0.5f, 0.0f, -0.3f), car, reach), car + glm::vec3(0.5f, 0.0f, -0.3f)) < 1e-4f);
    // the smoke is far downwind: the grid reaches that way as far as the car's wheels allow
    const glm::vec3 f = focus_for(car + glm::vec3(40.0f, 0.0f, -40.0f), car, reach, margin);
    const glm::vec3 e = extent();
    for (const glm::vec3 wheel : { car + glm::vec3(reach, 0.0f, 0.0f), car - glm::vec3(reach, 0.0f, 0.0f), car + glm::vec3(0.0f, 0.0f, reach), car - glm::vec3(0.0f, 0.0f, reach) }) {
        CHECK(std::abs(wheel.x - f.x) <= 0.5f * e.x - margin + 1e-3f);
        CHECK(std::abs(wheel.z - f.z) <= 0.5f * e.z - margin + 1e-3f);
    }
    CHECK(f.x > car.x + 1.5f);
    CHECK(f.z < car.z - 1.5f);
    // where a wheel stands the inner grid is all the smoke there is: nothing of the outer grid's coarse cells shows at the source
    const glm::vec3 q = (car + glm::vec3(reach, 0.3f, 0.0f) - (f - glm::vec3(0.5f * e.x, 0.3f, 0.5f * e.z))) / e;
    CHECK(inside_weight(q) == Catch::Approx(1.0f));
}

TEST_CASE("the inner smoke grid hands over to the outer one at its sides and top, not at the road", "[smoke]") {
    using namespace vibe::smokevol;
    CHECK(inside_weight(glm::vec3(0.5f, 0.5f, 0.5f)) == Catch::Approx(1.0f));
    CHECK(inside_weight(glm::vec3(0.5f, 0.02f, 0.5f)) == Catch::Approx(1.0f));          // down at the road: all the volume's
    CHECK(inside_weight(glm::vec3(0.0f, 0.5f, 0.5f)) == 0.0f);
    CHECK(inside_weight(glm::vec3(0.5f, 1.0f, 0.5f)) == 0.0f);
    CHECK(inside_weight(glm::vec3(1.2f, 0.5f, 0.5f)) == 0.0f);
    // it falls steadily towards a face: the particle's share (1 - this) rises as the volume's falls
    float last = 1.0f;
    for (float x = 0.5f; x <= 1.0f; x += 0.01f) { const float w = inside_weight(glm::vec3(x, 0.4f, 0.5f)); CHECK(w <= last + 1e-6f); last = w; }
    CHECK(last < 0.05f);
    // half way through the fade, about half each
    const float half_x = 1.0f - 0.5f * kFadeSide / extent().x;
    CHECK(inside_weight(glm::vec3(half_x, 0.4f, 0.5f)) == Catch::Approx(0.5f).margin(0.02));
}

TEST_CASE("the smoke volume's clock: the same steps at any frame rate, never more than two a frame", "[smoke]") {
    using namespace vibe::smokevol;
    for (const float fps : { 30.0f, 60.0f, 144.0f, 240.0f }) {
        float acc = 0.0f, simulated = 0.0f;
        int most = 0;
        const int frames = int(fps * 4.0f);
        for (int i = 0; i < frames; ++i) {
            float dts = 0.0f;
            const int n = steps_for(acc, 1.0f / fps, dts);
            most = std::max(most, n);
            simulated += float(n) * dts;
            if (n > 0) { CHECK(dts >= kStep - 1e-6f); CHECK(dts <= 2.0f * kStep + 1e-6f); }
        }
        CHECK(most <= kMaxSteps);
        CHECK(simulated == Catch::Approx(4.0f).margin(2.0f * kStep));
    }
    // a frame of a quarter of a second (a hitch): two long steps, the rest of the time dropped - no burst of passes after
    float acc = 0.0f, dts = 0.0f;
    CHECK(steps_for(acc, 0.25f, dts) == kMaxSteps);
    CHECK(dts == Catch::Approx(2.0f * kStep));
    CHECK(acc == 0.0f);
    CHECK(steps_for(acc, 1.0f / 240.0f, dts) == 0);
}

TEST_CASE("a spinning tyre drags the air: backwards at the road, up at its back, forwards over the top", "[smoke]") {
    using namespace vibe::smokevol;
    const glm::vec3 fw(0.0f, 0.0f, -1.0f), up(0.0f, 1.0f, 0.0f);
    Source s;
    s.centre = glm::vec3(0.0f, 0.4f, 0.0f); s.radius = 0.4f;
    s.axle = spin_axis(fw, up);
    s.spin = 12.0f / 0.4f;                       // the tread at 12 m/s, the car standing (a burnout)
    const glm::vec3 at_road = tread_velocity(s, s.centre - up * 0.4f);
    const glm::vec3 at_top = tread_velocity(s, s.centre + up * 0.4f);
    const glm::vec3 at_back = tread_velocity(s, s.centre - fw * 0.4f);
    CHECK(glm::dot(at_road, fw) == Catch::Approx(-12.0f).margin(1e-3));
    CHECK(glm::dot(at_top, fw) == Catch::Approx(12.0f).margin(1e-3));
    CHECK(glm::dot(at_back, up) == Catch::Approx(12.0f).margin(1e-3));
    // a wheel that rolls without slipping: the tread stands still on the road
    s.car_vel = fw * 12.0f;
    CHECK(glm::length(tread_velocity(s, s.centre - up * 0.4f)) < 1e-3f);
    // a locked wheel on a moving car: the tread goes with the car everywhere
    s.spin = 0.0f;
    CHECK(glm::distance(tread_velocity(s, s.centre + up * 0.4f), fw * 12.0f) < 1e-4f);
}

TEST_CASE("the wind down at the road is a share of the wind where the flags fly, more the higher", "[smoke]") {
    using namespace vibe::smokevol;
    CHECK(wind_share(0.0f) == Catch::Approx(0.14f));
    CHECK(wind_share(-1.0f) == Catch::Approx(0.14f));
    CHECK(wind_share(1.0f) > wind_share(0.3f));
    CHECK(wind_share(50.0f) <= 0.60f);
    CHECK(wind_share(40.0f) > wind_share(6.0f));          // (the field is 77 m high: the wind goes on growing above the roofs)
    CHECK(kWindShareMid > wind_share(0.0f));
    CHECK(kWindShareMid < wind_share(50.0f));
}

TEST_CASE("a tyre-smoke particle wholly inside the drawn volume is hidden at every point of it", "[smoke]") {
    using namespace vibe::smokevol;
    const glm::vec3 corner(100.0f, 30.0f, -40.0f), e = extent_outer();
    uint32_t s = 12345u;
    auto rnd = [&] { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; };
    int hidden = 0;
    for (int n = 0; n < 4000; ++n) {
        const glm::vec3 p = corner + (glm::vec3(rnd(), rnd(), rnd()) * 1.2f - 0.1f) * e;
        const float r = 0.2f + 4.0f * rnd();
        if (!hidden_whole(p, r, corner)) continue;
        ++hidden;
        // every point of the ball: the volume's share is all of it (the particle's is nothing)
        for (int k = 0; k < 16; ++k) {
            glm::vec3 d(rnd() - 0.5f, rnd() - 0.5f, rnd() - 0.5f);
            d = glm::normalize(d + glm::vec3(1e-4f)) * r;
            CHECK(outer_weight((p + d - corner) / e) == 1.0f);
        }
    }
    CHECK(hidden > 100);
    // near a side face, the top, or outside: not hidden (it shows there - the hand-over)
    CHECK_FALSE(hidden_whole(corner + glm::vec3(4.0f, 5.0f, 25.0f), 0.5f, corner));
    CHECK_FALSE(hidden_whole(corner + glm::vec3(25.0f, e.y - 2.0f, 25.0f), 0.5f, corner));
    CHECK_FALSE(hidden_whole(corner + glm::vec3(-3.0f, 5.0f, 25.0f), 0.5f, corner));
    CHECK(hidden_whole(corner + glm::vec3(25.0f, 5.0f, 25.0f), 0.5f, corner));
}

// ---- fifth round (2026-12-04): the smoke's MASS for the simulated volume, and where the three grids lie
TEST_CASE("tyre smoke mass: by the friction's power once the rubber is hot; nothing from a tyre that grips", "[smoke]") {
    using namespace vibe::car_smoke;
    auto mass_after = [](Tyre& t, const WheelIn& w, float seconds) { float m = 0.0f; for (int i = 0; i < int(seconds * 120.0f); ++i) m = tyre_step(t, w, 1.0f / 120.0f).mass; return m; };
    // rolling and gripping: none, at any speed
    for (float v : { 3.0f, 15.0f, 40.0f }) { Tyre t; CHECK(mass_after(t, rolling(v), 6.0f) == 0.0f); }
    // a burnout: nothing in the first tenth of a second (the rubber is cold), then more and more, up to what the
    // sliding puts in - and never more than the patch can burn
    WheelIn burn; burn.contact = true; burn.wheel_speed = 22.0f; burn.v_long = 0.0f;
    Tyre t;
    CHECK(mass_after(t, burn, 0.1f) == 0.0f);
    const float m1 = mass_after(t, burn, 0.15f), m3 = mass_after(t, burn, 3.0f);
    CHECK(m1 > 0.0f);
    CHECK(m3 > 3.0f * m1);
    CHECK(m3 == Approx(std::min(slide_power(burn) / kMassPower + kFume, kMassMax)).margin(0.02));
    WheelIn wild = burn; wild.wheel_speed = 60.0f;
    Tyre tw;
    CHECK(mass_after(tw, wild, 4.0f) == Approx(kMassMax));
    // half the sliding speed (once hot): about half the mass - the smoke is what the friction burns off
    Tyre th; WheelIn half = burn; half.wheel_speed = 11.4f;
    mass_after(th, burn, 3.0f);
    const float mh = tyre_step(th, half, 1e-4f).mass;
    CHECK(mh == Approx(0.5f * m3).margin(0.08f));
    // twice the load on the wheel: twice the power, twice the smoke (a locked front wheel under braking)
    WheelIn slide = rolling(20.0f); slide.v_lat = 9.0f;
    WheelIn heavy = slide; heavy.load = 2.0f;
    Tyre ta, tb;
    for (int i = 0; i < 600; ++i) { ta.heat = tb.heat = kSmokeFull + 1.0f; }
    CHECK(tyre_step(tb, heavy, 1e-4f).mass == Approx(2.0f * tyre_step(ta, slide, 1e-4f).mass).margin(0.08f));
    // the wheels stop spinning: the hot tyre still fumes a little, less every second, and is clear in ten
    const float fume0 = tyre_step(t, rolling(5.0f), 1e-4f).mass;
    CHECK(fume0 > 0.0f);
    CHECK(fume0 <= kFume + 1e-4f);
    const float fume2 = mass_after(t, rolling(5.0f), 2.0f);
    CHECK(fume2 < fume0);
    CHECK(mass_after(t, rolling(5.0f), 10.0f) == 0.0f);
    // a wet road: less; earth, the air, switched off: none
    Tyre tx; WheelIn wet = burn; wet.wet = 1.0f;
    CHECK(mass_after(tx, wet, 3.0f) < 0.5f * m3);
    Tyre te; WheelIn earth = burn; earth.surface = Earth;
    CHECK(mass_after(te, earth, 3.0f) == 0.0f);
    Tyre tq;
    float mq = 0.0f; for (int i = 0; i < 360; ++i) mq = tyre_step(tq, burn, 1.0f / 120.0f, 0).mass;
    CHECK(mq == 0.0f);
}

TEST_CASE("the three smoke grids: each cell four of the one inside, each grid holds the finer one well inside its fade", "[smoke]") {
    using namespace vibe::smokevol;
    CHECK(kLevels == 3);
    CHECK(cell_of(1) == Approx(4.0f * cell_of(0)));
    CHECK(cell_of(2) == Approx(4.0f * cell_of(1)));
    CHECK(extent_of(2).x == Approx(204.8f));
    CHECK(extent_of(2).y == Approx(76.8f));
    CHECK(float(kFloorN) * kFloorCellField == Approx(extent_field().x));
    const float reach = 2.8f;
    for (const glm::vec3 car : { glm::vec3(10.0f, 5.0f, 20.0f), glm::vec3(-733.3f, 41.7f, 1912.9f), glm::vec3(1689.5f, 35.96f, 837.2f) })
        for (const glm::vec3 off : { glm::vec3(0.0f), glm::vec3(60.0f, 0.0f, -45.0f), glm::vec3(-9.0f, 0.0f, 80.0f), glm::vec3(300.0f, 0.0f, 300.0f) })
            for (const bool anchored : { true, false }) {
                // the smoke is thought anywhere - near, far off, hundreds of metres away: the grids still nest
                const Cascade cs = place_cascade(car + off, car + off * 2.0f, car - off * 3.0f, car, reach, anchored);
                const glm::ivec3 c1 = origin_cell(cs.focus[0], car.y), c2 = origin_cell_outer(cs.focus[1], car.y), c3 = origin_cell_field(cs.focus[2], car.y);
                const glm::vec3 lo2 = origin_world_outer(c2), hi2 = lo2 + extent_outer(), lo3 = origin_world_field(c3), hi3 = lo3 + extent_field();
                // the field's corner: whole steps of its ground lattice, which is whole cells of the cloud grid
                const int per = int(kFloorCellField / kCellField + 0.5f);
                CHECK(c3.x % per == 0); CHECK(c3.z % per == 0);
                CHECK(std::abs(lo3.x / kFloorCell - std::round(lo3.x / kFloorCell)) < 1e-2f);
                const glm::vec2 p = FloorMap::place(floor_first_field(c3).x, floor_first_field(c3).y, kFloorCellField);
                CHECK(p.x == Approx(lo3.x + 0.5f * kFloorCellField).margin(1e-2));
                // the cloud grid lies inside the field, beyond the field's fade: what it holds is drawn in full
                CHECK(lo2.x >= lo3.x + kFieldFadeSide); CHECK(lo2.z >= lo3.z + kFieldFadeSide);
                CHECK(hi2.x <= hi3.x - kFieldFadeSide); CHECK(hi2.z <= hi3.z - kFieldFadeSide);
                CHECK(lo2.y >= lo3.y); CHECK(hi2.y <= hi3.y - kFieldFadeTop);
                if (anchored) {
                    // a smoking car: its wheels are inside the finest grid, the finest inside the cloud grid, and smoke
                    // made at the car is the field's to show - no particles needed
                    const glm::vec3 lo1 = origin_world(c1), hi1 = lo1 + extent();
                    CHECK(lo1.x >= lo2.x + kOuterFadeSide); CHECK(hi1.x <= hi2.x - kOuterFadeSide);
                    CHECK(lo1.z >= lo2.z + kOuterFadeSide); CHECK(hi1.z <= hi2.z - kOuterFadeSide);
                    CHECK(car.x - reach > lo1.x + 1.5f); CHECK(car.x + reach < hi1.x - 1.5f);
                    CHECK(in_field(car + glm::vec3(0.0f, 0.3f, 0.0f), glm::vec4(lo3, 1.0f)));
                    CHECK_FALSE(in_field(car + glm::vec3(0.0f, 0.3f, 0.0f), glm::vec4(lo3, 0.0f)));      // (the field is not live: nothing holds it)
                }
            }
}

TEST_CASE("the smoke field stands still while a smoking car lays a trail through it, and follows only when the car nears its side", "[smoke]") {
    using namespace vibe::smokevol;
    // a car smokes as it drives 400 m along +x at 25 m/s; the grids are placed every frame from where they were
    const float reach = 2.8f, dt = 1.0f / 60.0f;
    glm::vec3 car(100.0f, 12.0f, -40.0f);
    Cascade cs = place_cascade(car, car, car, car, reach, true);
    const glm::ivec3 first = origin_cell_field(cs.focus[2], car.y);
    float still_until = -1.0f;
    int moves = 0;
    glm::ivec3 last = first;
    for (float x = 0.0f; x < 400.0f; x += 25.0f * dt) {
        car.x = 100.0f + x;
        // (as car_smoke.cpp: the finest grid's wish trails the car a little, the cloud's follows it, the field's follows the cloud's slowly)
        const glm::vec3 want = car - glm::vec3(2.0f, 0.0f, 0.0f);
        const glm::vec3 want2 = cs.focus[1] + (want - cs.focus[1]) * (1.0f - std::exp(-dt / 3.0f));
        const glm::vec3 want3 = cs.focus[2] + (want2 - cs.focus[2]) * (1.0f - std::exp(-dt / 12.0f));
        cs = place_cascade(want, want2, want3, car, reach, true);
        const glm::ivec3 c3 = origin_cell_field(cs.focus[2], car.y);
        if (c3 != last) { ++moves; if (still_until < 0.0f) still_until = x; last = c3; }
        // the car is always inside the field, well away from its fade: its smoke is the volume's
        const glm::vec3 lo3 = origin_world_field(c3);
        REQUIRE(in_field(car + glm::vec3(0.0f, 0.3f, 0.0f), glm::vec4(lo3, 1.0f)));
        REQUIRE(car.x - lo3.x > kFieldHold - kFloorCellField);
        REQUIRE(lo3.x + extent_field().x - car.x > kFieldHold - kFloorCellField);
    }
    // it did not move for the first metres at all (a slide, a burnout that creeps: the smoke stays where it was made) ...
    CHECK(still_until > 6.0f);
    // ... and over 400 m it moved in whole lattice steps, far fewer than the car's travel in cells
    CHECK(moves >= 20);
    CHECK(moves <= int(400.0f / kFloorCellField) + 2);
    CHECK((last.x - first.x) % int(kFloorCellField / kCellField + 0.5f) == 0);
    CHECK(last.z == first.z);
    // the car stops smoking and drives on: the grids stay with the smoke
    const Cascade left = place_cascade(cs.focus[0], cs.focus[1], cs.focus[2], car + glm::vec3(500.0f, 0.0f, 0.0f), reach, false);
    CHECK(glm::distance(left.focus[0], cs.focus[0]) < 1e-3f);
    CHECK(glm::distance(left.focus[1], cs.focus[1]) < 1e-3f);
    CHECK(glm::distance(left.focus[2], cs.focus[2]) < 1e-3f);
}

TEST_CASE("the smoke grids' clocks: the cloud steps every second step of the finest, the field every fourth", "[smoke]") {
    using namespace vibe::smokevol;
    int n[kLevels] = {};
    for (unsigned s = 0; s < 240; ++s) for (int l = 0; l < kLevels; ++l) if (level_steps(l, s)) ++n[l];
    CHECK(n[0] == 240); CHECK(n[1] == 120); CHECK(n[2] == 60);
    // never all three coarse grids' work in a frame that the others have none: the field's step falls on a step of the cloud's
    for (unsigned s = 0; s < 16; ++s) if (level_steps(2, s)) CHECK(level_steps(1, s));
    // the fades: wider the coarser the grid
    CHECK(fade_side_of(0) < fade_side_of(1)); CHECK(fade_side_of(1) < fade_side_of(2));
    CHECK(field_weight(glm::vec3(0.5f, 0.2f, 0.5f)) == 1.0f);
    CHECK(field_weight(glm::vec3(0.02f, 0.2f, 0.5f)) < 0.2f);
    CHECK(field_weight(glm::vec3(0.5f, 0.02f, 0.5f)) == 1.0f);          // down at the ground: all there
}

TEST_CASE("the ground lattice under the smoke field has its own spacing", "[smoke]") {
    using namespace vibe::smokevol;
    FloorMap m(kFloorCellField);
    int asked = 0;
    const int missing = m.fill(-3, 7, glm::vec2(40.0f, 90.0f), 24, [&](float x, float z) { ++asked; return 0.01f * x + 0.02f * z; });
    CHECK(asked == 24);
    CHECK(missing == kFloorN * kFloorN - 24);
    // the first ones asked for are those round the car, and each height is the one at ITS lattice point (6.4 m apart)
    const int cx = int(std::floor(40.0f / kFloorCellField)), cz = int(std::floor(90.0f / kFloorCellField));
    float h = 0.0f;
    REQUIRE(m.get(cx, cz, h));
    const glm::vec2 p = FloorMap::place(cx, cz, kFloorCellField);
    CHECK(h == Approx(0.01f * p.x + 0.02f * p.y));
    CHECK(std::abs(p.x - 40.0f) <= kFloorCellField);
}

TEST_CASE("the smoke's carried detail: two patterns started afresh in turn, the one about to start has no weight", "[smoke]") {
    using namespace vibe::smokevol;
    for (int l = 0; l < kLevels; ++l) {
        const float T = seed_period(l);
        // (the simulation's clock wraps at 1000 s: a whole number of periods, or the patterns would jump there)
        CHECK(std::abs(1000.0f / T - std::round(1000.0f / T)) < 1e-3f);
        if (l > 0) CHECK(T > seed_period(l - 1));       // the coarser grid's air is slower: its patterns are carried for longer
        SeedPhase was = seed_phase(0.0f, T);
        for (float t = 0.01f; t < 3.0f * T; t += 0.01f) {
            const SeedPhase s = seed_phase(t, T);
            CHECK(s.wa >= 0.0f); CHECK(s.wb >= 0.0f);
            CHECK(s.wa + s.wb == Approx(1.0f));
            // a pattern that has just started (its count went up) is not seen yet, and comes in slowly
            if (s.ia != was.ia) { CHECK(s.wa < 0.03f); CHECK(s.ta < 0.011f); }
            if (s.ib != was.ib) { CHECK(s.wb < 0.03f); CHECK(s.tb < 0.011f); }
            CHECK(std::abs(s.wa - was.wa) < 0.03f);     // no pop from one step to the next
            CHECK(s.ta >= 0.0f); CHECK(s.ta <= T); CHECK(s.tb >= 0.0f); CHECK(s.tb <= T);
            was = s;
        }
        // the two are half a period apart: when one starts, the other is at its full weight
        const SeedPhase h = seed_phase(0.5f * T + 1e-3f, T);
        CHECK(h.wa > 0.99f); CHECK(h.tb < 0.01f);
    }
}

TEST_CASE("the smoke's detail: each grid gets the sizes under its own cells, none finer than can be told apart", "[smoke]") {
    using namespace vibe::smokevol;
    auto sum = [](const Bands& b) { return b.w[0] + b.w[1] + b.w[2] + b.w[3]; };
    // seen from close by, in the finest grid: the two smallest sizes, nothing a cell of 0.1 m holds by itself
    const Bands f = detail_bands(1.0f, 0.0f, 0.0f, 0.01f);
    CHECK(sum(f) == Approx(1.0f));
    CHECK(f.w[0] > 0.3f); CHECK(f.w[1] > 0.3f); CHECK(f.w[2] == 0.0f); CHECK(f.w[3] == 0.0f);
    // the cloud (cells of 0.4 m) seen from close by: lumps from 3 cm up to 2 m - what carries the look once the smoke
    // has left the finest grid
    const Bands c = detail_bands(0.0f, 1.0f, 0.0f, 0.01f);
    CHECK(sum(c) == Approx(1.0f));
    CHECK(c.w[0] > 0.1f); CHECK(c.w[1] > 0.3f); CHECK(c.w[2] > 0.2f); CHECK(c.w[3] == 0.0f);
    // the field: nothing under 12 cm, and its widest lumps are metres
    const Bands d = detail_bands(0.0f, 0.0f, 1.0f, 0.01f);
    CHECK(d.w[0] == 0.0f); CHECK(d.w[3] > 0.2f);
    // from far away (a pixel is 0.4 m wide) or with long steps: the small sizes are left out, the weights still sum to 1
    const Bands far = detail_bands(0.0f, 1.0f, 0.0f, 0.4f);
    CHECK(far.w[0] == 0.0f); CHECK(far.w[1] == 0.0f);
    CHECK(sum(far) == Approx(1.0f));
    // between two grids: a blend, no jump
    Bands was = detail_bands(1.0f, 0.0f, 0.0f, 0.02f);
    for (float s = 0.99f; s >= 0.0f; s -= 0.01f) {
        const Bands b = detail_bands(s, 1.0f - s, 0.0f, 0.02f);
        for (int k = 0; k < 4; ++k) CHECK(std::abs(b.w[k] - was.w[k]) < 0.02f);
        was = b;
    }
}

TEST_CASE("light through smoke: a crease a few optical depths in is clearly darker than a crown", "[smoke]") {
    using namespace vibe::smokevol;
    // (sixth round: with only slow terms the lobes did not read - flat white. The crown: next to no smoke towards the
    //  sun; the crease between two lobes: two to three optical depths)
    const float crown = sun_share(-0.6f, 0.2f), crease = sun_share(-0.6f, 2.5f);
    CHECK(crease / crown < 0.78f);
    CHECK(crease / crown > 0.45f);      // ... grey, not black
}

namespace {
// seconds until a cloud of density d0, left alone, falls under `below` (turbulence fading as in the grid: 1.3 -> 0.2)
float smoke_time_to(float d0, float below, float wind) {
    float d = d0, t = 0.0f, turb = 1.3f;
    while (d > below && t < 120.0f) { d = vibe::smokevol::dilute(d, 1.0f / 60.0f, wind, turb); turb += (0.2f - turb) * 0.22f / 60.0f; t += 1.0f / 60.0f; }
    return t;
}
}  // namespace

TEST_CASE("tyre smoke dilutes: a haze within 5-9 s of the wheels stopping, clear air by 10-15 s, sooner in wind", "[smoke]") {
    using namespace vibe::smokevol;
    // (seventh round: the cloud hung as a thick wall for 30 s and longer. sigma 12: through 4 m of cloud 0.006 is a
    //  faint haze, 0.001 clear air; a burnout's cloud's core is about 6)
    const float haze_calm = smoke_time_to(6.0f, 0.006f, 0.3f), clear_calm = smoke_time_to(6.0f, 0.001f, 0.3f);
    const float haze_wind = smoke_time_to(6.0f, 0.006f, 5.0f), clear_wind = smoke_time_to(6.0f, 0.001f, 5.0f);
    CHECK(haze_calm > 5.0f); CHECK(haze_calm < 9.0f);
    CHECK(clear_calm > 6.5f); CHECK(clear_calm < 15.0f);
    CHECK(haze_wind < haze_calm - 1.0f); CHECK(haze_wind > 2.5f);
    CHECK(clear_wind < clear_calm);
    // (thick for the first seconds: no cloud that vanishes the moment the tyre stops)
    CHECK(smoke_time_to(6.0f, 0.5f, 0.3f) > 2.5f);
}

TEST_CASE("tyre smoke dilutes: spread-out smoke goes faster than a thick core, turbulence and wind speed it up", "[smoke]") {
    using namespace vibe::smokevol;
    CHECK(dilution_rate(0.05f, 1.0f, 0.3f) > 1.5f * dilution_rate(3.0f, 1.0f, 0.3f));
    CHECK(dilution_rate(1.0f, 1.0f, 1.0f) > dilution_rate(1.0f, 1.0f, 0.0f));
    CHECK(dilution_rate(1.0f, 6.0f, 0.3f) > dilution_rate(1.0f, 0.5f, 0.3f));
    // (the last trace goes to nothing, not to a veil that hangs)
    CHECK(dilute(0.0002f, 1.0f, 0.3f, 0.0f) == 0.0f);
}

TEST_CASE("tyre smoke while fed: thick at the tyre, the cloud's far end already thin", "[smoke]") {
    using namespace vibe::smokevol;
    // (a steady burnout: smoke at about 6 leaves the wheel and drifts at 1 m/s - seconds of travel are metres)
    float d = 6.0f, turb = 1.3f, at2 = 0.0f, at8 = 0.0f;
    for (int i = 1; i <= 600; ++i) {
        d = dilute(d, 1.0f / 60.0f, 0.3f, turb); turb += (0.2f - turb) * 0.22f / 60.0f;
        if (i == 120) at2 = d;
        if (i == 480) at8 = d;
    }
    CHECK(at2 > 0.3f);       // two metres off: still a wall
    CHECK(at8 < at2 / 15.0f);  // eight metres off: a fiftieth of the tyre's - thinning while the tyre still smokes
}

TEST_CASE("the smoke grids rest soon after the smoke is gone - never a minute of idle steps", "[smoke]") {
    using namespace vibe::smokevol;
    CHECK(clear_after(0.3f) < 20.0f);
    CHECK(clear_after(0.3f) > 9.0f);
    CHECK(clear_after(5.0f) < clear_after(0.3f));
}

TEST_CASE("a roll of smoke off a tyre slows gradually as it spreads and fades - not dead at once, not for ever", "[smoke]") {
    using namespace vibe::smokevol;
    // (seventh round: damp 0.25, link 0.6 as smoke_volume.cpp Tune; a roll leaving the tyre at 5 m/s, density 6)
    float d = 6.0f, v = 5.0f, turb = 1.3f, v1 = 0.0f, d1 = 0.0f;
    for (int i = 1; i <= 600; ++i) {
        const float dt = 1.0f / 60.0f;
        v *= std::exp(-roll_slowing(0.25f, 0.6f, d, 0.3f, turb) * dt);
        d = dilute(d, dt, 0.3f, turb); turb += (0.2f - turb) * 0.22f * dt;
        if (i == 60) { v1 = v; d1 = d; }
    }
    CHECK(v1 > 2.0f);            // a second off the tyre it still turns visibly
    CHECK(v1 < 4.5f);            // ... but slower
    CHECK(v < 0.3f);             // ten seconds on: all but still
    CHECK(d1 < 6.0f * 0.7f);     // ... and the spin and the smoke went together
    // (where the smoke is thin the spin goes faster than in a thick core)
    CHECK(roll_slowing(0.25f, 0.6f, 0.03f, 0.3f, 0.3f) > roll_slowing(0.25f, 0.6f, 4.0f, 0.3f, 0.3f));
}

namespace {
// (eighth round: a muscle car's rear wheel in a burnout - forwards +z, its axle +x, the tread at 30 m/s)
vibe::smokevol::Source burnout_wheel() {
    vibe::smokevol::Source s;
    s.centre = glm::vec3(0.8f, 0.33f, -1.3f); s.radius = 0.33f; s.axle = vibe::smokevol::spin_axis(glm::vec3(0, 0, 1), glm::vec3(0, 1, 0));
    s.half_width = 0.13f; s.spin = 30.0f / 0.33f; s.patch = glm::vec3(0.8f, 0.0f, -1.3f); s.smoke = 1.5f;
    s.throw_vel = glm::vec3(0.0f, 0.0f, -6.0f);
    return s;
}
}  // namespace

TEST_CASE("a roll shed off a tyre turns with the tread, its core as a solid, behind the patch", "[smoke]") {
    using namespace vibe::smokevol;
    const Source s = burnout_wheel();
    const Roll r = shed_roll(s, glm::vec3(0, 1, 0));
    CHECK(r.pos.z < s.patch.z - 0.3f);                          // behind the tyre (the throw's way)
    CHECK(r.pos.y > r.core);                                    // above the road
    const float om = roll_omega(r);
    CHECK(om > 4.0f);                                           // ... turning fast: two thirds of a turn a second and more
    CHECK(om < 9.0f);                                           // ... not a blur: a picture 0.08 s later shows it turned by under 45 degrees
    // its bottom goes the tread's way at the road (backwards), its top forwards: up and over, as the wheel turns
    CHECK(roll_turn(r, r.pos - glm::vec3(0, 0.05f, 0)).z < 0.0f);
    CHECK(roll_turn(r, r.pos + glm::vec3(0, 0.05f, 0)).z > 0.0f);
    // the core turns as a solid: the speed grows with the distance from the axis, near om x r
    const float v1 = glm::length(roll_turn(r, r.pos + glm::vec3(0, 0.02f, 0)));
    CHECK(v1 == Approx(om * 0.02f).epsilon(0.05));
    // ... and falls off outside it
    CHECK(glm::length(roll_turn(r, r.pos + glm::vec3(0, 4.0f * r.core, 0))) < glm::length(roll_turn(r, r.pos + glm::vec3(0, r.core, 0))));
    // and only along its own length: nothing a metre to the side of the tyre
    CHECK(glm::length(roll_turn(r, r.pos + glm::vec3(1.0f, 0.05f, 0))) < 1e-3f);
}

TEST_CASE("a roll slows gradually as it grows and fades: half a turn and more in its first second, still turning at 2 s", "[smoke]") {
    using namespace vibe::smokevol;
    std::vector<Roll> rolls{ shed_roll(burnout_wheel(), glm::vec3(0, 1, 0)) };
    const float om0 = roll_omega(rolls[0]), c0 = rolls[0].core, z0 = rolls[0].pos.z;
    float angle = 0.0f, om_prev = om0, om1 = 0.0f, c1 = 0.0f, z1 = 0.0f;
    bool slowing = true;
    for (int i = 1; i <= 180 && !rolls.empty(); ++i) {
        rolls_step(rolls, 1.0f / 60.0f, glm::vec3(0, 1, 0), 0.0f, glm::vec3(0.3f, 0, 0));
        if (rolls.empty()) break;
        const float om = roll_omega(rolls[0]);
        slowing = slowing && om <= om_prev + 1e-4f;
        om_prev = om;
        if (i <= 60) angle += om / 60.0f;
        if (i == 60) { om1 = om; c1 = rolls[0].core; z1 = rolls[0].pos.z; }
    }
    CHECK(slowing);                                         // never speeds up again
    CHECK(angle > 3.14159f);                                // half a turn and more in the first second: a viewer sees it go over
    CHECK(om1 < 0.5f * om0);                                // a second on: clearly slower ...
    CHECK(om1 > 0.15f * om0);                               // ... not stopped
    CHECK(c1 > 1.15f * c0);                                 // ... and wider
    CHECK(z1 < z0 - 0.5f);                                  // ... and carried off behind the tyre
    REQUIRE(!rolls.empty());                                // still there at 3 s ...
    CHECK(std::abs(roll_omega(rolls[0])) < 0.15f * om0);    // ... turning slowly
    // and left long enough, it is gone
    for (int i = 0; i < 60 * 20 && !rolls.empty(); ++i) rolls_step(rolls, 1.0f / 60.0f, glm::vec3(0, 1, 0), 0.0f, glm::vec3(0.3f, 0, 0));
    CHECK(rolls.empty());
}

TEST_CASE("a roll near the road rolls along it the way the air under it goes; two rolls orbit each other", "[smoke]") {
    using namespace vibe::smokevol;
    Roll r = shed_roll(burnout_wheel(), glm::vec3(0, 1, 0));
    r.jet = glm::vec3(0.0f);
    std::vector<Roll> one{ r };
    rolls_step(one, 0.1f, glm::vec3(0, 1, 0), 0.0f, glm::vec3(0.0f));
    CHECK(one[0].vel.z < -0.2f);            // its mirror image pushes it backwards, the way its bottom turns
    // two of the same sense side by side (high above the road): they turn round each other
    Roll a = r, b = r;
    a.pos = glm::vec3(0.0f, 50.0f, 0.0f); b.pos = glm::vec3(0.0f, 50.0f, -0.4f);
    std::vector<Roll> two{ a, b };
    rolls_step(two, 0.01f, glm::vec3(0, 1, 0), 0.0f, glm::vec3(0.0f));
    CHECK(std::abs(two[0].vel.y) > 0.3f);   // each moves across the line between them
    CHECK(two[0].vel.y * two[1].vel.y < 0.0f);
}

TEST_CASE("a wheel's puffs average to one, each begins with a burst, a full set of rolls keeps the strongest", "[smoke]") {
    using namespace vibe::smokevol;
    PuffClock c;
    float sum = 0.0f, peak = 0.0f; int starts = 0;
    for (int i = 0; i < 60 * 20; ++i) {
        if (puff_step(c, 1.0f / 60.0f, 3.2f, 1)) ++starts;
        const float v = puff_value(c.t, c.len, 0.8f);
        sum += v; peak = std::max(peak, v);
    }
    CHECK(sum / 1200.0f == Approx(1.0f).margin(0.12f));
    CHECK(starts >= 50); CHECK(starts <= 80);               // about 3.2 a second for 20 s
    CHECK(peak > 2.0f);                                     // a burst at the start of each
    CHECK(puff_value(0.2f, 0.3f, 0.0f) == Approx(1.0f));   // steady when puffs are off
    std::vector<Roll> rolls;
    Roll weak = shed_roll(burnout_wheel(), glm::vec3(0, 1, 0)); weak.gamma *= 0.1f;
    for (int i = 0; i < kMaxRolls; ++i) rolls_add(rolls, weak);
    rolls_add(rolls, shed_roll(burnout_wheel(), glm::vec3(0, 1, 0)));
    CHECK(int(rolls.size()) == kMaxRolls);
    CHECK(std::max_element(rolls.begin(), rolls.end(), [](const Roll& x, const Roll& y) { return x.gamma < y.gamma; })->gamma > weak.gamma * 5.0f);
}

// ---- the particle layer (ninth round: engine/smoke_tracers.h)
#include "engine/smoke_tracers.h"

TEST_CASE("smoke tracers: equal masses, the wheel's mass rate kept, none on low", "[smoke]") {
    using namespace vibe::smoketrc;
    const Tune k;
    CHECK(budget_of(0).tracers == 0);
    CHECK(budget_of(2).tracers >= 500000);
    CHECK(budget_of(1).tracers < budget_of(2).tracers);
    const float m0 = tracer_mass(budget_of(2).tracers, k);
    float acc = 0.0f, made = 0.0f;
    for (int i = 0; i < 600; ++i) made += float(tracers_for(k.mass_rate / 60.0f, m0, acc)) * m0;     // ten seconds at full smoke
    CHECK(made == Approx(k.mass_rate * 10.0f).epsilon(0.01));
    // what the budget allows: a wheel at full smoke fills it in lifetime_fill seconds
    CHECK(k.mass_rate / m0 * k.lifetime_fill == Approx(float(budget_of(2).tracers)).epsilon(0.001));
    float va = 0.0f; int nv = 0;
    for (int i = 0; i < 60; ++i) nv += vortons_for(1.0f, k.vrate, 1.0f / 60.0f, va);
    CHECK(nv == Approx(k.vrate).margin(1.0));
}

TEST_CASE("smoke tracers: a vorton turns the air round its axis and slows as its core grows", "[smoke]") {
    using namespace vibe::smoketrc;
    Vorton v; v.pos = glm::vec3(0.0f); v.alpha = glm::vec3(0.004f, 0.0f, 0.0f); v.sigma = 0.03f;
    // right-handed about +x: above it the air goes +z... (cross(alpha, r) direction)
    const glm::vec3 above = vorton_velocity(v, glm::vec3(0.0f, 0.05f, 0.0f));
    CHECK(above.z > 0.0f);
    CHECK(vorton_velocity(v, glm::vec3(0.0f, -0.05f, 0.0f)).z < 0.0f);
    // regularised: finite at its middle, falling off far away
    CHECK(glm::length(vorton_velocity(v, glm::vec3(0.0f))) < 1e-6f);
    CHECK(glm::length(vorton_velocity(v, glm::vec3(0.0f, 0.5f, 0.0f))) < 0.1f * glm::length(above));
    const float s0 = 0.5f * 3.0f * 3.0f * 0.26f / 300.0f;
    CHECK(vorton_strength(3.0f, 0.26f, 300.0f) == Approx(s0));
    // its life: wider and weaker, so the circling near it slows gradually
    const float w0 = glm::length(above);
    float prev = w0;
    bool slower = true;
    for (int i = 0; i < 120; ++i) { vorton_age(v, 1.0f / 60.0f, 0.4f); const float w = glm::length(vorton_velocity(v, glm::vec3(0.0f, 0.05f, 0.0f))); slower = slower && w <= prev + 1e-7f; prev = w; }
    CHECK(slower);
    CHECK(v.sigma > 0.03f * 1.5f);
    CHECK(prev > 0.01f * w0);       // (two seconds on: far slower at 5 cm - the core is 18 cm wide now - not stopped)
    CHECK(prev < 0.6f * w0);
    // stretching along its own axis strengthens it, held to the cap
    glm::mat3 J(0.0f); J[0][0] = 2.0f;          // d u_x / d x = 2: the air pulls it out along x
    const glm::vec3 a1 = vorton_stretch(v.alpha, J, 0.1f, 1.0f);
    CHECK(a1.x > v.alpha.x);
    CHECK(glm::length(vorton_stretch(v.alpha, J, 10.0f, glm::length(v.alpha) * 2.0f)) == Approx(glm::length(v.alpha) * 2.0f));
}

TEST_CASE("smoke tracers: an RK2 step follows a turning air closely, the splat keeps the mass", "[smoke]") {
    using namespace vibe::smoketrc;
    // a solid turn at 5 rad/s about the origin: a place 0.2 m out stays 0.2 m out (Euler would spiral outwards)
    auto turn = [](glm::vec3 p) { return glm::vec3(-p.y, p.x, 0.0f) * 5.0f; };
    glm::vec3 p(0.2f, 0.0f, 0.0f);
    for (int i = 0; i < 60; ++i) p = advect_rk2(p, 1.0f / 60.0f, turn);
    CHECK(glm::length(p) == Approx(0.2f).epsilon(0.01));
    CHECK(std::atan2(p.y, p.x) == Approx(5.0f - 6.2831853f).margin(0.02));     // five radians round
    // the splat's eight shares sum to one wherever the place lies
    for (const glm::vec3 g : { glm::vec3(10.3f, 5.7f, 20.01f), glm::vec3(7.5f, 7.5f, 7.5f), glm::vec3(1.99f, 3.0f, 4.2f) }) {
        const Splat s = splat_of(g);
        float sum = 0.0f;
        glm::vec3 mean(0.0f);
        for (int k = 0; k < 8; ++k) { sum += s.w[k]; mean += s.w[k] * (glm::vec3(s.cell[k]) + 0.5f); }
        CHECK(sum == Approx(1.0f));
        CHECK(glm::length(mean - g) < 1e-4f);        // ... and its middle is the place itself
    }
    // the kernel widens with age; the box is whole inside and hands over towards its sides
    CHECK(tracer_radius(0.0f) == Approx(Tune{}.r0));
    CHECK(tracer_radius(3.0f) > 4.0f * tracer_radius(0.0f));
    CHECK(box_weight(glm::vec3(0.5f)) == Approx(1.0f));
    CHECK(box_weight(glm::vec3(0.5f, 0.99f, 0.5f)) < 0.2f);
    CHECK(box_weight(glm::vec3(1.2f, 0.5f, 0.5f)) == 0.0f);
}

// ---- 2026-12-04: ONE FLUID FOR ALL CAR SMOKE - a damaged engine's smoke and a wheel's dust go into the same grids as the
//      tyres' burnt rubber, each its own kind (engine/smoke_volume.h Kind, KindTune; engine/car_smoke.h dust_step, engine_smoke)
TEST_CASE("smoke kinds: a source's kind and soot survive the packing the fluid reads", "[smoke]") {
    using namespace vibe::smokevol;
    for (int k = 0; k < 4; ++k)
        for (float s : { 0.0f, 0.3f, 0.95f }) {
            const float w = pack_kind(k, s);
            CHECK(kind_of_packed(w) == k);
            CHECK(soot_of_packed(w) == Approx(s).margin(1e-4));
        }
    CHECK(kind_share(KTyre, 0.7f) == glm::vec2(0.0f));
    CHECK(kind_share(KDust, 0.7f) == glm::vec2(1.0f, 0.0f));
    CHECK(kind_share(KEngine, 0.7f).y == Approx(0.7f));
}


// ---- 2026-12-07: FIRE IN THE SAME FLUID - a fire's flame is burning gas in the smoke grids (engine/smoke_volume.h FlameTune)
TEST_CASE("flame in the smoke fluid: it burns out within a second into soot, hot and bright when fresh", "[smoke]") {
    using namespace vibe::smokevol;
    const FlameTune k;
    // burns out: half within a quarter of a second, next to nothing after a second (tongues, not a lasting glow)
    float f = 1.0f, soot = 0.0f;
    for (int i = 0; i < 15; ++i) { soot += flame_soot(f, 1.0f / 60.0f, k); f = flame_left(f, 1.0f / 60.0f, k); }
    CHECK(f < 0.5f); CHECK(f > 0.3f);
    for (int i = 0; i < 45; ++i) { soot += flame_soot(f, 1.0f / 60.0f, k); f = flame_left(f, 1.0f / 60.0f, k); }
    CHECK(f < 0.06f);
    // what burnt became soot (most of it: a car fire's smoke is black)
    CHECK(soot == Approx((1.0f - f) * k.soot_after).margin(1e-4));
    // the colour: fresh flame yellow-white and brightest, burning out orange then a dull red, out dark
    const glm::vec3 hot = flame_colour(1.0f, k), mid = flame_colour(0.4f, k), cool = flame_colour(0.1f, k);
    CHECK(hot.g / hot.r > 0.6f);
    CHECK(mid.g / mid.r < hot.g / hot.r); CHECK(cool.g / cool.r < mid.g / mid.r);
    CHECK(hot.r > mid.r); CHECK(mid.r > cool.r);
    CHECK(glm::length(flame_colour(0.0f, k)) == Approx(0.0f));
    CHECK(kind_share(KFlame, 0.5f) == glm::vec2(0.0f));      // (a flame source adds no dust or soot of its own: its soot is what burns out)
}

TEST_CASE("smoke kinds: tyre smoke white, dust tan, soot black - a little soot greys a whole plume", "[smoke]") {
    using namespace vibe::smokevol;
    const KindTune k;
    const glm::vec3 tyre = kind_albedo(0.0f, 0.0f), dust = kind_albedo(1.0f, 0.0f), soot = kind_albedo(0.0f, 1.0f);
    CHECK(tyre.r > 0.85f); CHECK(tyre.b > tyre.r);                           // (white with a little blue)
    CHECK(dust.r > dust.g); CHECK(dust.g > dust.b); CHECK(dust.r < 0.7f);     // (tan, darker than the rubber's smoke)
    CHECK(soot.g < 0.1f);                                                     // (black)
    // soot darkens out of proportion to its share: a fifth of soot takes away more than a fifth of the light
    const float l20 = kind_albedo(0.0f, 0.2f).g;
    CHECK(l20 < tyre.g - 0.2f * (tyre.g - k.soot.g));
    CHECK(l20 > soot.g);
}

TEST_CASE("smoke kinds: dust falls, weighs and is gone sooner than tyre smoke", "[smoke]") {
    using namespace vibe::smokevol;
    CHECK(settle_speed(0.0f) == 0.0f);                    // (tyre and engine smoke do not fall)
    CHECK(settle_speed(1.0f) == Approx(0.25f));           // (dust grains of 50-100 um: a quarter of a metre a second)
    CHECK(settle_speed(0.5f) == Approx(0.125f));
    CHECK(dust_sink(0.0f) == 0.0f);
    CHECK(dust_sink(10.0f) == Approx(dust_sink(3.0f)));   // (held: the thickest dust sinks no faster)
    // the same cloud left alone: dust clears sooner
    auto clear_t = [](float fd) { float d = 4.0f, t = 0.0f; while (d > 0.001f && t < 60.0f) { d = dilute_kind(d, 0.05f, 1.0f, 0.3f, fd); t += 0.05f; } return t; };
    const float t_tyre = clear_t(0.0f), t_dust = clear_t(1.0f);
    CHECK(t_dust < 0.8f * t_tyre);
    CHECK(t_dust > 0.4f * t_tyre);                        // (but it still hangs a while: a trail, not a puff)
}

TEST_CASE("dust off unmade ground: by the wheel's speed, much more sliding, little when wet, none on the road", "[smoke]") {
    car_smoke::WheelIn w = rolling(15.0f);
    w.surface = car_smoke::Earth;
    const auto roll = car_smoke::dust_step(w, 0.0f);
    CHECK(roll.mass > 0.1f);
    CHECK(roll.rate > 5.0f);
    car_smoke::WheelIn slow = rolling(1.2f); slow.surface = car_smoke::Earth;
    CHECK(car_smoke::dust_step(slow, 0.0f).mass == Approx(0.0f));      // (a walking pace throws nothing)
    car_smoke::WheelIn slide = w; slide.wheel_speed = 24.0f;               // (spinning 9 m/s over the ground)
    CHECK(car_smoke::dust_step(slide, 0.0f).mass > 2.5f * roll.mass);
    CHECK(car_smoke::dust_step(w, 1.0f).mass < 0.2f * roll.mass);          // (rain: the earth is wet)
    car_smoke::WheelIn road = w; road.surface = car_smoke::Asphalt;
    CHECK(car_smoke::dust_step(road, 0.0f).mass == 0.0f);
    car_smoke::WheelIn air = w; air.contact = false;
    CHECK(car_smoke::dust_step(air, 0.0f).mass == 0.0f);
}

TEST_CASE("a damaged engine smokes below 75 %: pale and thin first, black and thick when it is nearly gone, hot so it climbs", "[smoke]") {
    CHECK(car_smoke::engine_smoke(1.0f).mass == 0.0f);
    CHECK(car_smoke::engine_smoke(0.8f).mass == 0.0f);
    const auto light = car_smoke::engine_smoke(0.65f), bad = car_smoke::engine_smoke(0.3f), dead = car_smoke::engine_smoke(0.05f);
    CHECK(light.mass > 0.0f);
    CHECK(light.mass < bad.mass); CHECK(bad.mass < dead.mass);
    CHECK(light.soot < 0.2f);                     // (steam and a little oil: pale grey)
    CHECK(dead.soot > 0.9f);                      // (a black column)
    CHECK(light.soot < bad.soot);
    CHECK(dead.heat > light.heat); CHECK(light.heat > 1.0f);     // (hotter than tyre smoke at a wheel, which is at most 1)
    CHECK(dead.rise > light.rise);
    CHECK(dead.bright < 0.15f); CHECK(light.bright > 0.8f);      // (the particles' look where the volume does not reach)
    // (2026-12-05: a plume the car shows through - a third of a hard burnout wheel's mass at most, wisps at 60 %)
    CHECK(car_smoke::engine_smoke(0.15f).mass < 0.15f);
    CHECK(car_smoke::engine_smoke(0.6f).mass < 0.1f);
}

TEST_CASE("smoke kinds: carried as a share of the corrected density - not lost step by step", "[smoke]") {
    using namespace vibe::smokevol;
    // (a cloud a third dust, carried 300 steps; the correction takes some per cent off or puts it on, unevenly)
    float d = 1.0f, t = 1.0f / 3.0f;
    for (int s = 0; s < 300; ++s) {
        const float corr = d * (1.0f + 0.05f * std::sin(1.7f * float(s)));
        t = carried_kind(t, d, corr);
        d = corr;
    }
    CHECK(t / d == Approx(1.0f / 3.0f).epsilon(1e-4));        // (still a third dust)
    CHECK(carried_kind(0.3f, 1.0f, 2.0f) == Approx(0.6f));
    CHECK(carried_kind(0.5f, 0.0f, 1.0f) == Approx(1.0f));      // (nothing carried yet: at most all of it)
    CHECK(carried_kind(0.0f, 0.0f, 1.0f) == 0.0f);
}

// ---- 2026-12-05: THE DUST OF EVERY CAR ON LOOSE GROUND, carried by the particle layer as well as the grids (engine/car_smoke.h
//      ground_dust, dust_step, dust_throw; engine/smoke_tracers.h DustTune, dust_grain_step)
TEST_CASE("dust by the ground: a dirt road most, sand and scree less, a field little, none on the road, in snow or in water", "[smoke][dust]") {
    const auto road = car_smoke::ground_dust(0, false), grass = car_smoke::ground_dust(1, false), sand = car_smoke::ground_dust(2, false);
    const auto snow = car_smoke::ground_dust(3, false), rock = car_smoke::ground_dust(4, false), dirt = car_smoke::ground_dust(4, true);
    CHECK(road.loose == 0.0f); CHECK(snow.loose == 0.0f);
    CHECK(dirt.loose == 1.0f);
    CHECK(sand.loose > rock.loose); CHECK(rock.loose > grass.loose); CHECK(grass.loose > 0.0f);
    CHECK(car_smoke::ground_dust(4, true, 0.3f).loose == 0.0f);      // (a wheel in a ford)
    CHECK(car_smoke::ground_dust(1, true).loose == 1.0f);            // (a dirt road is a dirt road whatever grows beside it)
    // the colour: tan-brown earth, pale sand, darker field earth - never grey-white like the tyres' smoke
    for (const auto& g : { dirt, sand, grass, rock }) { CHECK(g.color.r >= g.color.g); CHECK(g.color.g >= g.color.b); CHECK(g.color.r < 0.8f); }
    CHECK(sand.color.r > dirt.color.r); CHECK(grass.color.r < dirt.color.r);
    // and the dust follows it
    car_smoke::WheelIn w = rolling(14.0f); w.surface = car_smoke::Earth;
    CHECK(car_smoke::dust_step(w, 0.0f, grass.loose).mass < 0.5f * car_smoke::dust_step(w, 0.0f, dirt.loose).mass);
    CHECK(car_smoke::dust_step(w, 0.0f, road.loose).mass == 0.0f);
}

TEST_CASE("dust by speed and slip: more the faster it rolls, much more when it spins or slides; damp ground less, soaked none", "[smoke][dust]") {
    auto mass = [](float v, float spin, float lat, float wet) { car_smoke::WheelIn w = rolling(v); w.wheel_speed = spin; w.v_lat = lat; w.surface = car_smoke::Earth; return car_smoke::dust_step(w, wet).mass; };
    CHECK(mass(1.0f, 1.0f, 0.0f, 0.0f) == 0.0f);                    // (a walking pace)
    CHECK(mass(8.0f, 8.0f, 0.0f, 0.0f) > 0.2f);
    CHECK(mass(16.0f, 16.0f, 0.0f, 0.0f) > 1.5f * mass(8.0f, 8.0f, 0.0f, 0.0f));
    CHECK(mass(16.0f, 16.0f, 0.0f, 0.0f) == Approx(1.2f));          // (a fast wheel on a dry dirt road: about a tyre well alight's smoke)
    CHECK(mass(8.0f, 18.0f, 0.0f, 0.0f) > 2.5f * mass(8.0f, 8.0f, 0.0f, 0.0f));      // (spinning 10 m/s over the road)
    CHECK(mass(8.0f, 8.0f, 5.0f, 0.0f) > 2.0f * mass(8.0f, 8.0f, 0.0f, 0.0f));       // (sideways)
    CHECK(mass(0.0f, 12.0f, 0.0f, 0.0f) > 1.5f);                    // (standing, spinning: a dirt burnout)
    const float dry = mass(12.0f, 12.0f, 0.0f, 0.0f);
    CHECK(mass(12.0f, 12.0f, 0.0f, 0.3f) == Approx(0.49f * dry));   // (damp: half)
    CHECK(mass(12.0f, 12.0f, 0.0f, 0.3f) < 0.6f * dry);
    CHECK(mass(12.0f, 12.0f, 0.0f, 1.0f) == 0.0f);                  // (soaked: mud, no dust)
    car_smoke::WheelIn up = rolling(12.0f); up.surface = car_smoke::Earth; up.contact = false;
    CHECK(car_smoke::dust_step(up, 0.0f).mass == 0.0f);             // (a wheel in the air)
}

TEST_CASE("dust is thrown as the wheel moves: up behind a rolling wheel, back in a rooster tail off a spinning one, out with a slide", "[smoke][dust]") {
    const glm::vec3 fw(0.0f, 0.0f, -1.0f), up(0.0f, 1.0f, 0.0f), out(1.0f, 0.0f, 0.0f), patch(0.0f);
    glm::vec3 p, v;
    // rolling at 15 m/s: it rises, and it is left behind the car (slower than the car)
    car_smoke::dust_throw(fw, up, out, fw * 15.0f, 15.0f, 0.33f, patch, 1.0f, 0.0f, p, v);
    CHECK(v.y > 1.0f); CHECK(glm::dot(v, fw) < 15.0f * 0.5f); CHECK(glm::dot(v, fw) > 0.0f);
    CHECK(glm::dot(p - patch, fw) < 0.0f);                                  // (off the back of the patch)
    // standing, spinning at 14 m/s: backwards and up at 30 - 50 degrees, fast
    car_smoke::dust_throw(fw, up, out, glm::vec3(0.0f), 14.0f, 0.33f, patch, 0.0f, 1.0f, p, v);
    const float back = -glm::dot(v, fw);
    CHECK(back > 6.0f);
    const float ang = std::atan2(v.y, back);
    CHECK(ang > glm::radians(30.0f)); CHECK(ang < glm::radians(50.0f));
    // ... the harder it spins, the further
    glm::vec3 p2, v2;
    car_smoke::dust_throw(fw, up, out, glm::vec3(0.0f), 7.0f, 0.33f, patch, 0.0f, 1.0f, p2, v2);
    CHECK(glm::length(v2) < 0.6f * glm::length(v));
    // locked, sliding forwards: the wheel ploughs it ahead
    car_smoke::dust_throw(fw, up, out, fw * 10.0f, 0.0f, 0.33f, patch, 0.5f, 1.0f, p, v);
    CHECK(glm::dot(v, fw) > 10.0f * 0.3f + 3.0f);
    // sliding sideways (to +x): thrown to that side
    car_smoke::dust_throw(fw, up, out, fw * 8.0f + out * 6.0f, 8.0f, 0.33f, patch, 0.5f, 1.0f, p, v);
    CHECK(glm::dot(v, out) > 3.0f);
}

TEST_CASE("dust tracers are heavier than smoke: the rooster tail arcs and falls, the fine dust settles and is laid down", "[smoke][dust]") {
    using namespace vibe::smoketrc;
    // the kind rides in the age's sign
    CHECK(is_dust_code(dust_age_code(0.0f))); CHECK(!is_dust_code(0.0f)); CHECK(!is_dust_code(3.0f));
    CHECK(age_of_code(dust_age_code(2.5f)) == Approx(2.5f)); CHECK(age_of_code(2.5f) == Approx(2.5f));
    // a grain thrown up and back at 10 m/s from 0.1 m in still air: it climbs, comes down within a second or so, not far away
    Grain g; g.p = glm::vec3(0.0f, 0.1f, 0.0f); g.own = glm::vec3(0.0f, 7.0f, 7.0f);
    float top = 0.0f, t_down = -1.0f;
    for (int i = 0; i < 600; ++i) {
        dust_grain_step(g, glm::vec3(0.0f), 1.0f / 120.0f, 0.0f);
        top = std::max(top, g.p.y);
        if (t_down < 0.0f && i > 10 && g.p.y <= 0.011f) t_down = g.age;
    }
    CHECK(top > 0.6f); CHECK(top < 2.5f);           // (a rooster tail: up to a car's height or so)
    CHECK(t_down > 0.2f); CHECK(t_down < 2.0f);
    CHECK(g.p.z > 1.0f); CHECK(g.p.z < 4.0f);       // (the grit's throw is spent in a few metres)
    CHECK(g.mass < 0.1f);                           // (laid down on the ground)
    // fine dust that has lost its throw hangs and settles slowly: from 1.5 m in rising air of 0.1 m/s it still comes down
    Grain f; f.p = glm::vec3(0.0f, 1.5f, 0.0f); f.age = 2.0f;
    for (int i = 0; i < 240; ++i) dust_grain_step(f, glm::vec3(0.0f, 0.1f, 0.0f), 1.0f / 120.0f, 0.0f);
    CHECK(f.p.y < 1.45f); CHECK(f.p.y > 1.0f);      // (slowly: some 15 cm a second net)
    CHECK(f.mass == 1.0f);                          // (not on the ground: nothing laid down)
    // a smoke tracer is never a dust one: its own velocity has no fall (the dust's rules are the dust's)
    const DustTune k;
    CHECK(k.dilute > 1.0f); CHECK(k.settle > 0.0f); CHECK(kDustMass >= 1.0f);
}

// A car's body turning in the smoke's grids (2026-12-08): the air inside goes round with it, and the turning is read
// from its nose a frame apart.
TEST_CASE("a turning car body carries the air round with it", "[smoke]") {
    smokevol::Box b;
    b.c = glm::vec3(10.0f, 1.0f, 5.0f); b.vel = glm::vec3(2.0f, 0.0f, 0.0f); b.spin = 1.5f;
    // (at its middle: its travel only; 2 m behind the middle along z: the travel plus 1.5 x 2 m/s sideways)
    REQUIRE(glm::length(smokevol::body_velocity(b, b.c) - b.vel) < 1e-5f);
    const glm::vec3 v = smokevol::body_velocity(b, b.c + glm::vec3(0.0f, 0.0f, 2.0f));
    REQUIRE(v.x == Approx(2.0f + 3.0f));
    REQUIRE(v.z == Approx(0.0f));
    // (the velocity is at right angles to the arm: a rotation, not a push outward)
    const glm::vec3 arm(1.3f, 0.0f, -0.7f);
    REQUIRE(glm::dot(smokevol::body_velocity(b, b.c + arm) - b.vel, arm) == Approx(0.0f).margin(1e-5));
    // the turning from the nose: 0.05 rad in 1/60 s is 3 rad/s; its sign agrees with body_velocity's
    const float a = 0.05f;
    const glm::vec3 f0(0.0f, 0.0f, -1.0f), f1(-std::sin(a), 0.0f, -std::cos(a));       // (turned about +y by a)
    const float w = smokevol::yaw_rate(f0, f1, 1.0f / 60.0f);
    REQUIRE(w == Approx(3.0f).epsilon(0.01));
    smokevol::Box t; t.spin = w;
    // (a point at the nose's tip moves the way the nose turns)
    REQUIRE(glm::dot(smokevol::body_velocity(t, t.c + f0 * 2.0f), f1 - f0) > 0.0f);
}
