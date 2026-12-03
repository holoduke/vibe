// THE EARTH A BOMB THROWS UP (2026-12-03, the owner: "when bomb falls show lots of dirt flying away with
// cool physics").
//
// What a ground burst had: 90 or so chips in a narrow upward cone, and the fireball. Now a big one
// (size >= 0.9: whatever leaves a crater) throws its crater out - all of it GPU particles
// (engine/gpu_particles.h: ballistic, drag, bounce with friction on the depth buffer and the height map,
// rest, fade; nothing is simulated or drawn on the CPU):
//   the fountain      fine soil in a wide cone, clods in a steeper one, stones flatter and further;
//   the big clods     a dozen and a half lumps the size of a football, each thrown on its own path. The
//                     CPU flies a twin of each (the same gravity and drag as gpu_particles.comp kGrav /
//                     kDrag for debris: keep in step) only to know where and when it lands - there it
//                     bursts: a puff of dust and a handful of crumbs (the "secondary puffs");
//   a road hit        slabs and chips of asphalt among it, and black grit in the dust;
//   the dust ring     a ring of dust thrown out flat along the ground from the rim, slowed by the air
//                     within fifteen metres or so and hanging there;
//   the column        earth-brown dust punched upward, then for a second and a half more smoke fed into
//                     it from the hole - it rises, spreads and leans away with the wind;
//   the rain          for two and a half seconds what went up comes down again round the crater: small
//                     clods (and asphalt) falling from 15 - 30 m over a ring three bowl-radii wide.
// About 2 400 particles a bomb, emitted over 2.6 s (the frame of the blast: about 1 500). The pool holds
// 131 072; VIBE_LOG_PARTICLES=1 gives the GPU time. Hooks: VIBE_NO_BLAST_DIRT=1 (the old burst),
// VIBE_LOG_BLAST=1 (each blast's counts, each big clod's landing).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/gpu_particles.h"
#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace vibe {

namespace {
struct Clod { glm::vec3 p, v; float r; bool asphalt; float t; };
struct Later { float at; int kind; glm::vec3 pos; float size; bool road; float gy; };      // kind 0 column smoke, 1 rain
struct DirtState {
    std::vector<Clod> clods;
    std::vector<Later> later;
    float t = 0.0f;
    uint64_t emitted = 0;
};
DirtState& ds() { static DirtState s; return s; }
const glm::vec3 kSoil(0.21f, 0.155f, 0.10f), kClod(0.17f, 0.125f, 0.085f), kStone(0.40f, 0.38f, 0.35f), kAsphalt(0.045f, 0.045f, 0.05f), kDust(0.50f, 0.42f, 0.32f);
}  // namespace

bool VulkanEngine::blast_dirt(glm::vec3 pos, float size, bool on_road) {
    static const bool off = std::getenv("VIBE_NO_BLAST_DIRT") != nullptr;
    static const bool lg = std::getenv("VIBE_LOG_BLAST") != nullptr;
    if (off || !gpup::on() || size < 0.9f) return false;
    DirtState& D = ds();
    auto& R = spacejet_->rng_state;
    const float k = std::sqrt(size), gy = pos.y;
    const float rc = 2.4f + 2.4f * size, depth = 1.0f + 1.5f * size;
    uint32_t n_all = 0;
    const auto emit = [&](const gpup::Burst& b) { gpup::emit(b); n_all += b.count; };
    // ---- the fountain
    {
        gpup::Burst b; b.kind = gpup::Debris;
        b.pos = pos + glm::vec3(0.0f, 0.5f, 0.0f); b.pos_jit = glm::vec3(0.35f * rc, 0.4f, 0.35f * rc);
        b.count = uint32_t(520.0f * k); b.vel = glm::vec3(0.0f, 24.0f * k, 0.0f); b.cone = 0.30f; b.speed_jit = 0.85f; b.vel_jit = 2.0f;
        b.size = 0.032f; b.size_jit = 0.5f; b.life = 7.0f; b.life_jit = 0.3f; b.color = kSoil; b.floor_y = gy - 0.8f * depth;
        emit(b);                                                              // fine soil
        b.count = uint32_t(230.0f * k); b.vel = glm::vec3(0.0f, 21.0f * k, 0.0f); b.cone = 0.45f; b.speed_jit = 0.7f;
        b.size = 0.085f; b.size_jit = 0.55f; b.life = 10.0f; b.color = kClod; b.floor_y = gy - 0.05f;
        emit(b);                                                              // clods
        b.count = uint32_t(70.0f * k); b.vel = glm::vec3(0.0f, 30.0f * k, 0.0f); b.cone = 0.12f; b.speed_jit = 0.6f;
        b.size = 0.045f; b.size_jit = 0.6f; b.life = 10.0f; b.color = kStone;
        emit(b);                                                              // stones: flat and far
        if (on_road) {
            b.count = uint32_t(150.0f * k); b.vel = glm::vec3(0.0f, 22.0f * k, 0.0f); b.cone = 0.25f; b.speed_jit = 0.75f;
            b.size = 0.07f; b.size_jit = 0.7f; b.life = 14.0f; b.color = kAsphalt;
            emit(b);                                                          // asphalt
        }
    }
    // ---- the big clods, each on its own path (and its twin here)
    const int n_big = int((on_road ? 24.0f : 18.0f) * k * 0.7f);
    for (int i = 0; i < n_big; ++i) {
        const float a = frand_range(R, 0.0f, 6.2831853f), el = frand_range(R, 0.55f, 1.35f), sp = frand_range(R, 9.0f, 21.0f) * k;
        Clod c;
        c.p = pos + glm::vec3(std::cos(a) * 0.3f * rc, 0.6f, std::sin(a) * 0.3f * rc);
        c.v = glm::vec3(std::cos(a) * std::cos(el), std::sin(el), std::sin(a) * std::cos(el)) * sp;
        c.asphalt = on_road && (i % 3) != 0;
        c.r = frand_range(R, 0.16f, c.asphalt ? 0.34f : 0.27f); c.t = 0.0f;
        gpup::Burst b; b.kind = gpup::Debris; b.count = 1; b.pos = c.p; b.vel = c.v; b.size = c.r; b.size_jit = 0.0f; b.life = 16.0f; b.life_jit = 0.1f;
        b.color = c.asphalt ? kAsphalt : kClod; b.floor_y = gy - 0.05f;
        emit(b);
        D.clods.push_back(c);
    }
    // ---- the dust ring: flat along the ground, outward from the rim
    {
        const int n = 30;
        const float a0 = frand_range(R, 0.0f, 6.28f);
        for (int i = 0; i < n; ++i) {
            const float a = a0 + 6.2831853f * (float(i) + frand_range(R, -0.3f, 0.3f)) / float(n);
            const glm::vec3 d(std::cos(a), 0.0f, std::sin(a));
            gpup::Burst b; b.kind = gpup::Dust; b.count = uint32_t(5.0f * k);
            b.pos = pos + d * (0.8f * rc) + glm::vec3(0.0f, 0.5f, 0.0f); b.pos_jit = glm::vec3(0.8f, 0.3f, 0.8f);
            b.vel = d * (frand_range(R, 6.0f, 11.0f) * k) + glm::vec3(0.0f, 1.0f, 0.0f); b.vel_jit = 2.0f;      // (2026-12-03: was 20..30 and thrice as thick - from 60 m the blast was one sand-coloured ball)
            b.size = 0.6f * k; b.size_jit = 0.4f; b.life = 3.0f; b.life_jit = 0.35f;
            b.color = on_road ? glm::mix(kDust, glm::vec3(0.25f), 0.35f) : kDust; b.opacity = 0.16f; b.floor_y = gy - 0.2f;
            emit(b);
        }
    }
    // ---- the column: punched up now, fed from the hole for a second and a half
    {
        gpup::Burst b; b.kind = gpup::Dust; b.count = uint32_t(55.0f * k);
        b.pos = pos + glm::vec3(0.0f, 1.5f, 0.0f); b.pos_jit = glm::vec3(0.4f * rc, 1.2f, 0.4f * rc);
        b.vel = glm::vec3(0.0f, 17.0f * k, 0.0f); b.cone = 0.86f; b.speed_jit = 0.7f; b.vel_jit = 2.5f;
        b.size = 0.8f * k; b.size_jit = 0.4f; b.life = 8.0f; b.life_jit = 0.3f; b.color = glm::vec3(0.30f, 0.24f, 0.17f); b.opacity = 0.34f; b.floor_y = gy - depth;
        emit(b);
        for (float t : { 0.18f, 0.40f, 0.70f, 1.05f, 1.5f }) D.later.push_back({ D.t + t, 0, pos, size, on_road, gy });
        for (float t = 0.7f; t < 2.6f; t += 0.11f) D.later.push_back({ D.t + t, 1, pos, size, on_road, gy });
    }
    D.emitted += n_all;
    if (lg) log::infof("[blast] dirt at (%.0f, %.1f, %.0f) size %.1f%s: %u particles now (%d big clods), %zu bursts to follow over 2.6 s", double(pos.x), double(pos.y), double(pos.z), double(size), on_road ? " on a road" : "", n_all, n_big, D.later.size());
    return true;
}

// Every frame (tick_fx): what follows a blast, and the big clods' twins.
void VulkanEngine::blast_dirt_tick(float dt) {
    DirtState& D = ds();
    if (dt <= 0.0f) return;
    D.t += dt;
    if (D.later.empty() && D.clods.empty()) return;
    static const bool lg = std::getenv("VIBE_LOG_BLAST") != nullptr;
    auto& R = spacejet_->rng_state;
    for (size_t i = 0; i < D.later.size();) {
        const Later L = D.later[i];
        if (L.at > D.t) { ++i; continue; }
        D.later[i] = D.later.back(); D.later.pop_back();
        const float k = std::sqrt(L.size), rc = 2.4f + 2.4f * L.size;
        if (L.kind == 0) {
            // the column: smoke and dust out of the hole, rising into what went up before
            gpup::Burst b; b.kind = gpup::Smoke; b.count = uint32_t(16.0f * k);
            b.pos = L.pos + glm::vec3(0.0f, 1.0f, 0.0f); b.pos_jit = glm::vec3(0.45f * rc, 1.0f, 0.45f * rc);
            b.vel = glm::vec3(0.0f, frand_range(R, 5.0f, 9.0f) * k, 0.0f); b.vel_jit = 1.6f;
            b.size = 1.0f * k; b.size_jit = 0.4f; b.life = 10.0f; b.life_jit = 0.3f;
            b.color = L.road ? glm::vec3(0.20f, 0.185f, 0.17f) : glm::vec3(0.27f, 0.22f, 0.16f); b.opacity = 0.32f; b.floor_y = L.gy - 1.0f;
            gpup::emit(b); D.emitted += b.count;
        } else {
            // the rain: what went up comes down round the crater
            const float a = frand_range(R, 0.0f, 6.2831853f), rr = rc * frand_range(R, 0.6f, 3.4f);
            gpup::Burst b; b.kind = gpup::Debris; b.count = uint32_t(13.0f * k);
            b.pos = L.pos + glm::vec3(std::cos(a) * rr, frand_range(R, 14.0f, 30.0f), std::sin(a) * rr); b.pos_jit = glm::vec3(3.5f, 3.0f, 3.5f);
            b.vel = glm::vec3(wind_vel_.x * 0.15f, -frand_range(R, 5.0f, 12.0f), wind_vel_.z * 0.15f); b.vel_jit = 2.5f;
            const bool asph = L.road && frand_range(R, 0.0f, 1.0f) < 0.4f;
            b.size = asph ? 0.06f : 0.05f; b.size_jit = 0.7f; b.life = 7.0f; b.life_jit = 0.3f; b.color = asph ? kAsphalt : kClod;
            b.floor_y = rr < rc ? L.gy - 0.6f * (1.0f + 1.5f * L.size) : L.gy - 0.05f;
            gpup::emit(b); D.emitted += b.count;
        }
    }
    // ---- the big clods' twins: gpu_particles.comp's debris (gravity 1 g, drag 0.04 /s toward a tenth of the wind)
    const glm::vec3 air = wind_vel_ * 0.1f;
    for (size_t i = 0; i < D.clods.size();) {
        Clod& c = D.clods[i];
        c.t += dt;
        c.v.y -= 9.81f * dt;
        c.v = air + (c.v - air) * std::exp(-0.04f * dt);
        c.p += c.v * dt;
        const float g = car_ground(c.p.x, c.p.z);
        if (c.p.y > g + 0.02f && c.t < 14.0f) { ++i; continue; }
        if (c.t < 14.0f && c.v.y < -2.0f) {
            // it lands: a puff of dust, crumbs knocked off it
            const float hit = std::min(-c.v.y, 25.0f);
            gpup::Burst d; d.kind = gpup::Dust; d.count = uint32_t(5.0f + 0.5f * hit);
            d.pos = glm::vec3(c.p.x, g + 0.15f, c.p.z); d.pos_jit = glm::vec3(0.25f, 0.1f, 0.25f);
            d.vel = glm::vec3(c.v.x * 0.15f, 1.6f, c.v.z * 0.15f); d.vel_jit = 1.6f + 0.08f * hit;
            d.size = 0.28f + 0.6f * c.r; d.size_jit = 0.4f; d.life = 2.6f; d.life_jit = 0.4f; d.color = c.asphalt ? glm::mix(kDust, glm::vec3(0.2f), 0.5f) : kDust; d.opacity = 0.32f; d.floor_y = g - 0.1f;
            gpup::emit(d);
            gpup::Burst s; s.kind = gpup::Debris; s.count = uint32_t(4.0f + 0.4f * hit);
            s.pos = glm::vec3(c.p.x, g + 0.08f, c.p.z); s.vel = glm::vec3(c.v.x * 0.35f, 0.22f * hit + 1.0f, c.v.z * 0.35f); s.vel_jit = 1.5f + 0.06f * hit;
            s.size = 0.035f; s.size_jit = 0.6f; s.life = 5.0f; s.life_jit = 0.4f; s.color = c.asphalt ? kAsphalt : kSoil; s.floor_y = g - 0.05f;
            gpup::emit(s);
            D.emitted += d.count + s.count;
            if (lg) log::infof("[blast] a clod (%.2f m%s) lands at (%.1f, %.1f) after %.2f s at %.1f m/s down: a puff of %u, %u crumbs", double(c.r), c.asphalt ? ", asphalt" : "", double(c.p.x), double(c.p.z), double(c.t), double(hit), d.count, s.count);
        }
        D.clods[i] = D.clods.back(); D.clods.pop_back();
    }
}

}  // namespace vibe
