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

struct Inputs {
    bool      on = false;                     // a car is smoking (or did within the last seconds)
    bool      volume = false;                 // the smoke itself is in the grid and drawn from it (else: the air only, for the particles)
    glm::vec3 focus{0.0f};                    // the middle of the grid's footprint
    float     floor_y = 0.0f;                 // the road under the car (the grid's bottom follows it)
    glm::vec3 floor_n{0.0f, 1.0f, 0.0f};      // the road's plane there: n . p = floor_d
    float     floor_d = 0.0f;
    bool      box = false;                    // the car's body, solid
    glm::vec3 box_c{0.0f}, box_x{1.0f, 0.0f, 0.0f}, box_z{0.0f, 0.0f, 1.0f}, box_half{1.0f}, box_vel{0.0f};
    std::vector<Source> src;
    std::vector<Lamp> lamps;
};
inline Inputs& inputs() { static Inputs in; return in; }

inline glm::vec3 extent() { return glm::vec3(float(kNX), float(kNY), float(kNZ)) * kCell; }

// Cell (0,0,0)'s corner, in whole cells: the grid moves in steps of a cell so that the smoke in it
// stays where it is in the world. Three cells of it lie under the road (the floor is solid).
inline glm::ivec3 origin_cell(glm::vec3 focus, float floor_y) {
    return glm::ivec3(int(std::floor(focus.x / kCell)) - kNX / 2, int(std::floor(floor_y / kCell)) - 3, int(std::floor(focus.z / kCell)) - kNZ / 2);
}
inline glm::vec3 origin_world(glm::ivec3 c) { return glm::vec3(c) * kCell; }

// WHERE THE GRID LIES. It is not tied to the car: it wants to lie over the smoke. `want` is where the
// smoke is thought to be (a slow average of where it was made, pushed downwind); the grid's middle is
// that, but never so far from the car that a smoking wheel comes nearer than `margin` to a side face
// (the smoke is born inside, never at a face). So: standing, the grid reaches downwind; in a doughnut
// it stays over the ring; driving off, it trails behind the car as far as it can.
inline glm::vec3 focus_for(glm::vec3 want, glm::vec3 car, float reach /* the wheels' distance from the car's middle */, float margin = 2.2f) {
    const glm::vec3 e = extent();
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
inline float inside_weight(glm::vec3 q) {
    if (q.x <= 0.0f || q.y <= 0.0f || q.z <= 0.0f || q.x >= 1.0f || q.y >= 1.0f || q.z >= 1.0f) return 0.0f;
    const glm::vec3 e = extent();
    const float sx = std::min(q.x, 1.0f - q.x) * e.x / kFadeSide, sz = std::min(q.z, 1.0f - q.z) * e.z / kFadeSide;
    const float sy = (1.0f - q.y) * e.y / kFadeTop;
    const float t = glm::clamp(std::min(sx, std::min(sy, sz)), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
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
