// GPU particles, the CPU's side (engine/gpu_particles.h): the frame's queue of bursts, the packing into
// the GPU's requests, and the fires that burn on.
#include "engine/gpu_particles.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vibe::gpup {

namespace {
std::vector<Burst> g_queue;
Stats g_stats;
bool g_ready = false;

struct Fire { glm::vec3 pos; float size, t, life, floor_y; float acc_flame = 0.0f, acc_smoke = 0.0f, acc_spark = 0.0f; uint32_t seed; };
std::vector<Fire> g_fires;

bool env_off() {
    static const bool off = [] { const char* v = std::getenv("VIBE_NO_GPU_PARTICLES"); return v && *v && *v != '0'; }();
    return off;
}
uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; }
float h01(uint32_t& s) { s = hash32(s + 0x9E3779B9u); return float(s >> 8) * (1.0f / 16777216.0f); }
}  // namespace

bool on() { return g_ready && !env_off(); }
void set_ready(bool ready) { g_ready = ready; }

void emit(const Burst& b) {
    if (!on() || b.count == 0) return;
    if (g_queue.size() > 4096) { g_stats.dropped += b.count; return; }   // (nothing drains the queue: the renderer is not running)
    g_queue.push_back(b);
    ++g_stats.bursts;
    g_stats.particles += b.count;
}

uint32_t take_rate(float& acc, float per_s, float dt) {
    acc += std::max(per_s, 0.0f) * std::max(dt, 0.0f);
    const float n = std::floor(acc);
    acc -= n;
    return uint32_t(std::min(n, 100000.0f));
}

uint32_t pack(std::vector<GpuRequest>& out, uint32_t max_particles, uint32_t max_requests, uint32_t frame_seed) {
    out.clear();
    uint32_t total = 0;
    for (const Burst& b : g_queue) {
        if (out.size() >= max_requests || total >= max_particles) { g_stats.dropped += b.count; continue; }
        const uint32_t n = std::min(b.count, max_particles - total);
        if (n < b.count) g_stats.dropped += b.count - n;
        GpuRequest r{};
        r.pos   = glm::vec4(b.pos, 0.0f);
        r.vel   = glm::vec4(b.vel, b.vel_jit);
        r.jit   = glm::vec4(b.pos_jit, b.size);
        r.color = glm::vec4(b.color, b.opacity);
        r.life  = glm::vec4(b.life, b.life_jit, b.floor_y, b.apart ? 2.0f : b.hot ? 1.0f : 0.0f);
        r.meta  = glm::uvec4(total, n, uint32_t(b.kind), hash32(frame_seed * 7919u + uint32_t(out.size()) * 104729u + 1u));
        r.extra = glm::vec4(b.size_jit, b.cone, b.speed_jit, 0.0f);
        out.push_back(r);
        total += n;
    }
    g_queue.clear();
    return total;
}

void add_fire(glm::vec3 pos, float size, float life_s, float floor_y) {
    if (!on()) return;
    if (g_fires.size() >= 24) g_fires.erase(g_fires.begin());       // (the oldest goes)
    Fire f{};
    f.pos = pos; f.size = std::max(size, 0.1f); f.t = 0.0f; f.life = life_s; f.floor_y = floor_y;
    f.seed = hash32(uint32_t(pos.x * 31.0f) ^ hash32(uint32_t(pos.z * 17.0f)) ^ uint32_t(g_fires.size()));
    g_fires.push_back(f);
}

void tick_fires(float dt) {
    if (dt <= 0.0f) return;
    for (Fire& f : g_fires) {
        f.t += dt;
        const float k = 1.0f - glm::smoothstep(0.66f * f.life, f.life, f.t);   // (dying down over the last third)
        const float s = f.size;
        // flames: tongues rising off the burning patch
        if (uint32_t n = take_rate(f.acc_flame, 45.0f * s * k, dt)) {
            Burst b; b.kind = Flame; b.count = n;
            b.pos = f.pos + glm::vec3(0.0f, 0.15f * s, 0.0f); b.pos_jit = glm::vec3(0.9f, 0.2f, 0.9f) * s;
            b.vel = glm::vec3(0.0f, 1.2f, 0.0f) * std::sqrt(s); b.vel_jit = 0.5f;
            b.size = 0.45f * std::sqrt(s); b.size_jit = 0.4f;
            b.life = 0.75f; b.life_jit = 0.35f;
            b.color = glm::vec3(1.0f, 0.55f, 0.2f); b.opacity = 0.8f * (0.3f + 0.7f * k);
            b.floor_y = f.floor_y;
            emit(b);
        }
        // the column of hot smoke: dark, thick, rising and drifting off with the wind
        if (uint32_t n = take_rate(f.acc_smoke, 14.0f * s * (0.35f + 0.65f * k), dt)) {
            Burst b; b.kind = Smoke; b.count = n; b.hot = true;
            b.pos = f.pos + glm::vec3(0.0f, 0.9f * s, 0.0f); b.pos_jit = glm::vec3(0.7f, 0.3f, 0.7f) * s;
            b.vel = glm::vec3(0.0f, 2.2f, 0.0f) * std::sqrt(s); b.vel_jit = 0.6f;
            b.size = 0.8f * std::sqrt(s); b.size_jit = 0.35f;
            b.life = 9.0f; b.life_jit = 0.3f;
            b.color = glm::mix(glm::vec3(0.30f, 0.29f, 0.28f), glm::vec3(0.06f, 0.055f, 0.05f), k);
            b.opacity = 0.55f + 0.3f * k;
            b.floor_y = f.floor_y;
            emit(b);
        }
        // now and then a spark thrown up out of it
        if (uint32_t n = take_rate(f.acc_spark, 4.0f * s * k, dt)) {
            Burst b; b.kind = Spark; b.count = n;
            b.pos = f.pos + glm::vec3(0.0f, 0.5f * s, 0.0f); b.pos_jit = glm::vec3(0.6f, 0.3f, 0.6f) * s;
            b.vel = glm::vec3(0.0f, 4.0f, 0.0f); b.vel_jit = 2.0f;
            b.size = 0.012f; b.life = 1.6f; b.life_jit = 0.4f;
            b.color = glm::vec3(1.0f, 0.5f, 0.15f); b.opacity = 0.5f;
            b.floor_y = f.floor_y;
            emit(b);
        }
    }
    g_fires.erase(std::remove_if(g_fires.begin(), g_fires.end(), [](const Fire& f) { return f.t >= f.life; }), g_fires.end());
}

namespace { std::vector<glm::vec4> g_vortons, g_lamps; }
void set_vortons(const std::vector<glm::vec4>& pairs) { g_vortons = pairs; if (g_vortons.size() > 2 * kMaxVortons) g_vortons.resize(2 * kMaxVortons); }
void set_smoke_lamps(const std::vector<glm::vec4>& pairs) { g_lamps = pairs; if (g_lamps.size() > 2 * kMaxSmokeLamps) g_lamps.resize(2 * kMaxSmokeLamps); }
const std::vector<glm::vec4>& vortons() { return g_vortons; }
const std::vector<glm::vec4>& smoke_lamps() { return g_lamps; }

namespace { int g_smoke_q = 2; }
void set_smoke_quality(int q) { g_smoke_q = std::clamp(q, 0, 2); }
int smoke_quality() {
    static const int env = [] { const char* v = std::getenv("VIBE_SMOKE_QUALITY"); return v && *v ? std::clamp(std::atoi(v), 0, 2) : -1; }();
    return env >= 0 ? env : g_smoke_q;
}

size_t fire_count() { return g_fires.size(); }
const Stats& stats() { return g_stats; }
void clear_queue() { g_queue.clear(); }
size_t queued() { return g_queue.size(); }

}  // namespace vibe::gpup
