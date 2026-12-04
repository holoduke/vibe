#pragma once
// GPU particles, the CPU's side: what to emit (vk_engine/gpu_particles_gpu.cpp sends it to the GPU,
// shaders/gpu_particles.comp simulates and sorts, gpu_particles.vert / .frag draw; docs/ARCHITECTURE.md
// "GPU particles"). No Vulkan here: game code anywhere calls gpup::emit with a burst - a count of
// particles of one kind round a point - and the frame's bursts are packed into requests once a frame.
// Fires (a burning wreck, a blast's crater) are emitters that live on: add_fire, ticked once a frame.
//
// Switches: VIBE_NO_GPU_PARTICLES=1 (nothing emitted; the effects fall back to what they were),
// VIBE_LOG_PARTICLES=1 (once a second: live, in view, emitted, pool empty, collisions, GPU time).
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace vibe::gpup {

// The kinds (shaders/gpu_particles.glsl K_*; the per-kind physics is in gpu_particles.comp).
enum Kind : uint32_t {
    Smoke   = 0,    // buoyant while hot, grows, drifts with the wind, slides along what it meets
    Dust    = 1,    // earth thrown up by wheels and impacts: barely buoyant, grows, settles
    Spark   = 2,    // a hot fleck of metal: falls, bounces, rests and cools; drawn as light
    Debris  = 3,    // a chip of stone, earth, wood: falls, bounces with friction, rests, fades
    Exhaust = 4,    // a rocket's or motor's exhaust smoke: thrown hard, slowed fast, grows fast
    Spray   = 5,    // water droplets: fall, die where they hit
    Flame   = 6,    // a tongue of fire: rises fast, shrinks, light
    TyreSmoke = 7,  // burnt rubber off a sliding tyre: dense, white-blue, rolls with the vortons, hangs 5 - 10 s (engine/car_smoke.h)
};

// A burst of particles. The position is a box of half extents pos_jit round pos; the velocity a ball
// of radius vel_jit round vel - or, with cone > 0, directions within the cone (cos >= cone) round vel
// with the speed taken down by up to speed_jit (a fraction).
struct Burst {
    Kind      kind = Smoke;
    uint32_t  count = 1;
    glm::vec3 pos{0.0f};
    glm::vec3 pos_jit{0.0f};
    glm::vec3 vel{0.0f};
    float     vel_jit = 0.0f;
    float     cone = 0.0f;
    float     speed_jit = 0.0f;
    float     size = 0.3f;          // radius (m)
    float     size_jit = 0.3f;      // +- this fraction
    float     life = 2.0f;          // s
    float     life_jit = 0.3f;      // +- this fraction
    glm::vec3 color{0.5f};          // albedo (sparks, flames: their light's colour)
    float     opacity = 1.0f;       // smoke: how dense; sparks, flames: how bright
    float     floor_y = -1.0e9f;    // the ground under the emitter (world y): a floor where no better is known
    bool      hot = false;          // smoke from a fire: more lift, embers glowing early on
    bool      apart = false;        // tyre smoke that is never the smoke volume's (another car's): drawn inside the volume too
};

// The GPU's request (shaders/gpu_particles.glsl Request), 112 bytes.
struct GpuRequest {
    glm::vec4  pos;     // xyz, -
    glm::vec4  vel;     // xyz, ball radius
    glm::vec4  jit;     // box half extents, radius
    glm::vec4  color;   // rgb, opacity
    glm::vec4  life;    // life, life jitter, floor y, 1 hot / 2 apart
    glm::uvec4 meta;    // first, count, kind, seed
    glm::vec4  extra;   // radius jitter, cone, speed jitter, -
};
static_assert(sizeof(GpuRequest) == 112, "GpuRequest must match gpu_particles.glsl Request");

// On unless VIBE_NO_GPU_PARTICLES=1 and once the renderer said it is ready (set_ready). Effects that
// have an older CPU path keep it when this is false.
bool on();
void set_ready(bool ready);

// Queue a burst for this frame (main thread). Dropped when off.
void emit(const Burst& b);

// Whole spawns due from a rate (per second) over dt, carrying the fraction in acc.
uint32_t take_rate(float& acc, float per_s, float dt);

// Drain this frame's bursts into requests: first = running sum of counts, at most max_requests
// requests and max_particles particles (the rest are dropped and counted). Returns the particles.
uint32_t pack(std::vector<GpuRequest>& out, uint32_t max_particles, uint32_t max_requests, uint32_t frame_seed);

// A fire that burns on at a point (a wreck, a crater): flames, hot smoke, a few sparks; it dies down
// over its last third. size 1 = a car-sized fire.
void add_fire(glm::vec3 pos, float size, float life_s, float floor_y);
void tick_fires(float dt);
size_t fire_count();

// THE AIR ROUND THE SMOKE, set once a frame by whoever makes it (vk_engine/car_smoke.cpp), read by the
// renderer for the simulation and the draw:
//   vortons: pairs of (place, core radius) and (axis x strength now, -): engine/car_smoke.h vorton_velocity;
//   lamps:   pairs of (place, reach) and (colour x strength, -): small lights that light smoke near them
//            (a braking car's tail lamps), on top of what the fog volume carries.
constexpr size_t kMaxVortons = 32, kMaxSmokeLamps = 4;
void set_vortons(const std::vector<glm::vec4>& pairs);
void set_smoke_lamps(const std::vector<glm::vec4>& pairs);
const std::vector<glm::vec4>& vortons();
const std::vector<glm::vec4>& smoke_lamps();
// Smoke quality (the setting `smoke_quality`; VIBE_SMOKE_QUALITY=0|1|2 wins): 0 no tyre smoke or exhaust
// puffs, 1 fewer particles and the plain shading, 2 everything.
void set_smoke_quality(int q);
int  smoke_quality();

struct Stats {
    uint64_t bursts = 0, particles = 0;     // queued since the start
    uint64_t dropped = 0;                   // over the frame's limits
};
const Stats& stats();
void clear_queue();          // (tests)
size_t queued();             // (tests)

}  // namespace vibe::gpup
