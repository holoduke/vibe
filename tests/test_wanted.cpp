// Wanted level (game/wanted.h) and armed people (npc/armed.h): the star rules, their decay, an arrest; what an armed
// person sees, how often he fires and how well he aims - all without an engine.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "game/wanted.h"
#include "npc/armed.h"
#include "npc/combat_ai.h"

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

TEST_CASE("armed: an officer busy at a scene keeps his task until called, then drops it after a short reaction", "[armed]") {
    npc::View p; p.kind = npc::Kind::Person; p.look = uint8_t((uint8_t(npc::Dress::Garrison) << 4) | npc::kLookPolice);
    CHECK_FALSE(ar::busy_officer(p));                            // (on foot, nothing to do: armed, in the fight's hands)
    npc::View kneel = p; kneel.mood = uint8_t(npc::Mood::Gather);
    CHECK(ar::busy_officer(kneel));                              // (at the scene: kneeling, pointing, looking round)
    npc::View phone = p; phone.item = uint8_t(npc::Item::Phone);
    CHECK(ar::busy_officer(phone));
    CHECK_FALSE(ar::armed_now(phone));                           // (not armed with the phone in his hand - but busy: he can be called)
    npc::View in_car = kneel; in_car.car = 2;
    CHECK_FALSE(ar::busy_officer(in_car));
    npc::View soldier = kneel; soldier.look = uint8_t(uint8_t(npc::Dress::Soldier) << 4);
    CHECK_FALSE(ar::busy_officer(soldier));
    // (not called: his task goes on, however long)
    ar::Wake w; ar::Rng r; r.s = 7u;
    for (int i = 0; i < 600; ++i) CHECK_FALSE(w.tick(false, 1.0f / 60.0f, r));
    // (called once: he drops it after kWakeMin .. kWakeMax, even if the call is not repeated)
    float t = 0.0f;
    bool on = w.tick(true, 1.0f / 60.0f, r);
    while (!on && t < 5.0f) { t += 1.0f / 60.0f; on = w.tick(false, 1.0f / 60.0f, r); }
    CHECK(on);
    CHECK(t >= ar::kWakeMin - 0.02f);
    CHECK(t <= ar::kWakeMax + 0.02f);
    CHECK(w.tick(false, 1.0f / 60.0f, r));                      // (stays dropped)
    w.reset();
    CHECK_FALSE(w.tick(false, 1.0f / 60.0f, r));
}

TEST_CASE("armed: sight passes see-through things (a fence's mesh), not walls; one clear point and a short memory are enough", "[armed]") {
    // the world along x: a fence (see-through) from 10 to 10.2, a wall from 30 to 30.3
    struct Box { float x0, x1; bool see; };
    std::vector<Box> world = { { 10.0f, 10.2f, true }, { 30.0f, 30.3f, false } };
    auto cast = [&](glm::vec3 p, glm::vec3 u, float len, glm::vec3& hit) {
        float best = 1e9f;
        for (const Box& b : world) {
            if (u.x <= 0.0f) continue;
            const float t = (b.x0 - p.x) / u.x;
            if (t >= 0.0f && t <= len && t < best) best = t;
        }
        if (best > 1e8f) return false;
        hit = p + u * best;
        return true;
    };
    auto screen = [&](glm::vec3 h, glm::vec3 u, float& through) {
        for (const Box& b : world)
            if (h.x >= b.x0 - 0.03f && h.x <= b.x1 + 0.03f) { through = (b.x1 - h.x) / u.x; return b.see; }
        return false;
    };
    const glm::vec3 eye(0.0f, 1.55f, 0.0f);
    CHECK(ar::line_seen(eye, glm::vec3(20.0f, 1.6f, 0.0f), cast, screen));          // (through the fence)
    CHECK_FALSE(ar::line_seen(eye, glm::vec3(40.0f, 1.6f, 0.0f), cast, screen));    // (the wall stops it)
    CHECK(ar::line_seen(eye, glm::vec3(5.0f, 1.6f, 0.0f), cast, screen));           // (nothing between)
    auto no_screen = [](glm::vec3, glm::vec3, float&) { return false; };
    CHECK_FALSE(ar::line_seen(eye, glm::vec3(20.0f, 1.6f, 0.0f), cast, no_screen)); // (as before: the fence's box blocked him)
    // (several points of him: one clear line is enough)
    const glm::vec3 pts[2] = { glm::vec3(40.0f, 1.6f, 0.0f), glm::vec3(20.0f, 1.3f, 0.0f) };
    int asked = 0;
    CHECK(ar::sees_any(pts, 2, [&](glm::vec3 q) { ++asked; return ar::line_seen(eye, q, cast, screen); }));
    CHECK(asked == 2);
    // (a look that fails between two that do not: still seen - no "seen / unseen" by turns)
    ar::Sight s;
    CHECK_FALSE(s.seen());
    s.looked(true); CHECK(s.seen());
    s.tick(0.25f); s.looked(false); CHECK(s.seen());
    s.tick(0.25f); s.looked(true); CHECK(s.seen());
    s.tick(0.3f); s.looked(false); s.tick(0.3f); s.looked(false);
    CHECK_FALSE(s.seen());                                       // (gone for longer than kSightMemoryS)
}

// ---- THE FIGHT (npc/combat_ai.h)
namespace cb = vibe::npc::combat;
namespace {
cb::Sense sense(glm::vec3 me, glm::vec3 target, bool sees, bool hostile = true) {
    cb::Sense s; s.hostile = hostile; s.sees = sees; s.me = me; s.target = target; s.range = ar::kOfficer.range; return s;
}
}

TEST_CASE("fight: not hostile, nothing; seen, he asks for cover, runs there and fires from it by turns", "[fight]") {
    cb::Brain b;
    const glm::vec3 me(0.0f), foe(0.0f, 0.0f, -30.0f);
    CHECK_FALSE(b.tick(sense(me, foe, true, false), 0.1f).fight);
    cb::Order o = b.tick(sense(me, foe, true), 0.1f);
    CHECK(o.fight);
    CHECK(o.want_cover);
    CHECK_FALSE(o.move);
    npc::CoverPoint c; c.pos = glm::vec3(4.0f, 0.0f, -3.0f); c.normal = glm::vec3(0.0f, 0.0f, -1.0f); c.low = true;
    b.cover(&c);
    o = b.tick(sense(me, foe, true), 0.0f);
    CHECK(o.st == cb::State::TakeCover);
    CHECK(o.move);
    CHECK(o.speed == cb::kRunV);
    CHECK_FALSE(o.may_fire);                                     // (no shots on the run)
    CHECK(glm::distance(o.go, c.pos) < 1e-3f);
    // there: down first, then up and firing, by turns
    o = b.tick(sense(c.pos, foe, true), 0.1f);
    CHECK(o.st == cb::State::Fire);
    CHECK_FALSE(o.move);
    int up = 0, down = 0, crouched = 0;
    for (int i = 0; i < 80; ++i) {
        o = b.tick(sense(c.pos, foe, true), 0.1f);
        REQUIRE(o.st == cb::State::Fire);
        (o.may_fire ? up : down) += 1;
        crouched += o.crouch ? 1 : 0;
        CHECK(!(o.may_fire && o.crouch));
    }
    CHECK(up > 10);
    CHECK(down > 10);
    CHECK(crouched == down);                                     // (a low cover: down is crouched)
}

TEST_CASE("fight: no cover - he fights where he stands", "[fight]") {
    cb::Brain b;
    const glm::vec3 me(0.0f), foe(0.0f, 0.0f, -30.0f);
    cb::Order o = b.tick(sense(me, foe, true), 0.1f);
    REQUIRE(o.want_cover);
    b.cover(nullptr);
    o = b.tick(sense(me, foe, true), 0.0f);
    CHECK(o.st == cb::State::Fire);
    CHECK(o.may_fire);
    CHECK_FALSE(o.crouch);
}

TEST_CASE("fight: lost - he chases to where he saw him, searches, gives up", "[fight]") {
    cb::Brain b;
    glm::vec3 me(0.0f);
    const glm::vec3 foe(0.0f, 0.0f, -30.0f);
    b.tick(sense(me, foe, true), 0.1f);
    b.cover(nullptr);
    b.tick(sense(me, foe, true), 0.0f);
    cb::Order o;
    for (int i = 0; i < 40; ++i) o = b.tick(sense(me, glm::vec3(100.0f), false), 0.1f);
    CHECK(o.st == cb::State::Chase);
    CHECK(o.move);
    CHECK(glm::distance(o.go, foe) < 1e-3f);                    // (where he last saw him, not where he is now)
    me = foe;
    o = b.tick(sense(me, glm::vec3(100.0f), false), 0.1f);
    CHECK(o.st == cb::State::Search);
    CHECK(o.speed == cb::kWalkV);
    for (int i = 0; i < int(cb::kSearchS / 0.1f) + 5; ++i) o = b.tick(sense(me, glm::vec3(100.0f), false), 0.1f);
    CHECK(o.st == cb::State::Idle);
    CHECK_FALSE(o.fight);
}

TEST_CASE("fight: gunfire heard - he goes to where it came from", "[fight]") {
    cb::Brain b;
    cb::Sense s = sense(glm::vec3(0.0f), glm::vec3(0.0f), false);
    s.heard = true; s.heard_at = glm::vec3(20.0f, 0.0f, 0.0f);
    const cb::Order o = b.tick(s, 0.1f);
    CHECK(o.st == cb::State::Chase);
    CHECK(glm::distance(o.go, s.heard_at) < 1e-3f);
}

TEST_CASE("fight: under fire he stays down longer and aims worse; flanked he moves", "[fight]") {
    const glm::vec3 foe(0.0f, 0.0f, -30.0f);
    npc::CoverPoint c; c.pos = glm::vec3(0.0f); c.normal = glm::vec3(0.0f, 0.0f, -1.0f); c.low = true;
    auto up_share = [&](bool fire_on_him, float& aim) {
        cb::Brain b;
        b.tick(sense(c.pos, foe, true), 0.1f); b.cover(&c); b.tick(sense(c.pos, foe, true), 0.0f);
        int up = 0; aim = 1.0f;
        for (int i = 0; i < 300; ++i) {
            if (fire_on_him && i % 5 == 0) b.shot_near();
            const cb::Order o = b.tick(sense(c.pos, foe, true), 0.05f);
            up += o.may_fire ? 1 : 0; aim = std::min(aim, o.aim_k);
            if (o.st != cb::State::Fire) break;
        }
        return up;
    };
    float aim_calm = 0.0f, aim_pinned = 0.0f;
    const int calm = up_share(false, aim_calm), pinned = up_share(true, aim_pinned);
    CHECK(pinned < calm / 2);
    CHECK(aim_calm == 1.0f);
    CHECK(aim_pinned < 0.7f);
    // flanked: his cover no longer between them - another one, not this
    cb::Brain b;
    b.tick(sense(c.pos, foe, true), 0.1f); b.cover(&c); b.tick(sense(c.pos, foe, true), 0.0f);
    cb::Sense s = sense(c.pos, foe, true); s.covered = false;
    cb::Order o = b.tick(s, 0.1f);
    for (int i = 0; i < 40 && o.st == cb::State::Fire; ++i) o = b.tick(s, 0.1f);      // (after kFlankedS in it)
    CHECK(o.st == cb::State::Reposition);
    CHECK(o.want_cover);
    REQUIRE(b.avoid() != nullptr);
    CHECK(cb::cover_score(c, c.pos, foe, 55.0f, false, b.avoid()) == cb::kNoCover);
}

TEST_CASE("fight: a cover must face the threat; near beats far; a flank goes round", "[fight]") {
    const glm::vec3 me(0.0f), foe(0.0f, 0.0f, -30.0f);
    npc::CoverPoint good; good.pos = glm::vec3(2.0f, 0.0f, -1.0f); good.normal = glm::vec3(0.0f, 0.0f, -1.0f);
    npc::CoverPoint away = good; away.normal = glm::vec3(0.0f, 0.0f, 1.0f);
    npc::CoverPoint far = good; far.pos = glm::vec3(18.0f, 0.0f, 2.0f);
    CHECK(cb::cover_score(away, me, foe, 55.0f, false) == cb::kNoCover);
    CHECK(cb::cover_score(good, me, foe, 55.0f, false) > cb::cover_score(far, me, foe, 55.0f, false));
    npc::CoverPoint side; side.pos = glm::vec3(12.0f, 0.0f, -18.0f); side.normal = glm::normalize(glm::vec3(-12.0f, 0.0f, -12.0f));
    const std::vector<npc::CoverPoint> cs = { good, away, side };
    CHECK(cb::pick_cover(cs, me, foe, 55.0f, false) == 0);
    CHECK(cb::pick_cover(cs, me, foe, 55.0f, true) == 2);
    CHECK(cb::pick_cover({ away }, me, foe, 55.0f, false) == -1);
    npc::CoverPoint at_him = good; at_him.pos = foe + glm::vec3(0.0f, 0.0f, 3.0f);
    CHECK(cb::cover_score(at_him, me, foe, 55.0f, false) == cb::kNoCover);      // (too near the threat)
}

TEST_CASE("fight: only a cover he can see the threat from when up; none - he fights where he stands", "[fight]") {
    const glm::vec3 me(0.0f), foe(0.0f, 0.0f, -30.0f);
    npc::CoverPoint wall; wall.pos = glm::vec3(2.0f, 0.0f, -1.0f); wall.normal = glm::vec3(0.0f, 0.0f, -1.0f); wall.low = false;
    npc::CoverPoint low = wall; low.pos = glm::vec3(-4.0f, 0.0f, -2.0f); low.low = true;
    const std::vector<npc::CoverPoint> cs = { wall, low };
    CHECK(cb::pick_cover(cs, me, foe, 55.0f, false) == 0);                       // (the best scored: the wall)
    // from behind the wall he would not see him: the low cover he can fire over
    int asked = 0;
    CHECK(cb::pick_cover_seen(cs, me, foe, 55.0f, false, nullptr, [&](const npc::CoverPoint& c) { ++asked; return c.low; }) == 1);
    CHECK(asked == 2);
    CHECK(cb::pick_cover_seen(cs, me, foe, 55.0f, false, nullptr, [](const npc::CoverPoint&) { return true; }) == 0);
    CHECK(cb::pick_cover_seen(cs, me, foe, 55.0f, false, nullptr, [](const npc::CoverPoint&) { return false; }) == -1);
    // (no cover for the brain: FIRE where he stands - and he may fire while he sees him)
    cb::Brain b;
    cb::Order o = b.tick(sense(me, foe, true), 0.016f);
    REQUIRE(o.want_cover);
    b.cover(nullptr);
    o = b.tick(sense(me, foe, true), 0.016f);
    CHECK(o.st == cb::State::Fire);
    CHECK(o.may_fire);
}

TEST_CASE("fight: come to cover with the target unseen on the run, he looks before he chases; flanked only after a while", "[fight]") {
    const glm::vec3 me(0.0f), foe(0.0f, 0.0f, -30.0f);
    cb::Brain b;
    cb::Order o = b.tick(sense(me, foe, true), 0.016f);
    REQUIRE(o.want_cover);
    npc::CoverPoint c; c.pos = glm::vec3(0.0f, 0.0f, -4.0f); c.normal = glm::vec3(0.0f, 0.0f, -1.0f); c.low = true;
    b.cover(&c);
    // he runs there 5 s without seeing him
    glm::vec3 at = me;
    for (int i = 0; i < 300; ++i) { at = glm::mix(me, c.pos, float(i) / 299.0f); o = b.tick(sense(at, foe, false), 1.0f / 60.0f); }
    o = b.tick(sense(c.pos, foe, false), 1.0f / 60.0f);
    CHECK(o.st == cb::State::Fire);                              // (there: he looks - not off on a chase at once)
    for (int i = 0; i < 10; ++i) o = b.tick(sense(c.pos, foe, true), 1.0f / 60.0f);
    CHECK(o.st == cb::State::Fire);
    // his cover no longer between them: not at once ...
    cb::Sense s = sense(c.pos, foe, true); s.covered = false;
    o = b.tick(s, 1.0f / 60.0f);
    CHECK(o.st == cb::State::Fire);
    // ... after kFlankedS in it
    for (int i = 0; i < 120 && o.st == cb::State::Fire; ++i) o = b.tick(s, 1.0f / 60.0f);
    CHECK(o.st != cb::State::Fire);
}

TEST_CASE("wanted: a player at the wheel is in a car - known by the car he owns and sits in, not by a passenger's key", "[wanted]") {
    REQUIRE(ar::drives(7u, true, 7u));                 // his car, and he sits in it
    REQUIRE_FALSE(ar::drives(7u, false, 7u));          // his car, left standing: he is on foot
    REQUIRE_FALSE(ar::drives(9u, true, 7u));           // somebody else's
    REQUIRE_FALSE(ar::drives(0u, true, 0u));           // nobody's car, nobody
}
