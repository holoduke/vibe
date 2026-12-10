// Combat: projectile spawn / update / impact, hit-spark particle physics +
// trail draw, hitscan ray test, and the "player walking pushes boxes"
// horizontal-impulse loop. All depend on `physics_` (Jolt) being live.

#include "engine/vk_engine/internal.h"
#include "npc/npc.h"
#include "engine/net/net.h"
#include "engine/vk_engine/beam_pieces.h"
#include "engine/vk_engine/state/voxel.h"
#include "engine/vk_engine/state/fx.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/sun_shadow.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/vk_engine/state/aim_spread.h"
#include "engine/vk_engine/state/tps.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/gun_synth.h"
#include "engine/highway.h"     // highway::deck (bolts against the ground beyond the physics)
#include "engine/gpu_particles.h"
#include "engine/impact_sparks.h"   // a strike's sparks by what was struck (2026-12-04)
#include "engine/log.h"
#include "engine/voxel/voxel_world.h"   // VoxelWorld::raycast for bullet carving

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>

namespace vibe {

bool wanted_npc_firing();      // (wanted_world.cpp: an armed NPC's shot is being made)

void VulkanEngine::apply_player_pushes(glm::vec3 pre_velocity) {
    if (!physics_) return;
    // We push horizontally only; vertical pushes from walking would lift boxes
    // when the player walks "up against" them, which feels wrong.
    glm::vec3 horiz_vel(pre_velocity.x, 0.0f, pre_velocity.z);
    if (glm::dot(horiz_vel, horiz_vel) < 0.04f) return;  // below 0.2 m/s — skip

    // Player-AABB in world space, slightly inflated so we still register a
    // push when slide_move has parked the player a few cm short of the box.
    constexpr float kSkin = 0.06f;
    glm::vec3 phe = game::Player::kHalfExtents + glm::vec3(kSkin);
    glm::vec3 p_min = player_.position - phe;
    glm::vec3 p_max = player_.position + phe;

    // Effective player "mass" for the impulse equation. Real mass would be
    // ~70 kg; we use a higher figure so pushes feel meaty (a 1 m³ crate at
    // 1000 kg gets a noticeable shove rather than a polite nudge).
    constexpr float kPlayerMass = 320.0f;

    // Use the cached per-body AABB built by rebuild_tick_aabbs this tick —
    // saves a Jolt body-mutex acquire + 8-corner mat-vec per dyn prop.
    // Falls back to a fresh query if the cache slot is for a different body
    // or isn't populated yet.
    const bool have_cache = dyn_tick_aabb_cache_.size() == dyn_props_.size();
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        const auto& dp = dyn_props_[i];
        glm::vec3 b_min, b_max;
        if (have_cache && dyn_tick_aabb_cache_[i].body_id == dp.body_id) {
            b_min = dyn_tick_aabb_cache_[i].aabb.min;
            b_max = dyn_tick_aabb_cache_[i].aabb.max;
        } else {
            // Handle-based query skips the unordered_map.find that the
            // id-based path does. jolt_handle is already cached on the
            // DynamicProp at spawn — no reason to look it up again.
            glm::mat4 m;
            if (dp.jolt_handle == 0 ||
                !physics_->get_body_world_matrix_h(dp.jolt_handle, m))
                continue;
            world_aabb_of_box(m, dp.full_size * 0.5f, b_min, b_max);
        }

        bool overlap = p_max.x > b_min.x && p_min.x < b_max.x &&
                       p_max.y > b_min.y && p_min.y < b_max.y &&
                       p_max.z > b_min.z && p_min.z < b_max.z;
        if (!overlap) continue;

        // Direction from player toward the box center, projected to the
        // horizontal plane (no boost-jumping by walking into stuff).
        glm::vec3 box_center = (b_min + b_max) * 0.5f;
        glm::vec3 dir(box_center.x - player_.position.x,
                      0.0f,
                      box_center.z - player_.position.z);
        float d_len = glm::length(dir);
        if (d_len < 1e-3f) continue;
        dir /= d_len;

        // Speed at which the player WAS heading into the box.
        float into_box = glm::dot(horiz_vel, dir);
        if (into_box <= 0.1f) continue;

        // Impulse = effective_player_mass * speed_into_box. Jolt then divides
        // by the body's mass internally, so heavier crates accelerate less
        // for the same impulse — bigger boxes are stiffer.
        glm::vec3 impulse = dir * (into_box * kPlayerMass);
        physics_->apply_impulse_h(dp.jolt_handle, impulse);
    }
}

// Weapon spread (game/aim_spread.h): the cone's angle this frame from what the player is doing,
// the cooling of the burst, and the eased angle the crosshair draws (ui_hud.cpp).
// VIBE_LOG_SPREAD=1: writes the angle at every shot, and once, at the start, what the model
// gives for a few set bursts of the rifle.
void VulkanEngine::spread_tick(float dt) {
    static const bool kLog = std::getenv("VIBE_LOG_SPREAD") != nullptr;
    if (kLog && !spread_->logged_demo) {
        spread_->logged_demo = true;
        const game::SpreadDef& d = game::kRifleSpread;
        const float step = 1.0f / 240.0f, gap = 1.0f / kRifleRps;
        auto run = [&](const char* name, float aim, int shots, float pause, int shots2) {
            game::AimSpread m; game::SpreadInput in; in.aim = aim;
            char line[512]; int n = std::snprintf(line, sizeof(line), "[spread] rifle, %s:", name);
            auto burst = [&](int count) {
                for (int i = 0; i < count; ++i) {
                    n += std::snprintf(line + n, sizeof(line) - size_t(n), " %.2f", double(m.angle_deg(d, in)));
                    m.on_shot(d);
                    for (float t = 0.0f; t < gap; t += step) m.tick(d, step, 0.0f);
                }
            };
            burst(shots);
            for (float t = 0.0f; t < pause; t += step) m.tick(d, step, 0.0f);
            n += std::snprintf(line + n, sizeof(line) - size_t(n), " | %.2f s rest |", double(pause));
            burst(shots2);
            log::infof("%s  (degrees at each shot)", line);
        };
        run("from the hip, 14 held, rest, 3", 0.0f, 14, 0.30f, 3);
        run("aimed, 14 held, rest, 3", 1.0f, 14, 0.30f, 3);
        run("aimed, bursts of 3", 1.0f, 3, 0.25f, 3);
    }
    const game::SpreadDef& d = weapon_ == 2 ? game::kRifleSpread : game::kLaserSpread;
    game::SpreadInput in;
    in.aim = glm::smoothstep(0.0f, 1.0f, aim_zoom_);                 // (the same easing as the zoom of the view)
    in.move = glm::length(glm::vec2(player_.velocity.x, player_.velocity.z)) / game::kPlayerMove.max_walk_speed;
    in.airborne = !player_.on_ground && !fly_mode_ && !player_swimming_ && jeep_ride_ < 0;
    in.crouch = player_.crouch_factor;
    spread_->now_deg = spread_->model.angle_deg(d, in);
    // No gun in the hand (the tablet, the lamp, the editor): the crosshair is closed.
    const bool gun = state_ == State::Playing && gun_in_hand() && !terrain_edit_mode_ && game_.weapons_enabled;
    spread_->model.tick(d, std::clamp(dt, 0.0f, 0.1f), gun ? spread_->now_deg : 0.0f);

    tick_rifle_sounds(std::clamp(dt, 0.0f, 0.1f));
    // VIEW RECOIL (game/aim_spread.h ViewRecoil): the kick of the shots fired so far, given to the
    // view; what the player turned since last frame is theirs (pulled against the climb, it is no
    // longer owed). VIBE_NO_RECOIL=1: none. VIBE_LOG_RECOIL=1: the view's climb every 4 frames
    // while it moves.
    {
        static const bool kOff = std::getenv("VIBE_NO_RECOIL") != nullptr;
        static const bool kLogR = std::getenv("VIBE_LOG_RECOIL") != nullptr;
        AimSpreadState& S = *spread_;
        if (!S.have_last) { S.last_pitch = player_.pitch; S.last_yaw = player_.yaw; S.have_last = true; }
        const float user_p = glm::degrees(player_.pitch - S.last_pitch), user_y = glm::degrees(player_.yaw - S.last_yaw);
        if (!kOff && dt > 0.0f && state_ == State::Playing) {
            const game::RecoilDef& rd = S.recoil_rifle ? game::kRifleRecoil : game::kLaserRecoil;
            float add_p = 0.0f, add_y = 0.0f;
            // (yaw: + turns right in the recoil's terms and in the view's)
            S.recoil.tick(rd, std::clamp(dt, 0.0f, 0.1f), user_p, user_y, add_p, add_y);
            constexpr float kPitchCap = kHalfPi - 0.01f;
            player_.pitch = glm::clamp(player_.pitch + glm::radians(add_p), -kPitchCap, kPitchCap);
            player_.yaw += glm::radians(add_y);
            if (kLogR && (std::abs(add_p) > 1e-3f || std::abs(add_y) > 1e-3f) && (frame_number_ % 4) == 0)
                log::infof("[recoil] owed %.2f deg up, %.2f deg right (shot %d of the burst); this frame %+.3f / %+.3f; the player turned %+.3f / %+.3f",
                           double(S.recoil.owe_pitch), double(S.recoil.owe_yaw), int(S.recoil.shots), double(add_p), double(add_y), double(user_p), double(user_y));
        }
        S.last_pitch = player_.pitch; S.last_yaw = player_.yaw;
    }
}

glm::vec3 VulkanEngine::spread_shot_dir(glm::vec3 forward, bool rifle) {
    const game::SpreadDef& d = rifle ? game::kRifleSpread : game::kLaserSpread;
    const float deg = spread_->now_deg;
    const float u = frand(spawn_rng_state_), v = frand(spawn_rng_state_);
    const glm::vec3 dir = game::AimSpread::perturb(glm::normalize(forward), deg, u, v);
    spread_->model.on_shot(d);
    // (and the view kicks: ViewRecoil, given out over the next frames by spread_tick)
    {
        const float aim = glm::smoothstep(0.0f, 1.0f, aim_zoom_);
        spread_->recoil_rifle = rifle;
        spread_->recoil.on_shot(rifle ? game::kRifleRecoil : game::kLaserRecoil, frand(spawn_rng_state_), aim, player_.crouch_factor);
    }
    static const bool kLog = std::getenv("VIBE_LOG_SPREAD") != nullptr;
    if (kLog) log::infof("[spread] shot %s: cone %.2f deg, off by %.2f deg, heat %.1f", rifle ? "rifle" : "laser", double(deg),
                         double(glm::degrees(std::acos(std::clamp(glm::dot(dir, glm::normalize(forward)), -1.0f, 1.0f)))),
                         double(spread_->model.heat));
    return dir;
}

// ---------------------------------------------------------------- the rifle's sound
// A machine gun (engine/gun_synth.h): each round is one report - the blast, the crack, the bolt's
// clack - so a held trigger at kRifleRps is heard as rounds at exactly that rate, never a loop
// that runs on after the finger lets go. The player's own is at the ear (three variants in turn
// with a little pitch scatter); somebody else's is a source of the spatialiser at the gun. Every
// round also has its tail, a source at the gun: the roll and the slaps of the surroundings,
// carried, delayed and darkened by distance like any sound in the world.
namespace {
struct MgVoice { uint32_t h; float left; };
std::vector<MgVoice> g_mg_voices;
int  g_mg_state = 0;                 // 0 not tried, 1 ready, -1 no sound
uint32_t g_mg_next = 0;
}  // namespace

void VulkanEngine::play_rifle_shot(glm::vec3 at, bool local) {
    if (!audio_) return;
    if (g_mg_state == 0) {
        g_mg_state = 1;
        struct Clip { ClipID id; const char* path; int what; };
        const Clip clips[4] = { { ClipID::MgShot1, "assets/sounds/mg_shot_v1_1.wav", 0 }, { ClipID::MgShot2, "assets/sounds/mg_shot_v1_2.wav", 1 },
                                { ClipID::MgShot3, "assets/sounds/mg_shot_v1_3.wav", 2 }, { ClipID::MgTail, "assets/sounds/mg_tail_v1.wav", 3 } };
        for (const Clip& c : clips) {
            std::error_code ec;
            bool there = std::filesystem::exists(c.path, ec);
            if (!there) {
                there = glass_synth::write_wav(c.path, c.what < 3 ? gun_synth::report(c.what) : gun_synth::tail());
                log::infof("[rifle] sound %s: %s (engine/gun_synth.h)", c.path, there ? "made now" : "could not be written");
            }
            if (there) audio_->load_clip(c.id, c.path); else g_mg_state = -1;
        }
    }
    if (g_mg_state < 0) { world_sound_->play_at(ClipID::Shot, at, 0.8f); return; }
    const ClipID shot = g_mg_next % 3u == 0u ? ClipID::MgShot1 : g_mg_next % 3u == 1u ? ClipID::MgShot2 : ClipID::MgShot3;
    ++g_mg_next;
    if (local) audio_->play_local(shot, 0.85f, 0.03f, 0.06f);
    else if (const uint32_t h = world_sound_->source_start(shot, sound_space::Shape{ 10.0f, 14000.0f, 1600.0f, 0.004f, 700.0f }, false)) {
        world_sound_->source_update(h, at, glm::vec3(0.0f), 1.6f, 1.0f + 0.03f * (frand(spawn_rng_state_) - 0.5f));
        g_mg_voices.push_back({ h, 0.5f });
    }
    // (the tail: from the gun, the shooter's own too - it is what the surroundings send back)
    if (g_mg_voices.size() < 24)
        if (const uint32_t h = world_sound_->source_start(ClipID::MgTail, sound_space::Shape{ 14.0f, 6000.0f, 2200.0f, 0.003f, 900.0f }, false)) {
            world_sound_->source_update(h, at, glm::vec3(0.0f), local ? 0.55f : 0.9f, 1.0f + 0.04f * (frand(spawn_rng_state_) - 0.5f));
            g_mg_voices.push_back({ h, 1.7f });
        }
}

// The one-shot sources are let go when their clip has played (a source is freed only by source_stop).
void VulkanEngine::tick_rifle_sounds(float dt) {
    if (!audio_) { g_mg_voices.clear(); return; }
    for (MgVoice& v : g_mg_voices) {
        v.left -= dt;
        if (v.left <= 0.0f) world_sound_->source_stop(v.h);
    }
    g_mg_voices.erase(std::remove_if(g_mg_voices.begin(), g_mg_voices.end(), [](const MgVoice& v) { return v.left <= 0.0f; }), g_mg_voices.end());
}

// The laser's reach, and the steps its way is tested in (each step: people, cars' glass, aircraft, the voxel
// tower, water, trees, the road's rails, the ground beyond the physics - nearest first within a step).
static constexpr float kLaserRange = 600.0f, kHitscanStep = 20.0f;

void VulkanEngine::fire_projectile(glm::vec3 origin, glm::vec3 direction, bool rifle) {
    if (!physics_) return;
    glm::vec3 dir = glm::normalize(direction);

    // Orientation: rotate the local +Y axis (cylinder mesh + Jolt cylinder both
    // align along Y) onto the firing direction so the bullet visually points
    // along its motion. Shared helper — same code align_local_y_to uses for
    // the per-frame render matrix.
    glm::quat orient = align_local_y_to_quat(dir);

    // Muzzle: a short distance ahead of the eye so the bullet is immediately
    // visible and doesn't spawn inside the player capsule.
    glm::vec3 spawn = origin + dir * 0.5f;
    // Pre-check ONLY for spawn-inside-wall: tightened to 0.15 m so an
    // aim at a wall 30 cm away still fires (the previous 0.45 m gate
    // ate too many legitimate shots at close range, especially when the
    // user was strafing along a wall — the eye→dir ray clipped the
    // wall a hair before the muzzle exit cleared it).
    {
        auto rh = physics_->raycast(origin, dir, 0.15f);
        if (rh.hit) return;
    }

    // A rifle bullet flies faster than a laser bolt (and is drawn shorter, below).
    float speed = std::max(10.0f, game_.bullet_speed) * (rifle ? kRifleSpeedScale : 1.0f);
    // THE LASER IS A STRAIGHT RAY (2026-12-01, the owner: "the laser goes in a parabola"). It was a body of the
    // physics like the rifle's bullet: it fell under the world's 25 m/s2 (6 m over 100 m at the default
    // speed), carried the shooter's own velocity, and its trail was bent from the barrel onto the flight line
    // over the first 12 m. Now it has no body: its way is the aim line itself (eye -> crosshair), tested at
    // the next update in steps against everything a bolt is tested against, and its beam is one straight
    // segment from the muzzle to where it stopped. The rifle keeps its ballistics. VIBE_LASER_BOLT=1: the old bolt.
    static const bool old_bolt = std::getenv("VIBE_LASER_BOLT") != nullptr;
    const bool hitscan = !rifle && !old_bolt;
    uint32_t id = 0;
    if (!hitscan) {
        id = physics_->add_dynamic_cylinder_ccd(
            spawn, kProjectileRad, kProjectileHalf, orient,
            // + the shooter's own velocity, as any projectile has: fired while
            // strafing, successive bolts then stay on one line of sight instead
            // of forming a row of parallel beams.
            dir * speed + player_.velocity, std::max(0.1f, game_.bullet_mass));
        if (id == 0) return;
    }
    // THE CROWD (npc/crowd.h): a shot is heard by the people round - the host's world decides (a replica ignores it)
    if (npc_) npc_->threat(npc::Threat{ origin, rifle ? npc::crowd::kShotDb : npc::crowd::kShotDb - 12.0f, npc::ThreatKind::Shot });
    if (!wanted_npc_firing()) security_report(2, origin, rifle ? 0.45f : 0.35f, 0.0f);      // (shots fired: the security centre - security_world.cpp; not an armed NPC's own: wanted_world.cpp)
    if (!mp_->remote_shot) wanted_shot(net_ ? net_->id() : 0u, origin, direction);      // (WANTED: this machine's player fired - a client's shots come to the host as Fire events: multiplayer.cpp)

    mp_on_local_fire(origin, direction, rifle);   // multiplayer: tell the others (no-op for a replayed remote shot)
    if (!mp_->remote_shot) {                // (a remote shot: their avatar kicks, the sound comes from there)
        ++body_shot_seq_;                  // the body's recoil; replicated, so others see it too
        body_reload_left_ = 0.0f;          // firing ends a reload at once: it never holds a shot back
        muzzle_flash_timer_ = kMuzzleFlashDuration;
        recoil_timer_       = kRecoilDuration;
    }
    if (audio_ && !mp_->remote_shot) {
        // Shot is "local" — happens at the camera, mostly bypasses 3D
        // attenuation. Light pitch jitter so rapid fire doesn't sound
        // mechanical.
        if (rifle) play_rifle_shot(origin, true);            // (a machine gun: engine/gun_synth.h)
        else       audio_->play_local(ClipID::Laser, 0.7f, 0.05f, 0.06f);
    }

    Projectile p{};
    p.body_id = id;
    p.jolt_handle = id ? physics_->handle_of(id) : 0;
    p.radius = kProjectileRad;
    // The faster the gun fires, the shorter each bolt: at a high rate long
    // bolts ran together into one continuous beam. Full length up to 6
    // shots a second, down to a quarter at 24 and above (the look only -
    // the physics body keeps its size).
    p.half_length = rifle ? kProjectileHalf * 0.22f
                          : kProjectileHalf * std::clamp(6.0f / std::max(game_.fire_rate_rps, 0.1f), 0.25f, 1.0f);
    p.ttl = kProjectileTtl;
    p.initial_speed = speed;
    p.initial_dir = dir;
    p.spawn_origin = spawn;    // actual muzzle, not eye — for accurate carve falloff
    // Laser beam look — bluish-red glowing core (magenta-violet).
    // .rgb is the surface colour you'd see if bloom were off; emissive
    // is HDR-bright (well above the 1.0 bloom threshold), so the bullet
    // reads as a thick glowing line surrounded by a bloom halo. The
    // long thin cylinder geometry (kProjectileHalf = 0.90 m → 1.8 m
    // total) doubles as motion-blur trail — moving so fast there's no
    // per-pixel jitter to blur, the persistent length itself IS the
    // trail.
    p.color    = glm::vec4(1.0f, 0.20f, 0.55f, 1.0f);  // red-magenta core
    p.emissive = glm::vec3(2.20f, 0.30f, 1.80f);        // HDR bloom feed
    if (rifle) {                                        // a rifle bullet: a short warm tracer
        p.color    = glm::vec4(1.0f, 0.78f, 0.35f, 1.0f);
        p.emissive = glm::vec3(2.40f, 1.50f, 0.45f);
    }
    // Tracer tail starts at the BARREL tip, not the eye: camera-space
    // (0.18, -0.18, -0.72) — the same anchor the muzzle flash uses —
    // mapped to world via the camera basis. The first trail segment then
    // converges from the barrel onto the centerline flight path.
    {
        glm::vec3 w_up(0.0f, 1.0f, 0.0f);
        glm::vec3 right = (std::abs(dir.y) < 0.99f)
                              ? glm::normalize(glm::cross(dir, w_up))
                              : glm::vec3(1.0f, 0.0f, 0.0f);
        glm::vec3 up = glm::cross(right, dir);
        // ... of the weapon as it is held: at the ready it is lower than when aimed, and somebody
        // else's is in their shoulder. (Same frame the weapon is drawn in: view x offset.)
        glm::vec3 m = held_muzzle(rifle);                // (the top barrel's tip: props.cpp)
        const glm::mat4* wo = shot_weapon_offset_ ? shot_weapon_offset_
                            : (!mp_->remote_shot && body_animator_ && game_.player_body ? &body_fire_offset_ : nullptr);
        if (wo) m = glm::vec3(*wo * glm::vec4(m, 1.0f));
        glm::vec3 barrel = origin + right * m.x + up * m.y - dir * m.z;
        // THE DRAWN MUZZLE (2026-12-01, the owner: "the laser starts too close to the camera"): the player's own
        // shot starts where the gun is drawn - in first person the view x the weapon's offset as draw_viewmodel
        // places it (the camera as last drawn x body_weapon_offset_), in third person the gun in the
        // body's hands (tps.cpp: the avatar's view x its fire offset). The basis above was built from the shot's direction
        // round the EYE: in third person that is the head, not the hands, and the gun's sway was not in it.
        if (!mp_->remote_shot && !shot_weapon_offset_) {
            const glm::vec4 mv(held_muzzle(rifle), 1.0f);
            if (tps_ && tps_->on && tps_->body_ok) barrel = glm::vec3(tps_->av.view_inv * tps_->av.fire_offset * mv);
            // (first person: the camera as last drawn - player_.view_matrix() is the eye of the physics step, not the camera
            //  with its smoothing and bob: the beam started half a metre below the gun on the screen)
            else barrel = glm::vec3(current_frame_view_.inv_view * ((body_animator_ && game_.player_body) ? body_weapon_offset_ : glm::mat4(1.0f)) * mv);
            if (static const bool lg = std::getenv("VIBE_LOG_BOLT") != nullptr; lg) {
                // (where the beam starts and where the gun was last drawn, on the last frame's screen: x, y -1..1, and depth)
                const glm::mat4& V = current_frame_view_.view;
                auto scr = [&](glm::vec3 w) { const glm::vec4 c = current_frame_view_.vp * glm::vec4(w, 1.0f); const glm::vec3 v(V * glm::vec4(w, 1.0f)); return glm::vec4(c.x / c.w, -c.y / c.w, -v.z, glm::length(v)); };
                const glm::vec3 drawn = (tps_ && tps_->on && tps_->body_ok) ? glm::vec3(tps_->av.view_inv * tps_->av.weapon_offset * mv)
                                                                         : glm::vec3(current_frame_view_.inv_view * ((body_animator_ && game_.player_body) ? body_weapon_offset_ : glm::mat4(1.0f)) * mv);
                const glm::vec4 a = scr(barrel), b = scr(drawn);
                log::infof("[laser] muzzle: the beam's start on screen (%.2f, %.2f) %.2f m ahead; the gun as last drawn (%.2f, %.2f) %.2f m ahead; %s; player_body %d",
                           double(a.x), double(a.y), double(a.z), double(b.x), double(b.y), double(b.z), (tps_ && tps_->on && tps_->body_ok) ? "third person" : "first person", int(body_animator_ && game_.player_body));
            }
        }
        p.trail_prev   = barrel + dir * 1.0f;      // (the beam is seen from a metre in front of the gun)
        p.trail_offset = barrel - spawn;
        p.beam_from    = barrel;                   // (the laser's beam: from the muzzle, fixed in the world; drawn coming up over its first 0.3 m)
    }
    p.remote = mp_->remote_shot;
    p.rifle = rifle;
    if (hitscan) {
        // where its way ends: the first thing a bolt would stop on (the physics: level, terrain, buildings, crates),
        // or a car's body (car_shot.cpp - the players' and the NPC world's), or the range
        p.hitscan = true;
        p.prev_pos = spawn;
        p.trail_prev = p.beam_from;
        p.hs_end = kLaserRange;
        const auto rh = physics_->raycast_shot(spawn, dir, kLaserRange);
        if (rh.hit) { p.hs_end = rh.distance; p.hs_stop = 1; }
        glm::vec3 ch, cn; JeepState* car = nullptr;
        if (car_shot_find(spawn, spawn + dir * std::min(kLaserRange, p.hs_end + 0.6f), ch, cn, car)) {
            p.hs_end = glm::distance(ch, spawn); p.hs_stop = 2; p.hs_car = car;
        }
        p.ttl = 1.0f;
    }
    projectiles_.push_back(p);
}

void VulkanEngine::update_projectiles(float dt) {
    if (!physics_) return;
    // Age tracer afterimages (runs even when no projectile is alive —
    // trails outlive their bullet by kTracerFade seconds).
    if (!tracer_segs_.empty()) {
        for (auto& t : tracer_segs_) t.age += dt;
        tracer_segs_.erase(
            std::remove_if(tracer_segs_.begin(), tracer_segs_.end(),
                           [](const TracerSeg& t) {
                               return t.age >= (t.beam ? kBeamFade : kTracerFade);
                           }),
            tracer_segs_.end());
    }
    // Per-spacejet AABB half-extents in WORLD space (model is centred,
    // base scale ≈ 6 m / max_side, per-flight scale jitter ±0.4). We
    // use 3.6 m on X (wing axis), 1.0 m on Y (fuselage thickness),
    // 3.6 m on Z (length) at base scale=1. Slightly generous so fast
    // bullets that pass through in 1 frame still register.
    auto spacejet_aabb = [&](const SpacejetFlight& f,
                              glm::vec3& mn, glm::vec3& mx) {
        const float s = spacejet_->base_scale * f.scale;
        // Half-extents bumped (was 3.6 / 1.0 / 3.6 m) so the hit box
        // generously surrounds the visible plane silhouette — the
        // user could see clean misses on what looked like solid hits.
        glm::vec3 he = glm::vec3(5.5f, 2.0f, 5.5f) * s;
        mn = f.pos - he;
        mx = f.pos + he;
    };
    for (auto it = projectiles_.begin(); it != projectiles_.end(); ) {
        it->ttl -= dt;
        bool drop = it->ttl <= 0.0f;
        bool was_impact = false;
        bool was_voxel_hit = false;
        bool was_water_hit = false;
        bool ground_hit = false;             // stopped by the analytic ground (no physics there)
        glm::vec3 ground_n(0.0f, 1.0f, 0.0f);
        glm::vec3 hit_pos(0.0f);
        bool was_car_hit = false;            // a laser shot stopped on a car (car_shot.cpp did its damage and sparks)
        impact_sparks::Mat hit_mat = impact_sparks::Mat::Stone;      // what was struck, for its sparks (steel: set where a steel thing stopped it)
        glm::vec3 hs_at = it->prev_pos;      // a laser shot: how far its way was tested

        // (a laser shot: its whole way now, step by step - a bolt: this step)
        for (int hs_pass = 0; !drop && hs_pass < (it->hitscan ? 1000 : 1); ++hs_pass) {
            glm::mat4 m;
            bool hs_last = false;
            if (it->hitscan) {
                const float done = glm::distance(it->prev_pos, it->spawn_origin);
                hs_last = done + kHitscanStep >= it->hs_end;
                hs_at = it->spawn_origin + it->initial_dir * std::min(done + kHitscanStep, it->hs_end);
                m = glm::translate(glm::mat4(1.0f), hs_at);
            }
            if (!it->hitscan && !physics_->get_body_world_matrix_h(it->jolt_handle, m)) {
                drop = true;
            } else if (m[3].y < -100.0f) {
                drop = true;     // fell out of the world
            } else {
                // Spacejet hit detection — swept segment-vs-AABB
                // against each active (non-destroying) flight. At
                // 220 m/s bullet + up to 130 m/s jet closure, the
                // bullet can travel ~5.8 m per frame at 60 fps —
                // larger than the wing-axis half-extent. A pure
                // point-in-AABB test misses ("tunnels through") on
                // those frames. The slab method below catches any
                // segment that crosses the AABB even partially.
                glm::vec3 bp = glm::vec3(m[3]);
                glm::vec3 b_prev = bp;       // default: no swept test on first frame
                if (!std::isnan(it->prev_pos.x)) b_prev = it->prev_pos;
                // Multiplayer: did this bolt of ours pass through another player?
                if (net_ && !it->remote) {
                    glm::vec3 mp_hit;
                    if (mp_bolt_hits(std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos, bp, mp_hit)) {
                        spawn_hit_particles(mp_hit, -it->initial_dir, it->initial_dir);
                        drop = true;
                    }
                }
                // The station's people (npc_world.cpp).
                if (!drop && !it->remote) {
                    glm::vec3 np_hit;
                    if (npc_bolt_hits(std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos, bp, np_hit)) drop = true;
                }
                // A shark in the sea (sharks.cpp).
                if (!drop && !it->remote) {
                    glm::vec3 sh_hit;
                    if (shark_bolt_hits(std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos, bp, sh_hit)) drop = true;
                }
                // Somebody who fell already (ragdoll.cpp): a knock, not the bolt's own weight.
                if (!drop) {
                    glm::vec3 c_hit;
                    if (corpse_bolt_hits(std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos, bp, c_hit)) drop = true;
                }
                // Glass (glass.cpp): the bolt leaves its mark on the pane it went through and
                // flies on. (A bolt that was stopped this step stands a bolt's half length and
                // a wall's thickness short of what stopped it - glass set in a wall, or glass
                // far off that still has its physics box: its way is taken that much further.)
                if (!drop) {
                    glm::vec3 to = bp;
                    if (it->hitscan) { if (hs_last && it->hs_stop == 1) to = bp + it->initial_dir * 1.3f; }
                    else {
                    const glm::vec3 gv = physics_->get_linear_velocity_h(it->jolt_handle);
                    const float gs = glm::length(gv);
                    if (gs < 30.0f || glm::dot(gv / std::max(gs, 1e-3f), it->initial_dir) < 0.906f) to = bp + it->initial_dir * 1.3f;
                    }
                    glass_ray(std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos, to, it->initial_dir, 1.0f);
                    car_glass_ray(std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos, to, it->initial_dir);      // (the cars' windows: car_damage.cpp)
                }
                // Pre-compute segment midpoint + half-length for the
                // cheap sphere-vs-sphere distance gate below.
                const glm::vec3 seg_mid = 0.5f * (bp + b_prev);
                const float     seg_half_len = 0.5f * glm::length(bp - b_prev);
                for (auto& f : spacejet_->flights) {
                    if (f.dead || f.destroying || f.hp <= 0) continue;
                    glm::vec3 mn, mx;
                    spacejet_aabb(f, mn, mx);
                    // Distance pre-reject: skip the 6-plane slab math if
                    // the segment's bounding sphere can't reach the jet's
                    // bounding sphere. ~80 % of jets are well outside the
                    // bullet's segment each frame; the slab math was the
                    // hot inner loop for those.
                    const glm::vec3 aabb_center = 0.5f * (mn + mx);
                    const glm::vec3 aabb_extent = 0.5f * (mx - mn);
                    const float aabb_max_ext =
                        std::max({aabb_extent.x, aabb_extent.y, aabb_extent.z});
                    if (glm::distance(seg_mid, aabb_center) >
                        aabb_max_ext + seg_half_len) continue;
                    // Slab method: clip the segment b_prev->bp against
                    // each axis-aligned plane pair, tracking the
                    // tightest entry/exit t. Overlap exists iff
                    // t_enter <= t_exit AND the range intersects
                    // [0, 1]. Degenerate axes (seg parallel to plane)
                    // pass if the bullet's coordinate sits inside the
                    // slab, fail otherwise.
                    glm::vec3 seg = bp - b_prev;
                    float t_enter = 0.0f, t_exit = 1.0f;
                    bool  hit_aabb = true;
                    for (int ax = 0; ax < 3 && hit_aabb; ++ax) {
                        float s = seg[ax];
                        if (std::abs(s) < 1e-6f) {
                            if (b_prev[ax] < mn[ax] || b_prev[ax] > mx[ax])
                                hit_aabb = false;
                        } else {
                            float inv = 1.0f / s;
                            float t1 = (mn[ax] - b_prev[ax]) * inv;
                            float t2 = (mx[ax] - b_prev[ax]) * inv;
                            if (t1 > t2) std::swap(t1, t2);
                            if (t1 > t_enter) t_enter = t1;
                            if (t2 < t_exit)  t_exit  = t2;
                            if (t_enter > t_exit) hit_aabb = false;
                        }
                    }
                    if (hit_aabb) {
                        // Register hit on this plane, terminate bullet.
                        f.hp           -= 1;
                        f.hit_flash_t   = 0.20f;
                        mp_->hitmark     = 0.25f;      // (the hit marker: multiplayer.cpp, mp_hud)
                        drop            = true;
                        was_impact      = true;
                        hit_pos         = bp;
                        // Top-center HUD damage indicator: snapshot
                        // this plane's hp + reset the fade timer. The
                        // 3 s window lets the player register the hit
                        // and watch the next bullet land before the
                        // bar fades.
                        last_target_plane_hp_     = f.hp;
                        last_target_plane_hp_max_ = 3;
                        last_target_hud_ttl_      = 3.0f;
                        if (audio_) {
                            world_sound_->play_at(ClipID::Impact, bp,
                                             0.85f, 0.10f, 0.06f);
                        }
                        if (f.hp <= 0) {
                            // BIG explosion: 6-cone sphere coverage (was
                            // 4) for a denser spray, plus a fullscreen
                            // kill flash + louder/deeper audio.
                            f.destroying = true;
                            f.destroy_t  = 0.0f;
                            // Mid-air fireball; the wreck then crashes and
                            // explodes again on the ground (tick_spacejet).
                            spawn_explosion(f.pos, 0.55f, false);
                            glm::vec3 dirs[6] = {
                                glm::vec3( 1, 0, 0),
                                glm::vec3(-1, 0, 0),
                                glm::vec3( 0, 1, 0),
                                glm::vec3( 0,-1, 0),
                                glm::vec3( 0, 0, 1),
                                glm::vec3( 0, 0,-1),
                            };
                            for (auto& d : dirs) {
                                spawn_hit_particles(f.pos, d, -d);
                            }
                            // Secondary inner burst from a slight Y
                            // offset — gives the fireball a "rising
                            // mushroom" silhouette as the sparks fan out.
                            spawn_hit_particles(f.pos + glm::vec3(0, 1.5f, 0),
                                                 glm::vec3(0, 1, 0),
                                                 glm::vec3(0,-1, 0));
                            // Screen flash — fullscreen white overlay
                            // that fades out over kKillFlashDuration.
                            // Brightness scales with distance so far
                            // kills don't blind, close kills white-out.
                            float dist = glm::length(f.pos - player_.eye_position());
                            float close = glm::clamp(1.0f - dist / 500.0f, 0.15f, 1.0f);
                            kill_flash_t_ = kKillFlashDuration * close;
                            // Boom: spawn_explosion above plays the
                            // distance-modelled explosion sound.
                        }
                        break;     // bullet is dead, no other planes
                    }
                }
                // Voxel-building destruction. Raycast the bullet's travel
                // segment (b_prev → bp) against the LIVE voxel grid — exact
                // and lag-free, independent of the debounced Jolt collision
                // body (which doesn't even collide with bullets, so a stale
                // pre-hole surface can't stop them short). On a solid hit we
                // carve at the contact point and kill the bullet. This is
                // why destruction is now consistent regardless of how many
                // holes already exist or how far away the shooter is.
                if (!drop && voxel_->world) {
                    glm::vec3 seg = bp - b_prev;
                    float seglen = glm::length(seg);
                    if (seglen > 1e-4f) {
                        glm::vec3 vd = seg / seglen;
                        float vt = 0.0f; glm::vec3 vn(0.0f);
                        // Loop across every voxel shape (main tower + each
                        // falling chunk) and keep the nearest hit.
                        //
                        // For chunks (shape > 0), the body has rotated under
                        // Jolt, but VoxelWorld::raycast only knows about the
                        // shape's translation-only origin_world. We transform
                        // the WORLD ray into the chunk's LOCAL frame before
                        // calling raycast, then rotate the returned face
                        // normal back to world. Distance (`vt`) is invariant
                        // under rigid transforms — no fix-up needed there.
                        int   hit_shape = -1;
                        float best_t    = seglen + 0.5f;
                        glm::vec3 best_n(0.0f);
                        const auto& shapes_v = voxel_->world->shapes();
                        for (int si = 0; si < (int)shapes_v.size(); ++si) {
                            glm::vec3 ro_q = b_prev;
                            glm::vec3 rd_q = vd;
                            glm::mat3 rot_world(1.0f);  // chunk-local→world rot
                            if (si > 0) {
                                // Find this shape's chunk entry + body pose.
                                const VoxelChunk* ch = nullptr;
                                for (const auto& c : voxel_->chunks) {
                                    if (c.shape_index == si) { ch = &c; break; }
                                }
                                if (!ch) continue;
                                glm::mat4 body_world;
                                if (!physics_->get_body_world_matrix_h(
                                        ch->jolt_handle, body_world))
                                    continue;
                                const auto& sh = shapes_v[si];
                                glm::vec3 half = 0.5f * glm::vec3(
                                    sh.dim_bricks[0],
                                    sh.dim_bricks[1],
                                    sh.dim_bricks[2]) * voxel::kBrickSize;
                                glm::mat4 chunk_world = body_world *
                                    glm::translate(glm::mat4(1.0f), -half);
                                glm::mat4 inv = glm::inverse(chunk_world);
                                glm::vec3 ro_local = glm::vec3(
                                    inv * glm::vec4(b_prev, 1.0f));
                                glm::vec3 rd_local = glm::vec3(
                                    inv * glm::vec4(vd, 0.0f));
                                // Place the ray as if the chunk sat at its
                                // recorded origin_world (translation-only),
                                // since VoxelWorld::raycast subtracts that
                                // off internally.
                                ro_q = sh.origin_world + ro_local;
                                rd_q = rd_local;
                                rot_world = glm::mat3(chunk_world);
                            }
                            float st = 0.0f; glm::vec3 sn(0.0f);
                            if (voxel_->world->raycast(si, ro_q, rd_q,
                                                      best_t, st, sn)) {
                                if (st < best_t) {
                                    best_t = st;
                                    best_n = (si > 0) ? rot_world * sn : sn;
                                    hit_shape = si;
                                }
                            }
                        }
                        if (hit_shape >= 0) {
                            vt = best_t; vn = best_n;
                            glm::vec3 vhit = b_prev + vd * vt;
                            // Crater scales with shot distance + impact angle.
                            //   distance: full bite up close, fading to ~25%
                            //     by 90 m; beyond that it's too weak to breach
                            //     (just scorches the surface — "not even a hole").
                            //   angle: head-on (ray ⟂ surface) punches a round,
                            //     deeper hole; a grazing hit barely gouges.
                            float dist = glm::length(vhit - it->spawn_origin);
                            float dfac = glm::mix(1.0f, 0.25f,
                                glm::clamp((dist - 25.0f) / 65.0f, 0.0f, 1.0f));
                            float ndl  = glm::clamp(glm::dot(-vd, vn), 0.0f, 1.0f);
                            float afac = glm::mix(0.35f, 1.0f, ndl);
                            float radius = 0.8f * dfac * afac;
                            drop = true;
                            was_impact = true;
                            hit_pos = vhit;
                            if (radius >= 0.16f) {
                                // Head-on shots drive the crater centre deeper
                                // into the wall; grazing ones stay at the face.
                                float pen = glm::mix(0.05f, 0.45f, ndl);
                                glm::vec3 base = vhit + vd * pen;
                                // Grazing hits SCRAPE a gouge along the surface
                                // tangent (the direction the bullet was skidding)
                                // instead of a single round crater. The streak
                                // grows as the angle shallows; head-on = one hole.
                                glm::vec3 tang = vd - vn * glm::dot(vd, vn);
                                float tl = glm::length(tang);
                                float streak = (1.0f - ndl) * 2.0f;   // 0 head-on → ~2 m grazing
                                if (tl > 1e-3f && streak > radius) {
                                    glm::vec3 td = tang / tl;
                                    int n = glm::clamp(
                                        int(streak / (radius * 0.7f)) + 1, 2, 6);
                                    for (int g = 0; g < n; ++g) {
                                        float f = float(g) / float(n - 1);
                                        apply_voxel_carve(hit_shape,
                                                          base + td * (f * streak),
                                                          radius * 0.8f);
                                    }
                                } else {
                                    apply_voxel_carve(hit_shape, base, radius);
                                }
                                was_voxel_hit = true;   // suppress decal — hole is the mark
                            }
                            // else: too weak to breach → fall through so the
                            // drop block leaves a scorch decal instead.
                        }
                    }
                }
                // Water surface: the bullet's path this tick crosses the
                // water plane over open water -> splash, and the bullet is
                // spent (a rifle round tumbles to a stop within a metre).
                // (The surface as it is drawn - the sea's swell, the stream above the sea:
                //  water_surface_y at both ends of the step; it was the flat sea level, so the
                //  stream and the swell took no shots.)
                if (!drop && rt_.water_enabled) {
                    const glm::vec3 a0 = std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos;
                    const float f0 = a0.y - water_surface_y(a0.x, a0.z), f1 = bp.y - water_surface_y(bp.x, bp.z);
                    if (f0 > 0.0f && f1 <= 0.0f) {
                        const float k = f0 / std::max(f0 - f1, 1e-5f);
                        const glm::vec3 wp = a0 + (bp - a0) * k;
                        if (water_at(wp.x, wp.z)) {
                            drop = true; was_impact = true; was_water_hit = true;
                            hit_pos = wp;
                        }
                    }
                }
                // The trees beyond the home tile (veg_stream.cpp wv_cols_: the trunks near the
                // player) and what stands along the road (the guard rail, the street lamps'
                // poles: highway_furniture.cpp). The physics has the trunks only in the set
                // near the player and the road's objects not at all, and a bolt covers
                // metres a step: its way since the last step against each box, as for the
                // aircraft above. (VIBE_LOG_BOLT=1 says what stopped a bolt.)
                if (!drop) {
                    const glm::vec3 seg = bp - b_prev;
                    float t_best = 2.0f;
                    const char* what = nullptr;
                    auto seg_box = [](glm::vec3 a, glm::vec3 d, glm::vec3 mn, glm::vec3 mx) {
                        float t0 = 0.0f, t1 = 1.0f;
                        for (int ax = 0; ax < 3; ++ax) {
                            if (std::abs(d[ax]) < 1e-6f) { if (a[ax] < mn[ax] || a[ax] > mx[ax]) return 2.0f; continue; }
                            float u0 = (mn[ax] - a[ax]) / d[ax], u1 = (mx[ax] - a[ax]) / d[ax];
                            if (u0 > u1) std::swap(u0, u1);
                            t0 = std::max(t0, u0); t1 = std::min(t1, u1);
                            if (t0 > t1) return 2.0f;
                        }
                        return t0;
                    };
                    const float reach = glm::length(seg) + 2.0f;
                    for (const auto& c : wv_cols_) {
                        if (std::abs(0.5f * (c.min.x + c.max.x) - bp.x) > reach || std::abs(0.5f * (c.min.z + c.max.z) - bp.z) > reach) continue;
                        const float t = seg_box(b_prev, seg, c.min, c.max);
                        if (t < t_best) { t_best = t; what = "a tree beyond the home tile"; }
                    }
                    static std::vector<PhysicsWorld::OrientedBox> road;
                    road.clear();
                    hw_rail_boxes(bp, reach + 6.0f, road);
                    hw_pole_boxes(bp, reach + 6.0f, road);
                    for (const auto& o : road) {
                        // (into the box's own frame: turned by -yaw about the vertical)
                        const float cs = std::cos(o.yaw), sn = std::sin(o.yaw);
                        auto loc = [&](glm::vec3 w) { return glm::vec3(w.x * cs - w.z * sn, w.y, w.x * sn + w.z * cs); };
                        const float t = seg_box(loc(b_prev - o.center), loc(seg), -o.half_extents, o.half_extents);
                        if (t < t_best) { t_best = t; what = "the road's rail or a lamp post"; }
                    }
                    // (a sign, a post, a lamp - standing or broken loose - takes the shot: holes, swings, falls; roadside_break.cpp.
                    //  Its hole is its mark: no decal in the world behind it)
                    if (uint8_t m = uint8_t(impact_sparks::Mat::Metal); rbreak_bolt(b_prev, seg, t_best, &m)) { what = "a roadside sign, post or lamp"; was_voxel_hit = true; hit_mat = impact_sparks::Mat(m); }
                    if (t_best <= 1.0f) {
                        drop = true; was_impact = true;
                        hit_pos = b_prev + seg * t_best;
                        if (static const bool lg = std::getenv("VIBE_LOG_BOLT") != nullptr; lg)
                            log::infof("[bolt] stopped by %s at (%.1f, %.1f, %.1f)", what, double(hit_pos.x), double(hit_pos.y), double(hit_pos.z));
                    }
                }
                // THE GROUND WHERE THE PHYSICS HAS NONE (2026-11-27, the owner: "I cannot shoot
                // the road outside the fuel station"). Jolt's heightfield covers the home tile
                // only; beyond it - the highway's shelf, the station's terrace, the mountains, a
                // region's tile - a bolt flew through the ground. Its way since the last step is
                // tested against the ground as it is drawn: sample_terrain_height (the world's
                // formula with the highway's shelf and the regions' tiles), the paved pads and a
                // bridge's deck under it; stepped at <= 1 m and refined by halving.
                if (!drop && !terrain_data_.heights.empty()) {
                    const glm::vec3 a0 = std::isnan(it->prev_pos.x) ? it->spawn_origin : it->prev_pos;
                    const float hx0 = terrain_data_.origin_x + 1.0f, hz0 = terrain_data_.origin_z + 1.0f;
                    const float hx1 = terrain_data_.origin_x + terrain_data_.dim * terrain_data_.cell - 1.0f;
                    const float hz1 = terrain_data_.origin_z + terrain_data_.dim * terrain_data_.cell - 1.0f;
                    const auto in_home = [&](glm::vec3 p) { return p.x > hx0 && p.x < hx1 && p.z > hz0 && p.z < hz1; };
                    if (!in_home(a0) || !in_home(bp)) {
                        const auto ground = [&](glm::vec3 p) {
                            if (in_home(p)) return -1e9f;                 // (Jolt's heightfield there)
                            float g = sample_terrain_height(p.x, p.z);
                            for (const DrivePad& pd : drive_pads_) {
                                if (p.x < pd.x0 || p.x > pd.x1 || p.z < pd.z0 || p.z > pd.z1) continue;
                                const float t = glm::clamp((p.x - pd.x0) / std::max(pd.x1 - pd.x0, 0.01f), 0.0f, 1.0f);
                                g = std::max(g, glm::mix(pd.h0, pd.h1, t));
                            }
                            // (a deck counts only from above: a bolt may pass under a bridge)
                            if (float dh = 0.0f; highway::deck(p.x, p.z, dh) && p.y > dh - 0.6f) g = std::max(g, dh);
                            return g;
                        };
                        const glm::vec3 sd = bp - a0;
                        const int n = std::clamp(int(std::ceil(glm::length(sd))), 1, 64);
                        float tp = 0.0f;
                        bool below0 = a0.y < ground(a0);
                        for (int k = 1; k <= n && !below0; ++k) {
                            const float tk = float(k) / float(n);
                            const glm::vec3 pk = a0 + sd * tk;
                            if (pk.y <= ground(pk)) {
                                float lo = tp, hi = tk;
                                for (int r = 0; r < 8; ++r) {
                                    const float tm = 0.5f * (lo + hi);
                                    const glm::vec3 pm = a0 + sd * tm;
                                    (pm.y <= ground(pm) ? hi : lo) = tm;
                                }
                                glm::vec3 hp = a0 + sd * hi;
                                hp.y = ground(hp);
                                const float e = 0.25f;
                                const glm::vec3 gn = glm::normalize(glm::vec3(ground(hp - glm::vec3(e, 0, 0)) - ground(hp + glm::vec3(e, 0, 0)), 2.0f * e,
                                                                              ground(hp - glm::vec3(0, 0, e)) - ground(hp + glm::vec3(0, 0, e))));
                                drop = true; was_impact = true;
                                hit_pos = hp;
                                ground_hit = true; ground_n = gn;
                                // (the water over it takes the shot first)
                                const float ws = water_surface_y(hp.x, hp.z);
                                if (rt_.water_enabled && hp.y < ws && a0.y > ws && water_at(hp.x, hp.z) && sd.y < -1e-4f) {
                                    const float tw = (ws - a0.y) / sd.y;
                                    hit_pos = a0 + sd * tw; was_water_hit = true; ground_hit = false;
                                }
                                if (static const bool lg = std::getenv("VIBE_LOG_BOLT") != nullptr; lg)
                                    log::infof("[bolt] stopped by the ground (no physics there) at (%.1f, %.1f, %.1f)", double(hit_pos.x), double(hit_pos.y), double(hit_pos.z));
                                break;
                            }
                            tp = tk;
                        }
                    }
                }
                // Impact detection (terrain / castle / crates). Skipped when
                // a spacejet or voxel hit already claimed the bullet. After
                // Jolt's step the bullet's velocity tells us what happened:
                // any noticeable direction change or a big slowdown = impact.
                // Only a near-grazing deflection (≤ ~25°) lets it ricochet.
                // (A laser shot: at the end of its way - what the physics' ray or a car stopped it on, or its range.)
                if (!drop && it->hitscan) {
                    if (hs_last) {
                        drop = true;
                        if (it->hs_stop) { was_impact = true; hit_pos = bp; }
                        if (it->hs_stop == 2 && it->hs_car) {
                            was_car_hit = true;
                            car_shot_apply(*static_cast<JeepState*>(it->hs_car), bp, it->initial_dir, !it->remote);
                        }
                    }
                } else if (!drop) {
                    glm::vec3 v = physics_->get_linear_velocity_h(it->jolt_handle);
                    float speed = glm::length(v);
                    // (half its own launch speed at most: the bolt-speed slider goes down to 20 m/s, and a
                    //  bolt slower than 30 counted as an impact on its first tick, in mid-air)
                    float min_speed = std::min(30.0f, 0.5f * it->initial_speed);
                    bool dir_change = false;
                    if (speed > 0.5f) {
                        float align = glm::dot(v / speed, it->initial_dir);
                        if (align < 0.906f) dir_change = true;  // cos(25°)
                    }
                    if (dir_change || speed < min_speed) {
                        drop = true;
                        was_impact = true;
                        // Snap the impact point to the aim ray. The bullet
                        // is a 4 cm-radius cylinder; at angled hits the
                        // cylinder's SIDE contacts the wall first, so the
                        // body's centre sits up to kProjectileRad off the
                        // crosshair line. Re-cast from the muzzle along
                        // the original firing direction and use that as
                        // hit_pos — matches what the player aimed at.
                        // Falls back to the body position if the raycast
                        // finds no surface (e.g. impact via dir_change in
                        // mid-air).
                        auto aim_hit = physics_->raycast(it->spawn_origin,
                                                         it->initial_dir,
                                                         500.0f);
                        // ... but only when that is where the bolt is: it carries the shooter's
                        // velocity (from a moving car) and falls, so on a long shot the aim ray's
                        // hit is metres off - the scorch, sparks and splash landed on a wall behind.
                        // Otherwise along the bolt's own last step.
                        const glm::vec3 body(m[3]);
                        hit_pos = body;
                        if (aim_hit.hit && glm::distance(aim_hit.position, body) < 1.5f) hit_pos = aim_hit.position;
                        else if (!std::isnan(it->prev_pos.x)) {
                            const glm::vec3 step = body - it->prev_pos;
                            const float sl = glm::length(step);
                            if (sl > 1e-3f) {
                                auto step_hit = physics_->raycast(it->prev_pos, step / sl, sl + 0.5f);
                                if (step_hit.hit) hit_pos = step_hit.position;
                            }
                        }
                        // Hit the bed of a shallow: the bullet went through
                        // the surface first (Jolt resolved the ground contact
                        // within the same tick) - splash where it entered.
                        // (the surface over the hit: the stream's, or the sea with its swell)
                        const float ws = water_surface_y(hit_pos.x, hit_pos.z);
                        if (rt_.water_enabled && hit_pos.y < ws &&
                            it->spawn_origin.y > ws && it->initial_dir.y < -1e-4f) {
                            const float tw = (ws - it->spawn_origin.y) / it->initial_dir.y;
                            const glm::vec3 wp = it->spawn_origin + it->initial_dir * tw;
                            if (water_at(wp.x, wp.z) && std::abs(water_surface_y(wp.x, wp.z) - ws) < 0.5f) { hit_pos = wp; was_water_hit = true; }
                        }
                        if (static const bool lg = std::getenv("VIBE_LOG_BOLT") != nullptr; lg)
                            log::infof("[bolt] stopped by the physics at (%.1f, %.1f, %.1f), %.0f m from the muzzle, aim ray %s", double(hit_pos.x), double(hit_pos.y), double(hit_pos.z),
                                       double(glm::distance(hit_pos, it->spawn_origin)), aim_hit.hit ? "hit" : "missed");
                    }
                }
                // Latch this frame's position so next tick's swept tests
                // have a valid prev. Only when the bullet survives this tick.
                if (!drop && it->hitscan) {
                    it->prev_pos = bp;               // (a laser shot: on to its next step; its beam is drawn once, below)
                } else if (!drop) {
                    // Tracer afterimage for the path covered this frame
                    // (muzzle -> first position on the spawn frame).
                    // Range-gated: a bullet lives 8 s (~1.7 km) but only
                    // the first ~300 m of flight emits trail — without
                    // the gate, long-lived distant bullets fill the
                    // segment pool and starve fresh shots ("tracer stops
                    // appearing after a while").
                    // Visual trail point: bullet pos + barrel offset that
                    // decays to zero over the first 12 m, so the polyline
                    // CURVES from the barrel onto the centerline instead
                    // of showing a hard corner at the first joint.
                    float dflown = glm::distance(bp, it->spawn_origin);
                    float conv = std::max(0.0f, 1.0f - dflown / 12.0f);
                    glm::vec3 vis = bp + it->trail_offset * conv;
                    glm::vec3 ta = it->trail_prev;
                    if (glm::distance(ta, vis) > 0.05f && dflown < 300.0f) {
                        if (tracer_segs_.size() >= kTracerMax) {
                            // Pool full: drop the oldest (front — pushed
                            // chronologically, aged uniformly), never the
                            // new segment near the player.
                            tracer_segs_.erase(tracer_segs_.begin());
                        }
                        tracer_segs_.push_back({ta, vis, 0.0f, false, it->rifle});
                    }
                    it->trail_prev = vis;
                    it->prev_pos = bp;
                }
            }
        }

        if (drop && it->hitscan) {
            // THE LASER'S BEAM: one straight segment from the muzzle as it was when it fired to where the shot
            // stopped (its range: the end of its way), fixed in the world - the gun moving on does not move it
            const glm::vec3 end = was_impact ? hit_pos : hs_at;
            if (tracer_segs_.size() >= kTracerMax) tracer_segs_.erase(tracer_segs_.begin());
            TracerSeg s; s.a = it->beam_from; s.b = end; s.beam = true;
            tracer_segs_.push_back(s);
            if (static const bool lg = std::getenv("VIBE_LOG_BOLT") != nullptr; lg)
                log::infof("[laser] beam (%.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f), %.1f m; aim line from (%.2f, %.2f, %.2f) dir (%.3f, %.3f, %.3f); the end is %.3f m off the aim line; %s",
                           double(s.a.x), double(s.a.y), double(s.a.z), double(end.x), double(end.y), double(end.z), double(glm::distance(s.a, end)),
                           double(it->spawn_origin.x), double(it->spawn_origin.y), double(it->spawn_origin.z),
                           double(it->initial_dir.x), double(it->initial_dir.y), double(it->initial_dir.z),
                           double(glm::length(glm::cross(end - it->spawn_origin, it->initial_dir))),
                           was_car_hit ? "a car" : was_water_hit ? "water" : was_impact ? "stopped" : "out of range");
        }
        if (drop) {
            if (was_impact) {
                // Final tracer segment up to the impact point so the
                // trail visually reaches the surface it hit.
                if (!it->hitscan && glm::distance(it->trail_prev, hit_pos) < 30.0f &&
                    glm::distance(it->trail_prev, hit_pos) > 0.05f) {
                    if (tracer_segs_.size() >= kTracerMax) {
                        tracer_segs_.erase(tracer_segs_.begin());
                    }
                    tracer_segs_.push_back({it->trail_prev, hit_pos, 0.0f});
                }
                // Use the bullet's post-impact velocity as the spark spray
                // axis — that's the actual reflection direction.
                glm::vec3 post_vel = physics_->get_linear_velocity_h(it->jolt_handle);
                glm::vec3 reflect = glm::length(post_vel) > 0.5f
                                         ? glm::normalize(post_vel)
                                         : -it->initial_dir;
                if (ground_hit) reflect = glm::reflect(it->initial_dir, ground_n);   // (Jolt never saw that ground)
                glm::vec3 saved_dir = it->initial_dir;
                uint32_t  saved_body = it->body_id;
                // A voxel-tower hit already carved the crater above; skip the
                // wall decal for those (the hole is the mark). Terrain /
                // castle / crate impacts still get a decal.

                // Order matters: remove the bullet body BEFORE the decal
                // raycast so the ray doesn't hit the cylinder itself
                // (that's what made decals float in midair). Then place
                // the decal BEFORE spawning sparks so the ray doesn't
                // hit the freshly-spawned spark spheres either.
                if (saved_body) physics_->remove_body(saved_body);
                if (was_water_hit) {
                    spawn_water_splash(hit_pos, 1.0f);
                } else if (was_car_hit) {
                    // (car_shot_apply: the car's own scorch, sparks and knock - no decal in the world behind it)
                } else {
                if (!was_voxel_hit) {
                    spawn_impact_decal(hit_pos, saved_dir, ground_hit ? &ground_n : nullptr);
                }
                // (GPU particles: a hit in the earth throws up chips and a puff of dust, no sparks;
                //  anything harder sparks - engine/gpu_particles.h)
                const float gy = gpup::on() ? world_ground_height(hit_pos.x, hit_pos.z, rt_.water_level, 9) : -1e9f;
                if (gpup::on() && (ground_hit || std::abs(hit_pos.y - gy) < 0.35f)) {
                    const glm::vec3 n = ground_hit ? ground_n : glm::vec3(0.0f, 1.0f, 0.0f);
                    const glm::vec3 out = glm::normalize(n * 1.4f + glm::normalize(reflect + glm::vec3(1e-5f)) * 0.6f);
                    gpup::Burst d; d.kind = gpup::Debris; d.count = 10;
                    d.pos = hit_pos + n * 0.03f; d.pos_jit = glm::vec3(0.03f);
                    d.vel = out * 4.5f; d.cone = 0.45f; d.speed_jit = 0.6f;
                    d.size = 0.018f; d.size_jit = 0.5f; d.life = 2.5f; d.life_jit = 0.4f;
                    d.color = glm::vec3(0.30f, 0.25f, 0.19f); d.floor_y = gy - 0.02f;
                    gpup::emit(d);
                    gpup::Burst s; s.kind = gpup::Dust; s.count = 6;
                    s.pos = hit_pos + n * 0.12f; s.pos_jit = glm::vec3(0.06f);
                    s.vel = out * 1.6f; s.vel_jit = 0.7f;
                    s.size = 0.12f; s.size_jit = 0.3f; s.life = 1.8f; s.life_jit = 0.3f;
                    s.color = glm::vec3(0.48f, 0.41f, 0.32f); s.opacity = 0.45f; s.floor_y = gy - 0.02f;
                    gpup::emit(s);
                } else if (gpup::on()) {
                    // a strike's sparks, by what was struck and how hard (engine/impact_sparks.h): a few short
                    // streaks of millimetre flecks, not the old fan of 45 (2026-12-04)
                    const glm::vec3 fwd = glm::length(reflect) > 1e-3f ? glm::normalize(reflect) : glm::vec3(0.0f, 1.0f, 0.0f);
                    const float head_on = glm::clamp(glm::dot(fwd, -glm::normalize(saved_dir + glm::vec3(1e-5f))), 0.0f, 1.0f);
                    const impact_sparks::Spec sp = impact_sparks::of(hit_mat, it->initial_speed, head_on, game_.spark_scale);
                    if (sp.count > 0) {
                        gpup::Burst b; b.kind = gpup::Spark; b.count = uint32_t(sp.count);
                        b.pos = hit_pos + fwd * 0.02f; b.pos_jit = glm::vec3(0.01f);
                        b.vel = fwd * sp.speed + glm::vec3(0.0f, 0.6f, 0.0f); b.cone = 0.3f; b.speed_jit = 0.7f; b.vel_jit = 0.4f * sp.speed;
                        b.size = sp.radius; b.size_jit = 0.4f; b.life = sp.life; b.life_jit = 0.5f;
                        b.color = glm::vec3(1.0f, 0.6f, 0.2f); b.opacity = 1.0f;
                        b.floor_y = sample_terrain_height(hit_pos.x, hit_pos.z) - 0.02f;
                        gpup::emit(b);
                        if (sp.fast > 0) { b.count = uint32_t(sp.fast); b.vel = fwd * (sp.speed * 2.0f); b.cone = 0.5f; b.life = sp.life * 1.4f; gpup::emit(b); }
                    }
                    if (static const bool lg = std::getenv("VIBE_LOG_SPARKS") != nullptr; lg)      // VIBE_LOG_SPARKS=1: each strike's sparks (material, count, speed, streak length)
                        log::infof("[sparks] material %d, struck at %.0f m/s, head-on %.2f: %d + %d flecks at %.1f m/s, r %.1f mm, %.2f s, streak %.0f mm",
                                   int(hit_mat), double(it->initial_speed), double(head_on), sp.count, sp.fast, double(sp.speed), double(sp.radius * 1000.0f), double(sp.life),
                                   double(impact_sparks::streak_length(sp.speed, sp.radius) * 1000.0f));
                } else spawn_hit_particles(hit_pos, reflect, saved_dir);
                if (audio_) {
                    world_sound_->play_at(ClipID::Impact, hit_pos, 0.8f, 0.10f, 0.08f);
                }
                }
            } else if (it->body_id) {
                physics_->remove_body(it->body_id);
            }
            it = projectiles_.erase(it);
        } else {
            ++it;
        }
    }
}

void VulkanEngine::spawn_hit_particles(glm::vec3 pos, glm::vec3 reflect_dir,
                                       glm::vec3 incoming_dir) {
    // GPU SPARKS (engine/gpu_particles.h; 2026-12-01): the sparks are GPU particles now - they bounce off
    // whatever the depth buffer and the ground show, come to rest and cool - instead of a Jolt body and a
    // row of draw calls each (384 at most). The cone and the speeds are the ones below.
    // VIBE_NO_GPU_PARTICLES=1: the physics sparks as they were.
    if (gpup::on()) {
        const glm::vec3 fwd = glm::length(reflect_dir) > 1e-3f ? glm::normalize(reflect_dir) : glm::vec3(0, 1, 0);
        const float scale = std::max(0.05f, game_.spark_scale);
        const float head_on = glm::clamp(glm::dot(fwd, -glm::normalize(incoming_dir + glm::vec3(1e-5f))), 0.0f, 1.0f);
        const float sp = 9.0f * (1.0f - 0.5f * head_on) * scale;
        gpup::Burst b; b.kind = gpup::Spark;
        b.count = uint32_t(std::max(4.0f, 2.0f * float(kParticlesPerHit) * scale));
        b.pos = pos + fwd * 0.04f; b.pos_jit = glm::vec3(0.02f);
        b.vel = fwd * sp + glm::vec3(0.0f, 1.2f * scale, 0.0f); b.cone = 0.35f; b.speed_jit = 0.7f; b.vel_jit = 1.0f;
        b.size = 0.010f; b.size_jit = 0.4f;
        b.life = kParticleTtl * 1.6f; b.life_jit = 0.4f;
        b.color = glm::vec3(1.0f, 0.6f, 0.2f); b.opacity = 1.0f;
        b.floor_y = sample_terrain_height(pos.x, pos.z) - 0.02f;
        gpup::emit(b);
        // a few long screamers
        b.count = 2; b.vel = fwd * (sp * 2.6f) + glm::vec3(0.0f, 3.0f * scale, 0.0f); b.cone = 0.6f; b.life *= 1.5f;
        gpup::emit(b);
        return;
    }
    if (!physics_) return;
    if (static_cast<int>(particles_.size()) >= kMaxParticles) return;

    // Spray axis = reflection direction. Build an orthonormal basis so we
    // can sample the cone around it.
    glm::vec3 fwd = glm::length(reflect_dir) > 1e-3f
                        ? glm::normalize(reflect_dir)
                        : glm::vec3(0, 1, 0);
    glm::vec3 ref = std::abs(fwd.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    glm::vec3 right = glm::normalize(glm::cross(ref, fwd));
    glm::vec3 up    = glm::cross(fwd, right);

    glm::vec3 incoming = glm::length(incoming_dir) > 1e-3f
                             ? glm::normalize(incoming_dir)
                             : -fwd;
    glm::vec3 back_to_shooter = -incoming;
    float head_on = glm::clamp(glm::dot(fwd, back_to_shooter), 0.0f, 1.0f);

    const float scale = std::max(0.05f, game_.spark_scale);
    int count = std::max(1, static_cast<int>(kParticlesPerHit * scale + 0.5f));
    for (int i = 0; i < count; ++i) {
        if (static_cast<int>(particles_.size()) >= kMaxParticles) break;

        bool wide = frand(spawn_rng_state_) < 0.15f;
        float cone_lo = wide ? -0.2f : 0.30f;
        float u = frand(spawn_rng_state_);
        float v = frand(spawn_rng_state_);
        float cone_cos = cone_lo + (1.0f - cone_lo) * (1.0f - u);
        float ang = 6.28318531f * v;
        float r = std::sqrt(std::max(0.0f, 1.0f - cone_cos * cone_cos));
        glm::vec3 dir = glm::normalize(fwd * cone_cos +
                                       right * (std::cos(ang) * r) +
                                       up    * (std::sin(ang) * r));

        float aligned = glm::clamp(cone_cos, 0.0f, 1.0f);
        float backward = glm::clamp(glm::dot(dir, back_to_shooter), 0.0f, 1.0f);
        float speed_envelope = (1.0f - 0.6f * head_on) *
                               (0.55f + 0.45f * aligned) *
                               (1.0f - 0.35f * backward);
        float jitter = frand_range(spawn_rng_state_, 0.85f, 1.15f);
        // ~4% of sparks get a "screamer" boost — flies way harder, gives
        // each impact a couple of long streakers among the cluster of
        // short hops. Looks like sparks ricocheting off something extra
        // hard. Bonus also kicks the upward y-velocity.
        bool screamer = frand(spawn_rng_state_) < 0.04f;
        float boost = screamer
                       ? frand_range(spawn_rng_state_, 3.0f, 5.0f)
                       : 1.0f;
        float speed = frand_range(spawn_rng_state_, 4.5f, 11.0f) *
                      speed_envelope * jitter * scale * boost;

        glm::vec3 vel = dir * speed;
        vel.y += frand_range(spawn_rng_state_, 0.6f, 2.2f) *
                 speed_envelope * scale * boost;

        float spawn_dist = frand_range(spawn_rng_state_, 0.05f, 0.18f);
        // Prevent spark spawn inside thin geometry: probe the spray
        // direction; if a surface is closer than the planned spawn
        // distance, pull the spawn back to half that distance.
        // Gated: only short-distance spawns risk burying the spark
        // inside thin geometry. The ~70 % of sparks past 0.08 m sit
        // far enough out that the probe just costs a Jolt mutex with
        // nothing in range to clip against. Skips ~half the raycasts.
        if (spawn_dist < 0.08f) {
            auto srh = physics_->raycast(pos, dir, spawn_dist * 1.2f);
            if (srh.hit && srh.distance < spawn_dist) {
                spawn_dist = std::max(0.002f, srh.distance * 0.5f);
            }
        }
        glm::vec3 spawn = pos + dir * spawn_dist;

        // Low restitution: sparks land with a small hop and stop, instead
        // of bouncing all over the room. Friction also bumped a little so
        // they don't slide on the floor.
        uint32_t id = physics_->add_dynamic_sphere(
            spawn, kParticleColRad, vel, /*mass*/ 0.02f,
            /*restitution*/ 0.20f, /*friction*/ 0.45f);
        if (id == 0) continue;

        Particle pa{};
        pa.body_id = id;
        pa.jolt_handle = physics_->handle_of(id);
        float ttl_jitter = frand_range(spawn_rng_state_, 0.75f, 1.25f);
        pa.ttl_max = kParticleTtl * ttl_jitter;
        pa.ttl = pa.ttl_max;
        pa.vis_radius = kParticleVisRad;
        pa.vis_base_half = kParticleVisBase;
        particles_.push_back(pa);
    }
}

// Projected burn decals (fx_decal.frag), drawn in the FX pass over the lit
// scene: a box volume per decal; the shader projects the mark onto the
// scene depth inside it. Caller has the FX render pass open, the scene
// descriptor set bound and the cube mesh is bound here.
void VulkanEngine::draw_decals(VkCommandBuffer cmd, const glm::mat4& vp, const glm::mat4& inv_vp) {
    if (decals_.empty() || !fx_->decal_pipeline) return;
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &off);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_->decal_pipeline);
    // Spawn order = draw order: a newer burn darkens / glows over older ones.
    for (const auto& d : decals_) {
        const float life = 1.0f - (d.age / d.ttl);
        if (life <= 0.0f) continue;
        // (a mark on the still world is a deferred decal once its glow has gone - ground_fx.cpp
        //  gfx_decals_frame, kind "scorch"; here only its first second, and marks on moving bodies)
        //  (or the GPU decal store's - gpu_decals.cpp)
        if ((rt_.ground_decals || gpu_decals_on()) && d.parent_body_id == 0 && d.age > 1.0f) continue;

        glm::vec3 world_pos    = d.pos;
        glm::vec3 world_normal = d.normal;
        if (d.parent_body_id != 0) {
            // Parented to a dyn body: the decal travels with the crate.
            glm::mat4 body_world;
            if (!physics_->get_body_world_matrix_h(d.parent_handle, body_world)) continue;
            world_pos    = glm::vec3(body_world * glm::vec4(d.pos, 1.0f));
            world_normal = glm::vec3(body_world * glm::vec4(d.normal, 0.0f));
        }
        const float nl = glm::length(world_normal);
        if (nl < 1e-5f) continue;
        const glm::vec3 n = world_normal / nl;
        // Per-decal seed from its (frame-stable) stored position; also
        // spins the tangent so no two marks share an orientation.
        const float seed = glm::fract(std::sin(glm::dot(d.pos, glm::vec3(12.9898f, 78.233f, 37.719f))) * 43758.5453f);
        const glm::vec3 ref = std::abs(n.y) < 0.95f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        glm::vec3 x = glm::normalize(glm::cross(ref, n));
        const glm::vec3 z0 = glm::cross(n, x);
        const float ang = seed * 6.2831853f;
        x = glm::normalize(x * std::cos(ang) + z0 * std::sin(ang));
        const glm::vec3 z = glm::cross(n, x);

        const float radius = d.size * 1.6f;          // soot halo reaches past the old disc
        const float half_depth = 0.14f;              // wraps over relief / corners this deep
        glm::mat4 model(1.0f);
        model[0] = glm::vec4(x * (2.0f * radius), 0.0f);
        model[1] = glm::vec4(n * (2.0f * half_depth), 0.0f);
        model[2] = glm::vec4(z * (2.0f * radius), 0.0f);
        model[3] = glm::vec4(world_pos, 1.0f);
        PushConstants pc{};
        pc.mvp = vp * model;
        pc.model = model;
        pc.prev_mvp = inv_vp;
        pc.color    = glm::vec4(world_pos, radius);
        pc.emissive = glm::vec4(n, life);
        pc.tex_params = glm::vec4(x, seed);
        pc.grass_params = glm::vec4(d.age, half_depth, 0.0f, 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    }
}

void VulkanEngine::draw_spark_trails(VkCommandBuffer cmd, const glm::mat4& vp) {
    if (!physics_) return;

    auto draw_segment = [&](glm::vec3 a, glm::vec3 b, float radius,
                            const glm::vec3& emissive) {
        glm::vec3 mid = (a + b) * 0.5f;
        glm::vec3 d = b - a;
        float len = glm::length(d);
        if (len < 1e-4f) return;
        glm::vec3 dir = d / len;
        glm::mat4 model = align_local_y_to(mid, dir) *
                          glm::scale(glm::mat4(1.0f),
                                     glm::vec3(radius, len * 0.5f, radius));
        PushConstants pc{};
        pc.mvp = vp * model;
        pc.model = model;
        // Spark trails are sub-pixel emissive cylinders — zero-motion approx.
        pc.prev_mvp = pc.mvp;
        pc.color = glm::vec4(glm::min(emissive, glm::vec3(1.0f)), 1.0f);
        pc.emissive = glm::vec4(emissive, 1.0f);    // full_emissive
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cylinder_mesh_.index_count, 1, 0, 0, 0);
    };

    for (auto& pa : particles_) {
        // Reuse the world matrix update_particles already cached this frame.
        // Falling back to a Jolt query here would re-acquire the body mutex
        // for every particle every frame — the dominant CPU cost when sparks
        // are dense.
        if (!pa.valid_world) continue;
        glm::vec3 pos(pa.world[3]);

        // Push current position into the history ring (newest at end).
        if (pa.trail_count < kSparkTrailLen) {
            pa.trail[pa.trail_count++] = pos;
        } else {
            for (int i = 0; i < kSparkTrailLen - 1; ++i) {
                pa.trail[i] = pa.trail[i + 1];
            }
            pa.trail[kSparkTrailLen - 1] = pos;
        }

        if (pa.trail_count < 2) continue;
        const float life_t = pa.ttl_max > 0.0f ? (pa.ttl / pa.ttl_max) : 0.0f;
        const float thin_factor = 0.7f;
        const float spark_bloom = std::max(0.0f, rt_.spark_bloom);
        // Scale visual radius by sqrt(spark_bloom). Bloom halo width is
        // limited by source spatial footprint — a 1-pixel emissive vanishes
        // by mip 2, so cranking emissive alone only brightens the center,
        // never widens the halo. Growing the cylinder gives the bloom
        // prefilter a 4–6 px source at high settings, which survives 3–4
        // mip levels and produces the wide soft glow the user expected.
        // sqrt keeps the slider feel linear (5x bloom ≈ 2.2x width).
        const float radius = pa.vis_radius * thin_factor *
                             std::max(1.0f, std::sqrt(spark_bloom));

        for (int i = 0; i < pa.trail_count - 1; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(kSparkTrailLen - 1);
            float temp = std::max(0.0f, life_t * (0.30f + 0.70f * u));
            glm::vec3 emi = spark_blackbody(temp) * spark_bloom;
            draw_segment(pa.trail[i], pa.trail[i + 1], radius, emi);
        }
    }
}

void VulkanEngine::draw_tracers(VkCommandBuffer cmd, const glm::mat4& vp) {
    // Caller binds the cylinder mesh. Newest segments (age ~0) sit right
    // behind the bullet: full radius, hot emissive. Older ones thin out
    // and dim with fade^2 — the ribbon reads as motion blur of a fast
    // glowing bolt rather than a persistent laser wall. Bloom picks the
    // HDR emissive up for the halo.
    // (THE WIDTH BY THE DISTANCE OF EACH PIECE - beam_pieces.h: one width from the segment's middle made a long
    //  beam metres wide where it passed the camera, an almost screen-wide streak; the part nearer than 0.12 m in
    //  front of the camera is cut away, and a laser's beam comes up over its first 0.3 m from the muzzle)
    const glm::vec3 cam(current_frame_view_.inv_view[3]);
    const glm::vec3 cam_fwd = -glm::normalize(glm::vec3(current_frame_view_.inv_view[2]));
    const float px_ang = 1.678f / std::max(1.0f, static_cast<float>(render_extent_.height));
    for (const auto& t : tracer_segs_) {
        float fade = 1.0f - t.age / (t.beam ? kBeamFade : kTracerFade);      // (a laser's beam fades a little slower)
        if (fade <= 0.0f) continue;
        beam_pieces(t.a, t.b, cam, cam_fwd, 0.12f, [&](glm::vec3 p0, glm::vec3 p1, float s0, float s1) {
            glm::vec3 d = p1 - p0;
            float len = glm::length(d);
            if (len < 1e-4f) return;
            glm::vec3 dir = d / len;
            glm::vec3 mid = (p0 + p1) * 0.5f;
            // Thin (2.5 mm) fading streak, floored to ~0.5 px so a distant trail does not alias into dashes
            // (80 deg FOV), and never wider than ~4 px where it passes close to the camera.
            const float dnear = std::min(glm::distance(p0, cam), glm::distance(p1, cam));
            float radius = std::max(0.0025f * (0.40f + 0.60f * fade), dnear * px_ang * 0.5f);
            radius = std::min(radius, std::max(dnear, 0.01f) * px_ang * 2.0f);
            const float start = t.beam ? glm::smoothstep(0.0f, 0.3f, 0.5f * (s0 + s1)) : 1.0f;
            if (start <= 0.01f) return;
            // +2 cm half-length overlap hides the joints between segments.
            glm::mat4 model = align_local_y_to(mid, dir) *
                              glm::scale(glm::mat4(1.0f),
                                         glm::vec3(radius, len * 0.5f + std::min(0.02f, 0.1f * len),
                                                   radius));
            // Matches the projectile's red-magenta core, boosted at the
            // head so the trail flashes and vanishes. Kept moderate — the
            // bloom halo widens with brightness and would fatten the thin
            // cylinder right back up.
            glm::vec3 emi = glm::vec3(2.6f, 0.45f, 2.0f) * (fade * fade * 1.8f * start);
            PushConstants pc{};
            pc.mvp = vp * model;
            pc.model = model;
            pc.prev_mvp = pc.mvp;
            pc.color = glm::vec4(glm::min(emi, glm::vec3(1.0f)), 1.0f);
            pc.emissive = glm::vec4(emi, 1.0f);    // .a > 0 → unlit emissive
            vkCmdPushConstants(cmd, pipeline_layout_,
                               kPushConstantStages,
                               0, sizeof(PushConstants), &pc);
            vkCmdDrawIndexed(cmd, cylinder_mesh_.index_count, 1, 0, 0, 0);
        });
    }
}

void VulkanEngine::draw_shadow_debug(VkCommandBuffer cmd, const glm::mat4& vp) {
    if (!rt_.shadow_debug_overlay) return;

    // Re-use the cylinder mesh as a "line": thin radius, scaled along Y.
    auto draw_line = [&](glm::vec3 a, glm::vec3 b, glm::vec3 emissive,
                          float radius = 0.06f) {
        glm::vec3 mid = (a + b) * 0.5f;
        glm::vec3 d = b - a;
        float len = glm::length(d);
        if (len < 1e-3f) return;
        glm::vec3 dir = d / len;
        glm::mat4 model = align_local_y_to(mid, dir) *
                          glm::scale(glm::mat4(1.0f),
                                     glm::vec3(radius, len * 0.5f, radius));
        PushConstants pc{};
        pc.mvp = vp * model;
        pc.model = model;
        pc.prev_mvp = pc.mvp;
        pc.color = glm::vec4(glm::min(emissive, glm::vec3(1.0f)), 1.0f);
        pc.emissive = glm::vec4(emissive, 1.0f);  // .a > 0 → skip lighting in cube.frag
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cylinder_mesh_.index_count, 1, 0, 0, 0);
    };

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cylinder_mesh_.vertex_buffer, &off);
    vkCmdBindIndexBuffer(cmd, cylinder_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);

    // -------- Shadow ortho frustum (8 corners → 12 edges) --------
    // Recover world-space corners by inverting light_vp and projecting
    // the 8 NDC cube corners. Vulkan NDC: x,y ∈ [-1, 1], z ∈ [0, 1].
    glm::mat4 inv_light = glm::inverse(sun_->shadow_light_vp);
    glm::vec3 corners[8];
    int idx = 0;
    for (int z = 0; z <= 1; ++z) {
        for (int y = -1; y <= 1; y += 2) {
            for (int x = -1; x <= 1; x += 2) {
                glm::vec4 c = inv_light * glm::vec4(static_cast<float>(x),
                                                     static_cast<float>(y),
                                                     static_cast<float>(z),
                                                     1.0f);
                corners[idx++] = glm::vec3(c) / c.w;
            }
        }
    }
    // Edge index pairs for a [-1,1]³ cube ordered (x_low/high, y_low/high,
    // z_low/high): bottom 4, top 4, vertical 4.
    const int kEdges[12][2] = {
        {0,1}, {1,3}, {3,2}, {2,0},   // near plane (z=0)
        {4,5}, {5,7}, {7,6}, {6,4},   // far plane (z=1)
        {0,4}, {1,5}, {2,6}, {3,7},   // connecting verticals
    };
    const glm::vec3 kFrustumColor(2.0f, 2.0f, 0.0f);  // bright yellow
    for (const auto& e : kEdges) {
        draw_line(corners[e[0]], corners[e[1]], kFrustumColor, 0.08f);
    }

    // -------- Cross-fade boundary circle (bake / shadow-map seam) ----
    // Approximate the smoothstep boundary as a horizontal circle around
    // the player at height = camera Y, radius = shadow_map_world_half.
    // Visualises where grass switches from shadow map → bake.
    glm::vec3 cam = player_.eye_position();
    const float kBoundaryR = std::max(rt_.shadow_map_world_half, 30.0f);
    const int kSegs = 48;
    const glm::vec3 kBoundaryColor(0.4f, 0.4f, 3.0f);  // bright blue
    glm::vec3 prev = cam + glm::vec3(kBoundaryR, 0.0f, 0.0f);
    for (int i = 1; i <= kSegs; ++i) {
        float a = (static_cast<float>(i) / kSegs) * 6.2831853f;
        glm::vec3 cur = cam + glm::vec3(std::cos(a) * kBoundaryR,
                                          0.0f,
                                          std::sin(a) * kBoundaryR);
        draw_line(prev, cur, kBoundaryColor, 0.10f);
        prev = cur;
    }

    // -------- Sun direction line (shadow camera "look") --------------
    // Anchor at the player; length matches the light eye distance.
    float p_rad = glm::radians(rt_.sun_pitch_deg);
    float y_rad = glm::radians(rt_.sun_yaw_deg);
    glm::vec3 sun_dir = glm::normalize(glm::vec3(
        std::sin(y_rad) * std::cos(p_rad), std::sin(p_rad),
        std::cos(y_rad) * std::cos(p_rad)));
    draw_line(cam, cam + sun_dir * 20.0f,
              glm::vec3(3.0f, 1.5f, 0.0f),  // orange — sunwards
              0.12f);

    // -------- Heightmap bake world bounds (outermost reach) ----------
    // The bake covers [-side/2, +side/2] in X and Z. Drawn as a light
    // grey square at terrain Y so the user can see how far the bake
    // extends compared to the shadow map.
    if (terrain_data_.dim > 0) {
        float side = static_cast<float>(terrain_data_.dim) * terrain_data_.cell;
        float h = 0.5f;
        glm::vec3 a(-side * 0.5f, h, -side * 0.5f);
        glm::vec3 b( side * 0.5f, h, -side * 0.5f);
        glm::vec3 c( side * 0.5f, h,  side * 0.5f);
        glm::vec3 d(-side * 0.5f, h,  side * 0.5f);
        const glm::vec3 kBakeColor(1.5f, 1.5f, 1.5f);
        draw_line(a, b, kBakeColor, 0.15f);
        draw_line(b, c, kBakeColor, 0.15f);
        draw_line(c, d, kBakeColor, 0.15f);
        draw_line(d, a, kBakeColor, 0.15f);
    }
}

void VulkanEngine::spawn_impact_decal(glm::vec3 hit_pos, glm::vec3 incoming_dir, const glm::vec3* surface_n) {
    if (!physics_) return;
    glm::vec3 dir = glm::length(incoming_dir) > 1e-3f
                        ? glm::normalize(incoming_dir)
                        : glm::vec3(0, 0, 1);
    // Cast from 5 m behind hit_pos along the incoming direction, with
    // a 20 m total ray length. The OLD numbers (0.5 m back, 1 m total)
    // were just enough for genuine close-range hits, but after the
    // dir_change threshold was relaxed for laser bullets, "impact" can
    // trip mid-flight from a gravity arc — hit_pos is in mid-air,
    // 1 m ray finds nothing nearby, and the fallback dropped a decal
    // straight at the in-air hit_pos (the floating-decal bug).
    glm::vec3 from = hit_pos - dir * 5.0f;
    auto rh = physics_->raycast(from, dir, 20.0f);
    // Fallback layer 1: vertical probes (catches near-corner impacts
    // where the incoming-dir ray traces along a wall and misses).
    if (!rh.hit) {
        rh = physics_->raycast(hit_pos + glm::vec3(0, 0.5f, 0),
                                glm::vec3(0, -1, 0), 10.0f);
    }
    if (!rh.hit) {
        rh = physics_->raycast(hit_pos - glm::vec3(0, 0.5f, 0),
                                glm::vec3(0, 1, 0), 10.0f);
    }
    // Fallback layer 2: short backwards probe along -dir from hit_pos
    // (the bullet's CCD resolution can leave hit_pos slightly INSIDE
    // the wall, so the forward probe from −5 m exits-then-re-enters
    // and misses the front face). Trace backward from just inside the
    // bullet's stopped position.
    if (!rh.hit) {
        rh = physics_->raycast(hit_pos + dir * 0.3f, -dir, 1.0f);
    }
    // Last-resort synthetic decal at the bullet's stop position. The
    // bullet really did hit something (was_impact was set), so showing
    // a faint scorch where it stopped is preferable to silently swallowing
    // the shot. Synthetic normal = -dir (faces the shooter); a real
    // surface normal would be better but is unrecoverable here.
    glm::vec3 normal;
    glm::vec3 pos;
    if (rh.hit) {
        normal = rh.normal;
        pos    = rh.position;
    } else {
        normal = -dir;
        pos    = hit_pos;
    }
    // (the analytic ground beyond the physics' reach gives its own normal: combat's bolt loop)
    if (surface_n) { normal = *surface_n; pos = hit_pos; rh.hit = false; }
    pos += normal * 0.02f;     // anti-z-fight skin (2 cm — 5 mm wasn't enough
                                // on textured walls; the disc dropped behind
                                // the bumpy triplanar bricks at glancing angles)

    Decal d{};
    // 20-35 cm — even after the 4→10 cm bump the user couldn't see decals
    // on the brick wall (the brick triplanar pattern is busy enough that a
    // small mid-grey disc just blends in). 20-35 cm reads as a real impact.
    d.size = frand_range(spawn_rng_state_, 0.20f, 0.35f);
    d.ttl  = kDecalTtl;
    if (rh.hit && rh.dynamic && rh.body_id != 0) {
        // Hit a dyn box — parent the decal to it. Store pos/normal in
        // the body's LOCAL frame so render-time multiplies by current
        // world transform and the decal moves with the crate.
        glm::mat4 body_world;
        if (physics_->get_body_world_matrix(rh.body_id, body_world)) {
            glm::mat4 inv = glm::inverse(body_world);
            d.pos      = glm::vec3(inv * glm::vec4(pos, 1.0f));
            d.normal   = glm::vec3(inv * glm::vec4(normal, 0.0f));
            d.parent_body_id = rh.body_id;
            d.parent_handle  = physics_->handle_of(rh.body_id);
        } else {
            d.pos = pos; d.normal = normal;
        }
    } else {
        d.pos    = pos;
        d.normal = normal;
    }
    decals_.push_back(d);
    // The mark on the still world in the GPU decal store (gpu_decals.cpp): soot and a hole, from
    // half a second on (the FX pass draws the fresh glow - draw_decals), fading over the last quarter.
    if (d.parent_body_id == 0 && gpu_decals_on()) {
        const float nl = glm::length(d.normal);
        if (nl > 1e-5f) {
            const glm::vec3 n = d.normal / nl;
            const glm::vec3 ref = std::abs(n.y) < 0.95f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
            const glm::vec3 x = glm::normalize(glm::cross(ref, n)), z = glm::cross(n, x);
            const float rad = d.size * 1.6f;
            GpuDecalSpec s;
            s.c = d.pos; s.ax = x * rad; s.ay = n * 0.14f; s.az = z * rad;
            s.look = 8;                                  // scorch (decal_looks.glsl)
            s.flags = 1u | 4u;                           // colour, roughness
            s.ratio = 0.6f; s.seed = std::fmod(std::abs(d.pos.x * 12.9898f + d.pos.y * 78.233f + d.pos.z * 37.719f), 1.0f);
            s.delay = 0.5f; s.fade_in = 0.5f; s.life = d.ttl - 0.5f; s.fade_out = 0.25f * d.ttl;
            gpu_decal_add(s);
            s.look = 9;                                  // the hole
            s.ax = x * (rad * 0.18f); s.ay = n * 0.08f; s.az = z * (rad * 0.18f);
            s.ratio = 1.0f; s.seed = 0.5f; s.fade_in = 0.0f;
            gpu_decal_add(s);
        }
    }
    // Single-range erase. Each `erase(begin())` is O(N) — over multiple
    // calls in a burst that's O(excess × N). Erasing the front range in
    // one call collapses to a single shift.
    if (static_cast<int>(decals_.size()) > kMaxDecals) {
        int excess = static_cast<int>(decals_.size()) - kMaxDecals;
        decals_.erase(decals_.begin(), decals_.begin() + excess);
    }
}

void VulkanEngine::update_decals(float dt) {
    for (auto& d : decals_) d.age += dt;
    // Drop expired decals + decals whose parent body has been removed
    // (FIFO eviction of the dyn prop they were stuck to).
    decals_.erase(
        std::remove_if(decals_.begin(), decals_.end(),
                        [this](const Decal& d) {
                            if (d.age >= d.ttl) return true;
                            if (d.parent_body_id != 0 && physics_) {
                                glm::mat4 m;
                                if (!physics_->get_body_world_matrix_h(d.parent_handle, m)) {
                                    return true;
                                }
                            }
                            return false;
                        }),
        decals_.end());
}

void VulkanEngine::update_particles(float dt) {
    if (!physics_) return;
    for (auto it = particles_.begin(); it != particles_.end(); ) {
        it->ttl -= dt;
        bool drop = it->ttl <= 0.0f;
        // Cache the body's world matrix once per frame. rebuild_tlas (now
        // skips particles for TLAS) and draw_spark_trails both read from
        // it->world afterward instead of re-querying Jolt — saves two body-
        // mutex locks per particle per frame.
        it->valid_world = false;
        if (!drop) {
            if (!physics_->get_body_world_matrix_h(it->jolt_handle, it->world)) {
                drop = true;
            } else if (it->world[3].y < -100.0f) {
                drop = true;
            } else {
                it->valid_world = true;
            }
        }
        if (drop) {
            physics_->remove_body(it->body_id);
            it = particles_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace vibe
