// The player's gait in MOTION (2026-12-12, agent "gait2"): the human pace and soft sync (anim/pace_sync.h), the prediction
// that turns the body to its travel (trajectory.h), and the motion harness (anim/gait_harness.h) on the shipped asset -
// bounds for what reads as wonky: planted feet that slide, the matcher hopping (and hopping to the mirrored step), legs
// that snap, MotionBricks on plain flat ground. Measured numbers, the LaFAN1 cook's too: docs/animation/lafan.md "Motion".
#include "anim/gait_harness.h"
#include "anim/pace_sync.h"
#include "anim/trajectory.h"
#include "game/player.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace vibe;
using namespace vibe::anim;

namespace {
const AnimationSet* shipped() {
    static AnimationSet set;
    static bool tried = false, ok = false;
    if (!tried) {
        tried = true;
        std::string why;
        ok = set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why);
    }
    return ok ? &set : nullptr;
}
}  // namespace

TEST_CASE("pace: a start and a stop at a person's pace, the drawn root within 15 cm of the capsule", "[anim][gait]") {
    PaceParams pp;
    PaceSync ps;
    const float dt = 1.0f / 60.0f;
    glm::vec2 cap(0.0f), cap_v(0.0f);
    const glm::vec2 wish(0.0f, -4.0f);
    float t95 = -1.0f, most_off = 0.0f, peak = 0.0f;
    for (int i = 0; i < 120; ++i) {
        // (the capsule as the controller has it: at the run in about a tenth of a second)
        cap_v = glm::mix(cap_v, wish, 1.0f - std::exp(-dt * 30.0f));
        cap += cap_v * dt;
        ps.update(cap, cap_v, wish, pp, dt, true);
        if (t95 < 0.0f && glm::length(ps.vel) >= 0.95f * 4.0f) t95 = float(i + 1) * dt;
        most_off = std::max(most_off, glm::length(ps.offset));
        peak = std::max(peak, glm::length(ps.vel));
    }
    CHECK(t95 > 0.8f * pp.start_time);
    CHECK(t95 < 1.2f * pp.start_time);
    CHECK(peak < 4.0f * 1.01f);                         // (critically damped: no overshoot)
    CHECK(most_off <= pp.max_offset + 1e-4f);
    CHECK(glm::length(ps.offset) < 0.01f);              // (at a steady pace the root is back on the capsule)
    // the stop
    float t05 = -1.0f;
    for (int i = 0; i < 90; ++i) {
        cap_v = glm::mix(cap_v, glm::vec2(0.0f), 1.0f - std::exp(-dt * 20.0f));
        cap += cap_v * dt;
        ps.update(cap, cap_v, glm::vec2(0.0f), pp, dt, true);
        if (t05 < 0.0f && glm::length(ps.vel) <= 0.05f * 4.0f) t05 = float(i + 1) * dt;
        CHECK(glm::length(ps.offset) <= pp.max_offset + 1e-4f);
    }
    CHECK(t05 > 0.8f * pp.stop_time);
    CHECK(t05 < 1.2f * pp.stop_time);
    // switched off: the offset goes in about a tenth of a second, the root never jumps
    ps.offset = glm::vec2(0.15f, 0.0f);
    glm::vec2 last = cap + ps.offset;
    for (int i = 0; i < 12; ++i) {
        const glm::vec2 d = ps.update(cap, glm::vec2(0.0f), glm::vec2(0.0f), pp, dt, false);
        CHECK(glm::length(d - last) < 0.06f);
        last = d;
    }
    CHECK(glm::length(ps.offset) < 0.01f);
}

TEST_CASE("pace: a moving body's way turns at most turn_rate; a reversal goes through standing", "[anim][gait]") {
    PaceParams pp;
    glm::vec2 dir(0.0f, -1.0f);
    const glm::vec2 v(0.0f, -4.0f);
    const glm::vec2 t1 = pace_target(dir, v, glm::vec2(4.0f, 0.0f), pp, 1.0f / 60.0f);      // (90 degrees to the right)
    CHECK(std::abs(std::atan2(t1.x, -t1.y) - pp.turn_rate / 60.0f) < 1e-3f);
    glm::vec2 dir2(0.0f, -1.0f);
    const glm::vec2 t2 = pace_target(dir2, v, glm::vec2(0.0f, 4.0f), pp, 1.0f / 60.0f);    // (straight back)
    CHECK(t2.y > 3.9f);
}

TEST_CASE("trajectory: the human pace and a body that turns to its travel", "[anim][gait][trajectory]") {
    const float hz[3] = { 1.0f / 3.0f, 2.0f / 3.0f, 1.0f };
    const physics::MoveParams& mv = game::kPlayerMove;
    TrajectoryInput in;
    in.desired_velocity = glm::vec2(0.0f, -4.0f);
    const Trajectory quake = predict_trajectory(in, mv, hz);
    in.pace = true;
    in.pace_y_start = pace_y(0.4f);
    in.pace_y_stop = pace_y(0.35f);
    const Trajectory human = predict_trajectory(in, mv, hz);
    CHECK(-human.pos[0].y < -quake.pos[0].y - 0.2f);    // (a third of a second in, the person is behind the capsule)
    CHECK(glm::length(human.vel_end) > 3.9f);
    // walking to the right while facing ahead (the keys: right), not aiming: the facing ahead turns to the right
    TrajectoryInput side;
    side.velocity = side.desired_velocity = glm::vec2(1.8f, 0.0f);
    side.face_travel = true;
    const Trajectory tr = predict_trajectory(side, mv, hz);
    CHECK(tr.dir[0].x > 0.7f);
    CHECK(tr.dir[2].x > 0.95f);
    side.face_travel = false;
    CHECK(std::abs(predict_trajectory(side, mv, hz).dir[2].x) < 1e-4f);
    // the slow-pace push (game/player.cpp): an aimed walk from standing is at its pace within a third of a second
    TrajectoryInput aim;
    aim.desired_velocity = glm::vec2(0.0f, -1.8f);
    const Trajectory pushed = predict_trajectory(aim, mv, hz);
    aim.slow_push = false;
    const Trajectory unpushed = predict_trajectory(aim, mv, hz);
    CHECK(-pushed.pos[0].y > -unpushed.pos[0].y + 0.05f);
}

TEST_CASE("gait harness: every scenario runs and measures", "[anim][gait]") {
    const AnimationSet* set = shipped();
    if (!set) { WARN("assets/character/soldier.qanim not loaded: skipped"); return; }
    REQUIRE(gait::scenarios().size() >= 10);
    const gait::Metrics m = gait::run(*set, *gait::find_scenario("walk"));
    CHECK(m.frames == 360);
    CHECK(m.speed > 1.6f);
    CHECK(m.speed < 2.0f);
}

TEST_CASE("gait: every scenario - no MotionBricks on plain ground, no pose that jumps", "[anim][gait][mbricks]") {
    const AnimationSet* set = shipped();
    if (!set) { WARN("assets/character/soldier.qanim not loaded: skipped"); return; }
    for (const gait::Scenario& sc : gait::scenarios()) {
        INFO(sc.name);
        const gait::Metrics m = gait::run(*set, sc);
        CHECK(m.mbricks == 0.0f);
        // (guards, measured 2026-12-12 on the shipped set: the worst 58 degrees / 32 cm - a quarter turn at a run -, and
        //  17 cm/s of planted slide - a turn about at a walk, where the body pivots on a planted foot: open)
        CHECK(m.turn_pop < 75.0f);
        CHECK(m.pop_cm < 45.0f);
        CHECK(m.slide < 22.0f);
    }
}

TEST_CASE("gait: not aiming, the body runs to the side as a run - it does not sidestep at 4 m/s", "[anim][gait]") {
    const AnimationSet* set = shipped();
    if (!set) { WARN("assets/character/soldier.qanim not loaded: skipped"); return; }
    const gait::Scenario& sc = *gait::find_scenario("strafe_run");
    gait::Options facing_view;
    facing_view.face_travel = false;                    // (third_person_strafe, the default until 2026-12-12)
    const gait::Metrics view = gait::run(*set, sc, nullptr, facing_view), travel = gait::run(*set, sc);
    INFO("planted feet " << view.slide << " -> " << travel.slide << " cm/s, hips " << view.hip_p2p << " -> " << travel.hip_p2p << " cm");
    CHECK(travel.slide < 5.0f);                         // (measured 45 -> 0)
    CHECK(travel.slide < 0.5f * view.slide);
    CHECK(travel.hip_p2p < view.hip_p2p);
}

TEST_CASE("gait: soft legs - a held foot does not snap the knee when it lets go", "[anim][gait]") {
    const AnimationSet* set = shipped();
    if (!set) { WARN("assets/character/soldier.qanim not loaded: skipped"); return; }
    for (const char* name : { "slope", "sprint" }) {
        INFO(name);
        gait::Options hard;
        hard.tune.push_back({ "leg_soft", 0.0f });
        const gait::Metrics h = gait::run(*set, *gait::find_scenario(name), nullptr, hard), s = gait::run(*set, *gait::find_scenario(name));
        INFO("turn pop " << h.turn_pop << " -> " << s.turn_pop << " degrees, knee " << h.knee_deg << " -> " << s.knee_deg);
        CHECK(s.turn_pop < 0.9f * h.turn_pop);          // (measured 33 -> 25 and 32 -> 25)
        CHECK(s.knee_deg < h.knee_deg + 4.0f);          // (and the knees no more than a few degrees more bent)
        CHECK(s.slide < h.slide + 1.0f);
    }
}
