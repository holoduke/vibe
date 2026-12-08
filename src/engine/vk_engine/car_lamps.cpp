// A CAR'S LAMPS AS SECTIONS (2026-12-03; the rule and its numbers: engine/car_lamps.h, tests [lamps]).
// The owner: "make the headlights of cars a bit nicer. right now the light is just a bulb. but should
// it not be more like led light. really the shape of the actual light of the car? same with rear lights."
//
//   car_lamps_scan     when a car's model is read (jeep_load): the indicator groups are split by side,
//                      and every lamp group's emitting triangles are gathered into SPOTS - clusters a
//                      few centimetres apart: a projector, a running-light blade, a tail bar - each
//                      with its middle, its axis and its own width and height in the car's frame.
//   car_lamps_tick     every frame, every car that stands somewhere: is it backing, is it turning
//                      (from how its body moved: the same for the driven car, the traffic and other
//                      players' cars), the hazard lights' time; then each lamp part's emissive.
//   car_lamp_emissive  one section's emissive now (jeep_place asks it too).
//   car_lamps_glare    the FX pass: one small sprite per lit spot in the spot's own outline (near), two
//                      points a car from afar - instead of a half-metre ball at each corner of the car.
//
// Hooks: VIBE_TEST_LAMPS=<bits> forces sections on for every car (1 low beam, 2 brake, 4 left
// indicator, 8 right, 16 reverse, 32 running lights, 64 indicators held lit - no blinking, for
// pictures), VIBE_NO_LAMP_STREAK=1 (no streak across a head lamp), VIBE_TEST_GLARE_OLD=1 (the two
// round glows a car had), VIBE_LOG_LAMPS=1 (each model's spots when it is read).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/car_lamps.h"
#include "engine/globe.h"
#include "engine/log.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace vibe {

namespace {
int test_bits() {
    static const int b = std::getenv("VIBE_TEST_LAMPS") ? std::atoi(std::getenv("VIBE_TEST_LAMPS")) : 0;
    return b;
}
}  // namespace

void VulkanEngine::car_lamps_scan(JeepState& J, std::vector<game::MeshGroup>& groups) {
    // -- the indicators by side: the triangles right of the middle go to a group of their own ("@r") --
    const size_t n0 = groups.size();
    for (size_t gi = 0; gi < n0; ++gi) {
        if (car_lamps::section_of(groups[gi].name) != car_lamps::IndL) continue;
        game::MeshGroup right;
        right.name = groups[gi].name + "@r";
        game::LevelMesh& lm = groups[gi].mesh;
        right.mesh = lm; right.mesh.idx.clear();
        std::vector<uint32_t> keep;
        for (size_t t = 0; t + 2 < lm.idx.size(); t += 3) {
            const float x = lm.verts[lm.idx[t]].p.x + lm.verts[lm.idx[t + 1]].p.x + lm.verts[lm.idx[t + 2]].p.x;
            auto& to = x > 0.0f ? right.mesh.idx : keep;
            to.insert(to.end(), { lm.idx[t], lm.idx[t + 1], lm.idx[t + 2] });
        }
        lm.idx.swap(keep);
        if (!right.mesh.idx.empty()) groups.push_back(std::move(right));
    }
    // -- the spots: per lamp group, its triangles gathered by a 4 cm grid (cells that touch are one spot) --
    J.spots.clear(); J.lamp_has_brake = false;
    float mid_z = 0.0f;
    float half_len = 2.0f, half_wid = 0.9f;
    { float lo = 1e9f, hi = -1e9f, wx = 0.0f; for (const auto& g : groups) for (const auto& v : g.mesh.verts) { lo = std::min(lo, v.p.z); hi = std::max(hi, v.p.z); wx = std::max(wx, std::abs(v.p.x)); } mid_z = 0.5f * (lo + hi); half_len = std::max(0.5f * (hi - lo), 0.5f); half_wid = std::max(wx, 0.3f); }
    for (const auto& g : groups) {
        const car_lamps::Section sec = car_lamps::section_of(g.name);
        if (sec == car_lamps::None || g.mesh.idx.empty()) continue;
        if (sec == car_lamps::Brake) J.lamp_has_brake = true;
        const game::LevelMesh& lm = g.mesh;
        const float kCell = 0.04f;
        auto key = [&](const glm::vec3& p) {
            const int x = int(std::floor(p.x / kCell)) + 512, y = int(std::floor(p.y / kCell)) + 512, z = int(std::floor(p.z / kCell)) + 512;
            return (uint32_t(x) & 1023u) | ((uint32_t(y) & 1023u) << 10) | ((uint32_t(z) & 1023u) << 20);
        };
        std::unordered_map<uint32_t, int> cell;          // cell -> its set
        std::vector<int> parent;
        auto find = [&](int a) { while (parent[size_t(a)] != a) { parent[size_t(a)] = parent[size_t(parent[size_t(a)])]; a = parent[size_t(a)]; } return a; };
        auto join = [&](int a, int b) { a = find(a); b = find(b); if (a != b) parent[size_t(b)] = a; };
        const size_t nt = lm.idx.size() / 3;
        std::vector<int> tri_set(nt, -1);
        for (size_t t = 0; t < nt; ++t) {
            int first = -1;
            for (int k = 0; k < 3; ++k) {
                const uint32_t c = key(lm.verts[lm.idx[t * 3 + size_t(k)]].p);
                auto it = cell.find(c);
                if (it == cell.end()) { it = cell.emplace(c, int(parent.size())).first; parent.push_back(int(parent.size())); }
                if (first < 0) first = it->second; else join(first, it->second);
            }
            tri_set[t] = first;
        }
        // (cells that touch - also across a corner)
        for (const auto& kv : cell) {
            const int x = int(kv.first & 1023u), y = int((kv.first >> 10) & 1023u), z = int((kv.first >> 20) & 1023u);
            for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy && !dz) continue;
                const auto it = cell.find((uint32_t(x + dx) & 1023u) | ((uint32_t(y + dy) & 1023u) << 10) | ((uint32_t(z + dz) & 1023u) << 20));
                if (it != cell.end()) join(kv.second, it->second);
            }
        }
        struct Acc { glm::vec3 c{0.0f}, n{0.0f}, lo{1e9f}, hi{-1e9f}; float area = 0.0f; };
        std::unordered_map<int, Acc> acc;
        for (size_t t = 0; t < nt; ++t) {
            const glm::vec3 a = lm.verts[lm.idx[t * 3]].p, b = lm.verts[lm.idx[t * 3 + 1]].p, c = lm.verts[lm.idx[t * 3 + 2]].p;
            const glm::vec3 cr = glm::cross(b - a, c - a);
            const float ar = 0.5f * glm::length(cr);
            Acc& A = acc[find(tri_set[t])];
            A.c += (a + b + c) * (ar / 3.0f); A.n += cr * 0.5f; A.area += ar;
            A.lo = glm::min(A.lo, glm::min(a, glm::min(b, c))); A.hi = glm::max(A.hi, glm::max(a, glm::max(b, c)));
        }
        for (const auto& kv : acc) {
            const Acc& A = kv.second;
            if (A.area < 2e-5f) continue;
            JeepState::LampSpot s;
            s.sec = uint8_t(sec); s.area = A.area;
            s.p = 0.5f * (A.lo + A.hi);
            // (not what is lit inside the cabin - a gauge's needle, a button: those are parts, not lamps to dazzle)
            if (std::abs(s.p.z - mid_z) < 0.45f * half_len && std::abs(s.p.x) < 0.70f * half_wid) continue;
            s.hw = std::max(0.5f * (A.hi.x - A.lo.x), 0.008f); s.hh = std::max(0.5f * (A.hi.y - A.lo.y), 0.008f);
            // (its axis: where its faces look on the whole; a closed shape - a blade, a ball - looks nowhere
            //  on the whole: then out of the car's end or side it sits at)
            const float nl = glm::length(A.n);
            const float depth = 0.5f * (A.hi.z - A.lo.z);
            if (nl > 0.35f * A.area) s.axis = A.n / nl;
            else if (std::abs(s.p.x) > 0.6f && std::abs(s.p.z - mid_z) < 1.0f && depth > s.hw) s.axis = glm::vec3(s.p.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
            else s.axis = glm::vec3(0.0f, 0.0f, s.p.z < mid_z ? -1.0f : 1.0f);
            // (a lamp that wraps round a corner is seen from the end AND the side: its width there is its depth)
            s.hd = std::max(depth, 0.008f);
            J.spots.push_back(s);
        }
    }
    // (the largest 40; each spot's share: one of n spots of its section on its side counts 1 / sqrt(n) - a
    //  lamp of six cells is not six times the glare of a lamp of one)
    std::sort(J.spots.begin(), J.spots.end(), [](const JeepState::LampSpot& a, const JeepState::LampSpot& b) { return a.area > b.area; });
    if (J.spots.size() > 40) J.spots.resize(40);
    for (auto& s : J.spots) {
        int n = 0;
        for (const auto& o : J.spots) n += (o.sec == s.sec && (o.p.x > 0.0f) == (s.p.x > 0.0f) && (o.p.z < mid_z) == (s.p.z < mid_z)) ? 1 : 0;
        s.share = 1.0f / std::sqrt(float(std::max(n, 1)));
    }
    if (static const bool lg = std::getenv("VIBE_LOG_LAMPS") != nullptr; lg) {
        int n[car_lamps::kSections] = {};
        for (const auto& s : J.spots) ++n[s.sec];
        log::infof("[lamps] %s: %zu spots - low %d, lens %d, running %d, tail %d, brake %d, indicators %d + %d, reverse %d", J.dir.c_str(), J.spots.size(),
                   n[car_lamps::Low], n[car_lamps::Lens], n[car_lamps::Drl], n[car_lamps::Tail], n[car_lamps::Brake], n[car_lamps::IndL], n[car_lamps::IndR], n[car_lamps::Rev]);
    }
}

glm::vec4 VulkanEngine::car_lamp_emissive(const JeepState& J, uint8_t sec) const {
    const car_lamps::Level l = car_lamps::level(car_lamps::Section(sec), J.lamp_state(glfwGetTime(), test_bits()));
    const bool lit = l.r + l.g + l.b > 0.0f;
    return glm::vec4(l.r, l.g, l.b, lit ? 2.0f : 0.0f);       // (emissive.a = 2: lit by day as by night)
}

void VulkanEngine::car_lamps_tick(float dt) {
    if (dt <= 0.0f || !globe::current().home) return;
    const double now = glfwGetTime();
    auto step = [&](JeepState& J) {
        if (!J.posed || !J.loaded) { J.lamp_has_prev = false; return; }
        const glm::mat4& B = J.st.body;
        const glm::vec2 f = glm::vec2(-B[2].x, -B[2].z), p(B[3].x, B[3].z);
        float speed = 0.0f, steer = 0.0f;
        if (J.lamp_has_prev && glm::distance(p, J.lamp_p) < 6.0f) {
            const glm::vec2 v = (p - J.lamp_p) / dt;
            const float fl = glm::length(f);
            speed = fl > 1e-4f ? glm::dot(v, f) / fl : 0.0f;
            // (how hard it turns, as a share of full lock: its path's curvature x its wheelbase; + to the right)
            const float w = (J.lamp_f.x * f.y - J.lamp_f.y * f.x) / dt;
            const float wb = std::max(std::abs(J.wheel_pos[2].z - J.wheel_pos[0].z), 1.5f);
            if (std::abs(speed) > 0.8f) steer = std::atan(w * wb / std::abs(speed)) / 0.55f;
        }
        J.lamp_p = p; J.lamp_f = f; J.lamp_has_prev = true;
        J.lamp_speed += (speed - J.lamp_speed) * std::min(1.0f, dt * 6.0f);
        J.lamp_steer += (steer - J.lamp_steer) * std::min(1.0f, dt * 5.0f);
        J.hazard_t = std::max(0.0f, J.hazard_t - dt);
        // (a car a PLAYER drives - here or on another machine - never indicates by itself: its steering is
        // the player's, not a planned turn; the owner, 2026-12-08: "when we turn in car turn signal goes on.
        // not needed". Hazard lights after a crash stay. The traffic still indicates at its turns.)
        if (J.driving || J.net_driven) { J.lamp_ind = car_lamps::Indicate{}; J.lamp_blink = J.hazard_t > 0.0f ? uint8_t(3) : uint8_t(0); }
        else J.lamp_blink = car_lamps::indicate_step(J.lamp_ind, J.lamp_steer, J.lamp_speed, dt, J.hazard_t);
        // (backing: the driven car as soon as its reverse gear is in; every other by how it moves)
        const bool running = J.snd_running || J.driving || J.net_driven;
        J.lamp_rev = (J.driving && J.st.gear < 0) || (running && J.lamp_speed < -0.35f);
        const car_lamps::State s = J.lamp_state(now, test_bits());
        const size_t n = std::min(J.kind.size(), jeep_draw_.size() - std::min(jeep_draw_.size(), J.draw_first));
        for (size_t i = 0; i < n; ++i) {
            const uint8_t sec = J.kind[i];
            if (!sec) continue;
            const car_lamps::Level l = car_lamps::level(car_lamps::Section(sec), s);
            jeep_draw_[J.draw_first + i].emissive = glm::vec4(l.r, l.g, l.b, l.r + l.g + l.b > 0.0f ? 2.0f : 0.0f);
        }
    };
    for (JeepState* c : jeep_all_) if (c) step(*c);
    for (const NpcCar& nc : npc_cars_)
        if (nc.car && nc.agent >= 0 && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) step(*nc.car);
}

// A crash: the hazard lights for a while (car_damage.cpp, jeep.cpp cars_collide).
void VulkanEngine::car_lamps_hazard(JeepState& J, float seconds) { J.hazard_t = std::max(J.hazard_t, seconds); }

void VulkanEngine::car_lamps_glare(std::vector<Vertex>& glow, glm::vec3 eye, glm::vec3 R, glm::vec3 U, float day_k) {
    static const bool old = std::getenv("VIBE_TEST_GLARE_OLD") != nullptr;
    static const bool no_streak = std::getenv("VIBE_NO_LAMP_STREAK") != nullptr;
    const float px = 1.678f / std::max(1.0f, static_cast<float>(render_extent_.height));
    const double now = glfwGetTime();
    auto quad = [&](glm::vec3 p, float hw, float hh, glm::vec3 t) {
        const glm::vec3 a = R * hw, b = U * hh;
        const Vertex q0{ p - a - b, t, { -1.0f, -1.0f } }, q1{ p + a - b, t, { 1.0f, -1.0f } };
        const Vertex q2{ p + a + b, t, { 1.0f, 1.0f } }, q3{ p - a + b, t, { -1.0f, 1.0f } };
        glow.insert(glow.end(), { q0, q1, q2, q0, q2, q3 });
    };
    // (a car from afar: one point a side at each end - the law the lamps of the launch site have, fx.cpp point_glow)
    auto point = [&](glm::vec3 p, glm::vec3 out, float r, glm::vec3 tint, float far_m) {
        const glm::vec3 to = eye - p;
        const float d = glm::length(to);
        const float facing = d > 1e-3f ? glm::dot(to / d, out) : 0.0f;
        if (facing < 0.05f || d > 900.0f) return;
        const float k = glm::smoothstep(0.05f, 0.5f, facing);
        const float fall = d <= far_m ? 1.0f : (far_m / d) * (far_m / d);
        if (fall < 0.004f) return;
        const float rr = std::max(r, d * px * 3.0f) * (0.6f + 0.4f * k);
        quad(p, rr, rr, tint * (k * fall));
    };
    auto car = [&](const JeepState& c) {
        if (!c.posed) return;
        const glm::mat4& B = c.st.body;
        const float dc = glm::distance(eye, glm::vec3(B[3]));
        if (dc > 900.0f) return;
        const car_lamps::State S = c.lamp_state(now, test_bits());
        const glm::vec3 f = -glm::normalize(glm::vec3(B[2]));
        const float far_w = (old || c.spots.empty()) ? 1.0f : glm::smoothstep(45.0f, 75.0f, dc);
        if (far_w > 0.0f) {
            const car_lamps::Level low = car_lamps::level(car_lamps::Low, S), drl = car_lamps::level(car_lamps::Drl, S);
            const car_lamps::Level tail = car_lamps::level(car_lamps::Tail, S), brake = car_lamps::level(car_lamps::Brake, S);
            const float red = std::max(tail.r, brake.r);
            for (int s = 0; s < 2; ++s) {
                if (low.r > 0.0f) point(glm::vec3(B * glm::vec4(c.head[s], 1.0f)) + f * 0.05f, f, old ? 0.42f : 0.16f, glm::vec3(1.0f, 0.95f, 0.85f) * (2.4f * day_k * far_w), 60.0f);
                else if (drl.r > 0.0f && !old) point(glm::vec3(B * glm::vec4(c.head[s], 1.0f)) + f * 0.05f, f, 0.10f, glm::vec3(0.94f, 0.97f, 1.0f) * (0.9f * day_k * far_w), 40.0f);
                if (red > 0.0f) point(glm::vec3(B * glm::vec4(c.tail[s], 1.0f)) - f * 0.05f, -f, old ? (red > 1.0f ? 0.30f : 0.20f) : 0.12f, glm::vec3(1.0f, 0.06f, 0.04f) * ((red > 1.0f ? 1.5f : 0.5f) * far_w), red > 1.0f ? 40.0f : 30.0f);
                const car_lamps::Level ind = car_lamps::level(s == 0 ? car_lamps::IndL : car_lamps::IndR, S);
                if (ind.r > 0.0f && !old) {
                    point(glm::vec3(B * glm::vec4(c.head[s], 1.0f)) + f * 0.05f, f, 0.10f, glm::vec3(1.0f, 0.42f, 0.03f) * (1.1f * far_w), 40.0f);
                    point(glm::vec3(B * glm::vec4(c.tail[s], 1.0f)) - f * 0.05f, -f, 0.10f, glm::vec3(1.0f, 0.42f, 0.03f) * (1.1f * far_w), 40.0f);
                }
            }
        }
        if (far_w >= 1.0f) return;
        car_lamps::Level lv[car_lamps::kSections];
        bool any = false;
        for (int s = 1; s < car_lamps::kSections; ++s) { lv[s] = car_lamps::level(car_lamps::Section(s), S); any |= lv[s].r + lv[s].g + lv[s].b > 0.0f; }
        if (!any) return;
        const glm::mat3 B3(B);
        const float rx = std::abs(glm::dot(glm::normalize(B3[0]), R)), rz = std::abs(glm::dot(glm::normalize(B3[2]), R));
        for (const JeepState::LampSpot& s : c.spots) {
            const car_lamps::Level& l = lv[s.sec];
            if (l.r + l.g + l.b <= 0.0f) continue;
            const glm::vec3 p(B * glm::vec4(s.p, 1.0f));
            const glm::vec3 to = eye - p;
            const float d = glm::length(to);
            if (d < 0.05f) continue;
            const glm::vec3 axis = glm::normalize(B3 * s.axis);
            const bool beam = s.sec == car_lamps::Low;
            // (the spot's outline as the eye sees it: its width across the car and its depth along it, each by how it lies across the view)
            const float w_seen = std::max(s.hw * rx + s.hd * rz, 0.008f);
            const bool red = s.sec == car_lamps::Tail || s.sec == car_lamps::Brake;
            const car_lamps::Glare g = car_lamps::glare(w_seen, s.hh, d, glm::dot(to / d, axis), px, beam, beam ? 60.0f : red ? 35.0f : 40.0f);
            if (g.strength <= 0.0f) continue;
            const float k = g.strength * s.share * 0.45f * (1.0f - far_w) * (red ? 1.0f : day_k);
            const glm::vec3 at = p + axis * 0.03f;
            quad(at, g.half_w, g.half_h, glm::vec3(l.r, l.g, l.b) * k);
            // (the streak across a head lamp one looks into, at night: a thin wide line through its middle)
            if (beam && !no_streak && day_k > 0.9f && g.strength > 0.45f)
                quad(at, g.half_w * 5.0f, std::max(g.half_h * 0.16f, d * px * 1.2f), glm::vec3(l.r, l.g, l.b) * (k * 0.22f * glm::smoothstep(0.45f, 0.9f, g.strength)));
        }
    };
    for (const NpcCar& nc : npc_cars_)
        if (nc.agent >= 0 && nc.car && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) car(*nc.car);
    for (const JeepState* c : jeep_all_) if (c) car(*c);
}

}  // namespace vibe
