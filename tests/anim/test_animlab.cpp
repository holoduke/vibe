// The animation lab (2026-12-12, agent "animlab"): the gait metrics' maths (anim/gait_metrics.h), the scenarios' script
// (game/animlab_script.h) and the lab's floor (game/animlab_layout.h). docs/animation/animlab.md.
#include "anim/gait_metrics.h"
#include "game/animlab_layout.h"
#include "game/animlab_script.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <set>
#include <string>

using namespace vibe;
using Catch::Matchers::WithinAbs;
namespace gm = vibe::anim::gait;
namespace lab = vibe::game::animlab;

TEST_CASE("gait metrics: a planted foot that does not move does not slide; one dragged along does", "[anim][animlab]") {
    gm::FootSlide still, dragged;
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < 60; ++i) {
        still.add(0, glm::vec3(1.0f, 0.08f, 2.0f), 0.0f, true, dt);
        dragged.add(0, glm::vec3(0.5f * float(i) * dt, 0.08f, 0.0f), 0.0f, true, dt);      // 0.5 m/s over the ground
    }
    CHECK_THAT(still.mean_cm_s(), WithinAbs(0.0, 1e-4));
    CHECK_THAT(dragged.mean_cm_s(), WithinAbs(50.0, 0.01));
    CHECK(dragged.planted_pct() > 99.0f);
}

TEST_CASE("gait metrics: a swinging foot (lifted, or no contact) is not counted as slide", "[anim][animlab]") {
    gm::FootSlide s;
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < 120; ++i) {
        const bool down = (i / 30) % 2 == 0;
        // down: still at the ground; swinging: 4 m/s forward, 10 cm up, and the contact flag off
        const float x = down ? 0.0f : 4.0f * float(i % 30) * dt;
        s.add(1, glm::vec3(x, down ? 0.08f : 0.18f, 0.0f), 0.0f, down, dt);
    }
    CHECK(s.mean_cm_s() < 1.0f);
    CHECK_THAT(s.planted_pct(), WithinAbs(50.0, 0.5));
    // a contact flag on a foot well above its lowest (lifted by a step's IK) is not planted either
    gm::FootSlide t;
    t.add(0, glm::vec3(0, 0.08f, 0), 0.0f, true, dt);
    t.add(0, glm::vec3(0.2f, 0.20f, 0), 0.0f, true, dt);
    t.add(0, glm::vec3(0.4f, 0.20f, 0), 0.0f, true, dt);
    CHECK(t.n == 0);
}

TEST_CASE("gait metrics: hip wobble is the spread about the mean", "[anim][animlab]") {
    gm::Wobble w;
    for (int i = 0; i < 1000; ++i) w.add(0.3f + 0.05f * std::sin(float(i) * 0.1f));      // 5 cm sway round 30 cm
    CHECK_THAT(w.rms_cm(), WithinAbs(5.0 / std::sqrt(2.0), 0.1));
    CHECK_THAT(w.p2p_cm(), WithinAbs(10.0, 0.05));
}

TEST_CASE("gait metrics: rates from a cumulative counter and from a flag that flips", "[anim][animlab]") {
    gm::Rate sw, fl;
    const float dt = 0.1f;
    for (int i = 0; i < 20; ++i) {          // 2 s
        sw.add_count(uint32_t(100 + i / 5), dt);      // +3 over the run (starts at 100: only the change counts)
        fl.add_flag((i / 4) % 2 == 1, dt);            // flips at i 4, 8, 12, 16
    }
    CHECK_THAT(sw.per_s(), WithinAbs(1.5, 1e-4));
    CHECK_THAT(fl.per_s(), WithinAbs(2.0, 1e-4));
}

TEST_CASE("gait metrics: pose pop sees a snap and not steady motion", "[anim][animlab]") {
    gm::PosePop smooth, snap;
    const float dt = 1.0f / 60.0f;
    std::vector<glm::vec3> j(2);
    for (int i = 0; i < 120; ++i) {
        const float t = float(i) * dt;
        j[0] = glm::vec3(4.0f * t, 0, 0);                         // steady 4 m/s: no change of velocity
        j[1] = glm::vec3(0, 0.1f * std::sin(6.0f * t), 0);        // a gentle swing
        smooth.add(j, dt);
    }
    CHECK(smooth.worst < 0.5f);
    for (int i = 0; i < 60; ++i) {
        j[0] = glm::vec3(0.0f); j[1] = glm::vec3(i >= 30 ? 0.1f : 0.0f, 0, 0);      // joint 1 jumps 10 cm in one frame
        snap.add(j, dt);
    }
    CHECK(snap.worst_joint == 1);
    CHECK_THAT(snap.worst, WithinAbs(10.0, 0.01));        // (|v| = 6 m/s then 0: 6 / 60 m = 10 cm either side)
    // a hitch (a frame of half a second) restarts it instead of reading as a pop
    gm::PosePop hitch;
    j[1] = glm::vec3(0.0f);
    hitch.add(j, dt); hitch.add(j, dt);
    j[1] = glm::vec3(1.0f, 0, 0);
    hitch.add(j, 0.5f);
    hitch.add(j, dt);
    CHECK(hitch.worst < 1e-3f);
}

TEST_CASE("gait metrics: the barrel's angle to the crosshair", "[anim][animlab]") {
    CHECK_THAT(gm::angle_to_deg(glm::vec3(0), glm::vec3(0, 0, -1), glm::vec3(0, 0, -10)), WithinAbs(0.0, 1e-3));
    CHECK_THAT(gm::angle_to_deg(glm::vec3(0), glm::vec3(0, 0, -1), glm::vec3(10, 0, -10)), WithinAbs(45.0, 1e-3));
    CHECK_THAT(gm::angle_to_deg(glm::vec3(1), glm::vec3(0, 0, -1), glm::vec3(1)), WithinAbs(0.0, 1e-6));
    gm::Share sh; sh.add(true); sh.add(false); sh.add(false); sh.add(true);
    CHECK_THAT(sh.pct(), WithinAbs(50.0, 1e-4));
}

TEST_CASE("animlab script: every scenario the owner asked for is there, named once, with steps", "[anim][animlab]") {
    std::set<std::string> names;
    for (const lab::Scenario& s : lab::scenarios()) {
        CHECK(names.insert(s.name).second);
        CHECK(!s.steps.empty());
        CHECK(lab::duration(s) > 2.0f);
        CHECK(lab::duration(s) < 30.0f);
        for (const lab::Step& st : s.steps) { CHECK(st.dur > 0.0f); CHECK(std::abs(st.ax) <= 1.0f); CHECK(std::abs(st.ay) <= 1.0f); }
    }
    for (const char* n : { "walk", "run", "sprint", "start_stop", "turn90", "turn180", "strafe", "backpedal", "aim_walk", "aim_sweep",
                           "aim_sweep_walk", "shoot", "ramp10", "ramp20", "stairs" })
        CHECK(names.count(n) == 1);
}

TEST_CASE("animlab script: sampling walks through the steps and sweeps the view", "[anim][animlab]") {
    const lab::Scenario& sw = lab::scenarios()[size_t(lab::find("aim_sweep"))];
    // step 1 sweeps the pitch -60 .. +60 over 3 s, after 0.5 s of holding
    const lab::Cmd a = lab::sample(sw, 0.5f), b = lab::sample(sw, 2.0f), c = lab::sample(sw, 3.4999f);
    CHECK(a.step == 1); CHECK(a.aim);
    CHECK_THAT(a.pitch, WithinAbs(-60.0 * lab::kPi / 180.0, 1e-4));
    CHECK_THAT(b.pitch, WithinAbs(0.0, 1e-4));
    CHECK_THAT(c.pitch, WithinAbs(60.0 * lab::kPi / 180.0, 1e-3));
    const lab::Cmd end = lab::sample(sw, 1000.0f);
    CHECK(end.step == -1);
    CHECK(end.ax == 0.0f); CHECK(end.ay == 0.0f); CHECK(!end.fire);
    const lab::Scenario& t = lab::scenarios()[size_t(lab::find("turn180"))];
    CHECK_THAT(lab::sample(t, 2.15f).yaw, WithinAbs(lab::kPi * 0.5, 1e-3));      // half way through the turn about
    const lab::Scenario& sh = lab::scenarios()[size_t(lab::find("shoot"))];
    CHECK(lab::sample(sh, 0.8f).fire);
    CHECK(!lab::sample(sh, 0.3f).fire);
}

TEST_CASE("animlab script: the list of names", "[anim][animlab]") {
    std::string bad;
    CHECK(lab::parse_list("1").empty());
    CHECK(lab::parse_list(nullptr).empty());
    CHECK(lab::parse_list("all").size() == lab::scenarios().size());
    const std::vector<int> l = lab::parse_list("run,nonsense,stairs", &bad);
    REQUIRE(l.size() == 2);
    CHECK(std::string(lab::scenarios()[size_t(l[0])].name) == "run");
    CHECK(std::string(lab::scenarios()[size_t(l[1])].name) == "stairs");
    CHECK(bad == "nonsense");
}

TEST_CASE("animlab floor: the ramps' angles, the stairs' steps, the dummies' distances", "[anim][animlab]") {
    std::vector<lab::Box> boxes; std::vector<lab::Pad> pads;
    lab::layout(boxes, pads);
    for (const lab::Ramp& r : lab::kRamps) {
        const float slope = std::atan(lab::ramp_rise(r) / r.run) * 180.0f / lab::kPi;
        CHECK_THAT(slope, WithinAbs(r.deg, 1e-3));
        // the walker's floor along the ramp's middle is the ramp's surface: never a box above it, never a lip of more than a few cm
        const float zm = 0.5f * (r.z0 + r.z1);
        for (float x = 0.05f; x < 2.0f * r.run + r.top; x += 0.05f) {
            const float f = lab::floor_at(boxes, pads, x, zm);
            CHECK_THAT(f, WithinAbs(lab::ramp_height(r, x), 0.02));
        }
    }
    CHECK(lab::kRise < 0.40f);           // (under the walker's step-up: game_loop.cpp kStepUp, collision slide_move)
    float prev = 0.0f;
    const float zm = 0.5f * (lab::kStairZ0 + lab::kStairZ1);
    for (float x = 0.01f; x < lab::kTread * lab::kSteps * 2.0f + lab::kLanding; x += 0.01f) {
        const float f = std::max(lab::floor_at(boxes, pads, x, zm), 0.0f);
        CHECK(std::abs(f - prev) <= lab::kRise + 1e-4f);
        prev = f;
    }
    CHECK_THAT(prev, WithinAbs(0.0, 1e-4));       // (back on the floor after the stairs)
    // the dummies: 5, 15, 30 m in front of the firing spot, a body at chest height
    int bodies = 0;
    for (const lab::Box& b : boxes)
        if (b.paint == lab::Paint::Dummy && b.lo.y < 1.2f) {
            const glm::vec2 c(0.5f * (b.lo.x + b.hi.x), 0.5f * (b.lo.z + b.hi.z));
            const float d = glm::length(c - lab::kFireSpot.xz);
            CHECK((std::abs(d - 5.0f) < 1e-3f || std::abs(d - 15.0f) < 1e-3f || std::abs(d - 30.0f) < 1e-3f));
            ++bodies;
        }
    CHECK(bodies == 3);
}

TEST_CASE("animlab floor: every scenario starts on the open floor and stays on the lab", "[anim][animlab]") {
    std::vector<lab::Box> boxes; std::vector<lab::Pad> pads;
    lab::layout(boxes, pads);
    for (const lab::Scenario& s : lab::scenarios()) {
        INFO(s.name);
        CHECK_THAT(lab::floor_at(boxes, pads, s.spot.xz.x, s.spot.xz.y), WithinAbs(0.0, 1e-4));
        // dead reckoning at the asked pace (4 m/s a full push, 6.8 sprinting, 1.8 aimed): the path stays inside the rail
        glm::vec2 p = s.spot.xz;
        for (float t = 0.0f; t < lab::duration(s); t += 0.02f) {
            const lab::Cmd c = lab::sample(s, t);
            const float yaw = s.spot.yaw + c.yaw;
            const glm::vec2 f(std::sin(yaw), -std::cos(yaw)), r(std::cos(yaw), std::sin(yaw));
            glm::vec2 m(c.ax, c.ay);
            if (glm::length(m) > 1.0f) m = glm::normalize(m);
            const float pace = c.aim ? 1.8f : c.sprint ? 6.8f : 4.0f;
            p += (f * m.y + r * m.x) * pace * 0.02f;
            CHECK(std::abs(p.x) < lab::kHalf - lab::kRailW - 0.3f);
            CHECK(std::abs(p.y) < lab::kHalf - lab::kRailW - 0.3f);
        }
    }
}
