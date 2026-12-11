// LAN multiplayer, game side: feeds the local player into the net session
// (engine/net/net.h), poses and draws the other players, replays their
// shots, decides hits for the local player's shots, health and respawn.
//
// Other players use the same soldier + pose solver as the local body
// (player_body.cpp): for each of them the solver is run with THEIR state
// swapped in, writing into their own vertex buffer.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/vk_engine/state/jeep.h"      // (the cars' keys: a passenger's car by its key)
#include "engine/vk_engine/state/people.h"    // (a player on a MetaHuman body: kBuildMh)
#include "engine/net/net.h"
#include "engine/net/net_anim.h"
#include "engine/net/join_state.h"
#include "anim/anim_lod.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/cpu_prof.h"
#include "engine/log.h"
#include "anim/limb_guard.h"

#include <imgui.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include "engine/vk_engine/player/seat_body.h"
#include "engine/vk_engine/state/player_seat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace vibe {

namespace {
constexpr float kHitDamage = 20.0f;

}  // namespace

void VulkanEngine::mp_init() {
    // Off for automated runs (--frames / screenshots) unless VIBE_NET=1, and with VIBE_NO_NET.
    const bool automated = opts_.max_frames > 0 || !opts_.screenshot_path.empty();
    if (std::getenv("VIBE_NO_NET") || (automated && !std::getenv("VIBE_NET"))) return;
    const char* cn = std::getenv("COMPUTERNAME");
    net_ = new net::Session();
    if (!net_->start(cn && *cn ? cn : "player")) { delete net_; net_ = nullptr; return; }
    mp_->spawn = player_.position;
    mp_->health = 100.0f;
}

void VulkanEngine::mp_shutdown() {
    if (net_) { net_->stop(); delete net_; net_ = nullptr; }
    for (auto& a : mp_->avatars) {
        a.animator.reset();
        a.id = 0;
    }
}

void VulkanEngine::mp_feed(const std::string& line) {
    mp_->feed.push_back({ line, 6.0f });
    if (mp_->feed.size() > 5) mp_->feed.erase(mp_->feed.begin());
    log::infof("[net] %s", line.c_str());
}

// Once per frame, after the local body was posed (frame.cpp).
void VulkanEngine::mp_update(float dt) {
    net_audit(dt);                     // (VIBE_LOG_NET: net_audit.cpp)
    if (!net_) return;
    dt = glm::clamp(dt, 0.0f, 0.1f);
    // (the session's craters - server_world.cpp: what a late joiner is told; one that another machine dug is
    //  dug here when this eye comes near, one a frame)
    {
        std::vector<uint8_t> j;
        while (net_->take_join_state(j)) {
            const size_t used = srv_join_take(j.data(), j.size());
            join_state::Extra x;      // (what else the session changed for good: engine/net/join_state.h)
            if (used > 0 && join_state::read(j.data() + used, j.size() - used, x)) { rbreak_join_apply(x); air_join_apply(x); }
            else if (used > 0) log::warnf("[net] joined late: the rest of the host's word (%zu bytes) not understood", j.size() - used);
        }
        glm::vec3 cp; float cs = 0.0f;
        if (globe::current().home && srv_crater_due(player_.eye_position(), cp, cs)) make_crater(cp, cs);
    }
    net::PlayerState ls{};
    ls.px = player_.position.x; ls.py = player_.position.y; ls.pz = player_.position.z;
    ls.vx = player_.velocity.x; ls.vy = player_.velocity.y; ls.vz = player_.velocity.z;
    ls.yaw = player_.yaw; ls.pitch = player_.pitch; ls.crouch = player_.crouch_factor;
    tps_net_aim(ls.yaw, ls.pitch);          // (third person: the body's own aim - toward what the crosshair is on - not the camera's; tps.cpp)
    // A respawn is told as such (one state long), so nobody slides the body across the map.
    // (held for a moment: states go out 30 times a second, this runs every frame)
    if (glm::length(player_.position - mp_->last_sent_pos) > net::kTeleportDistance + 0.1f * glm::length(player_.velocity)) mp_->teleport_hold = 0.12f;
    mp_->last_sent_pos = player_.position;
    const bool jumped = mp_->teleport_hold > 0.0f;
    mp_->teleport_hold = std::max(0.0f, mp_->teleport_hold - dt);
    ls.flags = uint8_t((player_.on_ground ? net::kFlagGround : 0) | (player_swimming_ ? net::kFlagSwim : 0) | (flashlight_on_ ? net::kFlagTorch : 0) |
                       (body_reload_left_ > 0.0f ? net::kFlagReload : 0) | (body_aim_ ? net::kFlagAim : 0) | (jumped ? net::kFlagTeleport : 0) | (sleep_flag() ? net::kFlagSleep : 0));
    ls.health = uint8_t(glm::clamp(mp_->health, 0.0f, 100.0f));
    // (the two low bits: what is held. Above them: the car this player rides in beside its
    //  driver, + 1 - so the others seat them there. No room of its own in the packed state.)
    ls.weapon = uint8_t((holstered_ ? 3 : (weapon_ & 3)) | ((jeep_ride_ >= 0 ? jeep_ride_ + 1 : 0) << 2));
    ls.ride_key = jeep_ride_ >= 0 && size_t(jeep_ride_) < jeep_all_.size() ? jeep_all_[size_t(jeep_ride_)]->net_key : 0;      // (protocol 37: which car, by its key - the number above is only a hint)
    // The movement keys: what this player wants, so others can predict starts, stops and turns as the controller will make them.
    ls.move = net::move_bits(last_pin_);
    ls.shot_seq = uint16_t(body_shot_seq_);
    ls.lean = uint8_t(std::lround(glm::clamp(jeep_ride_ >= 0 ? ride_lean_ : 0.0f, 0.0f, 1.0f) * 255.0f));      // (a passenger leaning out: car_entry.cpp)
    ls.body = uint8_t(player_build_ >= kBuildMh && people_ ? (people_->mh_rig[player_build_ - kBuildMh].female ? 2 : 1) : 0);      // (protocol 48: who this player is drawn as - settings player_mh)
    ls.outfit = uint8_t(std::min(player_outfit_now(), 7));      // (protocol 54: which of his identity's outfits he wears - player_outfit_set, a story's `outfit`)
    seat_net(ls);                           // (protocol 53: on a seat - player/seat.cpp)
    // VIBE_LOG_CAR_TRUTH=1: where this player on foot IS, every frame, on the PC's steady clock (the receiver: SH lines)
    if (static const bool tr = std::getenv("VIBE_LOG_CAR_TRUTH") != nullptr; tr && jeep_ride_ < 0 && !(jeep_ && jeep_->driving)) {      // where this player on foot is, every frame (tools/dev/car_truth.pl, as "car" 900)
        const double wall = (frame_clock_s_ > 0.0 ? frame_clock_s_ : glfwGetTime()) * 1000.0 + (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count() - glfwGetTime() * 1000.0);
        log::infof("[cartruth] TX %.3f 900 %.3f %.3f %.3f %.2f", wall, double(ls.px), double(ls.py), double(ls.pz), double(std::hypot(ls.vx, ls.vz)));
    }
// The clock is the one the frame's time step was measured with, read at the same moment -
    // not the time it happens to be when this line runs. What is sent is where things are
    // at the frame's time, and others are drawn where they were at a time that advances by
    // exactly this frame's step: a few milliseconds of difference, changing from frame to
    // frame, moved a car at 100 km/h back and forth by 6 - 13 cm on the other screen.
    net_->update(frame_clock_s_ > 0.0 ? frame_clock_s_ : glfwGetTime(), ls);
    jeep_net_receive(dt);              // (and the others' are put where they are now)

    for (auto& f : mp_->feed) f.ttl -= dt;
    mp_->feed.erase(std::remove_if(mp_->feed.begin(), mp_->feed.end(), [](const MpFeed& f) { return f.ttl <= 0.0f; }), mp_->feed.end());
    mp_->hurt = std::max(0.0f, mp_->hurt - dt * 2.5f);

    // VIBE_TEST_WX=<seconds>:<type>: pick that weather type after that many seconds (sync tests).
    if (static const char* tw = std::getenv("VIBE_TEST_WX"); tw) {
        static bool done = false;
        float at = 0.0f; int ty = 0, se = -1;
        if (!done && std::sscanf(tw, "%f:%d:%d", &at, &ty, &se) >= 2 && glfwGetTime() > double(at)) {
            done = true; rt_.weather_enabled = true; rt_.weather_preset = ty;
            if (se >= 0) rt_.season = se;            // VIBE_TEST_WX=<seconds>:<type>:<season>
        }
    }
    mp_sync_world(dt);

    // ---- events ----
    // (the diner's jukebox: the host says every 8 s which record began when - station_detail.cpp)
    if (net_->role() == net::Role::Host) {
        static float juke_t = 0.0f;
        if ((juke_t += dt) >= 8.0f) {
            juke_t = 0.0f;
            uint32_t start = 0; int rec = 0;
            juke_now(start, rec);
            net::Event e{}; e.kind = net::Event::Juke; e.from = net_->id(); e.to = start; e.v = float(rec);
            net_->send_event(e);
        }
    }
    for (const net::Event& e : net_->take_events()) {
        if (e.kind == net::Event::Fire) {
            const glm::vec3 o(e.a[0], e.a[1], e.a[2]), d(e.b[0], e.b[1], e.b[2]);
            mp_->remote_shot = true;
            for (const auto& a : mp_->avatars) if (a.id == e.from && a.animator) shot_weapon_offset_ = &a.fire_offset;
            const bool rifle = e.v > 0.5f;                  // (Fire: v = 1 for the rifle, 0 for the laser)
            fire_projectile(o, d, rifle);
            shot_weapon_offset_ = nullptr;
            mp_->remote_shot = false;
            if (audio_) { if (rifle) play_rifle_shot(o, false); else world_sound_->play_at(ClipID::Laser, o, 0.8f); }      // (the rifle: a machine gun, combat.cpp)
            for (auto& a : mp_->avatars) if (a.id == e.from) { a.recoil_t = kRecoilDuration; a.muzzle_t = kMuzzleFlashDuration; a.combat_t = 0.0f; }
            wanted_shot(e.from, o, d);                      // (WANTED: the host counts a client's shot near people - wanted_world.cpp)
        } else if (e.kind == net::Event::NpcFire || e.kind == net::Event::Wanted) {
            wanted_event(e);                                // (WANTED: an armed NPC's shot, a level - the host's word: wanted_world.cpp)
        } else if (e.kind == net::Event::PropBreak) {
            rbreak_told(e.to, e.a, e.b, e.v, e.from);           // (a sign, a lamp, a post fell on another machine: roadside_break.cpp)
        } else if (e.kind == net::Event::Juke) {
            if (e.from != net_->id() && e.v >= 0.0f && e.v < 64.0f) juke_told(e.to, int(e.v));
        } else if (e.kind == net::Event::Door) {
            if (net_->role() == net::Role::Host) { const int k = e.to < 0x10000u ? srv_world().door_of(uint16_t(e.to)) : -1; if (k >= 0) srv().use_door(size_t(k)); }       // (a client pressed the key at a door: doors.cpp - by its key)
        } else if (e.kind == net::Event::SharkHit) {
            if (net_->role() == net::Role::Host && e.v > 0.0f && e.v <= 60.0f) sharks_hit_told(e.to, glm::vec3(e.a[0], e.a[1], e.a[2]), e.v);
        } else if (e.kind == net::Event::Crater) {
            // (another machine dug a hole: it is dug here when this eye comes near - server_world.cpp)
            if (e.from != net_->id()) srv_crater_told(glm::vec3(e.a[0], e.a[1], e.a[2]), e.v);
        } else if (e.kind == net::Event::Air) {
            if (e.from != net_->id()) air_net_event(e);        // (the aircraft players fly: weapons, flares, missiles, damage - air_combat.cpp)
        } else if (e.kind == net::Event::Hit) {
            // (where and from where they were hit: the push their body gets if this kills them)
            for (auto& a : mp_->avatars)
                if (a.id == e.to) {
                    a.hit_pos = glm::vec3(e.a[0], e.a[1], e.a[2]); a.hit_dir = glm::vec3(e.b[0], e.b[1], e.b[2]);
                    a.hit_power = e.v / kHitDamage; a.hit_age = 0.0f;
                    ++a.hit_seq;
                }
            if (e.to == net_->id() && mp_->health > 0.0f) {
                mp_->health -= e.v;
                ++body_hit_seq_;
                body_hit_dir_ = glm::vec3(e.b[0], e.b[1], e.b[2]);
                mp_->hurt = 1.0f;
                if (audio_) audio_->play_local(ClipID::Impact, 0.8f);
                if (mp_->health <= 0.0f) {
                    net::Event d{}; d.kind = net::Event::Death; d.from = net_->id(); d.to = e.from;
                    net_->send_event(d);
                    mp_feed(net_->name_of(e.from) + " killed " + net_->name_of(net_->id()));
                    // (killed at the wheel: out of the car first - it stays where it is, on its
                    //  wheels with the handbrake on; the view no longer follows it - jeep.cpp)
                    if (jeep_driving() || car_entry_busy()) jeep_use(true);
                    if (jeep_ride_ >= 0) jeep_use(true);
                    // Respawn where this session started.
                    player_.position = mp_->spawn;
                    player_.velocity = glm::vec3(0.0f);
                    // (and nothing of the life before carried over: the view no longer blends from
                    //  the death spot for a frame, no flying, crouching, step smoothing or reload)
                    prev_player_position_ = player_.position;
                    player_.crouch_factor = 0.0f;
                    player_.step_smooth_offset = 0.0f; player_.step_smooth_vel = 0.0f; player_.step_smooth_prev = 0.0f;
                    player_.on_ground = false;
                    fly_mode_ = false;
                    body_reload_left_ = 0.0f;
                    mp_->health = 100.0f;
                    wanted_died(net_->id());                // (WANTED: death clears the stars)
                }
            }
        } else if (e.kind == net::Event::Airstrike) {
            spawn_airstrike(glm::vec3(e.a[0], e.a[1], e.a[2]), glm::normalize(glm::vec3(e.b[0], e.b[1], e.b[2]) + glm::vec3(1e-5f, 0.0f, 0.0f)), true);
            mp_feed(net_->name_of(e.from) + " called an airstrike");
        } else if (e.kind == net::Event::Death) {
            for (auto& a : mp_->avatars) if (a.id == e.from) a.die = true;      // their body falls where it is (ragdoll.cpp)
            wanted_died(e.from);                            // (WANTED: the host clears his stars)
            if (e.to == net_->id()) ++mp_->kills;
            mp_feed(net_->name_of(e.to) + " killed " + net_->name_of(e.from));
        } else if (e.kind == net::Event::CarEntry) {
            car_entry_event(e);                            // another player begins to get into or out of a car (car_entry.cpp)
        } else if (e.kind == net::Event::CarImpact) {
            car_impact_event(e);                           // another machine's car struck an NPC car (car_damage.cpp)
        } else if (e.kind == net::Event::CarFx) {
            car_crashfx_event(e);                          // a car's wheel off, pane, fire as its owner tells it (car_crashfx.cpp)
        } else if (e.kind == net::Event::Rocket) {
            rocket_net_event(e);                           // another player's launch (rocket.cpp)
        } else if (e.kind == net::Event::NpcHit || e.kind == net::Event::NpcCarTake || e.kind == net::Event::NpcCarTaken || e.kind == net::Event::NpcCarPush) {
            npc_event(e);
        } else if (e.kind == net::Event::Leave) {
            mp_feed("a player left");
        }
    }

    npc_taken_tick(dt);

    // ---- avatars: one slot per remote player ----
    const auto& players = net_->players();
    for (auto& a : mp_->avatars) {
        bool alive = false;
        for (const auto& p : players) if (p.id == a.id && a.id) alive = true;
        if (!alive) { a.id = 0; a.drawn = false; }
    }
    for (const auto& p : players) {
        if (!p.fresh) continue;
        MpAvatar* av = nullptr;
        for (auto& a : mp_->avatars) if (a.id == p.id) av = &a;
        if (!av) {
            for (auto& a : mp_->avatars) if (!a.id) { av = &a; break; }
            if (!av) continue;
            *av = MpAvatar{};
            av->id = p.id;
            av->fresh_pose = true;
            mp_feed(net_->name_of(p.id) + " joined");
            // (what he has missed: the session's craters - server_world.cpp)
            if (net_->role() == net::Role::Host) {
                std::vector<uint8_t> j; srv_join_bytes(j);
                join_state::Extra x; air_join_collect(x); rbreak_join_collect(x);      // (and what fell, the AA destroyed, the aircraft's damage)
                const size_t told = join_state::write(x, j, j.size() < net::Session::kMaxJoinBytes ? net::Session::kMaxJoinBytes - j.size() : 0);
                if (told < x.props.size()) log::warnf("[net] %zu of %zu fallen roadside things told to the late joiner (the block is full)", told, x.props.size());
                net_->send_join_state(p.id, j.data(), j.size());
            }
        }
        av->st = p.state;
        // (the car they ride in: by its key - net_state.h car_index_for; the sender's number is a hint. No car here
        //  with that key: not seated in another car)
        {
            const int hint = (av->st.weapon >> 2) - 1;
            const int ci = hint < 0 ? -1 : net::car_index_for(av->st.ride_key, hint, int(jeep_all_.size()), [&](int i) { return jeep_all_[size_t(i)]->net_key; });
            av->ride = ci >= 0 ? ci + 1 : 0;
        }
        // VIBE_LOG_CAR_TRUTH=1: where a remote player on foot is SHOWN, every frame (the sender's TX lines: mp_update;
        // tools/dev/car_truth.pl, the player as "car" 900)
        if (static const bool tr = std::getenv("VIBE_LOG_CAR_TRUTH") != nullptr; tr && av->ride == 0) {
            const double wall = frame_clock_s_ * 1000.0 + (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count() - glfwGetTime() * 1000.0);
            log::infof("[cartruth] SH %.3f 900 %.3f %.3f %.3f %.2f 0 0", wall, double(av->st.px), double(av->st.py), double(av->st.pz), double(std::hypot(av->st.vx, av->st.vz)));
        }
        av->st.weapon &= 3;
        av->teleported = av->teleported || p.teleported;
    }

}

// The other players: each has an animator of its own, told what the network says about them
// (interpolated ~100 ms in the past). Their pose is reconstructed here from position, velocity,
// view, movement keys, stance, what they hold and their shot counter - no pose data is received.
// Nothing of the local player's state is involved.
void VulkanEngine::mp_pose_avatars(float dt) {
    if (!net_ || body_bones_.empty() || !anim_set_.ok()) return;
    CPU_SCOPE("remote bodies");
    dt = glm::clamp(dt, 0.0f, 0.1f);
    const glm::vec3 cam = current_frame_view_.eye_pos;
    const float tan_half = current_frame_view_.proj[1][1] != 0.0f ? 1.0f / std::abs(current_frame_view_.proj[1][1]) : 0.7f;
    struct Posed { MpAvatar* a; anim::CharacterAnimationInput in; net::RemoteFrame rf; bool skip; };
    Posed posed[net::kMaxPlayers];
    int n_posed = 0;
    for (auto& a : mp_->avatars) {
        a.drawn = false;
        a.present = false;
        if (!a.id) continue;
        a.present = true;
        a.recoil_t = std::max(0.0f, a.recoil_t - dt);
        a.muzzle_t = std::max(0.0f, a.muzzle_t - dt);
        a.combat_t += dt;
        a.hit_age += dt;
        a.palette_prev = a.fresh_pose ? -1 : a.palette;       // (a pose from nowhere has no motion)
        a.palette = -1;
        if (!a.animator) { a.animator = std::make_unique<anim::CharacterAnimator>(anim_set_); apply_anim_tuning(a.animator->tuning); a.fresh_pose = true; }
        // Killed: for a moment the body still stands where it was hit and buckles (they themselves
        // are at their spawn already); then it is the physics'. Until then it is posed from the
        // state it had, slowing down.
        static const float kDying = std::getenv("VIBE_DYING") ? float(std::atof(std::getenv("VIBE_DYING"))) : 0.38f;
        if (a.die && a.dying_t < 0.0f && kDying > 0.0f && !a.fresh_pose) { a.die = false; a.dying_t = 0.0f; a.dying_st = a.st; }
        if (a.dying_t >= 0.0f) {
            a.dying_t += dt;
            net::PlayerState& d = a.dying_st;
            const float k = std::exp(-dt * 5.0f);
            d.vx *= k; d.vz *= k;
            if (d.flags & net::kFlagGround) d.vy = 0.0f; else d.vy -= game_.gravity * dt;
            d.px += d.vx * dt; d.py += d.vy * dt; d.pz += d.vz * dt;
            d.flags = uint8_t(d.flags & ~(net::kFlagAim | net::kFlagReload | net::kFlagTeleport));
            if (a.dying_t >= kDying) { a.die = true; }                  // hand over below, with this pose
        }
        const bool dying = a.dying_t >= 0.0f;
        const net::PlayerState& s = dying ? a.dying_st : a.st;
        anim::CharacterAnimationInput in;
        net::RemoteFrame rf = net::remote_animation_input(s, in);
        in.body_rest = people_ ? people_->rest_of(player_mh_build(s.body)) : std::span<const glm::vec3>();      // (the gun is held by that body's own arms: character_animator.cpp arms)
        in.sight_aim = true;                // (aiming - the replicated flag - is the shouldered pose, as on their own screen in third person: character_animator.cpp arms)
        if (a.animator) {                   // (... and the same low ready, hip fire, recoil, sight and muzzle as the own third-person body: tps.cpp)
            const bool rifle_held = (s.weapon & 3) == 2;
            held_weapon_def(a.animator->weapon, rifle_held, true);      // (2026-12-10: also the fore-end of the gun they hold - tps.cpp)
        }
        if (dying) in.dying = glm::clamp(a.dying_t / std::max(kDying, 1e-3f), 0.0f, 1.0f);
        // At the wheel of a car: in its seat, hands on the wheel, as the local driver is posed
        // (player_body.cpp). The car is where its own states put it (jeep_net_receive), so the
        // driver and the car cannot come apart; what is sent as this player's position while
        // driving is their camera, behind the car, and is not used.
        a.seated = false;
        // Getting into or out of a car: the same plan as on their machine (car_entry.cpp; Event::CarEntry)
        in.dt = dt;
        if (glm::mat4 m; !dying && car_entry_pose(a.id, in, m)) {
            rf.model = m;
            rf.eye = glm::vec3(m * glm::vec4(0.0f, 1.55f, 0.0f, 1.0f));
            rf.view_inv = m; rf.view_inv[3] = glm::vec4(rf.eye, 1.0f);
            a.seated = true;                               // (nothing in their hands)
            const glm::vec3 mid(m * glm::vec4(0.0f, 0.9f, 0.0f, 1.0f));
            a.st.px = mid.x; a.st.py = mid.y; a.st.pz = mid.z;
        }
        anim::CharacterAnimationInput::SeatExtras seat_more;
        if (glm::mat4 hip; !dying && !a.seated && (jeep_seat_of(a.id, hip, in.seat_hand_l, in.seat_hand_r, in.seat_legs, &seat_more) ||
                                     (a.ride > 0 && ride_seat_pose(a.ride - 1, float(s.lean) / 255.0f, s.yaw, s.pitch, hip, in.seat_hand_l, in.seat_hand_r, in.seat_legs, &seat_more)))) {
            const anim::IAnimationRuntime& art = *anim_set_.runtime;
            const int hj = art.rig()[anim::Role::Hips];
            const glm::vec3 rest = hj >= 0 ? art.skeleton().rest_pos[size_t(hj)] : glm::vec3(0.0f, 0.95f, 0.0f);
            rf.model = net::player_body_frame(hip) * glm::translate(glm::mat4(1.0f), -rest);      // (their smaller body, its hips on the seat)
            const glm::mat4 inv = glm::inverse(rf.model);
            in.take_seat(seat_more, inv);
            in.seat_hand_l = glm::vec3(inv * glm::vec4(in.seat_hand_l, 1.0f));
            in.seat_hand_r = glm::vec3(inv * glm::vec4(in.seat_hand_r, 1.0f));
            in.seated = true;
            rf.eye = glm::vec3(hip * glm::vec4(0.0f, 0.62f, 0.0f, 1.0f));
            rf.view_inv = hip; rf.view_inv[3] = glm::vec4(rf.eye, 1.0f);
            if (a.ride > 0) { const float l = float(s.lean) / 255.0f; ride_lean_layer(a.ride - 1, l, l >= a.lean_last, in); a.lean_last = l; }
            a.seated = true;
            // (where a shot finds them: in the seat)
            const glm::vec3 mid(hip * glm::vec4(0.0f, 0.25f, 0.0f, 1.0f));
            a.st.px = mid.x; a.st.py = mid.y; a.st.pz = mid.z;
            // (a passenger leaned out of the window: the gun in the hands along the aim, drawn; a shot finds the
            //  chest out there - car_entry.cpp ride_seat_pose)
            if (a.ride > 0 && s.lean > 128) {
                const glm::vec3 f(std::sin(s.yaw) * std::cos(s.pitch), std::sin(s.pitch), -std::cos(s.yaw) * std::cos(s.pitch));
                glm::vec3 r = glm::cross(f, glm::vec3(0.0f, 1.0f, 0.0f));
                r = glm::length(r) > 1e-3f ? glm::normalize(r) : glm::vec3(1.0f, 0.0f, 0.0f);
                rf.eye = glm::vec3(hip * glm::vec4(0.0f, 0.70f, 0.0f, 1.0f));
                rf.view_inv = glm::mat4(glm::vec4(r, 0.0f), glm::vec4(glm::cross(r, f), 0.0f), glm::vec4(-f, 0.0f), glm::vec4(rf.eye, 1.0f));
                a.seated = false;
                const glm::vec3 chest(hip * glm::vec4(0.0f, 0.45f, 0.0f, 1.0f));
                a.st.px = chest.x; a.st.py = chest.y; a.st.pz = chest.z;
            }
        }
        // ON A SEAT (protocol 53: state/player_seat.h seat_from_net; player/seat_body.h): sitting down, seated, lying, getting
        // up as on their own machine - here always the clips and the lying pose (remote players are on motion matching)
        if (!dying && !a.seated) {
            const PlayerSeat ps = seat_from_net(s);
            static std::unordered_map<uint32_t, seat_body::Loop> loops;
            if (ps.active) {
                const anim::IAnimationRuntime& srt = *anim_set_.runtime;
                const int shj = srt.rig()[anim::Role::Hips];
                const glm::vec3 hips_rest = shj >= 0 ? srt.skeleton().rest_pos[size_t(shj)] : glm::vec3(0.0f, 0.95f, 0.0f);
                in.dt = dt;
                const seat_body::Result sr = seat_body::apply(ps, srt, hips_rest, loops[a.id], dt, false, rf.model, in);
                if (sr.posed) {
                    in.held = anim::HeldItem::None; in.aiming = false;
                    if (sr.lying) {
                        rf.eye = glm::vec3(sr.lp.hip * glm::vec4(0.0f, 0.62f, 0.0f, 1.0f));
                        rf.view_inv = sr.lp.hip; rf.view_inv[3] = glm::vec4(rf.eye, 1.0f);
                    }
                }
            } else {
                loops.erase(a.id);
            }
        }
        const glm::vec3 eye = rf.eye;
        const glm::mat4 model = rf.model;

        // Level of detail: by size on screen, whether in view, and whether we are fighting them.
        anim::LodInput li;
        li.distance = glm::length(eye - cam);
        li.screen_height = float(swapchain_extent_.height);
        li.tan_half_fov_y = tan_half;
        {
            const glm::vec4 c = current_frame_view_.vp * glm::vec4(eye - glm::vec3(0.0f, 0.7f, 0.0f), 1.0f);
            const float m = 1.25f * c.w + 1.5f;                     // generous: limbs, and what turns into view next frame
            li.in_view = c.w > -1.5f && std::abs(c.x) < m && std::abs(c.y) < m;
        }
        li.combat = a.combat_t < 4.0f;
        li.previous = a.lod;
        static const int kForceLod = std::getenv("VIBE_ANIM_LOD") ? std::atoi(std::getenv("VIBE_ANIM_LOD")) : -1;
        a.lod = kForceLod >= 0 ? glm::clamp(kForceLod, 0, 3) : anim::select_lod(li);

        in.dt = dt;
        const bool reloading = in.reloading;
        if (reloading && !a.was_reloading) ++a.reload_seq;          // a reload began (the flag is state: it survives lost packets)
        a.was_reloading = reloading;
        in.reload_seq = a.reload_seq;
        in.variation = a.id;
        {   // somebody worth a look: the nearest other soldier, us included
            glm::vec3 best(0.0f);
            float best_d2 = 30.0f * 30.0f;
            auto consider = [&](glm::vec3 p) { const glm::vec3 d = p - eye; const float d2 = glm::dot(d, d); if (d2 > 0.25f && d2 < best_d2) { best_d2 = d2; best = p; in.has_look_at = true; } };
            consider(cam);
            for (const auto& o : mp_->avatars) if (o.id && o.id != a.id && o.present) consider(o.eye);
            if (in.has_look_at) in.look_at = glm::vec3(glm::inverse(model) * glm::vec4(best, 1.0f));
        }
        in.hit_seq = a.hit_seq;
        in.hit_power = a.hit_power;
        {   // (world -> their model space: +x their right, -z the way they face)
            const float sy = std::sin(s.yaw), cy = std::cos(s.yaw);
            in.hit_dir = glm::vec3(a.hit_dir.x * cy + a.hit_dir.z * sy, a.hit_dir.y, a.hit_dir.x * sy - a.hit_dir.z * cy);
            in.hit_dir.z = -in.hit_dir.z;
        }
        // (and the bullet's push where it struck: CharacterAnimator::impact_layer)
        in.impact_seq = a.hit_seq;
        in.impact_point = glm::vec3(glm::inverse(model) * glm::vec4(a.hit_pos, 1.0f));
        in.impact_dir = glm::mat3(glm::inverse(model)) * a.hit_dir;
        in.impact_power = a.hit_age < 0.5f ? std::max(a.hit_power, 0.5f) : 0.0f;
        in.teleported = (a.teleported || a.fresh_pose) && !dying;        // (the respawn is not this body's)
        if (a.seated) in.teleported = false;
        a.teleported = false;
        in.lod = a.lod;

        // Level 2 is posed every other frame; in between, the last pose is sent again.
        // (Level 3 is not posed at all; its animator only keeps time.)
        const bool skip = a.lod == 2 && !a.fresh_pose && !a.die && a.skipped == 0 && (frame_number_ & 1u) && !a.pose_rows.empty();
        if (skip) {
            a.skipped = 1;
            a.skip_dt = dt;
        } else {
            in.dt = dt + a.skip_dt;
            a.skipped = 0;
            a.skip_dt = 0.0f;
            if (a.lod >= 3) a.pose_rows.clear();
        }
        Posed& r = posed[n_posed++];
        r.a = &a;
        r.in = in;
        r.rf = rf;
        r.skip = skip;
    }
    // Every animator that has a pose to make this frame, at once (job threads), ...
    {
        PoseJob jobs[net::kMaxPlayers];
        int nj = 0;
        for (int i = 0; i < n_posed; ++i) if (!posed[i].skip) jobs[nj++] = { posed[i].a->animator.get(), &posed[i].in, game::Player::kBodyScale };      // (a player's soldier: net_anim.h player_body_frame)
        pose_update_all(jobs, nj);
    }
    // ... then each taken over in turn: palette, where what they carry is, a death.
    for (int pi = 0; pi < n_posed; ++pi) {
        Posed& r = posed[pi];
        MpAvatar& a = *r.a;
        anim::CharacterAnimationInput& in = r.in;
        const net::RemoteFrame& rf = r.rf;
        const net::PlayerState& s = a.dying_t >= 0.0f ? a.dying_st : a.st;
        const glm::vec3 eye = rf.eye;
        const glm::mat4 model = rf.model;
        if (r.skip) {
            a.palette = body_push_rows(a.pose_rows);
        } else {
            // (the limb guard - people/limb_guard.cpp: near and seen, the body alone; the hands on a rifle are left there)
            anim::limb::World lw;
            lw.weight = a.lod < 3 ? limb_guard_weight(glm::vec3(model[3]) + glm::vec3(0.0f, 0.9f, 0.0f)) : 0.0f;
            if (in.held != anim::HeldItem::None || in.seated) lw.skip_arms = 3;
            lw.free_feet = in.seated;
            a.build = uint8_t(player_mh_build(s.body));      // (protocol 48: the soldier, or the MetaHuman this player chose - when this machine has its files)
            a.outfit = s.outfit;                             // (protocol 54: ... in the outfit he chose; one this cast has not got is drawn as his first - people_mh_player_look)
            pose_finish(*a.animator, in, a.lod >= 3 ? nullptr : &a.palette, &a.pose_rows, a.build, &lw);
            a.weapon_offset = net::held_offset_scaled(a.animator->weapon_offset());
            a.fire_offset = net::held_offset_scaled(a.animator->weapon_fire_offset());
        }
        a.prev_model = a.fresh_pose ? model : a.model;
        a.fresh_pose = false;
        a.model = model;
        if (a.die) {
            const bool was_dying = a.dying_t >= 0.0f;
            a.dying_t = -1.0f;
            if (was_dying) { a.fresh_pose = true; a.teleported = true; }      // (the living player is somewhere else by now)
            // Killed: this pose, with the speed they had, goes to the physics; the push comes
            // from the shot that did it (if we saw it), at the part of the body it hit.
            a.die = false;
            if (a.lod >= 3) { in.lod = 2; in.dt = 0.0f; pose_character(*a.animator, in, nullptr, nullptr, game::Player::kBodyScale); }       // (unseen: a pose is needed now)
            const bool seen = a.hit_age < 1.0f && glm::dot(a.hit_dir, a.hit_dir) > 0.5f;
            corpse_spawn(model, glm::mat4(glm::vec4(std::cos(s.yaw), 0.0f, std::sin(s.yaw), 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f),
                                          glm::vec4(-std::sin(s.yaw), 0.0f, std::cos(s.yaw), 0.0f), glm::vec4(eye, 1.0f)),
                         in.velocity, seen ? a.hit_pos : eye - glm::vec3(0.0f, 0.4f, 0.0f),
                         seen ? a.hit_dir : glm::vec3(0.0f), seen ? std::max(a.hit_power, 0.5f) : 0.0f, nullptr, &a);
        }
        a.view_inv = rf.view_inv;          // their camera: where their gun and head are drawn from
        a.eye = eye;
        a.mesh_lod = body_mesh_lod(eye, a.mesh_lod);
        a.drawn = a.lod < 3 && a.palette >= 0;
    }
    static const bool anim_log = std::getenv("VIBE_ANIM_LOG") != nullptr;     // (read once: this runs every frame)
    if (anim_log && frame_number_ % 20 == 0) {
        // (what each remote animator is doing: the evidence for a two-instance run)
        for (const auto& a : mp_->avatars) {
            if (!a.id || !a.animator) continue;
            const anim::AnimDebug& d = a.animator->debug();
            log::infof("[anim] remote %u: L%d %s clip %s  speed %.2f rate %.2f  air %s  contact %d%d  pos %.1f %.1f %.1f", a.id, a.lod, d.mode,
                       d.clip >= 0 ? anim_set_.runtime->clip(d.clip).name.c_str() : "-", d.speed, d.rate, anim::air_phase_name(d.air_phase),
                       int(d.contact[0]), int(d.contact[1]), a.st.px, a.st.py, a.st.pz);
        }
    }
    if (anim_log && frame_number_ % 120 == 0) {
        const net::Session::Stats& ns = net_->stats();
        log::infof("[anim] bodies: animation %.3f ms, skinning %.3f ms this frame; levels 0/1/2/3 = %d/%d/%d/%d; net tx %llu B rx %llu B, dup events %u",
                   anim_ms_, skin_ms_, anim_lod_count_[0], anim_lod_count_[1], anim_lod_count_[2], anim_lod_count_[3],
                   static_cast<unsigned long long>(ns.tx_bytes), static_cast<unsigned long long>(ns.rx_bytes), ns.duplicate_events);
    }
}

void VulkanEngine::draw_remote_players(VkCommandBuffer cmd, const glm::mat4& vp) {
    if (!net_) return;
    const float sv_recoil = recoil_timer_, sv_muzzle = muzzle_flash_timer_;
    const int sv_weapon = weapon_; const bool sv_flash = flashlight_on_;
    for (auto& a : mp_->avatars) {
        if (!a.id || !a.drawn) continue;
        // (a player who flies an aircraft is in its cockpit: not drawn standing there - pilot.cpp)
        bool flying = false;
        if (spacejet_)
            for (const auto& f : spacejet_->flights)
                if (f.flyable && !f.dead && f.pilot == 2 && f.owner == a.id) flying = true;
        if (flying) continue;
        // What they hold, as replicated: the laser gun, the tablet or the rifle (a torch is not drawn for others).
        recoil_timer_ = a.recoil_t; muzzle_flash_timer_ = a.muzzle_t; weapon_ = a.st.weapon <= 2 ? a.st.weapon : 0; flashlight_on_ = false;
        a.unarmed = (a.st.weapon & 3) == 3;      // (weapon 3: empty hands - game/weapon_select.h)
        mp_->draw = &a;
        draw_viewmodel(cmd, vp, a.view_inv);
        mp_->draw = nullptr;
    }
    recoil_timer_ = sv_recoil; muzzle_flash_timer_ = sv_muzzle; weapon_ = sv_weapon; flashlight_on_ = sv_flash;
}

// Weather + clock are one shared state. Whoever changes it (a weather
// button, the clock) tells the host; the host tells everybody, at once and
// again every second. Every machine then runs the same transition from the
// same moment (environment.cpp eases toward the same targets at the same rate).
void VulkanEngine::mp_sync_world(float dt) {
    auto snapshot = [&]() {
        net::WorldState w{};
        w.weather_on = rt_.weather_enabled; w.day_night = rt_.day_night_enabled;
        w.preset = int8_t(rt_.weather_preset); w.manual = rt_.weather_manual;
        w.season = int8_t(rt_.season); w.transition_s = rt_.weather_transition_s;
        w.time_of_day = rt_.time_of_day; w.day_len_min = rt_.day_length_minutes; w.change_min = rt_.weather_change_minutes;
        const float* t = &wx_tgt_.cover; const float* c = &wx_cur_.cover;
        for (int i = 0; i < 9; ++i) { w.tgt[i] = t[i]; w.cur[i] = c[i]; }
        return w;
    };
    auto same_choice = [](const net::WorldState& a, const net::WorldState& b) {
        return a.weather_on == b.weather_on && a.day_night == b.day_night && a.preset == b.preset && a.manual == b.manual &&
               a.season == b.season && a.transition_s == b.transition_s &&
               a.day_len_min == b.day_len_min && a.change_min == b.change_min;
    };
    const bool host = net_->role() == net::Role::Host, client = net_->role() == net::Role::Client;
    if (!client) mp_->host_tgt_valid = false;
    // (2026-12-05 late: THIS MACHINE'S OWN WORLD. A client's settings file keeps what it had before the session -
    //  mp_world_swap_own puts it in place while the file is written - and it comes back when the session ends)
    if (!client && mp_->own_valid) {
        const net::WorldState& o = mp_->own;
        rt_.weather_enabled = o.weather_on != 0;
        if (rt_.weather_preset != o.preset) wx_last_preset_ = -2;
        rt_.weather_preset = o.preset; rt_.weather_manual = o.manual; rt_.season = o.season;
        rt_.weather_transition_s = o.transition_s; rt_.weather_change_minutes = o.change_min;
        if (mp_->own_clock_taken) { rt_.day_night_enabled = o.day_night != 0; rt_.day_length_minutes = o.day_len_min; rt_.time_of_day = o.time_of_day; }
        mp_->own_valid = mp_->own_clock_taken = mp_->host_known = false;
        mp_->world_last = snapshot();
        log::infof("[net] the session is over: this machine's own weather and clock again");
    }
    // ---- incoming ----
    net::WorldState in{};
    if (net_->take_world(in)) {
        const net::WorldTake take = net::world_take(client, in);      // (the host's clock only if it has one running: net.h)
        if (client && !mp_->own_valid) { mp_->own = snapshot(); mp_->own_valid = true; }      // (before the host's is taken: what the settings file keeps)
        if (client) { mp_->host_last = in; mp_->host_known = true; mp_->own_clock_taken = mp_->own_clock_taken || take.clock; }
        net::WorldState seen = in;                                    // (what of it is taken: a clock not taken is no change)
        if (!take.clock) { seen.day_night = mp_->world_last.day_night; seen.day_len_min = mp_->world_last.day_len_min; }
        const bool choice_changed = !mp_->world_init || !same_choice(seen, mp_->world_last);
        rt_.weather_enabled = in.weather_on != 0;
        if (take.clock) rt_.day_night_enabled = in.day_night != 0;
        if (rt_.weather_preset != in.preset) wx_last_preset_ = -2;      // start that type (and its clock turn) here too
        rt_.weather_preset = in.preset; rt_.weather_manual = in.manual;
        rt_.season = in.season; rt_.weather_transition_s = in.transition_s;
        if (take.clock) rt_.day_length_minutes = in.day_len_min;
        rt_.weather_change_minutes = in.change_min;
        if (client) {
            // The clock: follow the host unless a weather type is turning it right now (both turn it the same way).
            const float d = std::fmod(in.time_of_day - rt_.time_of_day + 36.0f, 24.0f) - 12.0f;
            if (take.clock && wx_clock_target_ < 0.0f && !choice_changed && std::abs(d) > 0.01f) rt_.time_of_day = in.time_of_day;
            float* t = &mp_->host_tgt.cover; float* c = &wx_cur_.cover;
            float worst = 0.0f;
            for (int i = 0; i < 9; ++i) { t[i] = in.tgt[i]; worst = std::max(worst, std::abs(c[i] - in.cur[i])); }
            mp_->host_tgt_valid = true;
            if (worst > 0.12f && !choice_changed) for (int i = 0; i < 9; ++i) c[i] = in.cur[i];     // joined late or drifted: take the sky of the host
        } else {
            rt_.time_of_day = in.time_of_day;      // host: a request (the clock set by hand included)
        }
        mp_->world_last = snapshot();
        mp_->world_init = true;
        if (host) { net_->send_world(mp_->world_last); mp_->world_timer = 1.0f; }    // pass the request on now
        return;
    }
    // ---- outgoing ----
    const net::WorldState now_w = snapshot();
    // (the clock was set by hand: more than it can have moved by itself)
    const float moved = std::abs(std::fmod(now_w.time_of_day - mp_->world_last.time_of_day + 36.0f, 24.0f) - 12.0f);
    const bool clock_set = mp_->world_init && wx_clock_target_ < 0.0f && moved > 0.25f;
    const bool changed = mp_->world_init && (!same_choice(now_w, mp_->world_last) || clock_set);
    mp_->world_timer -= dt;
    if (host && (changed || mp_->world_timer <= 0.0f)) { net_->send_world(now_w); mp_->world_timer = 1.0f; }
    else if (client && changed) net_->send_world(net::world_request(now_w, mp_->host_last, mp_->host_known));      // (the host's clock fields while it has none running: net_state.h world_request)
    mp_->world_last = now_w;
    mp_->world_init = true;
}

// save_settings, before and after the file is written: a client's own weather and clock (what it had before the
// session) change places with the host's it shows - the file never keeps the host's world. Called twice: back again.
void VulkanEngine::mp_world_swap_own() {
    if (!mp_ || !mp_->own_valid) return;
    net::WorldState& o = mp_->own;
    bool on = rt_.weather_enabled; rt_.weather_enabled = o.weather_on != 0; o.weather_on = on;
    int pr = rt_.weather_preset; rt_.weather_preset = o.preset; o.preset = int8_t(pr);
    std::swap(rt_.weather_manual, o.manual);
    int se = rt_.season; rt_.season = o.season; o.season = int8_t(se);
    std::swap(rt_.weather_transition_s, o.transition_s);
    std::swap(rt_.weather_change_minutes, o.change_min);
    if (mp_->own_clock_taken) {
        bool dn = rt_.day_night_enabled; rt_.day_night_enabled = o.day_night != 0; o.day_night = dn;
        std::swap(rt_.day_length_minutes, o.day_len_min);
        std::swap(rt_.time_of_day, o.time_of_day);
    }
}

// The local player fired (called from fire_projectile).

void VulkanEngine::mp_on_local_fire(glm::vec3 origin, glm::vec3 dir, bool rifle) {
    if (!net_ || mp_->remote_shot) return;
    net::Event e{};
    e.kind = net::Event::Fire; e.from = net_->id();
    e.a[0] = origin.x; e.a[1] = origin.y; e.a[2] = origin.z;
    e.b[0] = dir.x; e.b[1] = dir.y; e.b[2] = dir.z;
    e.v = rifle ? 1.0f : 0.0f;                     // which gun: the others draw and hear it
    net_->send_event(e);
}

// A local bolt moved from a to b this tick: did it pass through another
// player? Tested against where that player is DRAWN on this machine - what
// the shooter aimed at - so a hit on screen is a hit.
bool VulkanEngine::mp_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit) {
    if (!net_) return false;
    for (auto& av : mp_->avatars) {
        // (whether they are drawn has nothing to do with it: animation detail never decides a hit)
        if (!av.id || !av.present) continue;
        const glm::vec3 c(av.st.px, av.st.py, av.st.pz);
        const float top = game::Player::kHalfExtents.y + 0.25f - 0.9f * av.st.crouch;     // up to the helmet
        float t = 0.0f;
        if (!collision::segment_aabb(a, b, c - glm::vec3(0.36f, game::Player::kHalfExtents.y, 0.36f), c + glm::vec3(0.36f, top, 0.36f), t)) continue;
        hit = a + (b - a) * t;
        net::Event e{};
        e.kind = net::Event::Hit; e.from = net_->id(); e.to = av.id; e.v = kHitDamage;
        e.a[0] = hit.x; e.a[1] = hit.y; e.a[2] = hit.z;
        const glm::vec3 bd = glm::normalize(b - a + glm::vec3(1e-6f, 0.0f, 0.0f));
        e.b[0] = bd.x; e.b[1] = bd.y; e.b[2] = bd.z;
        av.hit_pos = hit; av.hit_dir = bd; av.hit_power = 1.0f; av.hit_age = 0.0f; av.combat_t = 0.0f;
        ++av.hit_seq;
        net_->send_event(e);
        mp_->hitmark = 0.25f;
        return true;
    }
    return false;
}

void VulkanEngine::mp_hud() {
    // The hit marker: four ticks round the crosshair for a quarter of a second after a shot
    // of yours landed - on another player, an aircraft or a vehicle (also without a network).
    if (mp_->hitmark > 0.0f && imgui_initialized_) {
        const ImVec2 dsz = ImGui::GetIO().DisplaySize;
        const ImVec2 c(dsz.x * 0.5f, dsz.y * 0.5f);
        const float k = dsz.y / 1080.0f, a = glm::clamp(mp_->hitmark / 0.12f, 0.0f, 1.0f);
        const ImU32 col = IM_COL32(255, 80, 60, int(255.0f * a));
        for (float sx : { -1.0f, 1.0f }) for (float sy : { -1.0f, 1.0f })
            ImGui::GetForegroundDrawList()->AddLine(ImVec2(c.x + sx * 6.0f * k, c.y + sy * 6.0f * k),
                                                    ImVec2(c.x + sx * 13.0f * k, c.y + sy * 13.0f * k), col, 2.0f * k);
    }
    mp_->hitmark = std::max(0.0f, mp_->hitmark - ImGui::GetIO().DeltaTime);
    if (!net_) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const int others = int(net_->players().size());
    char line[160];
    if (others > 0) {
        if (net_->role() == net::Role::Client)
            std::snprintf(line, sizeof(line), "LAN: %s  |  %d players  |  ping %u ms  |  kills %d", net_->role_name(), others + 1, net_->ping_ms(), mp_->kills);
        else
            std::snprintf(line, sizeof(line), "LAN: %s  |  %d players  |  kills %d", net_->role_name(), others + 1, mp_->kills);
    } else {
        std::snprintf(line, sizeof(line), "LAN: %s for other players...", net_->role_name());
    }
    const ImVec2 ts = ImGui::CalcTextSize(line);
    const ImVec2 p0(disp.x - ts.x - 26.0f, 22.0f);
    dl->AddRectFilled(ImVec2(p0.x - 8.0f, p0.y - 4.0f), ImVec2(p0.x + ts.x + 8.0f, p0.y + ts.y + 4.0f), IM_COL32(0, 0, 0, 120), 4.0f);
    dl->AddText(p0, others > 0 ? IM_COL32(150, 255, 170, 255) : IM_COL32(220, 220, 220, 200), line);
    float y = p0.y + ts.y + 12.0f;
    for (const auto& f : mp_->feed) {
        const ImVec2 fs = ImGui::CalcTextSize(f.text.c_str());
        dl->AddText(ImVec2(disp.x - fs.x - 18.0f, y), IM_COL32(255, 255, 255, int(255.0f * glm::clamp(f.ttl, 0.0f, 1.0f))), f.text.c_str());
        y += fs.y + 3.0f;
    }
    if (others > 0) {
        if (mp_->hurt > 0.0f)
            dl->AddRect(ImVec2(0, 0), disp, IM_COL32(255, 30, 20, int(170.0f * mp_->hurt)), 0.0f, 0, 28.0f);
        // Name tags over the other players.
        const glm::mat4 vpm = current_frame_view_.vp;
        for (const auto& a : mp_->avatars) {
            if (!a.id || !a.drawn) continue;
            const glm::vec4 c = vpm * glm::vec4(a.eye + glm::vec3(0.0f, 0.38f, 0.0f), 1.0f);
            if (c.w < 0.3f) continue;
            const ImVec2 sp((c.x / c.w * 0.5f + 0.5f) * disp.x, (c.y / c.w * 0.5f + 0.5f) * disp.y);
            char tag[64];
            std::snprintf(tag, sizeof(tag), "%s  %d", net_->name_of(a.id).c_str(), int(a.st.health));
            const ImVec2 tsz = ImGui::CalcTextSize(tag);
            dl->AddText(ImVec2(sp.x - tsz.x * 0.5f + 1.0f, sp.y - tsz.y + 1.0f), IM_COL32(0, 0, 0, 200), tag);
            dl->AddText(ImVec2(sp.x - tsz.x * 0.5f, sp.y - tsz.y), IM_COL32(255, 235, 150, 255), tag);
        }
    }
}

}  // namespace vibe
