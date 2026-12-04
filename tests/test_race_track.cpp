// The dirt race track (src/engine/race_track.h, assets/world/home.track): the file reads, the lap is what the owner
// asked for (length, fall, hairpins, an off-camber corner, jumps), its delta is shaped as described, the grid stands
// on the track - and THE BENCH: a cage car driven round the centre line, its jumps measured (take-off speed, flight,
// the slope it lands on). `[track]`; the bench prints its numbers (`[track][bench]`).
#include "engine/race_track.h"
#include "engine/cage_car.h"
#include "engine/car_damage.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace vibe;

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
}  // namespace

TEST_CASE("the home track reads and is the lap that was asked for", "[track]") {
    const race_track::Track& T = home_track();
    CHECK(T.length > 1200.0f);
    CHECK(T.length < 2000.0f);
    float lo = 1e9f, hi = -1e9f;
    for (const glm::vec3& p : T.line) { lo = std::min(lo, p.y); hi = std::max(hi, p.y); }
    CHECK(hi - lo >= 15.0f);
    CHECK(hi - lo <= 30.5f);
    // a tight hairpin, fast sweepers, both ways
    const std::vector<race_track::Corner> cs = race_track::corners(T, 80.0f);
    float tight = 1e9f; int left = 0, right = 0, fast = 0;
    for (const auto& c : cs) { tight = std::min(tight, c.r); (c.dir > 0 ? right : left)++; if (c.r > 40.0f) ++fast; }
    CHECK(tight < 25.0f);
    CHECK(tight > 10.0f);           // (a car turns it without a three-point turn)
    CHECK(left > 0); CHECK(right > 0);
    CHECK(fast >= 1);
    // an off-camber corner, banked hairpins, 2 - 3 jumps
    int off = 0, banked = 0;
    for (const auto& f : T.feats) if (f.kind == race_track::Feature::Bank) (f.a < 0.0f ? off : banked)++;
    CHECK(off >= 1); CHECK(banked >= 2);
    const auto L = race_track::lips(T);
    CHECK(L.size() >= 2); CHECK(L.size() <= 3);
    // no grade steeper than 16 % on the line
    float steep = 0.0f;
    for (size_t i = 1; i < T.line.size(); ++i) steep = std::max(steep, std::abs(T.line[i].y - T.line[i - 1].y) / std::max(T.s[i] - T.s[i - 1], 0.1f));
    CHECK(steep < 0.16f);
}

TEST_CASE("the track's parts keep apart: two shelves never run into each other", "[track]") {
    const race_track::Track& T = home_track();
    // (the road system's shelf is met by the land 30 x 0.92 = 27.6 m out: two parts of the loop closer than twice that
    //  would share a slope - fine on the same level, a step between two levels)
    float worst = 1e9f;
    for (size_t i = 0; i + 1 < T.line.size(); i += 2)
        for (size_t j = i; j + 1 < T.line.size(); j += 2) {
            float ds = std::abs(T.s[i] - T.s[j]); ds = std::min(ds, T.length - ds);
            if (ds < 150.0f) continue;
            const float d = glm::distance(glm::vec2(T.line[i].x, T.line[i].z), glm::vec2(T.line[j].x, T.line[j].z));
            const float dh = std::abs(T.line[i].y - T.line[j].y);
            worst = std::min(worst, d - 2.0f * dh);       // (a step of dh needs room for its slope)
        }
    CHECK(worst > 45.0f);
}

TEST_CASE("the delta: banked outside, off-camber inside, kickers, mounds, nothing away from the track", "[track]") {
    const race_track::Track& T = home_track();
    CHECK(race_track::delta(T, T.box.x - 10.0f, T.box.y - 10.0f) == 0.0f);
    const float hw = race_track::half_width(T);
    for (const auto& f : T.feats) {
        const float mid = 0.5f * (T.knot[size_t(f.i0)] + T.knot[size_t(f.i1)]);
        if (f.kind == race_track::Feature::Bank) {
            const float out = race_track::delta_at(T, mid, float(f.side) * hw), in = race_track::delta_at(T, mid, -float(f.side) * hw);
            const float rise = 2.0f * hw * std::tan(std::abs(f.a) * 3.14159265f / 180.0f);
            if (f.a > 0.0f) CHECK(out > in + 0.9f * rise); else CHECK(in > out + 0.9f * rise);
            CHECK(std::abs(race_track::delta_at(T, mid, float(f.side) * (hw + 30.0f))) < 0.01f);      // (back to the shelf)
        }
        if (f.kind == race_track::Feature::Mound) CHECK(race_track::delta_at(T, mid, float(f.side) * f.b) > f.a * 0.8f);
    }
    for (const auto& l : race_track::lips(T)) {
        CHECK(race_track::delta_at(T, l.s, 0.0f) > l.height * 0.95f);
        CHECK(race_track::delta_at(T, l.s - 40.0f, 0.0f) < 0.01f + 2.0f);        // (no ramp 40 m before a lip but a bank's tilt)
    }
}

TEST_CASE("the grid: slots on the start straight's firm dirt, behind the line, facing along it", "[track]") {
    const race_track::Track& T = home_track();
    const auto slots = race_track::grid_slots(T);
    REQUIRE(int(slots.size()) == T.grid_n);
    REQUIRE(slots.size() >= 6);
    const float s0 = race_track::start_s(T), hw = race_track::half_width(T);
    for (size_t i = 0; i < slots.size(); ++i) {
        if (i == 0) { glm::vec2 d; const glm::vec3 c = race_track::at(T, s0, &d); std::printf("[track grid] the start line at (%.1f, %.2f, %.1f)\n", double(c.x), double(c.y), double(c.z)); }
        std::printf("[track grid] slot %zu at (%.1f, %.2f, %.1f), yaw %.3f rad\n", i, double(slots[i].p.x), double(slots[i].p.y), double(slots[i].p.z), double(slots[i].yaw));
        race_track::Near nr;
        REQUIRE(race_track::nearest(T, slots[i].p.x, slots[i].p.z, 20.0f, nr));
        CHECK(std::abs(nr.d) < hw - 1.0f);
        float behind = s0 - nr.s; if (behind < 0.0f) behind += T.length;
        CHECK(behind > 4.0f); CHECK(behind < 60.0f);
        const glm::vec2 fwd(std::sin(slots[i].yaw), -std::cos(slots[i].yaw));
        CHECK(glm::dot(fwd, nr.dir) > 0.98f);
        for (size_t j = 0; j < i; ++j) CHECK(glm::distance(slots[i].p, slots[j].p) > 4.0f);
    }
}

TEST_CASE("the file: a line not understood is refused, with its number", "[track]") {
    race_track::Track t; std::string err;
    CHECK_FALSE(race_track::parse("track x\np 0 0 0\np 100 0 0\np 100 100 0\np 0 100 0\nbanked 0 1 5\n", t, &err));
    CHECK(err.find("line 6") != std::string::npos);
    CHECK_FALSE(race_track::parse("track x\np 0 0 0\nbank 0 7 5\n", t, &err));       // (a point not given)
    CHECK(race_track::parse("track x\np 0 0 0\np 100 0 0\np 100 100 0\np 0 100 0\n", t, &err));
    CHECK(t.length > 300.0f);
}

// ---------------------------------------------------------------------------------------------------------------
// THE BENCH: a cage car (the tests' generic 1400 kg car, the game's 1.45 g) on the track's surface - the line's
// height and the delta, the shelf as far as it goes - with the dirt's grip (jeep.cpp: kind 4, 0.86, drag 0.012),
// driven by a simple driver along the centre line: as fast as the bends ahead allow, flat out at the jumps.
namespace {
struct TrackWorld : cage_car::World {
    const race_track::Track& T;
    explicit TrackWorld(const race_track::Track& t) : T(t) {}
    float ground(float x, float z) const {
        race_track::Near nr;
        if (!race_track::nearest(T, x, z, 60.0f, nr)) return -100.0f;
        return nr.h + race_track::delta_at(T, nr.s, nr.d);
    }
    glm::vec3 normal(float x, float z) const {
        const float e = 0.25f;
        return glm::normalize(glm::vec3(ground(x - e, z) - ground(x + e, z), 2.0f * e, ground(x, z - e) - ground(x, z + e)));
    }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.nodes_world()) {
            const float g = ground(x.x, x.z);
            if (x.y < g + 0.03f) { cage_car::Contact c; c.p = x; c.q = glm::vec3(x.x, g, x.z); c.n = normal(x.x, x.z); c.friction = 0.6f; c.depth = g - x.y; out.push_back(c); }
        }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) override {
        float prev = 0.0f;
        if (from.y < ground(from.x, from.z)) return false;
        for (float u = 0.05f; u <= len + 1e-4f; u += 0.05f) {
            const glm::vec3 p = from + dir * u;
            if (p.y <= ground(p.x, p.z)) {
                float a = prev, b = u;
                for (int k = 0; k < 12; ++k) { const float m = 0.5f * (a + b); const glm::vec3 q = from + dir * m; (q.y <= ground(q.x, q.z) ? b : a) = m; }
                t = b; const glm::vec3 q = from + dir * t; n = normal(q.x, q.z);
                return true;
            }
            prev = u;
        }
        return false;
    }
};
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
struct Flight { float s0 = 0, v = 0, len = 0, land_slope = 0, t = 0, lip_angle = 0; glm::vec2 from{0.0f}; };
}  // namespace

TEST_CASE("the bench: a car round the lap - its jumps' take-off speeds, flights and landings", "[track][bench]") {
    const race_track::Track& T = home_track();
    TrackWorld W(T);
    cage_car::Car car;
    const float s_begin = race_track::start_s(T) - 10.0f;
    glm::vec2 dir;
    glm::vec3 p0 = race_track::at(T, s_begin, &dir);
    const float yaw = std::atan2(dir.x, -dir.y);
    p0.y = W.ground(p0.x, p0.z) + 0.25f;
    car.init(bench_car(), glm::rotate(glm::translate(glm::mat4(1.0f), p0), -yaw, glm::vec3(0, 1, 0)));
    const float grip[4] = { 0.86f, 0.86f, 0.86f, 0.86f }, drag[4] = { 0.012f, 0.012f, 0.012f, 0.012f };
    car.set_surface(grip, drag);
    const float hw = race_track::half_width(T);
    const float a_lat = 0.86f * 14.2f * 0.62f, a_brake = 0.86f * 14.2f * 0.45f;
    const auto lip = race_track::lips(T);
    auto corner_v = [&](float s) {
        const float k = std::abs(T.curv[std::min(T.curv.size() - 1, size_t(std::fmod(s + 4.0f * T.length, T.length) / race_track::kStep))]);
        return std::sqrt(a_lat / std::max(k, 1e-4f));
    };
    const float dt = 1.0f / 120.0f;
    float gone = 0.0f, last_s = -1.0f, worst_d = 0.0f, worst_s = 0.0f, top_v = 0.0f, lap_t = 0.0f;
    bool air = false; int ground_steps = 0;
    Flight cur; std::vector<Flight> flights;
    std::vector<glm::vec2> speeds;      // (every 5 s: where, how fast)
    for (int step = 0; step < int(240.0f / dt) && gone < T.length + 20.0f; ++step) {
        const glm::vec3 c = car.com();
        race_track::Near nr;
        if (!race_track::nearest(T, c.x, c.z, 60.0f, nr)) break;
        if (last_s >= 0.0f) { float ds = nr.s - last_s; if (ds < -0.5f * T.length) ds += T.length; if (ds > 0.5f * T.length) ds -= T.length; gone += ds; }
        last_s = nr.s;
        if (std::abs(nr.d) > worst_d) { worst_d = std::abs(nr.d); worst_s = nr.s; }
        const glm::vec3 v = car.velocity();
        const float speed = glm::length(glm::vec2(v.x, v.z));
        top_v = std::max(top_v, speed);
        // the driver: a point ahead on the line; the speed the bends ahead allow (flat out over a jump's run)
        const float look = std::max(7.0f, 0.55f * speed);
        glm::vec2 ad; const glm::vec3 tgt = race_track::at(T, nr.s + look, &ad);
        const glm::mat3 R = car.rotation();
        const glm::vec3 fw = -R[2], rt = R[0];
        const glm::vec2 to = glm::normalize(glm::vec2(tgt.x - c.x, tgt.z - c.z));
        const float err = std::atan2(glm::dot(to, glm::vec2(rt.x, rt.z)), glm::dot(to, glm::vec2(fw.x, fw.z)));
        float vt = 1e9f;
        for (float a = 0.0f; a < 90.0f; a += 2.0f) vt = std::min(vt, std::sqrt(corner_v(nr.s + a) * corner_v(nr.s + a) + 2.0f * a_brake * a));
        bool run_up = false;
        for (const auto& l : lip) { float x = l.s - nr.s; if (x < 0.0f) x += T.length; if (x < 45.0f) run_up = true; }
        const float fwd = (speed < vt || run_up) ? 1.0f : 0.0f, brk = (!run_up && speed > vt + 1.5f) ? 0.7f : 0.0f;
        car.input(fwd, std::clamp(err * 2.2f, -1.0f, 1.0f), brk, 0.0f, fwd);
        car.step(dt, W);
        lap_t += dt;
        if (step % 600 == 0) speeds.push_back(glm::vec2(nr.s, speed));
        REQUIRE(car.finite());
        int touching = 0; for (int w = 0; w < 4; ++w) touching += car.wheel(w).contact ? 1 : 0;
        if (!air && touching == 0 && ground_steps > 20) {
            air = true; cur = Flight{}; cur.s0 = nr.s; cur.v = speed; cur.lip_angle = std::atan2(v.y, speed) * 57.2958f;
            cur.from = glm::vec2(c.x, c.z);
        }
        if (air) {
            cur.t += dt;
            if (touching > 0) {
                air = false;
                cur.len = glm::distance(cur.from, glm::vec2(c.x, c.z));
                const glm::vec2 hd = glm::normalize(glm::vec2(v.x, v.z));
                cur.land_slope = std::atan2(W.ground(c.x + hd.x * 2.0f, c.z + hd.y * 2.0f) - W.ground(c.x - hd.x * 2.0f, c.z - hd.y * 2.0f), 4.0f) * 57.2958f;
                if (cur.len > 3.0f) flights.push_back(cur);
                ground_steps = 0;
            }
        } else ground_steps = touching > 0 ? ground_steps + 1 : ground_steps;
    }
    std::printf("[track bench] lap %.0f m: driven %.0f m in %.1f s, widest off the centre line %.1f m at s %.0f (firm dirt to %.1f), top speed %.1f m/s\n",
                double(T.length), double(gone), double(lap_t), double(worst_d), double(worst_s), double(hw), double(top_v));
    for (const auto& c : race_track::corners(T, 80.0f))
        std::printf("[track bench] corner s %.0f..%.0f: %s, tightest radius %.0f m at s %.0f\n", double(c.s0), double(c.s1), c.dir > 0 ? "right" : "left", double(c.r), double(c.s));
    for (const auto& c : speeds) std::printf("[track bench] speed at s %4.0f: %.1f m/s\n", double(c.x), double(c.y));
    for (const auto& l : lip) std::printf("[track bench] lip at s %.0f (%s, %.1f m)\n", double(l.s), l.kind == race_track::Feature::Table ? "tabletop" : "kicker", double(l.height));
    for (const Flight& f : flights)
        std::printf("[track bench] flight from s %.0f: take-off %.1f m/s (%.0f km/h) climbing %.1f deg, %.1f m in %.2f s, landed on a slope of %.1f deg\n",
                    double(f.s0), double(f.v), double(f.v * 3.6f), double(f.lip_angle), double(f.len), double(f.t), double(f.land_slope));
    CHECK(gone > T.length);                      // (round the lap)
    CHECK(worst_d < hw + 4.0f);                  // (stayed on the track)
    int jumps = 0;
    for (const Flight& f : flights) if (f.len > 12.0f) { ++jumps; CHECK(f.len < 36.0f); CHECK(f.land_slope < -2.0f); }
    CHECK(jumps >= 2);
}
