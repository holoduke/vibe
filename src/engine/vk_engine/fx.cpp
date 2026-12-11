// FX: bombs, layered explosions, contrails and laser beams.
//
// Explosions follow the usual AAA layering (flash -> fireball -> smoke ->
// ground dust -> debris), each layer short-lived and timed:
//   * flash        - additive radial billboard, ~0.3 s, + the dynamic
//                    point light (descriptors.cpp) + camera shake;
//   * fireball     - raymarched noise volume with blackbody emission that
//                    cools into soot (fx_volume.frag), ~3 s;
//   * smoke        - 5-7 billowing puffs (own velocity, drag, buoyancy,
//                    wind drift), churning noise, fray out over ~7 s;
//   * dust ring    - flattened ground-hugging volume racing outward, ~9 s;
//   * debris       - physics sparks (spawn_hit_particles) in an upward
//                    45-degree cone (ground bursts reflect upward), plus
//                    a scorch decal.
// Contrails / laser / tracers are CPU-built camera-facing ribbons drawn in
// the same pass (fx_ribbon.frag), premultiplied-alpha blended into the
// lit HDR scene after deferred lighting, so they never go through the
// G-buffer (the old opaque emissive cylinders showed dark TAA/deferred
// silhouettes around their edges).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "npc/npc.h"
#include "engine/vk_engine/beam_pieces.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/fx.h"
#include "engine/vk_engine/state/glass.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/gpu_particles.h"
#include "engine/blast_solids.h"   // a bomb against the streamed buildings' shells (2026-12-04)
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/cpu_prof.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "game/glass_panes.h"     // (the matrices of a glass draw: draw_matrices)

#include <glm/gtc/matrix_transform.hpp>
#include "engine/fn_part.h"      // (render_fx is compiled in parts)
#include <GLFW/glfw3.h>

#include <algorithm>
#include <unordered_map>
#include <cmath>
#include <cstring>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {
void beach_party_fx(glm::vec3 eye, const std::function<void(glm::vec3, glm::vec3, float, float, float, float, glm::vec3)>& beam,
                    const std::function<void(glm::vec3, float, glm::vec3)>& blob);      // (places/beach.cpp)
void wanted_flashes(const std::function<void(glm::vec3, glm::vec3, float)>& f);      // (people/wanted_world.cpp: the armed NPCs' muzzle flashes)

namespace {
constexpr float kFxG = 9.81f;
constexpr glm::vec3 kBulletTint(1.0f, 0.62f, 0.24f);      // a bullet's tracer (the MR-7, an armed NPC's): warm, as the rifle's own colour in combat.cpp
}

// ---------------------------------------------------------------------
// Simulation
// ---------------------------------------------------------------------
// Explosion sound with a simple outdoor propagation model:
//   * close-up war explosions near, distant rumbling recordings far, and a
//     crossfade of both in between (80..320 m);
//   * arrival delayed by the speed of sound (d / 343 m/s) - flash first,
//     boom later;
//   * air absorption: low-pass cutoff falls with distance
//     (18 kHz -> ~1.5 kHz at 1 km), so far blasts are dull rumbles;
//   * level ~ 1/distance (ref 60 m) scaled by blast size, floored so a
//     bomb run across the valley is still heard; bigger blasts pitch down.
// Panned to the blast position; distance attenuation is ours, not
// miniaudio's.
void VulkanEngine::play_explosion_audio(glm::vec3 pos, float size) {
    if (!audio_) return;
    struct Gain { float near_g[5], far_g[5]; };   // ("far" is a Windows macro)
    // Per-clip level match (recorded peaks -7.8 .. -11.7 dBFS).
    static const Gain kG = { { 0.85f, 1.10f, 0.95f, 0.95f, 0.90f },
                             { 1.25f, 0.95f, 1.00f, 1.20f, 1.00f } };
    const float d = glm::distance(pos, player_.eye_position());
    const float s = std::max(size, 0.2f);
    const float delay = d / 343.0f;
    const float lpf = glm::clamp(18000.0f * std::exp(-d / 420.0f), 350.0f, 18000.0f);
    const float level = std::min(glm::clamp(60.0f / std::max(d, 25.0f), 0.025f, 2.4f) *
                                 std::sqrt(s) * 1.4f, 1.6f);   // cap point-blank blasts
    const float pitch = glm::clamp(1.0f / std::pow(s, 0.12f), 0.85f, 1.1f) *
                        frand_range(spacejet_->rng_state, 0.93f, 1.06f);
    const float w_close = 1.0f - glm::smoothstep(120.0f, 320.0f, d);
    const float w_far   = glm::smoothstep(80.0f, 260.0f, d);
    if (w_close > 0.01f) {
        int k = int(frand(spacejet_->rng_state) * 5.0f) % 5;
        world_sound_->play_effect(ClipID(int(ClipID::ExplClose1) + k), pos,
                            level * w_close * kG.near_g[k], pitch, delay, lpf);
    }
    if (w_far > 0.01f) {
        int k = int(frand(spacejet_->rng_state) * 5.0f) % 5;
        // Distant recordings are already dull - only the extra absorption.
        world_sound_->play_effect(ClipID(int(ClipID::ExplFar1) + k), pos,
                            level * w_far * kG.far_g[k] * 1.3f, pitch, delay,
                            std::max(lpf * 1.6f, 900.0f));
    }
}

// AA cannon burst: the recording is played as recorded (pitch 1, never
// re-triggered per round), with the explosions' propagation model: a
// speed-of-sound delay, a distance low-pass and our own 1/d level curve
// (miniaudio's default inverse model made the guns inaudible beyond
// ~50 m).
// Several guns firing at once would layer the same 80 ms pattern at
// different offsets and read as a much faster gun, so one recording holds
// a gate for its shooting part; another gun only starts one meanwhile if
// it is clearly louder (closer).
void VulkanEngine::play_aa_burst_audio(glm::vec3 muzzle, float start_s) {
    queue_distant_sound(int(ClipID::AaBurst), muzzle, start_s, 1.0f, true);
}

// Shared distance model for gunfire-like one-shots (AA bursts, missile
// launches). `gated`: hold the AA recording gate (see above).
void VulkanEngine::queue_distant_sound(int clip, glm::vec3 muzzle, float start_s, float gain, bool gated) {
    if (!audio_) return;
    const glm::vec3 ear = player_.eye_position();
    const float d = glm::distance(muzzle, ear);
    if (d > 1800.0f || aa_sounds_.size() > 32) return;

    // Distance model. Loudness: inverse distance from a 22 m reference
    // times an air-absorption term, so far guns really are faint.
    // Tone: the low-pass cutoff falls much faster than physical air
    // absorption (17 kHz at the gun, ~5 kHz at 200 m, a dull thump past
    // 500 m) - distance is heard mostly as lost treble, not lost level.
    float level = gain * 22.0f / std::max(d, 22.0f) * std::exp(-d / 700.0f);
    float lpf   = 17000.0f * std::exp(-d / 160.0f);

    // What is between (the sound environment's processor, sound_env.cpp sound_occlusion): a gun
    // behind a ridge or a building is quieter and loses most of its crack (only the low end
    // comes over or through).
    {
        const sound_occl::Result occ = sound_occlusion(ear, muzzle + glm::vec3(0.0f, 1.0f, 0.0f));
        level *= occ.gain;
        lpf    = std::min(lpf, occ.cutoff_hz);
    }
    lpf    = glm::clamp(lpf, 260.0f, 18000.0f);
    if (level < 0.004f) return;

    if (gated) {
        if (aa_burst_gate_t_ > 0.0f && level < aa_burst_gate_level_ * 1.6f) return;
        aa_burst_gate_t_ = std::max(0.96f - start_s - 0.06f, 0.05f);
        aa_burst_gate_level_ = level;
    }
    AaSound s{};
    s.due = d / 343.0f;
    s.pos = muzzle;
    s.lpf = lpf;
    s.clip = clip;
    s.vol = level;
    s.pitch = 1.0f;
    s.order = 4;
    s.start = start_s;
    aa_sounds_.push_back(s);

    // Valley echo: a later, duller copy arriving from another direction.
    // Its share of the total grows with distance (near guns are almost all
    // direct sound, far guns mostly reflected) - the wet / dry ratio is the
    // ear's other main distance cue.
    const float wet = 0.07f + 0.55f * glm::smoothstep(50.0f, 500.0f, d);
    const float hsh = glm::fract(std::sin(muzzle.x * 12.9898f + muzzle.z * 78.233f) * 43758.5453f);
    AaSound e = s;
    e.due += 0.32f + 0.38f * hsh;
    e.vol  = level * wet;
    e.lpf  = glm::clamp(lpf * 0.45f, 240.0f, 2200.0f);
    const glm::vec3 dir = muzzle - ear;
    const float ang = (hsh > 0.5f ? 1.0f : -1.0f) * (1.4f + hsh);
    e.pos = ear + glm::vec3(dir.x * std::cos(ang) - dir.z * std::sin(ang), dir.y + 0.15f * d,
                            dir.x * std::sin(ang) + dir.z * std::cos(ang));
    if (e.vol >= 0.003f) aa_sounds_.push_back(e);
}

void VulkanEngine::tick_aa_sounds(float dt) {
    aa_burst_gate_t_ = std::max(0.0f, aa_burst_gate_t_ - dt);
    for (size_t i = 0; i < aa_sounds_.size();) {
        AaSound& s = aa_sounds_[i];
        s.due -= dt;
        if (s.due > 0.0f) { ++i; continue; }
        // Leave the last voices for explosions.
        if (audio_ && audio_->active_effects() < 48u)
            world_sound_->play_effect(ClipID(s.clip), s.pos, s.vol, s.pitch, 0.0f, s.lpf, s.order, s.start, false);       // (the hill between was looked at when it was fired)
        aa_sounds_[i] = aa_sounds_.back();
        aa_sounds_.pop_back();
    }
}

void VulkanEngine::spawn_explosion(glm::vec3 pos, float size, bool ground) {
    sharks_noise(pos, 60.0f + 25.0f * size);      // (the sharks in the sea bolt: sharks.cpp)
    // A "ground" blast well above the surface (a bomb whose raycast clipped a
    // spark, a projectile or the voxel tower; the 30 s timeout) is an air
    // burst: no crater, scorch decal or dust ring hanging in the air.
    if (ground && pos.y > std::max(sample_terrain_height(pos.x, pos.z), rt_.water_level) + 4.0f)
        ground = false;
    // THE CROWD (npc/crowd.h): a blast frightens everybody far round (the host's world decides)
    if (npc_) npc_->threat(npc::Threat{ pos, npc::crowd::kBlastDb + 10.0f * std::log10(std::max(size, 0.1f)), npc::ThreatKind::Blast });
    Explosion e{};
    e.pos = pos;
    e.size = size;
    e.ground = ground;
    e.seed = frand_range(spacejet_->rng_state, 0.0f, 100.0f);
    explosions_.push_back(e);
    if (explosions_.size() > 12) explosions_.erase(explosions_.begin());

    // Debris: sparks in an upward cone (ground bursts) or a sphere (air).
    const int bursts = ground ? 7 : 5;
    for (int i = 0; i < bursts; ++i) {
        float a = frand(spacejet_->rng_state) * 6.2831853f;
        float el = ground ? frand_range(spacejet_->rng_state, 0.5f, 1.3f)
                          : frand_range(spacejet_->rng_state, -1.2f, 1.2f);
        glm::vec3 d(std::cos(a) * std::cos(el), std::sin(el), std::sin(a) * std::cos(el));
        spawn_hit_particles(pos + glm::vec3(0.0f, 1.0f, 0.0f), glm::normalize(d), -d);
    }
    // Over open water: a column of spray and a heavy ring wave instead of
    // a scorch mark.
    const bool on_water = ground && water_at(pos.x, pos.z) && pos.y < rt_.water_level + 3.0f;
    // GPU particles (engine/gpu_particles.h): earth and stone thrown out of a ground burst, falling,
    // bouncing and lying where they land; a big one on land leaves a fire burning in its crater
    // (flames, a column of hot smoke, sparks) for half a minute and more. The smoke that hangs on after
    // the raymarched volumes is emitted in tick_fx.
    if (gpup::on()) {
        const float gy = sample_terrain_height(pos.x, pos.z);
        gpup::Burst d; d.kind = ground && !on_water ? gpup::Debris : gpup::Spark;
        d.count = uint32_t((ground ? 90.0f : 40.0f) * std::sqrt(std::max(size, 0.1f)));
        d.pos = pos + glm::vec3(0.0f, 0.6f, 0.0f); d.pos_jit = glm::vec3(1.0f, 0.4f, 1.0f) * size;
        d.vel = ground ? glm::vec3(0.0f, 16.0f, 0.0f) * std::sqrt(std::max(size, 0.1f)) : glm::vec3(0.0f); d.cone = ground ? 0.2f : 0.0f; d.speed_jit = 0.75f; d.vel_jit = ground ? 3.0f : 14.0f;
        d.size = ground && !on_water ? 0.06f : 0.02f; d.size_jit = 0.6f; d.life = ground ? 5.0f : 2.0f; d.life_jit = 0.4f;
        d.color = ground && !on_water ? glm::vec3(0.26f, 0.22f, 0.17f) : glm::vec3(1.0f, 0.55f, 0.2f);
        d.floor_y = gy - 0.05f;
        // (a big burst on land throws its crater out: blast_dirt.cpp - then not this handful of chips)
        const bool on_road = ground && !on_water && world_highway_distance(pos.x, pos.z) < 5.5f + 1.5f * size;
        const bool thrown = ground && !on_water && blast_dirt(glm::vec3(pos.x, gy, pos.z), size, on_road);
        if (!(ground && on_water) && !thrown) gpup::emit(d);
        if (ground && !on_water && size >= 0.7f && glm::distance(pos, player_.eye_position()) < 1500.0f)
            gpup::add_fire(glm::vec3(pos.x, gy, pos.z), 0.6f + 0.5f * size, 30.0f + 15.0f * size, gy);
    }
    if (on_water) {
        spawn_water_splash(pos, glm::clamp(9.0f * size, 2.0f, 16.0f));
        if (!explosions_.empty()) explosions_.back().water = true;
    }
    if (ground && !on_water) spawn_impact_decal(pos + glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0, -1, 0));
    // Big ground blasts (bombs, crashes, falling wreckage) shred the forest.
    if (ground && size >= 0.7f) blast_vegetation(pos, 7.5f * size);
    glass_blast(pos, 10.0f * size);          // the windows near it (glass.cpp)
    car_glass_blast(pos, 6.0f * size);       // ... and the cars' (car_damage.cpp)
    rbreak_blast(pos, 9.0f * size);          // signs, posts, lamps near it go over (roadside_break.cpp)
    // Craters cost a ~12 ms hitch each (height textures, physics, GPU
    // drain): only where they can be seen - not for every far-off bomb.
    if (ground && size >= 0.9f && glm::distance(pos, player_.eye_position()) < 380.0f) make_crater(pos, size);

    const float dist = glm::distance(pos, player_.eye_position());
    // (the view shakes: engine/cam_shake.h - trauma by the blast's size and how far, thrown away from it; 2026-12-03:
    //  the old shake of its own - a jitter of 37 .. 89 Hz - is gone: one shake for everything, one slider)
    view_shake_add(cam_shake::trauma_of_blast(size, dist), player_.eye_position() - pos, "a blast");

    if (dist < 400.0f) {
        kill_flash_t_ = std::max(kill_flash_t_, kKillFlashDuration *
                                 glm::clamp(1.0f - dist / 400.0f, 0.1f, 0.8f));
    }
    play_explosion_audio(pos, size);
    log::infof("[fx] explosion at (%.0f, %.0f, %.0f) size %.2f%s",
               pos.x, pos.y, pos.z, size, ground ? " ground" : " air");
}

// ---------------------------------------------------------------------
// Flags: position-based cloth (Verlet + distance constraints, Jakobsen
// 2001 / Mueller PBD) pinned along the hoist edge to a pole. Forces:
// gravity, and per-triangle aerodynamic drag/lift from the RELATIVE wind
// (F ~ area * (n . v_rel) * n), which is what makes real flags ripple and
// stream. Wind = slowly veering base direction + gusts.
// ---------------------------------------------------------------------
void VulkanEngine::init_flags() {
    flags_.clear();
    // Castle-local tower tops (level.cpp) + the 22 m plateau lift. Not
    // every tower gets a flag: NE + SW corner towers, west gatehouse
    // tower and the keep.
    const float lift = 22.0f;
    struct Spot { glm::vec3 apex; int design; };
    const Spot spots[] = {
        { { 11.0f, 19.2f + lift,  11.0f}, 0 },     // NE corner tower
        { {-11.0f, 19.2f + lift, -11.0f}, 1 },     // SW corner tower
        { {-4.4f,  16.4f + lift,  11.9f}, 1 },     // west gatehouse tower
        { { 0.0f,  15.6f + lift,  -4.0f}, 0 },     // keep
    };
    for (const auto& s : spots) {
        Flag f{};
        f.pole_base = s.apex - glm::vec3(0.0f, 0.4f, 0.0f);
        f.design = s.design;
        f.p.resize(size_t(f.nx) * f.ny);
        glm::vec3 top = f.pole_base + glm::vec3(0.0f, f.pole_h - 0.05f, 0.0f);
        for (int j = 0; j < f.ny; ++j)
            for (int i = 0; i < f.nx; ++i)
                f.p[size_t(j) * f.nx + i] =
                    top + glm::vec3(f.w * float(i) / float(f.nx - 1), -f.h * float(j) / float(f.ny - 1), 0.0f);
        f.pp = f.p;
        flags_.push_back(std::move(f));
    }
}

void VulkanEngine::tick_flags(float dt) {
    if (flags_.empty()) return;
    jobs::wait(flags_jobs_);   // last frame's sim (normally joined by render_fx)
    // Wind: base direction veers slowly; speed gusts on two time scales.
    wind_t_ += dt;
    float ang = 0.6f + 0.5f * std::sin(wind_t_ * 0.031f) + 0.2f * std::sin(wind_t_ * 0.11f);
    float spd = 7.5f + 3.0f * std::sin(wind_t_ * 0.37f) + 2.0f * std::sin(wind_t_ * 1.13f + 1.7f)
              + 1.5f * std::sin(wind_t_ * 2.9f);
    wind_vel_ = glm::vec3(std::cos(ang), 0.0f, std::sin(ang)) * (std::max(1.0f, spd) * env_->wind_scale);

    // Each flag is an independent cloth: simulate them on the worker pool
    // while the main thread carries on with the rest of the frame. Nothing
    // reads the cloth points until render_fx, which joins the group first.
    const glm::vec3 wind = wind_vel_;
    for (auto& fl : flags_) jobs::run(flags_jobs_, [&fl, dt, wind] {
        CPU_SCOPE("+flags-job");
        Flag& f = fl;
        const float h = 1.0f / 120.0f;
        const glm::vec3 g(0.0f, -9.81f, 0.0f);
        f.acc = std::min(f.acc + dt, 0.1f);
        const int nx = f.nx, ny = f.ny;
        const float rx = f.w / float(nx - 1), ry = f.h / float(ny - 1);
        const float rd = std::sqrt(rx * rx + ry * ry);
        auto idx = [nx](int i, int j) { return size_t(j) * nx + i; };
        glm::vec3 top = f.pole_base + glm::vec3(0.0f, f.pole_h - 0.05f, 0.0f);
        static thread_local std::vector<glm::vec3> force;
        force.resize(f.p.size());
        while (f.acc >= h) {
            f.acc -= h;
            std::fill(force.begin(), force.end(), g);
            // Aerodynamic force per triangle, split onto its vertices.
            const float kAir = 0.55f;          // rho * Cd / (2 * mass/area)
            for (int j = 0; j + 1 < ny; ++j) {
                for (int i = 0; i + 1 < nx; ++i) {
                    size_t a = idx(i, j), b = idx(i + 1, j), c = idx(i, j + 1), d = idx(i + 1, j + 1);
                    const size_t tri[2][3] = { { a, b, c }, { b, d, c } };
                    for (const auto& t : tri) {
                        glm::vec3 e1 = f.p[t[1]] - f.p[t[0]], e2 = f.p[t[2]] - f.p[t[0]];
                        glm::vec3 nA = glm::cross(e1, e2);          // |nA| = 2 * area
                        float a2 = glm::length(nA);
                        if (a2 < 1e-6f) continue;
                        glm::vec3 n = nA / a2;
                        glm::vec3 v = ((f.p[t[0]] - f.pp[t[0]]) + (f.p[t[1]] - f.pp[t[1]]) +
                                       (f.p[t[2]] - f.pp[t[2]])) / (3.0f * h);
                        glm::vec3 vr = wind - v;
                        float vn = glm::dot(vr, n);
                        glm::vec3 F = n * (vn * std::abs(vn)) * (kAir * a2 * 0.5f / (rx * ry));
                        // light tangential drag so the cloth streams
                        F += (vr - n * vn) * (0.04f * a2 * 0.5f / (rx * ry));
                        for (size_t k : t) force[k] += F * (1.0f / 3.0f);
                    }
                }
            }
            // Verlet integrate with slight damping.
            for (size_t k = 0; k < f.p.size(); ++k) {
                glm::vec3 cur = f.p[k];
                f.p[k] += (cur - f.pp[k]) * 0.995f + force[k] * (h * h);
                f.pp[k] = cur;
            }
            // Constraints: structural + shear + bending (skip-one), pins.
            auto satisfy = [&](size_t a, size_t b, float rest, float stiff) {
                glm::vec3 dlt = f.p[b] - f.p[a];
                float l = glm::length(dlt);
                if (l < 1e-6f) return;
                glm::vec3 corr = dlt * ((l - rest) / l * 0.5f * stiff);
                f.p[a] += corr;
                f.p[b] -= corr;
            };
            for (int it = 0; it < 6; ++it) {
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        if (i + 1 < nx) satisfy(idx(i, j), idx(i + 1, j), rx, 1.0f);
                        if (j + 1 < ny) satisfy(idx(i, j), idx(i, j + 1), ry, 1.0f);
                        if (i + 1 < nx && j + 1 < ny) {
                            satisfy(idx(i, j), idx(i + 1, j + 1), rd, 0.5f);
                            satisfy(idx(i + 1, j), idx(i, j + 1), rd, 0.5f);
                        }
                        if (i + 2 < nx) satisfy(idx(i, j), idx(i + 2, j), 2.0f * rx, 0.15f);
                        if (j + 2 < ny) satisfy(idx(i, j), idx(i, j + 2), 2.0f * ry, 0.15f);
                    }
                // Hoist edge clamped to the pole (rings can't move).
                for (int j = 0; j < ny; ++j) {
                    glm::vec3 pin = top + glm::vec3(0.0f, -f.h * float(j) / float(ny - 1), 0.0f);
                    f.p[idx(0, j)] = pin;
                    f.pp[idx(0, j)] = pin;
                }
            }
        }
    });
}

glm::vec3 VulkanEngine::bomb_chute_axis(const Bomb& b) const {
    // The canopy trails opposite to the airflow (streams behind while the
    // bomb is still fast, overhead once it sinks), plus a slow pendulum.
    glm::vec3 rel = b.vel - glm::vec3(wind_vel_.x, 0.0f, wind_vel_.z);
    glm::vec3 a = -rel / std::max(glm::length(rel), 1e-3f);
    const float sw = 0.16f * b.open;
    a += glm::vec3(std::sin(b.t * 1.25f + b.phase) * sw, 0.0f, std::cos(b.t * 0.95f + b.phase * 1.7f) * sw);
    return glm::normalize(a);
}

void VulkanEngine::tick_fx(float dt) {
    if (dt <= 0.0f) {
        for (auto& b : bombs_) b.prev_pos = b.pos;   // frozen: zero motion vectors
        return;
    }
    dt = std::min(dt, 0.05f);
    { CPU_SCOPE("+flags"); tick_flags(dt); }
    { CPU_SCOPE("+glass"); glass_tick(dt); }          // broken panes and their pieces (glass.cpp)
    for (auto& e : explosions_) {
        e.t += dt;
        // Smoke drift is integrated (not wind * age): gusts then only
        // nudge the cloud instead of teleporting every puff at once.
        if (e.t > 0.6f) e.drift += wind_vel_ * 0.35f * dt;
        // The smoke that hangs on (GPU particles, engine/gpu_particles.h): as the fireball goes out, a
        // cloud of puffs where it was - they rise while hot, spread, drift off with the wind and thin
        // out over ten seconds and more, after the raymarched puffs (fx_volume.frag) have faded.
        if (e.t >= 2.4f && e.t - dt < 2.4f && gpup::on() && !e.water) {
            const float s = e.size;
            gpup::Burst b; b.kind = gpup::Smoke; b.hot = true;
            b.count = uint32_t(60.0f * std::sqrt(std::max(s, 0.1f)));
            b.pos = e.pos + e.drift + glm::vec3(0.0f, (e.ground ? 9.0f : 3.0f) * s, 0.0f);
            b.pos_jit = glm::vec3(6.0f, 5.0f, 6.0f) * s;
            b.vel = glm::vec3(0.0f, 1.5f, 0.0f); b.vel_jit = 2.0f * s;
            b.size = 2.2f * s; b.size_jit = 0.4f; b.life = 11.0f + 4.0f * s; b.life_jit = 0.3f;
            b.color = glm::vec3(0.16f, 0.15f, 0.14f); b.opacity = 0.55f;
            b.floor_y = e.ground ? e.pos.y - 0.5f : -1.0e9f;
            gpup::emit(b);
        }
    }
    // Delayed secondary detonations (crash fuel / ordnance cook-off).
    for (size_t i = 0; i < pending_booms_.size();) {
        pending_booms_[i].delay -= dt;
        if (pending_booms_[i].delay <= 0.0f) {
            const PendingBoom b = pending_booms_[i];
            pending_booms_.erase(pending_booms_.begin() + i);
            spawn_explosion(b.pos, b.size, b.ground);
        } else ++i;
    }
    explosions_.erase(std::remove_if(explosions_.begin(), explosions_.end(),
                                     [](const Explosion& e) { return e.t > 10.0f; }),
                      explosions_.end());
    craters_frame();              // (security_world.cpp: the craters the shaders see, the holes in the road)
    security_tick(dt);            // (the security centre: incidents, the police sent, the flares)
    nav_tick(dt);                 // (people/nav_glue.cpp: the navmesh thread fed - the players, the tiles' ground, the obstacles, the packages)
    wanted_tick(dt);              // (wanted_world.cpp: the players' stars, the police that hunt them, the armed people's fire)
    blast_dirt_tick(dt);          // (blast_dirt.cpp: what follows a blast)

    // Test hook: VIBE_TEST_CHUTE=1 hangs an opened parachute bomb in front of the camera.
    static const bool kTestChute = std::getenv("VIBE_TEST_CHUTE") != nullptr;
    if (kTestChute && bombs_.empty()) {
        Bomb b{};
        b.pos = player_.position + glm::vec3(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw)) * 24.0f + glm::vec3(0.0f, 26.0f, 0.0f);
        b.prev_pos = b.pos; b.vel = glm::vec3(3.0f, -8.5f, 0.0f); b.chute = true; b.t = 0.5f; b.open = 1.0f;
        bombs_.push_back(b);
    }
    // Test hook: VIBE_TEST_BOMB=<frame>,<x>,<z>[,<size>] - at that frame a bomb goes off on the ground
    // at (x, z) (size 2.3: an aircraft's bomb). VIBE_TEST_BOMB=<frame>,<metres> - that far ahead of the eye.
    // Several, separated by ';'. (Away from home a crater is written into the stored ground: run such
    // tests with VIBE_REGION_DIR=<a scratch folder>, or the hole stays in cache/regions.)
    if (static const char* tb = std::getenv("VIBE_TEST_BOMB"); tb) {
        static std::vector<glm::vec4> todo = [] {
            std::vector<glm::vec4> v;
            for (const char* p = std::getenv("VIBE_TEST_BOMB"); p && *p;) {
                float a[4] = { 0.0f, 0.0f, 1.0e9f, 2.3f };
                const int n = std::sscanf(p, "%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3]);
                if (n >= 2) v.push_back(glm::vec4(a[0], a[1], a[2], a[3]));
                p = std::strchr(p, ';'); if (p) ++p;
            }
            return v;
        }();
        for (glm::vec4& t : todo) {
            if (t.x < 0.0f || float(frame_number_) < t.x) continue;
            glm::vec3 at(t.y, 0.0f, t.z);
            if (t.z > 1.0e8f) at = player_.position + glm::vec3(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw)) * t.y;
            at.y = car_ground(at.x, at.z);
            log::infof("[bomb] test: a bomb of size %.1f at (%.1f, %.1f, %.1f), frame %llu", double(t.w), double(at.x), double(at.y), double(at.z), (unsigned long long)frame_number_);
            spawn_explosion(at, t.w, true);
            t.x = -1.0f;
        }
    }
    // Bombs: ballistic with light quadratic drag; detonate on terrain,
    // water or anything the physics raycast hits (castle, crates).
    for (auto it = bombs_.begin(); it != bombs_.end();) {
        Bomb& b = *it;
        b.prev_pos = b.pos;
        b.t += dt;
        float v = glm::length(b.vel);
        if (b.chute) {
            // Retarded bomb: the canopy opens 0.45 s after release; drag is
            // quadratic in the speed RELATIVE to the wind, so it ends up
            // sinking at ~8.5 m/s and drifting with the wind. Implicit
            // drag step (stable at the 130 m/s opening shock).
            if (b.t > 0.45f) b.open = std::min(1.0f, b.open + dt / 0.7f);
            const float k = glm::mix(0.00025f, kFxG / (8.5f * 8.5f), b.open * b.open);
            const glm::vec3 wind(wind_vel_.x, 0.0f, wind_vel_.z);
            glm::vec3 rel = b.vel - wind;
            rel.y -= kFxG * dt;
            rel /= (1.0f + k * glm::length(rel) * dt);
            b.vel = rel + wind;
        } else {
            glm::vec3 drag = (v > 1e-3f) ? -b.vel * (v * 0.00025f) : glm::vec3(0.0f);
            b.vel += (glm::vec3(0.0f, -kFxG, 0.0f) + drag) * dt;
        }
        b.pos += b.vel * dt;
        // Smoke trail: a point every ~25 ms, kept 2.2 s (free-fall bombs).
        if (!b.chute) {
            b.trail_acc += dt;
            if (b.trail.empty() || b.trail_acc >= 0.025f) {
                b.trail.push_back({ b.pos, b.t });
                b.trail_acc = 0.0f;
            }
            while (!b.trail.empty() && b.t - b.trail.front().t > 2.2f) b.trail.erase(b.trail.begin());
        }
        bool boom = false;
        glm::vec3 at = b.pos;
        glm::vec3 seg = b.pos - b.prev_pos;
        float sl = glm::length(seg);
        if (physics_ && sl > 1e-4f) {
            auto rh = physics_->raycast(b.prev_pos, seg / sl, sl);
            if (rh.hit) { boom = true; at = rh.position; }
        }
        // (the streamed places' building shells - the hangar's roof - are no bodies of the physics: engine/blast_solids.h)
        if (glm::vec3 sh; sl > 1e-4f && blast_solids::hit(b.prev_pos, boom ? at : b.pos, sh)) {
            boom = true; at = sh;
            if (static const bool lg = std::getenv("VIBE_LOG_BOMB") != nullptr; lg)      // VIBE_LOG_BOMB=1: a bomb stopped by a building's shell (where)
                log::infof("[bomb] struck a building's shell at (%.1f, %.1f, %.1f)", double(at.x), double(at.y), double(at.z));
        }
        float gh = std::max(sample_terrain_height(b.pos.x, b.pos.z), rt_.water_level);
        if (!boom && b.pos.y <= gh) { boom = true; at = glm::vec3(b.pos.x, gh, b.pos.z); }
        if (!boom && b.t > 30.0f) { boom = true; }
        if (boom) {
            spawn_explosion(at, b.size, true);
            if (b.strike && !b.strike_remote) { airstrike_.phase = 3; airstrike_.t = 0.0f; }
            it = bombs_.erase(it);
        } else {
            ++it;
        }
    }
}

// ---------------------------------------------------------------------
// GPU resources
// ---------------------------------------------------------------------
void VulkanEngine::init_fx() {
    const std::string sd = VIBE_SHADER_DIR;
    fx_->vert_module        = vkpipe::load_shader_module(device_, sd + "/fx.vert.spv");
    fx_->ribbon_frag_module = vkpipe::load_shader_module(device_, sd + "/fx_ribbon.frag.spv");
    fx_->volume_frag_module = vkpipe::load_shader_module(device_, sd + "/fx_volume.frag.spv");
    fx_->decal_frag_module  = vkpipe::load_shader_module(device_, sd + "/fx_decal.frag.spv");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = fx_->vert_module;
    cfg.frag = fx_->ribbon_frag_module;
    cfg.layout = pipeline_layout_;
    cfg.color_format = scene_color_format_;
    cfg.color_attachment_count = 1;
    cfg.depth_format = depth_format_;
    VkVertexInputBindingDescription vb{};
    vb.binding = 0; vb.stride = sizeof(Vertex); vb.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    cfg.vbindings = { vb };
    VkVertexInputAttributeDescription a0{}, a1{}, a2{};
    a0.location = 0; a0.format = VK_FORMAT_R32G32B32_SFLOAT; a0.offset = offsetof(Vertex, position);
    a1.location = 1; a1.format = VK_FORMAT_R32G32B32_SFLOAT; a1.offset = offsetof(Vertex, normal);
    a2.location = 2; a2.format = VK_FORMAT_R32G32_SFLOAT;    a2.offset = offsetof(Vertex, uv);
    cfg.vattrs = { a0, a1, a2 };
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = true;
    cfg.depth_write = false;
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    cfg.premultiplied_blend = true;
    fx_->ribbon_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    cfg.depth_test = false;
    fx_->ribbon_refl_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    cfg.depth_test = true;

    // Volumes: camera outside the box -> front faces, depth-tested (the
    // opaque scene occludes the box front); inside -> back faces, no test.
    cfg.frag = fx_->volume_frag_module;
    cfg.cull = VK_CULL_MODE_BACK_BIT;
    fx_->volume_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    cfg.cull = VK_CULL_MODE_FRONT_BIT;
    cfg.depth_test = false;
    fx_->volume_inside_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    // Decals: back faces of the projection box, no depth test (works with
    // the camera inside the box); the shader bounds the mark itself.
    cfg.frag = fx_->decal_frag_module;
    fx_->decal_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    // Glass: the panes of the static meshes, opaque to the blender (the shader itself reads
    // what is behind), depth-tested against the scene.
    fx_->glass_vert_module = vkpipe::load_shader_module(device_, sd + "/glass.vert.spv");
    fx_->glass_frag_module = vkpipe::load_shader_module(device_, sd + "/glass.frag.spv");
    cfg.vert = fx_->glass_vert_module;
    cfg.frag = fx_->glass_frag_module;
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = true;
    cfg.premultiplied_blend = false;
    fx_->glass_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    // A cracked or broken pane: the same state, its own shaders (glass.cpp, glass_pane.frag).
    glass_->pane_vert = vkpipe::load_shader_module(device_, sd + "/glass_pane.vert.spv");
    glass_->pane_frag = vkpipe::load_shader_module(device_, sd + "/glass_pane.frag.spv");
    cfg.vert = glass_->pane_vert;
    cfg.frag = glass_->pane_frag;
    glass_->pane_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    // The lenses after the upscaler, at the output's resolution (glass.cpp glass_draw_lenses_hr).
    glass_lens_hr_init();

    for (int i = 0; i < 2; ++i) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = sizeof(Vertex) * kFxMaxVerts;
        bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo ai{};
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &fx_->vbuf[i], &fx_->valloc[i], &ai),
                 "fx vertex buffer");
        fx_->vmapped[i] = ai.pMappedData;
    }
    log::info("[fx] pipelines + ribbon buffers ready");
}

void VulkanEngine::destroy_fx() {
    jobs::wait(flags_jobs_);
    glass_destroy();
    for (VkPipeline* p : { &fx_->ribbon_refl_pipeline, &fx_->ribbon_pipeline, &fx_->volume_pipeline, &fx_->volume_inside_pipeline,
                           &fx_->decal_pipeline, &fx_->glass_pipeline }) {
        if (*p) vkDestroyPipeline(device_, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    for (VkShaderModule* m : { &fx_->vert_module, &fx_->ribbon_frag_module, &fx_->volume_frag_module,
                               &fx_->decal_frag_module, &fx_->glass_vert_module, &fx_->glass_frag_module }) {
        if (*m) vkDestroyShaderModule(device_, *m, nullptr);
        *m = VK_NULL_HANDLE;
    }
    for (int i = 0; i < 2; ++i) {
        if (fx_->vbuf[i]) vmaDestroyBuffer(allocator_, fx_->vbuf[i], fx_->valloc[i]);
        fx_->vbuf[i] = VK_NULL_HANDLE;
        fx_->vmapped[i] = nullptr;
    }
}

// ---------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------
namespace {
struct RibbonBuilder {
    std::vector<Vertex> v;
    glm::vec3 eye{0.0f};
    // Camera-facing strip through `p` with per-point half-width, alpha
    // and tint. uv = (alpha, -1..+1 across).
    void strip(const std::vector<glm::vec3>& p, const std::vector<float>& w,
               const std::vector<float>& a, const glm::vec3& tint) {
        const size_t n = p.size();
        if (n < 2) return;
        static thread_local std::vector<glm::vec3> side;   // reused scratch (no per-strip alloc)
        side.resize(n);
        for (size_t i = 0; i < n; ++i) {
            glm::vec3 t = (i + 1 < n) ? p[i + 1] - p[i] : p[i] - p[i - 1];
            if (i > 0 && i + 1 < n) t = p[i + 1] - p[i - 1];
            glm::vec3 s = glm::cross(t, eye - p[i]);
            float l = glm::length(s);
            side[i] = l > 1e-6f ? s / l * w[i] : glm::vec3(0.0f, w[i], 0.0f);
        }
        for (size_t i = 0; i + 1 < n; ++i) {
            Vertex q0{p[i] - side[i],         tint, {a[i], -1.0f}};
            Vertex q1{p[i] + side[i],         tint, {a[i],  1.0f}};
            Vertex q2{p[i + 1] + side[i + 1], tint, {a[i + 1],  1.0f}};
            Vertex q3{p[i + 1] - side[i + 1], tint, {a[i + 1], -1.0f}};
            v.insert(v.end(), { q0, q1, q2, q0, q2, q3 });
        }
    }
    void segment(glm::vec3 a, glm::vec3 b, float w, float alpha, glm::vec3 tint) {
        strip({ a, b }, { w, w }, { alpha, alpha }, tint);
    }
    void billboard(glm::vec3 c, float r, glm::vec3 right, glm::vec3 up, glm::vec3 tint) {
        glm::vec3 R = right * r, U = up * r;
        Vertex q0{c - R - U, tint, {-1.0f, -1.0f}};
        Vertex q1{c + R - U, tint, { 1.0f, -1.0f}};
        Vertex q2{c + R + U, tint, { 1.0f,  1.0f}};
        Vertex q3{c - R + U, tint, {-1.0f,  1.0f}};
        v.insert(v.end(), { q0, q1, q2, q0, q2, q3 });
    }
};
}  // namespace

void VulkanEngine::render_fx(VkCommandBuffer cmd) {
    if (!fx_->ribbon_pipeline) return;
    const FrameView& fv = current_frame_view_;
    const glm::vec3 eye = fv.eye_pos;
    const glm::vec3 cam_fwd = -glm::vec3(fv.inv_view[2]);
    const glm::vec3 cam_right = glm::vec3(fv.inv_view[0]);
    const glm::vec3 cam_up = glm::vec3(fv.inv_view[1]);
    const float now = static_cast<float>(glfwGetTime());
    const float px_ang = 1.678f / std::max(1.0f, static_cast<float>(render_extent_.height));
    auto min_w = [&](glm::vec3 p, float w, float px) {
        return std::max(w, glm::distance(p, eye) * px_ang * px);
    };

    // ---- Build ribbons, grouped by kind ----
    // Builders persist across frames (capacity reused, no per-frame heap churn).
    // (the power station's steam and the power lines' wires: filled by power_fx below)
    struct PSteam { glm::vec3 c; float r, squash, age, seed, dens, fade, scroll; };
    static std::vector<PSteam> psteam;
    static RibbonBuilder pwire;
    psteam.clear(); pwire.v.clear(); pwire.eye = eye;
    static RibbonBuilder lbeam;      // (the beach bar's show: light beams in the air - kind 15 in fx_ribbon.frag; places/beach.cpp beach_party_fx)
    lbeam.v.clear(); lbeam.eye = eye;
    static RibbonBuilder smoke, glow, flash, flame, jflame;      // (flame: the aircraft's afterburners - kind 9 in fx_ribbon.frag; jflame: their puffs, kind 13)
    smoke.v.clear(); glow.v.clear(); flash.v.clear(); flame.v.clear(); jflame.v.clear();
    smoke.eye = glow.eye = flash.eye = flame.eye = jflame.eye = eye;
    // A LAMP'S GLOW SEEN FROM AFAR (2026-12-01, the owner: "the red lights at the launch pad glow
    // too much; I expect less glow when distance increases", "the glow vibrates"). The glow discs
    // were max(world radius, N pixels) at a fixed brightness: from a few hundred metres every lamp
    // was the same 2 - 3 px disc at full brightness (a constant screen-size blob, and the glare's
    // star over it), and its core, 0.3 of that, was under a pixel - a source under a pixel is
    // sampled differently every frame under the upscaler's jitter, so it shimmered.
    // Now: (1) never under kGlowMinPx render pixels of radius (the profile's core is then about a
    // pixel wide: stable under jitter); (2) the brightness falls with the square of the distance
    // beyond `far_m` metres, where the lamp has become a point - what it sends to the eye falls
    // with 1/d^2, its glow (lens, bloom) keeps a fixed angular size and dims. Inside `far` as
    // before. VIBE_TEST_GLOW_OLD=1: as it was.
    static const bool glow_old = std::getenv("VIBE_TEST_GLOW_OLD") != nullptr;
    constexpr float kGlowMinPx = 3.0f;
    auto point_glow = [&](glm::vec3 p, float r_world, float px_old, float far_m, glm::vec3 tint) {
        const float d = glm::distance(p, eye);
        if (glow_old) { flash.billboard(p, std::max(r_world, d * px_ang * px_old), cam_right, cam_up, tint); return; }
        const float fall = d > far_m ? (far_m / d) * (far_m / d) : 1.0f;
        if (fall < 0.004f) return;
        flash.billboard(p, std::max(r_world, d * px_ang * kGlowMinPx), cam_right, cam_up, tint * fall);
    };

    // Contrails + afterburner glow.
    fn_part([&] {
    for (const auto& f : spacejet_->flights) {
        if (f.trail.size() >= 2) {
            // Contrail (white vapour) up to the moment of the hit, then a
            // thick, dark, oily smoke column from the burning wreck. The two
            // strips share the split point so the trail stays continuous.
            std::vector<glm::vec3> p, sp; std::vector<float> w, a, sw, sa;
            p.reserve(f.trail.size() + 1);
            for (const auto& tp : f.trail) {
                float age = f.t - tp.t;
                if (tp.smoke > 0.5f) {
                    if (sp.empty() && !p.empty()) {   // bridge from the contrail
                        sp.push_back(p.back()); sw.push_back(w.back()); sa.push_back(a.back());
                    }
                    // Real smoke plumes don't fade uniformly: turbulence tears
                    // the column into clumps with clear gaps, and each clump
                    // wanders off on its own (divergence) while it spreads and
                    // thins. Everything keys off the sample's birth time, so a
                    // clump keeps its identity frame to frame (no flicker).
                    auto vn1 = [](float x) {   // 1D value noise, 0..1
                        auto h = [](float n) { return glm::fract(std::sin(n * 127.1f) * 43758.5453f); };
                        float i = std::floor(x), fr = x - i;
                        fr = fr * fr * (3.0f - 2.0f * fr);
                        return glm::mix(h(i), h(i + 1.0f), fr);
                    };
                    const float key = tp.t * 2.6f + float(f.id) * 17.3f;
                    float clump = vn1(key);
                    float clump2 = vn1(key * 2.3f + 5.1f);
                    // Gaps open up as the smoke ages (young smoke is solid).
                    float gap_thr = glm::mix(0.0f, 0.55f, glm::clamp(age / 1.2f, 0.0f, 1.0f));
                    float gap = glm::smoothstep(gap_thr, gap_thr + 0.18f, clump * 0.7f + clump2 * 0.3f);
                    // Divergence: each clump drifts sideways / up in its own
                    // direction, growing with age.
                    float ang = vn1(key * 0.7f + 31.0f) * 12.566f;
                    glm::vec3 div(std::cos(ang), 0.35f + 0.65f * vn1(key + 77.0f), std::sin(ang));
                    glm::vec3 pos = tp.p + glm::vec3(0.0f, age * 1.2f, 0.0f) + wind_vel_ * (0.3f * age) +
                                    div * (age * age * 1.6f * f.scale);
                    if (sp.empty() && !p.empty()) pos = p.back();
                    sp.push_back(pos);
                    float wd = (1.1f + age * 2.6f) * f.scale * (0.75f + 0.5f * clump2);
                    sw.push_back(min_w(tp.p, wd, 1.2f));
                    // ~2.5 s life; alpha also thins as the plume spreads.
                    float life = glm::clamp(1.0f - age / 2.6f, 0.0f, 1.0f);
                    sa.push_back(life * life * gap * std::min(1.0f, age * 4.0f + 0.3f) * 0.9f);
                    continue;
                }
                p.push_back(tp.p + glm::vec3(0.0f, age * 0.6f, 0.0f));   // slow rise
                float wd = (0.45f + age * 0.75f + std::min(tp.g, 8.0f) * 0.05f) * f.scale;
                w.push_back(min_w(tp.p, wd, 0.8f));
                float life = 1.0f - age / 6.0f;
                a.push_back(std::max(0.0f, life * life) * 0.55f);
            }
            if (!f.dead && !f.destroying) {
                glm::vec3 ex = f.pos - f.fwd * (3.0f * f.scale * 0.9f);
                p.push_back(ex); w.push_back(min_w(ex, 0.35f * f.scale, 0.8f)); a.push_back(0.0f);
            }
            if (!f.dead && f.destroying) {
                sp.push_back(f.pos); sw.push_back(min_w(f.pos, 1.0f * f.scale, 1.2f)); sa.push_back(0.6f);
            }
            smoke.strip(p, w, a, glm::vec3(0.92f, 0.93f, 0.95f));
            smoke.strip(sp, sw, sa, glm::vec3(0.07f, 0.065f, 0.06f));
        }
        // (the live engine's exhaust - core, afterburner plume, shock diamonds - is airfield_jet_fx's, below)
        if (!f.dead && f.destroying) {
            // Burning wreck: flames stream back along the FLIGHT PATH (was a
            // fixed 9 m streak along the nose axis, which stuck out sideways
            // while the airframe tumbled), length grows with airspeed, and
            // the fire flickers in two layers.
            float sp = glm::length(f.crash_vel);
            glm::vec3 back = sp > 1.0f ? -f.crash_vel / sp : -f.fwd;
            float flick = 0.8f + 0.2f * std::sin(now * 41.0f + float(f.id) * 3.1f);
            float len = (3.5f + sp * 0.035f) * f.scale * flick;
            glow.segment(f.pos, f.pos + back * len, min_w(f.pos, 1.6f * f.scale, 1.6f), 2.2f * flick,
                         glm::vec3(1.0f, 0.38f, 0.06f));
            glow.segment(f.pos, f.pos + back * len * 0.45f, min_w(f.pos, 0.8f * f.scale, 1.2f), 3.0f,
                         glm::vec3(1.0f, 0.75f, 0.35f));
        }
    }
    // The aircraft's engines: core glow, afterburner plume with shock diamonds, dry-thrust glow, by
    // throttle and afterburner; and touch-down tyre smoke (airfield.cpp airfield_jet_fx).
    airfield_jet_fx([&](glm::vec3 a, glm::vec3 b, float w, float alpha, glm::vec3 tint, int kind) {
        if (kind == 2) flame.segment(a, b, min_w(a, w, 1.0f), alpha, tint);
        else if (kind == 1) glow.segment(a, b, min_w(a, w, 1.0f), alpha, tint);
        else smoke.segment(a, b, min_w(a, w, 1.0f), alpha, tint);
    }, [&](glm::vec3 c, float r, glm::vec3 tint) { jflame.billboard(c, r, cam_right, cam_up, tint); }, now);
    // The beach bar's evening (places/beach.cpp "THE EVENING"): beams of its lamps, flames, glints
    beach_party_fx(eye, [&](glm::vec3 a, glm::vec3 b, float w0, float w1, float k0, float k1, glm::vec3 tint) { lbeam.strip({ a, b }, { w0, w1 }, { k0, k1 }, tint); },
                   [&](glm::vec3 c, float r, glm::vec3 tint) { jflame.billboard(c, r, cam_right, cam_up, tint); });
    // The power station's steam and aviation lights, the power lines' wires (places/power_station.cpp power_fx,
    // power_lines.cpp): the wires are ribbons of kind 16 in fx_ribbon.frag, the steam volumes of kind 3 in fx_volume.frag
    power_fx(eye, env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(-2.0f, 14.0f, rt_.sun_pitch_deg), now, px_ang,
             [&](glm::vec3 p, float rw, float px, float far_m, glm::vec3 tint) { point_glow(p, rw, px, far_m, tint); },
             [&](const std::vector<glm::vec3>& p, const std::vector<float>& w, const std::vector<float>& a, glm::vec3 tint) { pwire.strip(p, w, a, tint); },
             [&](glm::vec3 c, float r, float squash, float age, float seed, float dens, float fade, float scroll) { psteam.push_back({ c, r, squash, age, seed, dens, fade, scroll }); });
    // The flown aircraft's gun (tracers, the muzzle), its flares' smoke, the smoke of its damage (vehicles/air_combat.cpp)
    air_fx([&](glm::vec3 a, glm::vec3 b, float w, float px, float alpha, glm::vec3 tint, int kind) {
        (kind == 1 ? glow : kind == 2 ? flame : smoke).segment(a, b, min_w(a, w, px), alpha, tint);
    }, [&](glm::vec3 c, float r, float px, glm::vec3 tint) { flash.billboard(c, min_w(c, r, px), cam_right, cam_up, tint); }, now);
    // Break-up wreckage: dark smoke trail per piece (thickening, thinning
    // with age) and flames streaming back along the fall for burning ones.
    for (const auto& d : jet_debris_) {
        if (d.trail.size() >= 2) {
            std::vector<glm::vec3> p; std::vector<float> w, a;
            p.reserve(d.trail.size() + 1);
            const float base_w = d.chunk >= 0 ? 0.9f : 0.35f;
            for (const auto& tp : d.trail) {
                float age = d.t - tp.w;
                p.push_back(glm::vec3(tp) + glm::vec3(0.0f, age * 1.0f, 0.0f) + wind_vel_ * (0.3f * age));
                w.push_back(min_w(glm::vec3(tp), (base_w + age * 1.8f) * d.scale, 1.0f));
                float life = glm::clamp(1.0f - age / 3.0f, 0.0f, 1.0f);
                a.push_back(life * life * 0.75f);
            }
            p.push_back(d.pos); w.push_back(min_w(d.pos, base_w * d.scale, 1.0f)); a.push_back(0.7f);
            smoke.strip(p, w, a, glm::vec3(0.08f, 0.075f, 0.07f));
        }
        if (d.burning) {
            float sp = glm::length(d.vel);
            glm::vec3 back = sp > 1.0f ? -d.vel / sp : glm::vec3(0, 1, 0);
            float flick = 0.75f + 0.25f * std::sin(now * 37.0f + float(d.id) * 1.7f);
            float len = (d.chunk >= 0 ? 3.0f : 1.2f) * d.scale * flick;
            glow.segment(d.pos, d.pos + back * len, min_w(d.pos, (d.chunk >= 0 ? 1.0f : 0.4f) * d.scale, 1.0f),
                         2.4f * flick, glm::vec3(1.0f, 0.42f, 0.08f));
        }
    }
    // Falling bombs: a smoke trail along the actual (parabolic) path -
    // thin and dense at the bomb, widening and thinning out behind it.
    for (const auto& b : bombs_) {
        if (b.chute) continue;
        const size_t n = b.trail.size();
        for (size_t i = 0; i + 1 <= n; ++i) {
            const glm::vec3 p0 = b.trail[i].p;
            const glm::vec3 p1 = (i + 1 < n) ? b.trail[i + 1].p : b.pos;
            const float age = glm::clamp((b.t - b.trail[i].t) / 2.2f, 0.0f, 1.0f);
            const float w = glm::mix(0.22f, 1.5f, age) * (b.strike ? 1.3f : 1.0f);
            const float a = 0.5f * (1.0f - age) * (1.0f - age);
            smoke.segment(p0, p1, min_w(p0, w, 0.9f), a, glm::vec3(0.82f, 0.80f, 0.78f));
        }
    }
    // Airstrike marker: a pulsing ring + a light column on the marked
    // target while the aircraft is inbound / the bomb is falling, and a
    // thin aim ring under the crosshair while the tablet is in hand.
    {
        auto ring = [&](glm::vec3 c, float r, float w, float alpha, glm::vec3 tint) {
            const int N = 28;
            glm::vec3 prev{};
            for (int i = 0; i <= N; ++i) {
                const float a = 6.2831853f * float(i) / float(N);
                glm::vec3 p(c.x + std::cos(a) * r, 0.0f, c.z + std::sin(a) * r);
                p.y = std::max(sample_terrain_height(p.x, p.z), rt_.water_level) + 0.25f;
                if (i > 0) glow.segment(prev, p, min_w(p, w, 1.6f), alpha, tint);
                prev = p;
            }
        };
        if (airstrike_.phase == 1 || airstrike_.phase == 2) {
            const glm::vec3 t = airstrike_.target;
            const float pulse = 0.6f + 0.4f * std::sin(now * 9.0f);
            const glm::vec3 red(1.0f, 0.16f, 0.05f);
            ring(t, 6.0f, 0.22f, 2.2f * pulse, red);
            ring(t, 2.0f + 4.0f * glm::fract(now * 0.8f), 0.12f, 1.2f, red);
            glow.segment(t + glm::vec3(0.0f, 0.3f, 0.0f), t + glm::vec3(0.0f, 70.0f, 0.0f), min_w(t, 0.35f, 2.0f),
                         1.3f * pulse, red);
        } else if (tablet_in_hand() && airstrike_.aim_valid && airstrike_.phase == 0) {
            ring(airstrike_.aim, 6.0f, 0.10f, 1.4f, glm::vec3(0.2f, 1.0f, 0.5f));
            ring(airstrike_.aim, 0.6f, 0.08f, 1.4f, glm::vec3(0.2f, 1.0f, 0.5f));
        }
    }
    // Laser bolts: from the barrel (converging onto the flight line) to
    // the bolt's nose. Thin white-hot core + magenta halo, additive.
    if (physics_) {
        for (const auto& pr : projectiles_) {
            glm::mat4 world;
            if (!physics_->get_body_world_matrix_h(pr.jolt_handle, world)) continue;
            glm::vec3 pos(world[3]);
            glm::vec3 vel = physics_->get_linear_velocity_h(pr.jolt_handle);
            float vl = glm::length(vel);
            glm::vec3 dir = vl > 1e-3f ? vel / vl : pr.initial_dir;
            float flown = glm::distance(pos, pr.spawn_origin);
            float conv  = std::max(0.0f, 1.0f - flown / 12.0f);
            glm::vec3 head = pos + dir * pr.half_length + pr.trail_offset * conv;
            glm::vec3 barrel = pr.spawn_origin + pr.trail_offset;
            // Motion-blurred streak: as long as the bolt flies in about a
            // hundredth of a second (so a fast bolt reads as a streak, not a
            // dot that jumps), shorter at high fire rates, never longer than
            // what it has flown since the barrel.
            const float want = glm::clamp(vl * 0.011f, 1.2f, 26.0f) * (pr.half_length / kProjectileHalf);
            float len = std::min(want, glm::dot(head - barrel, dir));
            if (len < 0.02f) continue;
            glm::vec3 tail = head - dir * len;
            glm::vec3 mid  = head - dir * (len * 0.35f);
            // The streak only becomes visible some way out from the gun (it
            // used to start 1.5 m from the eye and flare over the barrel).
            auto near_k = [&](glm::vec3 p) {
                return glm::smoothstep(1.0f, 3.5f, glm::distance(p, barrel));       // (from a metre out of the barrel)
            };
            // Gradient: bright head, fading to nothing along the tail.
            glow.strip({ tail, mid, head },
                       { min_w(tail, 0.015f, 1.0f), min_w(mid, 0.03f, 1.3f), min_w(head, 0.04f, 1.4f) },
                       { 0.0f, 0.30f * near_k(mid), near_k(head) }, pr.rifle ? kBulletTint : glm::vec3(1.0f, 0.25f, 0.75f));      // (a bullet: a warm tracer - 2026-12-10, the owner: "bullets, not lasers")
        }
    }
    });
    // Anti-aircraft tracers: red glowing streaks (~15 m) + muzzle flashes.
    fn_part([&] {
    for (const auto& r : aa_rounds_) {
        // (the tracer burns out over its last half second, aa.cpp kTracerBurn; the round flies on unseen)
        const float burn = 1.0f - glm::smoothstep(1.9f, 2.4f, r.t);
        if (burn <= 0.0f) continue;
        glm::vec3 d = glm::normalize(r.vel);
        float len = std::min(16.0f, glm::length(r.vel) * 0.022f);
        glm::vec3 tail = r.pos - d * len;
        glow.strip({ tail, r.pos }, { min_w(tail, 0.10f, 1.3f), min_w(r.pos, 0.16f * (0.6f + 0.4f * burn), 1.8f) },
                   { 0.15f * burn, 1.4f * burn }, glm::vec3(1.0f, 0.06f + 0.10f * (1.0f - burn), 0.03f));
    }
    for (const auto& v : aa_) {
        if (v.flash_t <= 0.0f || v.kind == 1) continue;
        glm::mat4 m[4];
        aa_part_models(v, false, m);
        glm::vec3 mz = glm::vec3(m[2] * glm::vec4(aa_muzzle_[v.flash_barrel], 1.0f));
        flash.billboard(mz, 1.1f, cam_right, cam_up, glm::vec3(1.0f, 0.55f, 0.25f) * 3.0f);
    }
    // The armed NPCs' muzzle flashes (people/wanted_world.cpp): a hot core at the muzzle and a short tongue along the shot
    wanted_flashes([&](glm::vec3 p, glm::vec3 d, float k) {
        const float i = k * k;
        flash.billboard(p, min_w(p, 0.22f + 0.10f * k, 2.5f), cam_right, cam_up, glm::vec3(1.0f, 0.72f, 0.32f) * (6.0f * i));
        glow.segment(p, p + d * (0.35f * k + 0.1f), min_w(p, 0.06f, 1.5f), 1.6f * i, glm::vec3(1.0f, 0.6f, 0.22f));
    });
    // Missiles: dense white motor smoke that spreads and thins, the motor
    // flame while it burns, and a bright flash at ignition.
    for (const auto& s : sam_missiles_) {
        if (s.trail.size() >= 2) {
            static std::vector<glm::vec3> p; static std::vector<float> w, a;   // reused every frame
            p.clear(); w.clear(); a.clear();
            for (const auto& tp : s.trail) {
                float age = s.t - tp.w;
                float burn = 1.0f - glm::smoothstep(7.0f - 0.8f, 7.0f, tp.w);   // thinner after burnout
                p.push_back(glm::vec3(tp) + wind_vel_ * (0.25f * age) + glm::vec3(0.0f, 0.35f * age, 0.0f));
                w.push_back(min_w(glm::vec3(tp), 0.45f + 2.4f * std::sqrt(age), 1.2f));
                float life = glm::clamp(1.0f - age / 8.0f, 0.0f, 1.0f);
                a.push_back(life * life * (0.25f + 0.65f * burn));
            }
            if (!s.dead) { p.push_back(s.pos); w.push_back(min_w(s.pos, 0.35f, 1.2f)); a.push_back(0.9f); }
            smoke.strip(p, w, a, glm::vec3(0.86f, 0.85f, 0.83f));
        }
        if (!s.dead && s.t < 7.0f) {
            float flick = 0.8f + 0.2f * std::sin(now * 53.0f + s.t * 11.0f);
            glm::vec3 tail = s.pos - s.dir * (5.5f * flick);
            glow.strip({ tail, s.pos }, { min_w(tail, 0.15f, 1.2f), min_w(s.pos, 0.42f, 2.2f) },
                       { 0.0f, 2.6f * flick }, glm::vec3(1.0f, 0.62f, 0.22f));
            flash.billboard(s.pos, (s.t < 0.3f ? 4.5f : 1.6f) * flick, cam_right, cam_up,
                            glm::vec3(1.0f, 0.7f, 0.35f) * (s.t < 0.3f ? 5.0f : 2.2f));
        }
    }
    // Decoy flares: blinding magnesium points with a short smoke tail.
    for (const auto& fl : flares_) {
        float k = glm::clamp(1.0f - fl.t / fl.life, 0.0f, 1.0f);
        float flick = 0.75f + 0.25f * std::sin(now * 61.0f + float(fl.id) * 2.3f);
        flash.billboard(fl.pos, min_w(fl.pos, 2.2f, 5.0f) * (0.6f + 0.4f * k) * flick, cam_right, cam_up,
                        glm::vec3(1.0f, 0.86f, 0.62f) * (7.0f * std::sqrt(k)));
        glm::vec3 d = glm::normalize(fl.vel + glm::vec3(1e-4f));
        smoke.segment(fl.pos - d * (6.0f + 10.0f * fl.t), fl.pos, min_w(fl.pos, 0.5f, 1.0f), 0.3f * k,
                      glm::vec3(0.9f));
    }
    // The launch site's lights: a flare round every lamp (a soft disc, a bright core and a
    // streak, larger and brighter the darker it is), a floodlight's beam in the air toward the
    // pad, and the red obstruction lights - steady on the masts, tanks and apron, flashing on
    // the tower.
    if (globe::current().home && !pad_lights_.empty() && glm::distance(eye, launch_pad_) < 9000.0f) {
        const float night = env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(-2.0f, 14.0f, rt_.sun_pitch_deg);
        // A LAMP BEHIND A MOUNTAIN IS NOT SEEN. These flares are drawn over the picture, and far
        // land is not in the depth buffer they are tested against: from across the hills the
        // whole site's lights shone through them. So each lamp further than 350 m has its line
        // of sight marched over the ground (the world's formula) - three lamps a frame in turn,
        // the answer kept and eased, so a lamp comes out from behind a ridge without a pop.
        static std::vector<float> seen;
        if (seen.size() != pad_lights_.size()) seen.assign(pad_lights_.size(), 1.0f);
        for (size_t li = 0; li < pad_lights_.size(); ++li) {
            const PadLight& L = pad_lights_[li];
            const glm::vec3 to = L.pos - eye;
            const float d = glm::length(to);
            if (d < 1.0f || glm::dot(to, cam_fwd) < 0.0f) continue;
            if (d < 350.0f) seen[li] = 1.0f;
            else {
                static std::vector<uint8_t> clear_now;
                if (clear_now.size() != pad_lights_.size()) clear_now.assign(pad_lights_.size(), 1);
                if ((li + size_t(frame_number_)) % ((pad_lights_.size() + 2) / 3) == 0 || frame_number_ < 4) {
                    const glm::vec3 dir = to / d;
                    static const bool through = std::getenv("VIBE_TEST_PAD_LIGHTS_THROUGH") != nullptr;       // (tests: as it was)
                    bool clear = true;
                    for (float t = 40.0f; t < d - 30.0f; t += 22.0f + t * 0.025f) {
                        const glm::vec3 p = eye + dir * t;
                        if (p.y > 900.0f && dir.y >= 0.0f) break;
                        if (p.y < world_ground_height(p.x, p.z, rt_.water_level, 6) - 1.0f) { clear = false; break; }
                    }
                    clear_now[li] = clear || through ? 1 : 0;
                }
                seen[li] += ((clear_now[li] ? 1.0f : 0.0f) - seen[li]) * 0.15f;
            }
            if (seen[li] < 0.02f) continue;
            const float vis = seen[li];
            if (L.kind == 0) {
                // (a floodlight is seen bright only from where it points)
                const float facing = glm::clamp(glm::dot(-to / d, L.dir) * 1.4f + 0.35f, 0.0f, 1.0f);
                // (2026-12-01: a quarter of the glow was kept for a lamp seen from BEHIND - drawn
                //  round the lamp's centre, its dark housing hid the middle: the white rings by the
                //  pad. A floodlight seen from behind sends nothing this way. VIBE_TEST_GLOW_OLD: as it was.)
                const float k = glm::mix(0.10f, 1.0f, night) * (glow_old ? 0.25f + 0.75f * facing : facing * facing) * vis;
                if (k < 0.005f) continue;
                const glm::vec3 c(1.0f, 0.93f, 0.78f);
                const float rw = glm::mix(1.2f, 4.5f, night) * (0.5f + 0.5f * facing);      // (its glow's size near)
                const float r = std::max(rw, d * px_ang * 3.0f);
                constexpr float kFloodFar = 300.0f;     // (a point from here on: point_glow)
                point_glow(L.pos, rw, 3.0f, kFloodFar, c * (1.6f * k));
                point_glow(L.pos, rw * 0.28f, 0.84f, kFloodFar, c * (5.0f * k));
                const float ffall = glow_old || d <= kFloodFar ? 1.0f : (kFloodFar / d) * (kFloodFar / d);
                if (night > 0.05f) {
                    const float sl = r * 3.4f * night * facing;                      // the streak
                    glow.strip({ L.pos - cam_right * sl, L.pos, L.pos + cam_right * sl },
                               { r * 0.02f, min_w(L.pos, r * 0.07f, 1.2f), r * 0.02f }, { 0.0f, 0.9f * night * facing * vis * ffall, 0.0f }, c);
                    // The beam: the air it shines through - soft discs along it, wider and
                    // fainter toward the pad (a strip seen end-on twists into a line).
                    for (int q = 1; q <= 7; ++q) {
                        const float u = float(q) / 7.0f;
                        const glm::vec3 bp = L.pos + L.dir * (4.0f + 46.0f * u * u);
                        flash.billboard(bp, 1.0f + 8.0f * u, cam_right, cam_up, c * (0.11f * night * vis * (1.0f - u) * (1.0f - u)));
                    }
                }
            } else {
                float k = glm::mix(0.35f, 1.0f, night) * vis;
                if (L.kind == 2) {                      // one flash a second and a half, the tower's lamps together
                    const float ph = glm::fract(now / 1.5f);
                    k *= glm::smoothstep(0.0f, 0.06f, ph) * (1.0f - glm::smoothstep(0.30f, 0.55f, ph)) * 1.6f;
                }
                if (k < 0.01f) continue;
                if (L.kind == 3) {                      // a work lamp: a small warm glow, by night only
                    if (night > 0.05f) point_glow(L.pos, 0.16f * night, 0.5f, 60.0f, glm::vec3(1.0f, 0.93f, 0.78f) * (0.8f * k * night));
                    continue;
                }
                const glm::vec3 c(1.0f, 0.06f, 0.03f);
                const float rw = glm::mix(0.35f, 1.3f, night) * (L.kind == 2 ? 1.7f : 1.0f);
                constexpr float kRedFar = 60.0f;        // (a point from here on: point_glow)
                point_glow(L.pos, rw, 2.2f, kRedFar, c * (2.2f * k));
                point_glow(L.pos, rw * 0.3f, 0.66f, kRedFar, glm::vec3(1.0f, 0.35f, 0.25f) * (4.0f * k));
            }
        }
    }
    // Lanterns and street lamps seen from afar: a point of light each, at night. The lit head is a
    // panel a hand wide facing the ground - beyond a few dozen metres it is under a pixel and the
    // lamp was dark, so a road at night showed only the nearest few. A soft disc and a core, never
    // smaller than a couple of pixels, from 20 m (nearer the head itself is seen) out to
    // kLampGlowFar. VIBE_LAMPS_OLD=1: none (as it was).
    {
        static const bool lamps_old = std::getenv("VIBE_LAMPS_OLD") != nullptr;
        const float night = env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
        constexpr float kLampGlowFar = 1600.0f;
        if (night > 0.01f && !lamps_old) {
            static std::vector<glm::vec3> lamps;       // reused every frame
            lamps.assign(lamp_lights_.begin(), lamp_lights_.end());
            const size_t n_lantern = lamps.size();
            hw_lamps_near(eye, kLampGlowFar, lamps);
            int drawn = 0;
            for (size_t i = 0; i < lamps.size(); ++i) {
                const glm::vec3 to = lamps[i] - eye;
                const float d = glm::length(to);
                if (d < 20.0f || d > kLampGlowFar || glm::dot(to, cam_fwd) < 0.0f) continue;
                const bool street = i >= n_lantern;
                // A LAMP BEHIND A HILL IS NOT SEEN (2026-11-28, the owner: "lights through the mountains
                // at night"): these glows are drawn over the picture, and far land is not in the depth
                // they are tested against. Beyond 200 m the line of sight is marched over the ground
                // (the world's formula), as the launch site's lamps do - each lamp every 8th frame, the
                // answer kept by where the lamp is and eased, so it comes out from behind a ridge softly.
                float vis = 1.0f;
                if (d > 200.0f) {
                    static std::unordered_map<uint64_t, float> seen;
                    if (seen.size() > 8192) seen.clear();
                    const uint64_t key = (uint64_t(uint32_t(int32_t(std::floor(lamps[i].x * 2.0f)))) << 32) ^ (uint64_t(uint32_t(int32_t(std::floor(lamps[i].z * 2.0f)))) * 0x9E3779B1ull) ^ uint64_t(int32_t(std::floor(lamps[i].y)));
                    auto it = seen.find(key);
                    const bool fresh = it == seen.end();
                    if (fresh || (i + size_t(frame_number_)) % 8 == 0) {
                        const glm::vec3 dir = to / d;
                        bool clear = true;
                        for (float t = 30.0f; t < d - 25.0f; t += 18.0f + t * 0.025f) {
                            const glm::vec3 p = eye + dir * t;
                            if (p.y > 900.0f && dir.y >= 0.0f) break;
                            if (p.y < world_ground_height(p.x, p.z, rt_.water_level, 6) - 0.5f) { clear = false; break; }
                        }
                        const float target = clear ? 1.0f : 0.0f;
                        if (fresh) it = seen.emplace(key, target).first;
                        else it->second += (target - it->second) * 0.5f;
                    }
                    vis = it->second;
                    if (vis < 0.02f) continue;
                }
                const float k = vis * night * glm::smoothstep(20.0f, 60.0f, d) * (1.0f - glm::smoothstep(0.8f * kLampGlowFar, kLampGlowFar, d));
                const glm::vec3 c = street ? glm::vec3(1.0f, 0.90f, 0.72f) : glm::vec3(1.0f, 0.66f, 0.32f);
                const float rw = street ? 0.55f : 0.36f;
                const float far_m = street ? 150.0f : 80.0f;      // (a point from here on: point_glow)
                point_glow(lamps[i], rw, 2.6f, far_m, c * (1.1f * k));
                point_glow(lamps[i], rw * 0.4f, 1.04f, far_m, c * (3.6f * k));
                ++drawn;
            }
            if (static const bool lg = std::getenv("VIBE_LOG_LAMPS") != nullptr; lg && frame_number_ % 120 == 0)
                log::infof("[lamps] %d glow(s) drawn of %zu lamps within %.0f m (%zu lanterns, %zu street lamps)", drawn, lamps.size(), double(kLampGlowFar), n_lantern, lamps.size() - n_lantern);
        }
    }
    for (const auto& t : tracer_segs_) {
        float fade = 1.0f - t.age / (t.beam ? kBeamFade : kTracerFade);      // (a laser's beam: combat.cpp)

        if (fade <= 0.0f) continue;
        // (piece by piece, each as wide as its own distance asks - beam_pieces.h: one width from the far end made a
        //  long beam metres wide where it passed the camera, an almost screen-wide streak; at most ~8 px wide;
        //  a laser's beam comes up over its first 0.3 m from the muzzle)
        const glm::vec3 camp(fv.inv_view[3]);              // (the camera: behind the shoulder in third person)
        beam_pieces(t.a, t.b, camp, cam_fwd, 0.12f, [&](glm::vec3 p0, glm::vec3 p1, float s0, float s1) {
            const glm::vec3 mid = 0.5f * (p0 + p1);
            const float dnear = std::min(glm::distance(p0, camp), glm::distance(p1, camp));
            // (a bolt's tracer is kept out of the eye's first 2.4 m; a laser's beam starts at the drawn muzzle - 0.7 m ahead in
            //  first person - and only comes up over its own first 0.3 m: kept off up to 2.4 m it began in the distance)
            const float tk = t.beam ? 1.0f : glm::smoothstep(1.2f, 2.4f, glm::distance(mid, eye));
            const float start = t.beam ? glm::smoothstep(0.0f, 0.3f, 0.5f * (s0 + s1)) : 1.0f;
            const float w = std::min(min_w(mid, 0.03f * fade + 0.01f, 1.0f), std::max(dnear, 0.01f) * px_ang * 4.0f);
            if (tk * start > 0.001f) glow.segment(p0, p1, w, 0.8f * fade * fade * tk * start, t.rifle ? kBulletTint : glm::vec3(1.0f, 0.25f, 0.75f));
        });
    }
    });
    // Flags: cloth triangles (kind 3, lit two-sided in fx_ribbon.frag).
    // Normal slot carries the design index, uv = cloth uv.
    static RibbonBuilder cloth; cloth.v.clear(); cloth.eye = eye;
    jobs::wait(flags_jobs_);   // cloth sim started in tick_flags
    fn_part([&] {
    for (const auto& f : flags_) {
        for (int j = 0; j + 1 < f.ny; ++j)
            for (int i = 0; i + 1 < f.nx; ++i) {
                auto V = [&](int a, int b) {
                    return Vertex{ f.p[size_t(b) * f.nx + a], glm::vec3(float(f.design), 0.0f, 0.0f),
                                   { float(a) / float(f.nx - 1), float(b) / float(f.ny - 1) } };
                };
                Vertex q0 = V(i, j), q1 = V(i + 1, j), q2 = V(i + 1, j + 1), q3 = V(i, j + 1);
                cloth.v.insert(cloth.v.end(), { q0, q1, q2, q0, q2, q3 });
            }
    }
    // Parachute bombs: ribbed canopy (design 2) + suspension lines (design 3).
    for (const auto& b : bombs_) {
        if (!b.chute || b.open <= 0.01f) continue;
        const glm::vec3 A = bomb_chute_axis(b);
        glm::vec3 T1 = glm::normalize(glm::cross(A, std::abs(A.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1)));
        glm::vec3 T2 = glm::cross(A, T1);
        const float o = b.open;
        const float breathe = 1.0f + 0.035f * std::sin(b.t * 3.1f + b.phase);
        const float Rc = 3.4f * (0.18f + 0.82f * o * o) * breathe;        // skirt radius
        const float Hc = 2.3f * (1.6f - 0.6f * o);                          // crown height (streamer -> dome)
        const glm::vec3 base = b.pos + A * (1.2f + 6.6f * std::min(1.0f, o * 1.6f));
        // 16 gores, two segments each: the cloth bulges out between the
        // lines and is pinched in where each line pulls on the hem.
        const int NG = 32, NR = 7;
        const float vent = 0.11f;                                           // apex vent (rad)
        auto P = [&](int g, int r) {
            float ang = 6.2831853f * float(g) / float(NG);
            float fr = float(r) / float(NR);
            float ph = vent + (1.62f - vent) * fr;                           // vent .. just past the equator
            // Lobes: full radius mid-gore, pinched at the lines; stronger toward the hem.
            float lobe = (g & 1) ? 1.0f : 0.0f;
            float sc = 1.0f - (0.035f + 0.085f * fr * fr) * (1.0f - lobe) * o;
            // Gusts ripple the hem a little.
            sc *= 1.0f + 0.02f * fr * std::sin(ang * 3.0f + b.t * 4.3f + b.phase);
            return base + A * (Hc * std::cos(ph)) +
                   (T1 * std::cos(ang) + T2 * std::sin(ang)) * (Rc * std::sin(ph) * sc);
        };
        for (int g = 0; g < NG; ++g)
            for (int r = 0; r < NR; ++r) {
                auto V = [&](int gg, int rr) {
                    return Vertex{ P(gg, rr), glm::vec3(2.0f, 0.0f, 0.0f),
                                   { float(gg) / float(NG), float(rr) / float(NR) } };
                };
                Vertex q0 = V(g, r), q1 = V(g + 1, r), q2 = V(g + 1, r + 1), q3 = V(g, r + 1);
                cloth.v.insert(cloth.v.end(), { q0, q1, q2, q0, q2, q3 });
            }
        const glm::vec3 conf = b.pos + A * 1.0f;                             // confluence point above the bomb
        // Far away a line is thinner than a pixel: draw every other one so
        // the rigging does not turn into dark bars.
        const int line_step = glm::distance(b.pos, eye) > 70.0f ? 4 : 2;
        for (int g = 0; g < NG; g += line_step) {
            glm::vec3 hem = P(g, NR);
            glm::vec3 side = glm::normalize(glm::cross(hem - conf, eye - hem)) * min_w(hem, 0.009f, 0.3f);
            Vertex l0{ conf - side, glm::vec3(3.0f, 0.0f, 0.0f), {0.0f, 0.0f} };
            Vertex l1{ conf + side, glm::vec3(3.0f, 0.0f, 0.0f), {1.0f, 0.0f} };
            Vertex l2{ hem + side,  glm::vec3(3.0f, 0.0f, 0.0f), {1.0f, 1.0f} };
            Vertex l3{ hem - side,  glm::vec3(3.0f, 0.0f, 0.0f), {0.0f, 1.0f} };
            cloth.v.insert(cloth.v.end(), { l0, l1, l2, l0, l2, l3 });
        }
    }
    // Explosion flashes.
    for (const auto& e : explosions_) {
        if (e.t < 0.35f) {
            float k = 1.0f - e.t / 0.35f;
            flash.billboard(e.pos + glm::vec3(0.0f, 6.0f * e.size, 0.0f),
                            e.size * 24.0f * (0.6f + e.t * 2.0f), cam_right, cam_up,
                            glm::vec3(1.0f, 0.75f, 0.45f) * (k * k * 12.0f));
        }
    }
    });

    // Water splashes: droplets as short motion-blurred streaks (kind 4),
    // mist puffs as soft billboards (kind 5; tint = alpha, brightness, seed).
    static RibbonBuilder spray, mist; spray.v.clear(); mist.v.clear(); spray.eye = mist.eye = eye;
    // Tyre marks and tyre smoke (jeep.cpp).
    static RibbonBuilder marks; marks.v.clear();
    jeep_fx(marks.v, mist.v, flash.v, eye, cam_right, cam_up);
    // Spray and mist at the falls, the rocks, the sea's whitecaps (water_spray.cpp): droplets with the
    // splashes' (kind 4), the mist its own sheets lit through by the sun (kind 8).
    static RibbonBuilder wmist; wmist.v.clear();
    water_spray_fx(spray.v, wmist.v, eye, cam_right, cam_up);
    // The falls' curtains (water_spray.cpp; kind 14): blended sheets over each fall's face.
    static RibbonBuilder curtain; curtain.v.clear();
    water_fall_curtains(curtain.v, eye);
    // Blood (npc_world.cpp): mist and drops face the eye, stains lie on what they landed on.
    static RibbonBuilder blood; blood.v.clear();
    fn_part([&] {
    for (const Blood& d : blood_) {
        if (glm::distance(d.pos, eye) > 120.0f) continue;
        if (d.stain) {
            const glm::vec3 nrm = glm::normalize(d.vel + glm::vec3(0.0f, 1e-4f, 0.0f));
            // (drawn out along the way the drop was going, by how slanting it struck: 1 straight down
            //  .. 3.5 grazing; a pool is round. The quad is half as big again: room for the droplets
            //  thrown round it. vTint: y = 2 + the stretch, z = seed + how dry it is in the fraction)
            const glm::vec3 tang = d.in_dir - nrm * glm::dot(d.in_dir, nrm);
            const float slant = d.grow > 0.0f ? 0.0f : glm::length(tang);
            const glm::vec3 t1 = slant > 0.05f ? tang / slant
                                : glm::normalize(glm::cross(nrm, std::abs(nrm.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f)));
            const float stretch = 1.0f + 2.5f * glm::smoothstep(0.15f, 0.95f, slant);
            const float fade = glm::clamp((d.life - d.t) / 20.0f, 0.0f, 1.0f);
            const float dry = glm::clamp(d.t / 90.0f, 0.0f, 0.98f);
            blood.billboard(d.pos + nrm * 0.004f, d.size * 1.5f, t1 * stretch, glm::cross(nrm, t1), glm::vec3(0.95f * fade, 2.0f + std::min(stretch, 7.0f), std::floor(d.seed) + dry));
            // (it ran down the wall: a trail from where it struck to a bead where it stopped - kind 7, y = 10 + length / width)
            if (d.run_len > 0.01f) {
                const float w = std::max(d.size * 0.32f, 0.004f), hl = 0.5f * d.run_len + w;
                const glm::vec3 side = glm::normalize(glm::cross(nrm, d.run_dir));
                blood.billboard(d.pos + nrm * 0.0045f + d.run_dir * (hl - w), 1.0f, d.run_dir * hl, side * w,
                                glm::vec3(0.95f * fade, 10.0f + std::min(hl / w, 80.0f), std::floor(d.seed) + dry));
            }
        } else {
            const bool is_mist = d.size > 0.09f;
            const float k = d.t / d.life;
            if (is_mist) {
                blood.billboard(d.pos, d.size * (1.0f + 2.2f * k), cam_right, cam_up, glm::vec3(0.55f * (1.0f - k), 0.5f, d.seed));
            } else {
                // A DROPLET (2026-12-01): a little sphere of liquid, lit (fx_ribbon.frag kind 7, y = 1), drawn out along
                // its motion over a 1/120 s shutter, at least a pixel wide.
                const float sp = glm::length(d.vel);
                const glm::vec3 to_eye = glm::normalize(eye - d.pos);
                glm::vec3 side = sp > 0.05f ? glm::cross(d.vel / sp, to_eye) : cam_right;
                side = glm::length(side) > 1e-3f ? glm::normalize(side) : cam_right;
                const glm::vec3 along = glm::normalize(glm::cross(to_eye, side));
                const float r = min_w(d.pos, d.size, 0.75f);
                const float stretch = 1.0f + std::min(sp / 120.0f / r, 6.0f);
                blood.billboard(d.pos, r, along * stretch, side, glm::vec3(0.95f * glm::clamp((d.life - d.t) * 3.0f, 0.0f, 1.0f) * glm::clamp(d.size / r, 0.35f, 1.0f), 1.0f, d.seed));
            }
        }
    }
    for (const auto& d : water_drops_) {
        if (d.t < 0.0f) continue;
        const float sp = glm::length(d.vel);
        const glm::vec3 dir = sp > 1e-3f ? d.vel / sp : glm::vec3(0.0f, -1.0f, 0.0f);
        const float len = std::max(d.size * 2.2f, sp * 0.016f);        // ~1/60 s shutter
        const float w = min_w(d.pos, d.size, 0.75f);
        // A droplet thinner than a pixel is drawn a pixel wide but fainter.
        float a = glm::clamp(d.size / w, 0.12f, 1.0f);
        a *= glm::clamp((d.life - d.t) * 2.0f, 0.0f, 1.0f) * std::min(1.0f, d.t * 30.0f + 0.3f);
        spray.strip({ d.pos - dir * len, d.pos }, { w * 0.6f, w }, { a * 0.35f, a }, glm::vec3(1.0f));
    }
    for (const auto& s : water_splashes_) {
        const float vs = std::sqrt(s.scale), t = s.t;
        const float life = 1.2f + 0.9f * vs;
        const float fade = glm::clamp(1.0f - t / life, 0.0f, 1.0f);
        const float in_k = glm::smoothstep(0.0f, 0.05f, t);
        // Column: puffs stacked along the jet, rising fast, then sagging.
        for (int k = 0; k < 5; ++k) {
            const float fk = float(k);
            float h = vs * (0.22f + 0.30f * fk) * (1.0f - std::exp(-t * 6.0f / vs)) - 0.9f * t * t;
            h = std::max(h, 0.04f * vs);
            const float r = vs * (0.11f + 0.035f * fk) + 0.30f * vs * t;
            const float a = 0.30f * fade * fade * in_k * (1.0f - 0.12f * fk);
            mist.billboard(s.pos + glm::vec3(0.0f, h, 0.0f), r, cam_right, cam_up,
                           glm::vec3(a, 1.0f, s.seed + fk * 7.3f));
        }
        // Crown wall: a low, wide ring of spray right at the surface.
        const float rc = vs * (0.22f + 0.9f * (1.0f - std::exp(-t * 3.0f)));
        mist.billboard(s.pos + glm::vec3(0.0f, 0.10f * vs, 0.0f), rc, cam_right, cam_up * 0.45f,
                       glm::vec3(0.26f * fade * fade * in_k, 1.0f, s.seed + 50.0f));
    }

    // Lightning: a jagged channel from the cloud base to the ground with a
    // couple of dying branches, visible for the flash's quarter second.
    // Midpoint-style random walk seeded per strike (same shape every frame).
    if (env_->lightning > 0.02f && lightning_t_ >= 0.0f) {
        uint32_t ls = uint32_t(lightning_seed_ * 4.0e9f) | 1u;
        auto lr = [&ls]() { ls ^= ls << 13; ls ^= ls >> 17; ls ^= ls << 5; return float(ls & 0xFFFFFF) / 8388608.0f - 1.0f; };
        const glm::vec3 base = lightning_pos_;
        const float top = 1500.0f;
        const float inten = std::min(env_->lightning, 1.4f) * 7.0f;
        const glm::vec3 tint(0.72f, 0.82f, 1.0f);
        auto channel = [&](glm::vec3 a, glm::vec3 b, int segs, float wdt, float jit, float k) {
            std::vector<glm::vec3> p; std::vector<float> w, al;
            glm::vec3 off(0.0f);
            for (int i = 0; i <= segs; ++i) {
                const float t = float(i) / float(segs);
                if (i > 0 && i < segs) off += glm::vec3(lr(), 0.25f * lr(), lr()) * jit;
                if (i == segs) off = glm::vec3(0.0f);
                const glm::vec3 q = glm::mix(a, b, t) + off * (1.0f - t * 0.6f);
                p.push_back(q); w.push_back(min_w(q, wdt, 2.2f)); al.push_back(inten * k);
            }
            glow.strip(p, w, al, tint);
            return p;
        };
        const glm::vec3 cloud = base + glm::vec3(lr() * 220.0f, top, lr() * 220.0f);
        const auto main_p = channel(cloud, base, 26, 2.2f, 26.0f, 1.0f);
        for (int b = 0; b < 3; ++b) {
            const size_t at = size_t(4 + b * 6) % main_p.size();
            const glm::vec3 from = main_p[at];
            const glm::vec3 to = from + glm::vec3(lr() * 260.0f, -(180.0f + 160.0f * std::abs(lr())), lr() * 260.0f);
            channel(from, to, 9, 1.2f, 20.0f, 0.45f);
        }
    }

    // Rain: streaks in a box that travels with the camera. Stateless - each
    // streak's position is a hash, advanced by time along the fall velocity
    // and wrapped into the box in WORLD space, so drops keep falling where
    // they were when the camera moves. Drawn with the droplet shader.
    // Snow uses the same streaks: slow, short, wider, drifting.
    if ((env_->rain > 0.01f || env_->snowfall > 0.01f) && !(rt_.water_enabled && eye.y < rt_.water_level)) {
        const bool snowing = env_->snowfall > env_->rain;
        const glm::vec3 box(20.0f, 14.0f, 20.0f);
        // The wind leans the rain, but only so far: at storm wind speeds it
        // used to travel more sideways than down (20 degrees at most now).
        glm::vec3 drift = glm::vec3(wind_vel_.x, 0.0f, wind_vel_.z) * (snowing ? 0.10f : 0.22f);
        const float drift_max = snowing ? 1.1f : 3.3f;
        if (const float dl = glm::length(drift); dl > drift_max) drift *= drift_max / dl;
        const glm::vec3 fall = drift + glm::vec3(0.0f, snowing ? -1.5f : -9.2f, 0.0f);
        const glm::vec3 fdir = glm::normalize(fall);
        const int n = int(5200.0f * std::max(env_->rain, 0.85f * env_->snowfall));
        const float tr = static_cast<float>(std::fmod(glfwGetTime(), 600.0));
        // Every streak owns six vertices at a fixed offset and its random
        // numbers depend only on its index, so the workers fill disjoint
        // ranges of the vertex array directly (no shared state, no insert).
        // (not under a roof: the streaks that would fall inside a shelter are left out)
        std::vector<Shelter> roofs;
        shelters_near(eye, 30.0f, roofs, 8);
        const size_t rain_base = spray.v.size();
        spray.v.resize(rain_base + size_t(n) * 6);
        Vertex* const rain_out = spray.v.data() + rain_base;
        jobs::parallel_for(n, 1024, [&](int i_begin, int i_end) {
        CPU_SCOPE("+rain-job");
        for (int i = i_begin; i < i_end; ++i) {
            uint32_t hs = (uint32_t(i) + 1u) * 0x9E3779B9u;
            hs ^= hs >> 16; hs *= 0x7FEB352Du; hs ^= hs >> 15; hs |= 1u;
            auto h01 = [&hs]() { hs ^= hs << 13; hs ^= hs >> 17; hs ^= hs << 5; return float(hs & 0xFFFFFF) / 16777216.0f; };
            Vertex* const o = rain_out + size_t(i) * 6;
            const glm::vec3 b(h01(), h01(), h01());
            const float spd = 0.85f + 0.3f * h01();
            glm::vec3 w = b * box + fall * (tr * spd);
            // wrap around the eye
            glm::vec3 rel = w - eye;
            rel -= box * glm::floor(rel / box + 0.5f);
            glm::vec3 p = eye + rel;
            if (snowing) p += glm::vec3(std::sin(tr * 1.3f + b.x * 40.0f), 0.0f, std::cos(tr * 1.1f + b.z * 40.0f)) * 0.10f;   // flutter
            const float dist = glm::length(rel);
            bool roofed = false;
            for (const Shelter& s : roofs)
                if (p.x > s.lo.x && p.x < s.hi.x && p.z > s.lo.y && p.z < s.hi.y && p.y < s.top) { roofed = true; break; }
            if (dist < 0.6f || roofed) {   // too close to the lens, or under a roof: zero-area quad
                const Vertex z{eye, glm::vec3(1.0f), {0.0f, 0.0f}};
                for (int k = 0; k < 6; ++k) o[k] = z;
                continue;
            }
            // Long streaks (a ~1/12 s exposure): thin short ones are averaged
            // away by the temporal upscaler.
            const float len = snowing ? 0.03f : 0.80f * spd;
            const float wd = min_w(p, snowing ? 0.013f : 0.007f, 1.05f);
            // sub-pixel streaks are drawn a pixel wide, proportionally fainter; fade at the box edge
            float a = glm::clamp(0.007f / wd, 0.30f, 1.0f) * (snowing ? 1.0f : 0.60f);
            a *= 1.0f - glm::smoothstep(7.5f, 10.0f, dist);
            const glm::vec3 side = glm::normalize(glm::cross(fdir, eye - p)) * wd;
            const glm::vec3 p0 = p - fdir * len;
            const glm::vec3 one(1.0f);
            Vertex q0{p0 - side, one, {0.0f, -1.0f}}, q1{p0 + side, one, {0.0f, 1.0f}};
            Vertex q2{p + side, one, {a, 1.0f}},      q3{p - side, one, {a, -1.0f}};
            o[0] = q0; o[1] = q1; o[2] = q2; o[3] = q0; o[4] = q2; o[5] = q3;
        }
        });
    }

    // The rocket: exhaust, entry glow, smoke trail, the clouds round the pad (rocket.cpp).
    {
        static std::vector<RocketFxStrip> rstrips;
        static std::vector<RocketFxFlash> rflashes;
        rstrips.clear(); rflashes.clear();
        rocket_build_fx(eye, px_ang, rstrips, rflashes);
        for (const auto& st : rstrips) (st.kind == 0 ? smoke : glow).strip(st.p, st.w, st.a, st.tint);
        for (const auto& fl : rflashes) flash.billboard(fl.pos, fl.r, cam_right, cam_up, fl.tint);
    }
    });

    // ---- Volumes (fireball / smoke / dust), sorted far to near ----
    struct Vol { glm::vec3 c; float r, squash, age, kind, seed, dens, heat, fade, scroll, dist; };
    static std::vector<Vol> vols;
    vols.clear();
    fn_part([&] {
    for (const auto& e : explosions_) {
        const float s = e.size, t = e.t;
        if (t < 3.4f) {   // fireball
            Vol v{};
            v.r = s * (2.5f + 11.5f * (1.0f - std::exp(-t * 4.2f)));
            v.c = e.pos + glm::vec3(0.0f, e.ground ? v.r * 0.55f + t * 5.0f * s : t * 2.0f, 0.0f);
            v.squash = 0.92f; v.age = t; v.kind = 0.0f; v.seed = e.seed;
            v.dens = 1.7f;
            v.heat = std::exp(-t * 1.1f) * std::min(1.0f, t / 0.04f + 0.3f);
            v.fade = 1.0f - glm::smoothstep(2.3f, 3.4f, t);
            v.scroll = t * 1.6f;
            vols.push_back(v);
        }
        // Smoke: a cluster of billowing puffs instead of one giant column.
        // Each puff is shot out of the fireball with its own velocity,
        // slowed by drag, lifted by buoyancy that decays as it cools,
        // carried by the wind, grows ~sqrt(age) and thins / frays out.
        // Positions are closed-form in age (no per-frame state).
        if (t > 0.15f && t < 7.5f) {
            const int kPuffs = e.ground ? 7 : 5;
            for (int k = 0; k < kPuffs; ++k) {
                float hk  = std::fmod(e.seed * 7.31f + float(k) * 3.77f, 6.2831853f);
                float hk2 = std::fmod(e.seed * 3.17f + float(k) * 1.93f, 1.0f);
                float start = 0.15f + 0.12f * float(k);              // staggered release
                float tt = t - start;
                if (tt <= 0.0f) continue;
                // Initial outward + upward velocity (m/s), drag 1/s.
                float out_v = (k == 0 ? 1.5f : 5.0f + 4.0f * hk2) * s;
                float up_v  = (k == 0 ? 9.0f : 4.0f + 5.0f * hk2) * s;
                float drag  = 1.2f;
                float e1 = (1.0f - std::exp(-drag * tt)) / drag;     // integrated decay
                glm::vec3 dir(std::cos(hk), 0.0f, std::sin(hk));
                glm::vec3 p = e.pos + dir * (out_v * e1);
                // Buoyant rise: initial up velocity + slow, decaying lift.
                p.y += up_v * e1 + 1.2f * s * std::min(tt, 8.0f) * (1.0f - std::exp(-tt * 0.4f));
                if (e.ground) p.y += 3.0f * s;
                // Wind drift ramps in as the puff loses its own momentum.
                p += e.drift * glm::smoothstep(0.0f, 1.2f, tt);
                Vol v{};
                v.r = s * (1.6f + 1.1f * std::sqrt(tt)) * (k == 0 ? 1.1f : 0.8f + 0.3f * hk2);
                v.r = std::min(v.r, 4.6f * s);
                v.c = p;
                v.squash = 0.85f + 0.2f * hk2;
                v.age = tt; v.kind = 1.0f; v.seed = e.seed + 31.0f + float(k) * 17.0f;
                v.dens = 1.0f * (1.0f - glm::smoothstep(1.0f, 6.0f, tt) * 0.75f);
                v.heat = 0.55f * std::exp(-tt * 1.6f);               // embers glow early on
                v.fade = glm::smoothstep(0.0f, 0.5f, tt) * (1.0f - glm::smoothstep(2.4f, 6.6f - start, tt));
                v.scroll = tt * 0.45f;                                // shader: slow boiling time
                vols.push_back(v);
            }
        }
        if (e.ground && !e.water && t < 6.0f) {    // ground dust ring
            Vol v{};
            v.r = s * (4.0f + 22.0f * (1.0f - std::exp(-t * 2.0f)));
            v.c = e.pos + glm::vec3(0.0f, 0.6f * s, 0.0f);           // hugs the ground
            v.squash = 0.12f; v.age = t; v.kind = 2.0f; v.seed = e.seed + 77.0f;
            v.dens = 0.6f; v.heat = 0.0f;
            v.fade = std::min(1.0f, t / 0.15f) * (1.0f - glm::smoothstep(2.0f, 6.0f, t));
            v.scroll = t * 0.6f;
            vols.push_back(v);
        }
    }
    });
    for (const PSteam& s : psteam) {       // (the cooling towers' steam: kind 3)
        Vol v{};
        v.c = s.c; v.r = s.r; v.squash = s.squash; v.age = s.age; v.kind = 3.0f; v.seed = s.seed; v.dens = s.dens; v.heat = 0.0f; v.fade = s.fade; v.scroll = s.scroll;
        vols.push_back(v);
    }
    for (auto& v : vols) v.dist = glm::distance(v.c, eye);
    std::sort(vols.begin(), vols.end(), [](const Vol& a, const Vol& b) { return a.dist > b.dist; });

    // The glass in view (window panes; the pieces of broken ones; the lenses of the weapons in view).
    std::vector<const CastleMeshGpu*> panes;
    static std::vector<Vertex> shard_v;
    shard_v.clear();
    if (fx_->glass_pipeline && scene_copy_image_) {
        const Frustum gfr = extract_frustum(fv.vp);
        for (const CastleMeshGpu* gp : mesh_parts_now())
            if (gp->tex_albedo == -3 && aabb_visible(gfr, gp->bmin, gp->bmax)) panes.push_back(gp);
        glass_shard_verts(shard_v);
    }
    // (the lenses go after the upscaler when one writes an output of its own: glass.cpp glass_draw_lenses_hr)
    const bool lenses = fx_->glass_pipeline && scene_copy_image_ && glass_lenses_pending() && !glass_lens_hr_target();
    const bool any_glass = !panes.empty() || !shard_v.empty() || lenses;

    const size_t n_smoke = smoke.v.size(), n_glow = glow.v.size(), n_flash = flash.v.size();
    if (vols.empty() && decals_.empty() && !any_glass && !water_solver_drawing() && !gpu_particles_drawing() && !blood_fluid_drawing() &&
        n_smoke + n_glow + n_flash + pwire.v.size() + cloth.v.size() + spray.v.size() + mist.v.size() + blood.v.size() + wmist.v.size() + curtain.v.size() == 0) return;

    // Upload ribbon vertices.
    const uint32_t slot = static_cast<uint32_t>(frame_number_ & 1);
    Vertex* dst = static_cast<Vertex*>(fx_->vmapped[slot]);
    size_t total = 0;
    auto put = [&](const std::vector<Vertex>& src) -> std::pair<uint32_t, uint32_t> {
        size_t n = std::min(src.size(), size_t(kFxMaxVerts) - total);
        if (n) std::memcpy(dst + total, src.data(), n * sizeof(Vertex));
        auto r = std::make_pair(static_cast<uint32_t>(total), static_cast<uint32_t>(n));
        total += n;
        return r;
    };
    auto r_smoke = put(smoke.v);
    auto r_glow  = put(glow.v);
    auto r_flash = put(flash.v);
    auto r_flame = put(flame.v);
    auto r_jflame = put(jflame.v);
    auto r_lbeam = put(lbeam.v);
    auto r_pwire = put(pwire.v);
    auto r_cloth = put(cloth.v);
    auto r_mist  = put(mist.v);
    auto r_spray = put(spray.v);
    auto r_marks = put(marks.v);
    auto r_blood = put(blood.v);
    auto r_shard = put(shard_v);
    auto r_wmist = put(wmist.v);
    auto r_curtain = put(curtain.v);
    vmaFlushAllocation(allocator_, fx_->valloc[slot], 0, total * sizeof(Vertex));

    // ---- Pass ----
    // For the glass a copy of the frame as it is now (what is seen through).
    if (any_glass) {
        vkinit::transition_image(cmd, scene_color_image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkinit::transition_image(cmd, scene_copy_image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy rg{};
        rg.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        rg.dstSubresource = rg.srcSubresource;
        rg.extent = { render_extent_.width, render_extent_.height, 1 };
        vkCmdCopyImage(cmd, scene_color_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scene_copy_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
        vkinit::transition_image(cmd, scene_copy_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image(cmd, scene_color_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    } else
    vkinit::transition_image(cmd, scene_color_image_,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkinit::transition_image_aspect(cmd, depth_image_,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                    VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                                    VK_IMAGE_ASPECT_DEPTH_BIT);
    VkRenderingAttachmentInfo ca{};
    ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    ca.imageView = scene_color_view_;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo da{};
    da.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    da.imageView = depth_view_;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    da.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea = { {0, 0}, render_extent_ };
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    ri.pDepthAttachment = &da;
    vkCmdBeginRendering(cmd, &ri);
    VkViewport vpt{ 0.0f, 0.0f, float(render_extent_.width), float(render_extent_.height), 0.0f, 1.0f };
    VkRect2D sc{ {0, 0}, render_extent_ };
    vkCmdSetViewport(cmd, 0, 1, &vpt);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &scene_desc_set_, 0, nullptr);

    // Burn decals first: they are part of the surface, so smoke, fire and
    // ribbons composite over them.
    draw_decals(cmd, fv.vp, fv.inv_vp);
    blood_fluid_draw(cmd);          // (blood as a fluid on the floor: part of the surface too - blood_fluid_gpu.cpp)

    // The glass, before smoke and light: those lie over it. Farthest part first.
    if (any_glass) {
        const glm::vec3 ge = fv.eye_pos;
        // The eye indoors (under a shelter's roof): the panes mirror the room (glass.frag).
        // VIBE_GLASS_INDOOR=0/1 forces it.
        if (glass_) {
            static const char* force = std::getenv("VIBE_GLASS_INDOOR");
            float in = 0.0f;
            if (force) in = force[0] == '1' ? 1.0f : 0.0f;
            else {
                std::vector<Shelter> roofs;
                shelters_near(ge, 2.0f, roofs, 4);
                for (const Shelter& s : roofs)
                    if (ge.x > s.lo.x && ge.x < s.hi.x && ge.z > s.lo.y && ge.z < s.hi.y && ge.y < s.top) { in = 1.0f; break; }
            }
            glass_->indoor = in;
        }
        std::sort(panes.begin(), panes.end(), [&](const CastleMeshGpu* a, const CastleMeshGpu* b) {
            const glm::vec3 ca = 0.5f * (a->bmin + a->bmax) - ge, cb = 0.5f * (b->bmin + b->bmax) - ge;
            return glm::dot(ca, ca) > glm::dot(cb, cb);
        });
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_->glass_pipeline);
        VkDeviceSize goff = 0;
        for (const CastleMeshGpu* gp : panes) {
            // (a part whose panes have been found is drawn pane by pane: a broken one its own way)
            if (glass_draws(gp)) { glass_draw_part(cmd, gp, fv.vp); continue; }
            PushConstants pc{};
            const auto dm = game::glass::draw_matrices(fv.vp, gp->xf);      // (prev_mvp: world -> clip - glass_panes.h)
            pc.mvp = dm.mvp;
            pc.model = dm.model;
            pc.prev_mvp = dm.to_clip;
            pc.color = glm::vec4(gp->tint, 1.0f);
            // (a car's glass seen from in or right by the car - 1 m round its glass's box: nearly
            //  clear, no room mirrored - glass.frag "IN A CAR"; 2026-11-27. A car's roof is no shelter.)
            const bool car = !jeep_draw_.empty() && gp >= jeep_draw_.data() && gp < jeep_draw_.data() + jeep_draw_.size();
            bool in_car = car && glm::all(glm::greaterThan(ge, gp->bmin - glm::vec3(1.0f))) && glm::all(glm::lessThan(ge, gp->bmax + glm::vec3(1.0f)));
            // (2026-12-11, intro3: the shuttle bus's windows from INSIDE it - a rider, the story's bus - are a vehicle's glass
            //  too: nearly clear. Its privacy tint, a sixth of the light, made the sea outside a dim grey; from outside the
            //  tint stays. The eye inside: within its model's box, which is its frame's 9 x 2.5 x 3 m.)
            if (!car)
                for (const auto& inst : bus_inst_) {
                    if (inst.empty() || gp < inst.data() || gp >= inst.data() + inst.size()) continue;
                    const glm::vec3 lp = glm::vec3(glm::inverse(gp->xf) * glm::vec4(ge, 1.0f));
                    in_car = std::abs(lp.x) < 1.3f && std::abs(lp.z) < 4.5f && lp.y > 0.3f && lp.y < 3.1f;
                    break;
                }
            pc.grass_params = glm::vec4(glass_ && !car ? glass_->indoor : 0.0f, in_car ? 1.0f : 0.0f, 0.0f, glass_shade(gp->tint));     // (glass.frag: the eye indoors / in this car / tinted)
            // (a car's cracked pane: where it was struck and the web's size, its kind and seed - glass.frag car_crack; car_crashfx.cpp)
            if (glm::vec4 cat; car && car_glass_crack(gp, cat, pc.grass_params.z)) pc.tex_params = cat;
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
            vkCmdBindVertexBuffers(cmd, 0, 1, &gp->mesh.vertex_buffer, &goff);
            vkCmdBindIndexBuffer(cmd, gp->mesh.index_buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, gp->mesh.index_count, 1, 0, 0, 0);
        }
        // The pieces of broken panes, in the air and on the floor.
        if (r_shard.second > 0) {
            PushConstants pc{};
            pc.mvp = fv.vp;
            pc.model = glm::mat4(1.0f);
            pc.prev_mvp = fv.vp;
            pc.color = glm::vec4(0.055f, 0.085f, 0.095f, 1.0f);
            pc.emissive = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);             // (glass.frag: a shard)
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
            vkCmdBindVertexBuffers(cmd, 0, 1, &fx_->vbuf[slot], &goff);
            vkCmdDraw(cmd, r_shard.second, 1, r_shard.first, 0);
        }
        // The lenses of the sights of the weapons in view: last, they are nearest the eye.
        if (!glass_lens_hr_target()) glass_draw_lenses(cmd);
    }

    // Opaque cloth FIRST: drawn after the volumes it overwrote smoke that
    // is in front of a flag (no depth write in this pass).
    if (total > 0 && r_cloth.second > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_->ribbon_pipeline);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &fx_->vbuf[slot], &off);
        PushConstants pc{};
        pc.mvp = fv.vp;
        pc.model = glm::mat4(1.0f);
        pc.color = glm::vec4(3.0f, 1.0f, now, 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0,
                           sizeof(PushConstants), &pc);
        vkCmdDraw(cmd, r_cloth.second, 1, r_cloth.first, 0);
    }
    // Volumes.
    if (!vols.empty()) {
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &off);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        VkPipeline bound = VK_NULL_HANDLE;
        for (const auto& v : vols) {
            glm::vec3 half(v.r, v.r * v.squash, v.r);
            glm::vec3 rel = glm::abs(eye - v.c);
            bool inside = rel.x < half.x + 0.3f && rel.y < half.y + 0.3f && rel.z < half.z + 0.3f;
            VkPipeline want = inside ? fx_->volume_inside_pipeline : fx_->volume_pipeline;
            if (want != bound) { vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want); bound = want; }
            glm::mat4 model = glm::translate(glm::mat4(1.0f), v.c) *
                              glm::scale(glm::mat4(1.0f), half * 2.0f);
            PushConstants pc{};
            pc.mvp = fv.vp * model;
            pc.model = model;
            pc.prev_mvp = fv.inv_vp;
            pc.color = glm::vec4(v.c, v.r);
            pc.emissive = glm::vec4(v.age, v.kind, v.seed, v.dens);
            pc.tex_params = glm::vec4(v.squash, v.heat, v.fade, v.scroll);
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0,
                               sizeof(PushConstants), &pc);
            vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
        }
    }
    // Ribbons.
    if (total > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_->ribbon_pipeline);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &fx_->vbuf[slot], &off);
        auto draw = [&](std::pair<uint32_t, uint32_t> r, float kind, float inten) {
            if (r.second == 0) return;
            PushConstants pc{};
            pc.mvp = fv.vp;
            pc.model = glm::mat4(1.0f);
            pc.color = glm::vec4(kind, inten, now, 0.0f);
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0,
                               sizeof(PushConstants), &pc);
            vkCmdDraw(cmd, r.second, 1, r.first, 0);
        };
        // Water reflections of the glowing effects (lasers, tracers, engine
        // glow, muzzle and explosion flashes): the same ribbons mirrored in
        // the water plane, drawn without depth test and kept by the shader
        // only on pixels whose surface is the water (pc.color.w = 1).
        if (rt_.water_enabled && fx_->ribbon_refl_pipeline && eye.y > rt_.water_level + 0.05f) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_->ribbon_refl_pipeline);
            glm::mat4 mirror(1.0f);
            mirror[1][1] = -1.0f; mirror[3][1] = 2.0f * rt_.water_level;
            auto draw_refl = [&](std::pair<uint32_t, uint32_t> r, float kind) {
                if (r.second == 0) return;
                PushConstants pc{};
                pc.mvp = fv.vp * mirror;
                pc.model = mirror;
                pc.prev_mvp = fv.inv_vp;
                pc.color = glm::vec4(kind, 1.0f, now, 1.0f);
                vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0,
                                   sizeof(PushConstants), &pc);
                vkCmdDraw(cmd, r.second, 1, r.first, 0);
            };
            draw_refl(r_glow, 1.0f);
            draw_refl(r_flash, 2.0f);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_->ribbon_pipeline);
        }
        draw(r_pwire, 16.0f, 1.0f);       // (the power lines' wires: under the smoke and the glows)
        draw(r_marks, 6.0f, 1.0f);
        draw(r_smoke, 0.0f, 1.0f);
        draw(r_mist,  5.0f, 1.0f);
        draw(r_curtain, 14.0f, 1.0f);
        draw(r_blood, 7.0f, 1.0f);
        draw(r_spray, 4.0f, 1.0f);
        draw(r_wmist, 8.0f, 1.0f);
        draw(r_glow,  1.0f, 1.0f);
        draw(r_flash, 2.0f, 1.0f);
        draw(r_flame, 9.0f, 1.0f);
        draw(r_jflame, 13.0f, 1.0f);
        draw(r_lbeam, 15.0f, 1.0f);
    }
    // GPU particles (gpu_particles_gpu.cpp): smoke, dust, sparks, debris, exhaust, flames - sorted far
    // to near among themselves, over the ribbons and the volumes.
    gpu_particles_draw(cmd);
    // The shallow-water solver's foam particles (water_solver.cpp; its own pipeline and set - last,
    // so the scene set bound above stays for everything before).
    water_solver_draw(cmd);
    vkCmdEndRendering(cmd);
    vkinit::transition_image_aspect(cmd, depth_image_,
                                    VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                    VK_IMAGE_ASPECT_DEPTH_BIT);
    vkinit::transition_image(cmd, scene_color_image_,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

// ---------------------------------------------------------------------
// Weapon 2: airstrike tablet. Mark a ground point; a friendly aircraft
// flies a bomb run on it (the jets' own ballistic release solution) and
// drops one heavy free-fall bomb.
// ---------------------------------------------------------------------
bool VulkanEngine::airstrike_ground_point(glm::vec3 origin, glm::vec3 dir, glm::vec3& out) const {
    // Heightfield march along the view ray (terrain or water surface).
    float t = 1.5f, t_prev = 0.0f;
    for (int i = 0; i < 400 && t < 1200.0f; ++i) {
        const glm::vec3 p = origin + dir * t;
        const float g = std::max(sample_terrain_height(p.x, p.z), rt_.water_level);
        const float h = p.y - g;
        if (h <= 0.0f) {
            float a = t_prev, b = t;
            for (int k = 0; k < 10; ++k) {
                const float m = 0.5f * (a + b);
                const glm::vec3 q = origin + dir * m;
                if (q.y - std::max(sample_terrain_height(q.x, q.z), rt_.water_level) > 0.0f) a = m; else b = m;
            }
            out = origin + dir * b;
            out.y = std::max(sample_terrain_height(out.x, out.z), rt_.water_level);
            return true;
        }
        t_prev = t;
        t += std::max(0.6f, h * 0.5f);
    }
    return false;
}

void VulkanEngine::call_airstrike(glm::vec3 target) {
    auto ground_h = [&](float x, float z) { return std::max(sample_terrain_height(x, z), rt_.water_level); };
    // Approach over the player's shoulder: from behind the player toward
    // the mark, so the run (and the bomb's arc) is seen from the side /
    // behind.
    const glm::vec3 eye = player_.eye_position();
    glm::vec3 los(target.x - eye.x, 0.0f, target.z - eye.z);
    if (glm::length(los) < 5.0f) { los = player_.forward(); los.y = 0.0f; }
    los = glm::normalize(los + glm::vec3(1e-4f, 0.0f, 0.0f));
    // ACROSS the player's line of sight (alternating sides, angled 25 deg
    // away from the player): the bomb's arc is seen side-on and never
    // passes over the player on its way down.
    static bool flip = false; flip = !flip;
    const glm::vec3 side = glm::vec3(-los.z, 0.0f, los.x) * (flip ? 1.0f : -1.0f);
    glm::vec3 dir = glm::normalize(side * 0.906f + los * 0.423f);
    spawn_airstrike(target, dir, false);
    // Multiplayer: the others see the same aircraft fly the same run.
    if (net_) {
        net::Event e{};
        e.kind = net::Event::Airstrike; e.from = net_->id();
        e.a[0] = target.x; e.a[1] = target.y; e.a[2] = target.z;
        e.b[0] = dir.x; e.b[1] = dir.y; e.b[2] = dir.z;
        net_->send_event(e);
    }
}

void VulkanEngine::spawn_airstrike(glm::vec3 target, glm::vec3 dir, bool remote) {
    auto ground_h = [&](float x, float z) { return std::max(sample_terrain_height(x, z), rt_.water_level); };
    if (!remote) {
        airstrike_.target = target;
        airstrike_.phase = 1;
        airstrike_.t = 0.0f;
    }
    if (spacejet_->meshes.empty()) {
        // No aircraft asset: release the bomb from where the run would have.
        Bomb b{};
        const float h = 110.0f, v = 125.0f;
        const float t_fall = std::sqrt(2.0f * h / kFxG);
        b.pos = target + glm::vec3(0.0f, h, 0.0f) - dir * (v * t_fall * 0.96f);
        b.vel = dir * v;
        b.prev_pos = b.pos;
        b.strike = true; b.strike_remote = remote; b.size = 1.6f;
        bombs_.push_back(b);
        if (!remote) airstrike_.phase = 2;
        return;
    }
    SpacejetFlight f{};
    f.strike = true;
    f.strike_remote = remote;
    f.mode = JetMode::BombRun;
    f.bomb_dropped = false;
    f.target = target;
    f.cruise_alt = 100.0f;
    f.pos = target - dir * 1100.0f;
    f.pos.y = std::max(target.y + 105.0f, ground_h(f.pos.x, f.pos.z) + 70.0f);
    f.fwd = dir;
    f.up = glm::vec3(0.0f, 1.0f, 0.0f);
    f.speed = 125.0f;
    f.scale = 1.15f;
    f.sortie_max = 0;                       // one run, then egress
    f.id = ++spacejet_->next_id;
    f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
    if (!remote) airstrike_.jet_id = f.id;
    spacejet_->flights.push_back(f);
    log::infof("[airstrike] target (%.0f, %.0f, %.0f) marked%s - aircraft inbound", target.x, target.y, target.z, remote ? " by another player" : "");
}

void VulkanEngine::tick_airstrike(float dt, bool fire_pressed) {
    // Test hook: VIBE_TEST_STRIKE=<metres>[,<frame>] equips the tablet and
    // marks the ground that far ahead of the camera at that frame (200).
    {
        static float dist = -1.0f; static int at = 200; static bool init = false;
        if (!init) { init = true; if (const char* e = std::getenv("VIBE_TEST_STRIKE")) std::sscanf(e, "%f,%d", &dist, &at); }
        if (dist > 0.0f && int(frame_number_) == at) {
            weapon_ = 1;
            glm::vec3 fw = player_.forward(); fw.y = 0.0f; fw = glm::normalize(fw + glm::vec3(1e-4f, 0.0f, 0.0f));
            glm::vec3 t = player_.eye_position() + fw * dist;
            t.y = std::max(sample_terrain_height(t.x, t.z), rt_.water_level);
            call_airstrike(t);
        }
    }
    airstrike_.t += dt;
    airstrike_.aim_valid = false;
    if (tablet_in_hand() && state_ == State::Playing)
        airstrike_.aim_valid = airstrike_ground_point(player_.eye_position(), player_.forward(), airstrike_.aim);
    switch (airstrike_.phase) {
    case 0:
        if (fire_pressed && airstrike_.aim_valid) call_airstrike(airstrike_.aim);
        break;
    case 1: {
        // Aircraft lost (shot down / timed out) before the release: ready again.
        bool alive = false;
        for (const auto& f : spacejet_->flights)
            if (f.id == airstrike_.jet_id && !f.dead && !f.destroying && f.mode == JetMode::BombRun) alive = true;
        if (!alive || airstrike_.t > 45.0f) { airstrike_.phase = 0; airstrike_.t = 0.0f; }
        break;
    }
    case 2:
        if (airstrike_.t > 20.0f) { airstrike_.phase = 0; airstrike_.t = 0.0f; }   // bomb lost
        break;
    default:
        if (airstrike_.t > 2.5f) { airstrike_.phase = 0; airstrike_.t = 0.0f; }    // short cooldown
        break;
    }
}

} // namespace vibe
