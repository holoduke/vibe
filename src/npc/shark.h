#pragma once
// SHARKS IN THE SEA (2026-12-03, the owner: "make sharks in the sea with realistic animations").
// The whole animal as numbers: where it is, what it wants, how its body moves. No engine types, no
// drawing - a plain struct and step(dt), the same on any machine that is given the same calls (a
// server module can run it as it is). vk_engine/sharks.cpp shows it; tests/test_shark.cpp, [shark].
//
//   THE SEA      what the sim asks of the world: the bed's height and the surface's at (x, z) (Sea).
//                Where `top` is not above `bed` there is no sea for a shark (land, a river, a lake).
//   A SHARK      cruises to points along the coast at a depth of its own, circles now and then, comes
//                up so that its dorsal fin cuts the surface, keeps out of the shallows (it looks at
//                the water column ahead, left and right and turns to the deeper side) and away from
//                the others. Somebody in the water within its senses: it comes (Stalk), circles ever
//                closer (Orbit), then rushes in with its jaws open (Attack) and bites (an event the
//                engine turns into damage); after a bite it swims off and comes round again. A loud
//                noise (scare): it bolts, deeper, and stays shy for a while. Shot (hurt): it bolts;
//                out of health it thrashes, rolls belly-up and sinks to the bed.
//   HOW IT SWIMS a wave runs down the body from head to tail, small at the head and widest at the
//                tail's tip (pose_spine: the amplitude grows as s^2.3); one tail beat moves it about
//                0.62 of its length, so the beat's rate follows the speed; it beats for a few seconds
//                and glides for one or two; it banks into its turns and its body bends along the
//                path it swims (the bend is the turn's curvature).
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::npc::shark {

struct Sea {
    void* user = nullptr;
    float (*bed)(void* user, float x, float z) = nullptr;      // the seabed's height (m)
    float (*top)(void* user, float x, float z) = nullptr;      // the sea's surface; <= bed: no sea here
    float column(float x, float z) const { return top(user, x, z) - bed(user, x, z); }
};

struct Kind {
    float len;          // m, snout to the tail's tip
    float min_col;      // the least water column it swims in
    float cruise;       // m/s
    float burst;        // m/s
    float bite;         // damage of a bite (0: it never attacks - it comes, circles and leaves)
    float hp;
    float sense;        // how far it notices somebody in the water (m)
    float turn;         // rad/s when cruising
};
inline const Kind& kind(int k) {
    static const Kind kinds[2] = {
        { 4.5f, 2.6f, 1.5f, 9.5f, 34.0f, 100.0f, 55.0f, 0.65f },      // 0 the great white
        { 1.9f, 1.3f, 1.1f, 7.0f, 0.0f,  35.0f,  30.0f, 1.10f },      // 1 a reef shark: curious, harmless
    };
    return kinds[k == 1 ? 1 : 0];
}
// The model's measures at 4.5 m (tools/shark/make_shark.py), scaled by len / 4.5:
constexpr float kModelLen = 4.5f;
constexpr float kOriginBack = 1.35f;        // the model's origin behind the snout's tip
constexpr float kFinTop = 0.92f;            // the dorsal fin's tip above the body's axis
constexpr float kBodyRadius = 0.37f;

enum class Mood : uint8_t { Cruise, Circle, Surface, Stalk, Orbit, Attack, Leave, Flee, Dying, Dead, Held };

struct Shark {
    uint32_t id = 0;
    uint8_t  kind = 0;
    Mood     mood = Mood::Cruise;
    glm::vec3 pos{0.0f};          // the model's origin (on the body's axis, 0.3 of its length behind the snout)
    float yaw = 0.0f;             // forward = (sin yaw, ., -cos yaw)
    float pitch = 0.0f;           // nose up
    float roll = 0.0f;            // > 0: its right side up
    float speed = 1.0f;
    float yaw_rate = 0.0f;        // rad/s (smoothed): the bank and the body's bend follow it
    float phase = 0.0f;           // the tail beat's phase (rad)
    float beat = 0.6f;            // the beat's strength, 0 (a glide) .. 1 (a rush)
    float jaw = 0.0f;             // 0 shut .. 1 wide open
    float hp = 100.0f;
    float mood_t = 0.0f;          // seconds in this mood
    float mood_len = 0.0f;        // how long it lasts (where it has a length)
    glm::vec2 goal{0.0f};         // Cruise: where to; Circle: the centre; Flee: what it flees from
    float depth_frac = 0.5f;      // its own depth, as a share of the water column
    float orbit_r = 10.0f, orbit_dir = 1.0f;
    int   target = -1;            // the prey's index
    float cool = 0.0f;            // seconds until it takes interest in prey again
    float gait_t = 3.0f;          // seconds until the gait changes (beating <-> gliding)
    bool  gliding = false;
    float rush_t = 0.0f;          // > 0: a short burst while cruising
    float probe_t = 0.0f;         // seconds until it looks at the water ahead again
    float steer = 0.0f;           // what that look said: turn (rad, + = right), 0 = the way is clear
    float top = 0.0f, bed = -10.0f;   // the sea here, as of that look
    float dead_t = 0.0f;
    uint32_t rng = 1;
};

struct Prey { glm::vec3 pos{0.0f}; glm::vec3 vel{0.0f}; bool in_water = false; };
struct Bite { uint32_t shark = 0; int prey = 0; float damage = 0.0f; glm::vec3 at{0.0f}; };
struct Events { std::vector<Bite> bites; };

struct World {
    std::vector<Shark> s;
    uint32_t next_id = 1;
    uint32_t rng = 0x9E3779B9u;
    float stream_t = 0.0f;
};

// ---------------------------------------------------------------- small things
inline uint32_t rnd(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
inline float uni(uint32_t& s) { return float(rnd(s) >> 8) * (1.0f / 16777216.0f); }
inline float range(uint32_t& s, float a, float b) { return a + (b - a) * uni(s); }
inline float wrap_pi(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
inline glm::vec2 fwd2(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
inline glm::vec3 fwd3(const Shark& s) { const float c = std::cos(s.pitch); return glm::vec3(std::sin(s.yaw) * c, std::sin(s.pitch), -std::cos(s.yaw) * c); }
inline float yaw_to(glm::vec2 d) { return std::atan2(d.x, -d.y); }
inline float scale_of(const Shark& s) { return kind(s.kind).len / kModelLen; }
inline bool alive(const Shark& s) { return s.mood != Mood::Dying && s.mood != Mood::Dead; }
inline glm::vec3 mouth(const Shark& s) { return s.pos + fwd3(s) * (kOriginBack - 0.35f) * scale_of(s); }
inline float smooth01(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// ---------------------------------------------------------------- how the body moves
// The spine's sideways place (m, at the model's size; + = its right) at `z` metres behind the snout's
// tip (0 .. kModelLen): the travelling wave, plus the bend along the path being swum (`curve` = 1 / the
// turn's radius, + = turning right, in the model's metres). Zero at the model's origin by construction
// of the caller (pose_spine takes it out).
inline float wave_amp(float z, float beat) {
    const float s = std::clamp(z / kModelLen, 0.0f, 1.0f);
    return kModelLen * (0.012f + 0.088f * beat) * (0.03f + 0.97f * std::pow(s, 2.3f));
}
inline float wave_side(float z, float phase, float beat) {
    constexpr float k = 6.2831853f / (1.05f * kModelLen);      // one wave is a little longer than the body
    return wave_amp(z, beat) * std::sin(k * z - phase);
}
// The spine as joints: `z` the joints' places behind the snout (rest, ascending; n of them, and `z_end`
// the last bone's end). Out: each joint's place (x sideways, z back - arc length kept: the body does
// not stretch) and each bone's heading (rad, + = its far end to the right). The model's origin stays
// where it is and the head keeps its heading on average.
inline void pose_spine(const float* z, int n, float z_end, float phase, float beat, float curve, glm::vec2* joint, float* heading) {
    curve = std::clamp(curve, -0.9f / kModelLen, 0.9f / kModelLen);
    float x = 0.0f, zz = z[0];
    float ox = 0.0f, oz = kOriginBack; bool got = false;
    for (int k = 0; k < n; ++k) {
        const float z0 = z[k], z1 = k + 1 < n ? z[k + 1] : z_end, len = z1 - z0, zm = 0.5f * (z0 + z1);
        const float slope = (wave_side(z1, phase, beat) - wave_side(z0, phase, beat)) / std::max(len, 1e-4f);
        const float a = std::atan(slope) + curve * (zm - kOriginBack);
        heading[k] = a;
        joint[k] = glm::vec2(x, zz);
        const float nx = x + std::sin(a) * len, nz = zz + std::cos(a) * len;
        if (!got && z1 >= kOriginBack) { const float f = (kOriginBack - z0) / std::max(len, 1e-4f); ox = x + (nx - x) * f; oz = zz + (nz - zz) * f; got = true; }
        x = nx; zz = nz;
    }
    for (int k = 0; k < n; ++k) { joint[k].x -= ox; joint[k].y += kOriginBack - oz; }
}

// ---------------------------------------------------------------- one shark's step
inline void set_mood(Shark& s, Mood m, float len = 0.0f) { s.mood = m; s.mood_t = 0.0f; s.mood_len = len; }

inline bool pick_goal(Shark& s, const Sea& sea) {
    const Kind& K = kind(s.kind);
    for (int i = 0; i < 6; ++i) {
        const float a = i < 4 ? s.yaw + range(s.rng, -1.7f, 1.7f) : range(s.rng, 0.0f, 6.2831853f);
        const float d = range(s.rng, 40.0f, 110.0f);
        const glm::vec2 g = glm::vec2(s.pos.x, s.pos.z) + fwd2(a) * d, h = glm::vec2(s.pos.x, s.pos.z) + fwd2(a) * (d * 0.5f);
        if (sea.column(g.x, g.y) >= K.min_col * 1.3f && sea.column(h.x, h.y) >= K.min_col) { s.goal = g; return true; }
    }
    s.goal = glm::vec2(s.pos.x, s.pos.z) + fwd2(s.yaw) * 30.0f;
    return false;
}

// Look at the sea: here, and ahead / ahead-left / ahead-right. Sets top, bed and `steer`.
inline void look(Shark& s, const Sea& sea, float need) {
    s.top = sea.top(sea.user, s.pos.x, s.pos.z);
    s.bed = sea.bed(sea.user, s.pos.x, s.pos.z);
    const glm::vec2 p(s.pos.x, s.pos.z);
    const float reach = std::max(7.0f, s.speed * 4.0f);
    auto col = [&](float da, float d) { const glm::vec2 q = p + fwd2(s.yaw + da) * d; return sea.column(q.x, q.y); };
    const float c0 = std::min(col(0.0f, reach), col(0.0f, reach * 0.5f)), cl = col(-0.7f, reach), cr = col(0.7f, reach);
    s.steer = 0.0f;
    if (c0 >= need * 1.15f && cl >= need && cr >= need) return;
    // not clear: to the deeper side - hard if the way ahead is shut
    float side = cr > cl + 0.05f ? 1.0f : cl > cr + 0.05f ? -1.0f : s.orbit_dir;
    if (cl < need && cr < need) {
        // shallow all round ahead: the deepest of eight ways from here
        float best = -1e9f, ba = 3.14159265f;
        for (int i = 1; i < 8; ++i) { const float a = float(i) * 0.7853982f, c = col(a, reach); if (c > best) { best = c; ba = a; } }
        s.steer = wrap_pi(ba);
        return;
    }
    s.steer = side * (c0 < need ? 1.5f : 0.8f);
}

inline void step_one(World& W, Shark& s, const Sea& sea, const Prey* prey, int n_prey, float dt, Events& ev) {
    const Kind& K = kind(s.kind);
    const float sc = K.len / kModelLen;
    s.mood_t += dt;
    s.cool = std::max(0.0f, s.cool - dt);
    if (s.mood == Mood::Held) return;
    if (s.hp <= 0.0f && alive(s)) set_mood(s, Mood::Dying, 2.6f);

    // ---- dying, dead
    if (s.mood == Mood::Dying || s.mood == Mood::Dead) {
        s.top = sea.top(sea.user, s.pos.x, s.pos.z);
        s.bed = sea.bed(sea.user, s.pos.x, s.pos.z);
        const bool dying = s.mood == Mood::Dying;
        s.beat += ((dying ? 1.0f : 0.0f) - s.beat) * std::min(1.0f, dt * (dying ? 6.0f : 0.8f));
        if (dying) s.phase += 6.2831853f * 2.6f * dt;
        s.speed += ((dying ? 0.8f : 0.0f) - s.speed) * std::min(1.0f, dt * 1.2f);
        const float wr = dying ? std::sin(s.mood_t * 7.0f) * 1.4f : 0.0f;
        s.yaw_rate += (wr - s.yaw_rate) * std::min(1.0f, dt * 5.0f);
        s.yaw = wrap_pi(s.yaw + s.yaw_rate * dt);
        const float roll_goal = 3.14159265f * smooth01(0.8f, 5.5f, s.mood_t + (dying ? 0.0f : 2.6f));
        s.roll += (roll_goal - s.roll) * std::min(1.0f, dt * 1.5f);
        s.pitch += (0.0f - s.pitch) * std::min(1.0f, dt * 1.0f);
        s.jaw += ((dying ? 0.5f : 0.3f) - s.jaw) * std::min(1.0f, dt * 3.0f);
        const glm::vec2 f = fwd2(s.yaw);
        s.pos.x += f.x * s.speed * dt; s.pos.z += f.y * s.speed * dt;
        const float rest = s.bed + kBodyRadius * sc + 0.05f;
        s.pos.y = std::max(rest, s.pos.y - (dying ? 0.15f : 0.4f) * dt);
        if (dying && s.mood_t >= s.mood_len) set_mood(s, Mood::Dead);
        if (!dying) s.dead_t += dt;
        return;
    }

    // ---- what it wants
    const glm::vec2 p2(s.pos.x, s.pos.z);
    const bool hunting = s.mood == Mood::Stalk || s.mood == Mood::Orbit || s.mood == Mood::Attack || s.mood == Mood::Leave;
    if (hunting) {
        const bool there = s.target >= 0 && s.target < n_prey && prey[s.target].in_water;
        if (!there || glm::distance(prey[s.target].pos, s.pos) > K.sense * 1.6f) { set_mood(s, Mood::Cruise); s.target = -1; pick_goal(s, sea); }
    } else if (s.mood != Mood::Flee && s.cool <= 0.0f && K.sense > 0.0f) {
        for (int i = 0; i < n_prey; ++i) {
            if (!prey[i].in_water || glm::distance(prey[i].pos, s.pos) > K.sense) continue;
            s.target = i;
            s.orbit_dir = uni(s.rng) < 0.5f ? -1.0f : 1.0f;
            set_mood(s, Mood::Stalk);
            break;
        }
    }

    glm::vec2 want = fwd2(s.yaw);                  // the way it wants to go
    float v_goal = K.cruise, depth_goal = 0.0f;     // depth_goal: its axis under the surface
    bool depth_abs = false; float y_abs = 0.0f;     // or a height it aims at
    float jaw_goal = 0.0f, turn_gain = 1.0f, need = K.min_col;
    const float col = s.top - s.bed;
    const float min_top = (kFinTop + 0.3f) * sc, min_bed = (kBodyRadius + 0.55f) * sc;

    switch (s.mood) {
    case Mood::Cruise: case Mood::Surface: {
        if (s.mood_len <= 0.0f || s.mood_t > s.mood_len || glm::distance(p2, s.goal) < 8.0f) {
            // a new leg: mostly on, sometimes a circle, sometimes up to the surface
            const float r = uni(s.rng);
            s.depth_frac = range(s.rng, 0.2f, 0.75f);
            s.orbit_dir = uni(s.rng) < 0.5f ? -1.0f : 1.0f;
            if (r < 0.16f) {
                s.orbit_r = range(s.rng, 12.0f, 24.0f) * (0.5f + 0.5f * sc);
                const glm::vec2 right(-fwd2(s.yaw).y, fwd2(s.yaw).x);
                s.goal = p2 + right * (s.orbit_dir * s.orbit_r);
                set_mood(s, Mood::Circle, range(s.rng, 18.0f, 40.0f));
            } else {
                pick_goal(s, sea);
                set_mood(s, r < 0.34f && col > 3.0f * sc ? Mood::Surface : Mood::Cruise, range(s.rng, 25.0f, 50.0f));
            }
        }
        want = s.goal - p2;
        v_goal = K.cruise * (s.mood == Mood::Surface ? 0.85f : 1.0f);
        depth_goal = s.mood == Mood::Surface ? (kFinTop - 0.35f) * sc : s.depth_frac * col;
        break;
    }
    case Mood::Circle: {
        const glm::vec2 r = p2 - s.goal; const float d = std::max(glm::length(r), 0.01f);
        const glm::vec2 rn = r / d, tan(-rn.y * s.orbit_dir, rn.x * s.orbit_dir);
        want = tan - rn * std::clamp((d - s.orbit_r) / s.orbit_r, -1.0f, 1.0f) * 1.2f;
        v_goal = K.cruise * 0.9f;
        depth_goal = s.depth_frac * col;
        if (s.mood_t > s.mood_len) { set_mood(s, Mood::Cruise); }
        break;
    }
    case Mood::Stalk: case Mood::Orbit: case Mood::Attack: case Mood::Leave: {
        const Prey& q = prey[s.target];
        const glm::vec2 q2(q.pos.x, q.pos.z), r = p2 - q2; const float d = std::max(glm::length(r), 0.01f);
        depth_abs = true;
        if (s.mood == Mood::Stalk) {
            want = -r; v_goal = K.cruise * 1.7f; y_abs = q.pos.y - 1.2f * sc;
            if (d < 11.0f * (0.5f + 0.5f * sc)) { s.orbit_r = d; set_mood(s, Mood::Orbit, range(s.rng, 14.0f, 26.0f)); }
        } else if (s.mood == Mood::Orbit) {
            // round the prey, the circle drawing in
            const float r_goal = (5.5f + 5.0f * (1.0f - std::min(s.mood_t / std::max(s.mood_len, 1.0f), 1.0f))) * (0.5f + 0.5f * sc);
            const glm::vec2 rn = r / d, tan(-rn.y * s.orbit_dir, rn.x * s.orbit_dir);
            want = tan - rn * std::clamp((d - r_goal) / r_goal, -1.0f, 1.0f) * 1.3f;
            v_goal = K.cruise * 1.4f; y_abs = q.pos.y - 1.0f * sc; turn_gain = 1.6f;
            if (s.mood_t > s.mood_len) {
                if (K.bite > 0.0f) set_mood(s, Mood::Attack, 7.0f);
                else { s.cool = 45.0f; s.target = -1; set_mood(s, Mood::Cruise); pick_goal(s, sea); }
            }
        } else if (s.mood == Mood::Attack) {
            const glm::vec3 m = mouth(s);
            const float lead = std::min(glm::distance(q.pos, m) / std::max(s.speed, 1.0f), 1.0f);
            const glm::vec3 aim = q.pos + q.vel * lead;
            want = glm::vec2(aim.x, aim.z) - p2;
            // (the rush only once it points at the prey: slow it turns tighter than its prey is near)
            const float off = std::abs(wrap_pi(yaw_to(want) - s.yaw));
            v_goal = glm::mix(K.cruise * 1.2f, K.burst, smooth01(0.9f, 0.25f, off)); y_abs = aim.y - 0.25f * sc; turn_gain = 2.4f; need = K.min_col * 0.55f;
            const float dm = glm::distance(q.pos, m);
            jaw_goal = smooth01(5.0f, 1.6f, dm);
            if (dm < 0.95f * (0.6f + 0.4f * sc)) {
                ev.bites.push_back({ s.id, s.target, K.bite, m });
                s.jaw = 0.15f;                                   // (snapped shut)
                set_mood(s, Mood::Leave, range(s.rng, 3.0f, 4.5f));
            } else if (s.mood_t > s.mood_len) set_mood(s, Mood::Orbit, range(s.rng, 8.0f, 14.0f));
        } else {
            // after a bite: on and away, then round again
            want = fwd2(s.yaw) + r / d * 0.4f; v_goal = K.burst * 0.55f; y_abs = q.pos.y - 2.0f * sc; need = K.min_col * 0.8f;
            if (s.mood_t > s.mood_len) { s.orbit_dir = -s.orbit_dir; set_mood(s, Mood::Orbit, range(s.rng, 8.0f, 16.0f)); }
        }
        break;
    }
    case Mood::Flee: {
        want = p2 - s.goal;
        if (glm::dot(want, want) < 1e-4f) want = fwd2(s.yaw);
        const float u = std::min(s.mood_t / std::max(s.mood_len, 1.0f), 1.0f);
        v_goal = glm::mix(K.burst * 0.9f, K.cruise * 2.0f, u);
        depth_goal = 0.8f * col; turn_gain = 2.2f;
        if (s.mood_t > s.mood_len) { s.cool = 30.0f; set_mood(s, Mood::Cruise); pick_goal(s, sea); }
        break;
    }
    default: break;
    }

    // ---- the others: keep apart
    float sep_y = 0.0f;
    for (const Shark& o : W.s) {
        if (o.id == s.id || !alive(o)) continue;
        const glm::vec3 r3 = s.pos - o.pos;
        const float R = 0.8f * (K.len + kind(o.kind).len) + 2.0f, d = glm::length(r3);
        if (d >= R || d < 1e-3f) continue;
        const glm::vec2 away = glm::vec2(r3.x, r3.z) / std::max(glm::length(glm::vec2(r3.x, r3.z)), 0.05f);
        const float wl = std::max(glm::length(want), 1e-3f);
        // (away, and to its own right of the other - two that meet head on pass each other; one over, one under)
        want = want / wl + (away + glm::vec2(-away.y, away.x) * 0.8f) * (1.0f - d / R) * 2.2f;
        sep_y += (s.id > o.id ? 1.0f : -1.0f) * (1.0f - d / R) * 2.5f * sc;
    }

    // ---- the sea ahead (looked at four times a second)
    s.probe_t -= dt;
    if (s.probe_t <= 0.0f) { s.probe_t = 0.25f; look(s, sea, need); }
    float yaw_goal = glm::dot(want, want) > 1e-6f ? yaw_to(want) : s.yaw;
    if (s.steer != 0.0f) { yaw_goal = s.yaw + s.steer; turn_gain = std::max(turn_gain, 2.0f); }

    // ---- turning: the rate eases to what the heading asks, the bank follows the rate
    const float w_max = K.turn * turn_gain;
    const float w_goal = std::clamp(wrap_pi(yaw_goal - s.yaw) * 1.5f, -w_max, w_max);
    s.yaw_rate += (w_goal - s.yaw_rate) * std::min(1.0f, dt * 3.0f);
    s.yaw = wrap_pi(s.yaw + s.yaw_rate * dt);
    const float roll_goal = std::clamp(-s.yaw_rate * (0.35f + 0.09f * s.speed), -0.7f, 0.7f);
    s.roll += (roll_goal - s.roll) * std::min(1.0f, dt * 2.5f);

    // ---- the gait: beat, glide, now and then a rush
    const bool easy = s.mood == Mood::Cruise || s.mood == Mood::Circle || s.mood == Mood::Surface;
    s.gait_t -= dt;
    if (s.gait_t <= 0.0f) {
        s.gliding = easy && !s.gliding;
        s.gait_t = s.gliding ? range(s.rng, 1.4f, 3.0f) : range(s.rng, 4.0f, 10.0f);
        if (easy && !s.gliding && uni(s.rng) < 0.10f) s.rush_t = range(s.rng, 1.0f, 1.8f);
    }
    if (!easy) { s.gliding = false; s.rush_t = 0.0f; }
    if (s.rush_t > 0.0f) { s.rush_t -= dt; v_goal = K.cruise * 3.0f; }
    const float beat_goal = s.gliding ? 0.08f : std::clamp(0.45f + 0.6f * (v_goal - s.speed) / std::max(v_goal, 0.5f) + 0.45f * v_goal / K.burst, 0.3f, 1.0f);
    s.beat += (beat_goal - s.beat) * std::min(1.0f, dt * 2.5f);
    const float quick = (s.mood == Mood::Attack || s.mood == Mood::Flee || s.rush_t > 0.0f) ? 2.6f : 0.9f;
    s.speed += (s.gliding ? -0.13f * s.speed : (v_goal - s.speed) * quick) * dt;
    s.speed = std::clamp(s.speed, 0.25f, K.burst * 1.1f);
    // one beat carries it 0.62 of its length (less in a glide: the tail only trims)
    const float hz = s.speed / (0.62f * K.len) * (s.gliding ? 0.35f : 1.0f);
    s.phase += 6.2831853f * hz * dt;
    if (s.phase > 6.2831853f) s.phase -= 6.2831853f;

    // ---- depth
    float y_lo = s.bed + min_bed;
    float y_hi = s.top - (s.mood == Mood::Surface ? (kFinTop - 0.35f) * sc : (s.mood == Mood::Attack ? kBodyRadius * sc : min_top));
    if (y_hi < y_lo) y_hi = y_lo = 0.5f * (y_hi + y_lo);
    const float y_goal = std::clamp((depth_abs ? y_abs : s.top - depth_goal) + sep_y, y_lo, y_hi);
    const float p_max = s.mood == Mood::Attack ? 0.75f : 0.4f;
    const float pitch_goal = std::clamp((y_goal - s.pos.y) * 0.22f, -p_max, p_max);
    s.pitch += (pitch_goal - s.pitch) * std::min(1.0f, dt * 1.6f);
    s.jaw += (jaw_goal - s.jaw) * std::min(1.0f, dt * 9.0f);

    // ---- on
    const glm::vec3 f = fwd3(s);
    s.pos += f * (s.speed * dt);
    // (never through the surface or the bed, whatever the look said a moment ago)
    s.pos.y = std::clamp(s.pos.y, s.bed + kBodyRadius * sc + 0.1f, std::max(s.top - kBodyRadius * sc * 0.5f, s.bed + kBodyRadius * sc + 0.1f));
}

inline void step(World& W, const Sea& sea, const Prey* prey, int n_prey, float dt, Events& ev) {
    dt = std::clamp(dt, 0.0f, 0.1f);
    for (Shark& s : W.s) step_one(W, s, sea, prey, n_prey, dt, ev);
}

// ---------------------------------------------------------------- the population: near the eyes, freed far off
struct StreamRule { int want = 5; float r_in = 110.0f, r_out = 190.0f, r_free = 290.0f; };

inline Shark make(World& W, int k, glm::vec3 pos, float yaw) {
    Shark s;
    s.id = W.next_id++;
    s.kind = uint8_t(k);
    s.rng = (s.id * 0x9E3779B9u) ^ W.rng; if (!s.rng) s.rng = 1;
    s.pos = pos; s.yaw = yaw;
    s.hp = kind(k).hp;
    s.speed = kind(k).cruise;
    s.phase = range(s.rng, 0.0f, 6.28f);
    s.depth_frac = range(s.rng, 0.25f, 0.7f);
    s.gait_t = range(s.rng, 2.0f, 8.0f);
    s.goal = glm::vec2(pos.x, pos.z);
    return s;
}

inline void stream(World& W, const Sea& sea, const glm::vec3* eyes, int n_eyes, float dt, const StreamRule& R = StreamRule()) {
    W.stream_t -= dt;
    if (W.stream_t > 0.0f || n_eyes <= 0) return;
    W.stream_t = 0.5f;
    auto nearest = [&](glm::vec3 p) { float d = 1e9f; for (int i = 0; i < n_eyes; ++i) d = std::min(d, glm::distance(glm::vec2(p.x, p.z), glm::vec2(eyes[i].x, eyes[i].z))); return d; };
    for (size_t i = 0; i < W.s.size();) {
        const Shark& s = W.s[i];
        const float d = nearest(s.pos);
        const bool free = s.mood == Mood::Held ? false : d > R.r_free || (s.mood == Mood::Dead && (s.dead_t > 120.0f || d > 150.0f));
        if (free) W.s.erase(W.s.begin() + long(i)); else ++i;
    }
    int n = 0;
    for (const Shark& s : W.s) if (alive(s) && s.mood != Mood::Held) ++n;
    if (n >= R.want) return;
    // one try each half second, round one of the eyes
    const glm::vec3 e = eyes[rnd(W.rng) % uint32_t(n_eyes)];
    const float a = range(W.rng, 0.0f, 6.2831853f), d = range(W.rng, R.r_in, R.r_out);
    const glm::vec2 p = glm::vec2(e.x, e.z) + fwd2(a) * d;
    const int k = (W.next_id % 5u) >= 3u ? 1 : 0;
    const float top = sea.top(sea.user, p.x, p.y), bed = sea.bed(sea.user, p.x, p.y);
    if (top - bed < kind(k).min_col * 1.5f) return;
    for (int i = 0; i < n_eyes; ++i) if (glm::distance(glm::vec2(eyes[i].x, eyes[i].z), p) < R.r_in * 0.9f) return;
    W.s.push_back(make(W, k, glm::vec3(p.x, bed + (top - bed) * 0.5f, p.y), range(W.rng, -3.14f, 3.14f)));
    look(W.s.back(), sea, kind(k).min_col);
}

// ---------------------------------------------------------------- what happens to them
// A loud noise at `at` (a shot, a blast) heard within `reach`: they bolt.
inline void scare(World& W, glm::vec3 at, float reach) {
    for (Shark& s : W.s) {
        if (!alive(s) || s.mood == Mood::Held || glm::distance(s.pos, at) > reach) continue;
        if (s.mood == Mood::Flee && s.mood_t < 2.0f) continue;
        s.goal = glm::vec2(at.x, at.z);
        s.target = -1;
        set_mood(s, Mood::Flee, range(s.rng, 8.0f, 14.0f));
    }
}

// The segment a -> b against the bodies (a capsule from the snout to the tail's stalk). Returns the
// shark's index or -1; t: where along the segment.
inline int hit(const World& W, glm::vec3 a, glm::vec3 b, float& t) {
    int best = -1; t = 2.0f;
    for (size_t i = 0; i < W.s.size(); ++i) {
        const Shark& s = W.s[i];
        const float sc = scale_of(s), r = kBodyRadius * sc * 1.1f;
        const glm::vec3 f = fwd3(s), c0 = s.pos + f * (kOriginBack - 0.3f) * sc, c1 = s.pos - f * (3.9f - kOriginBack) * sc;
        // closest points of two segments
        const glm::vec3 d1 = b - a, d2 = c1 - c0, r0 = a - c0;
        const float A = glm::dot(d1, d1), E = glm::dot(d2, d2), F = glm::dot(d2, r0);
        if (A < 1e-9f || E < 1e-9f) continue;
        const float C = glm::dot(d1, r0), B = glm::dot(d1, d2), den = A * E - B * B;
        float u = den > 1e-9f ? std::clamp((B * F - C * E) / den, 0.0f, 1.0f) : 0.0f;
        float v = std::clamp((B * u + F) / E, 0.0f, 1.0f);
        u = std::clamp((B * v - C) / A, 0.0f, 1.0f);
        const float gap = glm::distance(a + d1 * u, c0 + d2 * v);
        if (gap > r) continue;
        u = std::max(0.0f, u - std::sqrt(r * r - gap * gap) / std::sqrt(A));      // (about where it goes in, not where it is nearest the spine)
        if (u < t) { t = u; best = int(i); }
    }
    return best;
}

// Shot (or struck): it loses health and bolts from where the hurt came from.
inline void hurt(World& W, int i, float damage, glm::vec3 from) {
    if (i < 0 || size_t(i) >= W.s.size()) return;
    Shark& s = W.s[size_t(i)];
    if (!alive(s)) return;
    s.hp -= damage;
    if (s.hp > 0.0f && s.mood != Mood::Held) { s.goal = glm::vec2(from.x, from.z); s.target = -1; set_mood(s, Mood::Flee, range(s.rng, 9.0f, 15.0f)); }
}

}  // namespace vibe::npc::shark
