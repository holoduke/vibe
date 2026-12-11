// The flown aircraft's systems and weapons: the numbers (engine/air_weapons.h says what each is).
#include "engine/air_weapons.h"

#include <algorithm>
#include <cmath>

namespace vibe::airw {

namespace {
float smooth01(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
glm::vec3 safe_norm(glm::vec3 v, glm::vec3 fb) { const float l = glm::length(v); return l > 1e-6f ? v / l : fb; }
constexpr float kPi = 3.14159265f;
}  // namespace

bool burner_step(Burner& b, bool key_held, bool pad_press, float throttle_in, float& throttle) {
    if (pad_press) b.latched = !b.latched;
    const bool pulled_back = throttle_in < -0.25f;
    if (pulled_back) b.latched = false;
    const bool want = (key_held || b.latched) && !pulled_back;
    if (want) throttle = 1.0f;                 // (lit: the throttle goes to full at once - it was a second gate before)
    b.lit = want;
    return b.lit;
}

float flaps_notch(float cmd, int dir) {
    static constexpr float kN[3] = { 0.0f, 0.5f, 1.0f };
    int i = cmd < 0.25f ? 0 : cmd < 0.75f ? 1 : 2;
    if (dir > 0) i = std::min(i + 1, 2);
    else if (dir < 0) i = std::max(i - 1, 0);
    else i = (i + 1) % 3;
    return kN[i];
}

float flaps_step(float pos, float cmd, float speed, float dt) {
    const float want = speed > kFlapsBlowUp ? 0.0f : std::clamp(cmd, 0.0f, 1.0f);
    const float d = want - pos, lim = kFlapsRate * dt;
    return pos + std::clamp(d, -lim, lim);
}

void bomb_step(glm::vec3& p, glm::vec3& v, float dt) {
    const float s = glm::length(v);
    v += (glm::vec3(0.0f, -kG, 0.0f) - v * (s * kBombDrag)) * dt;
    p += v * dt;
}

Impact bomb_impact(glm::vec3 p, glm::vec3 v, const std::function<float(float, float)>& ground, float dt, float max_t) {
    Impact r;
    // (the ground is asked only when the bomb could have reached it: after a look that found it c metres clear, not
    //  again before it has travelled c / 2 - it can then only have met ground that rises steeper than 45 degrees.
    //  2026-12-11: the HUD's mark from 2 km up asked 400 times a frame, 1.5 ms)
    int skip = 0;
    for (float t = 0.0f; t < max_t; t += dt) {
        const glm::vec3 p0 = p;
        bomb_step(p, v, dt);
        if (skip > 0) { --skip; continue; }
        const float g = ground ? ground(p.x, p.z) : 0.0f;
        if (p.y > g) skip = std::min(int(0.5f * (p.y - g) / (std::max(glm::length(v), 30.0f) * dt)), 20);
        if (p.y <= g) {
            const float g0 = ground ? ground(p0.x, p0.z) : 0.0f;
            const float a = p0.y - g0, b = p.y - g;            // (where between the two the ground was crossed)
            const float k = a - b > 1e-6f ? std::clamp(a / (a - b), 0.0f, 1.0f) : 1.0f;
            r.at = p0 + (p - p0) * k; r.t = t + dt * k; r.hit = true;
            return r;
        }
    }
    r.at = p; r.t = max_t;
    return r;
}

void round_step(glm::vec3& p, glm::vec3& v, float dt) {
    const float s = glm::length(v);
    v += (glm::vec3(0.0f, -kG, 0.0f) - v * (s * kGunDrag)) * dt;
    p += v * dt;
}

glm::vec3 pn_accel(glm::vec3 mpos, glm::vec3 mvel, glm::vec3 tpos, glm::vec3 tvel, float N) {
    const glm::vec3 r = tpos - mpos;
    const float r2 = glm::dot(r, r);
    if (r2 < 1e-4f) return glm::vec3(0.0f);
    const glm::vec3 vr = tvel - mvel;
    const glm::vec3 omega = glm::cross(r, vr) / r2;            // the line of sight's turn rate (rad/s)
    const glm::vec3 rh = r / std::sqrt(r2);
    const float closing = std::max(-glm::dot(rh, vr), 0.5f * glm::length(mvel));      // (augmented while it is slow off the rail)
    return N * closing * glm::cross(omega, rh);
}

bool seeker_sees(glm::vec3 mpos, glm::vec3 mdir, glm::vec3 tpos, float gimbal) {
    const glm::vec3 to = tpos - mpos;
    const float d = glm::length(to);
    if (d < 1e-3f) return true;
    return glm::dot(to / d, safe_norm(mdir, glm::vec3(0.0f, 1.0f, 0.0f))) >= std::cos(gimbal);
}

void missile_step(Missile& m, bool steer, glm::vec3 tpos, glm::vec3 tvel, float dt) {
    m.t += dt;
    float speed = glm::length(m.vel);
    glm::vec3 dir = safe_norm(m.vel, glm::vec3(0.0f, 1.0f, 0.0f));
    // along the way: the motor while it burns, the air's drag (it bleeds speed after burn-out), gravity's share
    if (m.t < kMslBurn) speed += kMslBoost * dt;
    speed -= (1.5e-4f * speed * speed + kG * dir.y) * dt;
    speed = std::clamp(speed, 40.0f, kMslMax);
    // across it: the guidance (with gravity taken out), limited by what the wings carry at this speed
    glm::vec3 lat(0.0f);
    if (steer && m.t > 0.3f) {                                  // (clear of the rail first)
        lat = pn_accel(m.pos, dir * speed, tpos, tvel) + glm::vec3(0.0f, kG, 0.0f);
        lat -= dir * glm::dot(lat, dir);
        const float q = speed / kMslMax;
        const float lim = std::max(3.0f, kMslMaxG * q * q) * kG;
        const float l = glm::length(lat);
        if (l > lim) lat *= lim / l;
    }
    glm::vec3 grav(0.0f, -kG, 0.0f);
    grav -= dir * glm::dot(grav, dir);                          // (gravity bends the path down where the guidance does not hold it)
    dir = safe_norm(dir + (lat + grav) * (dt / std::max(speed, 1.0f)), dir);
    m.vel = dir * speed;
    m.pos += m.vel * dt;
}

float closest_approach(glm::vec3 m0, glm::vec3 m1, glm::vec3 t0, glm::vec3 t1, float* at) {
    const glm::vec3 d0 = m0 - t0, dd = (m1 - t1) - d0;
    const float l2 = glm::dot(dd, dd);
    const float s = l2 > 1e-9f ? std::clamp(-glm::dot(d0, dd) / l2, 0.0f, 1.0f) : 0.0f;
    if (at) *at = s;
    return glm::length(d0 + dd * s);
}

float time_to_go(glm::vec3 mpos, glm::vec3 mvel, glm::vec3 tpos, glm::vec3 tvel) {
    const glm::vec3 r = tpos - mpos;
    const float d = glm::length(r);
    if (d < 1e-3f) return 0.0f;
    const float closing = -glm::dot(r / d, tvel - mvel);
    return closing > 1.0f ? d / closing : 1e9f;
}

float flare_decoy_odds(float tgo, float aspect_cos, bool afterburner, float flare_age) {
    // timing: too late (under ~0.4 s) the missile's own momentum carries it into the aircraft; too early it
    // finds the aircraft again once the flare has fallen away and burnt out
    float ft;
    if (tgo < 0.4f) ft = 0.1f;
    else if (tgo < 1.0f) ft = 0.1f + 0.9f * smooth01(0.4f, 1.0f, tgo);
    else if (tgo < 3.0f) ft = 1.0f;
    else ft = 1.0f - 0.75f * smooth01(3.0f, 8.0f, tgo);
    // aspect: from behind it looks up the hot tail pipe; from the side the flare outshines the airframe
    const float c = std::clamp(aspect_cos, -1.0f, 1.0f);
    const float fa = c >= 0.0f ? 1.25f + (0.70f - 1.25f) * smooth01(0.3f, 0.9f, c)
                               : 1.25f + (1.00f - 1.25f) * smooth01(0.3f, 0.9f, -c);
    const float fb = afterburner ? 0.6f : 1.0f;
    // the flare: it needs ~0.15 s to burn bright, and fades over its last two seconds
    const float fg = flare_age < 0.15f ? 0.4f + 4.0f * std::max(flare_age, 0.0f) : 1.0f - 0.7f * smooth01(2.5f, kFlareLife, flare_age);
    return std::clamp(0.42f * ft * fa * fb * fg, 0.0f, 0.85f);
}

float salvo_odds(const float* odds, int n) {
    float miss = 1.0f;
    for (int i = 0; i < n; ++i) miss *= 1.0f - std::clamp(odds[i], 0.0f, 1.0f);
    return 1.0f - miss;
}

float missile_damage(float miss) {
    if (miss <= 4.0f) return 100.0f;
    if (miss >= kMslFuse + 2.0f) return 0.0f;
    const float k = 1.0f - (miss - 4.0f) / (kMslFuse + 2.0f - 4.0f);
    return 100.0f * std::pow(k, 1.6f);
}
float engine_power(float hp) { return hp >= 60.0f ? 1.0f : 0.3f + 0.7f * std::max(hp, 0.0f) / 60.0f; }
float control_power(float hp) { return hp >= 40.0f ? 1.0f : 0.55f + 0.45f * std::max(hp, 0.0f) / 40.0f; }
float belly_damage(float touch_speed) { return std::clamp(20.0f + 0.55f * touch_speed, 0.0f, 90.0f); }

bool in_restricted(glm::vec3 p, float agl, const Restricted* zones, int n, float grace) {
    for (int i = 0; i < n; ++i) {
        const Restricted& z = zones[i];
        if (agl < z.top && glm::length(glm::vec2(p.x - z.x, p.z - z.z)) < z.r * grace) return true;
    }
    return false;
}

// ---- the cockpit's sounds ----
float CockpitTones::noise() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return float(rng_) * (2.0f / 4294967296.0f) - 1.0f; }

size_t CockpitTones::read(float* out, size_t frames) {
    const double dt = 1.0 / double(kRate);
    const int m = mode.load(std::memory_order_relaxed);
    const bool g = gun.load(std::memory_order_relaxed);
    const float vol = volume.load(std::memory_order_relaxed);
    const uint32_t cl = clunks.load(std::memory_order_relaxed), po = pops.load(std::memory_order_relaxed);
    if (cl != clunks_seen_) { clunks_seen_ = cl; clunk_env_ = 1.0f; }
    if (po != pops_seen_) { pops_seen_ = po; pop_env_ = 1.0f; }
    const float k_gun = std::exp(-float(dt) / 0.006f), k_clunk = std::exp(-float(dt) / 0.07f), k_pop = std::exp(-float(dt) / 0.04f);
    for (size_t i = 0; i < frames; ++i) {
        t_ += dt;
        float s = 0.0f;
        // THE WARNING: lock - 1 kHz beeps, 0.12 s on, 0.12 off; launch - a warble between 1.6 and 2.1 kHz, 10 a second, never off
        if (m == Lock) {
            ph_ += 1000.0 * dt;
            const bool on = std::fmod(t_, 0.24) < 0.12;
            s += on ? 0.22f * float(std::sin(2.0 * kPi * ph_)) : 0.0f;
        } else if (m == Launch) {
            const bool hi = std::fmod(t_, 0.1) < 0.05;
            ph_ += (hi ? 2100.0 : 1600.0) * dt;
            s += 0.30f * float(std::sin(2.0 * kPi * ph_));
        }
        // THE GUN: a round every 1/kGunRps - a low thump and a crack of noise
        if (g) {
            gun_gate_ += float(dt) * kGunRps;
            if (gun_gate_ >= 1.0f) { gun_gate_ -= 1.0f; gun_env_ = 1.0f; thump_ph_ = 0.0; }
        } else gun_gate_ = 1.0f;                                       // (the first round sounds at once)
        if (gun_env_ > 1e-3f) {
            thump_ph_ += 95.0 * dt;
            const float n = noise();
            lp_ += (n - lp_) * 0.35f;
            s += gun_env_ * (0.7f * float(std::sin(2.0 * kPi * thump_ph_)) + 0.45f * lp_ + 0.15f * n * gun_env_);
            gun_env_ *= k_gun;
        }
        if (clunk_env_ > 1e-3f) { s += clunk_env_ * (0.5f * float(std::sin(2.0 * kPi * 62.0 * t_)) + 0.2f * noise()); clunk_env_ *= k_clunk; }
        if (pop_env_ > 1e-3f) { s += pop_env_ * (0.35f * noise() + 0.2f * float(std::sin(2.0 * kPi * 420.0 * t_))); pop_env_ *= k_pop; }
        out[i] = std::clamp(s * vol, -1.0f, 1.0f);
    }
    return frames;
}

}  // namespace vibe::airw
