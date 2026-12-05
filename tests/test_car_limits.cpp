// THE CARS AT THEIR LIMITS (2026-12-05; the cage-driven car, src/engine/cage_car.h, on the brush tyre): the game's
// kinds of car built as jeep.cpp init_jeep builds them (their cages from their models, their numbers - copied here,
// as tests/test_car_compare.cpp copies the saloon's) and put through what the comparison bench left open:
//   - the top speed of every kind against what such a car does (by its power, its drag and its tyres' rolling
//     resistance - not a speed cap),
//   - the handbrake: it locks the rear wheels and turns the car, it does not stop it like the brakes,
//   - a roll at speed: a car tripped at 100 km/h goes on rolling until the ground stops it,
//   - the steady bend's grip (the skid pad: tests/test_car_compare.cpp, the car built to the reference's measures).
// "[car_limits]": the numbers are printed, what must hold is checked. LIMITS_TRACE=1 prints a roll step by step.
#include "engine/cage_car.h"
#include "engine/car_damage.h"
#include "engine/tyre_brush.h"
#include "npc/car_handling.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

namespace {
constexpr float kDt = 1.0f / 120.0f;

// ---- the ground: a plane through the origin (normal n), and from x > kerb_x a kerb kerb_h higher
struct Ground : cage_car::World {
    glm::vec3 n{ 0.0f, 1.0f, 0.0f };
    float kerb_x = 1e9f, kerb_h = 0.0f;
    float base(float x, float z) const { return -(n.x * x + n.z * z) / n.y; }
    float height(float x, float z) const { return x > kerb_x ? base(x, z) + kerb_h : base(x, z); }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.contact_points_world()) {
            const float h = height(x.x, x.z);
            if (x.y - h > 0.03f * n.y) continue;
            cage_car::Contact c; c.p = x; c.friction = 0.5f;
            if (x.x > kerb_x && x.x - kerb_x < h - x.y) { c.n = glm::vec3(-1.0f, 0.0f, 0.0f); c.q = glm::vec3(kerb_x, x.y, x.z); }
            else { c.n = n; c.q = x - n * (glm::dot(x, n) - (x.x > kerb_x ? kerb_h * n.y : 0.0f)); }
            out.push_back(c);
        }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& nn) override {
        if (dir.y >= -1e-4f) return false;
        float tt = (from.y - height(from.x, from.z)) / -dir.y;
        for (int i = 0; i < 8; ++i) tt = (from.y - height(from.x + dir.x * tt, from.z + dir.z * tt)) / -dir.y;
        if (tt < 0.0f || tt > len) return false;
        t = tt; nn = n;
        return true;
    }
};

float json_num(const std::string& s, const char* key, float dflt) {
    const size_t i = s.find(std::string("\"") + key + "\"");
    if (i == std::string::npos) return dflt;
    const size_t c = s.find(':', i);
    return c == std::string::npos ? dflt : float(std::atof(s.c_str() + c + 1));
}

// ---- the game's kinds (jeep.cpp init_jeep: each kind's numbers, then HANDLING 2026-11-27, OFF-ROAD 2026-11-27 and THE
// CARS DRIVEN BY THEIR CAGE with npc/car_handling.h's row)
void kind_numbers(const std::string& k, PhysicsWorld::VehicleDesc& t) {
    if (k == "jeep") {
        t.com_height = 0.54f; t.front_weight = 0.52f; t.grip = 0.90f; t.drag = 0.75f; t.engine_torque = 210.0f; t.final_drive = 5.6f;
        t.engine_idle_rpm = 800.0f; t.torque_peak = 0.35f;
        t.shift_up_full = 0.90f; t.shift_up_easy = 0.50f; t.shift_down_easy = 0.26f; t.shift_down_full = 0.42f; t.shift_time = 0.35f;
    } else if (k == "sportscar") {
        t.mass = 1480.0f; t.com_height = 0.40f; t.front_weight = 0.42f; t.front_drive = 0.0f;
        t.gears = { 3.08f, 2.19f, 1.63f, 1.29f, 1.03f, 0.84f };
        t.engine_torque = 610.0f; t.engine_max_rpm = 9000.0f; t.final_drive = 4.2f; t.engine_idle_rpm = 1000.0f; t.engine_inertia = 0.20f; t.torque_peak = 0.68f;
        t.shift_up_full = 0.955f; t.shift_up_easy = 0.40f; t.shift_down_easy = 0.20f; t.shift_down_full = 0.45f; t.shift_time = 0.11f;
        t.suspension_rest = 0.20f; t.suspension_travel_up = 0.07f; t.suspension_travel_down = 0.08f; t.suspension_hz = 2.3f; t.suspension_damping = 0.62f; t.antiroll = 9000.0f;
        t.max_steer = 0.50f; t.brake_torque = 4200.0f; t.handbrake_torque = 6500.0f; t.grip = 1.30f; t.wheel_mass = 20.0f; t.downforce = 1.9f; t.drag = 0.45f;
    } else if (k == "saloon") {
        t.mass = 1750.0f; t.com_height = 0.52f; t.front_weight = 0.54f; t.front_drive = 0.30f;
        t.gears = { 3.50f, 2.10f, 1.45f, 1.10f, 0.90f, 0.74f };
        t.engine_torque = 285.0f; t.engine_max_rpm = 6500.0f; t.final_drive = 5.5f; t.engine_idle_rpm = 750.0f; t.engine_inertia = 0.30f; t.torque_peak = 0.60f;
        t.shift_up_full = 0.92f; t.shift_up_easy = 0.34f; t.shift_down_easy = 0.17f; t.shift_down_full = 0.42f; t.shift_time = 0.28f;
        t.suspension_rest = 0.24f; t.suspension_travel_up = 0.09f; t.suspension_travel_down = 0.10f; t.suspension_hz = 1.5f; t.suspension_damping = 0.58f; t.antiroll = 5500.0f;
        t.max_steer = 0.55f; t.brake_torque = 3400.0f; t.handbrake_torque = 5600.0f; t.grip = 1.08f; t.downforce = 0.35f; t.drag = 0.38f;
    } else if (k == "pickup") {
        t.mass = 2150.0f; t.com_height = 0.70f; t.front_weight = 0.57f; t.front_drive = 0.40f;
        t.gears = { 3.80f, 2.30f, 1.50f, 1.10f, 0.85f };
        t.engine_torque = 520.0f; t.engine_max_rpm = 4800.0f; t.final_drive = 3.9f; t.engine_idle_rpm = 650.0f; t.engine_inertia = 0.50f; t.torque_peak = 0.38f;
        t.shift_up_full = 0.90f; t.shift_up_easy = 0.46f; t.shift_down_easy = 0.24f; t.shift_down_full = 0.40f; t.shift_time = 0.40f;
        t.suspension_rest = 0.30f; t.suspension_travel_up = 0.13f; t.suspension_travel_down = 0.16f; t.suspension_hz = 1.5f; t.suspension_damping = 0.55f; t.antiroll = 3600.0f;
        t.max_steer = 0.56f; t.brake_torque = 3600.0f; t.handbrake_torque = 6200.0f; t.wheel_mass = 28.0f; t.grip = 0.97f; t.drag = 0.80f;
    } else if (k == "hatchback") {
        t.mass = 1250.0f; t.com_height = 0.50f; t.front_weight = 0.61f; t.front_drive = 1.0f;
        t.gears = { 3.60f, 2.10f, 1.45f, 1.10f, 0.89f, 0.75f };
        t.engine_torque = 330.0f; t.engine_max_rpm = 6600.0f; t.final_drive = 4.0f; t.engine_idle_rpm = 850.0f; t.engine_inertia = 0.22f; t.torque_peak = 0.55f;
        t.shift_up_full = 0.94f; t.shift_up_easy = 0.40f; t.shift_down_easy = 0.20f; t.shift_down_full = 0.45f; t.shift_time = 0.22f;
        t.suspension_rest = 0.22f; t.suspension_travel_up = 0.08f; t.suspension_travel_down = 0.09f; t.suspension_hz = 1.9f; t.suspension_damping = 0.60f; t.antiroll = 6500.0f;
        t.max_steer = 0.58f; t.brake_torque = 3000.0f; t.handbrake_torque = 5000.0f; t.grip = 1.12f; t.wheel_mass = 18.0f; t.downforce = 0.30f; t.drag = 0.36f;
    } else if (k == "estate") {
        t.mass = 1700.0f; t.com_height = 0.53f; t.front_weight = 0.55f; t.front_drive = 0.40f;
        t.gears = { 3.50f, 2.10f, 1.45f, 1.10f, 0.90f, 0.74f };
        t.engine_torque = 450.0f; t.engine_max_rpm = 6000.0f; t.final_drive = 3.4f; t.engine_idle_rpm = 700.0f; t.engine_inertia = 0.30f; t.torque_peak = 0.45f;
        t.shift_up_full = 0.92f; t.shift_up_easy = 0.36f; t.shift_down_easy = 0.18f; t.shift_down_full = 0.42f; t.shift_time = 0.30f;
        t.suspension_rest = 0.25f; t.suspension_travel_up = 0.09f; t.suspension_travel_down = 0.11f; t.suspension_hz = 1.45f; t.suspension_damping = 0.58f; t.antiroll = 5000.0f;
        t.max_steer = 0.55f; t.brake_torque = 3400.0f; t.handbrake_torque = 5600.0f; t.grip = 1.04f; t.downforce = 0.25f; t.drag = 0.36f;
    } else if (k == "suv") {
        t.mass = 2200.0f; t.com_height = 0.72f; t.front_weight = 0.55f; t.front_drive = 0.45f;
        t.gears = { 4.20f, 2.50f, 1.60f, 1.20f, 1.00f, 0.80f };
        t.engine_torque = 560.0f; t.engine_max_rpm = 5400.0f; t.final_drive = 3.7f; t.engine_idle_rpm = 700.0f; t.engine_inertia = 0.40f; t.torque_peak = 0.42f;
        t.shift_up_full = 0.90f; t.shift_up_easy = 0.44f; t.shift_down_easy = 0.22f; t.shift_down_full = 0.42f; t.shift_time = 0.32f;
        t.suspension_rest = 0.30f; t.suspension_travel_up = 0.12f; t.suspension_travel_down = 0.14f; t.suspension_hz = 1.4f; t.suspension_damping = 0.56f; t.antiroll = 6000.0f;
        t.max_steer = 0.55f; t.brake_torque = 3800.0f; t.handbrake_torque = 6000.0f; t.wheel_mass = 26.0f; t.grip = 1.0f; t.drag = 0.62f;
    } else if (k == "van") {
        t.mass = 2400.0f; t.com_height = 0.85f; t.front_weight = 0.50f; t.front_drive = 0.0f;
        t.gears = { 4.00f, 2.30f, 1.50f, 1.00f, 0.80f };
        t.engine_torque = 430.0f; t.engine_max_rpm = 4800.0f; t.final_drive = 4.1f; t.engine_idle_rpm = 650.0f; t.engine_inertia = 0.50f; t.torque_peak = 0.36f;
        t.shift_up_full = 0.88f; t.shift_up_easy = 0.48f; t.shift_down_easy = 0.26f; t.shift_down_full = 0.42f; t.shift_time = 0.45f;
        t.suspension_rest = 0.26f; t.suspension_travel_up = 0.11f; t.suspension_travel_down = 0.12f; t.suspension_hz = 1.6f; t.suspension_damping = 0.55f; t.antiroll = 4500.0f;
        t.max_steer = 0.58f; t.brake_torque = 3600.0f; t.handbrake_torque = 5500.0f; t.wheel_mass = 24.0f; t.grip = 0.92f; t.drag = 0.95f;
    } else if (k == "roadster") {
        t.mass = 1050.0f; t.com_height = 0.45f; t.front_weight = 0.50f; t.front_drive = 0.0f;
        t.gears = { 3.30f, 2.00f, 1.35f, 1.00f };
        t.engine_torque = 290.0f; t.engine_max_rpm = 6800.0f; t.final_drive = 3.9f; t.engine_idle_rpm = 800.0f; t.engine_inertia = 0.25f; t.torque_peak = 0.60f;
        t.shift_up_full = 0.94f; t.shift_up_easy = 0.45f; t.shift_down_easy = 0.22f; t.shift_down_full = 0.45f; t.shift_time = 0.35f;
        t.suspension_rest = 0.22f; t.suspension_travel_up = 0.09f; t.suspension_travel_down = 0.10f; t.suspension_hz = 1.5f; t.suspension_damping = 0.45f; t.antiroll = 3000.0f;
        t.max_steer = 0.55f; t.brake_torque = 2600.0f; t.handbrake_torque = 4200.0f; t.grip = 0.95f; t.wheel_mass = 16.0f; t.downforce = 0.0f; t.drag = 0.50f;
    } else if (k == "truck" || k == "tipper") {
        t.mass = 5200.0f; t.com_height = 1.05f; t.front_weight = 0.55f; t.front_drive = 0.50f;
        t.gears = { 6.00f, 3.50f, 2.10f, 1.40f, 1.00f };
        t.engine_torque = 430.0f; t.engine_max_rpm = 4400.0f; t.final_drive = 8.5f; t.engine_idle_rpm = 600.0f; t.engine_inertia = 0.90f; t.torque_peak = 0.35f;
        t.shift_up_full = 0.88f; t.shift_up_easy = 0.50f; t.shift_down_easy = 0.28f; t.shift_down_full = 0.42f; t.shift_time = 0.60f;
        t.suspension_rest = 0.35f; t.suspension_travel_up = 0.16f; t.suspension_travel_down = 0.18f; t.suspension_hz = 1.3f; t.suspension_damping = 0.50f; t.antiroll = 12000.0f;
        t.max_steer = 0.52f; t.brake_torque = 9000.0f; t.handbrake_torque = 12000.0f; t.wheel_mass = 70.0f; t.grip = 0.90f; t.drag = 1.40f;
        if (k == "tipper") {
            t.mass = 7500.0f; t.front_drive = 0.0f; t.gears = { 7.20f, 4.40f, 2.80f, 1.85f, 1.30f, 1.00f };
            t.engine_torque = 800.0f; t.engine_max_rpm = 2800.0f; t.engine_idle_rpm = 600.0f; t.final_drive = 5.6f; t.torque_peak = 0.45f; t.shift_time = 0.75f;
        }
    } else if (k == "muscle") {
        t.mass = 1620.0f; t.com_height = 0.50f; t.front_weight = 0.56f; t.front_drive = 0.0f;
        t.gears = { 2.20f, 1.64f, 1.28f, 1.00f };
        t.engine_torque = 490.0f; t.engine_max_rpm = 6000.0f; t.final_drive = 2.90f; t.engine_idle_rpm = 750.0f; t.engine_inertia = 0.34f; t.torque_peak = 0.50f;
        t.shift_up_full = 0.93f; t.shift_up_easy = 0.42f; t.shift_down_easy = 0.20f; t.shift_down_full = 0.42f; t.shift_time = 0.30f;
        t.suspension_rest = 0.24f; t.suspension_travel_up = 0.09f; t.suspension_travel_down = 0.10f; t.suspension_hz = 1.55f; t.suspension_damping = 0.50f; t.antiroll = 3800.0f;
        t.max_steer = 0.56f; t.brake_torque = 3000.0f; t.handbrake_torque = 6000.0f; t.grip = 1.00f; t.wheel_mass = 24.0f; t.downforce = 0.10f; t.drag = 0.58f;
    } else if (k == "banger") {
        t.mass = 1380.0f; t.com_height = 0.55f; t.front_weight = 0.53f; t.front_drive = 0.0f;
        t.gears = { 2.64f, 1.75f, 1.30f, 1.00f };
        t.engine_torque = 280.0f; t.engine_max_rpm = 6200.0f; t.final_drive = 4.10f; t.engine_idle_rpm = 850.0f; t.engine_inertia = 0.28f; t.torque_peak = 0.55f;
        t.shift_up_full = 0.95f; t.shift_up_easy = 0.45f; t.shift_down_easy = 0.22f; t.shift_down_full = 0.45f; t.shift_time = 0.22f;
        t.suspension_rest = 0.28f; t.suspension_travel_up = 0.15f; t.suspension_travel_down = 0.10f; t.suspension_hz = 1.35f; t.suspension_damping = 0.46f; t.antiroll = 3000.0f;
        t.max_steer = 0.60f; t.brake_torque = 3200.0f; t.handbrake_torque = 7500.0f; t.grip = 1.00f; t.wheel_mass = 20.0f; t.downforce = 0.0f; t.drag = 0.55f;
    }
}

struct Built { cage_car::Params p; std::string kind; float track = 1.6f, wheelbase = 2.8f; };
Built game_car(const std::string& k) {
    Built B; B.kind = k;
    std::vector<glm::vec3> pts;
    {
        std::ifstream m("assets/" + k + "/body.mesh");
        std::string line;
        while (std::getline(m, line)) {
            if (line.empty() || line[0] == 'm') continue;
            glm::vec3 v; if (std::sscanf(line.c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3) pts.push_back(v);
        }
    }
    std::string js;
    { std::ifstream j("assets/" + k + "/" + (k == "jeep" ? "jeep.json" : "car.json")); std::stringstream ss; ss << j.rdbuf(); js = ss.str(); }
    REQUIRE(pts.size() > 100);
    glm::vec3 lo = pts[0], hi = pts[0];
    for (const glm::vec3& v : pts) { lo = glm::min(lo, v); hi = glm::max(hi, v); }
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), lo, hi);
    cage_car::Params& p = B.p;
    p.nodes = cage.rest;
    for (const auto& b : cage.beams) p.beams.push_back({ b.a, b.b });
    PhysicsWorld::VehicleDesc& t = p.d;
    kind_numbers(k, t);
    // HANDLING 2026-11-27
    t.gravity = 14.2f; t.suspension_hz *= 1.12f; t.suspension_damping = std::min(t.suspension_damping + 0.06f, 0.75f); t.grip *= 1.06f; t.engine_inertia *= 0.80f;
    const float R = json_num(js, "wheel_radius", 0.34f);
    B.track = json_num(js, "track", 1.6f); B.wheelbase = json_num(js, "wheelbase", 2.8f);
    t.wheel_radius = R; t.wheel_width = json_num(js, "wheel_width", 0.25f);
    t.wheel_pos[0] = { -0.5f * B.track, R, -0.5f * B.wheelbase }; t.wheel_pos[1] = { 0.5f * B.track, R, -0.5f * B.wheelbase };
    t.wheel_pos[2] = { -0.5f * B.track, R, 0.5f * B.wheelbase };  t.wheel_pos[3] = { 0.5f * B.track, R, 0.5f * B.wheelbase };
    // OFF-ROAD 2026-11-27
    const bool off = k == "jeep" || k == "pickup" || k == "suv" || k == "truck";
    t.bump_stop = 1.0f; t.load_sensitivity = 0.10f; t.air_control = 0.3f;
    if (off) {
        t.long_travel = true; t.suspension_hz *= 0.75f; t.suspension_damping = 0.42f;
        t.suspension_travel_up = std::max(t.suspension_travel_up, 0.62f * R); t.suspension_travel_down = 0.22f * R;
        t.suspension_rest = std::max(t.suspension_rest, t.suspension_travel_up + 0.06f);
        t.antiroll *= 0.45f; t.wheel_mass *= 1.3f; t.flat_slide = 1.0f; t.air_control = 1.0f;
    } else {
        t.suspension_travel_up *= 1.25f; t.suspension_rest = std::max(t.suspension_rest, t.suspension_travel_up + 0.04f);
    }
    // THE CARS DRIVEN BY THEIR CAGE
    const npc::CarHandling* hd = npc::car_handling(k.c_str());
    REQUIRE(hd != nullptr);
    p.chassis_k = t.chassis_k = hd->chassis_k; p.chassis_damp = t.chassis_damp = hd->chassis_damp;
    t.suspension_hz = hd->spring_hz; t.suspension_damping = hd->damping;
    t.suspension_travel_up = hd->travel_up * R; t.suspension_travel_down = hd->travel_down * R; t.long_travel = hd->long_travel;
    t.suspension_rest = std::max(t.suspension_rest, t.suspension_travel_up + 0.06f);
    t.antiroll = hd->antiroll; t.com_height = hd->com_height; t.front_weight = hd->front_weight;
    t.slide_drop = hd->slide_drop; t.damping_speed = hd->damping_speed; t.tyre_node_speed = hd->tyre_node_speed; t.locked_diff = hd->locked_diff;
    t.stability = tyre::kind_stability(k.c_str());
    t.tyre_model = 1;
    return B;
}

// ---- a run: the car on the ground, the game's driver layer for the throttle (jeep_tick's traction control)
struct Run {
    cage_car::Car car;
    Ground world;
    Built B;
    float t = 0.0f, tc = 1.0f;
    void init(const std::string& k, glm::mat4 pose = glm::mat4(1.0f)) { B = game_car(k); car.init(B.p, pose); for (int i = 0; i < 120; ++i) car.step(kDt, world); t = 0.0f; }
    glm::vec3 fwd() const { return -car.rotation()[2]; }
    float speed() const { return glm::length(car.velocity()); }
    float v_fwd() const { return glm::dot(car.velocity(), fwd()); }
    float yaw_rate() const { return glm::dot(car.angular_velocity(), car.rotation()[1]); }
    float heading() const { const glm::vec3 f = fwd(); return std::atan2(f.x, -f.z); }
    float slip_deg() const { return glm::degrees(std::atan2(glm::dot(car.velocity(), car.rotation()[0]), std::max(std::abs(v_fwd()), 0.5f))); }
    void drive(float throttle, float right, float brake, float hand) {
        const auto& d = B.p.d;
        float slip = 0.0f;
        const float vf = v_fwd();
        for (int w = 0; w < 4; ++w)
            if (car.wheel(w).contact && (w >= 2 ? d.front_drive < 0.95f : d.front_drive > 0.05f))
                slip = std::max(slip, (std::abs(car.wheel(w).spin) * d.wheel_radius - std::abs(vf)) / std::max(std::abs(vf), 3.0f));
        const float cut = (hand > 0.5f || speed() < 4.0f) ? 1.0f : std::clamp(1.0f - (slip - 0.22f) * 2.2f, 0.40f, 1.0f);
        tc += (cut - tc) * std::min(1.0f, kDt * (cut < tc ? 30.0f : 6.0f));
        car.input(throttle * tc, right, brake, hand, throttle);
        car.step(kDt, world);
        t += kDt;
    }
    void straight(float throttle, float brake = 0.0f, float hand = 0.0f) {
        const float h = heading();
        drive(throttle, std::clamp(-1.5f * h + 0.3f * yaw_rate(), -0.15f, 0.15f), brake, hand);
    }
    void reach(float v) { const float t0 = t; while (v_fwd() < v && t - t0 < 60.0f) straight(1.0f); }
};

// ---- the top speed: full throttle on the flat until it gains nothing for 6 s; 0-100 on the way
struct Top { float t100 = -1.0f, top = 0.0f; };
Top top_speed(const std::string& k) {
    Run S; S.init(k);
    Top r;
    float best = 0.0f, gain_t = 0.0f;
    while (S.t < 120.0f) {
        S.straight(1.0f);
        const float kmh = S.v_fwd() * 3.6f;
        if (r.t100 < 0.0f && kmh >= 100.0f) r.t100 = S.t;
        if (kmh > best + 0.2f) { best = kmh; gain_t = S.t; }
        if (S.t - gain_t > 6.0f) break;
    }
    r.top = best;
    return r;
}
}  // namespace

TEST_CASE("every kind's top speed and 0-100 on a flat road", "[car_limits][car_top]") {
    // (the top speeds and the pull the owner asked for, 2026-12-05. The top speed comes from the gearing, the air's drag
    //  and the tyres' rolling resistance: an engine that runs out of revs in top gear, or out of power against the air
    //  and the tyres - never a cap. The engines keep a power such a car has (the saloon's 150 kW, the lorry's 136); the
    //  final drive is what sets where the revs run out. Before: the saloon's 212 kW against the air alone, 287 km/h;
    //  the first try cut the torque instead and the cars were slow off the line - the saloon 11.5 s, the lorry 56.)
    struct Want { const char* kind; float lo, hi, t_lo, t_hi; };
    const Want kinds[] = { { "saloon", 190, 210, 7.6f, 9.0f }, { "jeep", 115, 135, 11.5f, 14.5f }, { "banger", 165, 185, 6.8f, 8.0f },
                           { "muscle", 235, 265, 4.8f, 6.2f }, { "sportscar", 0, 999, 0, 99 }, { "hatchback", 0, 999, 0, 99 },
                           { "estate", 0, 999, 0, 99 }, { "suv", 0, 999, 0, 99 }, { "pickup", 0, 999, 0, 99 }, { "van", 0, 999, 0, 99 },
                           { "roadster", 0, 999, 0, 99 }, { "truck", 90, 115, 24.0f, 36.0f }, { "tipper", 90, 115, 24.0f, 36.0f } };
    std::printf("\n[car_limits] kind        0-100 s   top km/h   engine kW (peak)   drag (rho/2 CdA)\n");
    for (const Want& w : kinds) {
        const Top r = top_speed(w.kind);
        PhysicsWorld::VehicleDesc t; kind_numbers(w.kind, t);
        float kw = 0.0f;
        for (int i = 1; i <= 100; ++i) {
            const float x = 0.01f * float(i), pk = std::clamp(t.torque_peak, 0.15f, 0.85f);
            const float xs[4] = { 0.0f, pk, pk + (1.0f - pk) * 0.6f, 1.0f }, ys[4] = { 0.80f - 0.23f * pk, 1.0f, 0.93f, 0.60f + 0.28f * (pk - 0.35f) / 0.5f };
            float y = ys[3];
            for (int j = 0; j < 3; ++j) if (x <= xs[j + 1]) { y = ys[j] + (ys[j + 1] - ys[j]) * (x - xs[j]) / std::max(xs[j + 1] - xs[j], 1e-4f); break; }
            kw = std::max(kw, y * t.engine_torque * x * t.engine_max_rpm * 6.2831853f / 60.0f / 1000.0f);
        }
        std::printf("[car_limits] %-10s  %6.2f   %6.1f     %6.0f             %5.2f\n", w.kind, double(r.t100), double(r.top), double(kw), double(t.drag));
        CHECK(r.top >= w.lo);
        CHECK(r.top <= w.hi);
        CHECK(r.t100 >= w.t_lo);
        CHECK(r.t100 <= w.t_hi);
        if (std::string(w.kind) == "saloon") { CHECK(kw >= 145.0f); CHECK(kw <= 175.0f); }      // (a saloon's power, not a cut one)
    }
}

namespace {
// ---- the handbrake: straight from 80 km/h for 1 s (against the brake pedal), and a handbrake turn at 70 (the wheel to
// 0.6 of its lock for 0.9 s, the handbrake from 0.3 s to 0.9 s, then straight on; 2 s in all - against the same turn
// without the handbrake)
struct Hand { float brake_g = 0, hand_g = 0, rear_straight = 1, after = 0, turned = 0, turned0 = 0, slip = 0, inner = 1, end = 0, end0 = 0; };
Hand handbrake(const char* k) {
    Hand r;
    for (int m = 0; m < 2; ++m) {
        Run S; S.init(k);
        S.reach(82.0f / 3.6f);
        while (S.v_fwd() > 80.0f / 3.6f) S.straight(0.0f);
        const float v0 = S.speed(), t0 = S.t;
        while (S.t - t0 < 1.0f) {
            S.straight(0.0f, m == 0 ? 1.0f : 0.0f, m == 1 ? 1.0f : 0.0f);
            if (m == 1 && S.t - t0 > 0.5f) r.rear_straight = std::min(r.rear_straight, 0.5f * (std::abs(S.car.wheel(2).spin) + std::abs(S.car.wheel(3).spin)) * S.B.p.d.wheel_radius / std::max(S.v_fwd(), 1.0f));
        }
        (m == 0 ? r.brake_g : r.hand_g) = (v0 - S.speed()) / 1.0f / 9.81f;
        if (m == 1) { const float t1 = S.t; while (S.t - t1 < 1.0f) S.straight(0.0f); r.after = S.speed() * 3.6f; }
    }
    for (int m = 0; m < 2; ++m) {      // (m 0: without the handbrake)
        Run S; S.init(k);
        S.reach(70.0f / 3.6f);
        const float t0 = S.t;
        float hp = S.heading(), turned = 0.0f;
        while (S.t - t0 < 2.0f) {
            const bool pulled = m == 1 && S.t - t0 > 0.3f && S.t - t0 < 0.9f;
            S.drive(0.0f, S.t - t0 < 0.9f ? 0.6f : 0.0f, 0.0f, pulled ? 1.0f : 0.0f);
            turned += glm::degrees(std::abs(std::remainder(S.heading() - hp, 6.2831853f))); hp = S.heading();
            if (m == 1) r.slip = std::max(r.slip, std::abs(S.slip_deg()));
            if (pulled && S.t - t0 > 0.5f) r.inner = std::min(r.inner, std::abs(S.car.wheel(3).spin) * S.B.p.d.wheel_radius / std::max(S.speed(), 1.0f));
        }
        (m == 0 ? r.turned0 : r.turned) = turned;
        (m == 0 ? r.end0 : r.end) = S.speed() * 3.6f;
    }
    return r;
}
}  // namespace

TEST_CASE("the handbrake locks the rear wheels and turns the car; it does not stop it as the brakes do", "[car_limits][car_hand]") {
    std::printf("\n[car_limits] kind        straight 80 km/h, 1 s: brake g  handbrake g  rear spin  km/h 1 s after | handbrake turn at 70: turned deg (none)  slip deg  inner rear spin  end km/h (none)\n");
    for (const char* k : { "saloon", "banger", "muscle", "jeep", "hatchback", "sportscar", "pickup", "van" }) {
        const Hand r = handbrake(k);
        std::printf("[car_limits] %-10s                          %5.2f     %5.2f       %5.2f      %5.1f      |                       %5.1f (%5.1f)  %5.1f       %5.2f        %5.1f (%5.1f)\n", k,
                    double(r.brake_g), double(r.hand_g), double(r.rear_straight), double(r.after), double(r.turned), double(r.turned0), double(r.slip), double(r.inner), double(r.end), double(r.end0));
        // (VIBE_OLD_HANDBRAKE=1: the saloon's 5600 Nm - 3.7 times what locks a rear wheel - and the jeep's locked centre made
        //  the handbrake the full brake, and a handbrake turn spun the car down to a crawl)
        CHECK(r.hand_g < 0.6f * r.brake_g);         // (the rear axle alone: never the brakes' deceleration)
        CHECK(r.inner < 0.5f);                      // (in the turn the inner rear wheel locks - on a locked rear axle it drags)
        CHECK(r.turned > r.turned0 + 10.0f);        // (it turns the car further than the wheel alone ...)
        CHECK(r.end > 0.45f * r.end0);              // (... and does not stop it)
    }
}

namespace {
// ---- a roll: the car sliding sideways (to its right, +x) at `kmh`, tripped by a kerb `h` high, or (roll_rate) thrown
// rolling; on the flat or on ground falling away across (slope_deg: down toward +x)
struct Roll { float turns = 0.0f, slid = 0.0f, rest_s = 0.0f, up_end = 1.0f; bool finite = true; };
Roll roll(const std::string& k, float kmh, float h, float roll_rate, float slope_deg, bool trace = false) {
    Roll r;
    Run S;
    const float a = glm::radians(slope_deg);
    S.world.n = glm::vec3(std::sin(a), std::cos(a), 0.0f);
    S.init(k, glm::rotate(glm::mat4(1.0f), -a, glm::vec3(0.0f, 0.0f, 1.0f)));
    if (h > 0.0f) { S.world.kerb_x = 0.5f * S.B.track + 0.3f; S.world.kerb_h = h; }
    const float M = S.B.p.d.mass;
    S.car.impulse(glm::vec3(std::cos(a), -std::sin(a), 0.0f) * (kmh / 3.6f) * M, S.car.com());
    if (roll_rate != 0.0f) { S.car.angular_impulse(S.car.inertia() * (S.fwd() * roll_rate)); S.car.impulse(glm::vec3(0.0f, 2.5f, 0.0f) * M, S.car.com()); }
    const glm::vec3 p0 = S.car.com();
    float ang = 0.0f;
    for (int i = 0; i < 120 * 30; ++i) {
        S.car.input(0.0f, 0.0f, S.t > 1.0f ? 1.0f : 0.0f, 0.0f, 0.0f);
        S.car.step(kDt, S.world); S.t += kDt;
        const float rr = glm::dot(S.car.angular_velocity(), S.fwd());
        ang += rr * kDt;
        if (trace && (i % 6) == 0) {
            int wc = 0; for (int w = 0; w < 4; ++w) wc += S.car.wheel(w).contact ? 1 : 0;
            std::printf("[roll] t %5.2f  roll %7.1f deg  rate %6.2f  v %5.2f (x %6.2f y %6.2f)  com y %5.2f  body %2zu  wheels %d\n", double(S.t), double(glm::degrees(ang)), double(rr),
                        double(S.speed()), double(S.car.velocity().x), double(S.car.velocity().y), double(S.car.com().y - S.world.base(S.car.com().x, S.car.com().z)), S.car.body_contacts(), wc);
        }
        r.finite = r.finite && S.car.finite();
        r.rest_s = S.t;
        if (S.t > 1.0f && S.speed() < 0.3f && glm::length(S.car.angular_velocity()) < 0.2f) break;
    }
    r.turns = std::abs(ang) / 6.2831853f;
    r.slid = glm::distance(S.car.com(), p0);
    r.up_end = S.car.rotation()[1].y;
    return r;
}
}  // namespace

TEST_CASE("a car tripped at speed goes on rolling until the ground stops it", "[car_limits][car_roll]") {
    // (VIBE_OLD_OUTLINE=1, the cage's corners only - a box in section: the saloon thrown at 60 stopped on its roof after
    //  0.56 of a turn, the jeep after 0.26; the matched car of the comparison bench 0.51 against the reference's 2.2)
    const bool trace = std::getenv("LIMITS_TRACE") != nullptr;
    std::printf("\n[car_limits] kind        what                                   turns   slid m   at rest s   ends up\n");
    for (const char* k : { "saloon", "banger", "jeep", "van" }) {
        struct Case { const char* what; float kmh, h, rr, slope; };
        const Case cs[] = { { "kerb 15 cm at 100 km/h, flat", 100.0f, 0.15f, 0.0f, 0.0f }, { "thrown rolling 5 rad/s at 60, flat", 60.0f, 0.0f, 5.0f, 0.0f },
                            { "thrown rolling 5 rad/s at 100, flat", 100.0f, 0.0f, 5.0f, 0.0f }, { "thrown rolling 5 rad/s at 60, 15 deg down", 60.0f, 0.0f, 5.0f, 15.0f } };
        for (int i = 0; i < 4; ++i) {
            const Case& c = cs[i];
            if (trace) std::printf("[roll] ---- %s %s\n", k, c.what);
            const Roll r = roll(k, c.kmh, c.h, c.rr, c.slope, trace && std::string(k) == "saloon");
            std::printf("[car_limits] %-10s  %-38s %5.2f   %5.1f    %5.1f      %+.2f\n", k, c.what, double(r.turns), double(r.slid), double(r.rest_s), double(r.up_end));
            CHECK(r.finite);
            if (i == 0) CHECK(r.turns > 1.5f);                                    // (a hard trip at 100: more than one and a half turns)
            if (i > 0 && std::string(k) != "jeep") CHECK(r.turns > 0.9f);         // (thrown: over the roof and back to its wheels at least -
            //  not stopped on its roof; the jeep, tall and narrow-roofed with wide arches, falls back from its side)
        }
    }
}

TEST_CASE("the round outline: belt line and crowned roof follow the cage", "[car_limits][car_roll]") {
    const Built B = game_car("saloon");
    const std::vector<glm::vec3>& n = B.p.nodes;
    REQUIRE(n.size() % 4 == 0);
    const std::vector<cage_car::OutlinePoint> ol = cage_car::outline(n);
    const std::vector<glm::vec3> op = cage_car::outline_points(n);
    CHECK(op.size() == n.size() + ol.size());
    CHECK(ol.size() % 5 == 0); CHECK(ol.size() >= 10);       // (five a cabin station: belt either side, three over the roof)
    for (size_t i = 0; i < ol.size(); ++i) {
        const glm::vec3* q = &n[size_t(4 * ol[i].station)];
        const glm::vec3 p = op[n.size() + i];
        CHECK(p.z == Catch::Approx(q[0].z).margin(1e-4));
        if (i % 5 < 2) {                                   // a belt point (each station: two belt points, then three over the roof): out at the lower corner's width, between sill and roof
            const int sd = p.x < 0.0f ? 0 : 1;
            CHECK(p.x == Catch::Approx(q[sd].x).margin(1e-4));
            CHECK(p.y > q[sd].y); CHECK(p.y < q[2 + sd].y);
        } else {                                            // the roof's crown: over the line between the roof's corners
            CHECK(p.y > std::min(q[2].y, q[3].y));
            CHECK(p.y < std::max(q[2].y, q[3].y) + 0.05f);
        }
    }
    // the car carries them with its body: after a turn on its side they are where the frame puts them
    cage_car::Car car;
    const glm::mat4 pose = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 2.0f, -1.0f)) * glm::rotate(glm::mat4(1.0f), 1.2f, glm::vec3(0.0f, 0.0f, 1.0f));
    car.init(B.p, pose);
    const std::vector<glm::vec3> w = car.contact_points_world();
    REQUIRE(w.size() == op.size());
    // (the same shape: every distance between two points as built)
    for (size_t i = 0; i + 7 < w.size(); i += 7) CHECK(glm::distance(w[i], w[i + 7]) == Catch::Approx(glm::distance(op[i], op[i + 7])).margin(2e-3));
}
