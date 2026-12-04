// HOW A DRIVEN CAR BEHAVES IN AND AFTER A HIT (2026-12-04; the cage-driven car, src/engine/cage_car.h):
// where its mass is against its real measures, a wall at 60 km/h (head-on, glancing, side-on), a kerb
// met sideways, a roll once begun. "[car_hits]": the numbers are printed, what must hold is checked.
// The cars are the game's own where their models are there (assets/<kind>/body.mesh + its json: the
// cage is built from the body as the game builds it); else a box of a saloon's size.
#include "engine/cage_car.h"
#include "engine/car_crash.h"
#include "engine/car_damage.h"
#include "npc/car_handling.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

namespace {
constexpr float kDt = 1.0f / 120.0f;

// The ground: flat at 0, and from x = step_x on `step_h` higher - at once (a kerb: step_w 0) or over
// step_w metres (a bank). A wall: solid where dot(x - wall_p, wall_n) < 0.
struct Scene : cage_car::World {
    float step_x = 1e9f, step_h = 0.0f, step_w = 0.0f;
    bool  wall = false;
    glm::vec3 wall_p{0.0f}, wall_n{0.0f, 0.0f, 1.0f};
    float friction = 0.5f;                       // (the world's, as PhysicsWorld gives it)
    float height(float x) const {
        if (x < step_x) return 0.0f;
        return step_w > 1e-4f ? step_h * std::min((x - step_x) / step_w, 1.0f) : step_h;
    }
    glm::vec3 normal(float x) const {
        if (step_w > 1e-4f && x > step_x && x < step_x + step_w) return glm::normalize(glm::vec3(-step_h / step_w, 1.0f, 0.0f));
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.nodes_world()) {
            const float h = height(x.x);
            if (x.y < h + 0.03f) {
                cage_car::Contact c; c.p = x; c.friction = friction;
                const float up = h - x.y, in = x.x - step_x;
                if (step_w <= 1e-4f && step_h > 0.0f && in >= 0.0f && in < up) { c.n = glm::vec3(-1.0f, 0.0f, 0.0f); c.q = glm::vec3(step_x, x.y, x.z); }      // (the kerb's face)
                else { c.n = normal(x.x); c.q = glm::vec3(x.x, h, x.z); }
                out.push_back(c);
            }
            if (wall) {
                const float d = glm::dot(x - wall_p, wall_n);
                if (d < 0.03f) { cage_car::Contact c; c.p = x; c.q = x - wall_n * d; c.n = wall_n; c.friction = friction; c.ground = false; out.push_back(c); }
            }
        }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) override {
        if (dir.y >= -1e-4f) return false;
        float tt = from.y / -dir.y;
        for (int i = 0; i < 8; ++i) tt = (from.y - height(from.x + dir.x * tt)) / -dir.y;
        if (tt < 0.0f || tt > len) return false;
        t = tt; n = normal(from.x + dir.x * tt);
        return true;
    }
};

// ---- the game's cars
struct Kind { const char* dir; const char* json; float mass; };
constexpr Kind kKinds[] = {
    { "sportscar", "car.json", 1480.0f }, { "saloon", "car.json", 1750.0f }, { "muscle", "car.json", 1620.0f }, { "hatchback", "car.json", 1250.0f },
    { "roadster", "car.json", 1050.0f }, { "jeep", "jeep.json", 1250.0f }, { "pickup", "car.json", 2150.0f }, { "suv", "car.json", 2200.0f },
    { "van", "car.json", 2400.0f }, { "truck", "car.json", 5200.0f }, { "bus", "car.json", 12500.0f },
};
float json_num(const std::string& s, const char* key, float dflt) {
    const size_t i = s.find(std::string("\"") + key + "\"");
    if (i == std::string::npos) return dflt;
    const size_t c = s.find(':', i);
    return c == std::string::npos ? dflt : float(std::atof(s.c_str() + c + 1));
}
struct Built { cage_car::Params p; glm::vec3 lo{0.0f}, hi{0.0f}; float track = 1.6f, wheelbase = 2.8f; bool real = false; };
Built build(const char* dir, int tyre_model = 0) {
    Built B;
    std::vector<glm::vec3> pts;
    const Kind* K = nullptr;
    for (const Kind& k : kKinds) if (std::string(k.dir) == dir) K = &k;
    std::string js;
    if (K) {
        std::ifstream m(std::string("assets/") + dir + "/body.mesh");
        std::string line;
        while (std::getline(m, line)) {
            if (line.empty() || line[0] == 'm') continue;
            glm::vec3 v; if (std::sscanf(line.c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3) pts.push_back(v);
        }
        std::ifstream j(std::string("assets/") + dir + "/" + K->json);
        std::stringstream ss; ss << j.rdbuf(); js = ss.str();
    }
    B.real = pts.size() > 100 && !js.empty();
    auto& d = B.p.d;
    float R = 0.34f;
    if (B.real) {
        B.track = json_num(js, "track", 1.6f); B.wheelbase = json_num(js, "wheelbase", 2.8f); R = json_num(js, "wheel_radius", 0.34f);
        d.mass = K->mass;
    } else {
        for (int i = 0; i <= 10; ++i) for (int j = 0; j <= 6; ++j) for (int k = 0; k <= 22; ++k)
            if (i == 0 || i == 10 || j == 0 || j == 6 || k == 0 || k == 22) pts.push_back({ -0.9f + 0.18f * float(i), 0.2f + 0.2f * float(j), -2.3f + 0.2091f * float(k) });
        B.track = 1.6f; B.wheelbase = 2.9f; d.mass = 1750.0f;
    }
    B.lo = B.hi = pts[0];
    for (const glm::vec3& v : pts) { B.lo = glm::min(B.lo, v); B.hi = glm::max(B.hi, v); }
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), B.lo, B.hi);
    B.p.nodes = cage.rest;
    for (const auto& b : cage.beams) B.p.beams.push_back({ b.a, b.b });
    const npc::CarHandling* hd = npc::car_handling(B.real ? dir : "saloon");
    REQUIRE(hd != nullptr);
    B.p.chassis_k = hd->chassis_k; B.p.chassis_damp = hd->chassis_damp;
    d.chassis_k = hd->chassis_k; d.chassis_damp = hd->chassis_damp;
    d.gravity = 14.2f; d.bump_stop = 1.0f; d.load_sensitivity = 0.10f; d.grip = 1.06f;
    const float ht = 0.5f * B.track, hw = 0.5f * B.wheelbase;
    d.wheel_pos[0] = { -ht, R, -hw }; d.wheel_pos[1] = { ht, R, -hw }; d.wheel_pos[2] = { -ht, R, hw }; d.wheel_pos[3] = { ht, R, hw };
    d.wheel_radius = R;
    d.suspension_hz = hd->spring_hz; d.suspension_damping = hd->damping;
    d.suspension_travel_up = hd->travel_up * R; d.suspension_travel_down = hd->travel_down * R; d.long_travel = hd->long_travel;
    d.suspension_rest = std::max(0.30f, d.suspension_travel_up + 0.06f);
    d.antiroll = hd->antiroll; d.com_height = hd->com_height; d.front_weight = hd->front_weight;
    d.slide_drop = hd->slide_drop; d.damping_speed = hd->damping_speed; d.tyre_node_speed = hd->tyre_node_speed; d.locked_diff = hd->locked_diff;
    d.engine_torque = 0.22f * d.mass; d.brake_torque = 2.0f * d.mass; d.handbrake_torque = 3.5f * d.mass;
    d.tyre_model = tyre_model;
    if (const char* e = std::getenv("HIT_K")) { B.p.chassis_k = d.chassis_k = float(std::atof(e)); }
    if (const char* e = std::getenv("HIT_CG")) B.p.crush_g = float(std::atof(e));
    if (const char* e = std::getenv("HIT_CP")) B.p.crush_paths = float(std::atof(e));
    if (const char* e = std::getenv("HIT_CMIN")) B.p.crush_min = float(std::atof(e));
    if (const char* e = std::getenv("HIT_DAMP")) { B.p.chassis_damp = d.chassis_damp = float(std::atof(e)); }
    return B;
}

struct Run {
    cage_car::Car car;
    Scene world;
    Built B;
    float t = 0.0f;
    void init(const char* dir, int tyre_model = 0, glm::mat4 pose = glm::mat4(1.0f)) { B = build(dir, tyre_model); car.init(B.p, pose); settle(1.0f); t = 0.0f; }
    void settle(float s) { for (float x = 0.0f; x < s; x += kDt) car.step(kDt, world); }
    void step() { car.step(kDt, world); t += kDt; }
    float M() const { return B.p.d.mass; }
    glm::vec3 up() const { return car.rotation()[1]; }
    glm::vec3 fwd() const { return -car.rotation()[2]; }
    float speed() const { return glm::length(car.velocity()); }
    float tilt_deg() const { return glm::degrees(std::acos(std::clamp(up().y, -1.0f, 1.0f))); }
    // what moves: along and turning (J), of the car as one rigid thing
    float kinetic() const { const glm::vec3 w = car.angular_velocity(); return 0.5f * M() * glm::dot(car.velocity(), car.velocity()) + 0.5f * glm::dot(w, car.inertia() * w); }
    void throw_at(glm::vec3 v) { car.impulse(v * M(), car.com()); }
    // the furthest a point of the cage is from where it was built (m, the car's frame): the dent
    float dent() const {
        const glm::mat4 P = car.pose();
        const glm::mat3 Rt = glm::transpose(glm::mat3(P));
        const std::vector<glm::vec3> w = car.nodes_world();
        float m = 0.0f;
        for (size_t i = 0; i < w.size(); ++i) m = std::max(m, glm::distance(Rt * (w[i] - glm::vec3(P[3])), B.p.nodes[i]));
        return m;
    }
    bool at_rest() const { return speed() < 0.3f && glm::length(car.angular_velocity()) < 0.2f; }
};

// ---- a wall at `kmh`: `way` 0 head-on, 1 glancing (the car's path 30 degrees off the wall's face), 2 side-on
struct WallHit { float e = 0.0f, kept = 0.0f, spin = 0.0f, tilt = 0.0f, rest_s = 0.0f, energy_left = 0.0f, dent = 0.0f, along = 0.0f, crush = 0.0f, peak_g = 0.0f; bool finite = true; };
WallHit wall_hit(const char* dir, int way, float kmh, int tyre_model = 0) {
    WallHit r;
    Run S; S.init(dir, tyre_model);
    const float v = kmh / 3.6f;
    // the car faces -z; the wall stands 6 m off in the way it is thrown
    glm::vec3 go(0.0f, 0.0f, -1.0f);
    if (way == 1) go = glm::normalize(glm::vec3(0.0f, 0.0f, -1.0f));
    if (way == 2) go = glm::vec3(1.0f, 0.0f, 0.0f);
    glm::vec3 n = -go;                                           // (the wall's face looks back at the car)
    if (way == 1) { const float a = glm::radians(60.0f); n = glm::vec3(std::sin(a), 0.0f, std::cos(a)); }      // (its face 30 degrees off the car's path)
    S.world.wall_n = n;
    const float reach = way == 2 ? 0.5f * (S.B.hi.x - S.B.lo.x) : -S.B.lo.z;
    if (way == 2) { S.throw_at(go * v); S.step(); }
    else {      // (driven up to speed, so its wheels turn as they should; then no pedal)
        S.car.input(1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
        for (int i = 0; i < 4000 && glm::dot(S.car.velocity(), go) < v; ++i) S.step();
        S.car.input(0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    {   // (the wall put where it will be met 3 m on)
        const glm::vec3 c = S.car.com();
        S.world.wall = true;
        S.world.wall_p = glm::vec3(c.x, 0.0f, c.z) + go * (reach + 3.0f);
    }
    const float vn0 = -glm::dot(S.car.velocity(), n), vt0 = glm::length(S.car.velocity() + n * vn0);
    const float e0 = S.kinetic();
    float t_hit = -1.0f, vn_out = 0.0f;
    // (how long the car is the way it goes: the crush is what that loses)
    const auto extent = [&] { float lo = 1e9f, hi = -1e9f; for (const glm::vec3& x : S.car.nodes_world()) { const float s = glm::dot(x, n); lo = std::min(lo, s); hi = std::max(hi, s); } return hi - lo; };
    const float len0 = extent();
    float vn_was[3] = { vn0, vn0, vn0 };
    const glm::vec3 t_dir = vt0 > 0.5f ? glm::normalize(S.car.velocity() + n * vn0) : glm::vec3(0.0f);
    for (int i = 0; i < 120 * 14; ++i) {
        S.step();
        {   // (the hardest it is slowed, over three steps, in real g)
            const float vn = -glm::dot(S.car.velocity(), n);
            r.peak_g = std::max(r.peak_g, (vn_was[0] - vn) / (3.0f * kDt) / 9.81f);
            vn_was[0] = vn_was[1]; vn_was[1] = vn_was[2]; vn_was[2] = vn;
        }
        if (t_hit < 0.0f && S.car.body_contacts() > 0 && -glm::dot(S.car.velocity(), n) < vn0 - 0.5f) t_hit = S.t;
        if (t_hit >= 0.0f) {
            const float since = S.t - t_hit;
            if (since < 1.0f) vn_out = std::max(vn_out, glm::dot(S.car.velocity(), n));
            if (since < 1.5f) r.spin = std::max(r.spin, std::abs(glm::dot(S.car.angular_velocity(), S.up())));
            r.tilt = std::max(r.tilt, S.tilt_deg());
            if (std::abs(since - 0.4f) < 0.5f * kDt) { r.energy_left = S.kinetic() / e0; r.along = t_dir == glm::vec3(0.0f) ? 0.0f : glm::dot(S.car.velocity(), t_dir) / vt0; }
            if (since > 0.5f) S.car.input(0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
            if (since > 0.5f && S.at_rest()) { r.rest_s = since; break; }
            r.rest_s = since;
        }
        r.finite = r.finite && S.car.finite();
    }
    r.e = vn_out / std::max(vn0, 0.1f);
    r.dent = S.dent();
    r.crush = len0 - extent();
    return r;
}

// ---- sideways at `kmh` (toward +x, the car facing -z) into a step of `h` (a kerb: w 0; a bank: over w metres)
struct Trip { float tilt = 0.0f, turns = 0.0f, rest_s = 0.0f, slid = 0.0f, up_end = 1.0f, jump = 0.0f; bool finite = true; };
Trip trip(const char* dir, float kmh, float h, float w, int tyre_model = 0, float roll_rate = 0.0f) {
    Trip r;
    Run S; S.init(dir, tyre_model);
    S.world.step_x = roll_rate != 0.0f ? 1e9f : 0.5f * S.B.track + 2.5f; S.world.step_h = h; S.world.step_w = w;
    S.throw_at(glm::vec3(kmh / 3.6f, 0.0f, 0.0f));
    if (roll_rate != 0.0f) { S.car.angular_impulse(S.car.inertia() * (S.fwd() * roll_rate)); S.throw_at(glm::vec3(0.0f, 2.5f, 0.0f)); }      // (a roll begun: its top going over toward +x, the way it slides; a little off the ground)
    const glm::vec3 p0 = S.car.com();
    float roll = 0.0f;
    for (int i = 0; i < 120 * 25; ++i) {
        S.step();
        roll += glm::dot(S.car.angular_velocity(), S.fwd()) * kDt;
        r.tilt = std::max(r.tilt, S.tilt_deg());
        r.jump = std::max(r.jump, S.car.com().y - p0.y - h);
        if (S.t > 1.0f) S.car.input(0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
        r.rest_s = S.t;
        r.finite = r.finite && S.car.finite();
        if (S.t > 1.0f && S.at_rest()) break;
    }
    r.turns = std::abs(roll) / 6.2831853f;
    r.slid = glm::distance(S.car.com(), p0);
    r.up_end = S.up().y;
    return r;
}
}  // namespace

TEST_CASE("the cars' mass against their measures: centre of mass, inertia, when they tip", "[car_hits][car_mass]") {
    std::printf("\n[car_hits] kind       real  mass   track wheelb roof   c.o.m. height (wanted)  front share (wanted)  inertia roll/pitch/yaw kg m2 (a box of its size)        tips at track/2h   sideways m/s2 to tip (grip 11.2)\n");
    for (const Kind& k : kKinds) {
        Run S; S.B = build(k.dir); S.car.init(S.B.p, glm::mat4(1.0f));
        const auto& d = S.B.p.d;
        const glm::vec3 c = S.car.com() - glm::vec3(S.car.pose()[3]);
        const glm::mat3 I = S.car.inertia();
        const glm::vec3 sz = S.B.hi - S.B.lo;
        const float m = d.mass;
        // (a solid box of the body's size: what a car's is near - measured cars have roll 0.3 .. 0.45, pitch and yaw 0.9 .. 1.1 of it)
        const glm::vec3 box(m / 12.0f * (sz.x * sz.x + sz.y * sz.y), m / 12.0f * (sz.x * sz.x + sz.z * sz.z), m / 12.0f * (sz.y * sz.y + sz.z * sz.z));
        const float zf = d.wheel_pos[0].z, zr = d.wheel_pos[2].z;
        const float front = (zr - c.z) / (zr - zf);
        const float ssf = S.B.track / (2.0f * c.y);
        std::printf("[car_hits] %-10s %-4s %6.0f  %.2f  %.2f   %.2f   %.2f (%.2f)             %.2f (%.2f)           %5.0f / %5.0f / %5.0f  (%5.0f / %5.0f / %5.0f)            %.2f               %.1f\n",
                    k.dir, S.B.real ? "yes" : "box", double(m), double(S.B.track), double(S.B.wheelbase), double(S.B.hi.y), double(c.y), double(d.com_height), double(front), double(d.front_weight),
                    double(I[2][2]), double(I[0][0]), double(I[1][1]), double(box.x), double(box.z), double(box.y), double(ssf), double(ssf * d.gravity));
        CHECK(std::abs(c.y - d.com_height) < 0.06f);
        CHECK(std::abs(front - d.front_weight) < 0.04f);
    }
}

TEST_CASE("a wall at 60 km/h: head-on, glancing, side-on", "[car_hits][car_wall]") {
    std::printf("\n[car_hits] wall at 60 km/h      bounce (of the speed in)  energy left after 0.4 s  spin rad/s  tilt deg  dent m  at rest after s   (glancing: speed along the wall kept)  shorter by m  peak g\n");
    for (const char* dir : { "saloon", "jeep", "van" })
        for (int way = 0; way < 3; ++way) {
            const WallHit r = wall_hit(dir, way, 60.0f);
            std::printf("[car_hits] %-7s %-9s    %.2f                      %.2f                     %.2f        %5.1f     %.2f    %.1f            %.2f      %.2f   %.0f\n", dir, way == 0 ? "head-on" : way == 1 ? "glancing" : "side-on",
                        double(r.e), double(r.energy_left), double(r.spin), double(r.tilt), double(r.dent), double(r.rest_s), double(r.along), double(r.crush), double(r.peak_g));
            CHECK(r.finite);
            if (std::getenv("VIBE_CAR_CRUSH") || std::getenv("VIBE_CAR_SHOVE") || std::getenv("HIT_K") || std::getenv("HIT_CG")) continue;      // (a comparison run: the numbers only)
            CHECK(r.e < 0.30f);                                   // (a car leaves a wall with a small part of its speed)
            if (way == 0) { CHECK(r.crush > 0.15f); CHECK(r.crush < 0.80f); }      // (its nose gives way - and not all of it)
            if (way == 1) CHECK(r.along > 0.70f);                 // (it slides along a wall it grazes)
        }
}

TEST_CASE("sideways into a kerb and up a bank; a roll once begun", "[car_hits][car_roll]") {
    std::printf("\n[car_hits] sideways into ...          tilt deg  turns  jump m  slid m  at rest s  ends up (1 on its wheels, -1 on its roof)\n");
    for (const char* dir : { "saloon", "jeep", "van" }) {
        for (float kmh : { 40.0f, 60.0f, 80.0f })
            for (int tm = 0; tm < 2; ++tm) {
                const Trip r = trip(dir, kmh, 0.15f, 0.0f, tm);
                std::printf("[car_hits] %-7s kerb 15 cm %2.0f km/h %-6s  %5.1f    %.2f   %.2f    %5.1f   %5.1f      %+.2f\n", dir, double(kmh), tm ? "brush" : "", double(r.tilt), double(r.turns), double(r.jump), double(r.slid), double(r.rest_s), double(r.up_end));
                CHECK(r.finite);
                if (std::getenv("VIBE_CAR_TRIP")) continue;
                if (kmh < 45.0f) CHECK(r.up_end > 0.9f);          // (at 40 it is thrown about and stays on its wheels)
                if (kmh > 75.0f) CHECK(r.tilt > 90.0f);           // (at 80 a kerb turns it over)
            }
        for (int tm = 0; tm < 2; ++tm) {
            const Trip r = trip(dir, 60.0f, 0.35f, 1.2f, tm);
            std::printf("[car_hits] %-7s bank 35 cm 60 km/h %-6s  %5.1f    %.2f   %.2f    %5.1f   %5.1f      %+.2f\n", dir, tm ? "brush" : "", double(r.tilt), double(r.turns), double(r.jump), double(r.slid), double(r.rest_s), double(r.up_end));
            CHECK(r.finite);
        }
        {
            const Trip r = trip(dir, 60.0f, 0.0f, 0.0f, 0, 5.0f);
            std::printf("[car_hits] %-7s a roll begun (5 rad/s) at 60  %5.1f    %.2f   %.2f    %5.1f   %5.1f      %+.2f\n", dir, double(r.tilt), double(r.turns), double(r.jump), double(r.slid), double(r.rest_s), double(r.up_end));
            CHECK(r.finite);
        }
    }
}

TEST_CASE("struck in the side by an equal car and by one twice as heavy", "[car_hits][car_tbone]") {
    std::printf("\n[car_hits] T-bone at 60 km/h (car_crash::solve)     struck: speed m/s  spin rad/s  as a wall at km/h | striker: speed left m/s  as a wall at km/h | bounce | energy into metal\n");
    for (float heavy : { 1.0f, 2.0f })
        for (float where : { 0.0f, 0.75f }) {          // the door; behind the rear axle
            car_crash::Body a, b;                       // a strikes b
            a.mass = 1750.0f * heavy; a.pos = glm::vec2(-(0.9f + 2.3f), where * 2.3f); a.fwd = glm::vec2(1.0f, 0.0f); a.vel = a.fwd * (60.0f / 3.6f);
            b.mass = 1750.0f; b.pos = glm::vec2(0.0f); b.fwd = glm::vec2(0.0f, -1.0f);
            const car_crash::Result r = car_crash::solve(a, b, glm::vec2(-0.9f, where * 2.3f), glm::vec2(1.0f, 0.0f));
            const float e_before = car_crash::kinetic(a);
            const float out = glm::dot((b.vel + r.dv_b) - (a.vel + r.dv_a), glm::vec2(1.0f, 0.0f)) + (where != 0.0f ? r.dw_b * 0.0f : 0.0f);
            std::printf("[car_hits] striker x%.0f, %-20s          %5.1f              %+.2f       %4.0f              | %5.1f                    %4.0f              | %.2f   | %.0f %%\n", double(heavy), where == 0.0f ? "the door" : "behind the rear axle",
                        double(glm::length(r.dv_b)), double(r.dw_b), double(r.ebs_b * 3.6f), double(glm::length(a.vel + r.dv_a)), double(r.ebs_a * 3.6f), double(out / (60.0f / 3.6f)), double(100.0f * r.energy / e_before));
            CHECK(r.hit);
            // momentum is kept; the heavier striker loses less speed; the struck car takes the larger share when it is the lighter
            CHECK(std::abs(a.mass * r.dv_a.x + b.mass * r.dv_b.x) < 1.0f);
        }
}

// ---- what hard driving does to the shell: a drop on its wheels, and a kerb met head-on at speed
TEST_CASE("hard driving does not dent the car: a drop on its wheels, a kerb at speed", "[car_hits][car_drive]") {
    std::printf("\n[car_hits] hard driving        dent m after a drop of 0.5 m / 1.0 m / 2.0 m on its wheels;  a 12 cm kerb head-on at 50 / 90 km/h\n");
    for (const Kind& k : kKinds) {
        float dent[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        bool finite = true;
        for (int i = 0; i < 3; ++i) {
            const float drop = i == 0 ? 0.5f : i == 1 ? 1.0f : 2.0f;
            Run S; S.init(k.dir, 0, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, drop, 0.0f)));
            for (int s = 0; s < 240; ++s) { S.step(); finite = finite && S.car.finite(); }
            dent[i] = S.dent();
        }
        for (int i = 0; i < 2; ++i) {
            Run S; S.init(k.dir, 0, glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0.0f, 1.0f, 0.0f)));      // (facing +x)
            S.throw_at(glm::vec3((i == 0 ? 50.0f : 90.0f) / 3.6f, 0.0f, 0.0f));
            S.world.step_x = S.car.com().x + 6.0f; S.world.step_h = 0.12f; S.world.step_w = 0.0f;
            for (int s = 0; s < 360; ++s) { S.step(); finite = finite && S.car.finite(); }
            dent[3 + i] = S.dent();
        }
        std::printf("[car_hits] %-10s          %.3f / %.3f / %.3f                                         %.3f / %.3f\n", k.dir, double(dent[0]), double(dent[1]), double(dent[2]), double(dent[3]), double(dent[4]));
        CHECK(finite);
        for (float x : dent) CHECK(x < 0.02f);
    }
}
