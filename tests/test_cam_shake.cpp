// The view's shake on a blow (engine/cam_shake.h): how much trauma a blow is, how it runs out, how far
// the view turns and is pushed, that it is smooth, the same at any frame rate, scaled by the setting.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/cam_shake.h"

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

using namespace vibe;
using namespace vibe::cam_shake;

namespace {
const glm::vec3 R(1.0f, 0.0f, 0.0f), U(0.0f, 1.0f, 0.0f), F(0.0f, 0.0f, -1.0f);
struct Run { float most_turn = 0.0f, most_push = 0.0f, most_fov = 0.0f, most_step = 0.0f, quiet_at = -1.0f, push_at_end = 0.0f; };
// One blow, played for two seconds at `hz` frames a second.
Run play(float trauma, glm::vec3 dir, float scale, bool seat, float hz) {
    State s; add(s, trauma, dir);
    Run r; Out last{}; bool has = false;
    const float dt = 1.0f / hz;
    for (float t = 0.0f; t < 2.0f; t += dt) {
        const Out o = step(s, dt, scale, seat, R, U, F);
        const float turn = glm::degrees(std::max(std::abs(o.pitch), std::max(std::abs(o.yaw), std::abs(o.roll))));
        r.most_turn = std::max(r.most_turn, turn);
        r.most_push = std::max(r.most_push, glm::length(o.offset));
        r.most_fov = std::max(r.most_fov, o.fov_deg);
        if (has) r.most_step = std::max(r.most_step, glm::degrees(std::max(std::abs(o.pitch - last.pitch), std::max(std::abs(o.yaw - last.yaw), std::abs(o.roll - last.roll)))));
        if (r.quiet_at < 0.0f && s.trauma <= 0.0f) r.quiet_at = t;
        r.push_at_end = glm::length(o.offset);
        last = o; has = true;
    }
    return r;
}
}  // namespace

TEST_CASE("how hard a blow is: nothing for a nudge, everything for a hard crash", "[shake]") {
    CHECK(trauma_of(1.0f) == 0.0f);
    CHECK(trauma_of(5.0f) > 0.10f);
    CHECK(trauma_of(5.0f) < 0.30f);
    CHECK(trauma_of(16.0f) == Catch::Approx(1.0f));
    CHECK(trauma_of(40.0f) == Catch::Approx(1.0f));
    float last = 0.0f;
    for (float v = 1.6f; v < 20.0f; v += 0.1f) { CHECK(trauma_of(v) >= last); last = trauma_of(v); }
    CHECK(trauma_of_landing(2.0f) == 0.0f);                       // off a kerb
    CHECK(trauma_of_landing(9.0f) == Catch::Approx(0.6f));
    CHECK(trauma_of_jolt(0.5f) == 0.0f);
    CHECK(trauma_of_jolt(5.0f) <= 0.30f);
    CHECK(trauma_of_blast(1.0f, 0.0f) == Catch::Approx(std::sqrt(0.85f)));     // a bomb beside one
    CHECK(trauma_of_blast(1.0f, 45.0f) == Catch::Approx(std::sqrt(0.425f)));
    CHECK(trauma_of_blast(1.0f, 200.0f) < 0.25f);                  // (the shake - its square - a twentieth)
    CHECK(trauma_of_blast(0.5f, 10.0f) < trauma_of_blast(2.0f, 10.0f));
    {   // a rumble holds the trauma while it is called, adds no push, and runs out afterwards
        State s;
        for (int i = 0; i < 120; ++i) { hold(s, trauma_of_rumble(0.36f)); step(s, 1.0f / 60.0f, 1.0f, false, glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, -1)); }
        CHECK(s.trauma > 0.55f);
        CHECK(glm::length(s.lunge) == 0.0f);
        for (int i = 0; i < 60; ++i) step(s, 1.0f / 60.0f, 1.0f, false, glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, -1));
        CHECK(s.trauma == 0.0f);
    }
}

TEST_CASE("a hard crash: a degree or two for two thirds of a second, pushed forward, never past the caps", "[shake]") {
    const Run r = play(1.0f, F, 0.55f, false, 120.0f);            // the default setting, the chase view
    CHECK(r.most_turn > 0.5f);
    CHECK(r.most_turn < kMaxTurnDeg);
    CHECK(r.most_push > 0.015f);
    CHECK(r.most_push < kLunge * 1.25f);
    CHECK(r.most_fov > 1.0f);
    CHECK(r.most_fov <= kFovKickDeg);
    CHECK(r.quiet_at > 0.4f);
    CHECK(r.quiet_at < 0.8f);
    CHECK(r.push_at_end < 0.001f);                                // settled
    // at the full setting: still under the caps
    const Run full = play(1.0f, F, 1.0f, false, 120.0f);
    CHECK(full.most_turn <= kMaxTurnDeg + 1e-3f);
    CHECK(full.most_turn > r.most_turn);
    // blows on top of each other: the same caps
    State s;
    for (int i = 0; i < 8; ++i) add(s, 1.0f, F);
    CHECK(s.trauma == 1.0f);
    float most = 0.0f, push = 0.0f;
    for (int i = 0; i < 240; ++i) { const Out o = step(s, 1.0f / 120.0f, 1.0f, true, R, U, F); most = std::max(most, glm::degrees(std::max(std::abs(o.pitch), std::max(std::abs(o.yaw), std::abs(o.roll))))); push = std::max(push, glm::length(o.offset)); }
    CHECK(most <= kMaxTurnDeg + 1e-3f);
    CHECK(push <= kLungeSeat * 1.25f + 1e-4f);
}

TEST_CASE("a light blow is a twitch, the setting scales it, zero is nothing", "[shake]") {
    const Run light = play(0.25f, F, 0.55f, false, 120.0f), hard = play(1.0f, F, 0.55f, false, 120.0f);
    CHECK(light.most_turn < 0.25f * hard.most_turn);              // the shake is the trauma's square
    CHECK(light.quiet_at < 0.25f);
    const Run off = play(1.0f, F, 0.0f, false, 120.0f);
    CHECK(off.most_turn == 0.0f);
    CHECK(off.most_push == 0.0f);
    CHECK(off.most_fov == 0.0f);
}

TEST_CASE("the shake is smooth and the same at any frame rate", "[shake]") {
    const Run a = play(1.0f, F, 1.0f, false, 30.0f), b = play(1.0f, F, 1.0f, false, 240.0f);
    CHECK(a.most_turn == Catch::Approx(b.most_turn).margin(0.35f));
    CHECK(a.most_push == Catch::Approx(b.most_push).margin(0.012f));
    CHECK(b.most_step < 0.30f);                                   // at 240 a second no frame turns the view by more than a third of a degree
    const Run c = play(1.0f, F, 1.0f, false, 60.0f);
    CHECK(c.most_step < 0.95f);
}

TEST_CASE("the view is thrown the way the blow went; in the seat further and for longer", "[shake]") {
    State s; add(s, 0.8f, F);
    glm::vec3 sum(0.0f); float pitch_sum = 0.0f;
    for (int i = 0; i < 12; ++i) { const Out o = step(s, 1.0f / 120.0f, 1.0f, false, R, U, F); sum += o.offset; pitch_sum += o.pitch; }
    CHECK(glm::dot(glm::normalize(sum), F) > 0.99f);              // forward
    State side; add(side, 0.8f, R);
    glm::vec3 ss(0.0f);
    for (int i = 0; i < 12; ++i) ss += step(side, 1.0f / 120.0f, 1.0f, false, R, U, F).offset;
    CHECK(glm::dot(glm::normalize(ss), R) > 0.99f);
    const Run chase = play(0.8f, F, 1.0f, false, 120.0f), seat = play(0.8f, F, 1.0f, true, 120.0f);
    CHECK(seat.most_push > 1.3f * chase.most_push);
    // (the head is still coming back when the chase view has settled)
    State c2, s2; add(c2, 0.8f, F); add(s2, 0.8f, F);
    Out oc, os;
    for (int i = 0; i < 54; ++i) { oc = step(c2, 1.0f / 120.0f, 1.0f, false, R, U, F); os = step(s2, 1.0f / 120.0f, 1.0f, true, R, U, F); }
    CHECK(glm::length(os.offset) > glm::length(oc.offset));
}
