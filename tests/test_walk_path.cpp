// npc/walk_path.h + npc/walk_ahead.h: a walker's way as a curve - arcs through the corners that stay where one can walk,
// slower into a bend, a heading that turns at a bounded rate, and the samples ahead the animation reads (2026-12-11, the
// owner: "when they make a turn it looks very robotic").
#include "npc/walk_path.h"
#include "npc/walk_ahead.h"
#include "npc/npc.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

using namespace vibe::npc;
namespace wp = vibe::npc::walkpath;

namespace {

// An L-shaped corridor, 2 m wide: along +x from x = 0 to 10 (z 0 .. 2), then along +z from z = 0 to 10 (x 8 .. 10).
// Inside is walkable. The inner corner of the bend is (8, 2).
bool in_L(glm::vec2 p) {
    const bool leg1 = p.x >= 0.0f && p.x <= 10.0f && p.y >= 0.0f && p.y <= 2.0f;
    const bool leg2 = p.x >= 8.0f && p.x <= 10.0f && p.y >= 0.0f && p.y <= 10.0f;
    return leg1 || leg2;
}
bool walk_L(glm::vec3 a, glm::vec3 b) {
    for (int i = 0; i <= 40; ++i) { const glm::vec3 q = glm::mix(a, b, float(i) / 40.0f); if (!in_L(glm::vec2(q.x, q.z))) return false; }
    return true;
}
// The string-pulled path a navmesh gives in it for somebody 0.35 m round: tight round the inner corner.
std::vector<glm::vec3> l_path() { return { glm::vec3(1.0f, 0.0f, 1.0f), glm::vec3(8.35f, 0.0f, 1.65f), glm::vec3(9.0f, 0.0f, 9.0f) }; }

float dist_to_plan(const wp::Plan& P, glm::vec2 p) {
    float best = 1e9f;
    for (size_t i = 1; i < P.pts.size(); ++i) {
        const glm::vec2 a(P.pts[i - 1].p.x, P.pts[i - 1].p.z), b(P.pts[i].p.x, P.pts[i].p.z), ab = b - a;
        const float f = glm::dot(ab, ab) > 1e-9f ? std::clamp(glm::dot(p - a, ab) / glm::dot(ab, ab), 0.0f, 1.0f) : 0.0f;
        best = std::min(best, glm::length(p - (a + ab * f)));
    }
    return best;
}

}  // namespace

TEST_CASE("walk path: a corner's arc stays on the walkable area", "[npc][walkpath]") {
    wp::Params prm; prm.v_cruise = 1.35f; prm.shift = 1.0f;
    wp::Plan P;
    wp::build(P, l_path(), prm, walk_L);
    REQUIRE(P.valid());
    int on_arc = 0;
    for (size_t i = 0; i < P.pts.size(); ++i) {
        CHECK(in_L(glm::vec2(P.pts[i].p.x, P.pts[i].p.z)));
        if (i) CHECK(walk_L(P.pts[i - 1].p, P.pts[i].p));
        on_arc += P.pts[i].v < prm.v_cruise - 0.01f && P.pts[i].v > 0.0f;
    }
    CHECK(on_arc > 3);
    // it is a curve: nowhere does it turn more than an arc step between two points
    for (size_t i = 2; i < P.pts.size(); ++i) {
        const glm::vec2 a(P.pts[i - 1].p.x - P.pts[i - 2].p.x, P.pts[i - 1].p.z - P.pts[i - 2].p.z), b(P.pts[i].p.x - P.pts[i - 1].p.x, P.pts[i].p.z - P.pts[i - 1].p.z);
        if (glm::length(a) < 1e-3f || glm::length(b) < 1e-3f) continue;
        CHECK(std::acos(std::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.0f, 1.0f)) < 0.45f);
    }
    // a corridor too narrow for the arc moved out: it is made smaller (or sharp) - never off the walkable area
    auto narrow = [](glm::vec3 a, glm::vec3 b) {
        for (int i = 0; i <= 40; ++i) {
            const glm::vec3 q = glm::mix(a, b, float(i) / 40.0f);
            const bool l1 = q.x >= 0.0f && q.x <= 8.2f && q.z >= 1.2f && q.z <= 2.0f, l2 = q.x >= 7.2f && q.x <= 8.2f && q.z >= 1.2f && q.z <= 10.0f;
            if (!l1 && !l2) return false;
        }
        return true;
    };
    wp::Plan N;
    wp::build(N, { glm::vec3(1.0f, 0.0f, 1.6f), glm::vec3(7.6f, 0.0f, 1.6f), glm::vec3(7.6f, 0.0f, 9.0f) }, prm, narrow);
    REQUIRE(N.valid());
    for (size_t i = 1; i < N.pts.size(); ++i) CHECK(narrow(N.pts[i - 1].p, N.pts[i].p));
}

TEST_CASE("walk path: slower before a right-angle turn, back up to pace after, down to a stop at the end", "[npc][walkpath]") {
    wp::Params prm; prm.v_cruise = 1.35f; prm.v_start = 1.35f; prm.stop_end = true;
    wp::Plan P;
    wp::build(P, { glm::vec3(0.0f), glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(20.0f, 0.0f, 20.0f) }, prm);
    REQUIRE(P.valid());
    const float s_corner = P.corner_s[1];
    float v_far = 0.0f, v_before = 0.0f, v_mid = 0.0f, v_after = 0.0f;
    wp::at(P, s_corner - 6.0f, nullptr, &v_far);
    wp::at(P, s_corner - 1.2f, nullptr, &v_before);        // (just before the arc, which begins ~0.95 m before the corner)
    wp::at(P, s_corner, nullptr, &v_mid);
    wp::at(P, s_corner + 6.0f, nullptr, &v_after);
    CHECK(v_far > 1.3f);
    CHECK(v_before < v_far - 0.02f);                       // (braking already)
    CHECK(v_mid < 1.2f);
    CHECK(v_mid > 0.6f);                                   // (a walker's bend, not a stop)
    CHECK(v_after > 1.3f);
    float v_end = 1.0f; wp::at(P, P.len, nullptr, &v_end);
    CHECK(v_end == 0.0f);
    // a gentle bend: no slowing
    wp::Plan G;
    wp::build(G, { glm::vec3(0.0f), glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(40.0f, 0.0f, 2.0f) }, prm);
    float v_g = 0.0f; wp::at(G, G.corner_s[1], nullptr, &v_g);
    CHECK(v_g > 1.3f);
}

TEST_CASE("walk path: the heading turns at a bounded rate, and the follower stays on the curve", "[npc][walkpath]") {
    wp::Params prm; prm.v_cruise = 1.35f; prm.shift = 1.0f;
    wp::Plan P;
    wp::build(P, l_path(), prm, walk_L);
    REQUIRE(P.valid());
    // a follower as npc_people.cpp follow_plan / walk_toward does it, without the people round him
    glm::vec2 p(1.0f, 1.0f); float yaw = wp::yaw_of2(glm::vec2(1.0f, 0.0f)), rate = 0.0f, v = 0.0f, s = 0.0f;
    const float dt = 0.1f, w_max = 2.0f, w_acc = 7.0f;
    float worst_rate = 0.0f, worst_acc = 0.0f, worst_off = 0.0f;
    int steps = 0;
    while (s < P.len - 0.15f && steps < 400) {
        s = wp::project(P, p, s);
        float vh = 0.0f, vo = 0.0f; wp::at(P, s, nullptr, &vh); wp::at(P, std::min(s + 0.4f, P.len), nullptr, &vo);
        const float L = wp::lookahead(std::max(vh, 0.3f));
        const glm::vec3 tg = s + L >= P.len ? P.pts.back().p : wp::at(P, s + L);
        const glm::vec2 d(tg.x - p.x, tg.z - p.y);
        if (glm::length(d) < 0.05f) break;
        const float y0 = yaw, r0 = rate;
        yaw = wp::steer_yaw(yaw, rate, wp::yaw_of2(d), dt, w_max, w_acc);
        worst_rate = std::max(worst_rate, std::abs(wp::wrap(yaw - y0)) / dt);
        worst_acc = std::max(worst_acc, std::abs(rate - r0) / dt);
        const float err = std::abs(wp::wrap(wp::yaw_of2(d) - yaw));
        const float vw = std::min(1.35f, std::max({ vh, vo, 0.25f })) * std::clamp(1.0f - (err - 0.25f) / 1.1f, 0.1f, 1.0f);
        v += std::clamp(vw - v, -3.0f * dt, 2.2f * dt);
        p += wp::dir_of_yaw(yaw) * (v * dt);
        worst_off = std::max(worst_off, dist_to_plan(P, p));
        CHECK(in_L(p));
        ++steps;
    }
    CHECK(s > P.len - 1.0f);                       // (got round)
    CHECK(worst_rate <= w_max + 1e-3f);
    CHECK(worst_acc <= w_acc + 1e-3f);
    CHECK(worst_off < 0.25f);
    // steer_yaw on its own: a half turn is made at no more than w_max, and it does not swing past
    float y = 0.0f, r = 0.0f, prev = 0.0f;
    for (int i = 0; i < 60; ++i) { prev = y; y = wp::steer_yaw(y, r, 3.0f, 0.1f, 2.0f, 7.0f); CHECK(std::abs(y - prev) <= 0.2f + 1e-4f); CHECK(y <= 3.0f + 1e-4f); }
    CHECK(std::abs(y - 3.0f) < 0.01f);
}

TEST_CASE("walk ahead: six samples, later and later, on the way; the stop and its facing", "[npc][walkpath]") {
    wp::Params prm; prm.v_cruise = 1.35f; prm.v_start = 1.0f; prm.stop_end = true;
    wp::Plan P;
    wp::build(P, { glm::vec3(0.0f), glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(3.0f, 0.0f, 1.5f) }, prm);
    REQUIRE(P.valid());
    WalkAhead wa; WalkStop st;
    wp::ahead(P, 0.0f, 1.0f, glm::vec2(1.0f, 0.0f), wa, st);
    REQUIRE(wa.n == 6);
    float s_prev = -1.0f;
    for (int i = 0; i < 6; ++i) {
        CHECK(wa.t[i] == kWalkAheadT[i]);
        if (i) CHECK(wa.t[i] > wa.t[i - 1]);
        CHECK(dist_to_plan(P, wa.pos[i]) < 1e-3f);           // (on the way)
        const float s = wp::project(P, wa.pos[i], std::max(s_prev, 0.0f));
        CHECK(s >= s_prev - 1e-3f);                           // (and further along it each time)
        s_prev = s;
        CHECK(std::abs(glm::length(wa.dir[i]) - 1.0f) < 1e-3f);
        CHECK(wa.speed[i] >= 0.0f);
        CHECK(wa.speed[i] <= 1.35f + 1e-3f);
    }
    CHECK(st.stop);
    CHECK(glm::distance(st.pos, glm::vec2(3.0f, 1.5f)) < 1e-3f);
    CHECK(glm::distance(st.dir, glm::vec2(1.0f, 0.0f)) < 1e-3f);
    CHECK(st.in > 1.4f);
    CHECK(st.in < 6.0f);
    // pushed off his way (half a metre to the side): the samples start from where he is and are back on it by the last
    const glm::vec2 off_way(0.5f, 0.5f);
    wp::ahead(P, 0.5f, 1.0f, glm::vec2(1.0f, 0.0f), wa, st, &off_way);
    REQUIRE(wa.n == 6);
    CHECK(glm::distance(wa.pos[0], off_way) < 0.45f);
    CHECK(dist_to_plan(P, wa.pos[5]) < 1e-3f);
    for (int i = 1; i < 5; ++i) CHECK(dist_to_plan(P, wa.pos[i]) <= dist_to_plan(P, wa.pos[i - 1]) + 1e-3f);
    // the sample at the stop: standing, facing the way he will turn to
    wp::ahead(P, P.len - 0.3f, 0.3f, glm::vec2(1.0f, 0.0f), wa, st);
    REQUIRE(wa.n == 6);
    CHECK(wa.speed[5] == 0.0f);
    CHECK(glm::distance(wa.pos[5], glm::vec2(3.0f, 1.5f)) < 1e-3f);
    CHECK(glm::distance(wa.dir[5], glm::vec2(1.0f, 0.0f)) < 1e-3f);
}

TEST_CASE("walk ahead: the slot is read whole while it is written", "[npc][walkpath]") {
    WalkAheadSlot slot;
    std::atomic<bool> stop{ false };
    std::thread writer([&] {
        for (uint32_t k = 1; !stop.load(); ++k) {
            WalkAhead a{}; a.n = 6;
            for (int i = 0; i < 6; ++i) { a.t[i] = float(k); a.pos[i] = glm::vec2(float(k)); a.dir[i] = glm::vec2(float(k)); a.speed[i] = float(k); }
            WalkStop s; s.step = k; s.in = float(k);
            slot.write(a, s);
        }
    });
    int reads = 0, torn = 0;
    for (int i = 0; i < 20000; ++i) {
        WalkAhead a; WalkStop s;
        if (!slot.read(a, s)) continue;
        ++reads;
        if (a.n == 0) continue;
        const float k = a.t[0];
        for (int j = 0; j < 6; ++j) torn += a.t[j] != k || a.pos[j].x != k || a.dir[j].y != k || a.speed[j] != k;
        torn += s.in != k || float(s.step) != k;
    }
    stop = true;
    writer.join();
    CHECK(reads > 1000);
    CHECK(torn == 0);
}
