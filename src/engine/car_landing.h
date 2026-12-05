#pragma once
// LANDINGS (2026-12-05; the owner: "damage is too much when you jump over hills with the dirt car"). What a car's
// body and wheels take when it comes down on the ground - one pure rule for vk_engine/car_damage.cpp car_damage_tick
// and its tests (tests/test_car_landing.cpp [car_landing]); docs/ARCHITECTURE.md "Landings".
//
// HOW A LANDING IS TAKEN (the behaviour asked for): the tyres, the springs' travel and the bump stops take it first
// (cage_car.cpp: they do - a 3 m drop onto the flat at 9 m/s leaves the floor meeting the ground at ~2.5 m/s); the
// body is hurt only when it really strikes the ground, and then by the energy beyond what the floor pan takes and by
// the way it was struck. What went wrong before (measured in the game with VIBE_TEST_LAND, the banger off the race
// track's kicker and tabletop):
//   1. THE SPEED LOST was read as a crash at the car's whole speed. car_damage_tick knows a blow the contacts did not
//      tell by the speed lost in a frame at more than 3 g, and dealt it at the speed the car had TOWARD that way -
//      for a wall, all of it. On a landing the tyres grip (wheels turning slower than the ground: lifted, braked,
//      the handbrake in the air) and the floor drags on the ground: 2 - 4 m/s lost backwards in a frame, read as a
//      head-on blow at 25 - 33 m/s - bumper, bonnet and wings off from a normal jump. Now (`ground_stop`) a loss with
//      nothing standing touched - only the ground under the car, or nothing (the tyres) - is the ground's: what the
//      body met is dealt by its own contacts (2.), the wheels by the landing (3.). A wall, a rail or a car among the
//      contacts: a crash as before.
//   2. THE FLOOR SET DOWN ON THE GROUND was a blow like any (crushed by 4 cm per m/s over 2.5, the pieces near it
//      10 hit points per m/s over 2): bottoming at 8.7 m/s after a 7 m fall cost the front wings. Now (`body_blow`) a
//      contact low on the body and from below in the car's own frame (within ~35 degrees of its up axis: the floor
//      pan, the sills, the underside of the bumpers - the reference car's "underbody" contacts) is the floor's: up to
//      `floor_body` m/s along the car's up axis it is cosmetic (scraped and scratched, no dent, no hit points); beyond,
//      the energy past that (v^2 - floor_body^2, a share `floor_share` of it) is dealt from below where it struck. A
//      nose or tail that digs in (the ground facing it more than its floor), a side, the roof: a blow at its speed,
//      as before - a nose-dive costs the front.
//   3. THE WHEELS' ARMS bent from 7 m/s into the ground (car_deform::kLandingKnock): a fast tabletop landing at
//      7.6 m/s bent them. Now (`wheel_knock`) the springs, stops and tyres take `arm_free` m/s; past it the arms bend
//      by the excess (and the wheels lose strength: car_damage::landing) - a big drop (from ~4 m, over ~8.5 m/s) does
//      some suspension and wheel damage, a racing jump none.
// VIBE_CAR_LANDING=0: the rule off (every contact a blow at its speed, the speed lost read as before).
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vibe::car_landing {

struct Rule {
    bool  on = true;
    float floor_cos = 0.82f;      // a contact from within acos(0.82) = 35 degrees of the car's up axis ...
    float floor_low = 0.45f;      // ... in the lowest 45 % of the body's height is the floor's
    float floor_body = 9.0f;      // m/s along the car's up axis the floor pan takes with no more than scratches
    float floor_share = 0.5f;     // of the energy past it, what the body is dealt (the rest: the springs at their stops, the tyres)
    float cosmetic = 1.9f;        // the closing speed a cosmetic blow is dealt at (car_damage::hit: a scratch, no dent - that starts at 2)
    float arm_free = 8.5f;        // m/s into the ground the springs, bump stops and tyres take before the wheels' arms bend
    float arm_hp = 10.0f;         // hit points a wheel loses per m/s past arm_free (car_damage::landing; a wheel has kWheelHp 150)
};
inline Rule rule_from_env() { Rule r; const char* e = std::getenv("VIBE_CAR_LANDING"); r.on = !(e && e[0] == '0'); return r; }      // 0: the landing rule off - every body contact a blow at its speed, the speed lost a crash, the arms bent from 7 m/s

struct Blow { float closing = 0.0f, slide = 0.0f; bool floor = false; };

// A contact of the body with the GROUND (not another car): `n_in` the way into the car and `p` the point, both in the
// car's frame (y up, as built: `lo` / `hi` the body's box); `closing` / `slide` as the physics tells them. What to deal.
inline Blow body_blow(const Rule& r, glm::vec3 n_in, glm::vec3 p, float closing, float slide, glm::vec3 lo, glm::vec3 hi) {
    Blow b; b.closing = closing; b.slide = slide;
    if (!r.on || closing <= 0.0f) return b;
    const float l = glm::length(n_in);
    if (l < 1e-4f) return b;
    const float up = n_in.y / l;
    const bool low = p.y < lo.y + r.floor_low * std::max(hi.y - lo.y, 0.1f);
    if (up < r.floor_cos || !low) return b;            // (a nose, a tail, a side, the roof: a blow at its speed)
    b.floor = true;
    const float v = closing * up;                        // (along the car's up axis: what the floor pan meets)
    const float past = v * v - r.floor_body * r.floor_body;
    b.closing = past > 0.0f ? std::sqrt(r.cosmetic * r.cosmetic + r.floor_share * past) : std::min(closing, r.cosmetic);
    return b;
}

// The car lost speed in a step at more than 3 g with no blow told by its contacts (car_damage_tick: "known by the
// speed it lost"). `standing`: a contact this step with something standing - a wall's face, a rail, a post, another
// car (its push not from below: the obstacle's normal less than ~53 degrees from level). Without one the loss is the
// ground's - tyres gripping, the floor dragging, a landing - and no crash. True: the loss is the ground's - NOT dealt as a crash
// (the caller skips it); false: dealt as before. (The line said the opposite until the 2026-12-05 review.)
inline bool ground_stop(const Rule& r, bool standing) { return r.on && !standing; }
// Whether a contact's push on the car (the way out of what it touched, world) is from something standing.
inline bool standing_push(glm::vec3 push_world) { const float l = glm::length(push_world); return l > 1e-4f && push_world.y / l < 0.6f; }

// A landing on the wheels at `vn` m/s into the ground: the speed the wheels' arms are knocked by (car_damage::landing,
// which bends them past car_deform::kLandingKnock). The rule: what the springs, stops and tyres did not take.
inline float wheel_knock(const Rule& r, float vn, float knock_at) {
    if (!r.on) return vn;
    return vn > r.arm_free ? knock_at + (vn - r.arm_free) : 0.0f;
}

}  // namespace vibe::car_landing
