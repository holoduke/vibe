// Human joint ranges (src/anim/joint_limits.h, 2026-12-08): a knee bent backward or sideways, a head turned past the
// shoulder, a wrist twisted round are eased into the table - measured as the clip audit measures them - with the ankle /
// wrist kept where it was, continuously (no pops), and a pose inside the ranges left alone. Plus the head's limited spring.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "anim/clip_audit.h"
#include "anim/joint_limits.h"
#include "fixtures.h"

using namespace vibe::anim;
using namespace vibe::anim::offline;
using Catch::Matchers::WithinAbs;

namespace {

audit::ClipAudit audit_of(const SkeletonDef& s, const RawClip& c) {
    audit::PoseTrack t;
    t.rate = c.info.sample_rate;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    std::vector<glm::mat4> m(static_cast<size_t>(s.size()));
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(s, c, f, rot, pos);
        for (int j = 0; j < s.size(); ++j) { m[size_t(j)] = glm::mat4_cast(rot[size_t(j)]); m[size_t(j)][3] = glm::vec4(pos[size_t(j)], 1.0f); }
        t.push(m);
    }
    return audit::audit_track(t, make_rig(s), s.parents, s.rest_pos);
}
glm::vec3 joint_pos(const SkeletonDef& s, const RawClip& c, int f, int j) {
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    clip_fk(s, c, f, rot, pos);
    return pos[size_t(j)];
}
glm::quat joint_rot(const SkeletonDef& s, const RawClip& c, int f, int j) {
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    clip_fk(s, c, f, rot, pos);
    return rot[size_t(j)];
}
float qdeg(glm::quat a, glm::quat b) {        // (atan2: acos near 1 is off by hundredths of a degree in floats)
    const glm::quat d = glm::inverse(a) * b;
    return 2.0f * std::atan2(glm::length(glm::vec3(d.x, d.y, d.z)), std::fabs(d.w)) * 57.2958f;
}

}  // namespace

TEST_CASE("limits: the soft limit and the yaw / pitch / roll split", "[anim][limits]") {
    using limits::soft_max;
    CHECK(soft_max(10.0f, 40.0f, 8.0f) == 10.0f);                  // inside: untouched
    CHECK(soft_max(32.0f, 40.0f, 8.0f) == 32.0f);
    float prev = soft_max(0.0f, 40.0f, 8.0f);
    for (float x = 0.0f; x < 400.0f; x += 0.25f) {                   // never past the limit, rising, continuous
        const float y = soft_max(x, 40.0f, 8.0f);
        CHECK(y < 40.0f + 1e-4f);
        CHECK(y >= prev - 1e-5f);
        CHECK(y - prev < 0.2501f);
        prev = y;
    }
    const float ys[] = { -1.2f, 0.0f, 0.7f }, ps[] = { -0.9f, 0.1f, 1.1f }, rs[] = { -0.5f, 0.0f, 0.6f };
    for (float y : ys) for (float p : ps) for (float r : rs) {
        float a, b, c;
        limits::to_ypr(limits::from_ypr(y, p, r), a, b, c);
        CHECK_THAT(a, WithinAbs(y, 1e-4));
        CHECK_THAT(b, WithinAbs(p, 1e-4));
        CHECK_THAT(c, WithinAbs(r, 1e-4));
    }
}

TEST_CASE("limits: a knee bent backward or sideways - eased into range, the ankle and the foot kept", "[anim][limits]") {
    const SkeletonDef s = fx::make_skeleton();
    const int up = s.find("LeftUpLeg"), leg = s.find("LeftLeg"), foot = s.find("LeftFoot");
    RawClip c = fx::make_clip(s, "knees", 3, 30.0f, 0.0f);
    // frame 0: bent 30 degrees backward (about x, the wrong way: the knee bends to +z); frame 1: 35 degrees sideways, bent
    // 40 forward; frame 2: as it was (in range)
    c.at(0, leg).r = glm::angleAxis(glm::radians(30.0f), glm::vec3(1, 0, 0));
    c.at(1, leg).r = glm::angleAxis(glm::radians(-40.0f), glm::vec3(1, 0, 0)) * glm::angleAxis(glm::radians(35.0f), glm::vec3(0, 0, 1));
    c.at(2, leg).r = glm::angleAxis(glm::radians(-25.0f), glm::vec3(1, 0, 0));
    c.at(2, up).r = glm::angleAxis(glm::radians(20.0f), glm::vec3(1, 0, 0));
    const audit::ClipAudit before = audit_of(s, c);
    REQUIRE(before.knee_hyper > 20.0f);
    REQUIRE(before.knee_side > 30.0f);
    glm::vec3 ankle[3];
    glm::quat foot_r[3];
    for (int f = 0; f < 3; ++f) { ankle[f] = joint_pos(s, c, f, foot); foot_r[f] = joint_rot(s, c, f, foot); }
    const RawClip kept = c;
    const limits::Stats st = limit_joints(s, c);
    CHECK(st.changed >= 2);
    const audit::ClipAudit after = audit_of(s, c);
    CHECK(after.knee_hyper <= 5.0f);
    CHECK(after.knee_side <= 12.0f);
    for (int f = 0; f < 3; ++f) {
        INFO("frame " << f);
        CHECK(glm::distance(joint_pos(s, c, f, foot), ankle[f]) < (f == 0 ? 0.02f : 0.002f));     // the ankle where it was (frame 0: 23 deg backward is inside the easing to "turned over", 10 .. 40 deg - under 2 cm)
        CHECK(qdeg(joint_rot(s, c, f, foot), foot_r[f]) < 0.05f);             // the foot as it was in the world
    }
    for (int j : { up, leg, foot }) CHECK(qdeg(c.at(2, j).r, kept.at(2, j).r) < 1e-3f);      // (a leg in range: left alone)
}

TEST_CASE("limits: a head turned past the shoulder - the spine takes the rest, the gaze mostly kept", "[anim][limits]") {
    const SkeletonDef s = fx::make_skeleton();
    const int head = s.find("Head"), neck = s.find("Neck");
    RawClip c = fx::make_clip(s, "head", 2, 30.0f, 0.0f);
    for (int f = 0; f < 2; ++f) {
        c.at(f, neck).r = glm::angleAxis(glm::radians(-60.0f), glm::vec3(0, 1, 0));
        c.at(f, head).r = glm::angleAxis(glm::radians(-50.0f), glm::vec3(0, 1, 0));
    }       // 110 to the right
    REQUIRE(audit_of(s, c).head_yaw > 105.0f);
    const glm::vec3 look0 = joint_rot(s, c, 0, head) * glm::vec3(0, 0, -1);
    limit_joints(s, c);
    const audit::ClipAudit a = audit_of(s, c);
    CHECK(a.head_yaw <= 78.0f);
    CHECK(a.spine_twist <= 42.0f);
    CHECK(a.spine_twist > 25.0f);                                                      // (the chest came round)
    const glm::vec3 look1 = joint_rot(s, c, 0, head) * glm::vec3(0, 0, -1);
    CHECK(glm::degrees(std::acos(std::clamp(glm::dot(look0, look1), -1.0f, 1.0f))) < 3.0f);   // still looking where it did
}

TEST_CASE("limits: a wrist twisted round - the forearm takes its share, the rest eased", "[anim][limits]") {
    const SkeletonDef s = fx::make_skeleton();
    const int hand = s.find("RightHand"), fore = s.find("RightForeArm");
    RawClip c = fx::make_clip(s, "wrist", 2, 30.0f, 0.0f);
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    clip_fk(s, c, 0, rot, pos);
    const glm::vec3 axis = glm::normalize(pos[size_t(hand)] - pos[size_t(fore)]);
    for (int f = 0; f < 2; ++f) c.at(f, hand).r = glm::angleAxis(glm::radians(140.0f), axis);
    REQUIRE(audit_of(s, c).wrist_twist > 135.0f);
    const glm::vec3 wrist0 = joint_pos(s, c, 0, hand);
    limit_joints(s, c);
    const audit::ClipAudit a = audit_of(s, c);
    CHECK(a.wrist_twist <= 68.0f);
    CHECK(glm::distance(joint_pos(s, c, 0, hand), wrist0) < 1e-4f);
    float sw = 0.0f, tw = 0.0f;
    audit::swing_twist(c.at(0, fore).r, axis, sw, tw);
    CHECK_THAT(std::fabs(tw), WithinAbs(60.0, 0.5));                                   // (the forearm's share)
}

TEST_CASE("limits: continuous - a knee swept through hyper-extension moves smoothly, no pop", "[anim][limits]") {
    const SkeletonDef s = fx::make_skeleton();
    const int leg = s.find("LeftLeg"), foot = s.find("LeftFoot");
    const int F = 161;
    RawClip c = fx::make_clip(s, "sweep", F, 30.0f, 0.0f);
    for (int f = 0; f < F; ++f)        // from 40 forward to 40 backward
        c.at(f, leg).r = glm::angleAxis(glm::radians(-40.0f + 0.5f * float(f)), glm::vec3(1, 0, 0)) * glm::angleAxis(glm::radians(3.0f), glm::vec3(0, 0, 1));
    std::vector<glm::vec3> ankle;
    for (int f = 0; f < F; ++f) ankle.push_back(joint_pos(s, c, f, foot));
    limit_joints(s, c);
    float worst = 0.0f, moved = 0.0f;
    for (int f = 1; f < F; ++f) worst = std::max(worst, qdeg(joint_rot(s, c, f - 1, leg), joint_rot(s, c, f, leg)));
    for (int f = 0; f < F; ++f) moved = std::max(moved, glm::distance(joint_pos(s, c, f, foot), ankle[size_t(f)]));
    CHECK(moved < 0.03f);               // (exact once turned over; within the easing a little)
    CHECK(worst < 4.0f);                // (the input steps 0.5; easing and the turn-over spread it, never a jump)
    CHECK(audit_of(s, c).knee_hyper <= 5.0f);
}

TEST_CASE("limits: a head's limited spring - no faster than its top speed, no jerk at the start", "[anim][limits]") {
    float x = 0.0f, v = 0.0f, prev_v = 0.0f;
    const float dt = 1.0f / 60.0f, vmax = 3.5f, amax = 30.0f;
    for (int i = 0; i < 240; ++i) {
        spring_to_limited(x, v, 1.4f, 0.13f, vmax, amax, dt);
        CHECK(std::fabs(v) <= vmax + 1e-4f);
        if (std::fabs(v) > std::fabs(prev_v)) CHECK(std::fabs(v) - std::fabs(prev_v) <= amax * dt + 1e-4f);
        prev_v = v;
    }
    CHECK_THAT(x, WithinAbs(1.4, 0.01));     // (it still gets there)
}

TEST_CASE("limits: an isolated one-frame jump is eased over a few frames; a hit that keeps moving is left crisp", "[anim][limits]") {
    const SkeletonDef s = fx::make_skeleton();
    const int neck = s.find("Neck"), sp = s.find("Spine");
    RawClip c = fx::make_clip(s, "pop", 60, 30.0f, 0.0f);
    for (int f = 0; f < 60; ++f) {
        c.at(f, neck).r = glm::angleAxis(glm::radians(0.3f * float(f) + (f > 20 ? 20.0f : 0.0f)), glm::vec3(0, 1, 0));   // a 20 degree jump
        c.at(f, sp).r = glm::angleAxis(glm::radians(f > 40 ? 8.0f * float(std::min(f - 40, 8)) : 0.0f), glm::vec3(1, 0, 0));  // a hit: 8 a frame for 8 frames
    }
    const RawClip before = c;
    CHECK(spread_pops(s, c) >= 1);
    float worst = 0.0f;
    for (int f = 1; f < 60; ++f) worst = std::max(worst, qdeg(c.at(f - 1, neck).r, c.at(f, neck).r));
    CHECK(worst < 8.0f);                                                             // (20 at once before)
    CHECK(qdeg(c.at(5, neck).r, before.at(5, neck).r) < 1e-3f);                      // (away from it: as it was)
    CHECK(qdeg(c.at(40, neck).r, before.at(40, neck).r) < 1e-3f);
    for (int f = 0; f < 60; ++f) { INFO("frame " << f); CHECK(qdeg(c.at(f, sp).r, before.at(f, sp).r) < 1e-3f); }     // (the hit untouched)
}
