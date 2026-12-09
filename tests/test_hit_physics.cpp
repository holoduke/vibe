// What a blow does to a body (src/npc/hit_physics.h): a bullet's momentum, a car's blow, a blast - and the
// one space's guard noting a car that could not stop for somebody (src/npc/vehicle_space.h STRUCK).
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "npc/hit_physics.h"
#include "npc/vehicle_space.h"

using namespace vibe;
using npc::VBox;
using npc::VehicleSpace;
using npc::VSys;

TEST_CASE("a bullet: 3.6 kg m/s - it moves a limb, never a body", "[hit]") {
    const float J = hit::bullet_impulse();
    REQUIRE(std::abs(J - 3.6f) < 1e-3f);
    REQUIRE(hit::delta_v(J, hit::kBodyMass) < 0.05f);            // the whole body: under 5 cm/s
    REQUIRE(hit::delta_v(J, 28.0f) < 0.15f);                     // the trunk
    REQUIRE(hit::delta_v(J, 2.0f) > 1.0f);                       // a forearm jerks
    REQUIRE(hit::delta_v(J, 2.0f) < 2.5f);
    // more bullets at once: no more than three count; none: nothing
    REQUIRE(hit::bullet_impulse(10.0f) == hit::bullet_impulse(3.0f));
    REQUIRE(hit::bullet_impulse(0.0f) == 0.0f);
    // a whole magazine (30 rounds in 3 s) into a lying body: 36 N on average - far under what holds it to the
    // ground (80 kg x 9.81 x 0.7)
    REQUIRE(30.0f * J / 3.0f < 0.1f * hit::kBodyMass * 9.81f * 0.7f);
}

TEST_CASE("a shot body falls: its speeds are a fall's", "[hit]") {
    // no part faster than a fall from its own height (and a limb's jerk); at the world's gravity of 25: under 13 m/s
    REQUIRE(hit::shot_part_speed_limit(25.0f) < 13.0f);
    REQUIRE(hit::shot_part_speed_limit(25.0f) > std::sqrt(2.0f * 25.0f * 1.8f));
    // along the ground: what it walked and a toppling body's own
    REQUIRE(hit::shot_ground_speed_limit(0.0f) <= 2.5f);
    REQUIRE(hit::shot_ground_speed_limit(4.0f) == 6.5f);
    // held along the ground, the fall untouched, the direction kept
    const glm::vec3 v = hit::limit_ground_speed(glm::vec3(6.0f, -5.0f, 8.0f), 2.5f);
    REQUIRE(std::abs(std::sqrt(v.x * v.x + v.z * v.z) - 2.5f) < 1e-4f);
    REQUIRE(v.y == -5.0f);
    REQUIRE(std::abs(v.x / v.z - 0.75f) < 1e-4f);
    REQUIRE(hit::limit_ground_speed(glm::vec3(1.0f, -9.0f, 0.5f), 2.5f) == glm::vec3(1.0f, -9.0f, 0.5f));
    REQUIRE(std::abs(glm::length(hit::limit_speed(glm::vec3(30.0f, 40.0f, 0.0f), 10.0f)) - 10.0f) < 1e-4f);
    // a slide from that speed: well under a metre (v2 / 2 mu g) - nobody shot comes to lie 5 m off
    REQUIRE(hit::throw_distance(hit::shot_ground_speed_limit(0.0f), 25.0f) < 0.3f);
}

TEST_CASE("a shot body's last ways to fly: a warp's speed, a seat that pushes it out, a car that passed", "[hit]") {
    // shot in the middle of sitting down: the warp carried the hips 0.5 m in a frame (30 m/s) - he starts at a sprint at most
    const glm::vec3 w = hit::shot_start_velocity(glm::vec3(30.0f, 12.0f, 0.0f), false);
    REQUIRE(std::abs(std::sqrt(w.x * w.x + w.z * w.z) - hit::kOwnSpeed) < 1e-4f);
    REQUIRE(w.y <= 1.0f);
    REQUIRE(hit::shot_start_velocity(glm::vec3(1.2f, 0.0f, 0.3f), false) == glm::vec3(1.2f, 0.0f, 0.3f));     // walking: as it was
    REQUIRE(hit::shot_start_velocity(glm::vec3(22.0f, 0.0f, 0.0f), true).x == 22.0f);                         // in a car that drives: its speed
    // a body pushed out of a desk: every part at 8 m/s the same way - its middle is held to a topple, the fall in it kept
    const glm::vec3 com(8.0f, -2.0f, 0.0f);
    const glm::vec3 fix = hit::shot_hold_correction(com, 0.0f);
    REQUIRE(std::abs((com + fix).x - hit::shot_ground_speed_limit(0.0f)) < 1e-4f);
    REQUIRE((com + fix).y == -2.0f);
    REQUIRE(hit::shot_hold_correction(glm::vec3(1.0f, -6.0f, 1.0f), 0.0f) == glm::vec3(0.0f));     // a topple: nothing
    // ... over the hold, that slide is under a body's length
    REQUIRE(hit::shot_ground_speed_limit(0.0f) * hit::kShotHold < 4.0f);
    // the car at the body: in its footprint or touching it; one a lane over, or 6 m behind, is not
    const glm::vec3 car(100.0f, 0.0f, 50.0f);        // yaw 0: its nose toward -z
    REQUIRE(hit::car_at_body(car, 0.0f, 2.3f, 0.9f, glm::vec3(100.0f, 0.0f, 47.4f)));     // at the bumper
    REQUIRE(hit::car_at_body(car, 0.0f, 2.3f, 0.9f, glm::vec3(101.5f, 0.0f, 50.0f)));     // at the door
    REQUIRE_FALSE(hit::car_at_body(car, 0.0f, 2.3f, 0.9f, glm::vec3(103.6f, 0.0f, 50.0f)));     // a lane over
    REQUIRE_FALSE(hit::car_at_body(car, 0.0f, 2.3f, 0.9f, glm::vec3(100.0f, 0.0f, 56.0f)));     // behind it
    REQUIRE(hit::car_at_body(car, 1.5707963f, 2.3f, 0.9f, glm::vec3(103.0f, 0.0f, 50.0f)));      // turned: its length along x
    REQUIRE_FALSE(hit::car_at_body(car, 1.5707963f, 2.3f, 0.9f, glm::vec3(100.0f, 0.0f, 52.5f)));
}

TEST_CASE("a car's blow: momentum kept, the person takes the car's speed, the car hardly slows", "[hit]") {
    for (float M : { 900.0f, 1450.0f, 11000.0f })
        for (float v : { 1.0f, 8.0f, 14.0f, 30.0f }) {
            const hit::CarBlow b = hit::car_blow(v, M);
            REQUIRE(std::abs(M * b.car_loss - hit::kBodyMass * b.person_gain) < 1e-2f * M);      // what one loses the other gains
            REQUIRE(b.person_gain > v);                         // a little bounce: he leaves faster than the car came
            REQUIRE(b.person_gain < 1.1f * v + 1e-4f);          // ... but never by more than the bounce
            REQUIRE(b.car_loss < 0.1f * v);                     // the car goes on
            // energy is not made: after the blow no more than before
            const float before = 0.5f * M * v * v;
            const float after = 0.5f * M * (v - b.car_loss) * (v - b.car_loss) + 0.5f * hit::kBodyMass * b.person_gain * b.person_gain;
            REQUIRE(after <= before * 1.0001f);
        }
    // a heavier car gives more and loses less
    REQUIRE(hit::car_blow(10.0f, 11000.0f).person_gain > hit::car_blow(10.0f, 1000.0f).person_gain);
    REQUIRE(hit::car_blow(10.0f, 11000.0f).car_loss < hit::car_blow(10.0f, 1000.0f).car_loss);
    REQUIRE(hit::car_blow(-3.0f, 1450.0f).person_gain == 0.0f);        // moving apart: no blow
}

TEST_CASE("by the speed: a touch, a bump, a knock-down, a throw", "[hit]") {
    REQUIRE(hit::blow_of(0.2f) == hit::Blow::None);
    REQUIRE(hit::blow_of(1.5f) == hit::Blow::Bump);              // 5 km/h: he staggers
    REQUIRE(hit::blow_of(4.0f) == hit::Blow::Knock);             // 14 km/h: off his feet
    REQUIRE(hit::blow_of(14.0f) == hit::Blow::Throw);            // 50 km/h
    // the damage never falls with the speed; a bump hardly hurts, 60 km/h kills
    float last = 0.0f;
    for (float v = 0.0f; v < 40.0f; v += 0.25f) { const float d = hit::car_damage(v); REQUIRE(d >= last); last = d; }
    REQUIRE(hit::car_damage(1.5f) < 5.0f);
    REQUIRE(hit::car_damage(30.0f / 3.6f) > 25.0f);
    REQUIRE(hit::car_damage(30.0f / 3.6f) < 60.0f);
    REQUIRE(hit::car_damage(60.0f / 3.6f) >= 100.0f);
    // the chance of death: the road's own numbers, rising with the speed; nobody dies of a bump
    REQUIRE(hit::death_chance(2.0f) == 0.0f);
    REQUIRE(hit::death_chance(5.0f) == 0.0f);                    // knocked down at 18 km/h: hurt, never dead
    REQUIRE(hit::death_chance(30.0f / 3.6f) < 0.15f);
    REQUIRE(std::abs(hit::death_chance(55.0f / 3.6f) - 0.5f) < 0.02f);
    REQUIRE(hit::death_chance(80.0f / 3.6f) > 0.88f);
    float lc = 0.0f;
    for (float v = 2.5f; v < 40.0f; v += 0.5f) { const float c = hit::death_chance(v); REQUIRE(c >= lc); lc = c; }
    // ... decided per person, the same every time; over many people the share is the chance
    int dead = 0;
    for (uint32_t who = 0; who < 2000; ++who) {
        REQUIRE(hit::car_kills(55.0f / 3.6f, who) == hit::car_kills(55.0f / 3.6f, who));
        if (hit::car_kills(55.0f / 3.6f, who)) ++dead;
        REQUIRE(!hit::car_kills(2.0f, who));
    }
    REQUIRE(dead > 850);
    REQUIRE(dead < 1150);
}

TEST_CASE("the bumper strikes low: the legs go with the car, the head lags; a flat front takes all of him", "[hit]") {
    REQUIRE(hit::part_share(0.3f) == 1.0f);                      // a shin
    REQUIRE(hit::part_share(0.8f) == 1.0f);
    REQUIRE(hit::part_share(1.3f) < hit::part_share(1.0f));      // the chest less than the hips
    REQUIRE(hit::part_share(1.65f) < 0.4f);                      // the head: it comes down on the bonnet
    REQUIRE(hit::part_share(1.65f) >= 0.25f);
    float last = 1.0f;
    for (float h = 0.0f; h < 2.0f; h += 0.05f) { const float s = hit::part_share(h); REQUIRE(s <= last); REQUIRE(s >= 0.25f); last = s; }
    // a bus: every part at once
    for (float h = 0.0f; h < 1.9f; h += 0.1f) REQUIRE(hit::part_share(h, hit::kFlatFront) == 1.0f);
    // the bonnet lifts what it scoops - from a throw's speed on, never from a flat front, never more than 3.5 m/s
    REQUIRE(hit::scoop_up(3.0f) == 0.0f);
    REQUIRE(hit::scoop_up(14.0f) > 2.0f);
    REQUIRE(hit::scoop_up(40.0f) == 3.5f);
    REQUIRE(hit::scoop_up(14.0f, hit::kFlatFront) == 0.0f);
}

TEST_CASE("a driver on the brake: the speed left when he reaches somebody", "[hit]") {
    REQUIRE(hit::speed_at_contact(3.0f, 1.0f) == 0.0f);                       // 11 km/h, a metre: he stops
    REQUIRE(hit::speed_at_contact(3.0f, 0.0f) == 3.0f);                       // no room at all
    REQUIRE(std::abs(hit::speed_at_contact(14.0f, 2.0f) - std::sqrt(196.0f - 32.0f)) < 1e-4f);
    REQUIRE(hit::speed_at_contact(14.0f, 12.3f) == 0.0f);                     // 50 km/h stops in 12.25 m
    REQUIRE(hit::speed_at_contact(-2.0f, 0.0f) == 0.0f);                      // moving away
    // the further off, the slower
    float last = 20.0f;
    for (float g = 0.0f; g < 30.0f; g += 0.5f) { const float v = hit::speed_at_contact(20.0f, g); REQUIRE(v <= last); last = v; }
}

TEST_CASE("a blast throws: strongest at it, nothing at its reach, away and up", "[hit]") {
    REQUIRE(hit::blast_speed(0.0f, 7.0f) == 11.0f);
    REQUIRE(hit::blast_speed(7.0f, 7.0f) == 0.0f);
    REQUIRE(hit::blast_speed(9.0f, 7.0f) == 0.0f);
    float last = 12.0f;
    for (float d = 0.0f; d < 8.0f; d += 0.25f) { const float v = hit::blast_speed(d, 7.0f); REQUIRE(v <= last); last = v; }
    const glm::vec3 v = hit::blast_velocity(glm::vec3(0.0f, 0.3f, 0.0f), glm::vec3(2.0f, 1.0f, 0.0f), 7.0f);
    REQUIRE(v.x > 0.0f);                                         // away from it
    REQUIRE(v.y > 0.0f);                                         // and up
    REQUIRE(std::abs(v.z) < 1e-4f);
    REQUIRE(std::abs(glm::length(v) - hit::blast_speed(glm::length(glm::vec3(2.0f, 0.7f, 0.0f)), 7.0f)) < 1e-3f);
    // how far a thrown body goes: with the square of the speed
    REQUIRE(std::abs(hit::throw_distance(14.0f, 25.0f) - 5.6f) < 0.01f);
    REQUIRE(hit::throw_distance(28.0f, 25.0f) > 3.9f * hit::throw_distance(14.0f, 25.0f));
}

namespace {
// A car on the road along +x (yaw pi/2: forward (1, 0)) and somebody on foot on it.
VBox car_at(uint32_t i, float x, float speed) { return npc::vs_box(npc::vs_key(VSys::Traffic, i), glm::vec3(x, 0.0f, 0.0f), 1.5707963f, 2.35f, 1.02f, speed); }
VBox person_at(VSys s, uint32_t i, float x, float z = 0.0f) { return npc::vs_box(npc::vs_key(s, i), glm::vec3(x, 0.0f, z), 0.0f, 0.22f, 0.22f, 0.0f, npc::kVsPerson); }
}  // namespace

TEST_CASE("the guard: a car that could not have stopped strikes; one that creeps is stopped", "[hit][vehicle_space]") {
    std::vector<VehicleSpace::Strike> st;
    // without strikes (the default): the guard stops every car dead, at any speed
    {
        VehicleSpace S;
        S.put(car_at(1, 0.0f, 20.0f));
        S.put(person_at(VSys::People, 7, 2.9f));                 // 33 cm in front of the bumper
        REQUIRE(!S.may_move(car_at(1, 1.0f, 20.0f)));
        S.take_strikes(st);
        REQUIRE(st.empty());
    }
    // 72 km/h, somebody 33 cm in front: struck - noted, and the car goes on (he is a body now)
    {
        VehicleSpace S;
        S.set_strikes(true);
        S.put(car_at(1, 0.0f, 20.0f));
        S.put(person_at(VSys::People, 7, 2.9f));
        uint32_t blocker = 0;
        REQUIRE(S.may_move(car_at(1, 1.0f, 20.0f), &blocker));
        S.take_strikes(st);
        REQUIRE(st.size() == 1);
        REQUIRE(st[0].person == npc::vs_key(VSys::People, 7));
        REQUIRE(st[0].vehicle == npc::vs_key(VSys::Traffic, 1));
        REQUIRE(st[0].closing > 19.0f);
        REQUIRE(st[0].closing <= 20.0f);
        REQUIRE(st[0].vel.x > 19.9f);                            // the car's own velocity: the way the body goes
        REQUIRE(S.struck(npc::vs_key(VSys::People, 7)));
        // once: the same car moving on does not strike him again, and he is not put in its way again
        S.put(car_at(1, 1.0f, 20.0f));
        S.put(person_at(VSys::People, 7, 2.9f));
        REQUIRE(S.get(npc::vs_key(VSys::People, 7)) == nullptr);
        REQUIRE(S.may_move(car_at(1, 2.0f, 20.0f)));
        S.take_strikes(st);
        REQUIRE(st.empty());
        // his system takes him out (drop): the mark goes with him; somebody new under that key stands in the way again
        S.drop(npc::vs_key(VSys::People, 7));
        REQUIRE(!S.struck(npc::vs_key(VSys::People, 7)));
        S.put(person_at(VSys::People, 7, 6.0f));
        REQUIRE(S.get(npc::vs_key(VSys::People, 7)) != nullptr);
    }
    // 7 km/h: stopped by the guard as ever, nobody struck
    {
        VehicleSpace S;
        S.set_strikes(true);
        S.put(car_at(1, 0.0f, 2.0f));
        S.put(person_at(VSys::People, 7, 2.9f));
        REQUIRE(!S.may_move(car_at(1, 0.5f, 2.0f)));
        S.take_strikes(st);
        REQUIRE(st.empty());
        REQUIRE(!S.struck(npc::vs_key(VSys::People, 7)));
    }
    // 14 km/h with a metre left: the driver's brake does it (4 m/s stops in 1 m at 8 m/s2) - stopped, not struck
    {
        VehicleSpace S;
        S.set_strikes(true);
        S.put(car_at(1, 0.0f, 4.0f));
        S.put(person_at(VSys::People, 7, 3.6f));                 // 1.03 m in front
        VBox to = car_at(1, 1.1f, 4.0f);                         // (a long step: into him)
        REQUIRE(!S.may_move(to));
        S.take_strikes(st);
        REQUIRE(st.empty());
    }
    // somebody beside a car that drives past is not in its way; a car that turns its side into him at speed does not
    // "strike" him with its forward speed (the blow is along the line from the car to him)
    {
        VehicleSpace S;
        S.set_strikes(true);
        S.put(car_at(1, 0.0f, 20.0f));
        S.put(person_at(VSys::People, 7, 0.0f, 1.3f));           // 6 cm beside its flank
        REQUIRE(S.may_move(car_at(1, 1.0f, 20.0f)));
        VBox turned = car_at(1, 0.0f, 20.0f); turned.yaw += 0.2f;       // its side swings into him
        REQUIRE(!S.may_move(turned));
        S.take_strikes(st);
        REQUIRE(st.empty());
    }
    // a player on foot: struck (noted once), and he still stops the car - he is no body of the physics
    {
        VehicleSpace S;
        S.set_strikes(true);
        S.put(car_at(1, 0.0f, 15.0f));
        S.put(person_at(VSys::Walker, 0, 2.9f));
        REQUIRE(!S.may_move(car_at(1, 1.0f, 15.0f)));
        REQUIRE(!S.may_move(car_at(1, 1.0f, 15.0f)));
        S.take_strikes(st);
        REQUIRE(st.size() == 1);
        REQUIRE(npc::vs_sys(st[0].person) == VSys::Walker);
    }
    // the paramedics (keys from 200000) are not struck: the guard stops for them as before
    {
        VehicleSpace S;
        S.set_strikes(true);
        S.put(car_at(1, 0.0f, 20.0f));
        S.put(person_at(VSys::People, 200003u, 2.9f));
        REQUIRE(!S.may_move(car_at(1, 1.0f, 20.0f)));
        S.take_strikes(st);
        REQUIRE(st.empty());
    }
    // a player's car (the physics moves it) and somebody on foot never strike through the guard
    {
        VehicleSpace S;
        S.set_strikes(true);
        VBox p = car_at(1, 0.0f, 20.0f); p.key = npc::vs_key(VSys::Player, 0); p.flags = npc::kVsPhysical;
        S.put(p);
        S.put(person_at(VSys::People, 7, 2.9f));
        VBox to = p; to.c.x = 1.0f;
        REQUIRE(!S.may_move(to));
        S.take_strikes(st);
        REQUIRE(st.empty());
    }
}

TEST_CASE("the hand-over from a reaction: a pose that jumps is no velocity, nothing goes up or fast", "[hit]") {
    const float dt = 1.0f / 60.0f;
    // a part that falls 5 cm in a frame: 3 m/s down, as it went
    glm::vec3 v = hit::handover_velocity(glm::vec3(0.0f, 0.95f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), dt, glm::vec3(0.0f), false);
    CHECK(std::abs(v.y + 3.0f) < 1e-3f);
    // the pose jumped 1.5 m along the ground and 0.3 m up in its last frame: the frame before's velocity, not 90 m/s
    bool jumped = false;
    const glm::vec3 before(0.4f, -1.2f, 0.1f);
    v = hit::handover_velocity(glm::vec3(1.5f, 1.3f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), dt, before, true, &jumped);
    CHECK(jumped);
    CHECK(glm::length(v - before) < 1e-4f);
    v = hit::handover_velocity(glm::vec3(1.5f, 1.3f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), dt, before, false);
    CHECK(glm::length(v) < 1e-6f);                                   // (no frame before: it falls from rest)
    // a fast step that is no jump: held to a buckling body's speed, and never thrown up
    v = hit::handover_velocity(glm::vec3(0.12f, 1.1f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), dt, glm::vec3(0.0f), false);
    CHECK(v.y <= hit::kHandUp + 1e-4f);
    CHECK(glm::length(v) <= hit::kHandSpeed + 1e-4f);
    for (int i = 0; i < 200; ++i) {          // any step under a jump
        const float a = float(i) * 0.37f, b = float(i) * 0.11f;
        const glm::vec3 s = glm::vec3(std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b)) * (hit::kPoseJump * float(i % 10) / 10.0f);
        const glm::vec3 w = hit::handover_velocity(s, glm::vec3(0.0f), dt, glm::vec3(0.0f, 9.0f, 0.0f), true);
        CHECK(w.y <= hit::kHandUp + 1e-4f);
        CHECK(glm::length(w) <= hit::kHandSpeed + 1e-4f);
    }
}
