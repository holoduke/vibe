// Spray and mist where water is thrown into the air (after the reference game's spray: short-lived
// droplets and a soft sheet of mist lit by the sun, glowing when the sun is behind it):
//   * at the foot of the stream's falls - by the fall's height and the width pouring over it;
//   * where the current runs hard into a stone, a rock or a pier (faster than 1 m/s; the current is
//     the shallow-water solver's inside its window - water_flow_at);
//   * off the open sea's whitecaps in a strong wind (from 12 m/s), blown down the wind.
// CPU particles near the eye (within 90 m), drawn by render_fx: droplets as streaks (kind 4), the
// mist as soft billboards (kind 8, fx_ribbon.frag). Rates: engine/water_solver_cpu.h.
// Switch: VIBE_NO_SPRAY=1. Hook: VIBE_LOG_SPRAY=1 (once a second: emitters, droplets, mist puffs).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/globe.h"
#include "engine/cpu_prof.h"

#include <unordered_map>
#include "engine/water_course.h"
#include "engine/river_channel.h"
#include "engine/water_solver_cpu.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace vibe {

namespace {
constexpr size_t kMaxDrops = 2500;
constexpr size_t kMaxMist = 120;
constexpr float  kReach = 90.0f;

struct Drop { glm::vec3 p, v; float t, life, size, floor; };      // (floor: the surface it was thrown from - it falls back to that, a metre or two away at most; looking the surface and the ground up for every droplet every frame was 0.85 ms)
struct Mist { glm::vec3 p, v; float t, life, r, a, seed; };
struct Spray {
    std::vector<Drop> drops;
    std::vector<Mist> mist;
    uint32_t rng = 0x9E3779B9u;
    float log_t = 0.0f;
    int emitters = 0;
    std::vector<glm::vec4> obs;
} g_sp;

float rnd() { uint32_t& s = g_sp.rng; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s >> 8) * (1.0f / 16777216.0f); }
float rr(float a, float b) { return a + (b - a) * rnd(); }
// How many to emit this tick for a rate (/s): the whole part, and the rest by chance.
int count(float rate, float dt) { const float n = rate * dt; const int k = int(n); return k + (rnd() < n - float(k) ? 1 : 0); }
}  // namespace

void VulkanEngine::tick_water_spray(float dt) {
    static const bool off = std::getenv("VIBE_NO_SPRAY") != nullptr, lg = std::getenv("VIBE_LOG_SPRAY") != nullptr;
    Spray& S = g_sp;
    const glm::vec3 eye = current_frame_view_.eye_pos;
    S.emitters = 0;
    if (!off && rt_.water_enabled && globe::current().home) {
        auto drop = [&](glm::vec3 p, glm::vec3 v, float size, float life) {
            if (S.drops.size() < kMaxDrops) S.drops.push_back(Drop{ p, v, 0.0f, life, size, p.y - 0.06f });
        };
        auto puff = [&](glm::vec3 p, glm::vec3 v, float r, float a, float life) {
            if (S.mist.size() < kMaxMist) S.mist.push_back(Mist{ p, v, 0.0f, life, r, a, rr(0.0f, 100.0f) });
        };
        // ---- the stream's falls: at the foot of each step within reach
        const wc::Course& st = wc::stream(rt_.water_level);
        static bool listed = false;
        if (lg && !listed && st.ok) {
            listed = true;
            for (size_t k = 0; k + 1 < st.pts.size(); ++k)
                if (wc::joined(st, int(k)) && st.pts[k + 1].w < 0.0f && st.pts[k].z - st.pts[k + 1].z >= 0.25f)
                    log::infof("[spray] the stream's step %zu: %.2f m at (%.1f, %.2f, %.1f)", k, double(st.pts[k].z - st.pts[k + 1].z), double(st.pts[k + 1].x), double(st.pts[k + 1].z), double(st.pts[k + 1].y));
        }
        for (size_t k = 0; st.ok && k + 1 < st.pts.size(); ++k) {
            const glm::vec4 A = st.pts[k], B = st.pts[k + 1];
            if (B.w >= 0.0f || !wc::joined(st, int(k))) continue;                       // (only a segment that ends in a step)
            const float fall = A.z - B.z;
            const glm::vec2 a(A), b(B);
            if (fall < 0.25f || glm::distance(b, glm::vec2(eye.x, eye.z)) > kReach) continue;
            const glm::vec2 d = glm::normalize(b - a), n(-d.y, d.x);
            const float hw = std::abs(B.w);
            const float rate = sw::spray_rate_fall(fall, 1.6f * hw);
            ++S.emitters;
            if (lg && S.log_t <= 0.0f) log::infof("[spray] a fall of %.2f m at (%.1f, %.2f, %.1f), flowing (%.2f, %.2f)", double(fall), double(b.x), double(B.z), double(b.y), double(d.x), double(d.y));
            for (int i = count(rate, dt); i > 0; --i) {
                const glm::vec2 q = b + n * rr(-0.8f, 0.8f) * hw + d * rr(-0.2f, 0.6f);
                const float y = water_surface_y(q.x, q.y);
                const float up = rr(1.2f, 3.4f) * std::sqrt(std::min(fall, 3.0f));
                const glm::vec2 h = d * rr(0.2f, 1.6f) + n * rr(-0.8f, 0.8f);
                drop(glm::vec3(q.x, y + 0.05f, q.y), glm::vec3(h.x, up, h.y), rr(0.0025f, 0.006f), rr(0.8f, 1.6f));
            }
            // (the mist: a soft sheet hanging over the foot, rising and drifting down the stream)
            // (2026-11-26, the owner's "big white fog" by the rapid: the puffs were 0.6 - 2 m, 10 - 20 %
            //  opaque, lived 3.5 s and grew 2.4x - a bank of fog over every step. Now only a real fall
            //  (>= 0.5 m) mists, the puffs are small, faint and gone in a second or two.)
            const int nm = fall >= 0.5f ? count(0.6f * std::min(fall, 3.0f) * std::clamp(hw, 0.5f, 2.0f), dt) : 0;
            for (int i = nm; i > 0; --i) {
                const glm::vec2 q = b + n * rr(-0.6f, 0.6f) * hw + d * rr(0.0f, 0.8f);
                puff(glm::vec3(q.x, water_surface_y(q.x, q.y) + rr(0.05f, 0.3f) * std::sqrt(fall), q.y),
                     glm::vec3(d.x * 0.4f, rr(0.10f, 0.30f), d.y * 0.4f), rr(0.3f, 0.6f) * std::sqrt(std::min(fall, 3.0f)), rr(0.04f, 0.08f), rr(1.0f, 1.8f));
            }
            // (2026-11-27, a WATERFALL - a fall over 1.2 m, its face near sheer: water_course.cpp - also
            //  breathes a veil of mist up its foot: puffs rising along the face, larger and a little longer
            //  lived, still faint)
            // (2026-11-28, the owner at the stream's mouth: "expect much more foam there, not white fog" -
            //  the veil stood as a white column up the face. Half as many puffs, fainter, kept low: the
            //  foot's white is the water's own foam now - terrain_rm_main_water.glsl THE PLUNGE)
            // (2026-11-28: the veil is in the fog volume now - froxel_fog.comp, the falls' mist - lit and in depth;
            //  the cards are gone, as in the reference: droplets only)
            const int nw = 0;
            for (int i = nw; i > 0; --i) {
                const glm::vec2 q = b + n * rr(-0.7f, 0.7f) * hw + d * rr(-0.3f, 1.2f);
                puff(glm::vec3(q.x, water_surface_y(q.x, q.y) + rr(0.05f, 0.3f) * fall, q.y),
                     glm::vec3(d.x * 0.5f, rr(0.15f, 0.4f), d.y * 0.5f), rr(0.4f, 0.8f) * std::sqrt(std::min(fall, 4.0f)), rr(0.015f, 0.035f), rr(1.0f, 1.8f));
            }
        }
        // ---- the river's three rapids (water_level.glsl wl_profile: 0.31 m over 4 m and a jump, at 700, 1250
        //      and 1800 m down the course) and the feet of the stream's steep fast sheets: where the
        //      water tumbles (terrain_rm_main_water.glsl TUMBLING WATER) it throws droplets up off the
        //      jump at the foot, over its fast middle, and a faint low mist drifts down from it.
        static const bool no_tumble = std::getenv("VIBE_NO_TUMBLE") != nullptr;
        if (!no_tumble) {
            for (const float s0 : { 700.0f, 1250.0f, 1800.0f }) {
                glm::vec2 d;
                const glm::vec2 c = world_river_centre(s0 + 5.0f, &d);
                if (glm::distance(c, glm::vec2(eye.x, eye.z)) > kReach) continue;
                RiverChannel ch;
                const float hw = world_river_channel(c.x, c.y, ch) ? std::clamp(ch.W, 3.0f, 16.0f) : 7.0f;
                const float sp = glm::length(water_river_flow(c.x, c.y));
                if (sp < 0.6f) continue;
                ++S.emitters;
                if (lg && S.log_t <= 0.0f) log::infof("[spray] the river's rapid at %.0f m: (%.1f, %.1f), half width %.1f, %.2f m/s", double(s0), double(c.x), double(c.y), double(hw), double(sp));
                const glm::vec2 n(-d.y, d.x);
                for (int i = count(9.0f * std::min(sp, 3.0f) * (hw / 7.0f), dt); i > 0; --i) {
                    const glm::vec2 q = c + n * (rr(-0.55f, 0.55f) * hw) + d * rr(-4.0f, 6.0f);
                    if (!water_at(q.x, q.y)) continue;
                    const glm::vec2 h = d * rr(0.3f, 1.2f) * sp * 0.5f + n * rr(-0.5f, 0.5f);
                    drop(glm::vec3(q.x, water_surface_y(q.x, q.y) + 0.03f, q.y), glm::vec3(h.x, rr(0.8f, 2.0f), h.y), rr(0.002f, 0.005f), rr(0.4f, 0.9f));
                }
                // (2026-11-27, third round, the owner: "still white fog in the river" - the tripled mist read as
                //  fog over the whole reach: now a light spray at the jump's foot only - few, small, faint, low,
                //  short-lived puffs within a third of the width round the fast middle)
                for (int i = count(0.5f * std::min(sp, 3.0f) * (hw / 7.0f), dt); i > 0; --i) {
                    const glm::vec2 q = c + n * (rr(-0.3f, 0.3f) * hw) + d * rr(-2.0f, 1.5f);
                    if (!water_at(q.x, q.y)) continue;
                    puff(glm::vec3(q.x, water_surface_y(q.x, q.y) + rr(0.03f, 0.15f), q.y), glm::vec3(d.x * sp * 0.4f, rr(0.05f, 0.15f), d.y * sp * 0.4f),
                         rr(0.25f, 0.5f), rr(0.015f, 0.03f), rr(0.7f, 1.2f));
                }
            }
            // (the stream: a run steeper than 1 in 8 that ends on a flatter one - the foot of a sheet)
            for (size_t k = 1; st.ok && k + 1 < st.pts.size(); ++k) {
                const glm::vec4 A = st.pts[k - 1], B = st.pts[k], C = st.pts[k + 1];
                if (B.w < 0.0f || C.w < 0.0f) continue;                    // (steps have their own, above)
                const glm::vec2 a(A), b(B), cc(C);
                const float la = std::max(glm::distance(a, b), 0.5f), lb = std::max(glm::distance(b, cc), 0.5f);
                const float s1 = (A.z - B.z) / la, s2 = (B.z - C.z) / lb;
                if (s1 < 0.12f || s2 > 0.6f * s1 || glm::distance(b, glm::vec2(eye.x, eye.z)) > kReach) continue;
                const float sp = std::min(0.75f + 3.0f * s1 / std::sqrt(1.0f + s1 * s1), 4.5f);
                if (sp < 1.2f) continue;
                ++S.emitters;
                const glm::vec2 dd = glm::normalize(cc - b), n(-dd.y, dd.x);
                const float hw = std::abs(B.w);
                for (int i = count(6.0f * (sp - 1.0f) * std::clamp(hw, 0.5f, 3.0f), dt); i > 0; --i) {
                    const glm::vec2 q = b + n * (rr(-0.6f, 0.6f) * hw) + dd * rr(-0.3f, 1.5f);
                    const glm::vec2 h = dd * rr(0.3f, 1.0f) * sp * 0.4f + n * rr(-0.4f, 0.4f);
                    drop(glm::vec3(q.x, water_surface_y(q.x, q.y) + 0.03f, q.y), glm::vec3(h.x, rr(0.6f, 1.6f), h.y), rr(0.002f, 0.004f), rr(0.3f, 0.7f));
                }
            }
        }
        {CPU_SCOPE("+sp-obs-find");
        // ---- stones, rocks and piers the current runs into
        S.obs.clear();
        water_bed_obstacles(glm::vec2(eye.x, eye.z), 60.0f, S.obs);
        }
        CPU_SCOPE("+sp-obs");
        // (what the water does at each stone - its current, the point upstream of it, the surface and
        //  speed there - does not change from frame to frame: worked out once and kept for two
        //  seconds, each stone on its own clock. It was five water queries a stone every frame, 0.6 ms
        //  among the stream's boulders.)
        struct ObsWater { uint64_t frame = 0; bool ok = false; glm::vec2 fd{ 0.0f }, up{ 0.0f }; float ys = 0.0f, sp = 0.0f; };
        static std::unordered_map<uint64_t, ObsWater> obs_water;
        if (obs_water.size() > 4096) obs_water.clear();
        for (const glm::vec4& o : S.obs) {
            const float r = o.z;
            const glm::vec2 c(o.x, o.y);
            if (glm::distance(c, glm::vec2(eye.x, eye.z)) > 60.0f) continue;
            const uint64_t key = (uint64_t(uint32_t(int32_t(std::floor(c.x * 4.0f)))) << 32) ^ uint64_t(uint32_t(int32_t(std::floor(c.y * 4.0f))));
            ObsWater& ow = obs_water[key];
            if (ow.frame == 0 || frame_number_ > ow.frame + 120 + (key % 31)) {
                ow.frame = frame_number_ + 1; ow.ok = false;
                const glm::vec2 fl0 = water_course_flow(c.x, c.y);
                const float sp0 = glm::length(fl0);
                if (sp0 >= 0.5f) {
                    ow.fd = fl0 / sp0;
                    ow.up = c - ow.fd * (r + 0.35f);           // (just upstream of its face)
                    if (water_at(ow.up.x, ow.up.y)) {
                        ow.ys = water_surface_y(ow.up.x, ow.up.y);
                        ow.sp = glm::length(water_flow_at(ow.up.x - ow.fd.x * 0.6f, ow.up.y - ow.fd.y * 0.6f));
                        ow.ok = true;
                    }
                }
            }
            if (!ow.ok) continue;
            const glm::vec2 fd = ow.fd, up = ow.up;
            const float ys = ow.ys, sp = ow.sp;
            if (o.w < 5e4f && o.w + r < ys + 0.05f) continue;      // (a stone under the water throws no spray)
            const float rate = sw::spray_rate_rock(sp, r);
            if (rate <= 0.0f) continue;
            ++S.emitters;
            const glm::vec2 n(-fd.y, fd.x);
            for (int i = count(rate, dt); i > 0; --i) {
                const glm::vec2 q = up + n * rr(-0.9f, 0.9f) * r;
                const glm::vec2 h = -fd * rr(0.0f, 0.6f) + n * rr(-0.7f, 0.7f);
                drop(glm::vec3(q.x, ys + 0.03f, q.y), glm::vec3(h.x, rr(0.8f, 2.2f) * std::sqrt(sp - 0.9f), h.y), rr(0.002f, 0.005f), rr(0.5f, 1.1f));
            }
            // (mist only where the water hits hard - over 2 m/s -, small, faint and brief)
            for (int i = sp > 2.0f ? count(0.15f * (sp - 2.0f) * std::clamp(r, 0.3f, 1.5f), dt) : 0; i > 0; --i)
                puff(glm::vec3(up.x, ys + 0.15f, up.y), glm::vec3(fd.x * 0.3f, 0.2f, fd.y * 0.3f), rr(0.2f, 0.4f) * std::clamp(r, 0.5f, 1.5f), rr(0.03f, 0.06f), rr(0.7f, 1.3f));
        }
        // ---- the open sea's whitecaps in a strong wind
        const glm::vec4 W = env_->water_wind;
        const float rate = sw::spray_rate_sea(W.z);
        if (rate > 0.0f) {
            const glm::vec2 wd(W.x, W.y);
            for (int i = count(rate, dt); i > 0; --i) {
                const float a = rr(0.0f, 6.2831853f), dd = std::sqrt(rnd()) * 70.0f + 6.0f;
                const glm::vec2 q(eye.x + std::cos(a) * dd, eye.z + std::sin(a) * dd);
                if (water_sea_weight(q.x, q.y) < 0.5f || !water_at(q.x, q.y)) continue;
                ++S.emitters;
                const float y = water_surface_y(q.x, q.y);
                for (int j = 0; j < 10; ++j) {
                    const glm::vec2 h = wd * (W.z * rr(0.25f, 0.5f)) + glm::vec2(rr(-1.0f, 1.0f), rr(-1.0f, 1.0f));
                    drop(glm::vec3(q.x + rr(-0.8f, 0.8f), y + 0.1f, q.y + rr(-0.8f, 0.8f)), glm::vec3(h.x, rr(1.0f, 3.0f), h.y), rr(0.002f, 0.005f), rr(0.6f, 1.4f));
                }
                puff(glm::vec3(q.x, y + 0.4f, q.y), glm::vec3(wd.x * W.z * 0.35f, 0.2f, wd.y * W.z * 0.35f), rr(1.2f, 2.6f), rr(0.08f, 0.16f), rr(1.5f, 2.8f));
            }
        }
    }
    // ---- the surf's breakers (shaders/water_surf.glsl; CPU twin surf_eta): in a sea wind over 6 m/s
    //      the crests throw spray where they break and as the bore rolls in - droplets up and toward
    //      the beach, a mist blown down the wind. Places tried at random within 60 m of the eye.
    if (!off && rt_.water_enabled && globe::current().home) {
        static const bool no_surf = [] { const char* e = std::getenv("VIBE_NO_SURF"); return e && *e && *e != '0'; }();
        const glm::vec4 W4 = env_->water_wind;
        const float Ws = std::max(W4.z, env_->sea_wind);
        const float wk = std::clamp((Ws - 6.0f) / 4.0f, 0.0f, 1.0f);
        if (!no_surf && wk > 0.0f) {
            auto drop = [&](glm::vec3 p, glm::vec3 v, float size, float life) {
                if (S.drops.size() < kMaxDrops) S.drops.push_back(Drop{ p, v, 0.0f, life, size, p.y - 0.06f });
            };
            auto puff = [&](glm::vec3 p, glm::vec3 v, float r, float a, float life) {
                if (S.mist.size() < kMaxMist) S.mist.push_back(Mist{ p, v, 0.0f, life, r, a, rr(0.0f, 100.0f) });
            };
            const glm::vec2 wd(W4.x, W4.y);
            for (int i = 0; i < 96; ++i) {
                const float a = rr(0.0f, 6.2831853f), dd = std::sqrt(rnd()) * 60.0f;
                const glm::vec2 q(eye.x + std::cos(a) * dd, eye.z + std::sin(a) * dd);
                if (water_sea_weight(q.x, q.y) < 0.5f) continue;
                const float lv = rt_.water_level + water_level_off(q.x, q.y);
                const float g0 = sample_terrain_height(q.x, q.y), depth = lv - g0;
                if (depth <= 0.05f || depth > 3.5f) continue;
                const glm::vec2 g(sample_terrain_height(q.x + 1.0f, q.y) - g0, sample_terrain_height(q.x, q.y + 1.0f) - g0);
                float brk = 0.0f;
                const float eta = surf_eta(q.x, q.y, -depth, glm::length(g), anim_time_, Ws, env_->water_drift, &brk);
                if (brk < 0.25f || rnd() > 0.7f * wk * brk) continue;
                ++S.emitters;
                const glm::vec2 up = glm::length(g) > 1e-4f ? glm::normalize(g) : glm::vec2(0.0f);      // (up the bed: toward the beach)
                const float y = lv + eta;
                for (int j = 0; j < 8; ++j) {
                    const glm::vec2 h = up * rr(0.5f, 2.5f) + wd * (Ws * rr(0.1f, 0.3f)) + glm::vec2(rr(-0.6f, 0.6f), rr(-0.6f, 0.6f));
                    drop(glm::vec3(q.x + rr(-1.0f, 1.0f), y + 0.05f, q.y + rr(-1.0f, 1.0f)), glm::vec3(h.x, rr(1.2f, 3.5f) * brk, h.y), rr(0.002f, 0.005f), rr(0.5f, 1.2f));
                }
                puff(glm::vec3(q.x, y + 0.3f, q.y), glm::vec3(wd.x * Ws * 0.3f + up.x * 0.6f, 0.35f, wd.y * Ws * 0.3f + up.y * 0.6f), rr(0.8f, 1.8f), rr(0.06f, 0.12f) * (0.5f + 0.5f * wk), rr(1.2f, 2.4f));
            }
        }
    }
    // ---- the droplets fly and fall (air drag as the splashes' droplets: water_fx.cpp)
    CPU_SCOPE("+sp-drops");
    for (size_t i = 0; i < S.drops.size();) {
        Drop& d = S.drops[i];
        d.t += dt;
        const float v = glm::length(d.v);
        d.v.y -= 9.81f * dt;
        d.v /= (1.0f + (0.0035f / std::max(d.size, 0.002f)) * v * dt);
        d.p += d.v * dt;
        bool dead = d.t > d.life || glm::distance(d.p, eye) > kReach + 20.0f;
        if (!dead && d.v.y < 0.0f && d.p.y <= d.floor) dead = true;
        if (dead) { S.drops[i] = S.drops.back(); S.drops.pop_back(); } else ++i;
    }
    for (size_t i = 0; i < S.mist.size();) {
        Mist& m = S.mist[i];
        m.t += dt;
        m.p += m.v * dt;
        m.v *= 1.0f - 0.6f * dt;
        if (m.t > m.life || glm::distance(m.p, eye) > kReach + 30.0f) { S.mist[i] = S.mist.back(); S.mist.pop_back(); } else ++i;
    }
    if (lg && (S.log_t -= dt) <= 0.0f) {
        S.log_t = 1.0f;
        log::infof("[spray] %d emitters, %zu droplets, %zu mist puffs", S.emitters, S.drops.size(), S.mist.size());
    }
}

// The vertices for render_fx: droplets as short streaks (kind 4), mist as soft sheets (kind 8:
// tint = alpha, brightness, seed).
void VulkanEngine::water_spray_fx(std::vector<Vertex>& drops, std::vector<Vertex>& mist, glm::vec3 eye, glm::vec3 R, glm::vec3 U) {
    const Spray& S = g_sp;
    const float px_ang = 1.678f / std::max(1.0f, float(render_extent_.height));
    for (const Drop& d : S.drops) {
        const float dist = glm::distance(d.p, eye);
        const float sp = glm::length(d.v);
        const glm::vec3 dir = sp > 1e-3f ? d.v / sp : glm::vec3(0.0f, -1.0f, 0.0f);
        const float len = std::max(d.size * 2.2f, sp * 0.016f);
        const float w = std::max(d.size, dist * px_ang * 0.75f);
        float a = glm::clamp(d.size / w, 0.12f, 1.0f) * glm::clamp((d.life - d.t) * 3.0f, 0.0f, 1.0f) * std::min(1.0f, d.t * 20.0f + 0.3f);
        const glm::vec3 p0 = d.p - dir * len, p1 = d.p;
        glm::vec3 s0 = glm::cross(p1 - p0, eye - p0);
        const float l = glm::length(s0);
        s0 = l > 1e-6f ? s0 / l : U;
        const glm::vec3 a0 = s0 * (w * 0.6f), a1 = s0 * w;
        const Vertex q0{ p0 - a0, glm::vec3(1.0f), { a * 0.35f, -1.0f } }, q1{ p0 + a0, glm::vec3(1.0f), { a * 0.35f, 1.0f } };
        const Vertex q2{ p1 + a1, glm::vec3(1.0f), { a, 1.0f } }, q3{ p1 - a1, glm::vec3(1.0f), { a, -1.0f } };
        drops.insert(drops.end(), { q0, q1, q2, q0, q2, q3 });
    }
    for (const Mist& m : S.mist) {
        const float k = m.t / m.life;
        const float r = m.r * (1.0f + 0.8f * k);
        const float a = m.a * glm::smoothstep(0.0f, 0.15f, k) * (1.0f - glm::smoothstep(0.3f, 1.0f, k));
        const glm::vec3 Rr = R * r, Uu = U * r;
        const glm::vec3 tint(a, 1.0f, m.seed);
        const Vertex q0{ m.p - Rr - Uu, tint, { -1.0f, -1.0f } }, q1{ m.p + Rr - Uu, tint, { 1.0f, -1.0f } };
        const Vertex q2{ m.p + Rr + Uu, tint, { 1.0f, 1.0f } }, q3{ m.p - Rr + Uu, tint, { -1.0f, 1.0f } };
        mist.insert(mist.end(), { q0, q1, q2, q0, q2, q3 });
    }
}

// THE WATERFALLS (2026-11-29, rebuilt - the owner: "the waterfalls look ugly and artifacty, reimplement it").
// Before: the stream's height field stood in for the falling water - a steep face that can be seen only from
// downstream (from behind the lip the eye looked under it), with blended strips laid over it. Now each fall of
// the stream (a step of 1.2 m or more) is a SHEET OF WATER in its own right, as the reference's falls are a
// body mesh: across the water's whole wet width, each column leaves its lip at v0 = 2 m/s and falls as thrown
// water does (x = v0 t, y = -g t^2 / 2) to 35 cm under the pool's surface; it starts 0.7 m upstream of the
// lip lying on the water (rolling over the edge: no seam where the stream's surface ends). The lip is found
// per column on the course's own surface (wc::stream_surface: the horseshoe, the wander) - where it begins to
// drop. Worked out once per fall (the stream does not move). The water's own steep face stays under it.
// fx_ribbon.frag kind 14 with tint = (seconds since the lip - 0 on the roll-over, metres across, 3 + 0.9 x
// the flow's angle / 2 pi), uv = (0..1 across, -0.3 .. 0 on the roll-over, 0..1 down the fall): the shader
// takes the sheet's normal from the throw's own curve (smooth, not the triangles'), lays the strands in the
// time since the lip, and draws it solid - white where the water is torn to air, glassy green just over the
// lip. The splash crowns (kind 14, tint.z = 2) stand along the line where it meets the pool.
// VIBE_NO_CURTAIN=1: none.
void VulkanEngine::water_fall_curtains(std::vector<Vertex>& out, glm::vec3 eye) {
    static const bool off = std::getenv("VIBE_NO_CURTAIN") != nullptr;
    if (off || !globe::current().home) return;
    struct Curtain { glm::vec2 mid, lip{ 0.0f }, dir{ 0.0f }; std::vector<Vertex> v; std::vector<size_t> rows; std::vector<glm::vec3> foot; float drop = 0.0f; };
    static std::vector<Curtain> cur;
    static float made_wl = -1e9f;
    const wc::Course& st = wc::stream(rt_.water_level);
    if (!st.ok) return;
    if (made_wl != rt_.water_level) {
        made_wl = rt_.water_level;
        cur.clear();
        constexpr int NC = 28, NR = 20, NO = 8;      // columns across, rows down the fall, rows of the roll-over
        constexpr float v0 = 2.0f, g = 9.81f;
        for (size_t k = 1; k + 1 < st.pts.size(); ++k) {
            if (!wc::joined(st, int(k) - 1)) continue;
            const glm::vec4 A = st.pts[k - 1], B = st.pts[k];
            const float drop = A.z - B.z;
            if (B.w >= 0.0f || drop < 1.2f) continue;
            const glm::vec2 a(A.x, A.y), b(B.x, B.y);
            const float L = std::max(glm::distance(a, b), 0.1f);
            const glm::vec2 dir = (b - a) / L, side(-dir.y, dir.x);
            const float hw = std::abs(B.w) * 1.15f;
            float ang = std::atan2(dir.y, dir.x) / 6.2831853f;
            ang -= std::floor(ang);
            const float tz = 3.0f + 0.9f * ang;
            Curtain C; C.mid = b; C.drop = drop; C.dir = dir;
            // each column: its lip (where the surface begins to drop) and its points
            struct Col { bool ok = false, interp = false; glm::vec3 lip{ 0.0f }; std::vector<glm::vec3> p; std::vector<float> t, v; };
            std::vector<Col> col(NC);
            std::vector<float> slip(NC, -1.0f);
            auto lat_of = [&](int ci) { return (float(ci) / float(NC - 1) * 2.0f - 1.0f) * hw; };
            // (the surface with its relief - the humps by the stones - as it is drawn: the sheet must lie over it)
            auto at_l = [&](float s, float lat) { const glm::vec2 p = a + dir * s + side * lat; float y = wc::stream_surface(p, rt_.water_level); if (y > -1e8f) y = std::max(y, water_surface_y(p.x, p.y)); return glm::vec3(p.x, y, p.y); };
            // 1. each column's lip: the last point at the pool's level above before the surface drops (gaps in the
            //    water - a stone in it - are stepped over, not taken for its end)
            for (int ci = 0; ci < NC; ++ci) {
                Col& c = col[size_t(ci)];
                bool any = false; glm::vec3 prev(0.0f);
                for (float s = 0.2f * L; s < L + 2.5f; s += 0.05f) {
                    const glm::vec3 q = at_l(s, lat_of(ci));
                    if (q.y < -1e8f) continue;
                    if (any && q.y < A.z - 0.05f) { slip[size_t(ci)] = s - 0.05f; c.lip = prev; c.ok = true; break; }
                    if (q.y >= A.z - 0.05f) { any = true; prev = q; }
                }
            }
            // 2. a column without one between two with one (a stone on the lip): its lip between theirs - a hole in the
            //    sheet showed the water's glassy face through it
            for (int ci = 1; ci + 1 < NC; ++ci) {
                if (col[size_t(ci)].ok) continue;
                int l = ci - 1, r = ci + 1;
                while (l >= 0 && !col[size_t(l)].ok) --l;
                while (r < NC && !col[size_t(r)].ok) ++r;
                if (l < 0 || r >= NC) continue;
                const float f = float(ci - l) / float(r - l);
                col[size_t(ci)].lip = glm::mix(col[size_t(l)].lip, col[size_t(r)].lip, f);
                slip[size_t(ci)] = glm::mix(slip[size_t(l)], slip[size_t(r)], f);
                col[size_t(ci)].ok = true; col[size_t(ci)].interp = true;
            }
            // 3. the points: the roll-over on the water, then the throw
            for (int ci = 0; ci < NC; ++ci) {
                Col& c = col[size_t(ci)];
                if (!c.ok) continue;
                const glm::vec3 lip = c.lip;
                const float s_lip = slip[size_t(ci)];
                for (int r = 0; r < NO; ++r) {
                    // (2026-11-29, the owner: the fast water "2 metres earlier, with a fade" - it began 0.7 m before the lip)
                    //  (then: "blend in more gradually" - from 3 m, faded in over 2.4 m)
                    constexpr float backs[NO] = { 3.0f, 2.4f, 1.8f, 1.3f, 0.9f, 0.6f, 0.3f, 0.1f };
                    const float back = backs[r];
                    // (straight back from the lip where it was interpolated over a stone - the surface there is the stone's gap -
                    //  and never more than 10 cm over the lip: a long roll-over drew a stretched glassy band)
                    glm::vec3 q = c.interp ? glm::vec3(-1e9f) : at_l(s_lip - back, lat_of(ci));                    const bool off_water = !c.interp && q.y < -1e8f;      // (the stream narrower up there: over the bank, faded out)
                    if (q.y < -1e8f) { q = lip - glm::vec3(dir.x, 0.0f, dir.y) * back; }
                    q.y = glm::clamp(q.y, lip.y, lip.y + 0.1f + 0.05f * back) + 0.08f;      // (8 cm over the water: at 2.5 cm the stream's relief rose over it in patches and the clear water - seen steeply from above - showed the rock under the lip, 2026-11-29)
                    // (v = -0.1 per metre back: the shader fades it in from 3 m to 0.6 m before the lip)
                    c.p.push_back(q); c.t.push_back(-back / 1.5f); c.v.push_back(off_water ? -0.3f : -0.1f * back);      // (t < 0: before the lip, running at 1.5 m/s - the strands stream over the bend)
                }
                const float T = std::sqrt(2.0f * std::max(lip.y - (B.z - 0.35f), 0.2f) / g);
                for (int r = 0; r < NR; ++r) {
                    const float f = float(r) / float(NR - 1), t = T * f;
                    const glm::vec2 h = glm::vec2(lip.x, lip.z) + dir * (v0 * t + 0.04f);
                    c.p.push_back(glm::vec3(h.x, lip.y + 0.08f - 0.5f * g * t * t, h.y)); c.t.push_back(t); c.v.push_back(f);
                }
                // (where it meets the pool: the splash crowns' line)
                const float tf = std::sqrt(2.0f * std::max(lip.y - B.z, 0.05f) / g);
                const glm::vec2 fh = glm::vec2(lip.x, lip.z) + dir * (v0 * tf + 0.04f);
                C.foot.push_back(glm::vec3(fh.x, B.z, fh.y));
            }
            // (row by row, from the bend down: drawn back to front - see below - as nothing here writes depth)
            const int nr = NO + NR;
            for (int r = 0; r + 1 < nr; ++r) {
                C.rows.push_back(C.v.size());
                for (int ci = 0; ci + 1 < NC; ++ci) {
                    const Col &c0 = col[size_t(ci)], &c1 = col[size_t(ci) + 1];
                    if (!c0.ok || !c1.ok) continue;
                    const float l0 = (float(ci) / float(NC - 1) * 2.0f - 1.0f) * hw, l1 = (float(ci + 1) / float(NC - 1) * 2.0f - 1.0f) * hw;
                    const float u0 = float(ci) / float(NC - 1), u1 = float(ci + 1) / float(NC - 1);
                    auto V = [&](const Col& c, int rr, float lat, float u) {
                        return Vertex{ c.p[size_t(rr)], glm::vec3(c.t[size_t(rr)], lat, tz), { u, c.v[size_t(rr)] } };
                    };
                    const Vertex q0 = V(c0, r, l0, u0), q1 = V(c1, r, l1, u1), q2 = V(c1, r + 1, l1, u1), q3 = V(c0, r + 1, l0, u0);
                    C.v.insert(C.v.end(), { q0, q1, q2, q0, q2, q3 });
                }
            }
            {
                int n = 0;
                for (const Col& c : col) if (c.ok) { C.lip += glm::vec2(c.lip.x, c.lip.z); ++n; }
                if (n > 0) C.lip /= float(n);
            }
            if (!C.v.empty()) cur.push_back(std::move(C));
        }
        log::infof("[spray] waterfall sheets: %zu", cur.size());
    }
    // THE SPLASH where the curtain meets the pool (the reference: splash sheets at the foot of its falls): crowns
    // of white water thrown up along the foot line, each a soft sheet turned to the eye that bursts up and
    // falls back in under a second. Stateless - slot s along the foot runs its own cycle (period and phase
    // from a hash), and each cycle lands at its own place - so nothing is ticked or stored. Drawn by kind 14
    // with tint = (age 0..1, seed, 2), uv = (-1..1 across, 0..1 up).
    auto hsh = [](uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return float(x >> 8) * (1.0f / 16777216.0f); };
    const float now = float(std::fmod(double(anim_time_), 3600.0));
    for (size_t ci = 0; ci < cur.size(); ++ci) {
        const Curtain& C = cur[ci];
        if (glm::distance(C.mid, glm::vec2(eye.x, eye.z)) >= 160.0f) continue;
        // (nothing here writes depth - the pass reads the scene's depth as it draws - so what is drawn later lies
        //  over what was drawn before. Seen from above the lip the crowns at the foot are BEHIND the sheet: drawn
        //  after it, they lay white sky-lit patches over the top of the fall, 2026-11-29. So the sheet goes after
        //  them from upstream (the eye before the middle of the throw), before them from downstream.
        //  The sheet's own rows likewise: from upstream the falling part is behind the bend - drawn after it, it
        //  covered the bend and only the fall's back was seen - so there the rows go from the bottom up.)
        const bool eye_up = glm::dot(glm::vec2(eye.x, eye.z) - C.lip, C.dir) < 0.8f;
        const size_t sheet_at = out.size();
        if (eye_up) {
            for (size_t r = C.rows.size(); r-- > 0;)
                out.insert(out.end(), C.v.begin() + std::ptrdiff_t(C.rows[r]), r + 1 < C.rows.size() ? C.v.begin() + std::ptrdiff_t(C.rows[r + 1]) : C.v.end());
        } else {
            out.insert(out.end(), C.v.begin(), C.v.end());
        }
        if (C.foot.size() < 2 || glm::distance(C.mid, glm::vec2(eye.x, eye.z)) > 70.0f) continue;
        const size_t crowns_at = out.size();
        const float hgt = 0.55f * std::sqrt(std::min(C.drop, 4.0f));
        const int ns = int(C.foot.size() - 1) * 3;
        for (int s = 0; s < ns; ++s) {
            const uint32_t key = uint32_t(ci) * 7919u + uint32_t(s) * 104729u;
            const float per = 0.65f + 0.45f * hsh(key);
            const float ph = now / per + hsh(key + 1u);
            const float age = ph - std::floor(ph);
            const uint32_t cyc = uint32_t(int64_t(std::floor(ph)) & 0xFFFFF);
            const float f = (float(s) + hsh(key ^ (cyc * 2654435761u))) / float(ns) * float(C.foot.size() - 1);
            const size_t i0 = std::min(size_t(f), C.foot.size() - 2);
            glm::vec3 p = glm::mix(C.foot[i0], C.foot[i0 + 1], f - float(i0));
            const glm::vec3 acr = C.foot[i0 + 1] - C.foot[i0];
            const glm::vec3 dn = glm::normalize(glm::vec3(acr.z, 0.0f, -acr.x) + glm::vec3(1e-5f));
            // (out into the pool a little, either side of the sheet's line; down to the surface)
            const float off = (hsh(key ^ (cyc * 40503u)) - 0.3f) * 0.6f;
            p += dn * off; p.y -= 0.06f;
            const float w = (0.35f + 0.35f * hsh(key ^ (cyc * 9176u))) * (0.8f + 0.2f * hgt);
            const float h = hgt * (0.6f + 0.6f * hsh(key ^ (cyc * 31337u)));
            glm::vec3 rgt = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), eye - p);
            rgt.y = 0.0f;
            const float rl = glm::length(rgt);
            rgt = rl > 1e-4f ? rgt / rl : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 R = rgt * w, U(0.0f, h, 0.0f);
            const glm::vec3 tint(age, hsh(key ^ cyc) * 50.0f, 2.0f);
            const Vertex q0{ p - R, tint, { -1.0f, 0.0f } }, q1{ p + R, tint, { 1.0f, 0.0f } };
            const Vertex q2{ p + R + U, tint, { 1.0f, 1.0f } }, q3{ p - R + U, tint, { -1.0f, 1.0f } };
            out.insert(out.end(), { q0, q1, q2, q0, q2, q3 });
        }
        if (eye_up) std::rotate(out.begin() + std::ptrdiff_t(sheet_at), out.begin() + std::ptrdiff_t(crowns_at), out.end());      // (the crowns first)
    }
}

}  // namespace vibe
