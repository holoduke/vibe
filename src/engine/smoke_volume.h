// THE SMOKE VOLUME round a smoking car, as the rest of the game sees it (vk_engine/smoke_volume.cpp
// runs it on the GPU, shaders/smoke_fluid.comp is the simulation's passes, shaders/smoke_march.frag
// draws it; car_smoke.cpp fills `inputs()` every frame). Plain data and the rules that can be said
// without a GPU - where the grid lies, when the simulation steps, how the volume fades towards its
// faces, what a spinning tyre does to the air at its tread - so that they can be tested
// (tests/test_car_smoke.cpp, tag [smoke]).
//
// Third round, 2026-12-04: the grid is no longer only the air that carries particles. It holds the
// smoke itself (a density per cell) and is drawn as a volume; the particles take over where the
// grid ends. docs/ARCHITECTURE.md "Car smoke, third round".
#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::smokevol {

constexpr int   kNX = 128, kNY = 48, kNZ = 128;
constexpr float kCell = 0.1f;                 // metres (12.8 x 4.8 x 12.8 m)
constexpr int   kLightDiv = 2;                // the light volume: one cell for 2 x 2 x 2 of the grid's
constexpr int   kMaxSources = 4;              // wheels
constexpr int   kMaxLamps = 4;                // small lamps that light the smoke (tail, brake, an afterfire)
constexpr float kStep = 1.0f / 60.0f;         // the simulation's own step (s)
constexpr int   kMaxSteps = 2;                // ... at most this many a frame
constexpr float kFadeSide = 1.3f;             // metres from a side face over which the volume fades out
constexpr float kFadeTop = 1.0f;              // ... from the top face
// THE OUTER GRID (fourth round, 2026-12-04): the same number of cells, each four of the inner's each way
// (51.2 x 19.2 x 51.2 m). The inner grid is the smoke at the wheels; the outer one is the CLOUD - what
// has left the inner grid goes on in it, rises, rolls and hangs. Where the inner grid lies the outer
// one is not simulated but TOLD (each cell the mean of the inner's 4 x 4 x 4), so what crosses the inner
// grid's faces is the same smoke on both sides; the inner grid's inflow at its faces is the outer's air.
constexpr int   kOuterMul = 4;
constexpr float kCellOuter = kCell * float(kOuterMul);
constexpr float kOuterFadeSide = 5.0f;        // metres from the outer grid's side faces over which it fades out (the particles show there)
constexpr float kOuterFadeTop = 3.0f;
constexpr float kOuterUnder = 3.2f;           // the outer grid's bottom lies this far under the road at the car (land that falls away)
// THE GROUND UNDER THE GRIDS: heights on a lattice of kFloorCell fixed in the world, kFloorN x kFloorN of
// them under the outer grid (which therefore moves in steps of kFloorCell along the ground).
constexpr int   kFloorN = 32;
constexpr float kFloorCell = 1.6f;

// A wheel that smokes: a solid cylinder that turns (the air at its tread goes with it), the place
// its smoke leaves the contact patch, and how much.
struct Source {
    glm::vec3 centre{0.0f};         // the wheel's middle
    float     radius = 0.33f;
    glm::vec3 axle{1.0f, 0.0f, 0.0f};   // unit
    float     half_width = 0.12f;
    glm::vec3 car_vel{0.0f};        // the wheel's own travel (m/s)
    float     spin = 0.0f;          // rad/s about `axle` (right-handed)
    glm::vec3 patch{0.0f};          // where the smoke comes off
    float     smoke = 0.0f;         // 0..1 how hard it smokes
    glm::vec3 throw_vel{0.0f};      // the air's velocity there (m/s)
    float     heat = 0.0f;
};

struct Lamp { glm::vec3 pos{0.0f}; float reach = 3.0f; glm::vec3 color{0.0f}; };

// THE GROUND'S HEIGHTS under the outer grid, kept from frame to frame: the height at the lattice point
// (ix, iz) - the world place ((ix + 0.5) kFloorCell, (iz + 0.5) kFloorCell) - is asked for once and
// stays while that point is under the grid. A store of kFloorN x kFloorN that wraps round: the grid's
// footprint is exactly that many points, so each has its own slot.
struct FloorMap {
    int   kx[kFloorN * kFloorN], kz[kFloorN * kFloorN];
    float h[kFloorN * kFloorN];
    bool  has[kFloorN * kFloorN];
    FloorMap() { clear(); }
    void clear() { for (bool& b : has) b = false; }
    static int slot(int ix, int iz) { return (((iz % kFloorN) + kFloorN) % kFloorN) * kFloorN + (((ix % kFloorN) + kFloorN) % kFloorN); }
    static glm::vec2 place(int ix, int iz) { return glm::vec2((float(ix) + 0.5f) * kFloorCell, (float(iz) + 0.5f) * kFloorCell); }
    bool get(int ix, int iz, float& out) const {
        const int s = slot(ix, iz);
        if (!has[s] || kx[s] != ix || kz[s] != iz) return false;
        out = h[s];
        return true;
    }
    void put(int ix, int iz, float v) { const int s = slot(ix, iz); kx[s] = ix; kz[s] = iz; h[s] = v; has[s] = true; }
    // The footprint whose first lattice point is (x0, z0): at most `budget` of its points that are not
    // known yet are asked for (`sample(x, z)` -> height), those nearest `by` (the car) first - in rings
    // round it. Returns how many are still unknown after that.
    template <class F> int fill(int x0, int z0, glm::vec2 by, int budget, F&& sample) {
        const int cx = glm::clamp(int(std::floor(by.x / kFloorCell)) - x0, 0, kFloorN - 1), cz = glm::clamp(int(std::floor(by.y / kFloorCell)) - z0, 0, kFloorN - 1);
        int missing = 0;
        for (int r = 0; r < kFloorN; ++r)
            for (int j = cz - r; j <= cz + r; ++j) {
                if (j < 0 || j >= kFloorN) continue;
                const bool edge = j == cz - r || j == cz + r;
                for (int i = cx - r; i <= cx + r; i += edge ? 1 : std::max(2 * r, 1)) {
                    if (i < 0 || i >= kFloorN) continue;
                    float v;
                    if (get(x0 + i, z0 + j, v)) continue;
                    if (budget > 0) { --budget; const glm::vec2 p = place(x0 + i, z0 + j); put(x0 + i, z0 + j, sample(p.x, p.y)); }
                    else ++missing;
                }
            }
        return missing;
    }
};

struct Inputs {

    bool      on = false;                     // a car is smoking (or did within the last seconds)
    bool      volume = false;                 // the smoke itself is in the grid and drawn from it (else: the air only, for the particles)
    glm::vec3 focus{0.0f};                    // the middle of the grid's footprint
    glm::vec3 focus_outer{0.0f};              // ... and of the outer grid's
    FloorMap  floor;                          // the ground under the outer grid (car_smoke.cpp fills it, a few points a frame)
    glm::vec3 car{0.0f};                      // the car's middle: near it the road is the car's own plane (floor_n, floor_d)
    float     floor_y = 0.0f;                 // the road under the car (the grid's bottom follows it)
    glm::vec3 floor_n{0.0f, 1.0f, 0.0f};      // the road's plane there: n . p = floor_d
    float     floor_d = 0.0f;
    bool      box = false;                    // the car's body, solid
    glm::vec3 box_c{0.0f}, box_x{1.0f, 0.0f, 0.0f}, box_z{0.0f, 0.0f, 1.0f}, box_half{1.0f}, box_vel{0.0f};
    std::vector<Source> src;
    std::vector<Lamp> lamps;
};
inline Inputs& inputs() { static Inputs in; return in; }
// (what smoke_volume.cpp tells the particles: xyz the outer grid's corner, w 1 = the volume is drawn - a tyre-smoke particle of the smoking car hides inside it)
inline glm::vec4& outer_corner() { static glm::vec4 c(0.0f); return c; }

inline glm::vec3 extent() { return glm::vec3(float(kNX), float(kNY), float(kNZ)) * kCell; }
inline glm::vec3 extent_outer() { return extent() * float(kOuterMul); }

// Cell (0,0,0)'s corner, in whole cells: the grid moves in steps so that the smoke in it stays where it
// is in the world - steps of FOUR cells (one cell of the outer grid: an outer cell is always exactly
// 4 x 4 x 4 inner ones). Three to six cells of it lie under the road (the floor is solid).
inline int floor_to(float v, float step) { return int(std::floor(v / step)); }
inline glm::ivec3 origin_cell(glm::vec3 focus, float floor_y) {
    return glm::ivec3(floor_to(focus.x, kCellOuter) - kNX / (2 * kOuterMul), floor_to(floor_y - 3.0f * kCell, kCellOuter), floor_to(focus.z, kCellOuter) - kNZ / (2 * kOuterMul)) * kOuterMul;
}
// The outer grid's corner in ITS cells: along the ground it moves in steps of the floor lattice.
inline glm::ivec3 origin_cell_outer(glm::vec3 focus, float floor_y) {
    const int per = int(kFloorCell / kCellOuter + 0.5f);
    return glm::ivec3((floor_to(focus.x, kFloorCell) - kFloorN / 2) * per, floor_to(floor_y - kOuterUnder, kCellOuter), (floor_to(focus.z, kFloorCell) - kFloorN / 2) * per);
}
inline glm::vec3 origin_world_outer(glm::ivec3 c) { return glm::vec3(c) * kCellOuter; }
// (the first lattice point of the floor under an outer grid with that corner)
inline glm::ivec2 floor_first(glm::ivec3 outer_cell) { const int per = int(kFloorCell / kCellOuter + 0.5f); return glm::ivec2(outer_cell.x / per, outer_cell.z / per); }
inline glm::vec3 origin_world(glm::ivec3 c) { return glm::vec3(c) * kCell; }

// WHERE THE GRID LIES. It is not tied to the car: it wants to lie over the smoke. `want` is where the
// smoke is thought to be (a slow average of where it was made, pushed downwind); the grid's middle is
// that, but never so far from the car that a smoking wheel comes nearer than `margin` to a side face
// (the smoke is born inside, never at a face). So: standing, the grid reaches downwind; in a doughnut
// it stays over the ring; driving off, it trails behind the car as far as it can.
inline glm::vec3 focus_for(glm::vec3 want, glm::vec3 car, float reach /* the wheels' distance from the car's middle */, float margin = 2.2f, glm::vec3 e = extent()) {
    const float lim_x = std::max(0.5f * e.x - margin - reach, 0.0f), lim_z = std::max(0.5f * e.z - margin - reach, 0.0f);
    glm::vec3 f = want;
    f.x = car.x + glm::clamp(want.x - car.x, -lim_x, lim_x);
    f.z = car.z + glm::clamp(want.z - car.z, -lim_z, lim_z);
    return f;
}

// HOW MUCH OF THE SMOKE AT A PLACE IS THE VOLUME'S (1) AND HOW MUCH THE PARTICLES' (0): 1 inside,
// falling to 0 at the side faces and the top - the volume is drawn times this, a tyre-smoke particle
// times (1 - this), so there is no wall of smoke at a face. q: the place in the grid, 0..1 each way.
// (smoke_march.frag sv_fade and gpu_particles.frag: keep in step.)
// Since the outer grid: with e, fade_side, fade_top the INNER grid's this is the inner grid's share of the
// smoke against the outer grid's (and the share of an outer cell that is told by the inner grid:
// smoke_fluid.comp); with the outer grid's (outer_weight) it is the volume's share against the particles'.
inline float inside_weight(glm::vec3 q, glm::vec3 e = extent(), float fade_side = kFadeSide, float fade_top = kFadeTop) {
    if (q.x <= 0.0f || q.y <= 0.0f || q.z <= 0.0f || q.x >= 1.0f || q.y >= 1.0f || q.z >= 1.0f) return 0.0f;
    const float sx = std::min(q.x, 1.0f - q.x) * e.x / fade_side, sz = std::min(q.z, 1.0f - q.z) * e.z / fade_side;
    const float sy = (1.0f - q.y) * e.y / fade_top;
    const float t = glm::clamp(std::min(sx, std::min(sy, sz)), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float outer_weight(glm::vec3 q) { return inside_weight(q, extent_outer(), kOuterFadeSide, kOuterFadeTop); }

// A ball (centre p, radius r) that lies WHOLLY where outer_weight is 1: a tyre-smoke particle of the smoking car
// there is hidden altogether, so the particles' simulation does not list it for drawing (gpu_particles.glsl
// sv_hidden_whole: keep in step). `corner`: the outer grid's.
inline bool hidden_whole(glm::vec3 p, float r, glm::vec3 corner) {
    const glm::vec3 e = extent_outer();
    const glm::vec3 lo = corner + glm::vec3(kOuterFadeSide + r, r, kOuterFadeSide + r), hi = corner + e - glm::vec3(kOuterFadeSide + r, kOuterFadeTop + r, kOuterFadeSide + r);
    return p.x > lo.x && p.y > lo.y && p.z > lo.z && p.x < hi.x && p.y < hi.y && p.z < hi.z;
}

// THE GROUND AT A PLACE, as the grids take it (smoke_fluid.comp floor_hg: keep in step): the lattice's
// heights between its points, and within 4 m of the car the car's own plane (the lattice is too wide
// for the road's exact height at the tyres), going over to the lattice by 8 m. `h`: kFloorN x kFloorN
// heights, the first at the lattice point `first`.
inline float floor_height(const float* h, glm::ivec2 first, glm::vec2 xz, glm::vec3 car, glm::vec3 plane_n, float plane_d) {
    glm::vec2 g = xz / kFloorCell - 0.5f - glm::vec2(first);
    g = glm::clamp(g, glm::vec2(0.0f), glm::vec2(float(kFloorN - 1)));
    const glm::ivec2 b = glm::min(glm::ivec2(g), glm::ivec2(kFloorN - 2));
    const glm::vec2 f = g - glm::vec2(b);
    const float* r0 = h + b.y * kFloorN + b.x;
    const float lat = glm::mix(glm::mix(r0[0], r0[1], f.x), glm::mix(r0[kFloorN], r0[kFloorN + 1], f.x), f.y);
    const float own = (plane_d - plane_n.x * xz.x - plane_n.z * xz.y) / std::max(plane_n.y, 0.2f);
    return glm::mix(own, lat, glm::smoothstep(4.0f, 8.0f, glm::distance(xz, glm::vec2(car.x, car.z))));
}

// LIGHT THROUGH SMOKE (smoke_march.frag sv_sun: keep in step). What a place in white smoke sends towards
// the eye of the sun's light, as a share of what a white wall facing the sun would: the light that comes
// straight through the smoke towards the sun (optical depth `od`) and is turned once - by the angle
// (`mu` = cos between the view ray and the sun's: 1 looking at the sun) -, plus the light that has been
// turned many times, which goes on deeper and has no direction left. Bounded whatever the angle: smoke
// against a low sun has a bright rim, not a white-out.
inline float hg_phase(float mu, float g) { return (1.0f - g * g) / std::pow(std::max(1.0f + g * g - 2.0f * g * mu, 1e-4f), 1.5f); }
inline float sun_share(float mu, float od, float multi = 0.70f) {
    // (two lobes - forwards and a little back -, each 1 on average over all directions; the forward peak held at 4)
    const float ph = std::min(0.75f * hg_phase(mu, 0.55f) + 0.25f * hg_phase(mu, -0.25f), 4.0f);
    const float once = 0.25f * ph * std::exp(-od);
    const float many = multi * (0.5f * std::exp(-0.25f * od) + 0.5f * std::exp(-0.05f * od));
    return once + many;
}

// THE WIND DOWN AT THE ROAD: the day's wind is the wind where the flags fly; at the height h (m) over the
// road the smoke is carried by this share of it (a seventh at the tyres, a quarter at roof height) -
// what keeps a burnout's smoke round the car instead of blowing it off at flag speed.
// (smoke_fluid.comp wind_at: keep in step; kWindShareMid is what the noise and the motion vectors take.)
inline float wind_share(float h) { return std::min(0.14f + 0.09f * std::sqrt(std::max(h, 0.0f)), 0.36f); }
constexpr float kWindShareMid = 0.25f;

// WHEN THE SIMULATION STEPS. Its own clock: steps of kStep whatever the frame rate (a frame at 160
// a second mostly runs none or one; the same smoke at 40 and at 240 frames a second), at most
// kMaxSteps a frame - a slower frame takes longer steps instead of more (never more than 1/30 s).
// `acc` carries the time not yet simulated. Returns the steps to run now; `dt_step` each one's length.
inline int steps_for(float& acc, float dt, float& dt_step) {
    acc += std::max(dt, 0.0f);
    dt_step = kStep;
    int n = int(acc / kStep);
    if (n <= 0) return 0;
    if (n > kMaxSteps) {
        // (behind: longer steps, and what cannot be caught up is dropped)
        dt_step = std::min(acc / float(kMaxSteps), 2.0f * kStep);
        acc = 0.0f;
        return kMaxSteps;
    }
    acc -= float(n) * kStep;
    return n;
}

// THE AIR AT A SPINNING TYRE: the tread's own velocity at a point on (or near) the wheel - the car's
// travel plus the turn about the axle. Standing on the brake with the wheel spinning forwards, the
// tread at the road goes BACKWARDS, at the top forwards, at the back of the wheel UP: that is what
// drags the smoke round into the arch and throws it out behind. (smoke_fluid.comp wheel_vel: keep in step.)
inline glm::vec3 tread_velocity(const Source& s, glm::vec3 p) {
    const glm::vec3 d = p - s.centre;
    const glm::vec3 rv = d - s.axle * glm::dot(d, s.axle);
    return s.car_vel + glm::cross(s.axle, rv) * s.spin;
}

// A wheel's spin about its axle for a tread speed: `fw` the wheel's forward, `up`; +speed = the car
// would be driven forwards. (Forwards rolling: the top of the wheel goes forwards - a turn about
// up x fw... the axis that makes cross(axis, up * r) point along fw.)
inline glm::vec3 spin_axis(glm::vec3 fw, glm::vec3 up) { return glm::normalize(glm::cross(up, fw)); }

}  // namespace vibe::smokevol
