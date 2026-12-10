// CARS THAT STRIKE PEOPLE, BLASTS THAT THROW THEM (2026-12-03, the owner: "make it possible to hit people
// with a car. use proper physics"). The maths - what a blow gives a body - is npc/hit_physics.h; here it is
// found out who struck whom:
//
//   * THE NPC CARS (the traffic, the commuters, the ambulances, the lorries; on the machine that steps them).
//     Their drivers brake for people, and the one space's guard (npc/vehicle_space.h) never moves a car into
//     somebody. But a car that could not have stopped - with its driver on the brake over the gap that was
//     left it is still faster than a knock (2.5 m/s) when it reaches him - STRIKES him: the guard notes it
//     (VehicleSpace::Strike) and lets the car on; here the person becomes a body (npc_struck) that the car
//     - a solid thing for every fallen body, ragdoll.cpp corpse_obstacles - pushes and throws. The driver
//     stands on the brake and stays a few seconds (npc::World::push_car); the crowd hears a crash.
//     A PLAYER on foot struck that way (player_struck): hurt by the speed, knocked along; at no health left
//     he is back where the session began, as when shot.
//   * THE CAR A PLAYER DRIVES (on the driver's machine): its outline on the ground against everybody of the
//     NPC world on foot, swept a frame ahead. By the speed they close at (hit::blow_of): a touch is nothing;
//     under 2.5 m/s a BUMP - the person staggers and the car is stopped by him (its closing speed taken away:
//     it never passes through; the NPC world's people step out of a car's outline by themselves); from 2.5
//     m/s he is knocked down, from 5.5 m/s thrown - the car loses his share of the momentum (80 kg against its
//     own mass) and takes a dent from 30 km/h. From there the car's physical body meets the ragdoll (Jolt:
//     layers CAR and CORPSE): at speed the legs go first and the trunk comes down on the bonnet.
//   * A BLAST (npc_blast: a car that blows up): everybody within its reach is thrown away from it and up,
//     the fallen too - the only thing that throws; bullets never do.
// Hurt or dead by the speed (hit::car_kills: one in ten at 30 km/h, half at 55, nine in ten at 80; the same
// on every machine): the ambulance's case is somebody hurt or a body (Corpse::fate, medic_world.cpp).
// The network: the machine that saw the strike tells the others with Event::NpcHit (v >= 1: a car - b its
// velocity, a[0] the closing speed, a[1] its mass, v - 1 its front edge; v <= -1: a blast - b the throw).
//
// Hooks: VIBE_LOG_HITS=1 (every bump, every strike the guard noted); VIBE_NO_CAR_HITS=1 (as before: the guard
// stops every car dead, a player's car passes through people);
// VIBE_TEST_CAR_HIT=<frame>[,<km/h>[,<flat 0|1>[,<skip>]]] - at that frame the person on foot nearest the eye
//   is struck as by a car (1450 kg; flat 1: a bus, 11 t) coming from where the eye is at that speed (50; 0: the
//   four nearest at 10, 30, 50 and 80 km/h);
// VIBE_TEST_CAR_RUN=<frame>[,<km/h>] - at that frame the car this machine simulates (the player is put at its
//   wheel, feet off the pedals) is put 12 m from the nearest person on foot it has a clear run at, facing him, at that speed
//   (40): the whole way from the bumper to the body on the ground;
// VIBE_TEST_STEP_OUT=<frame> - at that frame the player is put on the road 2 m in front of the nearest NPC car
//   that drives faster than 8 m/s: the guard's strike and the player's hurt;
// VIBE_TEST_BLAST=<frame>[,<m>] - a blast (reach 7 m) that far (2.5 m) from the nearest person on foot, on the eye's side;
// VIBE_TEST_HIT_BURST=<frame>[,<bolts>] - from that frame, one bolt every other frame (30) through the trunk
//   of every body that lies, from the eye (VIBE_TEST_OLD_KNOCK=1: with the push a bolt had before).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/audio.h"
#include "engine/log.h"
#include "npc/car_kinds.h"
#include "npc/hit_physics.h"
#include "npc/npc.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

npc::VehicleSpace* vspace_ptr();       // (vehicle_space_world.cpp)

namespace {

struct Front { float mass, edge; };
// A kind of car as something that strikes: its mass and the height of its front edge above the road.
Front front_of_kind(int kind) {
    switch (kind) {
    case npc::kSportsCar: case npc::kRoadster: return { 1300.0f, 0.65f };
    case npc::kPickup: case npc::kSuv:         return { 2100.0f, 1.00f };
    case npc::kVan: case npc::kAmbulance:      return { 2600.0f, 1.15f };
    case npc::kTruck:                          return { 7500.0f, hit::kFlatFront };
    case npc::kTipper:                         return { 14000.0f, hit::kFlatFront };
    case npc::kBus:                            return { 11000.0f, hit::kFlatFront };
    default:                                   return { 1450.0f, hit::kBonnetEdge };
    }
}
Front front_of_dir(const std::string& dir, float mass) {
    const std::string name = dir.rfind('/') == std::string::npos ? dir : dir.substr(dir.rfind('/') + 1);      // ("assets/saloon")
    for (int k = 0; k < npc::kCarKinds; ++k) if (name == npc::kCarKind[k].dir) return { mass > 100.0f ? mass : front_of_kind(k).mass, front_of_kind(k).edge };
    if (name == npc::kMuscleDir) return { mass > 100.0f ? mass : 1620.0f, hit::kBonnetEdge };
    if (name == "banger") return { mass > 100.0f ? mass : 1380.0f, hit::kBonnetEdge };      // (2026-12-04: its push bar is at bumper height)
    return { mass > 100.0f ? mass : 1600.0f, 1.0f };      // (the jeep: a high, upright front)
}
bool log_hits() { static const bool on = std::getenv("VIBE_LOG_HITS") != nullptr; return on; }
bool hits_off() { static const bool off = std::getenv("VIBE_NO_CAR_HITS") != nullptr; return off; }
glm::vec3 flat_dir(glm::vec3 v, glm::vec3 fallback = glm::vec3(0.0f, 0.0f, -1.0f)) {
    v.y = 0.0f;
    const float L = glm::length(v);
    return L > 1e-4f ? v / L : fallback;
}
float player_cool = 0.0f;                       // seconds until this machine's player can be struck again
std::vector<float> bump_cool;                   // ... and each person bumped again (by view number)

}  // namespace

// Somebody of the NPC world on foot was struck by a car (its velocity, the speed they closed at, its mass,
// its front edge): knocked down or thrown, hurt or dead by the speed. The body drawn for him here falls from
// the pose it has (npc_pose: corpse_spawn with the blow), and he leaves the NPC world as somebody shot does.
// `tell`: this machine saw it - the others are told. False: nobody there to strike.
bool VulkanEngine::npc_struck(int agent, glm::vec3 car_vel, float closing, float car_mass, float edge, bool tell) {
    if (!npc_ || agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxViews) return false;
    const npc::View& v = npc_views_[size_t(agent)];
    if (v.kind != npc::Kind::Person || v.hidden || !std::isfinite(car_vel.x + car_vel.z + closing)) return false;
    const glm::vec3 dir = flat_dir(car_vel, glm::vec3(std::sin(v.yaw), 0.0f, -std::cos(v.yaw)));
    const hit::CarBlow blow = hit::car_blow(closing, car_mass);
    const bool dead = hit::car_kills(closing, uint32_t(v.id));
    const glm::vec3 at = v.pos - dir * 0.2f + glm::vec3(0.0f, std::min(edge, 1.2f) * 0.75f, 0.0f);      // (where the bumper met him)
    if (closing * 3.6f >= 25.0f) spawn_blood(at, dir, dead);
    const uint32_t id = uint32_t(v.id) + 1u;
    bool body = false;
    for (MpAvatar& av : npc_bodies_)
        if (av.id == id && av.present) {
            av.die = true; av.hit_kind = 1; av.hit_lives = !dead; av.hit_vel = dir * blow.person_gain; av.hit_edge = edge;
            av.hit_pos = at; av.hit_dir = dir; av.hit_power = 1.0f; av.hit_age = 0.0f;
            av.dying_st.yaw = v.yaw; av.dying_st.vx = 0.0f; av.dying_st.vz = 0.0f;
            body = true;
            break;
        }
    if (!body) { if (npc_->replica()) npc_gone_[agent] = 3.0f; else npc_->kill(agent); }
    // (the security centre: somebody run over - the police come as the ambulance does; security_world.cpp)
    security_report(4, v.pos, glm::clamp(0.45f + closing / 40.0f, 0.45f, 0.85f), 0.0f);
    // VIBE_TEST_HIT_SHOT=<frames> (with a screenshot asked for): the picture is taken that many frames after the FIRST
    // strike of the run - the body in the air over the bonnet, not the road before or after (the picture's fixed
    // frame never met the moment).
    if (static const char* hs = std::getenv("VIBE_TEST_HIT_SHOT"); hs && !opts_.screenshot_path.empty()) {
        static bool once = false;
        if (!once) { once = true; opts_.screenshot_after_frames = int(frame_number_) + std::max(1, std::atoi(hs)); log::infof("[hits] test: the picture is taken %d frames after this strike (frame %d)", std::max(1, std::atoi(hs)), opts_.screenshot_after_frames); }
    }
    if (tell && net_) {
        net::Event e{};
        e.kind = net::Event::NpcHit; e.from = net_->id(); e.to = uint32_t(agent);
        e.a[0] = closing; e.a[1] = car_mass; e.b[0] = car_vel.x; e.b[2] = car_vel.z; e.v = 1.0f + edge;
        net_->send_event(e);
    }
    log::infof("[hit] person %d struck by a car (%.0f kg, front edge %.2f m) at %.1f m/s (%.0f km/h): %s, leaves at %.1f m/s, %s; the car loses %.2f m/s%s",
               agent, double(car_mass), double(edge), double(closing), double(closing * 3.6f), hit::blow_of(closing) == hit::Blow::Throw ? "thrown" : "knocked down",
               double(blow.person_gain), dead ? "dead" : "hurt", double(blow.car_loss), body ? "" : " (no body drawn: gone at once)");
    return true;
}

// Touched by a car that creeps: a flinch and a push where it touched (npc_pose hands them to the animator).
void VulkanEngine::npc_bumped(int agent, glm::vec3 dir) {
    if (agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxViews) return;
    const npc::View& v = npc_views_[size_t(agent)];
    for (MpAvatar& av : npc_bodies_)
        if (av.id == uint32_t(v.id) + 1u && av.present) {
            av.hit_pos = v.pos + glm::vec3(0.0f, 0.75f, 0.0f) - dir * 0.2f; av.hit_dir = dir; av.hit_power = 0.7f; av.hit_age = 0.0f; ++av.hit_seq;
        }
}

// Thrown by a blast (one person; `vel`: what it gives him).
void VulkanEngine::npc_blasted(int agent, glm::vec3 vel) {
    if (!npc_ || agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxViews || !std::isfinite(vel.x + vel.y + vel.z)) return;
    const npc::View& v = npc_views_[size_t(agent)];
    if (v.kind != npc::Kind::Person || v.hidden) return;
    vel = hit::limit_speed(vel, 25.0f);
    const uint32_t id = uint32_t(v.id) + 1u;
    bool body = false;
    for (MpAvatar& av : npc_bodies_)
        if (av.id == id && av.present) {
            av.die = true; av.hit_kind = 2; av.hit_lives = false; av.hit_vel = vel; av.hit_edge = 0.0f;
            av.hit_pos = v.pos + glm::vec3(0.0f, 1.0f, 0.0f); av.hit_dir = flat_dir(vel); av.hit_power = 1.0f; av.hit_age = 0.0f;
            av.dying_st.yaw = v.yaw; av.dying_st.vx = 0.0f; av.dying_st.vz = 0.0f;
            body = true;
            break;
        }
    if (!body) { if (npc_->replica()) npc_gone_[agent] = 3.0f; else npc_->kill(agent); }
    log::infof("[hit] person %d thrown by a blast at %.1f m/s%s", agent, double(glm::length(vel)), body ? "" : " (no body drawn: gone at once)");
}

// A blast at `centre`: everybody of the NPC world on foot within `reach` is thrown (within 6/7 of it: killed;
// beyond, the blast is too weak to take anybody off his feet), and every body that lies there already.
void VulkanEngine::npc_blast(glm::vec3 centre, float reach, float at_centre) {
    if (npc_)
        for (size_t i = 0; i < npc_views_.size() && i < size_t(npc::kMaxViews); ++i) {
            const npc::View& v = npc_views_[i];
            if (v.kind != npc::Kind::Person || v.hidden) continue;
            const glm::vec3 mid = v.pos + glm::vec3(0.0f, 1.0f, 0.0f);
            if (glm::distance(mid, centre) >= reach * (6.0f / 7.0f)) continue;
            const glm::vec3 vel = hit::blast_velocity(centre, mid, reach, at_centre);
            npc_blasted(int(i), vel);
            if (net_) {
                net::Event e{};
                e.kind = net::Event::NpcHit; e.from = net_->id(); e.to = uint32_t(i);
                e.b[0] = vel.x; e.b[1] = vel.y; e.b[2] = vel.z; e.v = -1.0f;
                net_->send_event(e);
            }
        }
    if (!physics_) return;
    for (Corpse& c : corpses_) {
        if (!c.rag) continue;
        glm::vec3 pel = c.p0[0]; glm::quat q;
        physics_->ragdoll_part(c.rag, 0, pel, q);
        const glm::vec3 vel = hit::blast_velocity(centre, pel + glm::vec3(0.0f, 0.3f, 0.0f), reach, at_centre);
        if (glm::length(vel) < 0.5f) continue;
        for (int k = 0; k < kCorpseParts; ++k) {
            glm::vec3 p = c.p0[k];
            physics_->ragdoll_part(c.rag, size_t(k), p, q);
            physics_->ragdoll_impulse(c.rag, size_t(k), vel * c.mass[k], p);
        }
        c.blow = 2;       // (thrown: no longer held to a fall's speeds)
    }
}

// This machine's player, on foot, struck by a car: hurt by the speed, knocked along; with no health left,
// back where the session began (as when shot: multiplayer.cpp).
void VulkanEngine::player_struck(glm::vec3 car_vel, float closing, float car_mass) {
    if (player_cool > 0.0f || fly_mode_ || jeep_driving() || jeep_ride_ >= 0 || !mp_) return;
    player_cool = 1.5f;
    const glm::vec3 dir = flat_dir(car_vel);
    const hit::CarBlow blow = hit::car_blow(closing, car_mass);
    const float dmg = hit::car_damage(closing);
    player_.velocity += dir * blow.person_gain + glm::vec3(0.0f, std::min(1.5f + 0.15f * blow.person_gain, 4.5f), 0.0f);
    player_.on_ground = false;
    mp_->health -= dmg;
    mp_->hurt = 1.0f;
    ++body_hit_seq_;
    body_hit_dir_ = dir;
    if (audio_) audio_->play_local(ClipID::Impact, 1.0f);
    view_shake_add(0.25f + cam_shake::trauma_of(closing), dir, "struck by a car on foot");      // (engine/cam_shake.h)
    log::infof("[hit] the player struck by a car (%.0f kg) at %.1f m/s (%.0f km/h): knocked along at %.1f m/s, hurt %.0f, health left %.0f", double(car_mass), double(closing), double(closing * 3.6f),
               double(blow.person_gain), double(dmg), double(std::max(mp_->health, 0.0f)));
    if (mp_->health > 0.0f) return;
    if (net_) {
        net::Event d{}; d.kind = net::Event::Death; d.from = net_->id(); d.to = net_->id();
        net_->send_event(d);
        mp_feed(net_->name_of(net_->id()) + " was run over");
    }
    if (glm::dot(mp_->spawn, mp_->spawn) > 1.0f) {
        player_.position = mp_->spawn;
        player_.velocity = glm::vec3(0.0f);
        prev_player_position_ = player_.position;
        player_.crouch_factor = 0.0f;
        player_.step_smooth_offset = 0.0f; player_.step_smooth_vel = 0.0f; player_.step_smooth_prev = 0.0f;
        player_.on_ground = false;
    }
    body_reload_left_ = 0.0f;
    mp_->health = 100.0f;
    wanted_died(net_ ? net_->id() : 0u);      // (WANTED: death clears the stars)
}

void VulkanEngine::car_hits_tick(float dt) {
    if (!npc_) return;
    player_cool = std::max(player_cool - dt, 0.0f);
    if (bump_cool.size() != size_t(npc::kMaxViews)) bump_cool.assign(size_t(npc::kMaxViews), 0.0f);
    for (float& b : bump_cool) b = std::max(b - dt, 0.0f);
    npc::VehicleSpace* S = vspace_ptr();
    const bool authority = !npc_->replica();

    // ---- the NPC cars' strikes (noted by the guard while the systems stepped)
    if (S && authority) {
        S->set_strikes(!hits_off());
        std::vector<npc::VehicleSpace::Strike> strikes;
        S->take_strikes(strikes);
        for (const npc::VehicleSpace::Strike& k : strikes) {
            // what struck: its kind (mass, front) and its view (the driver's reaction)
            const npc::VSys vsys = npc::vs_sys(k.vehicle);
            const uint32_t vi = npc::vs_index(k.vehicle);
            int car_view = -1;
            Front fr = front_of_kind(npc::kSaloon);
            if (vsys == npc::VSys::Traffic) car_view = int(vi);
            else if (vsys == npc::VSys::Commute) car_view = npc::kMaxAgents + 2 * int(vi);
            else if (vsys == npc::VSys::Medic) fr = front_of_kind(npc::kAmbulance);
            else if (vsys == npc::VSys::Quarry) fr = front_of_kind(npc::kTipper);
            if (car_view >= 0 && size_t(car_view) < npc_views_.size() && npc_views_[size_t(car_view)].kind == npc::Kind::Car) {
                const npc::View& cv = npc_views_[size_t(car_view)];
                fr = front_of_kind((cv.style & npc::kCarBus) ? int(npc::kBus) : npc::car_kind(cv.look));
            }
            const glm::vec3 vel(k.vel.x, 0.0f, k.vel.y);
            const npc::VSys psys = npc::vs_sys(k.person);
            const uint32_t pi = npc::vs_index(k.person);
            if (psys == npc::VSys::Walker) {
                // (the feet as npc_tick listed them: this machine's player first if on foot, then the others)
                const bool local_on_foot = !jeep_driving() && jeep_ride_ < 0 && !fly_mode_;
                if (pi == 0 && local_on_foot) player_struck(vel, k.closing, fr.mass);
                else if (mp_ && net_) {
                    uint32_t n = local_on_foot ? 1u : 0u;
                    for (const MpAvatar& a : mp_->avatars) {
                        if (!(a.id && a.present && !a.seated && a.ride == 0 && !a.corpse)) continue;
                        if (n++ != pi) continue;
                        // (another player: told as a hit, by the damage - their own machine takes it from their health)
                        net::Event e{};
                        e.kind = net::Event::Hit; e.from = net_->id(); e.to = a.id;
                        e.a[0] = a.st.px; e.a[1] = a.st.py; e.a[2] = a.st.pz;
                        const glm::vec3 d = flat_dir(vel);
                        e.b[0] = d.x; e.b[1] = d.y; e.b[2] = d.z; e.v = glm::clamp(hit::car_damage(k.closing), 1.0f, net::kMaxHitDamage);
                        net_->send_event(e);
                        break;
                    }
                }
                if (log_hits()) log::infof("[hit] the guard: %s struck a player on foot at %.1f m/s", npc::VehicleSpace::name(k.vehicle).c_str(), double(k.closing));
                continue;
            }
            const int agent = pi < uint32_t(npc::kMaxAgents) ? int(pi) : pi >= 100000u ? npc::kMaxAgents + 2 * int(pi - 100000u) + 1 : -1;
            if (log_hits()) log::infof("[hit] the guard: %s could not stop for person %d (%.1f m/s when it reached him)", npc::VehicleSpace::name(k.vehicle).c_str(), agent, double(k.closing));
            if (!npc_struck(agent, vel, k.closing, fr.mass, fr.edge, true)) { S->unstrike(k.person); continue; }
            // the driver: on the brake, and he stays a few seconds; everybody near hears it
            const hit::CarBlow blow = hit::car_blow(k.closing, fr.mass);
            if (car_view >= 0) npc_->push_car(car_view, -flat_dir(vel) * std::max(blow.car_loss, 3.5f), 0.0f);
            npc::Threat t; t.pos = glm::vec3(k.at.x, k.y, k.at.y); t.loud = 118.0f; t.kind = npc::ThreatKind::Crash;
            npc_->threat(t);
        }
    }

    // ---- THE FALLEN ARE IN THE ONE SPACE (the stepping machine's): somebody lying on a road is somebody the
    // drivers see and stop for, and the guard moves no car into - they drove through a body at full speed, and
    // a car's solid body in the physics threw it. From a second and a half after the fall (the car that struck
    // him is not stopped dead by his body in the air), not the body held in a car's seat. Never struck again
    // (keys from 300000: over VehicleSpace's limit). VIBE_NO_BODY_STOP=1: as before.
    if (S && authority) {
        static const bool no_stop = std::getenv("VIBE_NO_BODY_STOP") != nullptr;
        for (size_t ci = 0; ci < corpses_.size(); ++ci) {
            const Corpse& c = corpses_[ci];
            const uint32_t key = npc::vs_key(npc::VSys::People, 300000u + uint32_t(ci));
            if (no_stop || !c.rag || c.car_pin || c.age < 1.5f || !physics_) { S->drop(key); continue; }
            glm::vec3 pel = c.p0[0]; glm::quat q;
            physics_->ragdoll_part(c.rag, 0, pel, q);
            S->put(npc::vs_box(key, glm::vec3(pel.x, people_ground(pel.x, pel.z), pel.z), 0.0f, 0.5f, 0.5f, 0.0f, npc::kVsPerson));
        }
    }

    // ---- the car this machine simulates against everybody on foot
    if (!hits_off() && jeep_ && jeep_->posed && jeep_->spawned && physics_ && physics_->vehicle_exists() && (jeep_->driving || jeep_->net_mine)) {
        const JeepState& J = *jeep_;
        const glm::vec3 cv = J.st.velocity;
        const float sp = glm::length(glm::vec2(cv.x, cv.z));
        if (sp >= 0.05f && std::isfinite(sp)) {
            float hx, z0, z1; J.body_box(hx, z0, z1);
            const float hl = 0.5f * (z1 - z0);
            const glm::vec3 c(J.st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
            const glm::vec3 right = flat_dir(glm::vec3(J.st.body[0]), glm::vec3(1.0f, 0.0f, 0.0f)), fwd = flat_dir(-glm::vec3(J.st.body[2]));
            const Front fr = front_of_dir(J.dir, J.tune.mass);
            for (size_t i = 0; i < npc_views_.size() && i < size_t(npc::kMaxViews); ++i) {
                const npc::View& v = npc_views_[i];
                if (v.kind != npc::Kind::Person || v.hidden || v.act == npc::Act::CarEnter || v.act == npc::Act::CarExit) continue;
                const glm::vec3 d = v.pos - c;
                if (std::abs(d.x) > 12.0f || std::abs(d.z) > 12.0f || d.y > 1.2f || d.y < -3.0f) continue;      // (his feet against the car's body: on a bridge above, in a cellar below - no)
                const float lx = glm::dot(d, right), lz = glm::dot(d, fwd);
                const float qx = glm::clamp(lx, -hx, hx), qz = glm::clamp(lz, -hl, hl);
                const float gap = glm::length(glm::vec2(lx - qx, lz - qz)) - 0.25f;
                if (gap > std::max(sp * dt, 0.04f)) continue;
                const glm::vec3 pv = glm::vec3(std::sin(v.yaw), 0.0f, -std::cos(v.yaw)) * v.speed;
                const glm::vec3 rel = glm::vec3(cv.x, 0.0f, cv.z) - pv;
                // (the way of the blow: out of the car's outline toward him; right inside it, the way they close)
                const glm::vec3 n = gap > -0.24f ? flat_dir(right * (lx - qx) + fwd * (lz - qz), flat_dir(rel)) : flat_dir(rel);
                const float closing = glm::dot(rel, n);
                const hit::Blow b = hit::blow_of(closing);
                if (closing < 0.02f) continue;
                const glm::vec3 at = c + right * qx + fwd * qz + glm::vec3(0.0f, 0.5f, 0.0f);
                if (b == hit::Blow::None || b == hit::Blow::Bump) {
                    // he stops the car (its closing speed is taken away: it never passes through him), and - more than a touch - staggers
                    physics_->vehicle_impulse(-n * (fr.mass * closing), at);
                    if (b == hit::Blow::Bump && bump_cool[i] <= 0.0f) {
                        bump_cool[i] = 1.0f;
                        npc_bumped(int(i), n);
                        if (log_hits()) log::infof("[hit] the car bumped person %zu at %.1f m/s: he staggers, the car is stopped", i, double(closing));
                    }
                    continue;
                }
                if (!npc_struck(int(i), n * closing, closing, fr.mass, fr.edge, true)) continue;
                wanted_crime(net_ ? net_->id() : 0u, hit::car_kills(closing, uint32_t(v.id)) ? 2 : 1, v.pos);      // (WANTED: the player's car struck somebody - hurt 2 stars, killed 3)
                const hit::CarBlow blow = hit::car_blow(closing, fr.mass);
                physics_->vehicle_impulse(-n * (fr.mass * blow.car_loss), at);
                if (cdmg_) {
                    if (cdmg_->bangs.size() < 32) cdmg_->bangs.push_back({ at, std::min(closing * 0.5f, 6.0f), 0.0f });      // (a thud: CarDamageState::sound)
                    if (closing * 3.6f >= 30.0f) cdmg_->hit(J, at, n, closing * 0.3f, 0.0f, "struck somebody");            // (a person dents a car as a third of that speed against a car would)
                }
                if (authority) { npc::Threat t; t.pos = v.pos; t.loud = 118.0f; t.kind = npc::ThreatKind::Crash; npc_->threat(t); }
            }
        }
    }

    // ---- hooks
    auto on_foot_nearest = [&]() {
        std::vector<std::pair<float, int>> who;
        for (const MpAvatar& a : npc_bodies_)
            if (a.present && a.id >= 1 && a.id <= uint32_t(npc::kMaxViews) && a.id <= npc_views_.size() && !npc_views_[a.id - 1].hidden && npc_views_[a.id - 1].pose != npc::Pose::Sit)
                who.push_back({ glm::distance(npc_views_[a.id - 1].pos, current_frame_view_.eye_pos), int(a.id) - 1 });
        std::sort(who.begin(), who.end());
        return who;
    };
    if (static const char* th = std::getenv("VIBE_TEST_CAR_HIT"); th) {
        int at = 0, flat = 0, skip = 0; float kmh = 50.0f;
        std::sscanf(th, "%d,%f,%d,%d", &at, &kmh, &flat, &skip);
        if (int(frame_number_) == at) {
            const auto who = on_foot_nearest();
            if (size_t(skip) >= who.size()) log::warnf("[hit] test: nobody on foot near to strike");
            else if (kmh <= 0.0f) {
                // (0 km/h: the four nearest at 10, 30, 50 and 80 km/h - the throw by the speed, in one run)
                const float sweep[4] = { 10.0f, 30.0f, 50.0f, 80.0f };
                for (size_t j = 0; j < 4 && size_t(skip) + j < who.size(); ++j) {
                    const int ag = who[size_t(skip) + j].second;
                    const Front fr = front_of_kind(flat ? int(npc::kBus) : int(npc::kSaloon));
                    const glm::vec3 dir = flat_dir(npc_views_[size_t(ag)].pos - current_frame_view_.eye_pos);
                    log::infof("[hit] test: person %d at (%.1f, %.1f) struck at %.0f km/h by a %s", ag, npc_views_[size_t(ag)].pos.x, npc_views_[size_t(ag)].pos.z, double(sweep[j]), flat ? "bus" : "car");
                    npc_struck(ag, dir * (sweep[j] / 3.6f), sweep[j] / 3.6f, fr.mass, fr.edge, true);
                }
            } else {
                const npc::View& v = npc_views_[size_t(who[size_t(skip)].second)];
                const Front fr = front_of_kind(flat ? int(npc::kBus) : int(npc::kSaloon));
                const glm::vec3 dir = flat_dir(v.pos - current_frame_view_.eye_pos);
                log::infof("[hit] test: person %d, %.1f m off, struck at %.0f km/h by a %s", who[size_t(skip)].second, double(who[size_t(skip)].first), double(kmh), flat ? "bus" : "car");
                npc_struck(who[size_t(skip)].second, dir * (kmh / 3.6f), kmh / 3.6f, fr.mass, fr.edge, true);
            }
        }
    }
    if (static const char* tr = std::getenv("VIBE_TEST_CAR_RUN"); tr && jeep_ && physics_ && physics_->vehicle_exists()) {
        int at = 0; float kmh = 40.0f;
        std::sscanf(tr, "%d,%f", &at, &kmh);
        static glm::vec3 run_dir(0.0f), run_from(0.0f); static bool run_keep = false;
        if (int(frame_number_) == at) {
            const auto who = on_foot_nearest();
            bool done = false;
            // (2026-12-03: two passes. The strict one asked for 20 m of ground level to 12 cm and no ray touched at
            //  22 cm - a forecourt that drains, a kerb, a slope of one in a hundred failed it, and the hook never found
            //  anybody at the station. The second pass takes a run whose ground rises or falls gently - no step of more
            //  than 12 cm in half a metre - and looks for what is solid at bumper and chest height only.)
            int n_far = 0, n_solid = 0, n_step = 0;
            for (int pass = 0; pass < 2 && !done; ++pass)
            for (size_t w = 0; w < who.size() && !done; ++w) {
                const npc::View& v = npc_views_[size_t(who[w].second)];
                for (int a = 0; a < 16 && !done; ++a) {
                    const float ang = float(a) * 0.3926991f;
                    const glm::vec3 dir(std::sin(ang), 0.0f, -std::cos(ang));
                    glm::vec3 from = v.pos - dir * 12.0f;
                    from.y = people_ground(from.x, from.z);
                    if (std::abs(from.y - v.pos.y) > (pass ? 1.2f : 0.4f)) { n_far += pass; continue; }
                    // (a clear run: nothing solid on the way, the ground no step)
                    bool clear = true;
                    const glm::vec3 side(-dir.z, 0.0f, dir.x);
                    if (!pass) {
                        for (float h : { 0.22f, 0.6f, 1.2f })
                            for (float o : { -1.15f, 0.0f, 1.15f }) { const auto r = physics_->raycast_static(from + glm::vec3(0.0f, h, 0.0f) - dir * 3.0f + side * o, dir, o == 0.0f ? 14.5f : 20.0f); if (r.hit) clear = false; }
                        for (float s = -3.0f; s < 17.0f && clear; s += 0.5f) if (std::abs(people_ground(from.x + dir.x * s, from.z + dir.z * s) - v.pos.y) > 0.12f) clear = false;
                    } else {
                        // (rays from the car's start to the person, along the ground's own line, at bumper and chest height)
                        const glm::vec3 to(v.pos.x, v.pos.y, v.pos.z);
                        for (float h : { 0.55f, 1.2f })
                            for (float o : { -1.0f, 0.0f, 1.0f }) {
                                const glm::vec3 p0 = from + glm::vec3(0.0f, h, 0.0f) - dir * 2.5f + side * o;
                                const glm::vec3 p1 = to + glm::vec3(0.0f, h, 0.0f) - dir * 0.6f + side * o;
                                const glm::vec3 d = p1 - p0; const float l = glm::length(d);
                                const auto r = physics_->raycast_static(p0, d / l, l);
                                if (r.hit) clear = false;
                            }
                        if (!clear) ++n_solid;
                        float g0 = people_ground(from.x - dir.x * 3.0f, from.z - dir.z * 3.0f);
                        for (float s = -2.5f; s < 14.0f && clear; s += 0.5f) { const float g = people_ground(from.x + dir.x * s, from.z + dir.z * s); if (std::abs(g - g0) > 0.12f) { clear = false; ++n_step; } g0 = g; }
                    }
                    if (!clear) continue;
                    // (at the height it rides at over its ground now; the physics' yaw turns the other way than a view's)
                    const float ride = jeep_->posed ? glm::clamp(jeep_->st.body[3].y - people_ground(jeep_->st.body[3].x, jeep_->st.body[3].z), 0.2f, 1.5f) : 0.7f;
                    from.y += ride + 0.05f;
                    physics_->vehicle_teleport(from, -ang);
                    jeep_->driving = true; jeep_->net_mine = true; jeep_->cam_init = false;      // (at its wheel, feet off the pedals: it rolls on)
                    // (through its centre of mass: given at the ground under it, a third of the push went into pitching it nose down)
                    physics_->vehicle_push(dir * (jeep_->tune.mass * kmh / 3.6f));      // (it stood after the teleport)
                    run_dir = dir; run_from = from; run_keep = true;
                    log::infof("[hit] test: the car (%s, %.0f kg) put 12 m from person %d at (%.1f, %.1f, %.1f), driven at him at %.0f km/h", jeep_->dir.c_str(), double(jeep_->tune.mass), who[w].second, v.pos.x, v.pos.y, v.pos.z, double(kmh));
                    done = true;
                }
            }
            if (!done) log::warnf("[hit] test: nobody on foot with a clear run of 12 m at him (%d on foot; of their runs %d begin too high or low, %d meet something solid, %d cross a step)", int(who.size()), n_far, n_solid, n_step);
        }
        // (2026-12-03: it KEEPS that speed up to a metre before him. Without a foot on the pedal the car's own drag and
        //  its brake took 75 km/h down to 19 within the 12 m, nose down: every run struck at a walking pace.)
        if (run_keep && jeep_->posed) {
            const glm::vec3 p(jeep_->st.body[3]);
            const float gone = glm::dot(p - run_from, run_dir), v = glm::dot(jeep_->st.velocity, run_dir);
            if (gone > 12.0f - 3.3f || int(frame_number_) - at > 600) run_keep = false;      // (its bumper is a metre from him)
            else if (v < kmh / 3.6f) physics_->vehicle_push(run_dir * (jeep_->tune.mass * std::min(kmh / 3.6f - v, 2.0f)));
        }
        if (const int f = int(frame_number_) - at; f > 0 && f <= 120 && f % 10 == 0 && jeep_->posed)
            log::infof("[hit] test: the car at (%.1f, %.1f, %.1f), %.1f m/s", jeep_->st.body[3].x, jeep_->st.body[3].y, jeep_->st.body[3].z, double(glm::length(jeep_->st.velocity)));
    }
    if (static const char* ts = std::getenv("VIBE_TEST_STEP_OUT"); ts && int(frame_number_) == std::atoi(ts)) {
        int best = -1; float bd = 1e9f;
        for (size_t i = 0; i < npc_views_.size(); ++i) {
            const npc::View& v = npc_views_[i];
            if (v.kind != npc::Kind::Car || v.hidden || v.pose != npc::Pose::Drive || v.speed < 8.0f) continue;
            const float d = glm::distance(v.pos, current_frame_view_.eye_pos);
            if (d < bd) { bd = d; best = int(i); }
        }
        if (best < 0) log::warnf("[hit] test: no car that drives faster than 8 m/s to step out in front of");
        else {
            const npc::View& v = npc_views_[size_t(best)];
            const glm::vec3 f(std::sin(v.yaw), 0.0f, -std::cos(v.yaw));
            glm::vec3 p = v.pos + f * (npc::kCarKind[npc::car_kind(v.look)].half_l + 2.0f);
            p.y = people_ground(p.x, p.z) + game::Player::kHalfExtents.y + 0.02f;
            player_.position = p; player_.velocity = glm::vec3(0.0f); prev_player_position_ = p;
            log::infof("[hit] test: the player put 2 m in front of car %d, which drives %.1f m/s (%.0f km/h), at (%.1f, %.1f, %.1f)", best, double(v.speed), double(v.speed * 3.6f), p.x, p.y, p.z);
        }
    }
    if (static const char* tb = std::getenv("VIBE_TEST_BLAST"); tb) {
        int at = 0; float off = 2.5f;
        std::sscanf(tb, "%d,%f", &at, &off);
        if (int(frame_number_) == at) {
            const auto who = on_foot_nearest();
            glm::vec3 p = current_frame_view_.eye_pos + flat_dir(glm::vec3(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw))) * 6.0f;
            if (!who.empty()) { const glm::vec3 q = npc_views_[size_t(who[0].second)].pos; p = q + flat_dir(current_frame_view_.eye_pos - q) * off; }
            p.y = people_ground(p.x, p.z) + 0.3f;
            log::infof("[hit] test: a blast at (%.1f, %.1f, %.1f), reach 7 m", p.x, p.y, p.z);
            spawn_explosion(p, 0.8f, true);
            npc_blast(p, 7.0f, 11.0f);
        }
    }
    if (static const char* tu = std::getenv("VIBE_TEST_HIT_BURST"); tu && physics_) {
        int at = 0, n = 30;
        std::sscanf(tu, "%d,%d", &at, &n);
        const int f = int(frame_number_) - at;
        if (f >= 0 && f < 2 * n && (f % 2) == 0) {
            int hits = 0;
            for (Corpse& c : corpses_) {
                if (!c.rag) continue;
                glm::vec3 p = c.p0[1]; glm::quat q;
                physics_->ragdoll_part(c.rag, 1, p, q);
                const glm::vec3 from = current_frame_view_.eye_pos;
                glm::vec3 h;
                if (corpse_bolt_hits(from, p + glm::normalize(p - from) * 0.5f, h)) ++hits;
            }
            if (f == 0) log::infof("[hit] test: a burst of %d bolts at every body that lies (%d now), one every other frame", n, hits);
        }
        if (f == 2 * n + 150)
            for (const Corpse& c : corpses_) {
                if (!c.rag) continue;
                glm::vec3 p = c.p0[0]; glm::quat q;
                physics_->ragdoll_part(c.rag, 0, p, q);
                log::infof("[hit] test: after the burst a body lies %.1f m from where it fell (the furthest it was: %.1f m), top speed %.1f m/s", double(glm::distance(p, c.p0[0])), double(c.went), double(c.fastest));
            }
    }
}

}  // namespace vibe
