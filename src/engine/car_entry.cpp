// GETTING INTO AND OUT OF A CAR: the sequence as numbers (car_entry.h).
#include "engine/car_entry.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::car_entry {

namespace {
constexpr float kPi = 3.14159265f;
float smooth(float k) { k = std::clamp(k, 0.0f, 1.0f); return k * k * (3.0f - 2.0f * k); }
float wrap(float a) { return std::remainder(a, 2.0f * kPi); }
float turn(float a, float b, float k) { return a + wrap(b - a) * smooth(k); }      // (the short way round)
int   rear_hand(const Geom& g) { return g.side < 0.0f ? 1 : 0; }      // (facing the car: the hand toward its back)
int   outer_hand(const Geom& g) { return g.side < 0.0f ? 0 : 1; }     // (facing forward beside it: the hand on the door's side)
float face_car(const Geom& g) { return -g.side * 0.5f * kPi; }
glm::vec3 back_point(const Geom& g) { return reach_point(g) + glm::vec3(g.side * 0.25f, 0.0f, -0.10f); }
}  // namespace

const char* phase_name(Phase p) {
    static const char* n[] = { "walk", "reach", "open", "round", "step in", "shut", "slide", "hands", "done", "pull", "push", "step out", "back", "push shut" };
    const int i = int(p);
    return i >= 0 && i < int(sizeof(n) / sizeof(n[0])) ? n[i] : "?";
}

glm::vec3 reach_point(const Geom& g) { return { g.side * (g.x_out + 0.55f), 0.0f, g.z_latch + 0.40f }; }
glm::vec3 step_in_point(const Geom& g) { return { g.side * std::max(g.x_out + 0.30f, std::abs(g.hip.x) + 0.80f), 0.0f, g.hip.z + 0.05f }; }

glm::vec3 handle(const Geom& g, float open, bool inside) {
    const float h = g.top - g.sill;
    glm::vec3 p = inside ? glm::vec3(g.side * (g.x_out - 0.10f), g.sill + 0.45f * h, g.z_hinge + 0.70f * (g.z_latch - g.z_hinge))
                         : glm::vec3(g.side * (g.x_out + 0.02f), g.sill + g.handle_up * h, g.z_latch - 0.10f);
    // (about the hinge, outward: the back edge goes out to the door's side)
    const float a = g.side * std::clamp(open, 0.0f, 1.0f) * g.open_rad;
    const float hx = g.side * g.x_out, dx = p.x - hx, dz = p.z - g.z_hinge;
    p.x = hx + dx * std::cos(a) + dz * std::sin(a);
    p.z = g.z_hinge - dx * std::sin(a) + dz * std::cos(a);
    return p;
}

Plan plan_enter(const Geom& g, glm::vec3 feet, float yaw) {
    Plan p;
    p.enter = true; p.g = g; p.from = glm::vec3(feet.x, 0.0f, feet.z); p.from_yaw = yaw;
    const glm::vec3 to = g.door ? reach_point(g) : step_in_point(g);
    p.walk = std::clamp(glm::length(to - p.from) / 1.4f, 0.3f, 1.4f);
    float t = 0.0f;
    auto put = [&](Phase ph, float d) { t += d; p.t_end[int(ph)] = t; };
    put(Phase::Walk, p.walk);
    if (g.door) { put(Phase::Reach, 0.30f); put(Phase::Open, 0.45f); put(Phase::Round, 0.45f); }
    put(Phase::StepIn, g.t_in);
    if (g.door) put(Phase::Shut, 0.45f);
    if (g.slide) put(Phase::Slide, 0.70f);
    put(Phase::Hands, 0.30f);
    p.total = t;
    return p;
}

Plan plan_exit(const Geom& g) {
    Plan p;
    p.enter = false; p.g = g;
    float t = 0.0f;
    auto put = [&](Phase ph, float d) { t += d; p.t_end[int(ph)] = t; };
    if (g.door) { put(Phase::Pull, 0.25f); put(Phase::Push, 0.40f); }
    put(Phase::StepOut, 0.9f * g.t_in);
    if (g.door) { put(Phase::Back, 0.40f); put(Phase::PushShut, 0.45f); }
    p.total = t;
    return p;
}

Frame at(const Plan& p, float t) {
    const Geom& g = p.g;
    Frame f;
    // which phase, how far through it
    static const Phase kEnter[] = { Phase::Walk, Phase::Reach, Phase::Open, Phase::Round, Phase::StepIn, Phase::Shut, Phase::Slide, Phase::Hands };
    static const Phase kExit[] = { Phase::Pull, Phase::Push, Phase::StepOut, Phase::Back, Phase::PushShut };
    const Phase* list = p.enter ? kEnter : kExit;
    const int n = p.enter ? 8 : 5;
    float start = 0.0f;
    f.phase = Phase::Done;
    for (int i = 0; i < n; ++i) {
        const float e = p.t_end[int(list[i])];
        if (e <= 0.0f) continue;
        if (t < e) { f.phase = list[i]; f.k = std::clamp((t - start) / std::max(e - start, 1e-3f), 0.0f, 1.0f); break; }
        start = e;
    }
    const glm::vec3 S = reach_point(g), S2 = back_point(g), E = step_in_point(g);
    const float yc = face_car(g);
    const glm::vec3 seat_look = glm::vec3(g.hip.x, g.hip.y + 0.55f, g.hip.z - 10.0f);
    f.seat_x = g.hip.x;
    auto at_seat = [&]() { f.seated = true; f.feet = E; f.yaw = 0.0f; f.look = seat_look; };
    switch (f.phase) {
        // ---- in
        case Phase::Walk: {
            const glm::vec3 to = g.door ? S : E;
            f.feet = glm::mix(p.from, to, smooth(f.k));
            f.yaw = turn(p.from_yaw, g.door ? yc : 0.0f, std::min(1.0f, f.k * 1.4f));
            f.speed = glm::length(to - p.from) / std::max(p.walk, 1e-3f) * 6.0f * f.k * (1.0f - f.k);      // (the slope of the smoothstep)
            f.door = 0.0f;
            f.look = g.door ? handle(g, 0.0f, false) : glm::vec3(g.hip.x, g.hip.y + 0.3f, g.hip.z);
            break;
        }
        case Phase::Reach:
            f.feet = S; f.yaw = yc; f.door = 0.0f;
            f.hold[rear_hand(g)] = true; f.grip[rear_hand(g)] = handle(g, 0.0f, false);
            f.look = handle(g, 0.0f, false);
            break;
        case Phase::Open: {
            f.feet = glm::mix(S, S2, smooth(f.k)); f.yaw = yc;
            f.door = 0.6f * smooth(f.k);
            f.hold[rear_hand(g)] = true; f.grip[rear_hand(g)] = handle(g, f.door, false);
            f.look = handle(g, f.door, false);
            break;
        }
        case Phase::Round:
            f.feet = glm::mix(S2, E, smooth(f.k)); f.yaw = turn(yc, g.in_yaw0, f.k);
            f.speed = glm::length(E - S2) / std::max(p.t_end[int(Phase::Round)] - p.t_end[int(Phase::Open)], 1e-3f);
            f.door = 0.6f + 0.4f * smooth(f.k);
            f.look = glm::vec3(g.hip.x, g.hip.y + 0.2f, g.hip.z);
            break;
        case Phase::StepIn: {
            f.feet = E; f.yaw = g.in_yaw0; f.door = g.door ? 1.0f : -1.0f;
            f.clip = 1; f.clip_k = f.k; f.mirror = g.side > 0.0f;
            // a hand to steady the body: the roof's edge over the door (a low car), the grab handle in
            // the roof (a high one, and climbing the truck's step), the door's top (the others)
            if (g.variant == Variant::High || g.variant == Variant::Climb) {
                if (f.k < 0.65f) { const int h = 1 - outer_hand(g); f.hold[h] = true; f.grip[h] = { g.side * (g.x_out - 0.12f), std::min(g.roof - 0.12f, g.top + 0.05f), g.hip.z - 0.30f }; }      // (over the door's opening)
            } else if (g.variant == Variant::Low) {
                if (f.k < 0.55f) { const int h = 1 - outer_hand(g); f.hold[h] = true; f.grip[h] = { g.side * (g.x_out - 0.04f), g.roof - 0.02f, g.hip.z - 0.10f }; }
            } else if (g.variant == Variant::Normal && g.door) {
                if (f.k < 0.40f) { const int h = outer_hand(g); f.hold[h] = true; glm::vec3 q = handle(g, 1.0f, false); q.y = g.top - 0.05f; f.grip[h] = q; }
            }
            f.look = glm::mix(glm::vec3(g.hip.x, g.hip.y + 0.2f, g.hip.z), seat_look, smooth(f.k));
            break;
        }
        case Phase::Shut:
            at_seat();
            f.door = 1.0f - smooth(f.k);
            if (f.k < 0.85f) { f.hold[outer_hand(g)] = true; f.grip[outer_hand(g)] = handle(g, f.door, true); }
            f.look = glm::mix(handle(g, f.door, true), seat_look, smooth(f.k));
            break;
        case Phase::Slide:
            at_seat();
            f.door = g.door ? 0.0f : -1.0f;
            f.seat_x = glm::mix(g.hip.x, -g.hip.x, smooth(f.k));      // (from the seat it came in at to the wheel's)
            break;
        case Phase::Hands:
            at_seat();
            f.door = g.door ? 0.0f : -1.0f;
            if (g.slide) f.seat_x = -g.hip.x;
            break;
        // ---- out
        case Phase::Pull:
            at_seat(); f.door = 0.0f;
            f.hold[outer_hand(g)] = true; f.grip[outer_hand(g)] = handle(g, 0.0f, true);
            f.look = handle(g, 0.0f, true);
            break;
        case Phase::Push:
            at_seat(); f.door = 0.65f * smooth(f.k);
            f.hold[outer_hand(g)] = true; f.grip[outer_hand(g)] = handle(g, f.door, true);
            f.look = glm::mix(handle(g, f.door, true), glm::vec3(g.side * 4.0f, 1.3f, g.hip.z - 2.0f), smooth(f.k));
            break;
        case Phase::StepOut:
            f.feet = E; f.yaw = 0.0f;
            f.door = g.door ? 0.65f + 0.35f * smooth(std::min(1.0f, f.k * 2.0f)) : -1.0f;
            f.clip = 2; f.clip_k = f.k; f.mirror = g.side > 0.0f;
            f.look = glm::vec3(g.side * 4.0f, 1.4f, g.hip.z - 3.0f);
            break;
        case Phase::Back:
            f.feet = glm::mix(E, S2, smooth(f.k)); f.yaw = turn(g.out_yaw1, yc, f.k);
            f.speed = glm::length(S2 - E) / 0.40f;
            f.door = 1.0f;
            f.look = handle(g, 1.0f, false);
            break;
        case Phase::PushShut:
            f.feet = glm::mix(S2, S, smooth(f.k)); f.yaw = yc;
            f.door = 1.0f - smooth(f.k);
            if (f.k < 0.7f) { f.hold[rear_hand(g)] = true; f.grip[rear_hand(g)] = handle(g, f.door, false); }
            f.look = handle(g, f.door, false);
            break;
        case Phase::Done:
        default:
            if (p.enter) { at_seat(); f.door = g.door ? 0.0f : -1.0f; if (g.slide) f.seat_x = -g.hip.x; }
            else { f.feet = g.door ? S : E; f.yaw = g.door ? yc : g.out_yaw1; f.door = g.door ? 0.0f : -1.0f; f.look = f.feet + glm::vec3(0.0f, 1.6f, 0.0f) + glm::vec3(std::sin(f.yaw), 0.0f, -std::cos(f.yaw)) * 5.0f; }
            break;
    }
    return f;
}

}  // namespace vibe::car_entry
