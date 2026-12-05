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
    uint32_t wall_other = 0; float wall_friction = -1.0f;      // (the wall as another car: its key + 1 and the friction PhysicsWorld gives a car, physics_world.cpp CageWorld::collide)
    float height(float x) const {
        if (x < step_x) return 0.0f;
        return step_w > 1e-4f ? step_h * std::min((x - step_x) / step_w, 1.0f) : step_h;
    }
    glm::vec3 normal(float x) const {
        if (step_w > 1e-4f && x > step_x && x < step_x + step_w) return glm::normalize(glm::vec3(-step_h / step_w, 1.0f, 0.0f));
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.contact_points_world()) {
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
                if (d < 0.03f) { cage_car::Contact c; c.p = x; c.q = x - wall_n * d; c.n = wall_n; c.friction = wall_friction >= 0.0f ? wall_friction : friction; c.other = wall_other; c.ground = false; out.push_back(c); }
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
    { "van", "car.json", 2400.0f }, { "truck", "car.json", 5200.0f }, { "bus", "car.json", 12500.0f }, { "banger", "car.json", 1380.0f },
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
    if (const char* e = std::getenv("HIT_G")) d.gravity = float(std::atof(e));      // (the fall the car is given: 14.2 in the game)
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
WallHit wall_hit(const char* dir, int way, float kmh, int tyre_model = 0, std::vector<glm::vec3>* shape = nullptr, std::vector<float>* over = nullptr, std::vector<glm::vec3>* over_pts = nullptr, float car_friction = -1.0f, std::vector<float>* over_beams = nullptr) {
    WallHit r;
    Run S; S.init(dir, tyre_model);
    if (car_friction >= 0.0f) { S.world.wall_other = 1; S.world.wall_friction = car_friction; }      // (the wall is a car's side that does not move)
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
    if (shape) {      // (its shape now, in its own frame as built)
        const glm::mat4 P = S.car.pose();
        const glm::mat3 Rt = glm::transpose(glm::mat3(P));
        *shape = S.car.nodes_world();
        for (glm::vec3& x : *shape) x = Rt * (x - glm::vec3(P[3]));
    }
    if (over && over_pts) { over->clear(); over_pts->clear(); S.car.take_overload(*over, *over_pts, over_beams); }
    return r;
}

// ---- sideways at `kmh` (toward +x, the car facing -z) into a step of `h` (a kerb: w 0; a bank: over w metres)
struct Trip { float tilt = 0.0f, turns = 0.0f, rest_s = 0.0f, slid = 0.0f, up_end = 1.0f, jump = 0.0f, v_kerb = 0.0f; bool finite = true; };      // (v_kerb: its speed sideways when a wheel first met the kerb)
Trip trip(const char* dir, float kmh, float h, float w, int tyre_model = 0, float roll_rate = 0.0f, float run_up = 2.5f) {
    Trip r;
    Run S; S.init(dir, tyre_model);
    S.world.step_x = roll_rate != 0.0f ? 1e9f : 0.5f * S.B.track + run_up; S.world.step_h = h; S.world.step_w = w;
    S.throw_at(glm::vec3(kmh / 3.6f, 0.0f, 0.0f));
    if (roll_rate != 0.0f) { S.car.angular_impulse(S.car.inertia() * (S.fwd() * roll_rate)); S.throw_at(glm::vec3(0.0f, 2.5f, 0.0f)); }      // (a roll begun: its top going over toward +x, the way it slides; a little off the ground)
    const glm::vec3 p0 = S.car.com();
    float roll = 0.0f;
    for (int i = 0; i < 120 * 25; ++i) {
        const float vx = S.car.velocity().x;
        const int tr = S.car.trips();
        S.step();
        roll += glm::dot(S.car.angular_velocity(), S.fwd()) * kDt;
        if (r.v_kerb == 0.0f && S.car.trips() > tr) r.v_kerb = vx;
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
                if (kmh < 45.0f && std::string(dir) == "saloon") CHECK(r.up_end > 0.9f);      // (at 40 - 33 km/h at the kerb - a saloon is thrown about and stays on its wheels; the jeep and the van, high, go on their sides: [car_tip])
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
    // (the yaw inertia: the plate car_crash takes when it is given none, and the saloon's cage as it is)
    float cage_yaw = 0.0f;
    { Run S; S.B = build("saloon"); S.car.init(S.B.p, glm::mat4(1.0f)); cage_yaw = S.car.inertia()[1][1]; }
    std::printf("\n[car_hits] T-bone at 60 km/h (car_crash::solve)     struck: speed m/s  spin rad/s  as a wall at km/h | striker: speed left m/s  as a wall at km/h | bounce | energy into metal   (yaw inertia kg m2)\n");
    for (int inert = 0; inert < 2; ++inert)
    for (float heavy : { 1.0f, 2.0f })
        for (float where : { 0.0f, 0.75f }) {          // the door; behind the rear axle
            car_crash::Body a, b;                       // a strikes b
            a.mass = 1750.0f * heavy; a.pos = glm::vec2(-(0.9f + 2.3f), where * 2.3f); a.fwd = glm::vec2(1.0f, 0.0f); a.vel = a.fwd * (60.0f / 3.6f);
            b.mass = 1750.0f; b.pos = glm::vec2(0.0f); b.fwd = glm::vec2(0.0f, -1.0f);
            if (inert == 1) { a.inertia = cage_yaw * heavy; b.inertia = cage_yaw; }
            const car_crash::Result r = car_crash::solve(a, b, glm::vec2(-0.9f, where * 2.3f), glm::vec2(1.0f, 0.0f));
            const float e_before = car_crash::kinetic(a);
            // (the bounce: how fast the two POINTS OF CONTACT part along the normal, of how fast they closed - the
            //  middles' speeds said -0.34 and -0.42 off the middle, where the struck car turns away from the blow)
            const glm::vec2 hp(-0.9f, where * 2.3f);
            car_crash::Body a2 = a, b2 = b;
            a2.vel += r.dv_a; a2.w += r.dw_a; b2.vel += r.dv_b; b2.w += r.dw_b;
            const float out = glm::dot(car_crash::point_vel(b2, hp) - car_crash::point_vel(a2, hp), glm::vec2(1.0f, 0.0f)) / std::max(r.closing, 0.1f) * (60.0f / 3.6f);
            std::printf("[car_hits] striker x%.0f, %-20s          %5.1f              %+.2f       %4.0f              | %5.1f                    %4.0f              | %.2f   | %.0f %%            (%s %.0f)\n", double(heavy), where == 0.0f ? "the door" : "behind the rear axle",
                        double(glm::length(r.dv_b)), double(r.dw_b), double(r.ebs_b * 3.6f), double(glm::length(a.vel + r.dv_a)), double(r.ebs_a * 3.6f), double(out / (60.0f / 3.6f)), double(100.0f * r.energy / e_before),
                        inert ? "cage" : "plate", double(inert ? cage_yaw : car_crash::plate_inertia(1750.0f, 0.9f, 2.3f)));
            CHECK(out / (60.0f / 3.6f) > -0.01f);                // (the points of contact part, or stay together: never still closing)
            CHECK(out / (60.0f / 3.6f) < 0.15f);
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

// ---------------------------------------------------------------------------------------------------
// ROUND 3 (2026-12-04): where the kerb begins to turn a car over; a T-bone between two cages; what a dent does to
// the driving; what a hit costs the pieces.
namespace {
// a vec3 of a json array ("key": [a, b, c])
glm::vec3 json_vec3(const std::string& s, const char* key, glm::vec3 dflt) {
    const size_t i = s.find(std::string("\"") + key + "\"");
    if (i == std::string::npos) return dflt;
    const size_t b = s.find('[', i);
    if (b == std::string::npos) return dflt;
    glm::vec3 v;
    return std::sscanf(s.c_str() + b + 1, " %f , %f , %f", &v.x, &v.y, &v.z) == 3 ? v : dflt;
}
std::string read_file(const std::string& p) { std::ifstream f(p); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
std::vector<glm::vec3> mesh_points(const char* dir) {
    std::vector<glm::vec3> pts;
    std::ifstream m(std::string("assets/") + dir + "/body.mesh");
    std::string line;
    while (std::getline(m, line)) {
        if (line.empty() || line[0] == 'm') continue;
        glm::vec3 v; if (std::sscanf(line.c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3) pts.push_back(v);
    }
    return pts;
}
// The car's pieces cut by the game's own rule (piece_of), each piece's box from its own points; the wheels.
struct Damage { car_damage::State st; car_damage::Pieces pc; car_damage::Shape sh; };
Damage damage_of(const Built& B, const char* dir) {
    Damage D;
    const std::vector<glm::vec3> pts = mesh_points(dir);
    const std::string js = read_file(std::string("assets/") + dir + "/car.json");
    car_damage::Shape& s = D.sh;
    s.lo = B.lo; s.hi = B.hi; s.hull_x = 0.5f * json_num(js, "hull_width", 2.0f * std::min(std::abs(B.lo.x), B.hi.x) - 0.04f);
    for (int w = 0; w < 4; ++w) s.wheel[w] = B.p.d.wheel_pos[w];
    s.wheel_r = B.p.d.wheel_radius;
    s.seat = json_vec3(js, "seat_driver", s.seat);
    s.steering_hub = json_vec3(js, "steering_hub", s.steering_hub);
    s.bonnet_y = car_damage::bonnet_top(s, pts.data(), pts.size());
    s.boot = std::string(dir) == "saloon" || std::string(dir) == "sportscar" || std::string(dir) == "muscle" ? 1 : 2;
    s.boot_y = car_damage::boot_top(s, pts.data(), pts.size());
    glm::vec3 lo[car_damage::kPieces], hi[car_damage::kPieces];
    for (int k = 0; k < car_damage::kPieces; ++k) { lo[k] = glm::vec3(1e9f); hi[k] = glm::vec3(-1e9f); }
    for (const glm::vec3& q : pts) { const int k = car_damage::piece_of(s, q); lo[k] = glm::min(lo[k], q); hi[k] = glm::max(hi[k], q); }
    for (int k = 1; k < car_damage::kPieces; ++k)
        if (lo[k].x <= hi[k].x) { D.pc.has[k] = true; D.pc.c[k] = 0.5f * (lo[k] + hi[k]); D.pc.h[k] = glm::max(0.5f * (hi[k] - lo[k]), glm::vec3(0.02f)); }
    for (int w = 0; w < 4; ++w) D.pc.wheel[w] = s.wheel[w];
    D.pc.wheel_r = s.wheel_r;
    D.st.reset(car_damage::build_cage(pts.data(), pts.size(), B.lo, B.hi));
    return D;
}
// The engine's health and power from the cage's crush (the same rule as vk_engine car_damage.cpp
// car_engine_health / car_engine_power: the front third's worst crush, a little for the worst anywhere).
float engine_power_of(const std::vector<glm::vec3>& built, const std::vector<glm::vec3>& now, float* health = nullptr) {
    float z0 = 1e9f, z1 = -1e9f;
    for (const glm::vec3& p : built) { z0 = std::min(z0, p.z); z1 = std::max(z1, p.z); }
    const float zf = z0 + 0.33f * (z1 - z0);
    float bay = 0.0f, any = 0.0f;
    for (size_t i = 0; i < built.size() && i < now.size(); ++i) {
        const float d = glm::distance(built[i], now[i]);
        any = std::max(any, d);
        if (built[i].z < zf) bay = std::max(bay, d);
    }
    const float h = std::clamp(1.0f - 0.92f * glm::smoothstep(0.03f, 0.42f, bay) - 0.3f * glm::smoothstep(0.35f, 0.9f, any), 0.0f, 1.0f);
    if (health) *health = h;
    return h < 0.08f ? 0.0f : glm::mix(0.33f, 1.0f, glm::smoothstep(0.08f, 0.85f, h));
}
// The car's shape now in its own frame (as built: B.p.nodes), from the rigid frame.
std::vector<glm::vec3> local_shape(const cage_car::Car& c) {
    const glm::mat4 P = c.pose();
    const glm::mat3 Rt = glm::transpose(glm::mat3(P));
    std::vector<glm::vec3> o = c.nodes_world();
    for (glm::vec3& x : o) x = Rt * (x - glm::vec3(P[3]));
    return o;
}
// A car's outline on the ground plan from its shell's points (car_crash's box) and its body for car_crash::solve
// (its real yaw inertia: the cage's own).
car_crash::Box plan_box(const cage_car::Car& c) {
    const glm::mat3 R = c.rotation();
    const glm::vec2 ax = glm::normalize(glm::vec2(R[0].x, R[0].z)), az = glm::normalize(glm::vec2(R[2].x, R[2].z));
    const glm::vec2 o(c.com().x, c.com().z);
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (const glm::vec3& p : c.nodes_world()) {
        const glm::vec2 r = glm::vec2(p.x, p.z) - o;
        x0 = std::min(x0, glm::dot(r, ax)); x1 = std::max(x1, glm::dot(r, ax));
        z0 = std::min(z0, glm::dot(r, az)); z1 = std::max(z1, glm::dot(r, az));
    }
    car_crash::Box b;
    b.ax = ax; b.az = az; b.hx = 0.5f * (x1 - x0); b.hz = 0.5f * (z1 - z0);
    b.c = o + ax * (0.5f * (x0 + x1)) + az * (0.5f * (z0 + z1));
    return b;
}
car_crash::Body plan_body(const cage_car::Car& c, float mass, const car_crash::Box& b) {
    car_crash::Body k;
    k.mass = mass; k.inertia = c.inertia()[1][1];
    k.pos = glm::vec2(c.com().x, c.com().z); k.vel = glm::vec2(c.velocity().x, c.velocity().z);
    k.fwd = -b.az; k.w = c.angular_velocity().y; k.half_w = b.hx; k.half_l = b.hz;
    return k;
}
float length_along(const cage_car::Car& c, glm::vec3 d) {
    float lo = 1e9f, hi = -1e9f;
    for (const glm::vec3& x : c.nodes_world()) { const float s = glm::dot(x, d); lo = std::min(lo, s); hi = std::max(hi, s); }
    return hi - lo;
}

// TWO CAGES: a saloon (heavy x its mass) drives at 60 km/h into the left side of a standing saloon, its middle
// `at_z` along the struck car (0: the doors; 1.8: behind the rear axle). Each step the two outlines are tested; where
// they touch, the blow that stops the two points of contact closing (car_crash::solve with the cages' own masses and
// yaw inertias, no bounce, car_crash's friction) is given to BOTH cages where they meet (local_impulse, as the game
// gives it to the driven car) - so the noses crush, the struck car is shoved and turned on its own tyres.
struct TBone { float closing = 0.0f, b_speed = 0.0f, b_spin = 0.0f, b_slide = 0.0f, b_turn = 0.0f, a_left = 0.0f, a_crush = 0.0f, b_crush = 0.0f, bounce = 0.0f, b_tilt = 0.0f;
               float pred_dv = 0.0f, pred_dw = 0.0f; bool finite = true; };
TBone tbone_cage(float heavy, float at_z) {
    TBone r;
    Run B; B.init("saloon");
    Run A;
    A.B = build("saloon");
    A.B.p.d.mass *= heavy;
    A.car.init(A.B.p, glm::translate(glm::mat4(1.0f), glm::vec3(-6.0f, 0.0f, at_z)) * glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0.0f, 1.0f, 0.0f)));      // (facing +x)
    A.settle(1.0f);
    {   // (its nose 0.3 m from the struck car's side)
        glm::vec2 n;
        const float g = car_crash::gap(plan_box(A.car), plan_box(B.car), n);
        A.car.shift(glm::vec3(g - 0.3f, 0.0f, 0.0f));
    }
    const float v = 60.0f / 3.6f;
    A.throw_at(glm::vec3(v, 0.0f, 0.0f));
    const glm::vec3 b0 = B.car.com();
    const float yaw0 = std::atan2(B.fwd().x, -B.fwd().z);
    float t_hit = -1.0f;
    glm::vec2 n_hit(1.0f, 0.0f);
    for (int i = 0; i < 120 * 6; ++i) {
        const car_crash::Box ba = plan_box(A.car), bb = plan_box(B.car);
        glm::vec2 n;
        const float g = car_crash::gap(ba, bb, n);
        if (g < 0.03f) {
            const glm::vec2 p = car_crash::contact(ba, bb);
            const car_crash::Body ka = plan_body(A.car, A.M(), ba), kb = plan_body(B.car, B.M(), bb);
            const car_crash::Result R = car_crash::solve(ka, kb, p, n, 0.0f);
            if (R.hit) {
                if (t_hit < 0.0f) {
                    t_hit = A.t; r.closing = R.closing; n_hit = n;
                    const car_crash::Result P = car_crash::solve(ka, kb, p, n);      // (what car_crash says of the whole blow, at once)
                    r.pred_dv = glm::length(P.dv_b); r.pred_dw = P.dw_b;
                }
                const glm::vec3 J(n.x * R.jn + R.tangent.x * R.jt, 0.0f, n.y * R.jn + R.tangent.y * R.jt);
                const glm::vec3 p3(p.x, 0.55f, p.y);
                B.car.local_impulse(J, p3, 1.4f);
                A.car.local_impulse(-J, p3, 1.4f);
            }
        }
        A.step(); B.step();
        r.finite = r.finite && A.car.finite() && B.car.finite();
        if (t_hit >= 0.0f) {
            const float since = A.t - t_hit;
            r.b_spin = std::max(r.b_spin, std::abs(B.car.angular_velocity().y));
            r.b_tilt = std::max(r.b_tilt, B.tilt_deg());
            if (since < 0.3f) r.b_speed = std::max(r.b_speed, glm::length(glm::vec2(B.car.velocity().x, B.car.velocity().z)));
            if (std::abs(since - 0.25f) < 0.5f * kDt) {
                r.a_left = glm::length(A.car.velocity());
                // (the bounce: the points of contact parting along the blow's normal, of the speed they closed at)
                const car_crash::Box ba2 = plan_box(A.car), bb2 = plan_box(B.car);
                const glm::vec2 p = car_crash::contact(ba2, bb2);
                const glm::vec2 rel = car_crash::point_vel(plan_body(B.car, B.M(), bb2), p) - car_crash::point_vel(plan_body(A.car, A.M(), ba2), p);
                r.bounce = glm::dot(rel, n_hit) / std::max(r.closing, 0.1f);
            }
            if (since > 0.5f && B.at_rest() && A.at_rest()) break;
        }
    }
    r.b_slide = glm::distance(glm::vec2(B.car.com().x, B.car.com().z), glm::vec2(b0.x, b0.z));
    r.b_turn = glm::degrees(std::abs(std::remainder(std::atan2(B.fwd().x, -B.fwd().z) - yaw0, 6.2831853f)));
    {   // (how far in each was pushed where it was struck: the striker's nose - its front half, toward +z in its frame -, the
        //  struck car's left side - toward +x)
        const std::vector<glm::vec3> a = local_shape(A.car), b = local_shape(B.car);
        for (size_t i = 0; i < a.size(); ++i) if (A.B.p.nodes[i].z < 0.0f) r.a_crush = std::max(r.a_crush, a[i].z - A.B.p.nodes[i].z);
        for (size_t i = 0; i < b.size(); ++i) if (B.B.p.nodes[i].x < 0.0f) r.b_crush = std::max(r.b_crush, b[i].x - B.B.p.nodes[i].x);
    }
    return r;
}
}  // namespace

TEST_CASE("sideways into a 15 cm kerb: the least speed that turns a car over", "[car_hits][car_tip]") {
    // (thrown sideways 0.3 m short of the kerb, so it meets it at nearly the speed it was thrown at; the speed is the one
    //  its wheels met the kerb with - km/h, in 1 km/h steps of the throw; the tyre before)
    std::printf("\n[car_hits] sideways into a 15 cm kerb (km/h when it meets it)   tilted past 45 deg from   on its side (past 90) from   on its roof from\n");
    for (const char* dir : { "saloon", "jeep", "van" }) {
        float t45 = -1.0f, t90 = -1.0f, roof = -1.0f;
        for (float kmh = 16.0f; kmh <= 80.0f; kmh += 1.0f) {
            const Trip r = trip(dir, kmh, 0.15f, 0.0f, 0, 0.0f, 0.3f);
            CHECK(r.finite);
            const float at = r.v_kerb * 3.6f;
            if (t45 < 0.0f && r.tilt > 45.0f) t45 = at;
            if (t90 < 0.0f && r.tilt > 90.0f) t90 = at;
            if (roof < 0.0f && r.up_end < -0.5f) roof = at;
            if (t90 > 0.0f && roof > 0.0f) break;
        }
        std::printf("[car_hits] %-7s                                          %4.1f                       %4.1f                          %4.1f\n", dir, double(t45), double(t90), double(roof));
        if (std::getenv("VIBE_CAR_TRIP") || std::getenv("VIBE_CAR_CORE") || std::getenv("VIBE_CAR_PIVOT")) continue;      // (a comparison run: the numbers only)
        if (std::string(dir) == "saloon") { CHECK(t90 >= 25.0f); CHECK(t90 <= 36.0f); }
    }
}

TEST_CASE("a T-bone between two cages: the struck car shoved and turned, the striker's nose crushed", "[car_hits][car_tbone_cage]") {
    std::printf("\n[car_hits] T-bone at 60 km/h, cage on cage   closing m/s | struck: speed m/s  spin rad/s  turned deg  slid m  tilt deg | striker: speed left m/s  nose pushed in m | struck side pushed in m | bounce | car_crash::solve at once: speed / spin\n");
    for (float heavy : { 1.0f, 2.0f })
        for (float at_z : { 0.0f, 1.8f }) {
            const TBone r = tbone_cage(heavy, at_z);
            std::printf("[car_hits] striker x%.0f, %-20s     %5.1f   |      %5.1f        %+5.2f      %5.1f      %4.1f    %4.1f   |      %5.1f                  %.2f        |        %.2f           | %+.2f  |   %.1f / %+.2f\n",
                        double(heavy), at_z == 0.0f ? "the door" : "behind the rear axle", double(r.closing), double(r.b_speed), double(r.b_spin), double(r.b_turn), double(r.b_slide), double(r.b_tilt),
                        double(r.a_left), double(r.a_crush), double(r.b_crush), double(r.bounce), double(r.pred_dv), double(r.pred_dw));
            CHECK(r.finite);
            CHECK(r.closing > 14.0f);
            CHECK(r.bounce > -0.05f);                                 // (they do not go on closing)
            CHECK(r.bounce < 0.35f);                                  // (metal does not bounce)
            if (heavy < 1.5f && at_z == 0.0f) { CHECK(r.a_crush > 0.05f); CHECK(r.b_crush > 0.05f); }      // (square into the doors: both give)
            if (at_z > 1.0f) CHECK(r.b_spin > 1.0f);                  // (struck behind its rear axle: it is turned round)
        }
}

TEST_CASE("a damaged car drives worse: a bent front wheel pulls, a crushed nose loses power", "[car_hits][car_harm]") {
    // (a) the front left corner struck at 40 km/h (the damage's own blow, as the game deals it to the driven car); then
    //     driven straight at 60 km/h with the wheel centred for 100 m: the steering bias and the grip the game gives it
    const Built B = build("saloon");
    std::printf("\n[car_hits] driving after a hit (saloon)            toe FL/FR deg   camber FL/FR deg   steer bias (of the lock)   grip FL/FR   | 100 m straight at 60 km/h, wheel centred: off the line m  heading deg\n");
    for (float kmh : { 0.0f, 25.0f, 40.0f, 60.0f }) {
        Damage D = damage_of(B, "saloon");
        if (kmh > 0.0f) {
            const glm::vec3 p(B.lo.x + 0.05f, 0.5f, B.p.d.wheel_pos[0].z - 0.35f);
            car_damage::hit(D.st, D.pc, p, glm::normalize(glm::vec3(1.0f, 0.0f, 0.6f)), kmh / 3.6f, 0.0f, 1.0f, false);
        }
        // (as car_steer_bias: the cage's bend at the front wheels and their own alignment)
        const float cage_toe = 0.5f * (car_damage::toe(D.st.cage, B.p.d.wheel_pos[0]) + car_damage::toe(D.st.cage, B.p.d.wheel_pos[1]));
        const float bias = car_deform::steer_pull(D.st.align[0], D.st.align[1], B.p.d.max_steer, cage_toe);
        float grip[4], drag[4] = { 0, 0, 0, 0 };
        for (int w = 0; w < 4; ++w) grip[w] = car_deform::grip_left(D.st.align[w]);
        Run S; S.init("saloon");
        S.car.set_surface(grip, drag);
        S.car.input(1.0f, bias, 0.0f, 0.0f, 1.0f);
        // (up to speed with the bias held - the driver lets it run; then 100 m held at 60 km/h)
        const float v = 60.0f / 3.6f;
        for (int i = 0; i < 2400 && glm::length(S.car.velocity()) < v; ++i) S.step();
        const glm::vec3 p0 = S.car.com(), f0 = glm::normalize(glm::vec3(S.fwd().x, 0.0f, S.fwd().z));
        const float h0 = std::atan2(f0.x, -f0.z);
        for (int i = 0; i < 2400 && glm::dot(S.car.com() - p0, f0) < 100.0f; ++i) {
            S.car.input(std::clamp(0.25f + (v - glm::length(S.car.velocity())) * 0.5f, 0.0f, 1.0f), bias, 0.0f, 0.0f, -1.0f);
            S.step();
        }
        const glm::vec3 d = S.car.com() - p0;
        const float off = glm::length(d - f0 * glm::dot(d, f0));
        const float turned = glm::degrees(std::remainder(std::atan2(S.fwd().x, -S.fwd().z) - h0, 6.2831853f));
        std::printf("[car_hits]   front left corner at %2.0f km/h          %+4.1f / %+4.1f     %+4.1f / %+4.1f         %+.3f                 %.2f / %.2f  |   %6.1f                       %+6.1f\n", double(kmh),
                    double(glm::degrees(D.st.align[0].toe)), double(glm::degrees(D.st.align[1].toe)), double(glm::degrees(D.st.align[0].camber)), double(glm::degrees(D.st.align[1].camber)),
                    double(bias), double(grip[0]), double(grip[1]), double(off), double(turned));
        CHECK(S.car.finite());
        if (kmh == 0.0f) CHECK(off < 1.0f);
        if (kmh == 25.0f) CHECK(off < 1.0f);                     // (a light knock: under a metre in 100 m with the wheel let go)
        if (kmh == 60.0f) { CHECK(off > 1.5f); CHECK(off < 6.0f); }      // (a hard one: about a lane's width - before 2026-12-04 round 4, 121 m)
    }
    // (b) head-on into a wall at 30 / 45 / 60 km/h: the engine's power the game leaves it (car_engine_power, from the cage's
    //     crush) and 0-100 with that throttle
    std::printf("[car_hits] power after a head-on (saloon)        nose crushed m   engine health   power   | 0-100 km/h s\n");
    for (float kmh : { 0.0f, 30.0f, 45.0f, 60.0f }) {
        float health = 1.0f, epow = 1.0f, crush = 0.0f;
        if (kmh > 0.0f) {
            std::vector<glm::vec3> shape;
            const WallHit w = wall_hit("saloon", 0, kmh, 0, &shape);
            crush = w.crush;
            epow = engine_power_of(B.p.nodes, shape, &health);
        }
        Run S; S.init("saloon");
        float t100 = -1.0f;
        for (int i = 0; i < 120 * 40; ++i) {
            S.car.input(epow, 0.0f, 0.0f, 0.0f, epow);
            S.step();
            if (glm::length(S.car.velocity()) * 3.6f >= 100.0f) { t100 = S.t; break; }
        }
        std::printf("[car_hits]   head-on at %2.0f km/h                    %.2f           %3.0f %%        %3.0f %%  |  %5.2f\n", double(kmh), double(crush), double(100.0f * health), double(100.0f * epow), double(t100));
    }
}

TEST_CASE("what a hit costs the pieces: hit points per metre of the cage's yield", "[car_hits][car_hp]") {
    // The game: the blow's own hit (car_damage::hit at the closing speed, where it landed) and then the cage's overload,
    // `hp_per_m` x each beam's metres of yield to the pieces mounted within kMountReach of it (car_damage::overload by
    // beam; vk_engine car_damage.cpp passes kHpPerMetre). A head-on, a glancing blow, a side-on blow into a wall.
    std::printf("\n[car_hits] a wall at 60 and 30 km/h: the pieces' hit points left (%%), by hit points per metre of yield;  * = came off\n");
    std::printf("[car_hits] car     blow   km/h yield m | per m  bumperF bumperR bonnet  boot  wingL wingR doorL doorR   off  (the blow's own hit alone: off)\n");
    for (float kmh : { 60.0f, 30.0f })
    for (const char* dir : { "saloon", "jeep", "van" })
        for (int way = 0; way < 3; ++way) {
            std::vector<float> ov, ob; std::vector<glm::vec3> pts;
            const Built B = build(dir);
            const WallHit w = wall_hit(dir, way, kmh, 0, nullptr, &ov, &pts, -1.0f, &ob);
            float total = 0.0f;
            for (float o : ov) total += o;
            total *= 0.5f;      // (each beam's yield is counted at both its ends)
            if (std::getenv("C3_OV") && std::string(dir) == "saloon") for (size_t i = 0; i < ov.size(); ++i) if (ov[i] > 0.05f) { std::printf("OV %d %zu  %+.2f %+.2f %+.2f  %.2f", way, i, double(pts[i].x), double(pts[i].y), double(pts[i].z), double(ov[i])); std::putchar(10); }
            // where the blow landed and which way, in the car's frame (the front is -z, the right +x)
            const glm::vec3 p = way == 0 ? glm::vec3(0.0f, 0.5f, B.lo.z) : way == 1 ? glm::vec3(B.lo.x * 0.6f, 0.5f, B.lo.z + 0.2f) : glm::vec3(B.hi.x, 0.6f, 0.0f);
            const glm::vec3 n_in = way == 0 ? glm::vec3(0.0f, 0.0f, 1.0f) : way == 1 ? glm::normalize(glm::vec3(0.5f, 0.0f, 0.87f)) : glm::vec3(-1.0f, 0.0f, 0.0f);
            const float closing = way == 1 ? kmh / 3.6f * 0.5f : kmh / 3.6f;
            int off_hit = 0;
            { Damage D = damage_of(B, dir); car_damage::hit(D.st, D.pc, p, n_in, closing, way == 1 ? 14.0f : 0.0f, 1.0f, false); for (int k = 1; k < car_damage::kPieces; ++k) off_hit += (D.st.lost >> k) & 1; }
            for (float per_m : { 600.0f, car_damage::kHpPerMetre, 150.0f }) {
                Damage D = damage_of(B, dir);
                car_damage::hit(D.st, D.pc, p, n_in, closing, way == 1 ? 14.0f : 0.0f, 1.0f, false);
                car_damage::overload(D.st, D.pc, pts, ov, per_m, &ob);      // (by beam, as the game)
                int off = 0;
                std::printf("[car_hits] %-7s %-9s %2.0f %5.2f  |  %4.0f ", dir, way == 0 ? "head-on" : way == 1 ? "glancing" : "side-on", double(kmh), double(total), double(per_m));
                for (int k : { int(car_damage::kBumperF), int(car_damage::kBumperR), int(car_damage::kBonnet), int(car_damage::kBoot), int(car_damage::kWingL), int(car_damage::kWingR), int(car_damage::kDoorL), int(car_damage::kDoorR) }) {
                    const bool gone = (D.st.lost >> k) & 1;
                    off += gone ? 1 : 0;
                    if (!D.pc.has[k]) std::printf("    -  ");
                    else std::printf("  %3.0f%s ", double(100.0f * D.st.hp[k] / car_damage::piece_hp(k)), gone ? "*" : " ");
                }
                std::printf("   %d     (%d)\n", off, off_hit);
                if (per_m != car_damage::kHpPerMetre) continue;
                // (round 5: a head-on at 60 costs any car the bumper, the bonnet, the wings at most - not a short car's doors)
                if (way == 0 && kmh > 45.0f) for (int k : { int(car_damage::kDoorL), int(car_damage::kDoorR), int(car_damage::kBoot), int(car_damage::kBumperR) }) CHECK(((D.st.lost >> k) & 1) == 0);
                if (std::string(dir) != "saloon") continue;
                // (round 5: side-on at 60 the struck side's door and wing come off, and nothing else)
                if (way == 2 && kmh > 45.0f) CHECK(D.st.lost == uint16_t((1u << car_damage::kDoorR) | (1u << car_damage::kWingR)));
                // (round 6: the far side barely marked - under 10 %; at 30 km/h head-on the wings only scratched - over 80 % left)
                if (way == 2 && kmh > 45.0f) for (int k : { int(car_damage::kDoorL), int(car_damage::kWingL) }) CHECK(D.st.hp[k] >= 0.9f * car_damage::piece_hp(k));
                if (way == 0 && kmh < 45.0f) for (int k : { int(car_damage::kWingL), int(car_damage::kWingR) }) CHECK(D.st.hp[k] >= 0.8f * car_damage::piece_hp(k));
                // (the game's rate: a 60 km/h head-on costs a big share and leaves the car whole; 30 km/h costs little; side-on the
                //  struck side (+x, the right) pays and the far side and the ends keep their pieces)
                if (way == 0 && kmh > 45.0f) { CHECK(off >= 2); CHECK(off <= 4); }
                if (way == 0 && kmh < 45.0f) CHECK(off <= 1);
                if (way == 2) for (int k : { int(car_damage::kBumperF), int(car_damage::kBumperR), int(car_damage::kBoot), int(car_damage::kWingL), int(car_damage::kDoorL) }) CHECK(((D.st.lost >> k) & 1) == 0);
            }
            CHECK(w.finite);
        }
}

TEST_CASE("along another car's side: the friction of a car-to-car contact", "[car_hits][car_scrape]") {
    // (the contact the physics gives the driven cage against another car's boxes - physics_world.cpp CageWorld::collide
    //  gives it a friction of its own; car_crash's blow has its own friction besides. A standing car's side as a wall.)
    std::printf("\n[car_hits] along a standing car's side (30 deg)   friction | speed along kept  spin rad/s  tilt deg  bounce\n");
    for (float kmh : { 30.0f, 60.0f })
        for (float fr : { 0.25f, 0.10f }) {
            const WallHit r = wall_hit("saloon", 1, kmh, 0, nullptr, nullptr, nullptr, fr);
            std::printf("[car_hits] saloon at %2.0f km/h                        %.2f   |      %.2f            %.2f       %5.1f     %.2f\n", double(kmh), double(fr), double(r.along), double(r.spin), double(r.tilt), double(r.e));
            CHECK(r.finite);
            CHECK(r.along > 0.6f);
        }
}

TEST_CASE("a wall's blow where the game deals it: the nose's outline, the bumper line", "[car_hits][car_hp]") {
    // (2026-12-05 review: car_damage.cpp deals one blow a crash from the driven car's contacts, moved out to the body's
    //  outline. The contacts sit on the cage's nodes, 0.85 m up and 0.25 m inside a jeep's bumper: dealt there, a wall at
    //  60 km/h only marked the bumper the rounds' blow tears off - "the blow's own hit alone" in the table above.)
    const char* dir = "jeep";
    const Built B = build(dir);
    std::printf("\n[car_hits] a jeep's nose into a wall at 60 km/h, the blow dealt at height y: pieces off\n");
    int off_at[3] = { 0, 0, 0 };
    const float ys[3] = { 0.5f, 0.6f, 0.85f };
    for (int i = 0; i < 3; ++i) {
        Damage D = damage_of(B, dir);
        car_damage::hit(D.st, D.pc, glm::vec3(-0.33f, ys[i], B.lo.z), glm::vec3(0.0f, 0.0f, 1.0f), 14.8f, 0.4f, 1.0f, false);
        for (int k = 1; k < car_damage::kPieces; ++k) off_at[i] += (D.st.lost >> k) & 1;
        std::printf("[car_hits]   y %.2f   off %d  (front bumper %s)\n", double(ys[i]), off_at[i], (D.st.lost >> car_damage::kBumperF) & 1 ? "off" : "on");
    }
    CHECK(off_at[1] >= 1);      // (at the bumper line, where the game deals it now, the bumper comes off)
    CHECK(off_at[2] == 0);      // (at the cage's node height it only marks it: why the game moves the blow there)
}
