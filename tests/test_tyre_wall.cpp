// THE TYRE WALLS (engine/tyre_wall.h; vk_engine/places/tyre_walls.cpp; tools/track/make_tyre_barrier.py ->
// assets/track/tyres.mesh): a tyre's inertia, the blow that breaks a stack, the split, rolling and scrubbing on
// dirt, rest, putting back, a bolt against a tyre, the network's form, and the model's levels of detail.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "engine/mesh_lod.h"
#include "engine/tyre_wall.h"

using namespace vibe;
namespace tw = vibe::tyre_wall;

TEST_CASE("a tyre is a hoop: more inertia than a disc of its weight, about its axis most", "[tyres]") {
    const glm::vec2 I = tw::inertia();
    CHECK(I.x > tw::solid_disc_axis());
    CHECK(I.x < tw::kMass * tw::kR * tw::kR);                 // (less than a thin ring at its tread)
    CHECK(I.x > I.y);                                        // (a flat round thing: axis > diameter)
    CHECK(I.y > 0.0f);
}

TEST_CASE("a light touch nudges a stack, a hard hit breaks it", "[tyres]") {
    // a car at walking pace (1.2 m/s) shoves a stack: it takes up to (1 + e) of the car's speed
    CHECK_FALSE(tw::stack_breaks(glm::vec3(1.2f * (1.0f + tw::kRestitution), 0.0f, 0.0f)));
    // 40 km/h: the straps go
    CHECK(tw::stack_breaks(glm::vec3(40.0f / 3.6f, 0.0f, 0.0f)));
    // the closing speed that breaks it is a couple of m/s - a car rolling into it at 7 - 8 km/h
    CHECK(tw::break_closing_speed() * 3.6f == Catch::Approx(7.2f).margin(0.5f));
    // falling flat on the ground (straight down) needs much more
    CHECK_FALSE(tw::stack_breaks(glm::vec3(0.0f, -5.0f, 0.0f)));
    CHECK(tw::stack_breaks(glm::vec3(0.0f, -8.0f, 0.0f)));
}

TEST_CASE("a split keeps the stack's momentum; the struck tyre goes first, the top lags and tumbles", "[tyres]") {
    const int n = 3;
    const glm::vec3 foot(0.0f), up(0.0f, 1.0f, 0.0f), com = up * (1.5f * tw::kStep);
    const glm::vec3 v(4.0f, 0.0f, 0.0f), w(0.0f), dv(4.0f, 0.0f, 0.0f);
    glm::vec3 ov[4], ow[4];
    tw::split(n, foot, up, com, v, w, dv, 0.5f * tw::kStep, ov, ow);     // (a bumper's height: the bottom tyre)
    glm::vec3 sum(0.0f);
    for (int k = 0; k < n; ++k) sum += ov[k];
    CHECK(sum.x == Catch::Approx(float(n) * v.x).margin(1e-3f));
    CHECK(sum.z == Catch::Approx(0.0f).margin(1e-4f));
    CHECK(ov[0].x > ov[2].x);                                 // (the bottom one struck, the top one left behind)
    CHECK(glm::length(ow[2]) > glm::length(ow[0]));           // (the one left behind tumbles)
    CHECK(glm::length(ow[2]) > 1.0f);
    // a stack the bumper tipped hard (11 m/s, spinning 30 rad/s): no tyre leaves much faster than the blow sends it
    tw::split(n, foot, up, com, glm::vec3(11.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -30.0f), glm::vec3(15.0f, 0.0f, 0.0f), 0.4f, ov, ow);
    for (int k = 0; k < n; ++k) { CHECK(glm::length(ov[k]) < 20.0f); CHECK(glm::length(ow[k]) <= 30.01f); }
}

TEST_CASE("a tyre rolling on its edge on dirt runs out in some metres; one lying flat stops spinning", "[tyres]") {
    const float g = 25.0f, dt = 1.0f / 60.0f;
    const glm::vec3 n(0.0f, 1.0f, 0.0f), axis(0.0f, 0.0f, 1.0f);       // (upright: the axis lies level)
    glm::vec3 v(8.0f, 0.0f, 0.0f), w(0.0f, 0.0f, -8.0f / tw::kR);
    float x = 0.0f; int steps = 0;
    while (glm::length(v) > 0.01f && steps < 6000) { tw::roll_drag(v, w, axis, n, g, dt); x += v.x * dt; ++steps; }
    // v^2 / (2 crr g): 8 m/s -> 16 m
    CHECK(x == Catch::Approx(64.0f / (2.0f * tw::kRollCrr * g)).margin(0.5f));
    CHECK(std::abs(w.z) < 0.1f);                              // (its spin went down with its speed)
    // flat: no roll drag (it slides - the physics' friction), its spin about the normal scrubbed away within a second
    glm::vec3 v2(3.0f, 0.0f, 0.0f), w2(0.0f, 6.0f, 0.0f);
    tw::roll_drag(v2, w2, n, n, g, dt);
    CHECK(v2.x == 3.0f);
    float t = 0.0f;
    while (std::abs(w2.y) > 0.0f && t < 5.0f) { tw::scrub_spin(w2, n, n, g, dt); t += dt; }
    CHECK(t < 1.0f);
    CHECK(tw::on_edge(axis, n));
    CHECK(tw::lying_flat(n, n));
    CHECK_FALSE(tw::lying_flat(axis, n));
}

TEST_CASE("a struck tyre leaves at most 0.85 of the car's speed along its way, the others 0.6", "[tyres]") {
    const glm::vec3 car(11.0f, 0.0f, 0.0f);
    const glm::vec3 a = tw::launch_cap(glm::vec3(16.0f, 2.0f, 3.0f), car, true);
    CHECK(a.x == Catch::Approx(0.85f * 11.0f));
    CHECK(a.y == 2.0f); CHECK(a.z == 3.0f);                   // (up and sideways: as the physics made them)
    CHECK(tw::launch_cap(glm::vec3(16.0f, 0.0f, 0.0f), car, false).x == Catch::Approx(0.6f * 11.0f));
    CHECK(tw::launch_cap(glm::vec3(4.0f, 0.0f, 0.0f), car, true).x == 4.0f);          // (slower already: left alone)
    CHECK(tw::launch_cap(glm::vec3(-3.0f, 0.0f, 0.0f), car, true).x == -3.0f);
    CHECK(tw::launch_cap(glm::vec3(16.0f, 0.0f, 0.0f), glm::vec3(0.5f, 0.0f, 0.0f), true).x == 16.0f);      // (no car moving: nothing)
}

TEST_CASE("a tyre is at rest after a still while; walls go back when nobody is near", "[tyres]") {
    tw::Rest r;
    const float dt = 1.0f / 60.0f;
    for (int k = 0; k < 30; ++k) CHECK_FALSE(tw::rest_step(r, glm::vec3(0.02f, 0.0f, 0.0f), glm::vec3(0.1f, 0.0f, 0.0f), dt));
    bool rest = false;
    for (int k = 0; k < 10; ++k) rest = tw::rest_step(r, glm::vec3(0.0f), glm::vec3(0.0f), dt);
    CHECK(rest);
    CHECK_FALSE(tw::rest_step(r, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f), dt));     // (moved: the count begins again)
    CHECK(r.t == 0.0f);
    // putting back
    CHECK(tw::should_reset(false, 1.0f, tw::kResetFar + 1.0f));          // (out of anyone's reach: at once)
    CHECK_FALSE(tw::should_reset(true, tw::kResetAfter + 1.0f, 20.0f));   // (somebody stands by it)
    CHECK(tw::should_reset(true, tw::kResetAfter + 1.0f, 60.0f));
    CHECK_FALSE(tw::should_reset(true, 10.0f, 60.0f));
    CHECK_FALSE(tw::should_reset(false, tw::kResetAfter + 1.0f, 60.0f));  // (still moving)
}

TEST_CASE("the car feels the tyres as a soft obstacle", "[tyres]") {
    // three tyres taking 4 m/s along the car's way: the car loses their momentum, capped
    const glm::vec3 J = tw::car_push_back(3.0f * tw::kMass, glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(10.0f, 0.0f, 0.0f), 1000.0f);
    CHECK(J.x == Catch::Approx(-3.0f * tw::kMass * 4.0f));
    // against a 1450 kg car that is 0.08 m/s - felt, not a wall
    CHECK(-J.x / 1450.0f < 0.1f);
    CHECK(tw::car_push_back(10.0f, glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(10.0f, 0.0f, 0.0f), 5.0f).x == Catch::Approx(-5.0f));
    CHECK(glm::length(tw::car_push_back(10.0f, glm::vec3(-4.0f, 0.0f, 0.0f), glm::vec3(10.0f, 0.0f, 0.0f), 1000.0f)) == 0.0f);
    CHECK(tw::wake_reach(0.0f) == 3.0f);
    CHECK(tw::wake_reach(20.0f) > tw::wake_reach(5.0f));
    CHECK(tw::player_push(0.1f) == 0.0f);
    CHECK(tw::player_push(6.0f) > 0.0f);
}

TEST_CASE("a bolt meets a tyre's tread or its sidewall, and passes through its hole", "[tyres]") {
    // straight at the tread from the side
    float t = tw::bolt_hit(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f));
    CHECK(t == Catch::Approx((1.0f - tw::kR) / 2.0f).margin(1e-4f));
    // down onto the sidewall between bead and tread
    t = tw::bolt_hit(glm::vec3(0.26f, 1.0f, 0.0f), glm::vec3(0.0f, -2.0f, 0.0f));
    CHECK(t == Catch::Approx((1.0f - tw::kHalfW) / 2.0f).margin(1e-4f));
    // down through the hole
    CHECK(tw::bolt_hit(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, -2.0f, 0.0f)) == 2.0f);
    // past it
    CHECK(tw::bolt_hit(glm::vec3(-1.0f, 0.5f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f)) == 2.0f);
}

TEST_CASE("the tyre walls' word on the network goes and comes back whole", "[tyres]") {
    tw::Msg m; m.op = tw::Op::Split; m.wall = 431; m.slot = tw::kSlotStack + 2;
    m.a = glm::vec3(1100.5f, 30.25f, 2300.75f); m.b = glm::vec3(0.1f, -0.2f, 1.5f);
    uint32_t to = 0; float a[3], b[3], v = 0.0f;
    tw::pack(m, to, a, b, v);
    CHECK(tw::is_tyre(to));
    CHECK_FALSE(tw::is_tyre(12345u));                         // (a post beside the road: not ours)
    tw::Msg r;
    REQUIRE(tw::unpack(to, a, b, v, r));
    CHECK(r.op == m.op); CHECK(r.wall == m.wall); CHECK(r.slot == m.slot);
    CHECK(r.a == m.a); CHECK(r.b == m.b);
    // nonsense is refused
    CHECK_FALSE(tw::unpack(to, a, b, 9.0f, r));
    a[1] = std::nanf("");
    CHECK_FALSE(tw::unpack(to, a, b, v, r));
    // a rotation as three numbers and back
    const glm::quat q = glm::angleAxis(1.2f, glm::normalize(glm::vec3(0.3f, 1.0f, -0.4f)));
    const glm::quat q2 = tw::from_rotvec(tw::rotvec(q));
    CHECK(std::abs(glm::dot(q, q2)) == Catch::Approx(1.0f).margin(1e-5f));
}

TEST_CASE("the walls are red and white in turn, now and then a black tyre", "[tyres]") {
    int red = 0, white = 0, black = 0, four = 0, two = 0;
    for (uint32_t s = 0; s < 450; ++s) {
        const tw::StackLook L = tw::stack_look(s, int(s % 3u), 3);
        CHECK(L.n >= 2); CHECK(L.n <= 4);
        (L.colour == 'r' ? red : white)++;
        if (L.black >= 0) { ++black; CHECK(L.black < L.n); }
        four += L.n == 4; two += L.n == 2;
    }
    CHECK(red == white);
    CHECK(black > 30); CHECK(black < 130);
    CHECK(four > 0); CHECK(two > 0);
}

TEST_CASE("the tyre model: triangles a tyre and its levels of detail", "[tyres]") {
    std::ifstream f("assets/track/tyres.mesh");
    REQUIRE(f.good());
    // per piece: its vertices (welded by value) and indices
    struct P { std::vector<Vertex> v; std::vector<uint32_t> i; std::map<std::string, uint32_t> seen; };
    std::map<std::string, P> pieces;
    std::string line, piece;
    size_t total = 0;
    while (std::getline(f, line)) {
        if (line.rfind("mesh ", 0) == 0) {
            piece = line.substr(5, line.find('|') - 5);
            continue;
        }
        if (line.empty()) continue;
        P& p = pieces[piece];
        auto [it, made] = p.seen.try_emplace(line, uint32_t(p.v.size()));
        if (made) {
            std::istringstream s(line); Vertex vx{};
            s >> vx.position.x >> vx.position.y >> vx.position.z >> vx.normal.x >> vx.normal.y >> vx.normal.z >> vx.uv.x >> vx.uv.y;
            p.v.push_back(vx);
        }
        p.i.push_back(it->second);
        ++total;
    }
    REQUIRE(pieces.count("tyre_r1"));
    REQUIRE(pieces.count("strap3"));
    for (const char* name : { "tyre_k0", "tyre_k1", "tyre_r0", "tyre_r1", "tyre_w0", "tyre_w1" }) {
        const P& p = pieces[name];
        CHECK(p.i.size() / 3 > 2000);                         // (a real tyre: treads, grooves, letters)
        CHECK(p.i.size() / 3 < 3500);                         // (a budget: hundreds of them by a bend)
    }
    const P& p = pieces["tyre_r1"];
    const MeshLods L = build_mesh_lods(p.v.data(), p.v.size(), p.i.data(), p.i.size());
    std::string s = std::to_string(p.i.size() / 3);
    for (int k = 0; k < L.levels; ++k) s += " / " + std::to_string(L.count[k] / 3) + " (" + std::to_string(L.error[k] * 1000.0f).substr(0, 4) + " mm)";
    std::printf("[tyres] tyre_r1: %s triangles; the file: %zu\n", s.c_str(), total / 3);
    CHECK(L.levels >= 4);
    CHECK(L.count[L.levels - 1] / 3 < 300);
}
