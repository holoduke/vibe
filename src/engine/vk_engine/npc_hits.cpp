// Shooting the NPC world's people (split out of npc_world.cpp, 2026-11-27 review): a bolt against
// the people drawn on this screen (npc_bolt_hits), a hit shown at once and passed on (npc_hit,
// Event::NpcHit), the test hook that shoots somebody (npc_test_input), the network events about
// the people and their cars (npc_event), and the blood (spawn_blood, blood_update).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/net/net_anim.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include "game/collision.h"
#include "npc/npc.h"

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
        if (agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxAgents) continue;
        if (av.id < 1000u && !npc_views_[size_t(agent)].hidden) continue;      // (on foot: above)
        const glm::vec3 mn = av.eye + glm::vec3(-0.27f, -0.70f, -0.27f), mx = av.eye + glm::vec3(0.27f, 0.22f, 0.27f);
        float t = 0.0f;
        if (collision::segment_aabb(a, b, mn, mx, t) && t < bt) { bt = t; best = agent; }
    }
    if (best < 0) return false;
    hit = a + (b - a) * bt;
    const glm::vec3 dir = glm::normalize(b - a + glm::vec3(1e-6f, 0.0f, 0.0f));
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
    if (!npc_ || agent < 0 || size_t(agent) >= npc_views_.size() || agent >= npc::kMaxAgents) return;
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
            av.die = true; av.hit_pos = hit; av.hit_dir = dir; av.hit_power = 1.0f; av.hit_age = 0.0f;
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
        npc_hit(int(e.to), hit, dir);
    } else if (e.kind == net::Event::NpcCarTake) {
        // (the host's to answer; refused without a word when the car drove off meanwhile)
        if (net_->role() == net::Role::Host && e.to < uint32_t(npc::kMaxAgents)) npc_host_take(int(e.to), e.from);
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

// BLOOD. A shot that hits somebody throws a spray the way the bolt went (the exit side: most of
// it, fast, in a cone) and a little back at the shooter (the entry side), plus a fine mist;
// drops of many sizes (a few large, many small - as a real spatter) fall and leave stains where
// they land: drawn out into a teardrop along the way they were going when they struck at a
// slant, round when they fell straight - fresh red and glossy, drying to a dark brown over a
// minute or two (fx_ribbon.frag kind 7). A fatal hit also leaves a pool that spreads under the
// body for half a minute. Drawn by fx.cpp; the stains fade over two minutes (the pool over four).
void VulkanEngine::spawn_blood(glm::vec3 pos, glm::vec3 dir, bool fatal) {
    if (blood_.size() > 600) blood_.erase(blood_.begin(), blood_.begin() + 160);
    auto fr = [&](float a, float b) { return frand_range(spawn_rng_state_, a, b); };
    // a frame round the bolt's way, for the cone
    const glm::vec3 d = glm::length(dir) > 1e-4f ? glm::normalize(dir) : glm::vec3(0.0f, 0.0f, -1.0f);
    const glm::vec3 s1 = glm::normalize(glm::cross(d, std::abs(d.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f)));
    const glm::vec3 s2 = glm::cross(d, s1);
    for (int i = 0; i < 30; ++i) {
        Blood b;
        const bool mist = i < 3, back = i >= 3 && i < 8;
        const float ang = fr(0.0f, 6.2831853f), spread = back ? fr(0.15f, 0.7f) : fr(0.0f, 0.45f);
        const glm::vec3 cone = glm::normalize((back ? -d : d) + (s1 * std::cos(ang) + s2 * std::sin(ang)) * spread);
        b.pos = pos + glm::vec3(fr(-0.03f, 0.03f), fr(-0.03f, 0.03f), fr(-0.03f, 0.03f));
        b.vel = cone * (back ? fr(0.6f, 2.0f) : fr(1.5f, 6.5f)) + glm::vec3(0.0f, fr(0.0f, 0.8f), 0.0f);
        // sizes: a power law - most drops small, a few large
        const float u = fr(0.0f, 1.0f);
        b.size = mist ? fr(0.12f, 0.20f) : 0.010f + 0.045f * u * u * u;
        b.life = mist ? 0.5f : 4.0f;
        b.seed = fr(0.0f, 50.0f);
        blood_.push_back(b);
    }
    if (fatal) {
        // (the pool: a drop let fall from the wound, which spreads where it lands)
        Blood b;
        b.pos = pos; b.vel = glm::vec3(0.0f, -0.5f, 0.0f);
        b.size = 0.06f; b.life = 6.0f; b.seed = fr(0.0f, 50.0f);
        b.grow = fr(0.025f, 0.04f); b.max_size = fr(0.45f, 0.75f);
        blood_.push_back(b);
    }
}

void VulkanEngine::blood_update(float dt) {
    for (Blood& d : blood_) {
        d.t += dt;
        if (d.stain) {
            if (d.grow > 0.0f && d.size < d.max_size) d.size = std::min(d.max_size, d.size + d.grow * dt * (1.0f - 0.7f * d.size / d.max_size));
            continue;
        }
        const bool mist = d.size > 0.09f && d.grow <= 0.0f;
        d.vel.y -= (mist ? 2.0f : 9.8f) * dt;
        if (mist) d.vel *= std::max(0.0f, 1.0f - 5.0f * dt);
        const glm::vec3 step = d.vel * dt;
        const float len = glm::length(step);
        if (!mist && physics_ && len > 1e-5f) {
            const auto h = physics_->raycast(d.pos, step / len, len + 0.02f);
            if (h.hit) {
                // (lands: a stain lying on what it hit, drawn out along the way the drop was going;
                //  a faster drop spreads wider)
                d.pos = d.pos + step / len * std::max(h.distance - 0.012f, 0.0f);
                const float speed = glm::length(d.vel);
                d.in_dir = speed > 1e-3f ? d.vel / speed : glm::vec3(0.0f, -1.0f, 0.0f);
                d.vel = h.normal; d.stain = true; d.t = 0.0f;
                d.life = d.grow > 0.0f ? 240.0f : 120.0f;
                if (d.grow <= 0.0f) d.size *= frand_range(spawn_rng_state_, 1.4f, 2.2f) * (1.0f + 0.08f * std::min(speed, 8.0f));
                continue;
            }
        }
        d.pos += step;
    }
    blood_.erase(std::remove_if(blood_.begin(), blood_.end(), [](const Blood& d) { return d.t > d.life; }), blood_.end());
}


}  // namespace vibe
