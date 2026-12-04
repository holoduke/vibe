// The flight model (engine/flight_model.h, which says what it does).
#include "engine/flight_model.h"

#include <algorithm>
#include <cmath>

namespace vibe::flight {

namespace {
constexpr float kG = 9.81f;
float smooth01(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
glm::vec3 safe_norm(glm::vec3 v, glm::vec3 fb) { const float l = glm::length(v); return l > 1e-6f ? v / l : fb; }
}  // namespace

float air_density(float altitude) { return 1.225f * std::exp(-std::max(altitude, 0.0f) / 8500.0f); }

float angle_of_attack(const State& s) {
    const float vf = glm::dot(s.vel, s.fwd), vu = glm::dot(s.vel, s.up);
    if (vf * vf + vu * vu < 1.0f) return 0.0f;
    return std::atan2(-vu, vf);
}

float lift_coefficient(const Airframe& a, float alpha) {
    const float x = std::abs(alpha);
    if (x <= a.alpha_stall) return a.cl0 + a.cl_alpha * alpha;
    // past the stall the flow breaks away: the lift falls to a third over the next 20 degrees
    const float fall = 1.0f - 0.67f * smooth01(a.alpha_stall, a.alpha_stall + 0.35f, x);
    return alpha > 0.0f ? (a.cl0 + a.cl_alpha * a.alpha_stall) * fall
                        : (a.cl0 - a.cl_alpha * a.alpha_stall) * fall;
}

float stall_speed(const Airframe& a, float altitude, float flaps) {
    const float cl_max = a.cl0 + a.cl_alpha * a.alpha_stall + a.cl_flaps * std::clamp(flaps, 0.0f, 1.0f);
    return std::sqrt(2.0f * a.mass * kG / (air_density(altitude) * a.wing_area * cl_max));
}

float bank_angle(const State& s) {
    const glm::vec3 right = glm::cross(s.fwd, s.up);
    // the right wing's drop below the horizon, measured round the nose
    return std::atan2(-right.y, s.up.y);
}

void step(State& s, const Controls& c, const Airframe& a, const Ground& g, float dt) {
    if (s.crashed || dt <= 0.0f) return;
    const glm::vec3 right = glm::cross(s.fwd, s.up);
    const float speed = glm::length(s.vel);
    const glm::vec3 vhat = safe_norm(s.vel, s.fwd);
    const float rho = air_density(s.pos.y);
    const float qbar = 0.5f * rho * speed * speed;
    const float alpha = angle_of_attack(s);
    const float beta = speed > 1.0f ? std::atan2(glm::dot(s.vel, right), std::max(glm::dot(s.vel, s.fwd), 1e-3f)) : 0.0f;
    const float flaps = std::clamp(c.flaps, 0.0f, 1.0f);
    const float gear_ext = c.gear_ext >= 0.0f ? std::clamp(c.gear_ext, 0.0f, 1.0f) : (c.gear_down ? 1.0f : 0.0f);
    const float cl = lift_coefficient(a, alpha) + a.cl_flaps * flaps;     // (the flaps: more camber, more lift at every angle)
    const float weight = a.mass * kG;

    // ---- the forces ----
    glm::vec3 lift_dir = safe_norm(s.up - vhat * glm::dot(s.up, vhat), s.up);
    const float lift = qbar * a.wing_area * cl;
    const float wave = 0.06f * smooth01(260.0f, 330.0f, speed);
    const float drag = qbar * a.wing_area * (a.cd0 + a.cd_flaps * flaps + a.k_induced * cl * cl + wave) + qbar * a.gear_drag * gear_ext;
    const float thrust = (a.thrust * std::clamp(c.throttle, 0.0f, 1.0f) + (c.afterburner ? a.thrust_ab : 0.0f)) * (rho / 1.225f);
    glm::vec3 f_aero = lift_dir * lift - vhat * drag - right * (qbar * a.wing_area * 0.5f * beta);
    glm::vec3 acc = (f_aero + s.fwd * thrust) / a.mass + glm::vec3(0.0f, -kG, 0.0f);
    s.g_load = glm::dot(f_aero + s.fwd * thrust, s.up) / weight;

    // ---- the attitude: rates asked for, reached in ~0.15 s ----
    const float auth = std::clamp(speed / 70.0f, 0.0f, 1.0f);
    const float bank = bank_angle(s);
    glm::vec3 want(0.0f);
    if (s.on_ground) {
        const float pitch_ang = std::asin(std::clamp(s.fwd.y, -1.0f, 1.0f));
        const float lift_frac = std::clamp(lift / weight, 0.0f, 1.0f);
        want.x = -2.5f * bank;                                                     // (the wings level on the gear)
        want.y = c.pitch * a.max_pitch * auth * 0.6f - (1.0f - lift_frac) * 1.2f * std::max(pitch_ang, 0.0f);
        want.z = c.yaw * std::clamp(speed * 0.08f, 0.0f, 0.6f) + c.yaw * a.max_yaw * auth * 0.3f;       // (the nose wheel, and the rudder)
        if (s.belly) want.z = c.yaw * a.max_yaw * auth * 0.15f;                    // (on its belly: no nose wheel, only the rudder a little)
    } else {
        want.x = c.roll * a.max_roll * auth;
        // stick let go: hold the angle of attack that carries the weight in a level turn of this bank
        const float need = weight / std::max(std::cos(std::clamp(bank, -1.2f, 1.2f)), 0.35f);
        const float a_trim = std::clamp((need / std::max(qbar * a.wing_area, 1.0f) - a.cl0 - a.cl_flaps * flaps) / a.cl_alpha, -0.08f, 0.8f * a.alpha_stall);
        const float hold = (1.0f - std::abs(c.pitch)) * 2.2f * (a_trim - alpha) * auth;
        // (the flight computer's angle-of-attack limiter: pulling back gives less and less as the wing nears
        //  its stall - held right at it, the aircraft mushes and sinks instead of flicking into a deep stall)
        const float limiter = c.pitch > 0.0f ? 1.0f - smooth01(0.65f * a.alpha_stall, 1.0f * a.alpha_stall, alpha) : 1.0f;
        want.y = c.pitch * a.max_pitch * auth * limiter + hold;
        if (alpha > a.alpha_stall) want.y -= 1.6f * (alpha - a.alpha_stall);      // (stalled: the nose drops)
        want.z = c.yaw * a.max_yaw * auth + 2.0f * beta * auth;                    // (and weathervanes into the airflow)
    }
    s.rate += (want - s.rate) * (1.0f - std::exp(-dt / 0.15f));
    {
        glm::vec3 f = s.fwd, u = s.up;
        const glm::vec3 r = glm::cross(f, u);
        u = safe_norm(u + r * (s.rate.x * dt), u);                                 // roll
        const glm::vec3 f0 = f;
        f = safe_norm(f + u * (s.rate.y * dt), f);                                 // pitch
        u = safe_norm(u - f0 * (s.rate.y * dt), u);
        f = safe_norm(f + glm::cross(f, u) * (s.rate.z * dt), f);                  // yaw
        u = safe_norm(u - f * glm::dot(u, f), glm::vec3(0.0f, 1.0f, 0.0f));
        s.fwd = f; s.up = u;
    }

    // ---- the path ----
    s.vel += acc * dt;
    s.pos += s.vel * dt;

    // ---- the ground ----
    const float h = g.height ? g.height(s.pos.x, s.pos.z) : 0.0f;
    // (the gear down and locked carries it; otherwise it comes down on its belly - lower)
    const bool gear_ok = gear_ext >= 0.95f && !s.belly;
    const float rest_h = gear_ok ? a.gear_h : a.belly_h;
    const float clear = s.pos.y - rest_h - h;
    s.scrape = 0.0f;
    if (clear <= 0.0f) {
        const float vs = -s.vel.y;
        const float sp = glm::length(s.vel);
        const float pitch_ang = std::asin(std::clamp(s.fwd.y, -1.0f, 1.0f));
        const bool wet = g.water && g.water(s.pos.x, s.pos.z);
        const bool crash = (vs > (gear_ok ? a.crash_vs : 0.6f * a.crash_vs)) || (!gear_ok && sp > kBellyMax) || (std::abs(bank_angle(s)) > 0.45f && sp > 5.0f) ||
                           (pitch_ang < -0.25f) || (wet && sp > 20.0f) || clear < -2.5f;
        if (crash) {
            s.crashed = true; s.impact = std::max(vs, sp * 0.3f);
            s.pos.y = h + a.gear_h * 0.3f;
            return;
        }
        s.pos.y = h + rest_h;
        if (s.vel.y < 0.0f) s.vel.y = 0.0f;
        s.on_ground = true;
        if (!gear_ok) { s.belly = true; s.scrape = glm::length(glm::vec2(s.vel.x, s.vel.z)); }
        // the tyres: no sliding sideways; rolling resistance and the brakes along the way it rolls
        glm::vec3 fg(s.fwd.x, 0.0f, s.fwd.z);
        fg = safe_norm(fg, glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::vec3 rg(-fg.z, 0.0f, fg.x);
        s.vel -= rg * glm::dot(s.vel, rg) * std::min(1.0f, dt * 8.0f);
        const float on_wheels = std::clamp(1.0f - lift / weight, 0.0f, 1.0f);
        const float along = glm::dot(s.vel, fg);
        // (on the belly: metal on the ground, about 0.45 g whatever the brakes do)
        const float mu = s.belly ? 0.45f : 0.02f + 0.55f * std::clamp(c.brake, 0.0f, 1.0f);
        const float decel = mu * kG * std::max(on_wheels, s.belly ? 0.3f : 0.0f) * dt;
        const float na = along > 0.0f ? std::max(0.0f, along - decel) : std::min(0.0f, along + decel);
        s.vel += fg * (na - along);
        if (std::asin(std::clamp(s.fwd.y, -1.0f, 1.0f)) < 0.0f) {                  // (the nose cannot go under the ground line)
            s.fwd = safe_norm(glm::vec3(s.fwd.x, 0.0f, s.fwd.z), s.fwd);
            s.up = safe_norm(s.up - s.fwd * glm::dot(s.up, s.fwd), glm::vec3(0.0f, 1.0f, 0.0f));
            if (s.rate.y < 0.0f) s.rate.y = 0.0f;
        }
    } else {
        s.on_ground = false;
    }
}

}  // namespace vibe::flight
