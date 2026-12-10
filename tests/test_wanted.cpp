// Wanted level (game/wanted.h) and armed people (npc/armed.h): the star rules, their decay, an arrest; what an armed
// person sees, how often he fires and how well he aims - all without an engine.
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "game/wanted.h"
#include "npc/armed.h"

using namespace vibe;
namespace wt = vibe::game::wanted;
namespace ar = vibe::npc::armed;

TEST_CASE("wanted: a crime sets a floor, kills add a star from three on", "[wanted]") {
    wt::State s;
    CHECK(s.crime(wt::Crime::ShotsFired));
    CHECK(s.stars == 1);
    CHECK_FALSE(s.crime(wt::Crime::ShotsFired));      // (a burst is not more stars)
    CHECK(s.stars == 1);
    CHECK(s.crime(wt::Crime::Kill));
    CHECK(s.stars == 3);                              // (shooting somebody: three at once)
    s.crime(wt::Crime::Hurt);
    CHECK(s.stars == 3);                              // (never lowered by a lesser crime)
    s.crime(wt::Crime::Kill);
    CHECK(s.stars == 4);
    s.crime(wt::Crime::KillArmed);
    CHECK(s.stars == 5);
    s.crime(wt::Crime::Kill);
    CHECK(s.stars == 5);                              // (five at most)
    wt::State h; h.crime(wt::Crime::Hurt);
    CHECK(h.stars == 2);
    wt::State k; k.crime(wt::Crime::KillArmed);
    CHECK(k.stars == 4);
    CHECK(wt::units_for(0) == 0);
    CHECK(wt::units_for(3) == 3);
    CHECK(wt::units_for(9) == 5);
}

TEST_CASE("wanted: stars go only while unseen, one every kDecayS", "[wanted]") {
    wt::State s;
    s.crime(wt::Crime::Kill);
    for (int i = 0; i < 600; ++i) s.tick(0.5f, true);            // (five minutes in sight of the police)
    CHECK(s.stars == 3);
    CHECK_FALSE(s.searching());
    s.tick(wt::kSearchAfter + 0.1f, false);
    CHECK(s.searching());
    CHECK(s.stars == 3);
    float t = wt::kSearchAfter + 0.1f;
    while (t < wt::kDecayS - 0.2f) { s.tick(0.1f, false); t += 0.1f; }
    CHECK(s.stars == 3);
    s.tick(0.5f, false);
    CHECK(s.stars == 2);
    s.tick(10.0f, true);                                         // (seen again: the clock starts afresh)
    CHECK_FALSE(s.searching());
    for (int i = 0; i < 100; ++i) s.tick(1.0f, false);
    CHECK(s.stars == 1);                                         // (100 s unseen: one more gone, not two)
    s.tick(2.0f * wt::kDecayS, false);
    CHECK(s.stars == 0);
    CHECK_FALSE(s.searching());
    s.crime(wt::Crime::Kill);
    s.clear();                                                   // (death or arrest)
    CHECK(s.stars == 0);
}

TEST_CASE("wanted: an arrest is an officer beside a player who keeps still", "[wanted]") {
    wt::Arrest a;
    int n = 0;
    for (int i = 0; i < 40; ++i) n += a.tick(0.1f, 3, 1.5f, 0.2f, true) ? 1 : 0;
    CHECK(n == 1);                                               // (three seconds: once)
    wt::Arrest b;
    for (int i = 0; i < 100; ++i) CHECK_FALSE(b.tick(0.1f, 3, 1.5f, 4.0f, true));      // (running)
    for (int i = 0; i < 100; ++i) CHECK_FALSE(b.tick(0.1f, 3, 6.0f, 0.0f, true));      // (too far)
    for (int i = 0; i < 100; ++i) CHECK_FALSE(b.tick(0.1f, 3, 1.0f, 0.0f, false));     // (in a car)
    for (int i = 0; i < 100; ++i) CHECK_FALSE(b.tick(0.1f, 0, 1.0f, 0.0f, true));      // (nothing to arrest for)
}

TEST_CASE("armed: sees within range and field of view, all round when alert", "[armed]") {
    const glm::vec3 eye(0.0f, 1.6f, 0.0f);
    CHECK(ar::in_view(ar::kSoldier, eye, 0.0f, glm::vec3(0.0f, 1.6f, -50.0f), false));       // (straight ahead: -z)
    CHECK_FALSE(ar::in_view(ar::kSoldier, eye, 0.0f, glm::vec3(0.0f, 1.6f, 50.0f), false));  // (behind him)
    CHECK(ar::in_view(ar::kSoldier, eye, 0.0f, glm::vec3(0.0f, 1.6f, 50.0f), true));         // (alert)
    CHECK_FALSE(ar::in_view(ar::kSoldier, eye, 0.0f, glm::vec3(0.0f, 1.6f, -150.0f), true)); // (out of range)
    CHECK(ar::in_view(ar::kOfficer, eye, 1.5707963f, glm::vec3(30.0f, 1.6f, 0.0f), false));  // (yaw +90: looks toward +x)
    CHECK_FALSE(ar::in_view(ar::kOfficer, eye, 0.0f, glm::vec3(0.0f, 1.6f, -60.0f), false)); // (the officer's range is shorter)
}

TEST_CASE("armed: the hit chance falls with distance, speed, a car, and before settling", "[armed]") {
    const float near = ar::hit_chance(ar::kSoldier, 10.0f, 0.0f, false, 5.0f);
    const float far = ar::hit_chance(ar::kSoldier, 100.0f, 0.0f, false, 5.0f);
    CHECK(near > far);
    CHECK(near < 0.5f);
    CHECK(far >= 0.02f);
    CHECK(ar::hit_chance(ar::kSoldier, 30.0f, 6.0f, false, 5.0f) < ar::hit_chance(ar::kSoldier, 30.0f, 0.0f, false, 5.0f));
    CHECK(ar::hit_chance(ar::kSoldier, 30.0f, 0.0f, true, 5.0f) < ar::hit_chance(ar::kSoldier, 30.0f, 0.0f, false, 5.0f));
    CHECK(ar::hit_chance(ar::kSoldier, 30.0f, 0.0f, false, 0.0f) < ar::hit_chance(ar::kSoldier, 30.0f, 0.0f, false, 5.0f));
}

TEST_CASE("armed: a hit's line goes through the body, a miss's beside it", "[armed]") {
    ar::Rng r; r.s = 12345u;
    const glm::vec3 from(0.0f, 1.5f, 0.0f), to(0.0f, 1.3f, -40.0f);
    for (int i = 0; i < 200; ++i) {
        const bool hit = (i & 1) != 0;
        const glm::vec3 d = ar::shot_dir(from, to, hit, r);
        CHECK(std::abs(glm::length(d) - 1.0f) < 1e-4f);
        // (the line's nearest pass by the chest)
        const glm::vec3 w = to - from;
        const float miss = glm::length(w - d * glm::dot(w, d));
        if (hit) CHECK(miss <= 0.21f);
        else { CHECK(miss >= 0.65f); CHECK(miss <= 1.65f); }
    }
}

TEST_CASE("armed: a reaction time, then bursts with rests; nothing unseen", "[armed]") {
    ar::Rng r; r.s = 7u;
    ar::Gun g;
    const float dt = 1.0f / 60.0f;
    int shots = 0; float first = -1.0f;
    for (int i = 0; i < 600; ++i) {                      // (ten seconds in sight)
        if (g.tick(ar::kSoldier, dt, true, r)) { ++shots; if (first < 0.0f) first = float(i) * dt; }
    }
    CHECK(first >= ar::kSoldier.react_s - dt);
    // (bursts of 3..5 every ~0.4 + 1.4..2.6 s: between 9 and 25 shots in ten seconds)
    CHECK(shots >= 9);
    CHECK(shots <= 25);
    int unseen = 0;
    for (int i = 0; i < 600; ++i) unseen += g.tick(ar::kSoldier, dt, false, r) ? 1 : 0;
    CHECK(unseen == 0);
    CHECK(g.alert == 0.0f);
}

TEST_CASE("armed: who is armed - a guard, a soldier on the run, a police officer on foot", "[armed]") {
    npc::View g; g.kind = npc::Kind::Person; g.look = uint8_t(uint8_t(npc::Dress::Soldier) << 4); g.style = npc::kStyleGuard;
    CHECK(ar::armed_now(g));                                     // (npc.h role_of: a guard)
    npc::View r = g; r.pose = npc::Pose::Run;
    CHECK(ar::armed_now(r));                                     // (a patrol)
    npc::View p; p.kind = npc::Kind::Person; p.look = uint8_t((uint8_t(npc::Dress::Garrison) << 4) | npc::kLookPolice);
    CHECK(ar::armed_now(p));                                     // (an officer out of his car)
    npc::View pc = p; pc.car = 3;
    CHECK_FALSE(ar::armed_now(pc));                              // (in it)
    npc::View pp = p; pp.item = uint8_t(npc::Item::Phone);
    CHECK_FALSE(ar::armed_now(pp));                              // (at a scene with his phone)
    npc::View c; c.kind = npc::Kind::Person; c.look = uint8_t(uint8_t(npc::Dress::Civilian) << 4);
    CHECK_FALSE(ar::armed_now(c));
    npc::View h = g; h.hidden = true;
    CHECK_FALSE(ar::armed_now(h));
}

TEST_CASE("armed: an officer holding a gun is armed, one holding a cup is not", "[armed]") {
    npc::View p; p.kind = npc::Kind::Person; p.look = uint8_t((uint8_t(npc::Dress::Garrison) << 4) | npc::kLookPolice);
    npc::View rifle = p; rifle.item = uint8_t(npc::Item::Rifle);
    CHECK(ar::armed_now(rifle));
    npc::View pistol = p; pistol.item = uint8_t(uint8_t(npc::Item::Pistol) | (uint8_t(npc::Item::Cup) << 4));      // (a cup set down beside him)
    CHECK(ar::armed_now(pistol));
    npc::View cup = p; cup.item = uint8_t(npc::Item::Cup);
    CHECK_FALSE(ar::armed_now(cup));
    npc::View seated = rifle; seated.pose = npc::Pose::Sit;
    CHECK_FALSE(ar::armed_now(seated));
    npc::View civ; civ.kind = npc::Kind::Person; civ.look = uint8_t(uint8_t(npc::Dress::Civilian) << 4); civ.item = uint8_t(npc::Item::Rifle);
    CHECK_FALSE(ar::armed_now(civ));                             // (a gun alone makes nobody an officer)
    CHECK(ar::gun_in_hands(uint8_t(npc::Item::Rifle)));
    CHECK_FALSE(ar::gun_in_hands(uint8_t(uint8_t(npc::Item::Rifle) << 4)));      // (set down, not in the hands)
}

TEST_CASE("armed: a shot's line passes near somebody ahead, not behind or far off", "[armed]") {
    const glm::vec3 o(0.0f), d(0.0f, 0.0f, -1.0f);
    CHECK(ar::shot_passes(o, d, glm::vec3(2.0f, 0.0f, -30.0f), ar::kShotNearM));
    CHECK_FALSE(ar::shot_passes(o, d, glm::vec3(6.0f, 0.0f, -30.0f), ar::kShotNearM));
    CHECK_FALSE(ar::shot_passes(o, d, glm::vec3(0.0f, 0.0f, 30.0f), ar::kShotNearM));      // (behind the shooter)
    CHECK_FALSE(ar::shot_passes(o, d, glm::vec3(0.0f, 0.0f, -500.0f), ar::kShotNearM));    // (beyond the reach)
    CHECK(ar::shot_passes(o, d, glm::vec3(0.0f, 1.0f, 1.0f), ar::kShotNearM));             // (beside the muzzle)
}

TEST_CASE("wanted: a shot at or near the police gives two stars at once, so they fire back", "[wanted]") {
    wt::State s;
    CHECK(s.shot(false, true));
    CHECK(s.stars == 2);
    CHECK(s.stars >= wt::kOfficerFireStars);
    CHECK(s.stars >= wt::kSoldierFireStars);
    // (one star already from shots near civilians: a shot at the police still raises it to two)
    wt::State t;
    CHECK(t.shot(true, false));
    CHECK(t.stars == 1);
    CHECK(t.stars < wt::kOfficerFireStars);
    CHECK_FALSE(t.shot(true, false));
    CHECK(t.stars == 1);
    CHECK(t.shot(true, true));
    CHECK(t.stars == 2);
    // (never lowers; nobody near: nothing)
    wt::State u; u.stars = 4;
    CHECK_FALSE(u.shot(true, true));
    CHECK(u.stars == 4);
    wt::State n;
    CHECK_FALSE(n.shot(false, false));
    CHECK(n.stars == 0);
    // (shooting an officer: at least three - npc_hits.cpp gives KillArmed)
    wt::State k; k.shot(false, true); k.crime(wt::Crime::KillArmed);
    CHECK(k.stars >= 3);
    CHECK(wt::floor_of(wt::Crime::ShotAtArmed) == 2);
}
