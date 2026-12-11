// Two cars meet (engine/car_crash.h): one impulse for both from the points' closing speed, the masses
// and the inertias; friction for a glancing blow; the energy gone split by stiffness; each car's share
// as a speed into a wall; what kind of crash; and no tunnelling at high closing speeds.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/car_crash.h"

#include <glm/geometric.hpp>

using namespace vibe;
using namespace vibe::car_crash;

namespace {
Body saloon(glm::vec2 pos, glm::vec2 fwd, float speed) { Body b; b.mass = 1500.0f; b.pos = pos; b.fwd = glm::normalize(fwd); b.vel = b.fwd * speed; b.half_w = 0.93f; b.half_l = 2.4f; return b; }
Body lorry(glm::vec2 pos, glm::vec2 fwd, float speed) { Body b; b.mass = 9000.0f; b.pos = pos; b.fwd = glm::normalize(fwd); b.vel = b.fwd * speed; b.half_w = 1.25f; b.half_l = 3.3f; b.toughness = 1.6f; return b; }
glm::vec2 momentum(const Body& a, const Body& b) { return a.vel * a.mass + b.vel * b.mass; }
// (angular momentum about the origin: of the middles' motion and of the turning)
float ang_momentum(const Body& a, const Body& b) {
    auto one = [](const Body& x) { return x.mass * cross(x.pos, x.vel) + plate_inertia(x.mass, x.half_w, x.half_l) * x.w; };
    return one(a) + one(b);
}
void apply(Body& a, Body& b, const Result& r) { a.vel += r.dv_a; a.w += r.dw_a; b.vel += r.dv_b; b.w += r.dw_b; }
const float kmh = 1.0f / 3.6f;
}  // namespace

TEST_CASE("head-on, two alike: both stop, each is bent as by a wall at its own speed", "[crash]") {
    // a drives north (-z) at 50 km/h, b south at 50 km/h, nose to nose at the origin
    Body a = saloon({ 0.0f, 2.4f }, { 0.0f, -1.0f }, 50.0f * kmh), b = saloon({ 0.0f, -2.4f }, { 0.0f, 1.0f }, 50.0f * kmh);
    const Result r = solve(a, b, { 0.0f, 0.0f }, { 0.0f, -1.0f });
    REQUIRE(r.hit);
    CHECK(r.kind == HeadOn);
    CHECK(r.closing == Catch::Approx(100.0f * kmh));
    const glm::vec2 p0 = momentum(a, b);
    apply(a, b, r);
    CHECK(glm::length(momentum(a, b) - p0) < 1.0f);
    CHECK(glm::length(a.vel) < 0.1f * 50.0f * kmh);            // stopped, but for the little bounce
    CHECK(glm::length(b.vel) < 0.1f * 50.0f * kmh);
    CHECK(glm::dot(a.vel, a.fwd) <= 0.0f);                     // thrown back, not through
    CHECK(r.ebs_a == Catch::Approx(50.0f * kmh).epsilon(0.02));
    CHECK(r.ebs_b == Catch::Approx(r.ebs_a).epsilon(0.001));
    CHECK(r.e_a + r.e_b == Catch::Approx(r.energy));
    CHECK(std::abs(r.dw_a) < 1e-4f);                           // square on: nobody turns
}

TEST_CASE("a saloon into a standing lorry: the lorry barely notices, the saloon crumples", "[crash]") {
    Body a = saloon({ 0.0f, 2.4f }, { 0.0f, -1.0f }, 70.0f * kmh), b = lorry({ 0.0f, -3.3f }, { 0.0f, 1.0f }, 0.0f);
    const Result r = solve(a, b, { 0.0f, 0.0f }, { 0.0f, -1.0f });
    REQUIRE(r.hit);
    apply(a, b, r);
    CHECK(glm::length(b.vel) < 0.17f * 70.0f * kmh);           // the lorry rolls on at a sixth of the speed
    CHECK(glm::length(b.vel) > 0.10f * 70.0f * kmh);
    CHECK(glm::length(r.dv_a) > 5.0f * glm::length(r.dv_b));   // the saloon's change of speed is six times the lorry's
    CHECK(r.ebs_a > 55.0f * kmh);                              // as into a wall at about 60
    CHECK(r.ebs_a < 68.0f * kmh);
    CHECK(r.ebs_b < 12.0f * kmh);                              // the lorry: a bump
    CHECK(r.e_a > 6.0f * r.e_b);
    // the same crash told from the lorry's side is the same crash
    Body a2 = saloon({ 0.0f, 2.4f }, { 0.0f, -1.0f }, 70.0f * kmh), b2 = lorry({ 0.0f, -3.3f }, { 0.0f, 1.0f }, 0.0f);
    const Result q = solve(b2, a2, { 0.0f, 0.0f }, { 0.0f, 1.0f });
    CHECK(q.ebs_b == Catch::Approx(r.ebs_a).epsilon(0.001));
    CHECK(q.ebs_a == Catch::Approx(r.ebs_b).epsilon(0.001));
    CHECK(glm::length(q.dv_b - r.dv_a) < 1e-3f);
}

TEST_CASE("a rear-end shunt shoves the struck car forward; nose and boot share the dent", "[crash]") {
    // both face north; a at 60 km/h runs into b standing ahead of it
    Body a = saloon({ 0.0f, 2.4f }, { 0.0f, -1.0f }, 60.0f * kmh), b = saloon({ 0.0f, -2.4f }, { 0.0f, -1.0f }, 0.0f);
    const Result r = solve(a, b, { 0.0f, 0.0f }, { 0.0f, -1.0f });
    REQUIRE(r.hit);
    CHECK(r.kind == RearEnd);
    CHECK(r.zone_a == Nose);
    CHECK(r.zone_b == Tail);
    apply(a, b, r);
    CHECK(glm::dot(b.vel, b.fwd) == Catch::Approx(0.54f * 60.0f * kmh).epsilon(0.03));     // half the speed and a little: (1 + e) / 2
    CHECK(glm::dot(a.vel, a.fwd) == Catch::Approx(0.46f * 60.0f * kmh).epsilon(0.03));
    CHECK(glm::dot(a.vel, a.fwd) < glm::dot(b.vel, b.fwd));                                // they part
    // a parked car struck at 60 is NOT a wall at 60: half the energy stays as motion; each as a wall at about 30
    CHECK(r.ebs_a > 26.0f * kmh);
    CHECK(r.ebs_a < 34.0f * kmh);
    CHECK(r.ebs_a > r.ebs_b);                                  // the nose is the softer: the striker's front gives more than the boot
    CHECK(r.ebs_b > 0.8f * r.ebs_a);
}

TEST_CASE("a T-bone caves the door in, and off the middle it spins the struck car", "[crash]") {
    // b faces north across a's way; a comes from the west (+x) at 50 km/h into b's left door, a metre behind b's middle
    Body a = saloon({ -0.93f - 2.4f, 1.0f }, { 1.0f, 0.0f }, 50.0f * kmh), b = saloon({ 0.0f, 0.0f }, { 0.0f, -1.0f }, 0.0f);
    const glm::vec2 p(-0.93f, 1.0f);
    const Result r = solve(a, b, p, { 1.0f, 0.0f });
    REQUIRE(r.hit);
    CHECK(r.kind == TBone);
    CHECK(r.zone_a == Nose);
    CHECK(r.zone_b == Side);
    const glm::vec2 p0 = momentum(a, b); const float l0 = ang_momentum(a, b);
    apply(a, b, r);
    CHECK(glm::length(momentum(a, b) - p0) < 1.0f);
    CHECK(ang_momentum(a, b) == Catch::Approx(l0).margin(std::abs(l0) * 1e-3f + 5.0f));
    CHECK(b.vel.x > 3.0f);                                     // pushed sideways
    CHECK(std::abs(b.w) > 0.8f);                               // and spun: struck behind its middle
    // the door is twice as stiff as the nose that strikes it: the striker's nose takes the larger share of the energy
    CHECK(r.e_a > 1.8f * r.e_b);
    // struck at the middle it does not spin
    Body a2 = saloon({ -0.93f - 2.4f, 0.0f }, { 1.0f, 0.0f }, 50.0f * kmh), b2 = saloon({ 0.0f, 0.0f }, { 0.0f, -1.0f }, 0.0f);
    const Result m = solve(a2, b2, { -0.93f, 0.0f }, { 1.0f, 0.0f });
    CHECK(std::abs(m.dw_b) < 0.02f);
    CHECK(glm::length(m.dv_b) > glm::length(r.dv_b));          // ... and takes more speed instead
}

TEST_CASE("a glancing blow: friction drags, the dent is shallow, the kind is a side-swipe", "[crash]") {
    // side by side, both north; a at 90 km/h drifts into b (70 km/h) at 1.5 m/s
    Body a = saloon({ -1.86f, 0.0f }, { 0.0f, -1.0f }, 90.0f * kmh), b = saloon({ 0.0f, 0.0f }, { 0.0f, -1.0f }, 70.0f * kmh);
    a.vel.x = 1.5f;
    const Result r = solve(a, b, { -0.93f, 0.0f }, { 1.0f, 0.0f });
    REQUIRE(r.hit);
    CHECK(r.kind == SideSwipe);
    CHECK(r.closing == Catch::Approx(1.5f));
    CHECK(std::abs(r.slide) == Catch::Approx(20.0f * kmh).epsilon(0.01));
    CHECK(std::abs(r.jt) <= kFriction * r.jn * 1.0001f);       // Coulomb: no more than the normal force gives
    CHECK(std::abs(r.jt) > 0.9f * kFriction * r.jn);           // sliding all the way through
    Body a1 = a, b1 = b; apply(a1, b1, r);
    CHECK(glm::dot(a1.vel, a.fwd) < glm::dot(a.vel, a.fwd));   // the faster one is held back
    CHECK(glm::dot(b1.vel, b.fwd) > glm::dot(b.vel, b.fwd));   // the slower one dragged along
    CHECK(r.ebs_a < 12.0f * kmh);                              // shallow
    CHECK(r.energy > 0.0f);
    // without friction the same blow loses less
    const Result nf = solve(a, b, { -0.93f, 0.0f }, { 1.0f, 0.0f }, kRestitution, 0.0f);
    CHECK(nf.energy < r.energy);
    CHECK(nf.jt == 0.0f);
}

TEST_CASE("energy never grows, momentum is kept, parting cars are left alone", "[crash]") {
    uint32_t s = 12345u;
    auto rnd = [&]() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; };
    for (int i = 0; i < 400; ++i) {
        Body a = saloon({ rnd() * 4.0f - 2.0f, rnd() * 4.0f - 2.0f }, { rnd() - 0.5f, rnd() - 0.5f + 0.01f }, rnd() * 40.0f);
        Body b = (i & 1) ? lorry({ rnd() * 4.0f - 2.0f, rnd() * 4.0f - 2.0f }, { rnd() - 0.5f, rnd() - 0.5f + 0.01f }, rnd() * 25.0f)
                         : saloon({ rnd() * 4.0f - 2.0f, rnd() * 4.0f - 2.0f }, { rnd() - 0.5f, rnd() - 0.5f + 0.01f }, rnd() * 40.0f);
        a.w = rnd() * 2.0f - 1.0f; b.w = rnd() * 2.0f - 1.0f;
        const glm::vec2 p = 0.5f * (a.pos + b.pos);
        glm::vec2 n = b.pos - a.pos; if (glm::length(n) < 0.05f) n = { 1.0f, 0.0f };
        const Result r = solve(a, b, p, n);
        const float e0 = kinetic(a) + kinetic(b);
        const glm::vec2 p0 = momentum(a, b);
        if (!r.hit) { CHECK(r.jn == 0.0f); CHECK(r.energy == 0.0f); continue; }
        apply(a, b, r);
        CHECK(kinetic(a) + kinetic(b) <= e0 * 1.0001f + 1.0f);
        CHECK(glm::length(momentum(a, b) - p0) < 0.001f * glm::length(p0) + 2.0f);
        CHECK(r.e_a >= 0.0f); CHECK(r.e_b >= 0.0f);
        // after the blow the points do not close any more than a bounce of kRestitution
        const float after = glm::dot(point_vel(a, p) - point_vel(b, p), glm::normalize(n));
        CHECK(after <= 1e-2f);
    }
}

TEST_CASE("where two outlines touch, and no tunnelling at 250 km/h", "[crash]") {
    Box a; a.c = { 0.0f, 10.0f }; a.hx = 0.93f; a.hz = 2.4f;
    Box b; b.c = { 0.0f, 0.0f }; b.ax = { 0.0f, 1.0f }; b.az = { -1.0f, 0.0f }; b.hx = 0.93f; b.hz = 2.4f;      // across a's way
    glm::vec2 n;
    CHECK(gap(a, b, n) == Catch::Approx(10.0f - 2.4f - 0.93f));
    CHECK(n.y < -0.99f);                                       // from a toward b
    // a at 250 km/h toward b, a step of 1/20 s: 3.5 m of travel - further than b is wide. Found, in the step it happens.
    const glm::vec2 va(0.0f, -250.0f * kmh);
    float t = 0.0f, dt = 0.05f; int steps = 0; float toi = -1.0f;
    Box am = a;
    while (steps < 40 && (toi = time_of_impact(am, va, b, { 0.0f, 0.0f }, dt)) < 0.0f) { am.c += va * dt; t += dt; ++steps; }
    REQUIRE(toi >= 0.0f);
    am.c += va * (dt * toi);
    CHECK(gap(am, b, n) < 0.03f);                              // at the moment found they touch
    CHECK(gap(am, b, n) > -0.25f);                             // ... and are not through each other
    CHECK(am.c.y > 0.93f + 2.4f - 0.3f);
    // a thin miss beside it is a miss
    Box c = a; c.c.x = 0.93f + 2.4f + 0.2f;
    bool any = false;
    for (int i = 0; i < 40; ++i) { if (time_of_impact(c, va, b, { 0.0f, 0.0f }, dt) >= 0.0f) any = true; c.c += va * dt; }
    CHECK_FALSE(any);
    // the contact of a nose in a door: on the door's face, at the nose
    Box nose = a; nose.c = { 1.0f, 0.93f + 2.4f - 0.05f };
    const glm::vec2 q = contact(nose, b);
    CHECK(q.y == Catch::Approx(0.93f).margin(0.08f));
    CHECK(std::abs(q.x - 1.0f) < 1.0f);
}

TEST_CASE("a square shunt from behind, a hand's breadth off the middle: the contact is the middle of the shared faces, the struck car is shoved, not spun", "[crash]") {
    // b stands, nose north; a comes from behind (south of it) at 70 km/h, 0.1 m to the right, a hair off straight;
    // the outlines a hand apart (the blow falls at the moment they meet, not when they overlap)
    Body b = saloon({ 0.0f, 0.0f }, { 0.0f, -1.0f }, 0.0f);
    Body a = saloon({ 0.1f, 2.4f + 2.4f + 0.1f }, { 0.01f, -1.0f }, 70.0f * kmh);
    Box ba, bb;
    ba.c = a.pos; ba.az = -a.fwd; ba.ax = { -ba.az.y, ba.az.x }; ba.hx = a.half_w; ba.hz = a.half_l;
    bb.c = b.pos; bb.az = -b.fwd; bb.ax = { -bb.az.y, bb.az.x }; bb.hx = b.half_w; bb.hz = b.half_l;
    glm::vec2 n(0.0f);
    gap(ba, bb, n);
    const glm::vec2 q = contact(ba, bb);
    CHECK(std::abs(q.x - 0.05f) < 0.08f);                      // the middle of the stretch they share, not a corner (0.93 off)
    CHECK(q.y == Catch::Approx(2.45f).margin(0.1f));
    const Result r = solve(a, b, q, n);
    CHECK(r.hit);
    CHECK(r.kind == RearEnd);
    CHECK(std::abs(r.dw_b) < 0.25f);                           // (it was 2.5 rad/s and more with the corner)
    CHECK(glm::length(r.dv_b) > 7.0f);
}

// ---- a struck car nobody steers, on its tyres; leaning on a car under power (npc/car_slide.h, 2026-12-09)
#include "npc/car_slide.h"

TEST_CASE("crash: a struck car rolls along its axis while its brakes are let go, scrubs across it", "[crash]") {
    namespace cs = vibe::npc::car_slide;
    const glm::vec2 fwd(0.0f, -1.0f);
    auto run = [&](glm::vec2 v, float loose, float secs, float& dist) {
        float w = 0.0f; dist = 0.0f;
        for (float t = 0.0f; t < secs; t += 1.0f / 60.0f) { dist += glm::length(v) / 60.0f; cs::step(v, w, fwd, loose, 1.0f / 60.0f); }
        return v;
    };
    float d_along = 0.0f, d_side = 0.0f;
    const glm::vec2 along = run(fwd * 4.0f, cs::kLooseTime, 1.0f, d_along);       // shunted from behind at 4 m/s
    const glm::vec2 side = run(glm::vec2(4.0f, 0.0f), cs::kLooseTime, 1.0f, d_side); // thrown sideways at 4 m/s
    CHECK(glm::length(along) == Catch::Approx(4.0f - cs::kRollLoose).margin(0.05f));  // (a second later: rolling still)
    CHECK(glm::length(side) < 0.01f);                                                 // (the tyres scrubbed it to a stop)
    CHECK(d_along > 2.0f * d_side);
    // brakes back on once the loose time is over: a car shunted at 4 m/s stands within ~3 s, not after 7
    float d_all = 0.0f;
    CHECK(glm::length(run(fwd * 4.0f, cs::kLooseTime, 3.0f, d_all)) < 0.01f);
    CHECK(d_all > 5.0f);
    CHECK(d_all < 8.0f);
    // spin dies away
    glm::vec2 v(0.0f); float w = 2.0f, loose = 0.0f;
    for (int i = 0; i < 30; ++i) cs::step(v, w, fwd, loose, 1.0f / 60.0f);
    CHECK(std::abs(w) == Catch::Approx(2.0f - 0.5f * cs::kSpinDecay).margin(0.05f));
    for (int i = 0; i < 60; ++i) cs::step(v, w, fwd, loose, 1.0f / 60.0f);
    CHECK(w == 0.0f);
}

TEST_CASE("crash: leaning on a car - the pair speeds up by the pusher's drive over both masses", "[crash]") {
    namespace cs = vibe::npc::car_slide;
    CHECK(cs::push_accel(1.0f, 1500.0f, 1500.0f) == Catch::Approx(cs::kDriveAccel * 0.5f));
    CHECK(cs::push_accel(1.0f, 3000.0f, 1000.0f) > cs::push_accel(1.0f, 1000.0f, 3000.0f) * 2.5f);      // (a heavy car pushes a light one far easier)
    CHECK(cs::push_accel(0.0f, 1500.0f, 1500.0f) == 0.0f);
    CHECK(cs::push_accel(0.5f, 1500.0f, 0.0f) == 0.0f);
}

// ---- after the slide (npc/car_slide.h, 2026-12-11: "the cars are ghosting or suddenly somewhere else")
TEST_CASE("crash: a car thrown back along its way is measured where it slid to, not where it was struck", "[crash]") {
    namespace cs = vibe::npc::car_slide;
    // (a way that runs north, then bends east at s = 100)
    auto at = [](float s) { return s <= 100.0f ? glm::vec3(0.0f, 0.0f, -s) : glm::vec3(s - 100.0f, 0.0f, -100.0f); };
    // struck at s = 90, thrown 35 m back and 1.5 m aside: it is at s = 55, not at 90 (nor anywhere ahead)
    REQUIRE(cs::nearest_s(90.0f, 40.0f, 0.5f, 200.0f, at, glm::vec3(1.5f, 0.0f, -55.0f)) == Catch::Approx(55.0f).margin(0.5f));
    // thrown on, round the bend
    REQUIRE(cs::nearest_s(90.0f, 40.0f, 0.5f, 200.0f, at, glm::vec3(20.0f, 0.0f, -99.0f)) == Catch::Approx(120.0f).margin(0.5f));
    // never off the way's ends
    REQUIRE(cs::nearest_s(10.0f, 40.0f, 0.5f, 200.0f, at, glm::vec3(0.0f, 0.0f, 30.0f)) == Catch::Approx(0.0f));
    REQUIRE(cs::nearest_s(190.0f, 40.0f, 0.5f, 200.0f, at, glm::vec3(300.0f, 0.0f, -100.0f)) == Catch::Approx(200.0f));
}

TEST_CASE("crash: the model of a standing car follows the car when it is struck and slides", "[crash]") {
    namespace cs = vibe::npc::car_slide;
    const glm::vec3 laid(100.0f, 5.0f, 200.0f);
    REQUIRE_FALSE(cs::still_moved(laid, 1.0f, laid, 1.0f));                               // (it stands: left alone)
    REQUIRE_FALSE(cs::still_moved(laid, 1.0f, laid + glm::vec3(0.005f, 0.3f, 0.0f), 1.0f + 6.2831853f));      // (a height or a whole turn: the same place)
    REQUIRE(cs::still_moved(laid, 1.0f, laid + glm::vec3(0.0f, 0.0f, 0.05f), 1.0f));      // (a step of a slide: laid again)
    REQUIRE(cs::still_moved(laid, 1.0f, laid, 1.01f));                                    // (spun by the blow)
    // a parked car struck at 8 m/s slides; laid again every frame it is never further from the car than one frame's slide
    glm::vec2 v(8.0f, 0.0f); float w = 0.5f, loose = cs::kLooseTime;
    glm::vec3 car = laid, model = laid; float yaw = 1.0f, model_yaw = 1.0f;
    const float dt = 1.0f / 60.0f;
    for (int f = 0; f < 600; ++f) {
        car += glm::vec3(v.x, 0.0f, v.y) * dt; yaw += w * dt;
        cs::step(v, w, glm::vec2(std::sin(yaw), -std::cos(yaw)), loose, dt);
        REQUIRE(glm::distance(car, model) <= 8.0f * dt + 1e-3f);
        if (cs::still_moved(model, model_yaw, car, yaw)) { model = car; model_yaw = yaw; }
    }
    REQUIRE(glm::distance(car, laid) > 5.0f);                                            // (it did slide)
    REQUIRE(glm::distance(car, model) < cs::kStillMove + 1e-4f);                          // (and its model is where it is)
}
