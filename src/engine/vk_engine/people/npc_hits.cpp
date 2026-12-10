// Shooting the NPC world's people (split out of npc_world.cpp, 2026-11-27 review): a bolt against
// the people drawn on this screen (npc_bolt_hits), a hit shown at once and passed on (npc_hit,
// Event::NpcHit), the test hook that shoots somebody (npc_test_input), the network events about
// the people and their cars (npc_event), and the blood (spawn_blood, blood_update).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/net/net_anim.h"
#include "engine/terrain.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "game/collision.h"
#include "npc/npc.h"
#include "npc/hit_physics.h"
#include "npc/armed.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace vibe {

// A bolt of ours against the station's people (combat.cpp, beside mp_bolt_hits): whoever is on
// foot or on a seat can be shot - by any player. The shooter decides the hit against what is
// drawn on the shooter's screen (as for players), shows it at once (npc_hit) and tells
// everybody (Event::NpcHit); every machine shows the same, and the machine whose NPC world is
// the world takes that person out of it.
bool VulkanEngine::npc_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit) {
    if (static const bool lg = std::getenv("VIBE_LOG_NPC") != nullptr; lg) log::infof("[npc] bolt (%.2f %.2f %.2f) -> (%.2f %.2f %.2f), %zu views", a.x, a.y, a.z, b.x, b.y, b.z, npc_views_.size());
    if (!npc_ || npc_views_.empty()) return false;
    const glm::vec3 lo = glm::min(a, b) - glm::vec3(1.0f, 2.2f, 1.0f), hi = glm::max(a, b) + glm::vec3(1.0f, 1.2f, 1.0f);
    int best = -1; float bt = 2.0f;
    for (size_t i = 0; i < npc_views_.size(); ++i) {
        const npc::View& v = npc_views_[i];
        if (v.kind != npc::Kind::Person || v.hidden) continue;
        if (v.pos.x < lo.x || v.pos.x > hi.x || v.pos.z < lo.z || v.pos.z > hi.z || v.pos.y < lo.y || v.pos.y > hi.y) continue;
        // (standing: the feet to the head; on a seat: `pos` is the seat's top - the legs below it, the trunk above)
        const bool sits = v.pose == npc::Pose::Sit;
        const glm::vec3 mn = v.pos + glm::vec3(-0.30f, sits ? -0.45f : 0.0f, -0.30f), mx = v.pos + glm::vec3(0.30f, sits ? 0.95f : 1.82f, 0.30f);
        float t = 0.0f;
        if (collision::segment_aabb(a, b, mn, mx, t) && t < bt) { bt = t; best = int(i); }
    }
    // Whoever sits in a car that is shown - the driver, the one beside him: the body drawn there
    // (its head and trunk). A driver nobody of the NPC world sits for goes by his car's number.
    for (const MpAvatar& av : npc_bodies_) {
        if (!av.present || !av.id) continue;
        const int agent = av.id >= 1000u ? int(av.id - 1000u) : int(av.id) - 1;
        if (agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxViews) continue;
        if (av.id < 1000u && !npc_views_[size_t(agent)].hidden) continue;      // (on foot: above)
        const glm::vec3 mn = av.eye + glm::vec3(-0.27f, -0.70f, -0.27f), mx = av.eye + glm::vec3(0.27f, 0.22f, 0.27f);
        float t = 0.0f;
        if (collision::segment_aabb(a, b, mn, mx, t) && t < bt) { bt = t; best = agent; }
    }
    if (best < 0) return false;
    hit = a + (b - a) * bt;
    const glm::vec3 dir = glm::normalize(b - a + glm::vec3(1e-6f, 0.0f, 0.0f));
    {   // (WANTED: somebody shot - three stars; an armed one, an officer or a soldier, four. A client's: the host counts it from its NpcHit)
        const npc::View& v = npc_views_[size_t(best)];
        const bool armed = npc::armed::armed_now(v) || npc::is_police(v.kind == npc::Kind::Car ? npc::driver_look(v.look, v.style) : v.look);
        wanted_crime(net_ ? net_->id() : 0u, armed ? 3 : 2, hit);
    }
    npc_hit(best, hit, dir);
    if (net_) {
        net::Event e{};
        e.kind = net::Event::NpcHit; e.from = net_->id(); e.to = uint32_t(best);
        e.a[0] = hit.x; e.a[1] = hit.y; e.a[2] = hit.z; e.b[0] = dir.x; e.b[1] = dir.y; e.b[2] = dir.z;
        net_->send_event(e);
    }
    mp_->hitmark = 0.25f;
    return true;
}

// Somebody was shot - by this machine's player or (told by the network) by another's. Blood
// where it hit; the body that is drawn for that person here is told to fall (npc_pose hands it
// to the physics, each machine its own fall from the same pose); and the person leaves the NPC
// world: the authority's kill(), which the copies follow. Until a copy has followed, the person
// is kept from being drawn again beside their own body (npc_gone_).
void VulkanEngine::npc_hit(int agent, glm::vec3 hit, glm::vec3 dir) {
    if (!npc_ || agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxViews) return;
    const npc::View& v = npc_views_[size_t(agent)];
    // Who: somebody on foot or on a seat; somebody in a car (hidden, with a car); or - `agent`
    // is a car - the driver of a car that drives with nobody of the NPC world at its wheel.
    const bool phantom = v.kind == npc::Kind::Car;
    const npc::View* car = phantom ? &v : (v.hidden && size_t(v.car) < npc_views_.size()) ? &npc_views_[v.car] : nullptr;
    if (phantom ? (v.hidden || v.pose != npc::Pose::Drive || npc_nodriver_[agent] > 0.0f) : (v.hidden && !car)) return;       // (gone already: two players shot the same one)
    spawn_blood(hit, dir, true);      // (one shot kills: a pool under the body)
    const uint32_t id = phantom ? 1000u + uint32_t(v.id) : uint32_t(v.id) + 1u;
    bool body = false;
    for (MpAvatar& av : npc_bodies_)
        if (av.id == id && av.present) {
            avatar_wound(av, hit, dir);
            av.die = true; av.hit_kind = 0; av.hit_pos = hit; av.hit_dir = dir; av.hit_power = 1.0f; av.hit_age = 0.0f;
            av.dying_st.yaw = v.yaw;
            av.dying_st.vx = car ? std::sin(car->yaw) * car->speed : 0.0f;       // (in a car: the body goes on as the car went)
            av.dying_st.vz = car ? -std::cos(car->yaw) * car->speed : 0.0f;
            body = true;
            break;
        }
    if (!body) {
        if (npc_->replica()) (phantom ? npc_nodriver_ : npc_gone_)[agent] = 3.0f; else npc_->kill(agent);
    }
    log::infof("[npc] %s %d shot at (%.1f, %.1f, %.1f)%s%s", phantom ? "the driver of car" : "person", agent, hit.x, hit.y, hit.z, car && !phantom ? " in a car" : "", body ? "" : " (no body drawn: gone at once)");
}

// VIBE_TEST_NPC_SHOOT=<frame>[,<who>[,<skip>]]: at that frame the player turns to somebody of
// the NPC world and fires one shot - a real bolt out of the gun, so the whole way from the
// trigger to the body on the ground is what is tested (VIBE_TEST_NPC_KILL calls npc_hit
// itself). who 0: the nearest on foot or on a seat; 1: the nearest who sits in a car (aimed
// ahead of it by the bolt's flight time). skip: after that many nearer ones. Called from
// loop_test_input, before the weapons.
void VulkanEngine::npc_test_input(InputFrame& in) {
    static const char* spec = std::getenv("VIBE_TEST_NPC_SHOOT");
    if (!spec || !npc_) return;
    int at = 0, who = 0, skip = 0;
    std::sscanf(spec, "%d,%d,%d", &at, &who, &skip);
    if (int(frame_number_) != at) return;
    const glm::vec3 eye = player_.eye_position();
    struct Target { float d; glm::vec3 p, v; int agent; };
    std::vector<Target> ts;
    for (const MpAvatar& a : npc_bodies_) {
        if (!a.present || !a.id) continue;
        const bool phantom = a.id >= 1000u;
        const int agent = phantom ? int(a.id - 1000u) : int(a.id) - 1;
        if (agent < 0 || size_t(agent) >= npc_views_.size()) continue;
        const npc::View& v = npc_views_[size_t(agent)];
        const bool in_car = phantom || v.hidden;
        if (in_car != (who == 1)) continue;
        const npc::View& mv = (!phantom && v.hidden && size_t(v.car) < npc_views_.size()) ? npc_views_[v.car] : v;
        const glm::vec3 p = in_car ? a.eye - glm::vec3(0.0f, 0.25f, 0.0f) : v.pos + glm::vec3(0.0f, v.pose == npc::Pose::Sit ? 0.45f : 1.25f, 0.0f);
        // (only somebody the bolt can reach: it is a body of the physics, and a table, a pane or a wall stops it)
        const float dist = glm::distance(p, eye);
        if (physics_ && dist > 0.6f) { const auto h = physics_->raycast(eye, (p - eye) / dist, dist); if (h.hit && h.distance < dist - 0.4f) continue; }
        ts.push_back({ dist, p, glm::vec3(std::sin(mv.yaw), 0.0f, -std::cos(mv.yaw)) * mv.speed, agent });
    }
    std::sort(ts.begin(), ts.end(), [](const Target& a, const Target& b) { return a.d < b.d; });
    if (size_t(skip) >= ts.size()) { log::warnf("[npc] test: nobody to shoot at (%zu %s)", ts.size(), who == 1 ? "in cars" : "on foot"); return; }
    const Target& t = ts[size_t(skip)];
    const glm::vec3 d = glm::normalize(t.p + t.v * (t.d / 220.0f) - eye);
    player_.yaw = std::atan2(d.x, -d.z);
    player_.pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f));
    in.fire = true; in.fire_held = true;
    const auto near_hit = physics_ ? physics_->raycast(eye, d, 0.15f) : PhysicsWorld::RayHit{};
    log::infof("[npc] test: a shot at %s %d, %.1f m away, moving %.1f m/s (yaw %.3f pitch %.3f)%s; weapon %d, cooldown %.2f", who == 1 ? "somebody in car / person" : "person", t.agent, double(t.d), double(glm::length(t.v)), player_.yaw, player_.pitch,
               near_hit.hit ? " - BUT something is right in front of the muzzle: no bolt will leave" : "", int(weapon_), double(fire_cooldown_));
}

// From the network (multiplayer.cpp hands them over).
void VulkanEngine::npc_event(const net::Event& e) {
    if (!npc_ || !net_) return;
    if (e.kind == net::Event::NpcHit) {
        const glm::vec3 hit(e.a[0], e.a[1], e.a[2]), dir(e.b[0], e.b[1], e.b[2]);
        if (!std::isfinite(hit.x + hit.y + hit.z + dir.x + dir.y + dir.z)) return;
        // (2026-12-03, car_hits.cpp: v >= 1 - struck by a car: b its velocity, a[0] the closing speed, a[1] its mass,
        //  v - 1 its front edge's height; v <= -1 - thrown by a blast: b the velocity it gives)
        if (e.v >= 1.0f) npc_struck(int(e.to), dir, glm::clamp(hit.x, 0.0f, 80.0f), glm::clamp(hit.y, 300.0f, 40000.0f), glm::clamp(e.v - 1.0f, 0.3f, 3.0f), false);
        else if (e.v <= -1.0f) npc_blasted(int(e.to), dir);
        else {
            // (WANTED: a client shot somebody - the host counts it; game/wanted.h Crime Kill / KillArmed)
            if (e.to < npc_views_.size()) { const npc::View& v = npc_views_[e.to]; wanted_crime(e.from, (npc::armed::armed_now(v) || npc::is_police(v.kind == npc::Kind::Car ? npc::driver_look(v.look, v.style) : v.look)) ? 3 : 2, hit); }
            npc_hit(int(e.to), hit, dir);
        }
        if (e.v >= 1.0f && e.to < npc_views_.size()) wanted_crime(e.from, ::vibe::hit::car_kills(glm::clamp(hit.x, 0.0f, 80.0f), uint32_t(npc_views_[e.to].id)) ? 2 : 1, hit);      // (a client's car struck somebody)
    } else if (e.kind == net::Event::NpcCarTake) {
        // (the host's to answer; refused without a word when the car drove off meanwhile)
        if (net_->role() == net::Role::Host && e.to < uint32_t(net::kMaxTakeView)) npc_host_take(int(e.to), e.from);
    } else if (e.kind == net::Event::NpcCarPush) {
        npc_car_push(e);
    } else if (e.kind == net::Event::NpcCarTaken) {
        const net::NpcCarTaken t = net::unpack_taken(e);
        if (npc_car_make(t) && t.taker == net_->id() && jeep_ && !jeep_driving() && jeep_ride_ < 0) {
            const bool in = jeep_use();                        // (the car we asked for: in)
            log::infof("[jeep] the host gave us NPC car %d: number %d, in it %d", int(t.agent), int(t.car), int(in && jeep_driving()));
        }
    }
}

// BLOOD (2026-12-01 rebuilt; the owner: "blood is sometimes stuck in the air ... low res ... dynamic
// fluid"). A shot throws a spurt of many small droplets - most out of the exit side in a cone, fast,
// some back at the shooter, a fine mist - each a little body of its own: gravity, air drag by its
// size (the fine ones slow and drift, the big ones fly), a ray against the world for where it lands.
// Where a droplet lands it becomes a splat: drawn out into a teardrop along the way it went when it
// struck at a slant, round when it fell straight, bigger the faster it hit. On a wall the larger
// ones RUN down (run_dir: gravity along the surface) and slow to a stop, leaving a trail with a bead
// at its end. A body that fell keeps bleeding from the wound (blood_wound, from corpse_spawn): a few
// spurts with the heart's beat, then drips that slow over 45 s - and where the drips land a POOL
// starts and grows with every drip that lands in it. Drawn by fx.cpp / fx_ribbon.frag kind 7: the
// droplets as lit spheres drawn out along their motion, the splats and pools with a wet surface
// (their thickness as a bump: a meniscus at the edge, a highlight of the sun and the sky in it),
// drying from glossy red to dull brown.
// WHY DROPS STOOD IN THE AIR (the fault fixed here): the drops' ray saw everything in the physics,
// the CORPSE layer too - the ragdoll's own capsules (the spray from the wound flies into the body
// made a frame later, or the body falling past), the kinematic boxes of the cars near a body (moved
// with the car, removed when the body goes) and the bodies' floors. A splat stays where it landed:
// on a capsule that then fell away, or a car that drove on, it hung in the air. Now the drops see
// only what does not move (PhysicsWorld::raycast_static) and the ground people walk on
// (people_ground: the paved pads, and the land beyond the home terrain, where the physics has no
// ground and the drops fell through). And blood is stepped every frame whatever the NPC world does
// (frame.cpp calls blood_update; it was inside npc_tick, which returns early off the home world or
// with no NPC world - a player's blood froze where it was).
// VIBE_LOG_BLOOD=1: every two seconds, how many fly, lie, run, pool and bleed.
void VulkanEngine::spawn_blood(glm::vec3 pos, glm::vec3 dir, bool fatal) {
    if (!std::isfinite(pos.x + pos.y + pos.z)) return;
    auto fr = [&](float a, float b) { return frand_range(spawn_rng_state_, a, b); };
    // (the flying ones are few at any time; the splats are many: the oldest go first past 1400)
    if (blood_.size() > 1400) blood_.erase(blood_.begin(), blood_.begin() + 300);
    // a frame round the bolt's way, for the cone
    const glm::vec3 d = glm::length(dir) > 1e-4f ? glm::normalize(dir) : glm::vec3(0.0f, 0.0f, -1.0f);
    const glm::vec3 s1 = glm::normalize(glm::cross(d, std::abs(d.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f)));
    const glm::vec3 s2 = glm::cross(d, s1);
    const int n = fatal ? 110 : 80;
    for (int i = 0; i < n; ++i) {
        Blood b;
        const bool mist = i < 4, back = !mist && i < 4 + n / 6;
        const float ang = fr(0.0f, 6.2831853f), spread = back ? fr(0.15f, 0.8f) : fr(0.0f, 0.5f) * fr(0.3f, 1.0f);
        const glm::vec3 cone = glm::normalize((back ? -d : d) + (s1 * std::cos(ang) + s2 * std::sin(ang)) * spread);
        b.pos = pos + glm::vec3(fr(-0.03f, 0.03f), fr(-0.03f, 0.03f), fr(-0.03f, 0.03f));
        // sizes: a power law - most droplets fine, a few large; the fine ones fastest (torn off the jet)
        const float u = fr(0.0f, 1.0f);
        b.size = mist ? fr(0.12f, 0.20f) : 0.004f + 0.028f * u * u;      // (2026-12-01: was 0.0025 + 0.022 u^3 - most splats a centimetre or less, unseen at 4 m)
        const float sp = back ? fr(0.6f, 2.2f) : fr(1.5f, 7.0f) * (1.15f - 0.4f * u);
        b.vel = cone * sp + glm::vec3(0.0f, fr(0.0f, 0.8f), 0.0f);
        b.life = mist ? 0.6f : 4.0f;
        b.seed = fr(0.0f, 50.0f);
        blood_.push_back(b);
    }
}

void VulkanEngine::blood_wound(int corpse, int part, glm::vec3 local) {
    if (corpse < 0 || size_t(corpse) >= corpses_.size() || !corpses_[size_t(corpse)].rag) return;
    if (bleeders_.size() >= 12) bleeders_.erase(bleeders_.begin());
    Bleeder w;
    w.corpse = corpse; w.part = part; w.local = local; w.rag = corpses_[size_t(corpse)].rag;
    w.life = frand_range(spawn_rng_state_, 35.0f, 55.0f);
    w.next = 0.2f; w.pulse = 0.35f;
    bleeders_.push_back(w);
}

void VulkanEngine::blood_update(float dt) {
    if (dt <= 0.0f) return;
    dt = std::min(dt, 0.1f);
    blood_fluid_tick(dt);              // (the pools flow: blood_fluid_gpu.cpp)
    auto fr = [&](float a, float b) { return frand_range(spawn_rng_state_, a, b); };
    // THE WOUNDS. Where the wound is now: the part's place and turn from the physics.
    for (Bleeder& w : bleeders_) {
        w.t += dt;
        const Corpse* c = (w.corpse >= 0 && size_t(w.corpse) < corpses_.size()) ? &corpses_[size_t(w.corpse)] : nullptr;
        if (!c || c->rag != w.rag || !physics_) { w.t = w.life + 1.0f; continue; }
        if (c->car_pin) continue;          // (in a car's cabin: it bleeds into the seat - nothing to see from the road)
        glm::vec3 p; glm::quat q;
        if (!physics_->ragdoll_part(c->rag, size_t(w.part), p, q)) { w.t = w.life + 1.0f; continue; }
        const glm::vec3 at = p + q * w.local;
        const glm::vec3 outw = glm::length(w.local) > 1e-4f ? glm::normalize(q * w.local) : glm::vec3(0.0f, 1.0f, 0.0f);
        // spurts with the heart's beat, for the first few seconds, weaker each time
        if (w.t < 5.0f) {
            w.pulse -= dt;
            if (w.pulse <= 0.0f) {
                w.pulse += 0.85f;
                const float k = 1.0f - w.t / 5.0f;
                for (int i = 0; i < 7; ++i) {
                    Blood b;
                    b.pos = at;
                    b.vel = glm::normalize(outw + glm::vec3(fr(-0.35f, 0.35f), fr(-0.1f, 0.45f), fr(-0.35f, 0.35f))) * fr(0.6f, 1.9f) * (0.4f + 0.6f * k);
                    b.size = fr(0.003f, 0.010f);
                    b.life = 4.0f; b.seed = fr(0.0f, 50.0f); b.from_wound = 3;      // (from_wound: the millilitres it carries - blood as a fluid)
                    blood_.push_back(b);
                }
            }
        }
        // drips: often at first, slower as it ebbs
        w.next -= dt;
        if (w.next <= 0.0f) {
            const float k = std::clamp(w.t / w.life, 0.0f, 1.0f);
            w.next = glm::mix(0.10f, 1.6f, k * k) * fr(0.6f, 1.4f);
            Blood b;
            b.pos = at + outw * 0.01f;
            b.vel = outw * fr(0.05f, 0.25f) + glm::vec3(0.0f, -0.2f, 0.0f);
            b.size = fr(0.008f, 0.016f);
            b.life = 4.0f; b.seed = fr(0.0f, 50.0f); b.from_wound = uint8_t(glm::mix(14.0f, 2.0f, k));      // (a wound gives about a litre and a half, most of it in the first quarter minute)
            blood_.push_back(b);
        }
    }
    bleeders_.erase(std::remove_if(bleeders_.begin(), bleeders_.end(), [](const Bleeder& w) { return w.t > w.life; }), bleeders_.end());

    // A splat lands: on a wall the larger ones run down; a wound's drip feeds the pool it falls in, or starts one.
    auto land = [&](Blood& d, glm::vec3 at, glm::vec3 nrm) {
        const float speed = glm::length(d.vel);
        d.pos = at;
        d.in_dir = speed > 1e-3f ? d.vel / speed : glm::vec3(0.0f, -1.0f, 0.0f);
        d.vel = nrm; d.stain = true; d.t = 0.0f;
        d.life = 120.0f;
        // BLOOD AS A FLUID (2026-12-03; blood_fluid_gpu.cpp, engine/blood_fluid.h): on a floor the larger drops of a
        // spurt and every drip of a wound are liquid in the pool's height field there - it flows, pools and
        // dries - instead of a stain of their own. The fine spatter stays as splats; walls as they were.
        if (nrm.y > 0.6f && blood_fluid_on() && (d.from_wound || d.size >= 0.012f)) {
            // (a pool is started by a wound's drip or a drop of 3 ml and more; a smaller one joins a pool that is there, else it is a splat)
            const float ml = d.from_wound ? float(d.from_wound) : 250000.0f * d.size * d.size * d.size;
            if (blood_fluid_add(at, ml * 1.0e-6f, std::max(d.size * 1.2f, 0.02f), d.from_wound || ml >= 3.0f)) { d.life = -1.0f; return; }
        }
        if (d.from_wound && nrm.y > 0.6f) {
            // (into a pool within reach: it grows - its area by this drop's - and the drop is gone)
            for (Blood& o : blood_) {
                if (!o.stain || o.grow <= 0.0f) continue;
                if (glm::distance(o.pos, at) < std::max(o.size, 0.06f) * 0.9f) {
                    o.max_size = std::min(1.1f, std::sqrt(o.max_size * o.max_size + 0.0045f));
                    o.life = 240.0f; o.t = std::min(o.t, 60.0f);           // (fed: fresh again)
                    d.life = -1.0f;
                    return;
                }
            }
            d.grow = 0.025f; d.max_size = 0.09f; d.size = 0.03f; d.life = 240.0f;
            return;
        }
        d.size *= fr(1.4f, 2.2f) * (1.0f + 0.08f * std::min(speed, 8.0f));
        const glm::vec3 g = glm::vec3(0.0f, -1.0f, 0.0f) - nrm * (-nrm.y);
        if (nrm.y < 0.6f && nrm.y > -0.3f && d.size > 0.012f && glm::length(g) > 0.3f) {
            d.run_dir = glm::normalize(g);
            d.run = fr(0.04f, 0.10f) + d.size * fr(4.0f, 12.0f);
            d.run_v = fr(0.10f, 0.25f);
        }
    };

    int flying = 0, frozen = 0;
    for (Blood& d : blood_) {
        d.t += dt;
        if (d.stain) {
            if (d.grow > 0.0f && d.size < d.max_size) d.size = std::min(d.max_size, d.size + d.grow * dt * (1.0f - 0.7f * d.size / d.max_size));
            if (d.run > 0.0f) {
                // (running down: slows as it thins; it stops for good where it ran out)
                const float s = std::min(d.run, d.run_v * dt);
                d.run_len += s; d.run -= s;
                d.run_v = std::max(0.02f, d.run_v * (1.0f - 0.8f * dt));
            }
            // DRIED BLOOD (gpu_decals.cpp): three seconds before a stain of some size goes, a decal of
            // dried blood fades in where it lay (its final size; a run down a wall as a streak) and
            // stays ten minutes - the stain drawn here is gone by then.
            if (d.life > 3.0f && d.t >= d.life - 3.0f && d.t - dt < d.life - 3.0f && (d.size >= 0.012f || d.grow > 0.0f) && gpu_decals_on()) {
                const glm::vec3 n = glm::length(d.vel) > 0.5f ? glm::normalize(d.vel) : glm::vec3(0.0f, 1.0f, 0.0f);
                glm::vec3 along = d.in_dir - n * glm::dot(d.in_dir, n);
                along = glm::length(along) > 0.1f ? glm::normalize(along) : glm::normalize(glm::cross(n, std::abs(n.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
                const glm::vec3 across = glm::cross(n, along);
                const float r = 0.55f * d.size;
                GpuDecalSpec s;
                s.c = d.pos; s.ax = along * (r * (d.grow > 0.0f ? 1.0f : 1.35f)); s.ay = n * std::max(0.08f, r); s.az = across * r;
                s.look = 10; s.flags = 1u | 4u;          // dried blood (decal_looks.glsl): colour, roughness
                s.ratio = 0.8f; s.seed = d.seed; s.life = 600.0f; s.fade_in = 3.0f; s.fade_out = 120.0f;
                gpu_decal_add(s);
                if (d.run_len > 0.02f) {
                    const glm::vec3 rd = d.run_dir, rx = glm::normalize(glm::cross(n, rd));
                    s.c = d.pos + rd * (0.5f * d.run_len); s.ax = rd * (0.5f * d.run_len + 0.3f * d.size); s.az = rx * (0.22f * d.size + 0.002f);
                    s.ay = n * 0.08f; s.seed = d.seed + 3.0f;
                    gpu_decal_add(s);
                }
            }
            continue;
        }
        ++flying;
        const bool mist = d.size > 0.09f;
        // gravity, and the air's drag: a force by the area, a mass by the volume - the fine droplets slow fast
        d.vel.y -= (mist ? 2.0f : 9.8f) * dt;
        const float drag = mist ? 5.0f : std::min(0.004f / std::max(d.size, 0.002f), 3.0f);
        d.vel *= std::max(0.0f, 1.0f - drag * dt);
        const glm::vec3 step = d.vel * dt;
        const float len = glm::length(step);
        if (mist) { d.pos += step; continue; }
        if (len < 1e-6f) { ++frozen; d.pos += step; continue; }
        if (physics_) {
            // (something that moves in the way - a body, a car, a crate - takes the drop: it is not left as a
            //  splat that the thing then leaves hanging in the air; shot in a car, it stays in the car)
            const auto any = physics_->raycast(d.pos, step / len, len + 0.02f);
            const auto h = any.hit ? physics_->raycast_static(d.pos, step / len, len + 0.02f) : any;
            if (any.hit && (!h.hit || h.distance > any.distance + 0.01f)) { d.t = d.life + 1.0f; continue; }
            if (h.hit) { land(d, d.pos + step / len * std::max(h.distance - 0.006f, 0.0f), glm::length(h.normal) > 0.5f ? glm::normalize(h.normal) : glm::vec3(0.0f, 1.0f, 0.0f)); continue; }
        }
        // (the ground people walk on: the pads, and the land where the physics has none)
        const glm::vec3 np = d.pos + step;
        float gy = people_ground(np.x, np.z);
        // (and the asphalt: the road is drawn over the ground, up to its crown - splats under the ground's height were under the road)
        if (float rd = 0.0f, rh = 0.0f, rs = 0.0f; highway::nearest(np.x, np.z, 8.0f, rd, rh, rs) && rd < 5.6f) gy = std::max(gy, rh - highway::cross_fall(rd));
        if (np.y <= gy + 0.003f && d.pos.y >= gy - 0.25f) {
            const float e = 0.25f;
            const glm::vec3 n = glm::normalize(glm::vec3(people_ground(np.x - e, np.z) - people_ground(np.x + e, np.z), 2.0f * e,
                                                         people_ground(np.x, np.z - e) - people_ground(np.x, np.z + e)));
            land(d, glm::vec3(np.x, gy + 0.008f, np.z), n);      // (a little over the walked ground: the paving as drawn can lie a few mm higher)
            continue;
        }
        d.pos = np;
    }
    blood_.erase(std::remove_if(blood_.begin(), blood_.end(), [](const Blood& d) { return d.t > d.life; }), blood_.end());
    if (static const bool lg = std::getenv("VIBE_LOG_BLOOD") != nullptr; lg && frame_number_ % 120 == 0) {
        int pools = 0, runs = 0;
        float biggest = 0.0f;
        for (const Blood& d : blood_) { if (d.stain && d.grow > 0.0f) { ++pools; biggest = std::max(biggest, d.size); } if (d.stain && d.run_len > 0.0f) ++runs; }
        log::infof("[blood] %d flying (%d not moving), %zu lying, %d running down, %d pools (biggest %.2f m), %zu wounds bleeding",
                   flying, frozen, blood_.size() - size_t(flying), runs, pools, double(biggest), bleeders_.size());
    }
}


}  // namespace vibe
