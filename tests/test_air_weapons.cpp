// The flown aircraft's systems and weapons (engine/air_weapons.h): the afterburner, the flaps, a bomb's
// fall, the gun's rounds, a missile's guidance and seeker, the flares' odds, damage, the cockpit's tones.
#include "engine/air_weapons.h"

#include <catch2/catch_test_macros.hpp>
#include <glm/glm.hpp>

#include <cmath>
#include <vector>

using namespace vibe::airw;

TEST_CASE("the afterburner: Shift lights it from any throttle and takes the throttle to full", "[air]") {
    Burner b; float thr = 0.4f;
    REQUIRE_FALSE(burner_step(b, false, false, 0.0f, thr));
    REQUIRE(thr == 0.4f);
    REQUIRE(burner_step(b, true, false, 0.0f, thr));                 // (from 40 %: it was nothing below 95 %)
    REQUIRE(thr == 1.0f);
    REQUIRE_FALSE(burner_step(b, false, false, 0.0f, thr));          // (let go: out; the throttle stays where it is)
    REQUIRE(thr == 1.0f);
    REQUIRE_FALSE(burner_step(b, true, false, -1.0f, thr));          // (pulling the throttle back wins)
}

TEST_CASE("the afterburner on the controller is a latch that the throttle pulled back lets go", "[air]") {
    Burner b; float thr = 0.2f;
    REQUIRE(burner_step(b, false, true, 0.0f, thr));                 // (one press)
    for (int i = 0; i < 100; ++i) REQUIRE(burner_step(b, false, false, 0.0f, thr));      // (stays lit with the stick let go)
    REQUIRE(burner_step(b, false, false, 0.5f, thr));
    REQUIRE_FALSE(burner_step(b, false, false, -0.8f, thr));         // (stick back)
    REQUIRE_FALSE(burner_step(b, false, false, 0.0f, thr));          // (and the latch is gone)
    REQUIRE(burner_step(b, false, true, 0.0f, thr));
    REQUIRE_FALSE(burner_step(b, false, true, 0.0f, thr));           // (a second press puts it out)
}

TEST_CASE("flaps: three notches, and blown back up when too fast", "[air]") {
    REQUIRE(flaps_notch(0.0f, 1) == 0.5f);
    REQUIRE(flaps_notch(0.5f, 1) == 1.0f);
    REQUIRE(flaps_notch(1.0f, 1) == 1.0f);
    REQUIRE(flaps_notch(1.0f, -1) == 0.5f);
    REQUIRE(flaps_notch(1.0f, 0) == 0.0f);
    float p = 0.0f;
    for (int i = 0; i < 600; ++i) p = flaps_step(p, 1.0f, 80.0f, 1.0f / 120.0f);
    REQUIRE(p > 0.99f);
    for (int i = 0; i < 600; ++i) p = flaps_step(p, 1.0f, kFlapsBlowUp + 10.0f, 1.0f / 120.0f);
    REQUIRE(p < 0.01f);
}

TEST_CASE("a bomb falls with the aircraft's velocity: from 600 m at 200 m/s it lands ~2 km on, in ~11 s", "[air]") {
    auto flat = [](float, float) { return 0.0f; };
    const Impact im = bomb_impact(glm::vec3(0.0f, 600.0f, 0.0f), glm::vec3(200.0f, 0.0f, 0.0f), flat);
    REQUIRE(im.hit);
    // without the air: t = sqrt(2h/g) = 11.06 s, x = 2212 m; the drag holds it a little longer and shorter
    REQUIRE(im.t > 11.06f);
    REQUIRE(im.t < 12.0f);
    REQUIRE(im.at.x < 2212.0f);
    REQUIRE(im.at.x > 1800.0f);
    REQUIRE(std::abs(im.at.y) < 0.5f);
    REQUIRE(std::abs(im.at.z) < 1e-3f);
}

TEST_CASE("a bomb's fall matches the vacuum's when slow and low", "[air]") {
    glm::vec3 p(0.0f, 20.0f, 0.0f), v(0.0f);
    float t = 0.0f;
    while (p.y > 0.0f && t < 10.0f) { bomb_step(p, v, 1.0f / 240.0f); t += 1.0f / 240.0f; }
    REQUIRE(std::abs(t - std::sqrt(2.0f * 20.0f / kG)) < 0.02f);
}

TEST_CASE("the gun's rounds slow in the air and drop", "[air]") {
    glm::vec3 p(0.0f, 1000.0f, 0.0f), v(kGunSpeed, 0.0f, 0.0f);
    for (int i = 0; i < 120; ++i) round_step(p, v, 1.0f / 120.0f);   // 1 s
    REQUIRE(v.x < kGunSpeed * 0.85f);
    REQUIRE(p.x > 700.0f);
    REQUIRE(p.y < 1000.0f - 4.0f);
}

TEST_CASE("the seeker sees only within its gimbal", "[air]") {
    REQUIRE(seeker_sees(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(100.0f, 30.0f, 0.0f)));
    REQUIRE_FALSE(seeker_sees(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 100.0f, 0.0f)));
    REQUIRE_FALSE(seeker_sees(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-100.0f, 0.0f, 0.0f)));
}

TEST_CASE("proportional navigation turns toward where the target goes", "[air]") {
    // target straight ahead and crossing to +z: the command has +z
    const glm::vec3 a = pn_accel(glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f), glm::vec3(2000.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 200.0f));
    REQUIRE(a.z > 10.0f);
    REQUIRE(std::abs(a.x) < 1e-3f);
}

namespace {
// A missile from the ground at a target flying level; returns the least miss distance.
float fly_missile(glm::vec3 tp, glm::vec3 tv, float secs = kMslLife) {
    Missile m; m.pos = glm::vec3(0.0f, 2.0f, 0.0f);
    m.vel = glm::normalize(tp - m.pos) * 20.0f;
    float best = 1e9f;
    const float dt = 1.0f / 120.0f;
    for (float t = 0.0f; t < secs; t += dt) {
        const glm::vec3 m0 = m.pos, t0 = tp;
        tp += tv * dt;
        const bool see = seeker_sees(m.pos, m.vel, tp);
        missile_step(m, see, tp, tv, dt);
        best = std::min(best, closest_approach(m0, m.pos, t0, tp));
        if (m.pos.y < 0.0f) break;
    }
    return best;
}
}  // namespace

TEST_CASE("a missile at an aircraft flying level across its front at 200 m/s, 3 km off, comes within the fuse", "[air]") {
    const float miss = fly_missile(glm::vec3(2500.0f, 800.0f, -1200.0f), glm::vec3(0.0f, 0.0f, 200.0f));
    REQUIRE(miss < kMslFuse);
}

TEST_CASE("a missile cannot catch an aircraft running away far out at full speed", "[air]") {
    // 6 km off and opening at 300 m/s: the motor burns out, the drag takes its speed, it falls short
    const float miss = fly_missile(glm::vec3(6000.0f, 1500.0f, 0.0f), glm::vec3(300.0f, 0.0f, 0.0f));
    REQUIRE(miss > 100.0f);
}

TEST_CASE("time to go: closing, and opening", "[air]") {
    REQUIRE(std::abs(time_to_go(glm::vec3(0.0f), glm::vec3(500.0f, 0.0f, 0.0f), glm::vec3(1000.0f, 0.0f, 0.0f), glm::vec3(0.0f)) - 2.0f) < 1e-3f);
    REQUIRE(time_to_go(glm::vec3(0.0f), glm::vec3(100.0f, 0.0f, 0.0f), glm::vec3(1000.0f, 0.0f, 0.0f), glm::vec3(300.0f, 0.0f, 0.0f)) > 1e8f);
}

TEST_CASE("flares: timed right, from the side, they work most of the time; too early, too late, or into the afterburner far less", "[air]") {
    const float good = flare_decoy_odds(2.0f, 0.0f, false, 0.5f);
    REQUIRE(good > 0.45f);
    const float pair[2] = { good, good };
    REQUIRE(salvo_odds(pair, 2) > 0.7f);
    REQUIRE(flare_decoy_odds(8.0f, 0.0f, false, 0.5f) < good * 0.4f);          // (too early)
    REQUIRE(flare_decoy_odds(0.3f, 0.0f, false, 0.5f) < good * 0.2f);          // (too late)
    REQUIRE(flare_decoy_odds(2.0f, 1.0f, false, 0.5f) < good * 0.7f);          // (it looks up the tail pipe)
    REQUIRE(flare_decoy_odds(2.0f, 0.0f, true, 0.5f) < good * 0.7f);           // (the afterburner outshines the flare)
    REQUIRE(flare_decoy_odds(2.0f, 0.0f, false, 0.05f) < good * 0.7f);         // (not burning bright yet)
    for (float t : { 0.0f, 0.5f, 2.0f, 5.0f, 20.0f })
        for (float c : { -1.0f, 0.0f, 1.0f }) {
            const float p = flare_decoy_odds(t, c, false, 1.0f);
            REQUIRE(p >= 0.0f); REQUIRE(p <= 0.85f);
        }
}

TEST_CASE("damage: a missile's blast by its miss, what is left of the engine and the controls, a belly landing", "[air]") {
    REQUIRE(missile_damage(2.0f) == 100.0f);
    REQUIRE(missile_damage(10.0f) > 20.0f);
    REQUIRE(missile_damage(10.0f) < 80.0f);
    REQUIRE(missile_damage(30.0f) == 0.0f);
    REQUIRE(engine_power(100.0f) == 1.0f);
    REQUIRE(engine_power(0.0f) < 0.4f);
    REQUIRE(control_power(10.0f) < 1.0f);
    REQUIRE(belly_damage(70.0f) > 40.0f);
    REQUIRE(belly_damage(70.0f) < 90.0f);
    REQUIRE(smoking(50.0f)); REQUIRE_FALSE(burning(50.0f)); REQUIRE(burning(20.0f));
}

TEST_CASE("restricted airspace: inside the circle and under its ceiling", "[air]") {
    const Restricted z[1] = { { 100.0f, 0.0f, 500.0f, 800.0f } };
    REQUIRE(in_restricted(glm::vec3(300.0f, 0.0f, 0.0f), 200.0f, z, 1));
    REQUIRE_FALSE(in_restricted(glm::vec3(300.0f, 0.0f, 0.0f), 900.0f, z, 1));
    REQUIRE_FALSE(in_restricted(glm::vec3(700.0f, 0.0f, 0.0f), 200.0f, z, 1));
    REQUIRE(in_restricted(glm::vec3(700.0f, 0.0f, 0.0f), 200.0f, z, 1, 1.3f));
}

TEST_CASE("the cockpit's tones: the lock beeps with gaps, the launch warning never stops, the gun fires its rounds", "[air]") {
    CockpitTones T;
    std::vector<float> buf(CockpitTones::kRate);             // 1 s
    T.mode = CockpitTones::Lock;
    T.read(buf.data(), buf.size());
    int silent = 0, loud = 0;
    for (float s : buf) { if (std::abs(s) < 1e-6f) ++silent; else if (std::abs(s) > 0.1f) ++loud; }
    REQUIRE(silent > CockpitTones::kRate / 3);               // (half the time off)
    REQUIRE(loud > CockpitTones::kRate / 10);
    T.mode = CockpitTones::Launch;
    T.read(buf.data(), buf.size());
    // never off for more than a cycle of its tone
    int run = 0, worst = 0;
    for (float s : buf) { run = std::abs(s) < 0.02f ? run + 1 : 0; worst = std::max(worst, run); }
    REQUIRE(worst < 40);
    // the gun: kGunRps rounds a second - count the thumps' onsets
    T.mode = CockpitTones::Off; T.gun = true;
    T.read(buf.data(), buf.size());
    // (in blocks of 2 ms: a round is counted when a block is loud after one that was quiet)
    int onsets = 0; bool armed = true;
    const size_t B = CockpitTones::kRate / 500;
    for (size_t i = 0; i + B <= buf.size(); i += B) {
        float mx = 0.0f;
        for (size_t k = 0; k < B; ++k) mx = std::max(mx, std::abs(buf[i + k]));
        if (armed && mx > 0.25f) { ++onsets; armed = false; }
        else if (mx < 0.08f) armed = true;
    }
    REQUIRE(onsets > int(kGunRps * 0.6f));
    REQUIRE(onsets < int(kGunRps * 1.4f));
}

TEST_CASE("a bomb's mark from high up asks the ground few times and lands where every step's look would put it", "[air]") {
    // rolling ground (slopes well under 45 degrees), 2 km up at 200 m/s: the HUD does this every frame
    int asked = 0;
    auto hills = [&](float x, float z) { ++asked; return 40.0f + 25.0f * std::sin(x * 0.01f) + 15.0f * std::cos(z * 0.013f + x * 0.004f); };
    const glm::vec3 p(100.0f, 2040.0f, -50.0f), v(190.0f, -10.0f, 60.0f);
    const Impact im = bomb_impact(p, v, hills, 0.05f, 40.0f);
    REQUIRE(im.hit);
    CHECK(asked < 80);                       // (it was one a step: ~430)
    // every step's look, by hand
    glm::vec3 q = p, w = v; float t = 0.0f;
    for (; t < 40.0f; t += 0.05f) { bomb_step(q, w, 0.05f); if (q.y <= hills(q.x, q.z)) break; }
    CHECK(std::abs(im.t - t) < 0.06f);
    CHECK(glm::distance(im.at, q) < 15.0f);  // (within the last step's travel)
}
