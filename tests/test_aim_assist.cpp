// Aim assist for the controller (src/game/aim_assist.h): who is chosen, the friction and pull curves,
// the snap, the bend - and what must never happen (a neutral person, a target behind a wall).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "game/aim_assist.h"

#include <vector>

using namespace vibe::game;
using Catch::Matchers::WithinAbs;

namespace {
constexpr float kDeg = 0.01745329252f;
const glm::vec3 kEye(0.0f, 1.7f, 0.0f);
aim::Target person(uint32_t id, glm::vec3 pos, bool hostile = true) {
    aim::Target t; t.id = id; t.pos = pos; t.hostile = hostile; t.radius = 0.35f; return t;
}
// a point `dist` ahead of the eye (yaw 0 looks toward -z), `deg` to the right
glm::vec3 ahead(float dist, float deg, float up_deg = 0.0f) { return kEye + aim::forward(deg * kDeg, up_deg * kDeg) * dist; }
const auto kSeen = [](const aim::Target&) { return true; };
}  // namespace

TEST_CASE("aim assist: off is off, and the strengths are in order", "[aimassist]") {
    CHECK_FALSE(aim::tuning(aim::kOff, aim::Weapon::Rifle).on());
    const aim::Tuning l = aim::tuning(aim::kLight, aim::Weapon::Rifle), n = aim::tuning(aim::kNormal, aim::Weapon::Rifle),
                      s = aim::tuning(aim::kStrong, aim::Weapon::Rifle);
    CHECK(l.on());
    CHECK(l.friction_min > n.friction_min); CHECK(n.friction_min > s.friction_min);
    CHECK(s.friction_min > 0.25f);                       // never a view that sticks
    CHECK(l.pull < n.pull); CHECK(n.pull < s.pull);
    CHECK(s.pull < 1.0f);                                // never the whole of the target's motion: no lock-on
    CHECK(l.snap_cone < n.snap_cone); CHECK(n.snap_cone < s.snap_cone);
    CHECK(s.snap_cone < 12.0f * kDeg);
    CHECK(s.bend_margin < 2.0f * kDeg);
    // the rifle reaches further than the laser
    CHECK(aim::tuning(2, aim::Weapon::Rifle).range[0] > aim::tuning(2, aim::Weapon::Laser).range[0]);
}

TEST_CASE("aim assist: angles follow the player's convention", "[aimassist]") {
    CHECK_THAT(aim::forward(0.0f, 0.0f).z, WithinAbs(-1.0, 1e-6));
    CHECK_THAT(aim::forward(90.0f * kDeg, 0.0f).x, WithinAbs(1.0, 1e-6));
    const glm::vec2 a = aim::angles_of(aim::forward(0.7f, -0.3f) * 12.0f);
    CHECK_THAT(a.x, WithinAbs(0.7, 1e-5));
    CHECK_THAT(a.y, WithinAbs(-0.3, 1e-5));
    CHECK_THAT(aim::wrap(3.5f), WithinAbs(3.5 - 2.0 * 3.14159265, 1e-5));
}

TEST_CASE("aim assist: only a hostile target in range and in the cone is chosen", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kNormal, aim::Weapon::Rifle);
    std::vector<aim::Target> ts = {
        person(1, ahead(30.0f, 1.0f), false),        // a bystander right at the reticle
        person(2, ahead(40.0f, 2.0f)),               // hostile, a little off
        person(3, ahead(400.0f, 0.0f)),              // hostile, far out of range
        person(4, ahead(20.0f, 40.0f)),              // hostile, far off to the side
        person(5, kEye - aim::forward(0.0f, 0.0f) * 10.0f),      // behind
    };
    const aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, ts.data(), int(ts.size()), t, t.friction_margin, 1.0f, kSeen);
    REQUIRE(p);
    CHECK(ts[size_t(p.index)].id == 2);
    CHECK_THAT(p.dyaw, WithinAbs(2.0 * kDeg, 1e-3));
    // nobody hostile: nobody
    for (auto& x : ts) x.hostile = false;
    CHECK_FALSE(aim::pick(kEye, 0.0f, 0.0f, ts.data(), int(ts.size()), t, t.friction_margin, 1.0f, kSeen));
}

TEST_CASE("aim assist: the reticle on two - the nearer; off both - the one nearer the reticle", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kNormal, aim::Weapon::Rifle);
    std::vector<aim::Target> on = { person(1, ahead(60.0f, 0.05f)), person(2, ahead(20.0f, 0.1f)) };
    aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, on.data(), 2, t, t.friction_margin, 1.0f, kSeen);
    REQUIRE(p); CHECK(on[size_t(p.index)].id == 2);
    std::vector<aim::Target> off = { person(1, ahead(20.0f, 3.0f)), person(2, ahead(60.0f, -1.5f)) };
    p = aim::pick(kEye, 0.0f, 0.0f, off.data(), 2, t, t.snap_cone, 1.0f, kSeen);
    REQUIRE(p); CHECK(off[size_t(p.index)].id == 2);
}

TEST_CASE("aim assist: never through a wall - and the one beside the wall is still found", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kStrong, aim::Weapon::Rifle);
    std::vector<aim::Target> ts = { person(1, ahead(25.0f, 0.2f)), person(2, ahead(30.0f, 2.0f)) };
    int asked = 0;
    const auto wall_before_1 = [&](const aim::Target& x) { ++asked; return x.id != 1; };
    aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, ts.data(), 2, t, t.snap_cone, 1.0f, wall_before_1);
    REQUIRE(p);
    CHECK(ts[size_t(p.index)].id == 2);
    CHECK(p.blocked == 1);
    CHECK(asked == 2);
    // everybody behind it: nobody, and the helps give nothing
    const auto none = [&](const aim::Target&) { return false; };
    p = aim::pick(kEye, 0.0f, 0.0f, ts.data(), 2, t, t.snap_cone, 1.0f, none);
    CHECK_FALSE(p);
    CHECK(p.blocked == 2);
    CHECK(aim::friction(p, t, 1.0f) == 1.0f);
    aim::Tracker tr;
    CHECK(glm::length(tr.pull(p, nullptr, kEye, t, 1.0f, true, 0.016f)) == 0.0f);
    aim::Snap s; s.start(p, t);
    CHECK_FALSE(s.busy());
    // the line of sight is asked for a few candidates only, however many stand in the cone
    std::vector<aim::Target> crowd;
    for (uint32_t i = 0; i < 40; ++i) crowd.push_back(person(10 + i, ahead(20.0f + float(i), 0.1f * float(i % 7))));
    asked = 0;
    const auto count = [&](const aim::Target&) { ++asked; return false; };
    CHECK_FALSE(aim::pick(kEye, 0.0f, 0.0f, crowd.data(), int(crowd.size()), t, t.snap_cone, 1.0f, count));
    CHECK(asked == aim::kSightTries);
}

TEST_CASE("aim assist: friction is full on the target, gone beyond the margin, smooth between", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kNormal, aim::Weapon::Laser);
    float last = 0.0f;
    for (float deg = 0.0f; deg <= 6.0f; deg += 0.25f) {
        std::vector<aim::Target> ts = { person(1, ahead(30.0f, deg)) };
        const aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, ts.data(), 1, t, 10.0f * kDeg, 1.0f, kSeen);
        const float f = aim::friction(p, t, 1.0f);
        CHECK(f >= t.friction_min - 1e-5f);
        CHECK(f <= 1.0f);
        CHECK(f >= last - 1e-5f);                 // never more friction further out
        CHECK(f - last < 0.12f + (deg == 0.0f ? 1.0f : 0.0f));     // no step
        last = f;
        if (deg == 0.0f) CHECK_THAT(f, WithinAbs(t.friction_min, 1e-4));
    }
    CHECK_THAT(last, WithinAbs(1.0, 1e-5));
    // sights up (the picture twice as large): the same margin on screen is half the angle
    std::vector<aim::Target> ts = { person(1, ahead(30.0f, 2.5f)) };
    const aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, ts.data(), 1, t, 10.0f * kDeg, 1.0f, kSeen);
    CHECK(aim::friction(p, t, 0.5f) > aim::friction(p, t, 1.0f));
}

TEST_CASE("aim assist: the pull follows a walking target, only with input, never all of it", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kNormal, aim::Weapon::Rifle);
    const float dt = 1.0f / 60.0f;
    // A man 20 m ahead walks to the right at 1.4 m/s; the stick is held still but the player walks (input).
    auto run = [&](bool active, int strength) {
        const aim::Tuning tt = aim::tuning(strength, aim::Weapon::Rifle);
        aim::Tracker tr;
        float yaw = 0.0f, pitch = 0.0f, x = 0.0f;
        for (int f = 0; f < 120; ++f) {
            x += 1.4f * dt;
            aim::Target T = person(7, kEye + glm::vec3(x, 0.0f, -20.0f));
            const aim::Pick p = aim::pick(kEye, yaw, pitch, &T, 1, tt, tt.pull_margin, 1.0f, kSeen);
            const glm::vec2 d = tr.pull(p, p ? &T : nullptr, kEye, tt, 1.0f, active, dt);
            yaw += d.x; pitch += d.y;
        }
        return yaw;
    };
    const float target_yaw = std::atan2(1.4f * 2.0f, 20.0f);      // where he is after 2 s
    const float followed = run(true, aim::kNormal);
    CHECK(followed > 0.15f * target_yaw);        // the view went with him ...
    CHECK(followed < 0.80f * target_yaw);          // ... but he still walks out of the reticle: the player must aim
    CHECK(run(true, aim::kStrong) > followed);
    CHECK(run(true, aim::kLight) < followed);
    CHECK(run(false, aim::kNormal) == 0.0f);       // hands off the pad: the view does not move by itself
    CHECK(run(true, aim::kOff) == 0.0f);
    // a target standing still pulls nothing (no centring), whatever the reticle's offset
    {
        aim::Tracker tr; float yaw = 1.0f * kDeg;
        aim::Target T = person(7, ahead(20.0f, 0.0f));
        for (int f = 0; f < 30; ++f) {
            const aim::Pick p = aim::pick(kEye, yaw, 0.0f, &T, 1, t, t.pull_margin, 1.0f, kSeen);
            yaw += tr.pull(p, &T, kEye, t, 1.0f, true, dt).x;
        }
        CHECK_THAT(yaw, WithinAbs(1.0 * kDeg, 1e-6));
    }
    // another target under the reticle: no jump from the old one's place to the new one's
    {
        aim::Tracker tr;
        aim::Target A = person(1, ahead(20.0f, -1.0f)), B = person(2, ahead(20.0f, 1.0f));
        aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, &A, 1, t, t.pull_margin, 1.0f, kSeen);
        tr.pull(p, &A, kEye, t, 1.0f, true, dt);
        p = aim::pick(kEye, 0.0f, 0.0f, &B, 1, t, t.pull_margin, 1.0f, kSeen);
        CHECK(glm::length(tr.pull(p, &B, kEye, t, 1.0f, true, dt)) == 0.0f);
    }
    // a target that jumps (a respawn) cannot whip the view round: the rate is capped
    {
        aim::Tracker tr;
        aim::Target A = person(1, ahead(20.0f, -0.5f));
        aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, &A, 1, t, t.pull_margin, 1.0f, kSeen);
        tr.pull(p, &A, kEye, t, 1.0f, true, dt);
        A.pos = ahead(20.0f, 0.5f);
        p = aim::pick(kEye, 0.0f, 0.0f, &A, 1, t, t.pull_margin, 1.0f, kSeen);
        CHECK(glm::length(tr.pull(p, &A, kEye, t, 1.0f, true, dt)) <= t.pull_rate * dt + 1e-6f);
    }
}

TEST_CASE("aim assist: raising the sights turns most of the way to the nearest target in the cone", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kNormal, aim::Weapon::Rifle);
    aim::Target T = person(3, ahead(25.0f, 5.0f, 1.0f));
    const aim::Pick p = aim::pick(kEye, 0.0f, 0.0f, &T, 1, t, t.snap_cone, 1.0f, kSeen);
    REQUIRE(p);
    aim::Snap s; s.start(p, t);
    REQUIRE(s.busy());
    float yaw = 0.0f, pitch = 0.0f, time = 0.0f, biggest = 0.0f;
    while (s.busy() && time < 1.0f) {
        const glm::vec2 d = s.step(1.0f / 120.0f);
        biggest = std::max(biggest, std::abs(d.x));
        yaw += d.x; pitch += d.y; time += 1.0f / 120.0f;
    }
    CHECK(time <= t.snap_time + 0.02f);
    CHECK(biggest < 1.0f * kDeg);                    // a turn, not a cut
    CHECK(yaw > 3.0f * kDeg); CHECK(yaw < 5.0f * kDeg);      // most of the 5 degrees, not past him
    CHECK(pitch > 0.5f * kDeg); CHECK(pitch < 1.0f * kDeg);
    // a target outside the cone: nothing
    aim::Target far_off = person(4, ahead(25.0f, 14.0f));
    CHECK_FALSE(aim::pick(kEye, 0.0f, 0.0f, &far_off, 1, t, t.snap_cone, 1.0f, kSeen));
    // one frame however long ends it without overshooting
    aim::Snap one; one.start(p, t);
    const glm::vec2 all = one.step(1.0f);
    CHECK_FALSE(one.busy());
    CHECK_THAT(all.x, WithinAbs(yaw, 1e-4));
}

TEST_CASE("aim assist: a near miss is bent onto the target, a wide one and a hit are left alone", "[aimassist]") {
    const aim::Tuning t = aim::tuning(aim::kNormal, aim::Weapon::Rifle);
    aim::Target T = person(1, ahead(40.0f, 0.0f));
    const float ang_r = std::atan2(T.radius, 40.0f);
    auto off_by = [&](glm::vec3 dir) { return std::acos(std::min(1.0f, glm::dot(dir, glm::normalize(T.pos - kEye)))); };
    // on him already: untouched
    const glm::vec3 on = aim::forward(0.1f * kDeg, 0.0f);
    CHECK(glm::length(aim::bend(on, kEye, T, t, 1.0f, 0.0f) - on) == 0.0f);
    // just past his shoulder: turned into him, by less than the margin + his size
    const glm::vec3 near_miss = aim::forward(ang_r + 0.6f * kDeg, 0.0f);
    const glm::vec3 b = aim::bend(near_miss, kEye, T, t, 1.0f, 0.0f);
    CHECK(off_by(b) < ang_r);
    CHECK(off_by(b) > 0.2f * ang_r);                 // not a bullseye every time
    CHECK_THAT(glm::length(b), WithinAbs(1.0, 1e-5));
    // wide: the player's miss
    const glm::vec3 wide = aim::forward(ang_r + 3.0f * kDeg, 0.0f);
    CHECK(glm::length(aim::bend(wide, kEye, T, t, 1.0f, 0.0f) - wide) == 0.0f);
    // off: nothing
    CHECK(glm::length(aim::bend(near_miss, kEye, T, aim::tuning(aim::kOff, aim::Weapon::Rifle), 1.0f, 0.0f) - near_miss) == 0.0f);
    // a slow bolt at a runner: led to where he will be
    T.vel = glm::vec3(6.0f, 0.0f, 0.0f);
    const glm::vec3 led = aim::bend(aim::forward(0.0f, 0.0f), kEye, T, t, 1.0f, 80.0f);
    CHECK(led.x > 0.02f);
    const float t_hit = 40.0f / 80.0f;
    const glm::vec3 there = T.pos + T.vel * t_hit;
    const glm::vec3 at = kEye + led * glm::length(there - kEye);
    CHECK(glm::length(at - there) < T.radius);
}
