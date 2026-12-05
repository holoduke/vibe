// LANDINGS (2026-12-05; the owner: "damage is too much when you jump over hills with the dirt car"). A cage-driven car
// (src/engine/cage_car.h) is driven off a jump - the race track's kicker and tabletop, a drop onto the flat, a
// nose-dive - and what it touches is put through the damage as the game puts it (vk_engine/car_damage.cpp
// car_damage_tick: the body's blows, the scrape, the speed lost, the landing on the wheels, the cage's overload, the
// engine's health). "[car_landing]": the table is printed; the bands the landing rule promises are checked.
#include "engine/cage_car.h"
#include "engine/car_damage.h"
#include "engine/car_deform.h"
#include "engine/car_engine.h"
#include "engine/car_landing.h"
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

// ---- the ground: a profile along z (the car drives toward -z), the same across x. Points (z, h) from the run-up
// (large z) to the far end; straight between them; a vertical drop where two points share z.
struct Profile : cage_car::World {
    std::vector<glm::vec2> pts;          // (z, h), z decreasing
    float wall_z = -1e9f;                // a wall across the way at this z (its face toward +z), for the crash
    float height(float z) const {
        if (z >= pts.front().x) return pts.front().y;
        for (size_t i = 1; i < pts.size(); ++i)
            if (z >= pts[i].x) {
                const float dz = pts[i - 1].x - pts[i].x;
                return dz < 1e-4f ? pts[i].y : pts[i].y + (pts[i - 1].y - pts[i].y) * (z - pts[i].x) / dz;
            }
        return pts.back().y;
    }
    glm::vec3 normal(float z) const {
        const float a = height(z + 0.05f), b = height(z - 0.05f);
        return glm::normalize(glm::vec3(0.0f, 0.1f, b - a));      // (dh/dz = (a - b) / 0.1; n = (0, 1, -dh/dz))
    }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.contact_points_world()) {
            const float h = height(x.z);
            if (x.y < h + 0.03f) {
                cage_car::Contact c; c.p = x; c.q = glm::vec3(x.x, h, x.z); c.n = normal(x.z); c.friction = 0.43f; c.depth = h - x.y;
                out.push_back(c);
            }
            if (x.z < wall_z + 0.03f) { cage_car::Contact c; c.p = x; c.q = glm::vec3(x.x, x.y, wall_z); c.n = glm::vec3(0, 0, 1); c.friction = 0.25f; c.ground = false; c.depth = wall_z - x.z; out.push_back(c); }
        }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) override {
        if (dir.y >= -1e-4f) return false;
        float tt = (from.y - height(from.z)) / -dir.y;
        for (int i = 0; i < 8; ++i) tt = (from.y - height(from.z + dir.z * tt)) / -dir.y;
        if (tt < 0.0f || tt > len) return false;
        t = tt; n = normal(from.z + dir.z * tt);
        return true;
    }
};

// ---- the game's cars (as tests/test_car_hits.cpp builds them: the cage from the body, the kind's row)
float json_num(const std::string& s, const char* key, float dflt) {
    const size_t i = s.find(std::string("\"") + key + "\"");
    if (i == std::string::npos) return dflt;
    const size_t c = s.find(':', i);
    return c == std::string::npos ? dflt : float(std::atof(s.c_str() + c + 1));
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
struct Kind { const char* dir; const char* json; float mass, toughness; };
constexpr Kind kKinds[] = { { "banger", "car.json", 1380.0f, 1.6f }, { "jeep", "jeep.json", 1250.0f, 1.4f }, { "saloon", "car.json", 1750.0f, 1.0f } };
struct Built {
    cage_car::Params p; glm::vec3 lo{0.0f}, hi{0.0f}; float toughness = 1.0f;
    car_damage::State st; car_damage::Pieces pc; bool ok = false;
};
Built build(const char* dir) {
    Built B;
    const Kind* K = nullptr;
    for (const Kind& k : kKinds) if (std::string(k.dir) == dir) K = &k;
    REQUIRE(K != nullptr);
    const std::vector<glm::vec3> pts = mesh_points(dir);
    const std::string js = read_file(std::string("assets/") + dir + "/" + K->json);
    if (pts.size() < 100 || js.empty()) return B;
    B.ok = true; B.toughness = K->toughness;
    auto& d = B.p.d;
    const float track = json_num(js, "track", 1.6f), wheelbase = json_num(js, "wheelbase", 2.8f), R = json_num(js, "wheel_radius", 0.34f);
    d.mass = K->mass;
    B.lo = B.hi = pts[0];
    for (const glm::vec3& v : pts) { B.lo = glm::min(B.lo, v); B.hi = glm::max(B.hi, v); }
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), B.lo, B.hi);
    B.p.nodes = cage.rest;
    for (const auto& b : cage.beams) B.p.beams.push_back({ b.a, b.b });
    const npc::CarHandling* hd = npc::car_handling(dir);
    REQUIRE(hd != nullptr);
    B.p.chassis_k = hd->chassis_k; B.p.chassis_damp = hd->chassis_damp;
    d.chassis_k = hd->chassis_k; d.chassis_damp = hd->chassis_damp;
    d.gravity = 14.2f; d.bump_stop = 1.0f; d.load_sensitivity = 0.10f; d.grip = 1.0f;
    const float ht = 0.5f * track, hw = 0.5f * wheelbase;
    d.wheel_pos[0] = { -ht, R, -hw }; d.wheel_pos[1] = { ht, R, -hw }; d.wheel_pos[2] = { -ht, R, hw }; d.wheel_pos[3] = { ht, R, hw };
    d.wheel_radius = R;
    d.suspension_hz = hd->spring_hz; d.suspension_damping = hd->damping;
    d.suspension_travel_up = hd->travel_up * R; d.suspension_travel_down = hd->travel_down * R; d.long_travel = hd->long_travel;
    d.suspension_rest = std::max(std::string(dir) == "banger" ? 0.28f : 0.30f, d.suspension_travel_up + 0.06f);
    d.antiroll = hd->antiroll; d.com_height = hd->com_height; d.front_weight = hd->front_weight;
    d.slide_drop = hd->slide_drop; d.damping_speed = hd->damping_speed; d.tyre_node_speed = hd->tyre_node_speed; d.locked_diff = hd->locked_diff;
    d.engine_torque = 0.30f * d.mass; d.brake_torque = 2.0f * d.mass; d.handbrake_torque = 3.5f * d.mass;
    d.air_control = 0.0f;                // (nobody steers it in the air here)
    // the pieces by the game's rule
    car_damage::Shape s;
    s.lo = B.lo; s.hi = B.hi; s.hull_x = 0.5f * json_num(js, "hull_width", 2.0f * std::min(std::abs(B.lo.x), B.hi.x) - 0.04f);
    for (int w = 0; w < 4; ++w) s.wheel[w] = d.wheel_pos[w];
    s.wheel_r = R;
    s.bonnet_y = car_damage::bonnet_top(s, pts.data(), pts.size());
    s.boot = std::string(dir) == "jeep" ? 0 : 1;
    s.boot_y = car_damage::boot_top(s, pts.data(), pts.size());
    glm::vec3 lo[car_damage::kPieces], hi[car_damage::kPieces];
    for (int k = 0; k < car_damage::kPieces; ++k) { lo[k] = glm::vec3(1e9f); hi[k] = glm::vec3(-1e9f); }
    for (const glm::vec3& q : pts) { const int k = car_damage::piece_of(s, q); lo[k] = glm::min(lo[k], q); hi[k] = glm::max(hi[k], q); }
    for (int k = 1; k < car_damage::kPieces; ++k)
        if (lo[k].x <= hi[k].x) { B.pc.has[k] = true; B.pc.c[k] = 0.5f * (lo[k] + hi[k]); B.pc.h[k] = glm::max(0.5f * (hi[k] - lo[k]), glm::vec3(0.02f)); }
    for (int w = 0; w < 4; ++w) B.pc.wheel[w] = s.wheel[w];
    B.pc.wheel_r = R;
    B.st.reset(cage);
    return B;
}

// ---- what one run did to the car
struct Result {
    float v_off = 0.0f, drop = 0.0f, vn = 0.0f, v_down = 0.0f;   // take-off speed, how far it fell (lip to landing), its speed into the ground, straight down
    float bottom = 1e9f;                                          // the shortest a spring was (m: the wheel's length below its mount)
    int   blows = 0; float blow_max = 0.0f, dealt_max = 0.0f;     // body contacts taken as blows; the hardest; the hardest after the landing rule
    int   struck = 0; float struck_max = 0.0f;                    // blows known by the speed lost (no contact told of them); the hardest
    float hp_lost = 0.0f; int off = 0;                            // the pieces' hit points lost (sum of shares), pieces off
    float wheel_lost = 0.0f; float camber = 0.0f;                 // the wheels' strength lost (sum of shares); the most camber (deg)
    float crush = 0.0f, bay = 0.0f, engine = 1.0f;                // the cage's worst displacement, the engine bay's, the engine's health
    float front = 0.0f, rear = 0.0f;                              // hit points lost by the front (bumper, bonnet, wings) / the rest
    bool finite = true, upright = true;
};

// The damage's part of vk_engine/car_damage.cpp car_damage_tick, for one step of the driven car.
struct Damage {
    Built* B = nullptr;
    car_landing::Rule rule;
    float struck_t = 0.0f, scrape_t = 0.0f, air_t = 0.0f;
    glm::vec3 air_v{0.0f}, prev_v{0.0f};
    bool have_prev = false;
    Result* r = nullptr;
    void blow(const glm::mat4& pose, glm::vec3 p, glm::vec3 n_out, float closing, float slide) {
        const glm::mat4 inv = glm::inverse(pose);
        const glm::vec3 lp(inv * glm::vec4(p, 1.0f)), ln(inv * glm::vec4(-n_out, 0.0f));
        car_damage::hit(B->st, B->pc, lp, ln, closing, slide, B->toughness, true);
    }
    void step(cage_car::Car& car, Profile& world) {
        const glm::mat4 pose = car.pose();
        const glm::mat3 R(pose);
        bool told = false, standing = false;
        const cage_car::Hit* scrape = nullptr;
        bool morph = false;
        const std::vector<glm::vec3> before = B->st.cage.pos;
        for (const cage_car::Hit& h : car.hits()) {
            if (h.fresh && (h.closing > 2.0f || h.other)) told = true;
            if (h.other || car_landing::standing_push(-h.normal)) standing = true;
            if (h.fresh && h.closing > 1.0f && !h.other) {
                // (the landing rule: vk_engine car_damage.cpp passes every body contact through it)
                const car_landing::Blow b = car_landing::body_blow(rule, glm::transpose(R) * -h.normal, glm::transpose(R) * (h.point - glm::vec3(pose[3])), h.closing, h.slide, B->lo, B->hi);
                ++r->blows; r->blow_max = std::max(r->blow_max, h.closing); r->dealt_max = std::max(r->dealt_max, b.closing);
                if (b.closing > 1.0f) blow(pose, h.point, h.normal, b.closing, b.slide);
                else if (b.slide > 1.2f && (!scrape || h.slide > scrape->slide)) scrape = &h;
            } else if (h.slide > 1.2f && (!scrape || h.slide > scrape->slide)) scrape = &h;
        }
        scrape_t -= kDt;
        if (scrape && scrape_t <= 0.0f) { blow(pose, scrape->point, scrape->normal, 0.0f, scrape->slide); scrape_t = 0.1f; }
        car.hits().clear();
        // the speed lost at more than 3 g, not from below
        struck_t = told ? 0.3f : struck_t - kDt;
        const glm::vec3 v = car.velocity();
        if (have_prev && struck_t <= 0.0f) {
            const glm::vec3 dv = v - prev_v;
            const float lost = glm::length(dv);
            if (lost > 1.0f && lost > 30.0f * kDt) {
                const glm::vec3 from = -dv / lost;
                const float closing = glm::dot(prev_v, from);
                const glm::vec3 lf = glm::transpose(R) * from;
                if (closing > 2.5f && lf.y > -0.6f && !car_landing::ground_stop(rule, standing)) {
                    glm::vec3 lp(0.0f, 0.6f, 0.0f);
                    const glm::vec2 d2 = glm::length(glm::vec2(lf.x, lf.z)) > 1e-3f ? glm::normalize(glm::vec2(lf.x, lf.z)) : glm::vec2(0, -1);
                    const float hx = B->hi.x, tx = std::abs(d2.x) > 1e-3f ? hx / std::abs(d2.x) : 1e9f;
                    const float tz = std::abs(d2.y) > 1e-3f ? (d2.y < 0.0f ? -B->lo.z : B->hi.z) / std::abs(d2.y) : 1e9f;
                    const float t = std::min(tx, tz);
                    lp = glm::vec3(d2.x * t, 0.6f, d2.y * t);
                    car_damage::hit(B->st, B->pc, lp, -lf, closing, 0.0f, B->toughness, true);
                    ++r->struck; r->struck_max = std::max(r->struck_max, closing);
                    struck_t = 0.3f;
                }
            }
        }
        prev_v = v; have_prev = true;
        // the landing on the wheels
        unsigned mask = 0;
        for (int w = 0; w < 4; ++w) if (car.wheel(w).contact) mask |= 1u << w;
        if (!mask) { air_t += kDt; air_v = v; }
        else {
            if (air_t > 0.25f) {
                const glm::vec3 o(pose[3]);
                const glm::vec3 gn = world.normal(o.z);
                const float vn = -glm::dot(air_v, gn);
                const float dv = car_landing::wheel_knock(rule, vn, car_deform::kLandingKnock);
                if (dv > car_deform::kLandingKnock) car_damage::landing(B->st, dv, mask, B->toughness, rule.on ? rule.arm_hp : 0.0f);
            }
            air_t = 0.0f;
        }
        // a dent the damage made: the simulated cage takes it (car_damage_tick: vehicle_cage_morph)
        for (size_t i = 0; i < before.size(); ++i) if (glm::distance(before[i], B->st.cage.pos[i]) > 0.001f) { morph = true; break; }
        if (morph) car.morph_to(B->st.cage.pos, 0.25f);
        else {
            std::vector<glm::vec3> local; std::vector<float> rest;
            if (car.take_bent(local, rest) && local.size() == B->st.cage.pos.size()) {
                B->st.cage.pos = local;
                for (size_t b = 0; b < rest.size() && b < B->st.cage.beams.size(); ++b) B->st.cage.beams[b].rest = rest[b];
            }
        }
        std::vector<float> ov, ob; std::vector<glm::vec3> pts;
        if (car.take_overload(ov, pts, &ob)) car_damage::overload(B->st, B->pc, pts, ov, car_damage::kHpPerMetre, &ob);
    }
};

void finish(Built& B, Result& r) {
    for (int k = 1; k < car_damage::kPieces; ++k) {
        if (!B.pc.has[k]) continue;
        const float lost = 1.0f - B.st.hp[k] / car_damage::piece_hp(k);
        r.hp_lost += lost;
        if (k == car_damage::kBumperF || k == car_damage::kBonnet || k == car_damage::kWingL || k == car_damage::kWingR) r.front += lost; else r.rear += lost;
        if (B.st.lost & (1u << k)) ++r.off;
    }
    for (int w = 0; w < 4; ++w) { r.wheel_lost += 1.0f - B.st.wheel_hp[w] / car_damage::kWheelHp; r.camber = std::max(r.camber, glm::degrees(std::abs(B.st.align[w].camber))); }
    float z0 = 1e9f, z1 = -1e9f;
    for (const glm::vec3& p : B.st.cage.rest) { z0 = std::min(z0, p.z); z1 = std::max(z1, p.z); }
    const float zf = z0 + 0.33f * (z1 - z0);
    for (size_t i = 0; i < B.st.cage.rest.size(); ++i) {
        const float d = glm::distance(B.st.cage.rest[i], B.st.cage.pos[i]);
        r.crush = std::max(r.crush, d);
        if (B.st.cage.rest[i].z < zf) r.bay = std::max(r.bay, d);
    }
    r.engine = car_engine::health(r.bay, r.crush);
}

// Off a jump: `kmh` on the run-up (held there by the throttle), the profile's lip at z = 0. `pitch_deg`: the car is
// turned nose down by that much as it leaves the lip (a nose-dive), with no spin.
Result jump(const char* dir, const std::vector<glm::vec2>& prof, float kmh, bool new_rule, float pitch_deg = 0.0f, bool handbrake = false, float lift = 0.0f, bool thrown = false) {
    Result r;
    Built B = build(dir);
    if (!B.ok) return r;
    Profile W; W.pts = prof;
    const float run_up = 60.0f;
    const float z0 = prof.front().x + run_up;
    cage_car::Car car;
    car.init(B.p, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, W.height(z0), z0)));
    for (int i = 0; i < 120; ++i) car.step(kDt, W);
    const float v = kmh / 3.6f;
    if (thrown) { car.shift(glm::vec3(0.0f, lift, -prof.front().x - run_up)); lift = 0.0f; for (int i = 0; i < 2; ++i) car.step(kDt, W); }      // (put in the air over the lip, its wheels standing still: VIBE_TEST_LAND's set-up in the game)
    car.impulse(glm::vec3(0.0f, 0.0f, -v) * B.p.d.mass, car.com());
    Damage D; D.B = &B; D.r = &r; D.rule.on = new_rule;
    bool off_lip = false, pitched = false;
    float lip_y = 0.0f, air_s = 0.0f; bool touched = false; glm::vec3 v_prev(0.0f);
    for (int i = 0; i < 120 * 12; ++i) {
        const float vz = -car.velocity().z;
        const bool hb = handbrake && off_lip && !touched;      // (the handbrake pulled in the air: the rear wheels stop turning)
        const bool idle = thrown && !touched;                   // (thrown: no throttle - its wheels stay still till they land)
        car.input(!hb && !idle && vz < v ? 1.0f : 0.0f, 0.0f, 0.0f, hb ? 1.0f : 0.0f, !hb && !idle && vz < v ? 1.0f : 0.0f);
        car.step(kDt, W);
        const glm::vec3 c = car.com();
        if (!off_lip && (c.z < 0.0f || thrown)) {
            off_lip = true; r.v_off = glm::length(car.velocity()); lip_y = c.y;
            if (lift > 0.0f) { car.shift(glm::vec3(0.0f, lift, 0.0f)); lip_y += lift; }      // (lifted with its speed and its wheels' spin: a fall onto the flat)
        }
        if (off_lip && !pitched && pitch_deg != 0.0f) {      // (the nose put down as it goes over: a spin that turns it there in 0.5 s)
            const glm::vec3 right = car.rotation()[0];
            car.angular_impulse(car.inertia() * (right * -glm::radians(pitch_deg) / 0.5f));
            pitched = true;
        }
        if (off_lip && !touched) {      // (the first touch after the flight: how far it fell, how fast it met the ground)
            bool down = car.body_contacts() > 0;
            for (int w = 0; w < 4; ++w) down = down || car.wheel(w).contact;
            if (!down) air_s += kDt;
            else if (air_s > 0.15f) { touched = true; r.drop = lip_y - c.y; r.v_down = -v_prev.y; r.vn = -glm::dot(v_prev, W.normal(c.z)); }
        }
        v_prev = car.velocity();
        if (off_lip) for (int w = 0; w < 4; ++w) if (car.wheel(w).contact) r.bottom = std::min(r.bottom, car.wheel(w).len);
        D.step(car, W);
        r.finite = r.finite && car.finite();
        if (c.z < prof.back().x + 5.0f) break;
    }
    r.upright = car.rotation()[1].y > 0.5f;
    finish(B, r);
    return r;
}

// ---- the jumps (z decreasing; the lip at z = 0)
// THE KICKER of the race track (assets/world/home.track: 1.0 m over 9 m, on the drop's 12 - 14 % down slope)
std::vector<glm::vec2> kicker() {
    const float s = 0.13f;      // (the drop's grade)
    return { { 9.0f, 0.0f + 9.0f * s - 1.0f + 0.0f }, { 0.0f, 0.0f }, { -0.01f, -1.0f }, { -120.0f, -1.0f - 120.0f * s } };
}
// THE TABLETOP (1.5 m, a 13 m face, a 5 m top, an 18 m landing ramp) on the valley floor
std::vector<glm::vec2> tabletop() { return { { 18.0f, 0.0f }, { 5.0f, 1.5f }, { 0.0f, 1.5f }, { -18.0f, 0.0f }, { -120.0f, 0.0f } }; }
// THE FLAT (a drop: the car lifted at z = 0, VIBE_TEST_LAND's drop<h>)
std::vector<glm::vec2> flat() { return { { 0.0f, 0.0f }, { -150.0f, 0.0f } }; }

void print(const char* what, const char* dir, float kmh, const Result& r) {
    std::printf("[landing] %-7s %-20s %3.0f km/h | off %4.1f m/s fell %4.1f m  down %4.1f  into ground %4.1f spring %.2f | blows %3d hardest %4.1f dealt %4.1f, by the speed lost %d (%4.1f) | pieces -%3.0f %% (front %3.0f, rest %3.0f) off %d | wheels -%3.0f %% camber %4.1f | crush %.2f bay %.2f engine %3.0f %%%s\n",
                dir, what, double(kmh), double(r.v_off), double(r.drop), double(r.v_down), double(r.vn), double(r.bottom), r.blows, double(r.blow_max), double(r.dealt_max), r.struck, double(r.struck_max),
                double(100.0f * r.hp_lost), double(100.0f * r.front), double(100.0f * r.rear), r.off, double(100.0f * r.wheel_lost), double(r.camber),
                double(r.crush), double(r.bay), double(100.0f * r.engine), r.upright ? "" : "  (not on its wheels)");
}
// A wall across the flat at `kmh`, head on (the rule must leave a crash as it was).
Result wall(const char* dir, float kmh, bool new_rule) {
    Result r;
    Built B = build(dir);
    if (!B.ok) return r;
    Profile W; W.pts = { { 200.0f, 0.0f }, { -200.0f, 0.0f } };
    cage_car::Car car;
    car.init(B.p, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 40.0f)));
    for (int i = 0; i < 120; ++i) car.step(kDt, W);
    const float v = kmh / 3.6f;
    car.impulse(glm::vec3(0.0f, 0.0f, -v) * B.p.d.mass, car.com());
    W.wall_z = car.com().z + B.lo.z - 6.0f;
    Damage D; D.B = &B; D.r = &r; D.rule.on = new_rule;
    for (int i = 0; i < 120 * 4; ++i) {
        const float vz = -car.velocity().z;
        car.input(vz < v && car.com().z > W.wall_z + 8.0f ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        car.step(kDt, W);
        D.step(car, W);
        r.finite = r.finite && car.finite();
    }
    finish(B, r);
    return r;
}
}  // namespace

TEST_CASE("landings: the race track's jumps, drops and a nose-dive take damage by the landing rule", "[car_landing]") {
    const bool before = std::getenv("LAND_BEFORE") != nullptr;      // (LAND_BEFORE=1: the old rule's table printed too)
    for (int pass = before ? 0 : 1; pass < 2; ++pass) {
        const bool nr = pass == 1;
        std::printf("\n[landing] ---- %s\n", nr ? "the landing rule (engine/car_landing.h)" : "BEFORE: every body contact a blow at its speed, the speed lost a crash at the car's whole speed, the arms bent from 7 m/s");
        for (const char* dir : { "banger", "jeep" }) {
            if (!build(dir).ok) continue;
            for (float kmh : { 70.0f, 90.0f, 110.0f }) {
                const Result r = jump(dir, kicker(), kmh, nr);
                print("kicker", dir, kmh, r);
                CHECK(r.finite);
                // (a racing jump on the track: nothing past a scratch)
                if (nr) { CHECK(r.hp_lost < 0.05f); CHECK(r.off == 0); CHECK(r.crush < 0.02f); CHECK(r.wheel_lost < 0.01f); CHECK(r.engine > 0.99f); }
            }
            {   // (the handbrake in the air: the rear wheels land locked - the tyres' grab is no head-on blow)
                const Result r = jump(dir, kicker(), 100.0f, nr, 0.0f, true);
                print("kicker, hand", dir, 100.0f, r);
                if (nr) { CHECK(r.struck == 0); CHECK(r.hp_lost < 0.05f); CHECK(r.off == 0); }
            }
            for (float kmh : { 70.0f, 95.0f, 115.0f }) {
                const Result r = jump(dir, tabletop(), kmh, nr);
                print("tabletop", dir, kmh, r);
                CHECK(r.finite);
                if (nr) { CHECK(r.hp_lost < 0.05f); CHECK(r.off == 0); CHECK(r.crush < 0.02f); CHECK(r.wheel_lost < 0.01f); CHECK(r.engine > 0.99f); }
            }
            {   // (put in the air over the kicker at speed with its wheels standing still: they grab as it lands - no head-on blow)
                const Result r = jump(dir, kicker(), 100.0f, nr, 0.0f, false, 1.0f, true);
                print("thrown, wheels still", dir, 100.0f, r);
                if (nr) { CHECK(r.struck == 0); CHECK(r.hp_lost < 0.05f); CHECK(r.off == 0); }
            }
            for (float h : { 1.0f, 2.0f, 3.0f, 4.5f, 6.0f, 8.0f }) {
                char w[32]; std::snprintf(w, sizeof(w), "drop %.1f m", double(h));
                const Result r = jump(dir, flat(), 50.0f, nr, 0.0f, false, h);
                print(w, dir, 50.0f, r);
                CHECK(r.finite);
                if (!nr) continue;
                // (the bands: a drop under ~8.5 m/s down - up to 3 m at this gravity - scratches at most; past it the
                //  wheels and their arms take some, the body little, nothing comes off, the engine runs)
                if (r.vn < 8.0f) { CHECK(r.hp_lost < 0.05f); CHECK(r.wheel_lost < 0.01f); CHECK(r.camber < 0.01f); }
                if (r.vn > 9.5f) { CHECK((r.wheel_lost > 0.05f || r.camber > 0.3f)); }
                CHECK(r.off == 0); CHECK(r.engine > 0.9f); CHECK(r.wheel_lost < 1.5f);
            }
            {   // (a nose-dive off a 3 m ledge: the front takes it)
                const Result r = jump(dir, flat(), 40.0f, nr, 40.0f, false, 3.0f);
                print("nose-dive 3 m", dir, 40.0f, r);
                CHECK(r.finite);
                if (nr) { CHECK(r.front > 0.1f); CHECK(r.front > 2.0f * r.rear); }
            }
        }
    }
}

TEST_CASE("landings: a crash into a wall is what it was before the landing rule", "[car_landing][crash]") {
    std::printf("\n[landing] a wall head on: the old rule / the landing rule\n");
    for (const char* dir : { "banger", "jeep", "saloon" }) {
        if (!build(dir).ok) continue;
        for (float kmh : { 30.0f, 60.0f }) {
            const Result a = wall(dir, kmh, false), b = wall(dir, kmh, true);
            print("wall, before", dir, kmh, a);
            print("wall, now", dir, kmh, b);
            CHECK(b.finite);
            CHECK(std::abs(a.hp_lost - b.hp_lost) < 0.02f);
            CHECK(std::abs(a.front - b.front) < 0.02f);
            CHECK(std::abs(a.crush - b.crush) < 0.01f);
            CHECK(std::abs(a.engine - b.engine) < 0.02f);
            CHECK(a.off == b.off);
            if (kmh > 45.0f) CHECK(b.front > 0.2f);      // (and it is a crash: the front pays)
        }
    }
}

TEST_CASE("the landing rule: the floor, the nose, the speed lost, the arms", "[car_landing]") {
    const car_landing::Rule R;
    const glm::vec3 lo(-0.9f, 0.2f, -2.3f), hi(0.9f, 1.4f, 2.3f);
    // the floor from below: cosmetic up to floor_body, then the energy beyond
    for (float v : { 3.0f, 6.0f, 8.9f }) { const auto b = car_landing::body_blow(R, { 0, 1, 0 }, { 0.3f, 0.25f, -1.0f }, v, 20.0f, lo, hi); CHECK(b.floor); CHECK(b.closing <= R.cosmetic + 1e-4f); CHECK(b.slide == 20.0f); }
    const float c10 = car_landing::body_blow(R, { 0, 1, 0 }, { 0, 0.25f, 0 }, 10.0f, 0.0f, lo, hi).closing;
    const float c12 = car_landing::body_blow(R, { 0, 1, 0 }, { 0, 0.25f, 0 }, 12.0f, 0.0f, lo, hi).closing;
    const float c15 = car_landing::body_blow(R, { 0, 1, 0 }, { 0, 0.25f, 0 }, 15.0f, 0.0f, lo, hi).closing;
    CHECK(c10 > R.cosmetic); CHECK(c12 > c10); CHECK(c15 > c12); CHECK(c15 < 15.0f);
    std::printf("[landing] the floor from below at 10 / 12 / 15 m/s is dealt %.1f / %.1f / %.1f m/s\n", double(c10), double(c12), double(c15));
    // a nose that digs in (the ground facing it more than its floor), a side, the roof, a contact high up: as before
    CHECK(car_landing::body_blow(R, glm::normalize(glm::vec3(0, 0.7f, 0.7f)), { 0, 0.3f, -2.3f }, 8.0f, 0.0f, lo, hi).closing == 8.0f);
    CHECK(car_landing::body_blow(R, { 1, 0, 0 }, { -0.9f, 0.5f, 0 }, 8.0f, 0.0f, lo, hi).closing == 8.0f);
    CHECK(car_landing::body_blow(R, { 0, -1, 0 }, { 0, 1.4f, 0 }, 8.0f, 0.0f, lo, hi).closing == 8.0f);
    CHECK(car_landing::body_blow(R, { 0, 1, 0 }, { 0, 1.0f, 0 }, 8.0f, 0.0f, lo, hi).closing == 8.0f);
    // off: everything at its speed
    car_landing::Rule off; off.on = false;
    CHECK(car_landing::body_blow(off, { 0, 1, 0 }, { 0, 0.25f, 0 }, 6.0f, 0.0f, lo, hi).closing == 6.0f);
    // the speed lost: the ground's (nothing standing touched) is no crash; a wall's or a car's is
    CHECK(car_landing::ground_stop(R, false));
    CHECK(!car_landing::ground_stop(R, true));
    CHECK(!car_landing::ground_stop(off, false));
    CHECK(car_landing::standing_push({ 0, 0, 1 }));
    CHECK(car_landing::standing_push(glm::normalize(glm::vec3(0, 0.5f, 1))));
    CHECK(!car_landing::standing_push({ 0, 1, 0 }));
    CHECK(!car_landing::standing_push(glm::normalize(glm::vec3(0, 1, 0.3f))));
    // the arms: nothing up to arm_free, then the excess over the knock speed
    CHECK(car_landing::wheel_knock(R, 8.0f, car_deform::kLandingKnock) <= car_deform::kLandingKnock);
    CHECK(car_landing::wheel_knock(R, 10.5f, car_deform::kLandingKnock) == car_deform::kLandingKnock + 2.0f);
    CHECK(car_landing::wheel_knock(off, 7.5f, car_deform::kLandingKnock) == 7.5f);
    // a hard landing costs the wheels some strength, never all of it
    car_damage::State st;
    for (float& h : st.wheel_hp) h = car_damage::kWheelHp;
    for (int i = 0; i < 20; ++i) car_damage::landing(st, car_deform::kLandingKnock + 8.0f, 0xFu, 1.0f, R.arm_hp);
    for (float h : st.wheel_hp) { CHECK(h > 0.0f); CHECK(h < car_damage::kWheelHp); }
}
