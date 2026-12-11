// THE WAY AHEAD FOR AN NPC'S BODY (anim/future_path.h, engine/npc_future.h; 2026-12-11, agent "npcturn"): the motion
// matcher's request built from the NPC world's walk-ahead samples - their timing against the drawn moment (the view's lag,
// the slot's age), corners, stops - and, without a plan, from the drawn motion.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "anim/future_path.h"
#include "engine/npc_future.h"

#include <cmath>

using namespace vibe;
using Catch::Matchers::WithinAbs;

namespace {
const float kHz[3] = { 1.0f / 3.0f, 2.0f / 3.0f, 1.0f };

// A walker at the origin at the moment of the world's step, going north (-z) at v; from t_turn on east (+x), and stopping
// at t_stop (if > 0) facing stop_dir.
npc::WalkAhead straight_then_east(float v, float t_turn, float t_stop, npc::WalkStop& ws, glm::vec2 stop_dir = glm::vec2(1.0f, 0.0f)) {
    npc::WalkAhead wa{};
    wa.n = 6;
    ws = npc::WalkStop{};
    for (int i = 0; i < 6; ++i) {
        float t = npc::kWalkAheadT[i];
        const bool stopped = t_stop > 0.0f && t >= t_stop;
        const float tm = stopped ? t_stop : t;
        wa.t[i] = t;
        if (tm <= t_turn) { wa.pos[i] = glm::vec2(0.0f, -v * tm); wa.dir[i] = glm::vec2(0.0f, -1.0f); }
        else { wa.pos[i] = glm::vec2(v * (tm - t_turn), -v * t_turn); wa.dir[i] = glm::vec2(1.0f, 0.0f); }
        wa.speed[i] = stopped ? 0.0f : v;
        if (stopped) wa.dir[i] = stop_dir;
    }
    if (t_stop > 0.0f) {
        ws.stop = true; ws.in = t_stop; ws.dir = stop_dir;
        ws.pos = t_stop <= t_turn ? glm::vec2(0.0f, -v * t_stop) : glm::vec2(v * (t_stop - t_turn), -v * t_turn);
    }
    return wa;
}

anim::MotionNow drawn(glm::vec2 pos, float yaw, float speed) {
    anim::MotionNow m;
    m.pos = pos; m.yaw = yaw;
    m.vel = glm::vec2(std::sin(yaw), -std::cos(yaw)) * speed;
    return m;
}
}  // namespace

TEST_CASE("npc way ahead: sample timing against the drawn moment (lag and age)", "[anim][future]") {
    const float v = 1.4f;
    npc::WalkStop ws;
    const npc::WalkAhead wa = straight_then_east(v, 10.0f, 0.0f, ws);
    // the drawn view is `lag` behind the step the samples start from: it is v * lag further back, and every horizon h is
    // still v * h ahead of IT (the samples are t + lag ahead of what is drawn)
    for (float lag : { 0.0f, 0.05f, 0.1f }) {
        anim::Future f;
        REQUIRE(npcfuture::from_walk(wa, ws, lag, 0.0f, drawn(glm::vec2(0.0f, v * lag), 0.0f, v), kHz, f));
        CHECK(f.planned);
        for (int h = 0; h < 3; ++h) {
            CHECK_THAT(f.traj.pos[h].y, WithinAbs(-v * kHz[h], 1e-4));
            CHECK_THAT(f.traj.pos[h].x, WithinAbs(0.0, 1e-5));
            CHECK_THAT(f.traj.dir[h].y, WithinAbs(-1.0, 1e-5));
        }
        CHECK_THAT(f.traj.vel_end.y, WithinAbs(-v, 1e-4));
        CHECK_THAT(f.wish.y, WithinAbs(-v, 1e-4));
        CHECK(f.bend < 1e-4f);
        CHECK(f.stop_in < 0.0f);
    }
    // a slot written `age` before the world's last step (a walker stepped less often): the drawn body is further on
    for (float age : { 0.1f, 0.3f }) {
        const float lag = 0.05f;
        anim::Future f;
        REQUIRE(npcfuture::from_walk(wa, ws, lag, age, drawn(glm::vec2(0.0f, -v * (age - lag)), 0.0f, v), kHz, f));
        for (int h = 0; h < 3; ++h) CHECK_THAT(f.traj.pos[h].y, WithinAbs(-v * kHz[h], 1e-4));
    }
    // too old, or no samples: no plan (the caller carries the motion on)
    anim::Future f;
    CHECK_FALSE(npcfuture::from_walk(wa, ws, 0.05f, npcfuture::kMaxAge + 0.1f, drawn(glm::vec2(0.0f), 0.0f, v), kHz, f));
    npc::WalkAhead none{};
    CHECK_FALSE(npcfuture::from_walk(none, ws, 0.05f, 0.0f, drawn(glm::vec2(0.0f), 0.0f, v), kHz, f));
}

TEST_CASE("npc way ahead: a corner is in the request before the body turns, in its own frame at any yaw", "[anim][future]") {
    const float v = 1.4f;
    npc::WalkStop ws;
    const npc::WalkAhead wa = straight_then_east(v, 0.5f, 0.0f, ws);
    anim::Future f;
    REQUIRE(npcfuture::from_walk(wa, ws, 0.0f, 0.0f, drawn(glm::vec2(0.0f), 0.0f, v), kHz, f));
    // 1/3 s: still straight on; 2/3 and 1 s: round the corner to the right (+x in the body's frame), facing it
    CHECK_THAT(f.traj.dir[0].y, WithinAbs(-1.0, 1e-4));
    CHECK(f.traj.dir[1].x > 0.5f);
    CHECK_THAT(f.traj.dir[2].x, WithinAbs(1.0, 1e-4));
    CHECK(f.traj.pos[2].x > 0.5f * v * 0.5f);
    CHECK_THAT(f.traj.pos[2].y, WithinAbs(-v * 0.5f, 0.02));
    CHECK_THAT(f.traj.vel_end.x, WithinAbs(v, 1e-3));
    CHECK_THAT(f.bend, WithinAbs(1.5707963, 1e-4));
    // the same way turned round the world by any yaw gives the same request
    for (float yaw : { 1.0f, -2.5f }) {
        const float c = std::cos(yaw), s = std::sin(yaw);
        auto rot = [&](glm::vec2 p) { return glm::vec2(p.x * c - p.y * s, p.x * s + p.y * c); };    // (turns (0,-1) to the yaw's forward)
        npc::WalkAhead r = wa;
        for (int i = 0; i < 6; ++i) { r.pos[i] = rot(wa.pos[i]); r.dir[i] = rot(wa.dir[i]); }
        anim::Future g;
        REQUIRE(npcfuture::from_walk(r, ws, 0.0f, 0.0f, drawn(glm::vec2(0.0f), yaw, v), kHz, g));
        for (int h = 0; h < 3; ++h) {
            CHECK_THAT(g.traj.pos[h].x, WithinAbs(f.traj.pos[h].x, 1e-4));
            CHECK_THAT(g.traj.pos[h].y, WithinAbs(f.traj.pos[h].y, 1e-4));
            CHECK_THAT(g.traj.dir[h].x, WithinAbs(f.traj.dir[h].x, 1e-4));
            CHECK_THAT(g.traj.dir[h].y, WithinAbs(f.traj.dir[h].y, 1e-4));
        }
        CHECK_THAT(g.bend, WithinAbs(f.bend, 1e-4));
    }
}

TEST_CASE("npc way ahead: a stop - where, when, the facing there, no wish once it is reached", "[anim][future]") {
    const float v = 1.2f;
    npc::WalkStop ws;
    // stops 0.5 s on, turning to face east (+x) there
    const npc::WalkAhead wa = straight_then_east(v, 10.0f, 0.5f, ws);
    const float lag = 0.08f;
    anim::Future f;
    REQUIRE(npcfuture::from_walk(wa, ws, lag, 0.0f, drawn(glm::vec2(0.0f, v * lag), 0.0f, v), kHz, f));
    CHECK_THAT(f.stop_in, WithinAbs(0.5 + lag, 1e-5));                 // (seconds after the drawn moment)
    CHECK_THAT(f.stop_turn, WithinAbs(1.5707963, 1e-4));
    CHECK(f.bend >= 1.57f);
    // past the stop every horizon is at the stop, facing its way, with no speed
    CHECK_THAT(f.traj.pos[1].y, WithinAbs(-v * (0.5f + lag), 0.02));      // (the samples are 0.2 s apart: the last step is interpolated)
    CHECK_THAT(f.traj.pos[2].y, WithinAbs(-v * (0.5f + lag), 1e-3));
    CHECK_THAT(f.traj.dir[2].x, WithinAbs(1.0, 1e-4));
    CHECK(glm::length(f.traj.vel_end) < 1e-4f);
    CHECK(glm::length(f.wish) > 0.5f);                               // (0.2 s on he is still walking)
    // the same samples half a second later (he stands as the step is made): no wish - the feet take the last turn
    npc::WalkAhead late = wa;
    for (int i = 0; i < 6; ++i) late.t[i] -= 0.5f;
    npc::WalkStop ws2 = ws; ws2.in -= 0.5f;
    anim::Future g;
    REQUIRE(npcfuture::from_walk(late, ws2, lag, 0.0f, drawn(glm::vec2(0.0f, -0.55f), 0.0f, 0.2f), kHz, g));
    CHECK(glm::length(g.wish) < 1e-4f);
    CHECK_THAT(g.stop_in, WithinAbs(lag, 1e-5));
    CHECK_THAT(g.traj.dir[2].x, WithinAbs(1.0, 1e-4));
}

TEST_CASE("npc way ahead without a plan: the drawn motion carried on (clients, runners)", "[anim][future]") {
    // straight on: v * h ahead, facing ahead
    anim::MotionNow m = drawn(glm::vec2(5.0f, 3.0f), 0.7f, 1.4f);
    anim::Future f = anim::future_from_motion(m, kHz);
    CHECK_FALSE(f.planned);
    for (int h = 0; h < 3; ++h) {
        CHECK_THAT(f.traj.pos[h].y, WithinAbs(-1.4 * kHz[h], 2e-3));
        CHECK_THAT(f.traj.pos[h].x, WithinAbs(0.0, 1e-4));
        CHECK_THAT(f.traj.dir[h].y, WithinAbs(-1.0, 1e-5));
    }
    CHECK(f.stop_in < 0.0f);
    // turning right at 2 rad/s: the way and the facing go on turning right, less and less (turn_hold)
    m.yaw_rate = 2.0f;
    f = anim::future_from_motion(m, kHz);
    CHECK(f.traj.dir[2].x > f.traj.dir[0].x);
    CHECK(f.traj.dir[0].x > 0.3f);
    CHECK(f.traj.pos[2].x > 0.2f);
    const float hold = anim::FutureParams{}.turn_hold;
    CHECK_THAT(f.bend, WithinAbs(2.0 * hold * (1.0 - std::exp(-1.4 / hold)), 1e-4));
    CHECK_THAT(glm::length(f.traj.dir[2]), WithinAbs(1.0, 1e-5));
    // slowing at 2 m/s^2 from 1 m/s: stands after half a second, a quarter of a metre on
    m = drawn(glm::vec2(0.0f), 0.0f, 1.0f);
    m.accel = -2.0f;
    f = anim::future_from_motion(m, kHz);
    CHECK_THAT(f.stop_in, WithinAbs(0.5, 1e-4));
    CHECK_THAT(f.traj.pos[2].y, WithinAbs(-0.25, 5e-3));
    CHECK(glm::length(f.traj.vel_end) < 1e-4f);
    CHECK(glm::length(f.wish) > 0.5f);
    // standing: nothing moves
    f = anim::future_from_motion(drawn(glm::vec2(1.0f), 2.0f, 0.0f), kHz);
    for (int h = 0; h < 3; ++h) CHECK(glm::length(f.traj.pos[h]) < 1e-6f);
    CHECK(glm::length(f.wish) < 1e-6f);
}

TEST_CASE("npc way ahead: samples older than the drawn moment are skipped, the way stays monotonic", "[anim][future]") {
    const float v = 1.4f;
    npc::WalkStop ws;
    const npc::WalkAhead wa = straight_then_east(v, 10.0f, 0.0f, ws);
    // written 0.6 s before the last step, drawn 0.1 behind it: the drawn body is 0.5 s along the samples
    anim::Future f;
    REQUIRE(npcfuture::from_walk(wa, ws, 0.1f, 0.6f, drawn(glm::vec2(0.0f, -v * 0.5f), 0.0f, v), kHz, f));
    CHECK(f.traj.pos[0].y < 0.0f);
    CHECK(f.traj.pos[1].y < f.traj.pos[0].y);
    CHECK(f.traj.pos[2].y < f.traj.pos[1].y);
    for (int h = 0; h < 3; ++h) CHECK_THAT(f.traj.pos[h].y, WithinAbs(-v * kHz[h], 1e-3));
}
