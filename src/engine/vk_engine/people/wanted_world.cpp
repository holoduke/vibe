// WANTED IN THE GAME (2026-12-10, the owner: "shooting someone gives 3 stars; police hunt you; armed military personnel
// shoot you"). Three things, each a thin layer over a module without engine types:
//
//   THE STARS (game/wanted.h). Every player's level, kept by the machine that steps the NPC world (the host, or a game
//   alone): crimes come in through wanted_crime (a person shot: npc_hits.cpp; struck by the player's car: car_hits.cpp;
//   a client's, from its NpcHit event) and wanted_shot (a shot fired - combat.cpp, a client's Fire event: one star when
//   somebody is near enough to hear it, two when it goes at or near the police or a soldier or one of them sees it). Seen: a police car within kCarSees or an armed person who sees the player
//   (npc/armed.h in_view and a clear line). The level decays only unseen; death (wanted_died) or an arrest clears it.
//   A client is told its own level by Event::Wanted; the HUD draws it (ui_gamehud.cpp, under the cash).
//
//   THE HUNT. One police car a star (units_for) - the nearest of the traffic's police cars, taken from the security
//   centre while they hunt (security_world.cpp skips the units wanted_owns_unit names). A unit is sent to the player
//   by the roads with its siren (npc::World::police_send; again when the player has moved on); at its stopping place
//   its officer gets out and runs after the player (police_chase: to 7 m of him, facing him). Too far from its car
//   (the player drove off) it is called back and sent again. From three stars, when the traffic has fewer cars than
//   are wanted, more join it out of sight (npc::World::add_police, at most kMaxAdded; they patrol afterwards). The
//   traffic makes way for the sirens (npc/vehicle_space.h kVsSiren); every police car is in the shared space - no
//   ghosting.
//
//   THE ARMED PEOPLE'S FIRE (npc/armed.h). Every person armed_now says is armed (npc.h role_of, a police officer on foot): a soldier
//   (Dress::Soldier) fires at a player with game::wanted::kSoldierFireStars or more, anybody else armed (an officer)
//   from kOfficerFireStars. A soldier who fires is held where he stands, turned to the player (npc::World::hold) and
//   let go again a few seconds after he last saw him. A shot: a visible tracer from the body's gun (fire_projectile,
//   as a replayed shot - it hits nothing itself), the rifle's sound, the muzzle flash; its hit decided here by
//   armed::hit_chance - this machine's player is hurt at once (wanted_player_hit), another player by Event::Hit to
//   him. Every machine is told the shot (Event::NpcFire) and draws the same.
//   Its muzzle flash (muzzle_of, wanted_flashes: fx.cpp draws it at the drawn rifle's tip) and a warm tracer (combat.cpp
//   Projectile::rifle) on every machine.
//
//   THE FIGHT (npc/combat_ai.h, 2026-12-10). Each armed person's Brain decides where he goes and whether he may fire:
//   cover (picked from npc/nav_query.h cover_candidates - today people/nav_simple.h: collider rays and standing cars),
//   peeking and firing by turns, pinned down by the player's shots passing near him (wanted_shot), flanking, chasing to
//   where he last saw or heard him, searching. npc::World::fight moves him (the host's; replicated as any person's view;
//   crouched = Mood::Hide); let go he walks back to where it took him from. A player's shot within armed::kHearM tells him
//   where it came from.
//
// Hooks: VIBE_LOG_WANTED=1 (every 2 s: each wanted player's level, the units and what they do, the armed who fire),
// VIBE_TEST_WANTED=<frame>,<stars> (the local player's level set at that frame), VIBE_TEST_WANTED_GO=<frame>,<x>,<z>,<yaw>
// (the player put there at that frame), VIBE_WANTED_SHOTS=<frame>,<frame>,... (pictures P_w0.png .. at those frames, with
// --screenshot P.png; VIBE_WANTED_LOOK=1 turns the view to the nearest unit or armed person who fires first),
// VIBE_WANTED_GOD=1 (the NPCs' hits are logged, not taken), VIBE_NO_WANTED=1 (no stars, no hunt, no fire).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/audio.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "game/wanted.h"
#include "npc/armed.h"
#include "npc/combat_ai.h"
#include "engine/vk_engine/people/nav_simple.h"
#include "npc/npc.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {

void hud_notice(const char* text, float seconds);      // (ui_gamehud.cpp)
long long& player_cash();                               // (race_game.cpp: the one wallet)

namespace wt = game::wanted;
namespace ar = npc::armed;

namespace {
constexpr float kCarSees = 60.0f;          // a police car sees a player this near (with a clear line)
constexpr float kResend = 30.0f;           // a unit on its way is sent again when the player has moved this far
constexpr float kRecall = 90.0f;           // an officer this far from his car is called back (the player drove off)
constexpr float kFootFrom = 300.0f, kSlowV = 3.0f, kSlowS = 8.0f;   // a unit on its way within kFootFrom of him, slower than kSlowV
                                                                    // for kSlowS (held in traffic): it stops there and its officer runs on
constexpr int   kMaxAdded = 3;             // police cars added to the traffic by the hunt, at most
constexpr float kAimShow = 2.5f;           // seconds an armed body keeps aiming after it last fired / saw its target
constexpr float kHoldFor = 4.0f;           // seconds a soldier stays held after he last saw his target
constexpr float kFlashS = 0.07f;           // seconds an armed NPC's muzzle flash shows
constexpr float kBusyCallM = 30.0f;        // a player's shot fired this near a busy officer (or passing him) calls him to the fight

struct Target { uint32_t id = 0; glm::vec3 chest{0.0f}, eye{0.0f}, vel{0.0f}; bool in_car = false, local = false; };
struct Unit { int id = -1; uint32_t who = 0; glm::vec3 sent{1e9f}; glm::vec3 last{1e9f}; float slow = 0.0f; float reach = 90.0f; };
struct ArmedOne {
    ar::Gun gun; ar::Rng rng; float los_t = 0.0f; uint32_t los_for = 0; float held = 0.0f; bool holding = false;
    ar::Sight sight;                                   // (a clear line to the target lately: several points, through see-through things - armed.h line_seen)
    ar::Wake wake; bool called = false;                // (a busy officer: called to the fight, dropping his task - armed.h busy_officer)
    // THE FIGHT (npc/combat_ai.h): his brain, whether the fight has him (npc::World::fight), the way he follows
    npc::combat::Brain brain; bool fighting = false;
    uint32_t path_req = 0; std::vector<glm::vec3> path; size_t path_i = 0; glm::vec3 path_goal{1e9f};
    bool heard = false; glm::vec3 heard_at{0.0f};      // (gunfire of a player's heard since the last frame: wanted_shot)
    float cov_t = 0.0f; bool covered = true;          // (his cover still between him and the target, looked at 4 times a second)
    npc::combat::State last_st = npc::combat::State::Idle;
};

struct WantedState {
    std::unordered_map<uint32_t, wt::State> players;      // (the authority's: every player's level)
    std::unordered_map<uint32_t, wt::Arrest> arrests;
    std::unordered_map<uint32_t, int> told;               // (the level last told to each client, x2 + searching)
    float tell_t = 0.0f;
    wt::State own;                                        // (a client: its own level as told)
    std::vector<Unit> units;                              // police cars on the hunt
    int added = 0; float add_t = 0.0f;
    float hunt_t = 0.0f, seen_t = 0.0f, log_t = 0.0f;
    float hunt_acc = 0.0f;                                // (the time since the last hunt tick: what its clocks count - not a fixed 0.2 s)
    std::vector<Target> targets;                          // (each frame's lists, kept: no allocation a frame)
    std::unordered_map<uint32_t, bool> seen_now;
    std::vector<npc::World::PoliceUnit> pu;
    std::unordered_map<uint32_t, bool> seen;              // (who was seen at the last look)
    std::vector<ArmedOne> armed;                          // (by view number)
    std::vector<float> aim_until; std::vector<glm::vec3> aim_at;      // (by view number: the body aims there - every machine)
    struct Flash { glm::vec3 pos{0.0f}, dir{0.0f}; float t = 0.0f; };
    std::vector<Flash> flashes;                           // (the armed NPCs' muzzle flashes now - every machine; fx.cpp draws them)
    bool firing = false;                                  // (an NPC's shot is being made: combat.cpp reports no incident for it)
    double clock = 0.0;
    int shots = 0, hits = 0;
    NavSimple nav;                                        // (npc/nav_query.h for the fight: today's simple one - nav_simple.h)
    std::vector<npc::CoverPoint> covers;                  // (scratch)
};
WantedState& ws() { static WantedState s; return s; }
bool off() { static const bool o = std::getenv("VIBE_NO_WANTED") != nullptr; return o; } // VIBE_NO_WANTED=1: no stars, no hunt, no fire
bool lg() { static const bool l = std::getenv("VIBE_LOG_WANTED") != nullptr; return l; } // VIBE_LOG_WANTED=1: every 2 s each wanted player, the units, the shots
bool is_soldier(const npc::View& v) { return npc::dress_of(v.look) == npc::Dress::Soldier; }
bool armed_view(const npc::View& v) { return ar::armed_now(v); }      // (npc/armed.h: npc.h role_of, a police officer on foot)
// THE MUZZLE of an armed NPC's gun: where his flash shows (and his shot leaves - fire_projectile places the tracer by the same
// fire offset). The body's drawn rifle tip when it is drawn, else a little ahead of the eye along the aim. (The peer's
// `bool npc_muzzle(uint32_t agent, glm::vec3& pos, glm::vec3& dir)` is used first at both shots - 2026-12-10, agent cops - this is the fallback.)
template <class Body>
void muzzle_of(const Body* body, glm::vec3 tip, glm::vec3 eye, glm::vec3 aim, glm::vec3& pos, glm::vec3& dir) {
    dir = aim;
    pos = body && body->drawn ? glm::vec3(body->view_inv * body->fire_offset * glm::vec4(tip, 1.0f)) : eye + aim * 0.6f;
}
void add_flash(glm::vec3 pos, glm::vec3 dir) {
    auto& f = ws().flashes;
    if (f.size() >= 32) f.erase(f.begin());
    f.push_back({ pos, dir, kFlashS });
}
}  // namespace

// For the other files (no engine needed): what the HUD shows, whether a body aims, who hunts.
void wanted_local(int& stars, bool& searching, uint32_t self, bool authority) {
    WantedState& W = ws();
    if (authority) { auto it = W.players.find(self); stars = it == W.players.end() ? 0 : it->second.stars; searching = it != W.players.end() && it->second.searching(); }
    else { stars = W.own.stars; searching = W.own.unseen > 0.5f; }
}
bool wanted_npc_aim(int view, glm::vec3& at) {
    WantedState& W = ws();
    if (view < 0 || size_t(view) >= W.aim_until.size() || W.aim_until[size_t(view)] < float(W.clock)) return false;
    at = W.aim_at[size_t(view)];
    return true;
}
bool wanted_owns_unit(int id) { for (const Unit& u : ws().units) if (u.id == id) return true; return false; }
bool wanted_npc_firing() { return ws().firing; }
// The muzzle flashes of the armed NPCs' shots (fx.cpp): where, which way, how much is left of it (1 .. 0).
void wanted_flashes(const std::function<void(glm::vec3, glm::vec3, float)>& f) {
    for (const auto& x : ws().flashes) f(x.pos, x.dir, std::clamp(x.t / kFlashS, 0.0f, 1.0f));
}

// A line of sight from a to b (the last `margin` metres not looked at): the static world's ray, on through what can be
// seen through - a chain-link fence, a railing (the sidecar's `box .. see`: package_stream.cpp pkg_see_through).
bool VulkanEngine::sight_clear(glm::vec3 a, glm::vec3 b, float margin) const {
    if (!physics_) return true;
    return ar::line_seen(a, b,
        [&](glm::vec3 p, glm::vec3 u, float len, glm::vec3& hit) {
            if (len <= 0.0f) return false;
            const auto h = physics_->raycast_static(p, u, len);
            if (h.hit) hit = h.position;
            return h.hit;
        },
        [&](glm::vec3 p, glm::vec3 u, float& through) { return pkg_see_through(p, u, through); }, margin);
}

// ------------------------------------------------------------------------------------------------
// THE STARS
// ------------------------------------------------------------------------------------------------
void VulkanEngine::wanted_crime(uint32_t who, int crime, glm::vec3 at) {
    if (off() || !npc_ || npc_->replica() || crime < 0 || crime >= int(wt::Crime::kCount)) return;
    wt::State& s = ws().players[who];
    const int was = s.stars;
    s.crime(wt::Crime(crime));
    log::infof("[wanted] player %u: %s at (%.0f, %.0f) - %d star(s)%s", who, wt::crime_name(wt::Crime(crime)), double(at.x), double(at.z), s.stars, s.stars > was ? " (up)" : "");
}

void VulkanEngine::wanted_shot(uint32_t who, glm::vec3 origin, glm::vec3 dir) {
    if (off() || !npc_ || npc_->replica() || ws().firing) return;
    // A crime when somebody is near enough to hear it (as the security centre's "shots fired"): one star. A shot AT the
    // armed (2026-12-10, the owner: "they are not shooting when I shoot") - its line passing an armed person or a police
    // car, or fired where an armed person or a police car sees it -: two stars at once, so the officers fire back
    // (game/wanted.h State::shot, npc/armed.h shot_passes). Every armed person within armed::kHearM looks all round.
    WantedState& W = ws();
    const glm::vec3 d = glm::normalize(dir + glm::vec3(1e-6f, 0.0f, 0.0f));
    auto clear_line = [&](glm::vec3 a, glm::vec3 b) { return glm::distance(a, b) < 1.0f || sight_clear(a, b); };
    bool heard = false, at_armed = false;
    for (size_t i = 0; i < npc_views_.size(); ++i) {
        const npc::View& v = npc_views_[i];
        if (v.kind == npc::Kind::Car) {      // (a police car: the officers in it)
            if (!(v.style & npc::kCarPolice) || v.hidden) continue;
            const glm::vec3 c = v.pos + glm::vec3(0.0f, 1.0f, 0.0f);
            if (!at_armed && (ar::shot_passes(origin, d, c, ar::kShotNearCarM) || (glm::distance(c, origin) < kCarSees && clear_line(c + glm::vec3(0.0f, 0.3f, 0.0f), origin))))
                at_armed = true;
            continue;
        }
        if (v.kind != npc::Kind::Person || v.hidden) continue;
        const glm::vec3 c = v.pos + glm::vec3(0.0f, 1.2f, 0.0f);
        const float dist = glm::distance(c, origin);
        if (dist < 45.0f) heard = true;
        const bool busy = ar::busy_officer(v);      // (an officer at a scene: a shot near him calls him to the fight - armed.h busy_officer)
        if (!armed_view(v) && !busy) continue;
        bool alert = false;
        if (i < W.armed.size()) {
            ArmedOne& A = W.armed[i];
            alert = A.gun.alert > 0.0f;
            if (dist < ar::kHearM) { A.gun.alert = ar::kAlertS; A.heard = true; A.heard_at = origin - glm::vec3(0.0f, 1.6f, 0.0f); }      // (THE FIGHT: he knows where it came from)
            if (ar::shot_passes(origin, d, c, 3.0f)) A.brain.shot_near();      // (under fire: combat_ai.h suppress)
            if (busy && (dist < kBusyCallM || ar::shot_passes(origin, d, c, ar::kShotNearM))) A.called = true;
        }
        if (at_armed) continue;
        if (busy && dist < kBusyCallM) { at_armed = true; continue; }      // (fired beside the police at work: at them)
        const ar::Spec& sp = is_soldier(v) ? ar::kSoldier : ar::kOfficer;
        const glm::vec3 eye = v.pos + glm::vec3(0.0f, 1.55f, 0.0f);
        if (ar::shot_passes(origin, d, c, ar::kShotNearM) || (ar::in_view(sp, eye, v.yaw, origin, alert) && clear_line(eye, origin))) at_armed = true;
    }
    if (!heard && !at_armed) return;
    wt::State& s = W.players[who];
    const int was = s.stars;
    if (s.shot(heard, at_armed))
        log::infof("[wanted] player %u: %s at (%.0f, %.0f) - %d star(s) (up from %d)", who, wt::crime_name(at_armed ? wt::Crime::ShotAtArmed : wt::Crime::ShotsFired), double(origin.x), double(origin.z), s.stars, was);
}

void VulkanEngine::wanted_died(uint32_t who) {
    WantedState& W = ws();
    if (npc_ && !npc_->replica()) {
        auto it = W.players.find(who);
        if (it != W.players.end() && it->second.stars > 0) log::infof("[wanted] player %u died: %d star(s) cleared", who, it->second.stars);
        W.players[who].clear();
    } else if (!net_ || who == net_->id()) W.own.clear();
}

// This machine's player hit by an NPC's shot: hurt, and with no health left back where the session began (as shot by
// a player: multiplayer.cpp), the stars cleared.
void VulkanEngine::wanted_player_hit(float dmg, glm::vec3 from, glm::vec3 dir) {
    if (!mp_ || mp_->health <= 0.0f) return;
    static const bool god = std::getenv("VIBE_WANTED_GOD") != nullptr;      // VIBE_WANTED_GOD=1: the NPCs' hits are logged, not taken
    log::infof("[wanted] the player is hit from (%.0f, %.0f, %.0f): %.0f%s, health %.0f", double(from.x), double(from.y), double(from.z), double(dmg), god ? " (not taken: VIBE_WANTED_GOD)" : "", double(mp_->health));
    if (god) return;
    mp_->health -= dmg;
    mp_->hurt = 1.0f;
    ++body_hit_seq_;
    body_hit_dir_ = dir;
    if (audio_) audio_->play_local(ClipID::Impact, 0.8f);
    spawn_blood(player_.position + glm::vec3(0.0f, 0.4f, 0.0f), dir, false);
    if (mp_->health > 0.0f) return;
    const uint32_t self = net_ ? net_->id() : 0u;
    if (net_) {
        net::Event d{}; d.kind = net::Event::Death; d.from = self; d.to = self;
        net_->send_event(d);
        mp_feed(net_->name_of(self) + " was shot down");
    }
    log::infof("[wanted] the player was shot dead");
    hud_notice("WASTED", 3.0f);
    if (jeep_driving() || car_entry_busy()) jeep_use(true);
    if (jeep_ride_ >= 0) jeep_use(true);
    if (glm::dot(mp_->spawn, mp_->spawn) > 1.0f) {
        player_.position = mp_->spawn;
        player_.velocity = glm::vec3(0.0f);
        prev_player_position_ = player_.position;
        player_.crouch_factor = 0.0f;
        player_.step_smooth_offset = 0.0f; player_.step_smooth_vel = 0.0f; player_.step_smooth_prev = 0.0f;
        player_.on_ground = false;
    }
    fly_mode_ = false;
    body_reload_left_ = 0.0f;
    mp_->health = 100.0f;
    wanted_died(self);
}

// ------------------------------------------------------------------------------------------------
// From the host (a client): a shot of an armed NPC, a level
// ------------------------------------------------------------------------------------------------
void VulkanEngine::wanted_event(const net::Event& e) {
    if (!net_ || e.from == net_->id() || !npc_ || !npc_->replica()) return;      // (only the host's word, and only to a client)
    WantedState& W = ws();
    if (e.kind == net::Event::Wanted) {
        if (e.to != net_->id()) return;
        const int was = W.own.stars;
        W.own.stars = std::clamp(int(e.v), 0, wt::kMaxStars);
        W.own.unseen = e.b[0] > 0.5f ? 1.0f : 0.0f;
        if (e.b[1] > 0.5f) {      // (arrested: the fine)
            player_cash() = std::max(0LL, player_cash() - (long long)(e.b[1]));
            hud_notice("BUSTED", 3.0f);
        }
        if (W.own.stars != was) log::infof("[wanted] the host says: %d star(s)%s", W.own.stars, W.own.unseen > 0.5f ? ", searching" : "");
    } else if (e.kind == net::Event::NpcFire) {
        const int view = int(e.to);
        if (view < 0 || view >= npc::kMaxViews) return;
        const glm::vec3 o(e.a[0], e.a[1], e.a[2]), d(e.b[0], e.b[1], e.b[2]);
        if (glm::dot(d, d) < 0.5f) return;
        if (W.aim_until.size() < size_t(npc::kMaxViews)) { W.aim_until.assign(size_t(npc::kMaxViews), -1.0f); W.aim_at.assign(size_t(npc::kMaxViews), glm::vec3(0.0f)); }
        W.aim_until[size_t(view)] = float(W.clock) + kAimShow; W.aim_at[size_t(view)] = o + d * 30.0f;
        MpAvatar* body = nullptr;
        for (MpAvatar& a : npc_bodies_) if (a.id == uint32_t(view) + 1u && a.present) body = &a;
        W.firing = true;
        mp_->remote_shot = true;
        if (body && body->animator) shot_weapon_offset_ = &body->fire_offset;
        fire_projectile(body && body->drawn ? body->eye : o, d, true);
        shot_weapon_offset_ = nullptr;
        mp_->remote_shot = false;
        W.firing = false;
        { glm::vec3 mp, md; if (!npc_muzzle(uint32_t(view), mp, md)) muzzle_of(body, held_muzzle(true), o, d, mp, md); add_flash(mp, md); }      // (the drawn gun's tip: npc_world.cpp npc_muzzle)
        if (audio_) play_rifle_shot(o, false, body && body->pistol);      // (the layers by distance: player/gun_audio.cpp)
        if (body) { body->muzzle_t = kMuzzleFlashDuration; body->recoil_t = kRecoilDuration; }
    }
}

// ------------------------------------------------------------------------------------------------
// Every frame
// ------------------------------------------------------------------------------------------------
void VulkanEngine::wanted_tick(float dt) {
    if (off() || !npc_ || dt <= 0.0f) return;
    WantedState& W = ws();
    W.clock += double(dt);
    if (W.armed.size() < size_t(npc::kMaxViews)) {
        W.armed.resize(size_t(npc::kMaxViews));
        for (size_t i = 0; i < W.armed.size(); ++i) { W.armed[i].rng.s = uint32_t(i) * 2654435761u + 0x9E3779B9u; W.armed[i].brain.rng = uint32_t(i) * 0x85EBCA6Bu + 0x27D4EB2Fu; }
    }
    if (W.aim_until.size() < size_t(npc::kMaxViews)) { W.aim_until.assign(size_t(npc::kMaxViews), -1.0f); W.aim_at.assign(size_t(npc::kMaxViews), glm::vec3(0.0f)); }
    for (MpAvatar& a : npc_bodies_) { a.muzzle_t = std::max(0.0f, a.muzzle_t - dt); a.recoil_t = std::max(0.0f, a.recoil_t - dt); }
    for (auto& f : W.flashes) f.t -= dt;
    W.flashes.erase(std::remove_if(W.flashes.begin(), W.flashes.end(), [](const WantedState::Flash& f) { return f.t <= 0.0f; }), W.flashes.end());
    const bool authority = !npc_->replica();
    const uint32_t self = net_ ? net_->id() : 0u;

    // ---- the test hooks: a level, a place, pictures
    if (static const char* tw = std::getenv("VIBE_TEST_WANTED"); tw && authority) {      // VIBE_TEST_WANTED=<frame>,<stars>: the local player's level set at that frame
        int at = 0, st = 3; std::sscanf(tw, "%d,%d", &at, &st);
        static bool done = false;      // (from that frame on, once: a frame the tick did not run is not missed - guns3)
        if (!done && int(frame_number_) >= at) { done = true; wt::State& s = W.players[self]; s.clear(); s.stars = std::clamp(st, 0, wt::kMaxStars); log::infof("[wanted] test: %d star(s) at frame %d", s.stars, at); }
    }
    if (static const char* tg = std::getenv("VIBE_TEST_WANTED_GO"); tg) {      // VIBE_TEST_WANTED_GO=<frame>,<x>,<z>,<yaw>: the player put there at that frame
        int at = 0; float x = 0.0f, z = 0.0f, yaw = 0.0f;
        if (std::sscanf(tg, "%d,%f,%f,%f", &at, &x, &z, &yaw) >= 3 && int(frame_number_) == at) {
            if (jeep_driving() || jeep_ride_ >= 0) jeep_use(true);
            player_.position = glm::vec3(x, car_ground(x, z) + game::Player::kHalfExtents.y + 0.15f, z);
            player_.velocity = glm::vec3(0.0f); prev_player_position_ = player_.position; player_.yaw = yaw; player_.pitch = 0.0f;
            log::infof("[wanted] test: the player put at (%.0f, %.1f, %.0f) at frame %d", double(x), double(player_.position.y), double(z), at);
        }
    }
    // VIBE_TEST_GO_POLICE=<frame>[,<aside m>]: at that frame the local player's stars go and he is put that far (12 m) to the
    // right of the first police unit, facing it (with VIBE_TEST_INCIDENT_NEAR_POLICE: a scene beside him)
    if (static const char* tp = std::getenv("VIBE_TEST_GO_POLICE"); tp && authority) {
        int at = 0; float aside = 12.0f;
        if (std::sscanf(tp, "%d,%f", &at, &aside) >= 1 && int(frame_number_) == at) {
            std::vector<npc::World::PoliceUnit> pu;
            npc_->police_units(pu);
            if (!pu.empty()) {
                W.players[self].clear();
                const npc::View* cv = size_t(pu[0].id) < npc_views_.size() ? &npc_views_[size_t(pu[0].id)] : nullptr;
                const float yaw = cv ? cv->yaw : 0.0f;
                const glm::vec3 right(std::cos(yaw), 0.0f, std::sin(yaw));
                const glm::vec3 p = pu[0].pos + right * aside;
                if (jeep_driving() || jeep_ride_ >= 0) jeep_use(true);
                player_.position = glm::vec3(p.x, car_ground(p.x, p.z) + game::Player::kHalfExtents.y + 0.15f, p.z);
                player_.velocity = glm::vec3(0.0f); prev_player_position_ = player_.position;
                const glm::vec3 d = pu[0].pos - p;
                player_.yaw = std::atan2(d.x, -d.z); player_.pitch = -0.05f;
                globe_moved_player_ = true;      // (VIBE_TEST_HOLD holds this place now)
                log::infof("[wanted] test: stars cleared, the player put %.0f m beside police unit %d at (%.0f, %.0f) at frame %d", double(aside), pu[0].id, double(p.x), double(p.z), at);
            }
        }
    }
    // VIBE_TEST_WANTED_SCENE=<stars>,<frames>: the local player's level set that many frames after an officer busy at a scene
    // (armed.h busy_officer) is first within 150 m of him; VIBE_WANTED_SHOTS' frames then count from that first sight.
    static int shot_base = 0;
    if (static const char* ts = std::getenv("VIBE_TEST_WANTED_SCENE"); ts && authority) {
        static int st = 2, after = 1200, seen_at = -1; static bool parsed = false, done = false;
        if (!parsed) { parsed = true; std::sscanf(ts, "%d,%d", &st, &after); shot_base = -100000000; }
        if (seen_at < 0) {
            for (const npc::View& v : npc_views_)
                if (ar::busy_officer(v) && glm::distance(v.pos, player_.position) < 150.0f) {
                    seen_at = int(frame_number_); shot_base = seen_at;
                    log::infof("[wanted] test: an officer busy at a scene %.0f m from the player at frame %d", double(glm::distance(v.pos, player_.position)), seen_at);
                    break;
                }
        } else if (!done && int(frame_number_) >= seen_at + after) {
            done = true;
            wt::State& s = W.players[self]; s.clear(); s.stars = std::clamp(st, 0, wt::kMaxStars);
            log::infof("[wanted] test: %d star(s) at frame %d (the scene's)", s.stars, int(frame_number_));
        }
    }
    if (static const char* sh = std::getenv("VIBE_WANTED_SHOTS"); sh && !opts_.screenshot_path.empty()) {      // VIBE_WANTED_SHOTS=<frame>,<frame>,...: pictures P_w0.png .. at those frames
        static std::vector<int> at0; static std::vector<char> abs0;      // (a frame written a<n>: that frame itself, not counted from VIBE_TEST_WANTED_SCENE's)
        if (at0.empty()) for (const char* q = sh; q && *q; q = std::strchr(q, ','), q = q ? q + 1 : q) { abs0.push_back(*q == 'a'); at0.push_back(std::atoi(*q == 'a' ? q + 1 : q)); }
        std::vector<int> at = at0;
        for (size_t k = 0; k < at.size(); ++k) if (!abs0[k]) at[k] += shot_base;
        static const bool look = std::getenv("VIBE_WANTED_LOOK") != nullptr;      // VIBE_WANTED_LOOK=1: before each picture the view turns to the nearest unit or armed person who fires (or an officer busy at a scene)
        for (size_t k = 0; k < at.size(); ++k) {
            if (look && int(frame_number_) == at[k] - 2) {
                const glm::vec3 eye = player_.eye_position();
                float best = 1e9f; glm::vec3 to(0.0f);
                // (the nearest of the first kind there is within 400 m: one who fires, an officer busy at a scene, a police car)
                int kind_best = 9;
                for (size_t i = 0; i < npc_views_.size(); ++i) {
                    const npc::View& v = npc_views_[i];
                    const bool firing = i < W.aim_until.size() && W.aim_until[i] >= float(W.clock);
                    const int kind = firing ? 0 : ar::busy_officer(v) ? 1 : (v.kind == npc::Kind::Car && !v.hidden && (v.style & npc::kCarPolice)) ? 2 : 9;
                    const float d = glm::distance(v.pos, eye);
                    if (kind == 9 || d > 400.0f || kind > kind_best || (kind == kind_best && d >= best)) continue;
                    kind_best = kind; best = d; to = v.pos + glm::vec3(0.0f, kind == 0 ? 1.4f : 0.8f, 0.0f);
                }
                const bool any_firing = kind_best == 0;
                if (best < 400.0f) {
                    const glm::vec3 d = glm::normalize(to - eye);
                    player_.yaw = std::atan2(d.x, -d.z); player_.pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f));
                    log::infof("[wanted] test: the view turned to what hunts, %.0f m away%s", double(best), any_firing ? " (one who fires)" : "");
                }
            }
            if (int(frame_number_) == at[k]) {
                std::string p = opts_.screenshot_path;
                const size_t dot = p.rfind('.');
                pending_screenshot_path_ = p.substr(0, dot) + "_w" + std::to_string(k) + (dot == std::string::npos ? std::string(".png") : p.substr(dot));
                pending_shot_ui_ = true;      // (with the HUD: the stars)
            }
        }
    }
    if (!authority) return;      // (a client: told the rest - wanted_event)

    // ---- the players, as targets
    std::vector<Target>& targets = W.targets;
    targets.clear();
    {
        Target t; t.id = self; t.local = true; t.eye = player_.eye_position(); t.chest = t.eye - glm::vec3(0.0f, 0.3f, 0.0f);
        t.vel = player_.velocity; t.in_car = jeep_driving() || jeep_ride_ >= 0;
        if (mp_->health > 0.0f) targets.push_back(t);
    }
    if (net_)
        for (const MpAvatar& a : mp_->avatars) {
            if (!a.id || !a.present || a.die || a.st.health == 0) continue;
            Target t; t.id = a.id; t.eye = glm::vec3(a.st.px, a.st.py + 0.7f, a.st.pz); t.chest = t.eye - glm::vec3(0.0f, 0.3f, 0.0f);
            t.vel = glm::vec3(a.st.vx, a.st.vy, a.st.vz);
            // (ride_key names the car of a PASSENGER only: a client at the wheel counted as on foot - hit as easily as a
            //  man in the open, arrested while he sat in his stopped car. The car he drives is his on the network.)
            t.in_car = a.st.ride_key != 0;
            for (const JeepState* J : jeep_all_) if (ar::drives(J->net_owner, J->net_driven, a.id)) { t.in_car = true; break; }
            targets.push_back(t);
        }
    auto stars_of = [&](uint32_t id) { auto it = W.players.find(id); return it == W.players.end() ? 0 : it->second.stars; };
    auto clear_line = [&](glm::vec3 a, glm::vec3 b) { return glm::distance(a, b) < 1.0f || sight_clear(a, b); };

    // ---- THE ARMED PEOPLE: who sees whom, who fires
    W.nav.phys = physics_.get(); W.nav.views = &npc_views_;
    if (!W.nav.ground) W.nav.ground = [this](float x, float z) { return car_ground(x, z); };
    W.nav.tick();
    // (the navmesh when there is one - people/nav_glue.cpp, src/nav: paths round what stands, cover from its tiles; it asks
    //  W.nav itself where it has no tile. VIBE_NO_NAV=1: W.nav alone, as before)
    npc::NavQuery& Q = nav_query() ? *nav_query() : static_cast<npc::NavQuery&>(W.nav);
    std::unordered_map<uint32_t, bool>& seen_now = W.seen_now;
    seen_now.clear();
    for (size_t i = 0; i < npc_views_.size() && i < W.armed.size(); ++i) {
        const npc::View& v = npc_views_[i];
        ArmedOne& A = W.armed[i];
        // (crouched behind cover - Mood::Hide - is the fight's own: npc::World::fight; the crowd's hiding is not)
        // (an officer busy at a scene - armed.h busy_officer - is one of them, but keeps his task until he is called)
        const bool at_task = ar::busy_officer(v);      // (in the fight already, his view may show the task a frame longer)
        const bool busy = !A.fighting && at_task;
        const bool able = (armed_view(v) || at_task) && v.pose != npc::Pose::Sit && v.act == npc::Act::None
                          && npc::mood_of(v.mood) != npc::Mood::Flee && (A.fighting || npc::mood_of(v.mood) != npc::Mood::Hide);
        const bool soldier = is_soldier(v);
        A.sight.tick(dt);
        const ar::Spec& sp = soldier ? ar::kSoldier : ar::kOfficer;
        const int from = soldier ? wt::kSoldierFireStars : wt::kOfficerFireStars;
        // (the nearest wanted player within his reach: in range to fire, twice that to go after him - THE FIGHT)
        const Target* tg = nullptr; float td = 1e9f;
        if (able)
            for (const Target& t : targets) {
                const int st = stars_of(t.id);
                if (st <= 0) continue;
                const float d = glm::distance(t.chest, v.pos);
                if (d < td && d <= sp.range * 2.0f) { td = d; tg = &t; }
            }
        const glm::vec3 eye = v.pos + glm::vec3(0.0f, 1.55f, 0.0f);
        // ---- A BUSY OFFICER (armed.h busy_officer): his task goes on until he is called - a player he would fire at near
        //      him, or a shot near him (wanted_shot) - and then he drops it after his reaction time and joins the fight
        if (busy) {
            const bool called = A.called || (tg && stars_of(tg->id) >= from);
            A.called = false;
            const bool was = A.wake.on;
            if (!A.wake.tick(called, dt, A.rng)) continue;
            if (!was) {
                A.gun.alert = ar::kAlertS;                     // (he looks round for him now)
                if (tg) { A.heard = true; A.heard_at = tg->eye - glm::vec3(0.0f, 1.6f, 0.0f); }      // (and knows where he is: on the radio)
                if (lg()) log::infof("[wanted] officer %zu drops his task at the scene and joins the fight", i);
            }
            if (!called && !(tg && stars_of(tg->id) >= from)) { A.wake.reset(); A.heard = false; continue; }      // (nobody to fight after all: his task goes on)
        } else if (!A.fighting) A.wake.reset();
        // ---- SIGHT: in his view, and a clear line to the target's head or chest - through a fence's mesh (sight_clear) -
        //      looked at 4 times a second, a clear look remembered kSightMemoryS (armed.h Sight)
        bool sees = false;
        if (tg) {
            if (A.los_for != tg->id) { A.los_for = tg->id; A.los_t = 0.0f; A.sight.forget(); }
            if (ar::in_view(sp, eye, v.yaw, tg->chest, A.gun.alert > 0.0f)) {
                A.los_t -= dt;
                if (A.los_t <= 0.0f) {
                    A.los_t = 0.25f;
                    const glm::vec3 pts[2] = { tg->eye, tg->chest };
                    A.sight.looked(ar::sees_any(pts, 2, [&](glm::vec3 p) { return clear_line(eye, p); }));
                }
                sees = A.sight.seen();
            }
            if (sees) seen_now[tg->id] = true;
        }
        const bool hostile = tg && stars_of(tg->id) >= from;
        // ---- THE FIGHT (npc/combat_ai.h): where he goes, whether he may fire now
        npc::combat::Sense se;
        se.hostile = able && hostile;
        se.sees = sees; se.me = v.pos; se.range = sp.range;
        if (tg) se.target = tg->eye - glm::vec3(0.0f, 1.6f, 0.0f);
        se.heard = A.heard; se.heard_at = A.heard_at; A.heard = false;
        if (tg && A.brain.has_cover && A.brain.in_cover(v.pos) && (A.cov_t -= dt) <= 0.0f) {      // (is his cover still between them?)
            A.cov_t = 0.25f;
            A.covered = !Q.line_clear(tg->eye, v.pos + glm::vec3(0.0f, A.brain.cover_at.low ? 0.6f : 1.4f, 0.0f));
        }
        se.covered = A.covered;
        npc::combat::Order od = A.brain.tick(se, dt);
        if (od.want_cover) {
            W.covers.clear();
            Q.cover_candidates(v.pos, npc::combat::kCoverRadius, W.covers);
            // (only a cover he can see the player from when he is up: combat_ai.h pick_cover_seen - the eye over it, through a fence)
            const glm::vec3 seen_at = tg ? tg->chest : se.target + glm::vec3(0.0f, 1.2f, 0.0f);
            const int k = npc::combat::pick_cover_seen(W.covers, v.pos, se.target, sp.range, A.brain.flank, A.brain.avoid(),
                [&](const npc::CoverPoint& c) { return clear_line(c.pos + glm::vec3(0.0f, 1.55f, 0.0f), seen_at); });
            A.brain.cover(k >= 0 ? &W.covers[size_t(k)] : nullptr);
            A.covered = true; A.cov_t = 0.0f;
            if (lg()) log::infof("[wanted] %s %zu: %zu cover place(s) round him, %s%s", soldier ? "soldier" : "officer", i, W.covers.size(), k >= 0 ? "takes one" : "none: fights where he stands", A.brain.flank ? " (a flank)" : "");
            od = A.brain.tick(se, 0.0f);
        }
        if (od.fight) {
            if (A.holding) { npc_->hold(int(i), false); A.holding = false; }
            glm::vec3 to = v.pos;
            if (od.move) {
                // (the way: asked of the nav query when the goal moved, followed point by point; straight on meanwhile)
                if (glm::distance(od.go, A.path_goal) > 1.5f) { A.path_req = Q.request_path(v.pos, od.go, 0.35f); A.path_goal = od.go; A.path.clear(); A.path_i = 0; }
                if (A.path_req && Q.path_ready(A.path_req, A.path)) { A.path_req = 0; A.path_i = A.path.size() > 1 ? 1 : 0; }
                while (A.path_i + 1 < A.path.size() && glm::distance(glm::vec2(v.pos.x, v.pos.z), glm::vec2(A.path[A.path_i].x, A.path[A.path_i].z)) < 0.8f) ++A.path_i;
                to = A.path_i < A.path.size() ? A.path[A.path_i] : od.go;
            } else { A.path_goal = glm::vec3(1e9f); A.path.clear(); A.path_req = 0; }
            if (npc_->fight(int(i), true, to, od.move ? od.speed : 0.0f, od.crouch, od.face) && !A.fighting) {
                A.fighting = true;
                if (lg()) log::infof("[wanted] %s %zu joins the fight", soldier ? "soldier" : "officer", i);
            }
        } else if (A.fighting) {
            npc_->fight(int(i), false);
            A.fighting = false; A.path.clear(); A.path_req = 0; A.path_goal = glm::vec3(1e9f);
            if (lg()) log::infof("[wanted] %s %zu leaves the fight", soldier ? "soldier" : "officer", i);
        }
        if (lg() && A.fighting && od.st != A.last_st) { log::infof("[wanted] %s %zu: %s", soldier ? "soldier" : "officer", i, npc::combat::state_name(od.st)); }
        A.last_st = od.st;
        const bool fire = A.gun.tick(sp, dt, sees && hostile && (!A.fighting || od.may_fire), A.rng);
        if (sees && hostile) {
            if (!(A.fighting && od.move)) { W.aim_until[i] = float(W.clock) + kAimShow; W.aim_at[i] = tg->chest; }      // (running to cover: not aiming)
            else W.aim_until[i] = -1.0f;
            A.held = kHoldFor;
            // (out of the fight - it has nobody now -: a soldier stands and turns to him; an officer on the hunt is turned by his own step: police_chase)
            if (!A.fighting) {
                if (soldier && !A.holding && npc_->hold(int(i), true, tg->eye)) A.holding = true;
                else if (A.holding) npc_->hold(int(i), true, tg->eye);
            }
        } else if (A.holding && (A.held -= dt) <= 0.0f) { npc_->hold(int(i), false); A.holding = false; }
        if (!fire || !tg) continue;
        // ---- a shot: hit or miss, the tracer, the sound, the flash; the others told
        const float speed = glm::length(glm::vec2(tg->vel.x, tg->vel.z));
        const bool hit = A.rng.next() < ar::hit_chance(sp, td, speed, tg->in_car, A.gun.seen) * (A.fighting ? od.aim_k : 1.0f);      // (suppressed: worse - combat_ai.h)
        MpAvatar* body = nullptr;
        for (MpAvatar& a : npc_bodies_) if (a.id == uint32_t(i) + 1u && a.present) body = &a;
        const glm::vec3 fwd(std::sin(v.yaw), 0.0f, -std::cos(v.yaw));
        const glm::vec3 o = (body && body->drawn) ? body->eye : eye + fwd * 0.3f;
        const glm::vec3 d = ar::shot_dir(o, tg->chest, hit, A.rng);
        ++W.shots; W.hits += hit ? 1 : 0;
        // (the others armed near him hear it: they look all round - a guard with his back to the road turns)
        for (size_t j = 0; j < npc_views_.size() && j < W.armed.size(); ++j)
            if (j != i && armed_view(npc_views_[j]) && glm::distance(npc_views_[j].pos, v.pos) < 80.0f) W.armed[j].gun.alert = ar::kAlertS;
        W.firing = true;
        mp_->remote_shot = true;
        if (body && body->animator && body->drawn) shot_weapon_offset_ = &body->fire_offset;
        fire_projectile(o, d, true);
        shot_weapon_offset_ = nullptr;
        mp_->remote_shot = false;
        W.firing = false;
        { glm::vec3 mp, md; if (!npc_muzzle(uint32_t(i), mp, md)) muzzle_of(body, held_muzzle(true), o, d, mp, md); add_flash(mp, md); }      // (the drawn gun's tip: npc_world.cpp npc_muzzle)
        if (audio_) play_rifle_shot(o, false, body && body->pistol);      // (the layers by distance: player/gun_audio.cpp)
        if (body) { body->muzzle_t = kMuzzleFlashDuration; body->recoil_t = kRecoilDuration; }
        if (net_) {
            net::Event e{}; e.kind = net::Event::NpcFire; e.from = self; e.to = uint32_t(i);
            e.a[0] = o.x; e.a[1] = o.y; e.a[2] = o.z; e.b[0] = d.x; e.b[1] = d.y; e.b[2] = d.z; e.v = hit ? 1.0f : 0.0f;
            net_->send_event(e);
        }
        if (lg()) log::infof("[wanted] %s %zu fires at player %u, %.0f m: %s", soldier ? "soldier" : "officer", i, tg->id, double(td), hit ? "HIT" : "miss");
        if (!hit) continue;
        if (tg->local) wanted_player_hit(sp.damage, o, d);
        else if (net_) {
            net::Event h{}; h.kind = net::Event::Hit; h.from = tg->id; h.to = tg->id;      // (his own machine hurts him; from = himself: nobody's kill - sharks.cpp does the same)
            h.a[0] = tg->chest.x; h.a[1] = tg->chest.y; h.a[2] = tg->chest.z; h.b[0] = d.x; h.b[1] = d.y; h.b[2] = d.z;
            h.v = glm::clamp(sp.damage, 1.0f, net::kMaxHitDamage);
            net_->send_event(h);
        }
    }

    // ---- THE HUNT, five times a second: the police cars that hunt, seen by them, arrests
    // (its clocks - the arrest, a unit held in traffic, the next car added, a unit's speed - count the time that really
    //  passed since the last tick: with a fixed 0.2 s they ran slow by a frame a tick, an arrest at 30 fps took a sixth longer)
    std::vector<npc::World::PoliceUnit>& pu = W.pu;
    pu.clear();
    W.hunt_t -= dt; W.hunt_acc += dt;
    const bool hunt_now = W.hunt_t <= 0.0f;
    const float hdt = std::clamp(W.hunt_acc, 0.01f, 1.0f);
    if (hunt_now) {
        W.hunt_t = 0.2f; W.hunt_acc = 0.0f;
        npc_->police_units(pu);
        // (seen by a police car: near, with a clear line - it is the officers' eyes too while they sit in it)
        for (const Target& t : targets)
            for (const auto& u : pu)
                if (glm::distance(u.pos, t.eye) < kCarSees && clear_line(u.pos + glm::vec3(0.0f, 1.3f, 0.0f), t.eye)) { seen_now[t.id] = true; break; }
        W.seen = seen_now;
    }
    for (auto& [id, s] : W.players) s.tick(dt, W.seen.count(id) > 0);
    if (std::none_of(W.players.begin(), W.players.end(), [](const auto& p) { return p.second.stars > 0; })) W.added = 0;      // (a new hunt, new reinforcements)
    if (hunt_now) {
        // which units hunt whom: the nearest ones to each wanted player, units_for(stars) of them
        std::vector<Unit> keep;
        std::vector<int> taken;
        for (const Target& t : targets) {
            const int st = stars_of(t.id);
            if (st <= 0) continue;
            const int want = wt::units_for(st);
            std::vector<std::pair<float, int>> cand;
            for (const auto& u : pu) {
                if (std::find(taken.begin(), taken.end(), u.id) != taken.end()) continue;
                const bool ours = wanted_owns_unit(u.id);
                if (u.dead) continue;                           // (its driver or its officer shot: it hunts nobody - its place is another unit's, and it is let go below)
                if (!ours && !u.able) continue;
                cand.push_back({ glm::distance(u.pos, t.eye) - (ours ? 150.0f : 0.0f), u.id });      // (one already on it keeps it)
            }
            std::sort(cand.begin(), cand.end());
            for (int k = 0; k < want && k < int(cand.size()); ++k) {
                Unit un; un.id = cand[size_t(k)].second; un.who = t.id;
                for (const Unit& o : W.units) if (o.id == un.id && o.who == t.id) un = o;
                keep.push_back(un); taken.push_back(un.id);
            }
            // (fewer than wanted from three stars, or the nearest more than 1.2 km off: one more joins the traffic out of
            //  sight - a new car, or in a full world a far one brought near - every 10 s at most)
            W.add_t -= hdt;
            const bool far_off = cand.empty() || cand.front().first > 1200.0f;
            if (((int(cand.size()) < want && st >= 3) || far_off) && W.added < kMaxAdded && W.add_t <= 0.0f) {
                W.add_t = 10.0f;
                const int id = npc_->add_police(t.eye, 450.0f);
                if (id >= 0) { ++W.added; log::infof("[wanted] a police car more joins the hunt: unit %d (%d added)", id, W.added); }
                else log::infof("[wanted] no police car could be added (no free road out of sight, or the world is full)");
            }
        }
        // released: those no longer wanted
        for (const Unit& o : W.units)
            if (std::find(taken.begin(), taken.end(), o.id) == taken.end()) { npc_->police_release(o.id); if (lg()) log::infof("[wanted] unit %d is let go", o.id); }
        W.units = keep;
        for (Unit& un : W.units) {
            const Target* t = nullptr;
            for (const Target& x : targets) if (x.id == un.who) t = &x;
            const npc::World::PoliceUnit* u = nullptr;
            for (const auto& x : pu) if (x.id == un.id) u = &x;
            if (!t || !u) continue;
            const glm::vec3 feet = t->eye - glm::vec3(0.0f, 1.6f, 0.0f);
            switch (u->state) {
            case 0:
                if (npc_->police_send(un.id, feet, 900.0f, 10.0f)) { un.sent = feet; log::infof("[wanted] unit %d sent after player %u, %.0f m away", un.id, un.who, double(glm::distance(u->pos, feet))); }
                break;
            case 1: {
                const float d = glm::distance(u->pos, feet);
                const float v = un.last.x < 1e8f ? glm::distance(glm::vec2(u->pos.x, u->pos.z), glm::vec2(un.last.x, un.last.z)) / hdt : 99.0f;
                un.last = u->pos;
                un.slow = d < kFootFrom && v < kSlowV ? un.slow + hdt : 0.0f;
                if (un.slow >= kSlowS && npc_->police_stop(un.id)) {
                    un.reach = d + 40.0f; un.slow = 0.0f;
                    log::infof("[wanted] unit %d held in traffic %.0f m off: it stops, its officer runs on", un.id, double(d));
                } else if (glm::distance(un.sent, feet) > kResend && npc_->police_send(un.id, feet, 900.0f, 10.0f)) un.sent = feet;
                break;
            }
            case 2:
                if (glm::distance(u->pos, feet) > std::max(kRecall, un.reach)) { npc_->police_release(un.id); un.sent = glm::vec3(1e9f); un.reach = kRecall; }
                else npc_->police_chase(un.id, feet, stars_of(un.who) >= wt::kOfficerFireStars ? 7.0f : 2.0f);      // (below that: he comes to arrest him)
                break;
            default: break;
            }
        }
        // ARRESTS: an officer (armed, not a soldier) beside a player who keeps still
        for (const Target& t : targets) {
            const int st = stars_of(t.id);
            float od = 1e9f;
            if (st > 0)
                for (const npc::View& v : npc_views_)
                    if (armed_view(v) && !is_soldier(v)) od = std::min(od, glm::distance(glm::vec2(v.pos.x, v.pos.z), glm::vec2(t.eye.x, t.eye.z)));
            if (!W.arrests[t.id].tick(hdt, st, od, glm::length(glm::vec2(t.vel.x, t.vel.z)), !t.in_car)) continue;
            const long long fine = (long long)(wt::kFinePerStar) * st;
            log::infof("[wanted] player %u ARRESTED with %d star(s): fined $%lld", t.id, st, fine);
            W.players[t.id].clear();
            if (t.local) { player_cash() = std::max(0LL, player_cash() - fine); hud_notice("BUSTED", 3.0f); }
            else if (net_) {
                net::Event e{}; e.kind = net::Event::Wanted; e.from = self; e.to = t.id; e.v = 0.0f; e.b[1] = float(fine);
                net_->send_event(e); W.told[t.id] = 0;
            }
        }
    }
    // ---- the clients told their level (when it changes, and every 3 s while they have one)
    if (net_) {
        W.tell_t -= dt;
        const bool again = W.tell_t <= 0.0f;
        if (again) W.tell_t = 3.0f;
        for (const Target& t : targets) {
            if (t.local) continue;
            const wt::State& s = W.players[t.id];
            const int code = s.stars * 2 + (s.searching() ? 1 : 0);
            auto it = W.told.find(t.id);
            if (it != W.told.end() && it->second == code && !(again && s.stars > 0)) continue;
            W.told[t.id] = code;
            net::Event e{}; e.kind = net::Event::Wanted; e.from = self; e.to = t.id; e.v = float(s.stars); e.b[0] = s.searching() ? 1.0f : 0.0f;
            net_->send_event(e);
        }
    }
    if (lg() && hunt_now && (W.log_t -= 0.2f) <= 0.0f) {
        W.log_t = 2.0f;
        for (const auto& [id, s] : W.players) {
            if (s.stars <= 0) continue;
            std::string us;
            for (const Unit& un : W.units) {
                if (un.who != id) continue;
                for (const auto& x : pu) if (x.id == un.id) { char b[96]; std::snprintf(b, sizeof(b), " unit %d %s %.0f m off", un.id, x.state == 0 ? "patrols" : x.state == 1 ? "on its way" : x.state == 2 ? "at him" : "leaving", double(glm::distance(x.pos, targets.empty() ? x.pos : targets[0].eye))); us += b; }
            }
            int engaged = 0;
            for (size_t i = 0; i < W.aim_until.size(); ++i) engaged += W.aim_until[i] >= float(W.clock) ? 1 : 0;
            log::infof("[wanted] player %u: %d star(s), %s%.0f s unseen; %d armed aiming; shots %d, hits %d; health %.0f;%s", id, s.stars, s.searching() ? "SEARCHING, " : "", double(s.unseen), engaged, W.shots, W.hits, double(mp_->health), us.empty() ? " no unit yet" : us.c_str());
        }
    }
}

}  // namespace vibe
