// Mini games (src/game/minigame.h): the level's file, the machine every game goes through; and the first game, the
// dirt track's race (src/game/race.h, src/game/race_cars.h): laps by ordered gates, places, and FOUR AI DRIVERS in
// cage cars racing three laps of the home track without passing through each other. Tags [minigame], [minigame][race].
#include "game/minigame.h"
#include "game/race.h"
#include "game/race_cars.h"
#include "engine/car_damage.h"
#include "engine/race_track.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <fstream>
#include <sstream>

using namespace vibe;
using namespace vibe::game;
using Catch::Matchers::WithinAbs;

namespace {
const race_track::Track& home_track() {
    static race_track::Track T;
    static bool done = false;
    if (!done) {
        std::string err;
        const bool ok = race_track::load(VIBE_SOURCE_DIR "/assets/world/home.track", T, &err);
        INFO(err);
        REQUIRE(ok);
        done = true;
    }
    return T;
}
minigame::Def race_def() { minigame::Def d; d.id = "race"; d.kind = "race"; d.name = "Race"; return d; }
}  // namespace

TEST_CASE("minigame: the level's file reads; a line not understood is refused with its number", "[minigame]") {
    std::ifstream f(VIBE_SOURCE_DIR "/assets/world/home.minigames");
    REQUIRE(f.good());
    std::stringstream ss; ss << f.rdbuf();
    std::vector<minigame::Def> defs; std::string err;
    INFO(err);
    REQUIRE(minigame::parse(ss.str(), defs, &err));
    REQUIRE(!defs.empty());
    const minigame::Def& d = defs[0];
    CHECK(d.kind == "race");
    CHECK(d.laps == 3);
    CHECK(d.countdown == 5.0f);
    CHECK(d.radius >= 2.0f);
    CHECK(d.prize[0] > d.prize[1]);
    CHECK(d.prize[1] > d.prize[2]);
    glm::vec2 at;
    CHECK(minigame::resolve(d, [](const std::string& id, glm::vec2& o) { o = glm::vec2(1339.6f, 2301.5f); return id == "track_grid"; }, at));
    CHECK_FALSE(minigame::resolve(d, [](const std::string&, glm::vec2&) { return false; }, at) != d.place.empty());

    CHECK_FALSE(minigame::parse("minigame a \"A\" kind race at 1 2\nminigame b \"B\" kind race at 1 2 lapz 3\n", defs, &err));
    CHECK(err.find("line 2") != std::string::npos);
    CHECK_FALSE(minigame::parse("minigame a \"A\" at 1 2\n", defs, &err));                    // no kind
    CHECK_FALSE(minigame::parse("minigame a \"A\" kind race\n", defs, &err));                 // nowhere
    CHECK_FALSE(minigame::parse("minigame a \"A\" kind race at 1 2\nminigame a \"B\" kind race at 3 4\n", defs, &err));
    REQUIRE(minigame::parse("# nothing\nminigame a \"A\" kind race at 1 2 radius 4 laps 5 countdown 3 prize 100 50 note \"x\"\n", defs, &err));
    CHECK(defs[0].laps == 5);
    CHECK(defs[0].prize[1] == 50);
    CHECK(defs[0].prize[2] == 0);
    CHECK(minigame::prize_for(defs[0], 0) == 100);
    CHECK(minigame::prize_for(defs[0], 3) == 0);
    CHECK(minigame::prize_for(defs[0], 0, false) == 0);
    CHECK(minigame::cash_text(0) == "$0");
    CHECK(minigame::cash_text(1250) == "$1,250");
    CHECK(minigame::cash_text(1000000) == "$1,000,000");
}

TEST_CASE("minigame: circle - join - five lights - run - result paid once - reset - circle again", "[minigame]") {
    minigame::Machine m;
    const minigame::Def def = race_def();
    const minigame::Config cfg;
    const float dt = 1.0f / 60.0f;
    minigame::In in;
    in.ready = true;
    CHECK(m.step(in, def, cfg, dt).entered == false);
    CHECK(m.phase == minigame::Phase::Idle);
    in.in_circle = true;
    CHECK(m.step(in, def, cfg, dt).entered);
    CHECK(m.phase == minigame::Phase::Armed);
    // out of the circle to a car: still about -> armed holds
    in.in_circle = false; in.nearby = true;
    for (int i = 0; i < 600; ++i) m.step(in, def, cfg, dt);
    CHECK(m.phase == minigame::Phase::Armed);
    in.joined = true;
    std::vector<int> beeps;
    int go = 0, frames = 0;
    for (; frames < 1000 && m.phase != minigame::Phase::Running; ++frames) {
        const minigame::Out o = m.step(in, def, cfg, dt);
        if (o.beep) beeps.push_back(o.beep);
        go += o.go ? 1 : 0;
    }
    CHECK(beeps == std::vector<int>{ 5, 4, 3, 2, 1 });
    CHECK(go == 1);
    CHECK_THAT(float(frames) * dt, WithinAbs(5.0f, 0.06f));
    // the game runs until it has its result; the reward is paid in that step and never again
    for (int i = 0; i < 300; ++i) CHECK(m.step(in, def, cfg, dt).pay == 0);
    in.done = true; in.place = 0;
    minigame::Out o = m.step(in, def, cfg, dt);
    CHECK(o.pay == def.prize[0]);
    CHECK(m.phase == minigame::Phase::Finished);
    int paid_again = 0;
    for (int i = 0; i < 60; ++i) paid_again += m.step(in, def, cfg, dt).pay;
    CHECK(paid_again == 0);
    // the results stay a few seconds even when dismissed at once, then the crew resets
    in.dismissed = true;
    CHECK(m.phase == minigame::Phase::Finished);
    for (int i = 0; i < 400 && m.phase == minigame::Phase::Finished; ++i) m.step(in, def, cfg, dt);
    CHECK(m.phase == minigame::Phase::Resetting);
    in = minigame::In{}; in.ready = false; in.in_circle = true;
    for (int i = 0; i < 600; ++i) m.step(in, def, cfg, dt);
    CHECK(m.phase == minigame::Phase::Resetting);                // (the crew is not done)
    in.reset_done = true; in.ready = true;
    m.step(in, def, cfg, dt);
    CHECK(m.phase == minigame::Phase::Idle);
    // still standing in the circle: it arms again only after stepping out and in
    for (int i = 0; i < 60; ++i) m.step(in, def, cfg, dt);
    CHECK(m.phase == minigame::Phase::Idle);
    in.in_circle = false; m.step(in, def, cfg, dt);
    in.in_circle = true; m.step(in, def, cfg, dt);
    CHECK(m.phase == minigame::Phase::Armed);
    CHECK(m.games == 1);
}

TEST_CASE("minigame: walking away disarms; giving up aborts without a reward; the grid not ready keeps the circle shut", "[minigame]") {
    const minigame::Def def = race_def();
    const minigame::Config cfg;
    const float dt = 1.0f / 60.0f;
    {
        minigame::Machine m; minigame::In in; in.in_circle = true;
        m.step(in, def, cfg, dt);
        in.in_circle = false; in.nearby = false;
        m.step(in, def, cfg, dt);
        CHECK(m.phase == minigame::Phase::Idle);
    }
    {
        minigame::Machine m; minigame::In in; in.in_circle = true; in.ready = false;
        for (int i = 0; i < 10; ++i) m.step(in, def, cfg, dt);
        CHECK(m.phase == minigame::Phase::Idle);
    }
    for (int when : { 0, 1 }) {
        minigame::Machine m; minigame::In in; in.in_circle = true;
        m.step(in, def, cfg, dt);
        in.joined = true; in.nearby = true;
        for (int i = 0; i < (when ? 400 : 30); ++i) m.step(in, def, cfg, dt);
        CHECK(m.phase == (when ? minigame::Phase::Running : minigame::Phase::Countdown));
        in.left = true;
        const minigame::Out o = m.step(in, def, cfg, dt);
        CHECK(o.aborted);
        CHECK(o.pay == 0);
        CHECK(m.phase == minigame::Phase::Resetting);
        CHECK(m.games == 0);
    }
}

TEST_CASE("minigame: leaving the area warns for `grace` seconds, coming back clears it, staying out fails the game", "[minigame]") {
    std::vector<minigame::Def> defs; std::string err;
    REQUIRE(minigame::parse("minigame a \"A\" kind race at 1 2 leave 80 grace 4\n", defs, &err));
    CHECK(defs[0].leave == 80.0f);
    CHECK(defs[0].grace == 4.0f);
    CHECK_FALSE(minigame::parse("minigame a \"A\" kind race at 1 2 leave 1\n", defs, &err));
    CHECK_FALSE(minigame::parse("minigame a \"A\" kind race at 1 2 grace 0\n", defs, &err));
    minigame::Def def = race_def(); def.grace = 10.0f;
    const minigame::Config cfg;
    const float dt = 0.1f;
    for (bool in_count : { true, false }) {
        minigame::Machine m; minigame::In in; in.in_circle = true;
        m.step(in, def, cfg, dt);
        in.joined = true; in.nearby = true;
        m.step(in, def, cfg, dt);
        REQUIRE(m.phase == minigame::Phase::Countdown);
        if (!in_count) for (int i = 0; i < 60 && m.phase != minigame::Phase::Running; ++i) m.step(in, def, cfg, dt);
        const minigame::Phase ph = m.phase;
        // out for 6 s: the warning counts 10 .. 4; back in: gone, and the next time it starts from 10 again
        in.outside = true;
        minigame::Out o;
        for (int i = 0; i < 60; ++i) o = m.step(in, def, cfg, dt);
        CHECK(m.phase == (in_count ? minigame::Phase::Running : ph));      // (the count ran on meanwhile)
        CHECK_THAT(o.warn, WithinAbs(4.0f, 0.15f));
        CHECK_FALSE(o.aborted);
        in.outside = false;
        o = m.step(in, def, cfg, dt);
        CHECK(o.warn < 0.0f);
        in.outside = true;
        o = m.step(in, def, cfg, dt);
        CHECK_THAT(o.warn, WithinAbs(9.9f, 0.05f));
        // out for the whole grace: failed, nothing paid, the crew resets
        int steps = 1;
        for (; steps < 200 && !o.failed; ++steps) o = m.step(in, def, cfg, dt);
        CHECK(o.failed);
        CHECK(o.aborted);
        CHECK(o.pay == 0);
        CHECK_THAT(float(steps) * dt, WithinAbs(10.0f, 0.15f));
        CHECK(m.failed);
        CHECK(m.phase == minigame::Phase::Resetting);
        CHECK(m.games == 0);
        // the next game starts unfailed
        in = minigame::In{}; in.reset_done = true;
        for (int i = 0; i < 30; ++i) m.step(in, def, cfg, dt);
        in.in_circle = true; m.step(in, def, cfg, dt);
        in.joined = true; m.step(in, def, cfg, dt);
        CHECK(m.phase == minigame::Phase::Countdown);
        CHECK_FALSE(m.failed);
    }
}

// ---------------------------------------------------------------------------------------------------------------
TEST_CASE("race: laps count by gates in order; a short cut is a missed gate; backwards is the wrong way", "[minigame][race]") {
    race::Course c; c.length = 1200.0f; c.start_s = 100.0f; c.gates = 8;
    const float dt = 0.1f;
    auto run = [&](race::Progress& p, float from, float to, float v = 30.0f, float d = 0.0f) {
        int laps = 0;
        for (float s = from; v > 0.0f ? s <= to : s >= to; s += v * dt) laps += race::advance(p, c, s, d, true, dt, 3) ? 1 : 0;
        return laps;
    };
    {   // from the grid, three laps
        race::Progress p;
        CHECK(run(p, 80.0f, 110.0f) == 0);
        CHECK(p.started);
        CHECK(p.lap == 0);
        CHECK(run(p, 110.0f, 100.0f + 3.0f * 1200.0f + 20.0f) == 3);
        CHECK(p.finished);
        CHECK(p.lap_times.size() == 3);
        CHECK_THAT(p.best_lap, WithinAbs(40.0f, 0.5f));
        CHECK_FALSE(p.missed);
        CHECK_FALSE(p.wrong_way);
    }
    {   // a short cut: from 300 m past the line straight to 900 m past it - the gates between are missed, the lap does not count
        race::Progress p;
        run(p, 80.0f, 400.0f);
        CHECK(p.next_gate == 1);
        race::advance(p, c, 1000.0f, 0.0f, true, dt, 3);         // (the nearest point jumped)
        CHECK(run(p, 1000.0f, 1280.0f) == 0);
        CHECK(p.missed);
        const float held = p.score(c);
        CHECK(held <= c.gate_at(1) + 0.01f);                     // (and it gains no place by it)
        // over the line: that lap does not count; the next one, through every gate, does
        CHECK(run(p, 1280.0f, 1330.0f) == 0);
        CHECK(p.lap == 0);
        CHECK(run(p, 1330.0f, 1300.0f + 1200.0f + 20.0f) == 1);
        CHECK(p.lap == 1);
        CHECK_FALSE(p.missed);
    }
    {   // off the track beside a gate: it does not count there
        race::Progress p;
        run(p, 80.0f, 240.0f);
        run(p, 240.0f, 400.0f, 30.0f, 40.0f);
        CHECK(p.next_gate == 0);
    }
    {   // backwards
        race::Progress p;
        run(p, 80.0f, 400.0f);
        run(p, 400.0f, 360.0f, -10.0f);
        CHECK(p.wrong_way);
        run(p, 360.0f, 380.0f);
        CHECK_FALSE(p.wrong_way);
    }
    {   // places: laps and gates, then metres; who finished first is first
        std::array<race::Progress, race::kCars> p;
        run(p[0], 80.0f, 700.0f); run(p[1], 80.0f, 900.0f); run(p[2], 80.0f, 100.0f + 1200.0f + 50.0f); run(p[3], 80.0f, 95.0f);
        auto o = race::places(p, c);
        CHECK(o[0] == 2); CHECK(o[1] == 1); CHECK(o[2] == 0); CHECK(o[3] == 3);
        CHECK(race::place_of(o, 0) == 2);
        p[0].finished = true; p[0].finish_t = 200.0f; p[3].finished = true; p[3].finish_t = 190.0f;
        o = race::places(p, c);
        CHECK(o[0] == 3); CHECK(o[1] == 0);
    }
    CHECK(race::time_text(64.37f) == "1:04.37");
    CHECK(race::rubber_band(0.0f) == 1.0f);
    CHECK(race::rubber_band(300.0f) < 0.95f);
    CHECK(race::rubber_band(-300.0f) > 1.04f);
}

namespace {
cage_car::Params bench_car() {
    std::vector<glm::vec3> pts;
    for (int i = 0; i <= 10; ++i) for (int j = 0; j <= 6; ++j) for (int k = 0; k <= 22; ++k)
        if (i == 0 || i == 10 || j == 0 || j == 6 || k == 0 || k == 22)
            pts.push_back({ -0.9f + 0.18f * float(i), 0.2f + 0.2333f * float(j), -2.2f + 0.2f * float(k) });
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), { -0.9f, 0.2f, -2.2f }, { 0.9f, 1.6f, 2.2f });
    cage_car::Params p;
    p.nodes = cage.rest;
    for (const auto& b : cage.beams) p.beams.push_back({ b.a, b.b });
    p.chassis_k = 3.0e7f;
    auto& d = p.d;
    d.mass = 1400.0f; d.gravity = 14.2f; d.com_height = 0.55f; d.front_weight = 0.52f;
    d.wheel_pos[0] = { -0.8f, 0.35f, -1.4f }; d.wheel_pos[1] = { 0.8f, 0.35f, -1.4f };
    d.wheel_pos[2] = { -0.8f, 0.35f, 1.4f };  d.wheel_pos[3] = { 0.8f, 0.35f, 1.4f };
    d.wheel_radius = 0.35f; d.suspension_rest = 0.30f; d.suspension_travel_up = 0.16f; d.suspension_travel_down = 0.12f;
    d.suspension_hz = 1.8f; d.suspension_damping = 0.6f; d.antiroll = 6000.0f;
    d.engine_torque = 400.0f; d.engine_max_rpm = 6500.0f; d.final_drive = 3.9f;
    d.bump_stop = 1.0f;
    return p;
}
}  // namespace

// THE RACE ON THE BENCH: four of the tests' cage cars from the grid, three laps, each with its driver; every car is a
// moving box to the others. They all finish, nobody is ever inside another, the quickest driver's laps are near the
// lap bench's 64 s.
TEST_CASE("race: four AI drivers race three laps of the home track and never pass through each other", "[minigame][race]") {
    const race_track::Track& T = home_track();
    race::HeightGrid G;
    G.fill(glm::vec2(T.box.x - 30.0f, T.box.y - 30.0f), glm::vec2(T.box.z + 30.0f, T.box.w + 30.0f), 1.0f, [&](float x, float z) {
        race_track::Near nr;
        if (!race_track::nearest(T, x, z, 60.0f, nr)) return -100.0f;
        return nr.h + race_track::delta_at(T, nr.s, nr.d);
    });
    const race::Course C = race::course_of(T);
    const auto slots = race_track::grid_slots(T);
    REQUIRE(slots.size() >= size_t(race::kCars));
    std::array<cage_car::Car, race::kCars> car;
    std::array<race::Driver, race::kCars> drv;
    std::array<race::Progress, race::kCars> prog;
    const float grip[4] = { 0.86f, 0.86f, 0.86f, 0.86f }, drag[4] = { 0.012f, 0.012f, 0.012f, 0.012f };
    const cage_car::Params P = bench_car();
    for (int i = 0; i < race::kCars; ++i) {
        glm::vec3 p = slots[size_t(i)].p;
        p.y = G.at(p.x, p.z) + 0.25f;
        car[size_t(i)].init(P, glm::rotate(glm::translate(glm::mat4(1.0f), p), -slots[size_t(i)].yaw, glm::vec3(0, 1, 0)));
        car[size_t(i)].set_surface(grip, drag);
    }
    const float dt = 1.0f / 120.0f;
    const glm::vec3 lo(-0.9f, 0.2f, -2.2f), hi(0.9f, 1.6f, 2.2f);
    float worst_gap = 1e9f, t = 0.0f;
    int resets = 0, touches = 0;
    const int laps = 3;
    for (int step = 0; step < int(420.0f / dt); ++step) {
        bool all = true;
        for (const auto& p : prog) all = all && p.finished;
        if (all) break;
        std::array<race::Solid, race::kCars> solid;
        std::array<race::Other, race::kCars> where;
        for (int i = 0; i < race::kCars; ++i) {
            solid[size_t(i)].body = car[size_t(i)].pose(); solid[size_t(i)].lo = lo; solid[size_t(i)].hi = hi;
            solid[size_t(i)].vel = car[size_t(i)].velocity(); solid[size_t(i)].key = uint32_t(i);
            race_track::Near nr; const glm::vec3 c = car[size_t(i)].com();
            if (race_track::nearest(T, c.x, c.z, 80.0f, nr)) where[size_t(i)] = { nr.s, nr.d, glm::length(glm::vec2(solid[size_t(i)].vel.x, solid[size_t(i)].vel.z)) };
        }
        for (int i = 0; i < race::kCars; ++i) for (int j = i + 1; j < race::kCars; ++j) {
            const float g = race::plan_gap(solid[size_t(i)].body, lo, hi, solid[size_t(j)].body, lo, hi);
            worst_gap = std::min(worst_gap, g);
            if (g < 0.02f) ++touches;
        }
        for (int i = 0; i < race::kCars; ++i) {
            cage_car::Car& K = car[size_t(i)];
            race::DriverIn in;
            const glm::mat3 R = K.rotation();
            in.pos = K.com(); in.fwd = -R[2]; in.right = R[0]; in.vel = K.velocity(); in.up_y = R[1].y;
            in.wheels_down = 0; for (int w = 0; w < 4; ++w) in.wheels_down += K.wheel(w).contact ? 1 : 0;
            std::vector<race::Other> others;
            std::vector<race::Solid> walls;
            for (int j = 0; j < race::kCars; ++j) if (j != i) { others.push_back(where[size_t(j)]); walls.push_back(solid[size_t(j)]); }
            const race::DriverTune& tune = race::driver_tune(i);
            race::DriverOut o = race::drive(drv[size_t(i)], T, tune, in, others, 0.86f * 14.2f, 1.0f, dt);
            if (prog[size_t(i)].finished) { o = race::DriverOut{}; o.brake = 1.0f; }
            if (drv[size_t(i)].wants_reset) {
                glm::vec2 dir; glm::vec3 p = race_track::at(T, race::put_back_s(drv[size_t(i)], T), &dir);
                p.y = G.at(p.x, p.z) + 0.25f;
                K.teleport(glm::rotate(glm::translate(glm::mat4(1.0f), p), -std::atan2(dir.x, -dir.y), glm::vec3(0, 1, 0)));
                drv[size_t(i)].put_back(2.0f);
                ++prog[size_t(i)].resets; ++resets;
                continue;
            }
            const float fwd = o.throttle, brk = o.brake;
            K.input(fwd, o.steer, brk, o.hand, std::max(fwd, 0.0f));
            race::CarWorld W; W.G = &G; W.solids = walls.data(); W.n_solids = walls.size(); W.dt = dt;
            K.step(dt, W);
            REQUIRE(K.finite());
            race_track::Near nr; const glm::vec3 c = K.com();
            const bool on = race_track::nearest(T, c.x, c.z, 80.0f, nr);
            race::advance(prog[size_t(i)], C, nr.s, nr.d, on, dt, laps);
        }
        t += dt;
    }
    const auto order = race::places(prog, C);
    for (int k = 0; k < race::kCars; ++k) {
        const race::Progress& p = prog[size_t(order[size_t(k)])];
        std::printf("[race bench] %s %-6s %s  laps %d  best %s  (%s %s %s)  put back %d x\n", race::place_name(k), race::driver_tune(order[size_t(k)]).name,
                    race::time_text(p.finish_t).c_str(), p.lap, race::time_text(p.best_lap).c_str(),
                    race::time_text(p.lap_times.size() > 0 ? p.lap_times[0] : 0.0f).c_str(), race::time_text(p.lap_times.size() > 1 ? p.lap_times[1] : 0.0f).c_str(),
                    race::time_text(p.lap_times.size() > 2 ? p.lap_times[2] : 0.0f).c_str(), p.resets);
    }
    std::printf("[race bench] %d gates a lap of %.0f m; the closest two cars came: %.2f m (under 0: overlapping), steps touching %d; put back %d times in all; %.0f s\n",
                C.gates, double(C.length), double(worst_gap), touches, resets, double(t));
    for (const auto& p : prog) { CHECK(p.finished); CHECK(p.lap == laps); }
    CHECK(worst_gap > -0.35f);                   // (a blow may press two cages a hand's breadth into each other for a step; never through)
    CHECK(resets <= 4);
    const race::Progress& win = prog[size_t(order[0])];
    CHECK(win.best_lap > 58.0f);
    CHECK(win.best_lap < 85.0f);
    CHECK(prog[size_t(order[3])].finish_t - win.finish_t < 60.0f);      // (a field, not a procession)
}

TEST_CASE("minigame: the circle's label shows close up only, fading in", "[minigame]") {
    using namespace vibe::game::minigame;
    CHECK(label_alpha(0.0f) == 1.0f);
    CHECK(label_alpha(kLabelNear) == 1.0f);
    CHECK(label_alpha(kLabelFar) == 0.0f);
    CHECK(label_alpha(600.0f) == 0.0f);
    const float mid = label_alpha(0.5f * (kLabelNear + kLabelFar));
    CHECK(mid > 0.3f); CHECK(mid < 0.7f);
    for (float d = 0.0f; d < 80.0f; d += 1.0f) CHECK(label_alpha(d + 1.0f) <= label_alpha(d));
}
