// TYRE SMOKE CARRIED BY PARTICLES (ninth round, 2026-12-04; docs/ARCHITECTURE.md "Car smoke", ninth round). The rules of the
// particle layer that lies over the finest smoke grid near the smoking wheels, said without a GPU so they can be tested
// (tests/test_car_smoke.cpp, tag [smoke]); vk_engine/smoke_tracers.cpp runs them on the GPU (shaders/smoke_tracers.comp:
// keep in step), smoke_march.frag draws what they splat.
//
//   TRACERS   up to half a million tiny parcels of smoke, emitted at the contact patch with the throw's velocity, each of
//             equal mass when made. They have no lift or drag of their own beyond a short memory of the throw: they go with
//             the finest grid's air (trilinear, RK2) PLUS the air the vortex blobs below turn. They thin by the grid's own
//             dilution rule (engine/smoke_volume.h dilution_rate, at the grid's density where they are), and spread: each
//             is splatted at a fixed offset of its own that grows with its age (a kernel that widens). Every frame they are
//             splatted afresh into a fine density volume (4 cm) - THE DETAIL BOX - that the march reads instead of the
//             grid where it lies: the particles carry the shape, so every streak and curl turns with the air.
//   VORTONS   a few hundred vortex blobs shed off the tread (along the axle, with a random share), carried by the air, stretched
//             and turned by its gradient, their core growing and their strength falling as the rolls' do (smoke_volume.h
//             rolls_step): their induced air (regularised Biot-Savart) is summed on a 7.5 cm grid over the box and stirs the
//             tracers below the fluid grid's 10 cm.
// Nothing runs when nothing smokes and no tracer is left.
#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::smoketrc {

// THE DETAIL BOX: 4.8 x 2.4 x 4.8 m, the tracers' density in cells of 4 cm, the vortons' air in cells of 7.5 cm.
constexpr int   kBX = 120, kBY = 60, kBZ = 120;
constexpr float kBCell = 0.04f;
constexpr int   kUX = 64, kUY = 32, kUZ = 64;
constexpr float kUCell = 0.075f;
constexpr int   kMaxTracers = 524288;
constexpr int   kMaxVortons = 1024;
constexpr int   kMaxEmitters = 8;               // wheels that emit (the car the finest grid serves; two cars' worth)
constexpr float kFixed = 65536.0f;              // the splat's fixed point: density x this in a uint
constexpr float kFadeSide = 0.5f;               // metres from the box's sides and top over which the march hands over to the grid
inline glm::vec3 box_extent() { return glm::vec3(float(kBX), float(kBY), float(kBZ)) * kBCell; }

// What a quality (`smoke_detail` 0 low .. 3 ultra) gets: the tracers and vortons kept at most (0: the layer is off).
struct Budget { int tracers, vortons; };
inline Budget budget_of(int detail) {
    static const Budget b[4] = { { 0, 0 }, { 131072, 256 }, { 524288, 512 }, { 524288, 1024 } };
    return b[std::clamp(detail, 0, 3)];
}

// The numbers (vk_engine/smoke_tracers.cpp; VIBE_SMOKE_TUNE keys in brackets).
struct Tune {
    float mass_rate = 3.6f;     // [tmass] smoke mass a second off a wheel at full smoke (density x m3: what the finest grid's source puts in)
    float life = 8.0f;          // [tlife] a tracer is dropped after this (s) - the grid holds what is left
    float lifetime_fill = 4.0f; // the seconds of emission the budget is spread over: tracers a second = budget / this
    float r0 = 0.02f;           // [tr0] a tracer's kernel when made (m)
    float nu = 0.0015f;         // [tnu] ... it widens: r^2 grows by 4 x this a second (m2/s)
    float tau = 0.08f;          // [ttau] its memory of the throw (s)
    float lanes = 7.0f;         // [tlanes] the streaks across the tread a tracer is laid on (0: evenly)
    float vrate = 300.0f;       // [vrate] vortons a second off a wheel at full smoke
    float vsigma = 0.03f;       // [vsig] a vorton's core when shed (m)
    float vnu = 0.004f;         // [vnu] ... it grows: sigma^2 by 4 x this a second
    float vgain = 2.0f;         // [vgain] its strength against the shear layer's (circulation U^2/2 a second over the tyre's width)
    float vrand = 0.6f;         // [vrand] the random share of its axis (0: all along the axle)
    float vlink = 0.6f;         // the strength falls at this share of the smoke's dilution rate (as a roll's)
    float vlife = 4.0f;         // a vorton is dropped after this (s)
};

// DUST TRACERS (2026-12-05): a wheel's dust off unmade ground is carried by the same layer (smoke_tracers.comp, an emitter's
// e_vor.w = 1), tracer by tracer, as grit and fine dust: heavier than burnt rubber. The rules (keep in step with pass 4):
//   * the throw is kept longer (grit has inertia: `tau`) and gravity pulls the grit's own velocity down while the coarse share is
//     still in it (`grit` s) - a rooster tail arcs up and back and falls;
//   * all of it falls through the air at `settle` (fine dust), and it is diluted `dilute` times as fast as smoke (what falls out);
//   * on the ground it is laid down: its mass goes at `deposit` a second there;
//   * a dust tracer is `kDustMass` times a smoke tracer's mass (four wheels dusting would fill the ring four times as fast), and
//     its kernel widens twice as fast (dust mixes into a haze, it has no tight streaks after the first second).
// A dust tracer's age is stored negative, -(age + 1), in its record (v_age.w): one bit of kind without a larger record.
constexpr float kDustMass = 4.0f;
struct DustTune {
    float tau = 0.35f;          // s: the grit's memory of the throw
    float grav = 9.81f;         // m/s2 on the grit's own velocity ...
    float grit = 0.7f;          // ... falling off over this (s): then only the fine dust is left
    float settle = 0.18f;       // m/s: the fine dust's fall through the air
    float dilute = 1.6f;        // its dilution against smoke's (engine/smoke_volume.h KindTune::dilute + 1)
    float deposit = 2.5f;       // 1/s: laid down on the ground
};
inline float dust_age_code(float age) { return -(std::max(age, 0.0f) + 1.0f); }
inline bool is_dust_code(float w) { return w < 0.0f; }
inline float age_of_code(float w) { return w < 0.0f ? -w - 1.0f : w; }
// One step of a dust grain (pass 4 for dust: keep in step). `air` the air where it is (the grid's and the vortons'), `own` its own
// velocity (the throw's), `road` the ground's height there. The mass is laid down while it lies on the ground.
struct Grain { glm::vec3 p{0.0f}, own{0.0f}; float age = 0.0f, mass = 1.0f; };
inline void dust_grain_step(Grain& g, glm::vec3 air, float dt, float road, const DustTune& k = DustTune{}) {
    g.own *= std::exp(-dt / k.tau);
    g.own.y -= k.grav * dt * std::exp(-g.age / k.grit);
    g.p += (air + g.own + glm::vec3(0.0f, -k.settle, 0.0f)) * dt;
    if (g.p.y <= road + 0.01f) { g.p.y = road + 0.01f; g.own.y = std::max(g.own.y, 0.0f); g.mass *= std::exp(-k.deposit * dt); }
    g.age += dt;
}

// A tracer's kernel radius at an age (m): it widens as the smoke mixes outwards.
inline float tracer_radius(float age, const Tune& k = Tune{}) { return std::sqrt(k.r0 * k.r0 + 4.0f * k.nu * std::max(age, 0.0f)); }
// A tracer's mass when made (density x m3): the wheel's mass rate at full smoke spread over the tracers a second the budget allows.
inline float tracer_mass(int budget, const Tune& k = Tune{}) { return budget > 0 ? k.mass_rate * k.lifetime_fill / float(budget) : 0.0f; }
// How many tracers a wheel makes in dt for `mass` (its mass this frame, density x m3): equal masses, the rest carried in `acc`.
inline int tracers_for(float mass, float m0, float& acc) {
    if (m0 <= 0.0f) return 0;
    acc += std::max(mass, 0.0f) / m0;
    const int n = int(acc);
    acc -= float(n);
    return n;
}
// The same for vortons: `rate` a second at full smoke, times the smoke (at most 1).
inline int vortons_for(float smoke, float rate, float dt, float& acc) {
    acc += std::clamp(smoke, 0.0f, 1.0f) * rate * std::max(dt, 0.0f);
    const int n = int(acc);
    acc -= float(n);
    return n;
}

// A VORTON: a blob of vorticity, `alpha` = vorticity x volume (m3/s, along its axis), core `sigma`.
struct Vorton { glm::vec3 pos{0.0f}; float sigma = 0.03f; glm::vec3 alpha{0.0f}; float age = 0.0f; };
// The air one vorton turns at p (regularised Biot-Savart): -(1/4pi) (p - x) x alpha / (|p - x|^2 + sigma^2)^1.5
inline glm::vec3 vorton_velocity(const Vorton& v, glm::vec3 p) {
    const glm::vec3 r = p - v.pos;
    const float d2 = glm::dot(r, r) + v.sigma * v.sigma;
    return -glm::cross(r, v.alpha) / (12.566371f * d2 * std::sqrt(d2));
}
// The strength one vorton is shed with (m3/s): a shear layer of speed U sheds U^2/2 of circulation a second; over the tyre's
// width w that is shared by `rate` vortons a second.
inline float vorton_strength(float U, float width, float rate, float gain = 1.0f) { return rate > 0.0f ? gain * 0.5f * U * U * width / rate : 0.0f; }
// One step of a vorton's own life: the core grows, the strength falls at `decay` (1/s): the circling slows while it spreads.
inline void vorton_age(Vorton& v, float dt, float decay, const Tune& k = Tune{}) {
    v.sigma = std::sqrt(v.sigma * v.sigma + 4.0f * k.vnu * dt);
    v.alpha *= std::exp(-decay * dt);
    v.age += dt;
}
// Stretching and turning by the air's gradient J (J[c][r] = d u_r / d x_c, glm's column-major): d alpha / dt = J^T... (alpha . grad) u.
// Held to twice what it was shed with (a 10 cm grid's gradient is rough).
inline glm::vec3 vorton_stretch(glm::vec3 alpha, const glm::mat3& grad_u, float dt, float cap) {
    // (alpha . grad) u = sum_c alpha_c d u / d x_c = grad_u * alpha with columns d u / d x_c
    glm::vec3 a = alpha + dt * (grad_u * alpha);
    const float l = glm::length(a);
    return l > cap && l > 0.0f ? a * (cap / l) : a;
}

// One RK2 (midpoint) step of a place carried by an air field u(p).
template <class F> inline glm::vec3 advect_rk2(glm::vec3 p, float dt, F&& u) {
    const glm::vec3 mid = p + 0.5f * dt * u(p);
    return p + dt * u(mid);
}

// The trilinear splat of a mass at a place (in cells of the box, the cell's middle at i + 0.5): the eight cells and their
// shares (sum 1 inside the box: the mass is kept). Returns how many of the eight lie inside.
struct Splat { glm::ivec3 cell[8]; float w[8]; };
inline Splat splat_of(glm::vec3 g) {
    Splat s;
    const glm::vec3 q = g - 0.5f;
    const glm::ivec3 b = glm::ivec3(glm::floor(q));
    const glm::vec3 f = q - glm::vec3(b);
    for (int k = 0; k < 8; ++k) {
        const glm::ivec3 o(k & 1, (k >> 1) & 1, k >> 2);
        s.cell[k] = b + o;
        s.w[k] = (o.x ? f.x : 1.0f - f.x) * (o.y ? f.y : 1.0f - f.y) * (o.z ? f.z : 1.0f - f.z);
    }
    return s;
}

// The box's corner for a focus (the middle of its footprint) and the road under it: in whole 20 cm steps (it is splatted afresh
// each frame, so it may move; the steps keep it from crawling), its bottom 0.15 m under the road.
inline glm::vec3 box_corner(glm::vec3 focus, float floor_y) {
    const glm::vec3 e = box_extent();
    glm::vec3 c(focus.x - 0.5f * e.x, floor_y - 0.15f, focus.z - 0.5f * e.z);
    return glm::floor(c / 0.2f) * 0.2f;
}
// The march's share of the tracers at a place of the box (q 0..1): 1 inside, 0 at its sides and top (smoke_march.frag: keep in step)
inline float box_weight(glm::vec3 q) {
    if (q.x <= 0.0f || q.y <= 0.0f || q.z <= 0.0f || q.x >= 1.0f || q.y >= 1.0f || q.z >= 1.0f) return 0.0f;
    const glm::vec3 e = box_extent();
    const float s = std::min({ std::min(q.x, 1.0f - q.x) * e.x, std::min(q.z, 1.0f - q.z) * e.z, (1.0f - q.y) * e.y }) / kFadeSide;
    const float t = std::clamp(s, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

}  // namespace vibe::smoketrc
