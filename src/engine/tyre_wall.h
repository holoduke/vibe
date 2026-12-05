#pragma once

// THE TYRE WALLS (2026-12-05; the owner: "on the dirt road we have white and red tires as barricade. make them in
// blender high quality and also when we touch them they should behave like tires bouncing around").
//
// The rules, no engine types (tests: tests/test_tyre_wall.cpp, tag [tyres]); the game's side is
// vk_engine/places/tyre_walls.cpp (the stacks, the physics' bodies, drawing, the network), the model
// tools/track/make_tyre_barrier.py -> assets/track/tyres.mesh; docs/ARCHITECTURE.md "The tyre walls".
//
//  * A TYRE is a used 205/55 R16: 0.63 m across, 0.205 m wide, 9.5 kg, hollow - its mass lies in the tread
//    band and the sidewalls, so it turns harder than a solid disc of its size (inertia below). Rubber on dirt
//    grips (0.9) and bounces (restitution 0.5: dropped from a metre it comes back 25 cm up).
//  * A STACK of 2 - 4 lies one over the other, strapped. While whole it is one body (one stack's worth of mass,
//    it slides and tips as one). A blow that changes its speed by more than kBreakDv at once snaps the straps:
//    the stack becomes its tyres (split: momentum kept, the tyres in the blow's height carry more of it, those
//    above lag and tumble off). A car at walking pace nudges a stack; at 10 km/h and more it scatters it.
//  * ROLLING: a tyre on its edge rolls - on loose dirt an empty tyre's flexing carcass costs kRollCrr of its
//    weight (roll_drag); a tyre that lies flat and spins scrubs that spin away (scrub_spin; the physics has no
//    turning friction of its own). It wobbles and falls flat as it slows (the physics, with its gyroscopic
//    force on).
//  * AT REST (Rest): still for kRestTime - the physics may sleep it; its pose is then what the network sends.
//  * THE CAR FEELS THEM as soft obstacles: the momentum a tyre gained from the car's push is taken from the
//    car (car_push_back); a 9.5 kg tyre does not stop a 1.4 t car - a wall of nine at 50 km/h costs it ~6 km/h.
//  * RESET: a disturbed wall is put back as it was built when nobody is near (should_reset).
//  * NETWORK (host-authoritative): every machine simulates what it sees; the host's poses are the truth -
//    tyres at rest are sent and put there everywhere; a client tells the host what its own car or its shots
//    did to a tyre (its speed after), the host applies it. Event PropBreak with source kSource (protocol 38).

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::tyre_wall {

// ---- the tyre (KEEP IN STEP with tools/track/make_tyre_barrier.py R, HH, RB)
constexpr float kR = 0.315f;          // outer radius (m)
constexpr float kHalfW = 0.1025f;     // half its width (the sidewalls' bulge)
constexpr float kBead = 0.203f;       // the hole's radius
constexpr float kStep = 2.0f * kHalfW; // one tyre over the next in a stack
constexpr float kMass = 9.5f;         // kg
constexpr float kRestitution = 0.5f;  // rubber: dropped from h it rises e^2 h
constexpr float kFriction = 0.9f;     // rubber on dirt, on rubber
constexpr float kRollCrr = 0.08f;     // rolling resistance on loose dirt (an empty tyre's carcass flexes)
constexpr float kScrubMu = 0.6f;      // what turns a flat tyre's spin to a stop (its sidewall on the ground)
constexpr float kBreakDv = 3.0f;      // m/s of the stack's speed changed at once (sideways): the straps snap
constexpr float kBreakDvAny = 7.0f;   // ... any way (a stack that falls over onto the ground is still whole)
constexpr float kRestV = 0.08f, kRestW = 0.25f, kRestTime = 0.6f;    // still: under these for this long

// Inertia of one tyre about its axis and about a diameter (kg m2): a thin tread band and two annular
// sidewalls (a hollow tyre) - about 1.4 x a solid disc's about the axis.
inline glm::vec2 inertia() {
    const float m = kMass, R = kR, r = kBead, h = 2.0f * kHalfW;
    const float m_band = 0.55f * m, m_side = 0.45f * m;          // (the tread with its belts weighs more than the walls)
    const float i_axis = m_band * R * R + m_side * 0.5f * (R * R + r * r);
    const float i_diam = m_band * (0.5f * R * R + h * h / 12.0f) + m_side * (0.25f * (R * R + r * r) + kHalfW * kHalfW);
    return glm::vec2(i_axis, i_diam);
}
inline float solid_disc_axis() { return 0.5f * kMass * kR * kR; }

// ---- a stack's break
// dv: the change of the stack's velocity this step, gravity's part taken off. Strapped stacks keep together
// under a push (a car at walking pace, a player); a blow snaps them.
inline bool stack_breaks(glm::vec3 dv) {
    const float side = std::sqrt(dv.x * dv.x + dv.z * dv.z);
    return side > kBreakDv || glm::length(dv) > kBreakDvAny;
}
// The closing speed of a car (taken as infinitely heavy against a stack of tens of kilograms) that breaks it:
// the stack leaves at (1 + e) v.
inline float break_closing_speed() { return kBreakDv / (1.0f + kRestitution); }

// THE SPLIT: a stack of n tyres moving with v (its middle's velocity) and w (its spin) after the blow `dv` that
// broke it, struck at height `hit_h` above its foot (along its own up `up`): the velocity and spin of each tyre
// (k = 0 at the bottom). Momentum is kept: the tyres the blow struck (centre within a tyre's width of hit_h)
// carry kStruck of the blow's change, those above lag (they were moved only by friction) and tumble - the rest
// is shared so that the sum stays n m v. `com` = the stack's middle, `foot` = its foot (world).
constexpr float kStruck = 1.25f;
inline void split(int n, glm::vec3 foot, glm::vec3 up, glm::vec3 com, glm::vec3 v, glm::vec3 w, glm::vec3 dv, float hit_h,
                  glm::vec3* out_v, glm::vec3* out_w) {
    n = std::clamp(n, 1, 8);
    float share[8], sum = 0.0f;
    for (int k = 0; k < n; ++k) {
        const float hk = (float(k) + 0.5f) * kStep;
        const float d = std::abs(hk - hit_h);
        share[k] = d < kStep ? kStruck : std::max(0.25f, kStruck - 0.5f * (d - kStep + 0.1f) / kStep);
        sum += share[k];
    }
    const float norm_s = float(n) / std::max(sum, 1e-4f);
    glm::vec3 dvh(dv.x, 0.0f, dv.z);
    const float dl = glm::length(dvh);
    const glm::vec3 tumble_axis = dl > 1e-4f ? glm::normalize(glm::cross(up, dvh / dl)) : glm::vec3(0.0f);
    for (int k = 0; k < n; ++k) {
        const glm::vec3 c = foot + up * ((float(k) + 0.5f) * kStep);
        // (the stack's tumble carries each tyre round its middle - but a stack a bumper tipped at once spins far
        //  faster than one that could hold together: the top tyre left at twice the car's speed. Its share is
        //  held to a third of the stack's own speed and a metre a second)
        glm::vec3 spin_v = glm::cross(w, c - com);
        const float sl = glm::length(spin_v), cap = 0.35f * glm::length(v) + 1.0f;
        if (sl > cap) spin_v *= cap / sl;
        const glm::vec3 rigid = v + spin_v;
        const float s = share[k] * norm_s;
        out_v[k] = rigid + dv * (s - 1.0f);                      // (the change it carries instead of the stack's)
        // (one that lags tumbles over the one under it that went: its spin about the blow's cross axis)
        const float lag = std::max(0.0f, 1.0f - s);
        out_w[k] = w + tumble_axis * (lag * dl / kR) * 0.8f;
        if (const float wl = glm::length(out_w[k]); wl > 30.0f) out_w[k] *= 30.0f / wl;      // (rad/s: a tyre flung off spins, it does not whirr)
    }
}

// ---- rolling and scrubbing (each frame, for a tyre awake on the ground)
// axis: the tyre's axis (world, unit); n: the ground's normal; v, w: its velocity and spin; g: gravity (m/s2).
// A tyre is "on its edge" when its axis lies within 30 degrees of level; "flat" when within 35 of upright.
inline bool on_edge(glm::vec3 axis, glm::vec3 n) { return std::abs(glm::dot(axis, n)) < 0.5f; }
inline bool lying_flat(glm::vec3 axis, glm::vec3 n) { return std::abs(glm::dot(axis, n)) > 0.82f; }
// Rolling resistance: the speed along the ground falls by Crr g dt (not below 0), the spin about the axis with it
// (it keeps rolling, not sliding).
inline void roll_drag(glm::vec3& v, glm::vec3& w, glm::vec3 axis, glm::vec3 n, float g, float dt) {
    if (!on_edge(axis, n)) return;
    glm::vec3 vt = v - n * glm::dot(v, n);
    const float sp = glm::length(vt);
    if (sp < 1e-4f) return;
    const float drop = std::min(sp, kRollCrr * g * dt);
    v -= vt / sp * drop;
    const float ws = glm::dot(w, axis);
    const float keep = (sp - drop) / sp;
    w += axis * (ws * keep - ws);
}
// A flat tyre's spin about the ground's normal: the sidewall's friction over its ring turns it down at
// mu m g r_eff / I (r_eff: the ring's mean radius) - the physics' contacts do not.
inline void scrub_spin(glm::vec3& w, glm::vec3 axis, glm::vec3 n, float g, float dt) {
    if (!lying_flat(axis, n)) return;
    const float wn = glm::dot(w, n);
    if (std::abs(wn) < 1e-5f) return;
    const float r_eff = 0.5f * (kR + kBead);
    const float alpha = kScrubMu * kMass * g * r_eff / inertia().x;
    const float wn2 = wn > 0.0f ? std::max(0.0f, wn - alpha * dt) : std::min(0.0f, wn + alpha * dt);
    w += n * (wn2 - wn);
}

// ---- rest
struct Rest { float t = 0.0f; };
inline bool rest_step(Rest& r, glm::vec3 v, glm::vec3 w, float dt) {
    if (glm::length(v) < kRestV && glm::length(w) < kRestW) r.t += dt; else r.t = 0.0f;
    return r.t >= kRestTime;
}

// ---- the car (a body's change of velocity this frame while it touches the car: what the car pays)
// Returns the impulse to give the car (opposite to the tyre's gain), only the share that points along the
// car's way (a tyre that fell on its bonnet does not pull it back), at most `cap`.
inline glm::vec3 car_push_back(float m, glm::vec3 dv_body, glm::vec3 car_v, float cap) {
    glm::vec3 J = -m * glm::vec3(dv_body.x, 0.0f, dv_body.z);
    const float cs = glm::length(glm::vec2(car_v.x, car_v.z));
    if (cs < 0.05f) return glm::vec3(0.0f);
    const glm::vec3 d(car_v.x / cs, 0.0f, car_v.z / cs);
    const float along = glm::dot(J, d);
    if (along >= 0.0f) return glm::vec3(0.0f);              // (it did not take momentum from the car's way)
    J = d * std::max(along, -cap);
    return J;
}

// ---- how fast a struck tyre leaves (2026-12-05, round 2). The car is a moved body to the physics (it does not give):
// a tyre it meets is sent off at the car's speed and its bounce on top - 1.5 x the car's speed, 16 m/s at 40 km/h,
// a lively sight. A tyre barrier takes a blow by crumpling (rubber on rubber, the stack behind): the tyres the bumper
// struck leave at about kLaunchStruck of the car's speed along its way, those above or beside it kLaunchOther.
// Only the part along the car's way is held; sideways and upward stay as the physics made them.
constexpr float kLaunchStruck = 0.85f, kLaunchOther = 0.6f;
inline glm::vec3 launch_cap(glm::vec3 v, glm::vec3 car_v, bool struck) {
    const glm::vec2 c(car_v.x, car_v.z);
    const float sp = glm::length(c);
    if (sp < 1.0f) return v;
    const glm::vec3 dir(c.x / sp, 0.0f, c.y / sp);
    const float lim = (struck ? kLaunchStruck : kLaunchOther) * sp, along = glm::dot(v, dir);
    return along > lim ? v - dir * (along - lim) : v;
}

// ---- when a wall wakes (bodies made for it) and when it is put back
// The reach ahead of a car within which a wall is made loose: the car must meet bodies, not the wall's box.
inline float wake_reach(float speed) { return 3.0f + 0.6f * std::max(speed, 0.0f); }
// all_rest: every tyre of it still; since: seconds since the last one came to rest; nearest: the nearest
// player (eye or car) on the ground plan, m.
constexpr float kResetFar = 220.0f, kResetNear = 45.0f, kResetAfter = 90.0f;
inline bool should_reset(bool all_rest, float since, float nearest) {
    if (nearest > kResetFar) return true;
    return all_rest && since > kResetAfter && nearest > kResetNear;
}

// ---- a bolt against a tyre: the segment a + t d (t 0..1) in the tyre's own frame (axis y, the tyre's middle at
// the origin): the first t it meets the tread's cylinder or a sidewall's ring, or 2.
inline float bolt_hit(glm::vec3 a, glm::vec3 d) {
    float best = 2.0f;
    // the tread: x^2 + z^2 = R^2, |y| <= hw
    const float A = d.x * d.x + d.z * d.z, B = 2.0f * (a.x * d.x + a.z * d.z), C = a.x * a.x + a.z * a.z - kR * kR;
    if (A > 1e-12f) {
        const float disc = B * B - 4.0f * A * C;
        if (disc >= 0.0f) {
            const float t = (-B - std::sqrt(disc)) / (2.0f * A);
            if (t >= 0.0f && t <= 1.0f && std::abs(a.y + d.y * t) <= kHalfW) best = std::min(best, t);
        }
    }
    // the sidewalls: y = +-hw, bead <= rho <= R
    if (std::abs(d.y) > 1e-9f)
        for (float y : { kHalfW, -kHalfW }) {
            const float t = (y - a.y) / d.y;
            if (t < 0.0f || t > 1.0f) continue;
            const float px = a.x + d.x * t, pz = a.z + d.z * t, rho = std::sqrt(px * px + pz * pz);
            if (rho >= kBead && rho <= kR) best = std::min(best, t);
        }
    return best;
}

// ---- a player on foot who walks or runs into a tyre: the impulse (along the way he moves, at his knee)
// m_eff: the player's push - a share of a man's mass at the speed he closes; none below a slow step.
inline float player_push(float closing) {
    if (closing < 0.4f) return 0.0f;
    return 0.35f * 80.0f * std::min(closing, 8.0f) * 0.25f;       // (kg m/s: a run at 6 m/s ~ 42: a stack of three slides, a top tyre falls)
}

// ---- the network: Event PropBreak with source kSource; to = source << 24 | wall << 8 | slot
//   slot: 0..63 a tyre of the wall (its number in it), 128 + s the whole stack s
enum class Op : uint8_t { Wake = 1, Kick = 2, Pose = 3, Rest = 4, Split = 5, Reset = 6 };
constexpr uint8_t kSource = 8;
constexpr int kSlotStack = 128;
struct Msg { Op op = Op::Wake; uint32_t wall = 0; int slot = 0; glm::vec3 a{0.0f}, b{0.0f}; };
// Kick: a = where, b = its velocity after (a client's car or shot); Pose / Rest: a = where (its frame's origin),
// b = its rotation as a vector (axis x angle); Split: b = the blow's change of velocity, a.x = its height.
inline uint32_t to_of(uint32_t wall, int slot) { return (uint32_t(kSource) << 24) | ((wall & 0xFFFFu) << 8) | (uint32_t(slot) & 0xFFu); }
inline bool is_tyre(uint32_t to) { return (to >> 24) == kSource; }
inline void pack(const Msg& m, uint32_t& to, float a[3], float b[3], float& v) {
    to = to_of(m.wall, m.slot);
    a[0] = m.a.x; a[1] = m.a.y; a[2] = m.a.z; b[0] = m.b.x; b[1] = m.b.y; b[2] = m.b.z;
    v = float(uint8_t(m.op));
}
inline bool unpack(uint32_t to, const float a[3], const float b[3], float v, Msg& m) {
    if (!is_tyre(to) || !(v >= 1.0f && v <= 6.0f)) return false;
    for (int k = 0; k < 3; ++k) if (!std::isfinite(a[k]) || !std::isfinite(b[k]) || std::abs(a[k]) > 1e6f || std::abs(b[k]) > 1e4f) return false;
    m.op = Op(uint8_t(v)); m.wall = (to >> 8) & 0xFFFFu; m.slot = int(to & 0xFFu);
    if (m.slot >= 64 && (m.slot < kSlotStack || m.slot >= kSlotStack + 32)) return false;
    m.a = glm::vec3(a[0], a[1], a[2]); m.b = glm::vec3(b[0], b[1], b[2]);
    return true;
}
inline glm::vec3 rotvec(glm::quat q) {
    q = glm::normalize(q);
    if (q.w < 0.0f) q = -q;
    const float s = std::sqrt(std::max(0.0f, 1.0f - q.w * q.w));
    const float ang = 2.0f * std::acos(std::clamp(q.w, -1.0f, 1.0f));
    return s < 1e-6f ? glm::vec3(0.0f) : glm::vec3(q.x, q.y, q.z) / s * ang;
}
inline glm::quat from_rotvec(glm::vec3 r) {
    const float ang = glm::length(r);
    if (ang < 1e-7f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    return glm::angleAxis(ang, r / ang);
}

// ---- how a wall is built: piece p's stacks (three along 2.4 m), how many tyres each, which colour, which tyre is
// unpainted. Deterministic by the piece's number and the stack's (the same on every machine).
struct StackLook { int n = 3; char colour = 'r'; int black = -1; uint32_t seed = 0; };
inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
inline StackLook stack_look(uint32_t global_stack, int stack_in_wall, int stacks_in_wall) {
    StackLook L;
    L.seed = hash32(global_stack * 2654435761u + 17u);
    L.colour = (global_stack % 2u) == 0u ? 'r' : 'w';         // (red and white in turn along the wall)
    L.n = 3;
    if (stack_in_wall == 0 || stack_in_wall == stacks_in_wall - 1) L.n = (L.seed % 3u) == 0u ? 2 : 3;     // (the wall's ends a little lower now and then)
    else if ((L.seed >> 4) % 7u == 0u) L.n = 4;
    if ((L.seed >> 8) % 6u == 0u) L.black = int((L.seed >> 12) % uint32_t(L.n));     // (a replaced tyre, never painted)
    return L;
}

}  // namespace vibe::tyre_wall
