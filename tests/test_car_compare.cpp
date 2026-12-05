// THE CAR COMPARISON (2026-12-04): the cage-driven car (src/engine/cage_car.h) put through the driving tests of
// tests/car_compare_drive.h - straight line, brakes, the steady circle, a steering step and sine, a key left-right,
// lifting off and braking in a bend, the foot down on the lock, the handbrake, a slope, and the crashes (walls, a
// kerb met sideways, a roll begun) - so that its numbers can be laid beside another car model's driven the same way
// (the reference game's car model, studied outside this tree). Two cars:
//   - "vm": a car built to the reference car's physical numbers - 1738 kg (1550 body + four 47 kg wheels), centre of
//     mass 0.36 m up and 54.4 % on the front axle, 2.75 m wheelbase, 1.55 m track, 0.32 m tyres, 742 Nm at 3200 rpm
//     and 319 kW at 4600 to a red line of 5000, four gears (2.95 1.80 1.35 1.00, final 3.25), rear drive through a
//     locked differential, springs 34 / 29 kN/m, an anti-roll bar of 20 kN/m at the front, brakes 3550 Nm a front
//     wheel, the steering 37.5 degrees at full lock - all else by the game's own rules (its gravity, its tyre, its
//     steering layer, its traction control);
//   - "vs": the saloon as it ships (jeep.cpp init_jeep + npc/car_handling.h, its own cage from its model).
// Each on the tyre the cars drive on ("old") and on the brush tyre ("brush"). Hidden from the default run ("[.]"): it
// is a bench of some minutes. CMP_CARS=vm_old,vs_brush picks cars; CMP_WHAT=pad,step picks groups (car_compare_drive.h).
#include "car_compare_drive.h"

#include "engine/cage_car.h"
#include "engine/car_damage.h"
#include "engine/tyre_brush.h"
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
// ---- the world: a plane through the origin (a slope), a kerb, a wall
struct CmpWorld : cage_car::World {
    glm::vec3 n{ 0.0f, 1.0f, 0.0f };
    bool kerb = false; float kerb_x = 1e9f, kerb_h = 0.15f;          // (world x > kerb_x: kerb_h high)
    bool wall = false; glm::vec3 wp{ 0.0f }, wn{ 0.0f, 0.0f, 1.0f };
    float base(float x, float z) const { return -(n.x * x + n.z * z) / n.y; }
    float height(float x, float z) const { return kerb && x > kerb_x ? kerb_h : base(x, z); }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.contact_points_world()) {
            if (kerb && x.x > kerb_x && x.y < kerb_h + 0.03f) {
                cage_car::Contact c; c.p = x; c.friction = 0.5f;
                if (x.x - kerb_x < kerb_h - x.y) { c.n = glm::vec3(-1.0f, 0.0f, 0.0f); c.q = glm::vec3(kerb_x, x.y, x.z); }
                else { c.n = glm::vec3(0.0f, 1.0f, 0.0f); c.q = glm::vec3(x.x, kerb_h, x.z); }
                out.push_back(c);
            } else if (!(kerb && x.x > kerb_x)) {
                const float h = glm::dot(x, n);
                if (h < 0.03f) { cage_car::Contact c; c.p = x; c.q = x - n * h; c.n = n; c.friction = 0.5f; out.push_back(c); }
            }
            if (wall) {
                const float d = glm::dot(x - wp, wn);
                if (d < 0.03f) { cage_car::Contact c; c.p = x; c.q = x - wn * d; c.n = wn; c.friction = 0.5f; c.ground = false; out.push_back(c); }
            }
        }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& nn) override {
        // (a ray along the car's down: onto the kerb's top where it stands over it, else onto the plane)
        if (kerb) {
            if (dir.y >= -1e-4f) return false;
            float tt = (from.y - height(from.x, from.z)) / -dir.y;
            for (int i = 0; i < 6; ++i) tt = (from.y - height(from.x + dir.x * tt, from.z + dir.z * tt)) / -dir.y;
            if (tt < 0.0f || tt > len) return false;
            const glm::vec3 p = from + dir * tt;
            t = tt; nn = p.x > kerb_x ? glm::vec3(0.0f, 1.0f, 0.0f) : n;
            return true;
        }
        const float dn = glm::dot(dir, n), h = glm::dot(from, n);
        if (dn >= -1e-4f || h < 0.0f) return false;
        t = h / -dn; nn = n;
        return t <= len;
    }
};

float json_num(const std::string& s, const char* key, float dflt) {
    const size_t i = s.find(std::string("\"") + key + "\"");
    if (i == std::string::npos) return dflt;
    const size_t c = s.find(':', i);
    return c == std::string::npos ? dflt : float(std::atof(s.c_str() + c + 1));
}

// ---- the two cars
cage_car::Params matched_car(int tyre_model) {
    cage_car::Params p;
    std::vector<glm::vec3> pts;
    for (int i = 0; i <= 10; ++i) for (int j = 0; j <= 6; ++j) for (int k = 0; k <= 22; ++k)
        if (i == 0 || i == 10 || j == 0 || j == 6 || k == 0 || k == 22)
            pts.push_back({ -0.9f + 0.18f * float(i), 0.18f + (1.42f - 0.18f) / 6.0f * float(j), -2.35f + 4.7f / 22.0f * float(k) });
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), { -0.9f, 0.18f, -2.35f }, { 0.9f, 1.42f, 2.35f });
    p.nodes = cage.rest;
    for (const auto& b : cage.beams) p.beams.push_back({ b.a, b.b });
    p.chassis_k = 2.0e7f; p.chassis_damp = 40.0f;
    p.antiroll_rear = 0.0f; p.brake_rear = 950.0f / 3550.0f;      // (the reference car: no bar at the rear; 950 Nm a rear wheel to 3550 a front one)
    auto& d = p.d;
    d.gravity = 14.2f; d.bump_stop = 1.0f;
    const float R = 0.3215f;
    d.wheel_pos[0] = { -0.775f, R, -1.375f }; d.wheel_pos[1] = { 0.775f, R, -1.375f };
    d.wheel_pos[2] = { -0.775f, R, 1.375f };  d.wheel_pos[3] = { 0.775f, R, 1.375f };
    d.wheel_radius = R; d.wheel_width = 0.255f;
    d.wheel_mass = 15.5f;                                     // (only the wheel's spin inertia comes of it here: 0.8 kg m2)
    d.mass = 1738.0f; d.com_height = 0.36f; d.front_weight = 0.544f; d.front_drive = 0.0f; d.locked_diff = true;
    d.gears = { 2.95f, 1.80f, 1.35f, 1.00f }; d.final_drive = 3.25f;
    d.engine_torque = 748.0f; d.engine_max_rpm = 5100.0f; d.engine_idle_rpm = 1000.0f; d.engine_inertia = 0.58f; d.torque_peak = 3200.0f / 5100.0f;
    d.shift_up_full = 0.97f; d.shift_up_easy = 0.97f; d.shift_down_easy = 0.40f; d.shift_down_full = 0.50f; d.shift_time = 0.10f;
    // (springs in N/m as the reference car's - 34 / 29 kN/m: the game's rule sizes them from the frequency under its own
    //  gravity, so 1.12 Hz here is 1.35 Hz under 14.2 m/s2 on 473 kg a front wheel)
    d.suspension_hz = 1.12f; d.suspension_damping = 0.45f; d.antiroll = 10000.0f;
    d.suspension_travel_up = 0.15f; d.suspension_travel_down = 0.10f; d.suspension_rest = 0.25f;
    d.max_steer = 0.6545f;
    d.brake_torque = 3550.0f; d.handbrake_torque = 950.0f;
    // (the peak grip of the reference's tyre at a wheel's load, 1.39 of the load; it loses little of it with more load
    //  and little sliding: load_sensitivity 0.03, slide_drop 0.05)
    d.grip = 1.39f / 1.08f; d.load_sensitivity = 0.03f; d.slide_drop = 0.05f;
    d.drag = 0.283f; d.downforce = 0.0f;
    d.stability = 1.0f;
    d.tyre_model = tyre_model;
    return p;
}
cage_car::Params shipped_saloon(int tyre_model) {
    std::vector<glm::vec3> pts;
    {
        std::ifstream m("assets/saloon/body.mesh");
        std::string line;
        while (std::getline(m, line)) {
            if (line.empty() || line[0] == 'm') continue;
            glm::vec3 v; if (std::sscanf(line.c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3) pts.push_back(v);
        }
    }
    std::string js;
    { std::ifstream j("assets/saloon/car.json"); std::stringstream ss; ss << j.rdbuf(); js = ss.str(); }
    REQUIRE(pts.size() > 100);
    glm::vec3 lo = pts[0], hi = pts[0];
    for (const glm::vec3& v : pts) { lo = glm::min(lo, v); hi = glm::max(hi, v); }
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), lo, hi);
    cage_car::Params p;
    p.nodes = cage.rest;
    for (const auto& b : cage.beams) p.beams.push_back({ b.a, b.b });
    const npc::CarHandling* hd = npc::car_handling("saloon");
    REQUIRE(hd != nullptr);
    auto& t = p.d;
    // jeep.cpp init_jeep: the saloon's numbers ...
    t.mass = 1750.0f; t.com_height = 0.52f; t.front_weight = 0.54f; t.front_drive = 0.30f;
    t.gears = { 3.50f, 2.10f, 1.45f, 1.10f, 0.90f, 0.74f };
    t.engine_torque = 285.0f; t.engine_max_rpm = 6500.0f; t.final_drive = 5.5f;
    t.engine_idle_rpm = 750.0f; t.engine_inertia = 0.30f; t.torque_peak = 0.60f;
    t.shift_up_full = 0.92f; t.shift_up_easy = 0.34f; t.shift_down_easy = 0.17f; t.shift_down_full = 0.42f; t.shift_time = 0.28f;
    t.suspension_rest = 0.24f; t.suspension_travel_up = 0.09f; t.suspension_travel_down = 0.10f;
    t.suspension_hz = 1.5f; t.suspension_damping = 0.58f; t.antiroll = 5500.0f;
    t.max_steer = 0.55f; t.brake_torque = 3400.0f; t.handbrake_torque = 5600.0f;
    t.grip = 1.08f; t.downforce = 0.35f; t.drag = 0.38f;
    // ... HANDLING 2026-11-27 for every kind, OFF-ROAD 2026-11-27 (a road car), THE CARS DRIVEN BY THEIR CAGE
    t.gravity = 14.2f; t.suspension_damping = std::min(t.suspension_damping + 0.06f, 0.75f); t.grip *= 1.06f; t.engine_inertia *= 0.80f;
    t.bump_stop = 1.0f; t.load_sensitivity = 0.10f; t.air_control = 0.3f;
    const float R = json_num(js, "wheel_radius", 0.34f), track = json_num(js, "track", 1.6f), wb = json_num(js, "wheelbase", 2.9f);
    t.wheel_radius = R;
    t.wheel_pos[0] = { -0.5f * track, R, -0.5f * wb }; t.wheel_pos[1] = { 0.5f * track, R, -0.5f * wb };
    t.wheel_pos[2] = { -0.5f * track, R, 0.5f * wb };  t.wheel_pos[3] = { 0.5f * track, R, 0.5f * wb };
    p.chassis_k = t.chassis_k = hd->chassis_k; p.chassis_damp = t.chassis_damp = hd->chassis_damp;
    t.suspension_hz = hd->spring_hz; t.suspension_damping = hd->damping;
    t.suspension_travel_up = hd->travel_up * R; t.suspension_travel_down = hd->travel_down * R; t.long_travel = hd->long_travel;
    t.suspension_rest = std::max(t.suspension_rest, t.suspension_travel_up + 0.06f);
    t.antiroll = hd->antiroll; t.com_height = hd->com_height; t.front_weight = hd->front_weight;
    t.slide_drop = hd->slide_drop; t.damping_speed = hd->damping_speed; t.tyre_node_speed = hd->tyre_node_speed; t.locked_diff = hd->locked_diff;
    t.stability = tyre::kind_stability("saloon");
    t.tyre_model = tyre_model;
    return p;
}

// ---- the plant: the car, the game's driver layer between the keys and the car (jeep.cpp jeep_tick: the steering's
// lock and rates for a key, the traction control), the ground under its wheels
class VibePlant : public carcmp::Plant {
public:
    bool matched = true; int tyre_model = 0;
    cage_car::Car car;
    CmpWorld world;
    cage_car::Params P;
    carcmp::Setup su;
    float t = 0.0f, steer = 0.0f, held = 0.0f, tc = 1.0f;
    glm::vec3 c_local{ 0.0f };
    float hl = 2.3f, hw = 0.9f;
    static constexpr float kDt = 1.0f / 120.0f;
    void reset(const carcmp::Setup& s) override {
        su = s;
        P = matched ? matched_car(tyre_model) : shipped_saloon(tyre_model);
        if (!s.aids) { P.d.stability = 0.0f; P.abs = 0.0f; }
        world = CmpWorld{};
        const float a = float(s.slope_deg * carcmp::kPi / 180.0);
        glm::mat4 pose(1.0f);
        if (s.slope_deg != 0.0) {
            if (!s.across) { world.n = glm::vec3(0.0f, std::cos(a), std::sin(a)); pose = glm::rotate(glm::mat4(1.0f), a, glm::vec3(1.0f, 0.0f, 0.0f)); }      // (the nose, -z, up the hill)
            else { world.n = glm::vec3(std::sin(a), std::cos(a), 0.0f); pose = glm::rotate(glm::mat4(1.0f), -a, glm::vec3(0.0f, 0.0f, 1.0f)); }        // (rising to its left, -x)
        }
        car = cage_car::Car{};
        car.init(P, pose);
        t = 0.0f; steer = 0.0f; held = 0.0f; tc = 1.0f;
        surface();
        car.input(0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
        for (int i = 0; i < 120; ++i) car.step(kDt, world);
        // (the car's measures about its centre of mass, its own frame)
        const glm::mat4 pz = car.pose();
        c_local = glm::transpose(glm::mat3(pz)) * (car.com() - glm::vec3(pz[3]));
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const glm::vec3& q : P.nodes) { lo = glm::min(lo, q); hi = glm::max(hi, q); }
        hl = c_local.z - lo.z; hw = hi.x - c_local.x;
    }
    void surface() {
        static const float kGrip[5] = { 1.00f, 0.80f, 0.68f, 0.52f, 0.86f };
        static const float kDrag[5] = { 0.00f, 0.035f, 0.10f, 0.045f, 0.012f };
        const int k = su.surface == 1 ? 4 : su.surface == 2 ? 1 : 0;      // (gravel: the dirt road's kind; mud: grass and dirt)
        float g[4], dr[4];
        for (int w = 0; w < 4; ++w) { g[w] = kGrip[k]; dr[w] = kDrag[k]; }
        car.set_surface(g, dr);
    }
    float speed() const { return glm::length(car.velocity()); }
    void step(const carcmp::Ctl& c) override {
        const auto& d = P.d;
        const float v = speed();
        float right = 0.0f;
        if (c.key) {
            // jeep_tick: a held key asks four fifths of the grip, going on to all of it after half a second; the lock that
            // grip can use at this speed plus a little slip angle; the wheel's rate slower at speed, twice as fast back
            const float steer_in = float(-c.steer);
            const float wheelbase = std::abs(d.wheel_pos[2].z - d.wheel_pos[0].z);
            held = std::abs(steer_in) > 0.5f ? held + kDt : 0.0f;
            const float ask = glm::mix(0.80f, 1.02f, glm::smoothstep(0.55f, 1.4f, held));
            const float a_grip = (9.81f * d.grip + d.downforce * v * v / std::max(d.mass, 1.0f)) * ask;
            cage_car::KeyLock kl;
            kl.speed = v; kl.wheelbase = wheelbase; kl.a_grip = a_grip; kl.held_ramp = glm::smoothstep(0.55f, 1.4f, held);
            kl.peak_angle = car.brush() ? cage_car::brush_peak_angle(d) : 0.0f;
            const glm::mat3 Rc = car.rotation();
            kl.slip = std::atan2(glm::dot(car.velocity(), Rc[0]), std::max(glm::dot(car.velocity(), -Rc[2]), 1.0f));
            kl.steer_in = steer_in; kl.max_steer = d.max_steer;
            const float limit = cage_car::key_lock(kl);
            const float want = steer_in * limit;
            const float rate = 3.4f / (1.0f + v / 25.0f) * (std::abs(want) < std::abs(steer) ? 2.0f : 1.0f);
            steer += glm::clamp(want - steer, -kDt * rate, kDt * rate);
            right = steer;
        } else {
            right = float(-c.steer) / d.max_steer;
            steer = right;
        }
        float slip = 0.0f;
        for (int w = 0; w < 4; ++w)
            if (car.wheel(w).contact && (w >= 2 ? d.front_drive < 0.95f : d.front_drive > 0.05f)) {      // (jeep_tick: a driven wheel's spin past the road's speed)
                const float vf = glm::dot(car.velocity(), -car.rotation()[2]);
                slip = std::max(slip, (std::abs(car.wheel(w).spin) * d.wheel_radius - std::abs(vf)) / std::max(std::abs(vf), 3.0f));
            }
        const float cut = (!su.aids || c.hand > 0.5 || v < 4.0f) ? 1.0f : glm::clamp(1.0f - (slip - 0.22f) * 2.2f, 0.40f, 1.0f);
        tc += (cut - tc) * std::min(1.0f, kDt * (cut < tc ? 30.0f : 6.0f));
        const float thr = float(c.throttle) * tc;
        surface();
        car.input(thr, right, float(c.brake), float(c.hand), float(c.throttle));
        car.step(kDt, world);
        t += kDt;
    }
    carcmp::Obs obs() const override {
        carcmp::Obs o;
        const glm::mat3 R = car.rotation();
        const glm::vec3 f = -R[2], up = R[1], rt = R[0];
        const glm::vec3 c = car.com(), v = car.velocity(), w = car.angular_velocity();
        o.t = t; o.x = -c.z; o.y = -c.x;
        o.heading = std::atan2(-f.x, -f.z);
        o.v_fwd = glm::dot(v, f); o.v_lat = -glm::dot(v, rt);
        o.yaw_rate = glm::dot(w, up); o.speed = glm::length(v);
        o.up_z = up.y; o.tilt_deg = glm::degrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
        o.roll = std::atan2(-rt.y, up.y);
        o.com_z = c.y;
        o.kinetic = 0.5f * P.d.mass * glm::dot(v, v) + 0.5f * glm::dot(w, car.inertia() * w);
        o.delta = car.steer(); o.roll_rate = glm::dot(w, f);
        o.contacts = int(car.body_contacts());
        return o;
    }
    double dt() const override { return kDt; }
    double wheelbase() const override { return std::abs(P.d.wheel_pos[2].z - P.d.wheel_pos[0].z); }
    double half_length() const override { return hl; }
    double half_width() const override { return hw; }
    void set_scene(const carcmp::Scene& s) override {
        world.kerb = s.kerb; world.kerb_x = float(-s.kerb_y); world.kerb_h = float(s.kerb_h);
        world.wall = s.wall; world.wp = glm::vec3(float(-s.wall_py), 0.0f, float(-s.wall_px));
        world.wn = glm::normalize(glm::vec3(float(-s.wall_ny), 0.0f, float(-s.wall_nx)));
    }
    void throw_by(double vx, double vy, double vz, double rr) override {
        const glm::vec3 dv(float(-vy), float(vz), float(-vx));
        car.impulse(dv * P.d.mass, car.com());
        if (rr != 0.0) car.angular_impulse(car.inertia() * (-car.rotation()[2] * float(rr)));
    }
};

bool want_car(const char* name) {
    const char* e = std::getenv("CMP_CARS");
    if (!e || !*e) return true;
    return ("," + std::string(e) + ",").find("," + std::string(name) + ",") != std::string::npos;
}
}  // namespace

TEST_CASE("the cars against the reference car model: the same driving, the numbers", "[.][car_compare]") {
    const char* what = std::getenv("CMP_WHAT");
    struct Which { const char* name; bool matched; int tyre; };
    const Which cars[] = { { "vm_old", true, 0 }, { "vm_brush", true, 1 }, { "vs_old", false, 0 }, { "vs_brush", false, 1 } };
    for (const Which& w : cars) {
        if (!want_car(w.name)) continue;
        VibePlant p;
        p.matched = w.matched; p.tyre_model = w.tyre;
        p.reset(carcmp::Setup{});
        {   // (where its mass came: the wanted centre of mass and its inertia)
            const glm::mat3 I = p.car.inertia();
            std::printf("CMP %s com_height %.3f\nCMP %s inertia_roll %.0f\nCMP %s inertia_pitch %.0f\nCMP %s inertia_yaw %.0f\n", w.name, double(p.c_local.y), w.name, double(I[2][2]), w.name, double(I[0][0]), w.name, double(I[1][1]));
        }
        carcmp::all(p, w.name, what ? what : "");
        CHECK(p.car.finite());
    }
}
