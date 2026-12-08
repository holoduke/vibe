// The eye over steps (game/step_ease.h) and the walker on a flight of box stairs (game/player.cpp: step up,
// step down). docs/ARCHITECTURE.md "Stairs: the eye over steps" (2026-12-08).
#include "game/player.h"
#include "game/step_ease.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace vibe;

TEST_CASE("step ease: a step leaves the eye where it was and takes it over smoothly", "[stairs]") {
    game::step_ease::State s;
    game::step_ease::add(s, 0.19f);                 // the body went up 19 cm
    REQUIRE(s.off == 0.19f);
    float prev_eye = -0.19f, prev_v = 0.0f, max_dv = 0.0f;
    const float dt = 1.0f / 120.0f;
    for (int i = 0; i < 120; ++i) {
        game::step_ease::tick(s, dt);
        const float eye = -s.off, v = (eye - prev_eye) / dt;
        REQUIRE(eye >= prev_eye - 1e-6f);           // never back down (critically damped: no overshoot)
        REQUIRE(eye <= 1e-6f);
        max_dv = std::max(max_dv, std::abs(v - prev_v));
        prev_eye = eye; prev_v = v;
    }
    REQUIRE(std::abs(s.off) < 0.002f);              // there within a second
    REQUIRE(max_dv < 0.4f);                         // its speed has no jump (a first-order decay: 1.9 m/s at once)
}

TEST_CASE("step ease: stable for any tick length", "[stairs]") {
    for (float dt : { 1.0f / 240.0f, 1.0f / 30.0f, 0.5f, 3.0f }) {
        game::step_ease::State s; game::step_ease::add(s, -0.5f);
        for (int i = 0; i < std::max(50, int(2.0f / dt)); ++i) { game::step_ease::tick(s, dt); REQUIRE(std::abs(s.off) <= 0.5f + 1e-6f); }
        REQUIRE(std::abs(s.off) < 0.01f);
    }
}

namespace {
// A flight like the beach's: treads 0.30 m deep, 0.19 m risers, down toward +x, 1.7 m wide; a landing
// at either end. Each tread is a box from 0.6 m under its top (beach.col).
std::vector<collision::AABB> flight(int n, float top) {
    std::vector<collision::AABB> w;
    w.push_back({ glm::vec3(-6.0f, top - 1.0f, -0.85f), glm::vec3(0.0f, top, 0.85f) });
    for (int k = 0; k < n; ++k) {
        const float t = top - 0.19f * float(k + 1);
        w.push_back({ glm::vec3(0.3f * k, t - 0.6f, -0.85f), glm::vec3(0.3f * (k + 1), t, 0.85f) });
    }
    const float bot = top - 0.19f * float(n);
    w.push_back({ glm::vec3(0.3f * n, bot - 1.0f, -0.85f), glm::vec3(0.3f * n + 8.0f, bot, 0.85f) });
    return w;
}
struct WalkStats { int air = 0, ticks = 0; float max_dv = 0.0f, mean_v = 0.0f; float feet_end = 0.0f; };
// Walks along x (dir +1 down, -1 up) at the stick's `amount` (+ sprint), the eye as drawn = position + eye
// offset - the step ease; the stats over the flight's middle.
WalkStats walk(const std::vector<collision::AABB>& w, float x0, float y0, float dir, float amount, bool sprint, float xa, float xb) {
    game::Player P;
    const float half = game::Player::kHalfExtents.y, dt = 1.0f / 120.0f;
    P.position = glm::vec3(x0, y0 + half + 0.01f, 0.0f);
    P.yaw = dir > 0.0f ? 1.5707963f : -1.5707963f;
    for (int i = 0; i < 30; ++i) game::update_player(P, game::PlayerInput{}, w, dt);
    WalkStats st; float prev_eye = 0.0f, prev_v = 0.0f; int inside = 0; float sum_v = 0.0f;
    for (int i = 0; i < 120 * 20; ++i) {
        game::PlayerInput in; in.ay = amount; in.sprint = sprint;
        game::update_player(P, in, w, dt);
        const float eye = P.position.y + game::Player::kEyeOffsetStand - P.step_smooth_offset;
        const float x = P.position.x;
        if (x > xa && x < xb) {
            const float v = (eye - prev_eye) / dt;
            if (inside >= 2) { st.max_dv = std::max(st.max_dv, std::abs(v - prev_v)); sum_v += v; ++st.ticks; if (!P.on_ground) ++st.air; }
            ++inside; prev_v = v;
        }
        prev_eye = eye;
        if ((dir > 0.0f && x > xb + 2.0f) || (dir < 0.0f && x < xa - 2.0f)) break;
    }
    st.mean_v = st.ticks ? sum_v / float(st.ticks) : 0.0f;
    st.feet_end = P.position.y - half;
    return st;
}
}  // namespace

TEST_CASE("stairs: walking down a box flight never leaves the ground and the eye goes down evenly", "[stairs]") {
    const auto w = flight(40, 10.0f);
    for (int pace = 0; pace < 3; ++pace) {
        const float amount = pace == 0 ? 0.45f : 1.0f; const bool sprint = pace == 2;
        const WalkStats s = walk(w, -3.0f, 10.0f, 1.0f, amount, sprint, 1.5f, 10.5f);
        INFO("pace " << pace << ": " << s.ticks << " ticks, " << s.air << " in the air, eye speed " << s.mean_v << " m/s, its largest change in a tick " << s.max_dv << " m/s");
        REQUIRE(s.ticks > 100);
        REQUIRE(s.air == 0);                         // (before: a fall off every tread - half the ticks in the air)
        REQUIRE(s.mean_v < -0.5f);
        REQUIRE(s.max_dv < 0.5f);                    // (before: a landing took 2 - 3 m/s off the eye's speed in one tick)
        REQUIRE(std::abs(s.feet_end - (10.0f - 0.19f * 40.0f)) < 0.01f);
    }
}

TEST_CASE("stairs: walking up a box flight the eye goes up evenly", "[stairs]") {
    const auto w = flight(40, 10.0f);
    for (int pace = 0; pace < 3; ++pace) {
        const float amount = pace == 0 ? 0.45f : 1.0f; const bool sprint = pace == 2;
        const WalkStats s = walk(w, 15.0f, 10.0f - 0.19f * 40.0f, -1.0f, amount, sprint, 1.5f, 10.5f);
        INFO("pace " << pace << ": " << s.ticks << " ticks, " << s.air << " in the air, eye speed " << s.mean_v << " m/s, its largest change in a tick " << s.max_dv << " m/s");
        REQUIRE(s.ticks > 100);
        REQUIRE(s.mean_v > 0.5f);
        REQUIRE(s.max_dv < 0.5f);                    // (the exponential decay: 1.9 m/s at each step)
        REQUIRE(std::abs(s.feet_end - 10.0f) < 0.01f);
    }
}

TEST_CASE("stairs: a jump is not eased, a ledge higher than a step is a fall", "[stairs]") {
    // a 1 m drop: walking off it he falls (no snap), and the ease stays out of it
    std::vector<collision::AABB> w = { { glm::vec3(-6, 0, -2), glm::vec3(0, 1, 2) }, { glm::vec3(0, -1, -2), glm::vec3(8, 0, 2) } };
    game::Player P; const float dt = 1.0f / 120.0f;
    P.position = glm::vec3(-2.0f, 1.0f + 0.91f, 0.0f); P.yaw = 1.5707963f;
    for (int i = 0; i < 30; ++i) game::update_player(P, game::PlayerInput{}, w, dt);
    bool fell = false;
    for (int i = 0; i < 240; ++i) {
        game::PlayerInput in; in.ay = 1.0f;
        game::update_player(P, in, w, dt);
        if (!P.on_ground) fell = true;
        REQUIRE(std::abs(P.step_smooth_offset) < 0.02f);
    }
    REQUIRE(fell);
    REQUIRE(std::abs(P.position.y - 0.9f) < 0.02f);
}
