#pragma once
// ARMED PEOPLE (2026-12-10, the owner: "armed military personnel shoot you"). One behaviour for every NPC that carries
// a gun - the airbase's soldiers, the guards at the gates, a police officer out of his car - whatever system made
// him: what he sees, when he fires, how well he aims. No engine types (tests/test_wanted.cpp "[armed]").
//
// WHO IS ARMED (armed_now): what every machine already knows of a person - npc.h role_of (the guards at their posts, the
// soldiers on the run: the peer's ARMED GUARDS, 2026-12-09) and a police officer out of his car (npc.h is_police) with
// nothing but a gun in his hands. No flag of its own, nothing more on the wire. The game decides WHEN he fires (vk_engine/people/wanted_world.cpp,
// the host's only): at a player he is hostile to (game/wanted.h: the level each kind fires from) and can see.
//
//   SEEING     within Spec::range, inside his field of view (fov_cos) - all round once he is alert (has seen the
//              target in the last seconds) -, and a clear line (the caller's ray).
//   FIRING     Gun::tick: a reaction time after he first sees the target, then bursts (burst_min..burst_max shots,
//              shot_gap apart) with a rest between them; nothing while he cannot see.
//   AIMING     hit_chance: by distance (hit_near at near_m falling to hit_far at the range), less on a target that
//              moves fast or sits in a car, less before he has settled on it. A hit's line goes through the target's
//              body; a miss's passes beside it, near enough to be heard and seen (shot_dir).
#include <glm/glm.hpp>

#include "npc/npc.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::npc::armed {

struct Spec {
    float range;          // metres
    float fov_cos;        // cos of half his field of view when not yet alert
    float react_s;        // seconds from first seeing to the first shot
    float shot_gap;       // seconds between the shots of a burst
    int   burst_min, burst_max;
    float rest_min, rest_max;      // seconds between bursts
    float hit_near, hit_far;       // chance a shot hits at near_m / at the range
    float near_m;
    float damage;         // health a hit takes (a player has 100)
    float settle_s;       // seconds aimed at the target before he is as good as he gets
};
// A police officer's service rifle, a soldier's - the soldier sees further and fires longer bursts.
constexpr Spec kOfficer{ 55.0f, 0.34f, 1.0f, 0.30f, 2, 3, 1.2f, 2.2f, 0.42f, 0.10f, 8.0f, 9.0f, 1.6f };
constexpr Spec kSoldier{ 110.0f, 0.34f, 0.75f, 0.13f, 3, 5, 1.4f, 2.6f, 0.36f, 0.08f, 12.0f, 10.0f, 1.2f };
constexpr float kAlertS = 6.0f;        // seconds he keeps looking all round after he last saw the target
// A gun in the hands (View::item's low four bits)?
inline bool gun_in_hands(uint8_t item) {
    const Item h = Item(item & 15);
    return h == Item::Rifle || h == Item::Pistol;
}
// Is that person armed now? A guard or a patrolling soldier (role_of), or a police officer on foot with his hands free or
// a gun in them (a cup or a clipboard in them: not - 2026-12-10, an officer holding a gun counted as unarmed).
inline bool armed_now(const View& v) {
    if (v.kind != Kind::Person || v.hidden) return false;
    if (role_of(v).armed) return true;
    return is_police(v.look) && v.car == kNoCar && ((v.item & 15) == 0 || gun_in_hands(v.item)) && v.pose != Pose::Sit;
}

// A small random number source of his own (the same seed, the same shots: tests).
struct Rng {
    uint32_t s = 1u;
    float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s >> 8) * (1.0f / 16777216.0f); }      // [0, 1)
    float range(float a, float b) { return a + (b - a) * next(); }
};

// A POLICE OFFICER BUSY AT A SCENE (2026-12-10, the owner: busy officers "are drawn holding the rifle but aren't allowed
// to fire"): looking round it, on a knee at it, on the phone, pointing (npc/officer_scene.h officer_beat - the crowd's
// Mood::Gather, the phone in his hand). He keeps his task until he is CALLED to the fight - a player hostile to him
// (the stars officers fire from) near, or a shot fired near him - and drops it after a short reaction (Wake); then the
// fight has him (combat_ai.h) and his phone is put away (npc::World::fight). Not called: his task goes on.
inline bool busy_officer(const View& v) {
    if (v.kind != Kind::Person || v.hidden || !is_police(v.look) || v.car != kNoCar || v.pose == Pose::Sit) return false;
    return mood_of(v.mood) == Mood::Gather || Item(v.item & 15) == Item::Phone;
}
constexpr float kWakeMin = 0.6f, kWakeMax = 1.3f;      // seconds from the call to his dropping the task
struct Wake {
    float t = -1.0f;      // < 0: not called; else seconds left of his reaction
    bool  on = false;     // he has dropped his task
    // `called`: he is called this frame. True from the moment he has dropped his task.
    bool tick(bool called, float dt, Rng& r) {
        if (on) return true;
        if (t < 0.0f) { if (called) t = r.range(kWakeMin, kWakeMax); return false; }
        t -= dt;
        on = t <= 0.0f;
        return on;
    }
    void reset() { t = -1.0f; on = false; }
};

// SIGHT THROUGH WHAT CAN BE SEEN THROUGH (2026-12-10: a gate guard at the power station aimed for 20 s and fired
// nothing, "seen / unseen" by turns - his rays met the chain-link fence's collider, a solid box). The colliders of
// see-through things (a fence's mesh, a railing: the sidecar's `box .. see`) stop walkers and cars, not sight:
// line_seen walks a ray from a to b - `cast(p, dir, len, hit)` the world's ray (true: it met something at `hit`),
// `screen(hit, dir, through)` true when that is a see-through thing (through: how far along dir to its far side) -
// on past each screen. `margin`: the last metres before b are not looked at (the target's own body, a car he is in).
// He looks at several points of the target (sees_any: the head, the chest) and one clear line is enough; and a
// short memory (Sight) bridges a look that failed between two that did not.
template <class Cast, class Screen>
bool line_seen(glm::vec3 a, glm::vec3 b, Cast&& cast, Screen&& screen, float margin = 0.8f) {
    glm::vec3 p = a;
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 d = b - p;
        const float l = glm::length(d);
        if (l <= margin + 0.05f) return true;
        const glm::vec3 u = d / l;
        glm::vec3 hit(0.0f);
        if (!cast(p, u, l - margin, hit)) return true;
        float through = 0.0f;
        if (!screen(hit, u, through)) return false;
        p = hit + u * (std::max(through, 0.0f) + 0.02f);
    }
    return false;      // (more screens than that in a row: a wall of them)
}
template <class Line>
bool sees_any(const glm::vec3* pts, int n, Line&& line) {
    for (int i = 0; i < n; ++i) if (line(pts[i])) return true;
    return false;
}
constexpr float kSightMemoryS = 0.5f;      // seconds a target last seen still counts as seen
struct Sight {
    float since = 1e9f;      // seconds since a look found a clear line
    void tick(float dt) { since += dt; }
    void looked(bool clear) { if (clear) since = 0.0f; }
    bool seen() const { return since <= kSightMemoryS; }
    void forget() { since = 1e9f; }
};

// Within range and his field of view (yaw: 0 looks toward -z, as a View's). Alert: all round.
// Is that player at the wheel of this car, as the network has it? (A player's state names the car he rides in as a
// PASSENGER - ride_key; a driver is known by his car: its owner, and that the owner sits in it.)
inline bool drives(uint32_t car_owner, bool car_driven, uint32_t player) { return player != 0 && car_driven && car_owner == player; }

inline bool in_view(const Spec& sp, glm::vec3 eye, float yaw, glm::vec3 target, bool alert) {
    const glm::vec3 d = target - eye;
    const float l = glm::length(d);
    if (!(l <= sp.range)) return false;
    if (alert || l < 2.0f) return true;
    const glm::vec2 f(std::sin(yaw), -std::cos(yaw));
    const glm::vec2 h(d.x, d.z);
    const float hl = glm::length(h);
    return hl < 1e-3f || glm::dot(f, h / hl) >= sp.fov_cos;
}

// A PLAYER'S SHOT (2026-12-10, the owner: "they are not shooting when I shoot"): every armed person within kHearM looks
// all round (alert); a shot whose line passes within kShotNearM of an armed person (kShotNearCarM of a police car), or
// that one of them sees fired, is a shot at them (game/wanted.h Crime::ShotAtArmed: two stars - they fire back).
constexpr float kHearM = 80.0f;
constexpr float kShotNearM = 4.0f, kShotNearCarM = 5.0f;
constexpr float kShotReachM = 400.0f;
// Does the line from `origin` along the unit `dir` pass within r of p (ahead of the muzzle, within kShotReachM)?
inline bool shot_passes(glm::vec3 origin, glm::vec3 dir, glm::vec3 p, float r) {
    const glm::vec3 c = p - origin;
    const float along = glm::dot(c, dir);
    if (along < -r || along > kShotReachM) return false;
    return glm::length(c - dir * std::max(along, 0.0f)) < r;
}

// The chance one shot hits.
inline float hit_chance(const Spec& sp, float dist, float target_speed, bool in_car, float settled_s) {
    const float t = std::clamp((dist - sp.near_m) / std::max(sp.range - sp.near_m, 1.0f), 0.0f, 1.0f);
    float p = sp.hit_near + (sp.hit_far - sp.hit_near) * t;
    p /= 1.0f + 0.12f * std::max(target_speed, 0.0f);                  // (a runner at 6 m/s: about half)
    if (in_car) p *= 0.55f;
    p *= 0.5f + 0.5f * std::clamp(settled_s / std::max(sp.settle_s, 0.05f), 0.0f, 1.0f);
    return std::clamp(p, 0.02f, 0.9f);
}

// The way a shot goes from `from` at a target whose chest is at `to`: a hit within 0.2 m of it, a miss 0.7 - 1.6 m
// beside or over it (never through the body). Unit length.
inline glm::vec3 shot_dir(glm::vec3 from, glm::vec3 to, bool hit, Rng& r) {
    glm::vec3 d = to - from;
    const float l = std::max(glm::length(d), 0.01f);
    d /= l;
    glm::vec3 side = glm::cross(d, glm::vec3(0.0f, 1.0f, 0.0f));
    side = glm::length(side) > 1e-3f ? glm::normalize(side) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 up = glm::normalize(glm::cross(side, d));
    const float a = r.range(0.0f, 6.2831853f);
    const float off = hit ? r.range(0.0f, 0.2f) : r.range(0.7f, 1.6f);
    const float s = hit ? std::sin(a) : std::abs(std::sin(a));      // (a miss goes beside or over, not into the ground at his feet)
    const glm::vec3 aim = to + (side * std::cos(a) + up * s) * off;
    return glm::normalize(aim - from);
}

// One armed person's trigger.
struct Gun {
    float seen = 0.0f;       // seconds he has seen the target without a break
    float alert = 0.0f;      // seconds he keeps looking all round
    float cool = 0.0f;       // seconds to the next shot he may fire
    int   left = 0;          // shots left in this burst
    // `sees`: he is hostile to the target and sees it now. True: he fires this frame.
    bool tick(const Spec& sp, float dt, bool sees, Rng& r) {
        alert = std::max(alert - dt, 0.0f);
        cool = std::max(cool - dt, 0.0f);
        if (!sees) { seen = 0.0f; left = 0; return false; }
        alert = kAlertS;
        seen += dt;
        if (seen < sp.react_s || cool > 0.0f) return false;
        if (left <= 0) left = sp.burst_min + int(r.next() * float(sp.burst_max - sp.burst_min + 1) * 0.9999f);
        --left;
        cool = left > 0 ? sp.shot_gap : r.range(sp.rest_min, sp.rest_max);
        return true;
    }
};

}  // namespace vibe::npc::armed
