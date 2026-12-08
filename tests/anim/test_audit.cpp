// The clip audit (src/anim/clip_audit.h) and the cook's clean-ups it led to (2026-12-08): a calibration frame dropped from a
// BVH, a loop seam closed, feet lifted to the floor.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "anim/clip_audit.h"
#include "anim/offline/bvh.h"
#include "fixtures.h"

using namespace vibe::anim;
using namespace vibe::anim::offline;
using Catch::Matchers::WithinAbs;

namespace {

audit::PoseTrack track_of(const SkeletonDef& s, const RawClip& c) {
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
    return t;
}

audit::ClipAudit run(const SkeletonDef& s, const RawClip& c) {
    return audit::audit_track(track_of(s, c), make_rig(s), s.parents, s.rest_pos);
}

}  // namespace

TEST_CASE("audit: hinge angles of an elbow and a knee, from straight", "[anim][audit]") {
    float flex = 0.0f, side = 0.0f;
    const glm::vec3 down(0, -1, 0);
    // straight
    audit::hinge_angles(glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0), down, down, glm::vec3(0, 0, -1), flex, side);
    CHECK_THAT(flex, WithinAbs(0.0, 0.01));
    CHECK_THAT(side, WithinAbs(0.0, 0.01));
    // the forearm turned 90 degrees forward (-z) about x: flexion +90
    const glm::quat fwd90 = glm::angleAxis(glm::radians(90.0f), glm::vec3(1, 0, 0));
    REQUIRE(glm::length(fwd90 * down - glm::vec3(0, 0, -1)) < 1e-4f);
    audit::hinge_angles(glm::quat(1, 0, 0, 0), fwd90, down, down, glm::vec3(0, 0, -1), flex, side);
    CHECK_THAT(flex, WithinAbs(90.0, 0.05));
    // bent 20 degrees the wrong way: -20 (hyper-extension)
    audit::hinge_angles(glm::quat(1, 0, 0, 0), glm::angleAxis(glm::radians(-20.0f), glm::vec3(1, 0, 0)), down, down, glm::vec3(0, 0, -1), flex, side);
    CHECK_THAT(flex, WithinAbs(-20.0, 0.05));
    // sideways 30 degrees
    audit::hinge_angles(glm::quat(1, 0, 0, 0), glm::angleAxis(glm::radians(30.0f), glm::vec3(0, 0, 1)), down, down, glm::vec3(0, 0, -1), flex, side);
    CHECK_THAT(std::fabs(side), WithinAbs(30.0, 0.05));
    CHECK_THAT(flex, WithinAbs(0.0, 0.05));
    // the parent's own turn does not count: both bones turned together
    const glm::quat r = glm::angleAxis(1.0f, glm::normalize(glm::vec3(1, 2, 3)));
    audit::hinge_angles(r, r * fwd90, down, down, glm::vec3(0, 0, -1), flex, side);
    CHECK_THAT(flex, WithinAbs(90.0, 0.05));
}

TEST_CASE("audit: swing and twist", "[anim][audit]") {
    float sw = 0.0f, tw = 0.0f;
    audit::swing_twist(glm::angleAxis(glm::radians(50.0f), glm::vec3(0, 1, 0)), glm::vec3(0, 1, 0), sw, tw);
    CHECK_THAT(tw, WithinAbs(50.0, 0.05));
    CHECK_THAT(sw, WithinAbs(0.0, 0.15));
    audit::swing_twist(glm::angleAxis(glm::radians(40.0f), glm::vec3(1, 0, 0)), glm::vec3(0, 1, 0), sw, tw);
    CHECK_THAT(sw, WithinAbs(40.0, 0.05));
    CHECK_THAT(tw, WithinAbs(0.0, 0.15));
}

TEST_CASE("audit: a still clip is clean; a sliding foot, a pop, a seam and a sunk body are found", "[anim][audit]") {
    const SkeletonDef s = fx::make_skeleton();
    const RawClip still = fx::make_clip(s, "still", 60, 30.0f, 0.0f);
    const audit::ClipAudit a = run(s, still);
    CHECK(a.planted_share > 0.9f);
    CHECK(a.skate_cms < 0.5f);
    CHECK(a.pops == 0);
    CHECK(a.seam_deg < 0.5f);
    CHECK(a.sink_cm < 0.5f);
    CHECK(a.knee_hyper < 8.0f);
    CHECK(std::fabs(a.turn_deg) < 0.5f);

    // the whole body carried along x at 0.2 m/s with the feet down: they slide at 20 cm/s
    RawClip slide = still;
    for (int f = 0; f < slide.frames; ++f) slide.at(f, 0).t.x += 0.2f * float(f) / 30.0f;
    CHECK_THAT(run(s, slide).skate_cms, WithinAbs(20.0, 1.0));

    // one frame of the head turned 40 degrees: one pop on it
    RawClip pop = still;
    const int head = s.find("Head");
    pop.at(30, head).r = glm::angleAxis(glm::radians(40.0f), glm::vec3(0, 1, 0));
    const audit::ClipAudit p = run(s, pop);
    CHECK(p.pops >= 1);
    CHECK(p.pop_deg > 35.0f);

    // the last frame's spine turned 25 degrees from the first: the seam
    RawClip seam = still;
    seam.at(seam.frames - 1, s.find("Spine")).r = glm::angleAxis(glm::radians(25.0f), glm::vec3(0, 1, 0));
    CHECK_THAT(run(s, seam).seam_deg, WithinAbs(25.0, 0.5));

    // the hips 5 cm down: the feet 5 cm under the floor
    RawClip sunk = still;
    for (int f = 0; f < sunk.frames; ++f) sunk.at(f, s.find("Hips")).t.y -= 0.05f;
    CHECK_THAT(run(s, sunk).sink_cm, WithinAbs(5.0, 0.2));

    // turning a full circle on the spot is a turn of 360
    RawClip spin = still;
    for (int f = 0; f < spin.frames; ++f) spin.at(f, 0).r = quat_yaw(6.2831853f * float(f) / float(spin.frames - 1));
    CHECK_THAT(std::fabs(run(s, spin).turn_deg), WithinAbs(360.0, 1.0));

    // the score: the clean clip ranks below every broken one
    audit::ClipAudit lp = run(s, seam);
    lp.loop_played = true;
    audit::score(lp);
    CHECK(a.score < run(s, slide).score);
    CHECK(a.score < p.score);
    CHECK(a.score < lp.score);
}

TEST_CASE("audit: the cook's clean-ups - seam closed, feet lifted to the floor", "[anim][audit]") {
    const SkeletonDef s = fx::make_skeleton();
    RawClip c = fx::make_clip(s, "seam", 90, 30.0f, 0.0f);
    const int sp = s.find("Spine"), hips = s.find("Hips");
    for (int f = 0; f < c.frames; ++f) c.at(f, sp).r = glm::angleAxis(glm::radians(30.0f * float(f) / float(c.frames - 1)), glm::vec3(0, 1, 0));
    for (int f = 0; f < c.frames; ++f) c.at(f, 0).t.x += 0.3f * float(f) / float(c.frames - 1);       // (a drift of 30 cm)
    const Transform first = c.at(0, sp);
    const float before = close_loop_seam(c, 1.0f);
    CHECK_THAT(before, WithinAbs(30.0, 0.1));
    const glm::quat d = glm::inverse(c.at(c.frames - 1, sp).r) * c.at(0, sp).r;
    CHECK(std::fabs(d.w) > 0.99999f);                                  // the last frame IS the first
    CHECK(glm::length(c.at(c.frames - 1, 0).t - c.at(0, 0).t) < 1e-4f); // the drift is gone
    CHECK(glm::length(glm::vec3(c.at(0, sp).r.x, c.at(0, sp).r.y, c.at(0, sp).r.z) - glm::vec3(first.r.x, first.r.y, first.r.z)) < 1e-6f);
    // no step bigger than the clip's own steps plus the spread seam
    for (int f = 1; f < c.frames; ++f) {
        const glm::quat q = glm::inverse(c.at(f - 1, sp).r) * c.at(f, sp).r;
        CHECK(2.0f * std::acos(std::min(1.0f, std::fabs(q.w))) < glm::radians(3.5f));
    }

    RawClip sunk = fx::make_clip(s, "sunk", 30, 30.0f, 0.0f);
    for (int f = 0; f < sunk.frames; ++f) sunk.at(f, hips).t.y -= 0.04f;
    CHECK_THAT(lift_to_floor(s, sunk), WithinAbs(0.04, 0.002));
    CHECK(lift_to_floor(s, sunk) == 0.0f);                              // (now on the floor: nothing to do)
}

TEST_CASE("audit: a BVH's calibration frames (a T-pose in whole degrees, empty frames) are dropped", "[anim][audit][import]") {
    std::string text = fx::make_bvh(40, 120.0, 20.0, 0.0, 1.0 / 30.0);
    Bvh plain;
    REQUIRE(parse_bvh(text, plain));
    CHECK(plain.calibration_dropped == 0);
    // put a calibration frame (and an empty one) before the take: whole degrees, a collar up 30
    const size_t at = text.find("Frames: 40");
    REQUIRE(at != std::string::npos);
    text.replace(at, 10, "Frames: 42");
    const size_t data = text.find('\n', text.find("Frame Time:")) + 1;
    std::string cal = "0 90 0 0 0 0", empty = "0 0 0 0 0 0";
    for (int j = 0; j < 22; ++j) { cal += j == 6 ? " 0 0 30" : " 0 0 0"; empty += " 0 0 0"; }
    text.insert(data, cal + "\n" + empty + "\n");
    Bvh b;
    REQUIRE(parse_bvh(text, b));
    CHECK(b.calibration_dropped == 2);
    CHECK(b.frames == 40);
    CHECK(b.data == plain.data);
}

TEST_CASE("audit: a joint's one- and two-frame flicks are taken out, a fast turn that stays is not", "[anim][audit]") {
    const SkeletonDef s = fx::make_skeleton();
    RawClip c = fx::make_clip(s, "flick", 60, 30.0f, 0.0f);
    const int head = s.find("Head"), sp = s.find("Spine");
    c.at(20, head).r = glm::angleAxis(glm::radians(60.0f), glm::vec3(0, 1, 0));       // one frame off
    c.at(40, head).r = glm::angleAxis(glm::radians(50.0f), glm::vec3(1, 0, 0));       // two frames off
    c.at(41, head).r = glm::angleAxis(glm::radians(45.0f), glm::vec3(1, 0, 0));
    for (int f = 30; f < 60; ++f) c.at(f, sp).r = glm::angleAxis(glm::radians(40.0f), glm::vec3(0, 1, 0));   // a turn that stays
    CHECK(run(s, c).pops >= 3);
    CHECK(remove_spikes(c) >= 2);
    CHECK(run(s, c).pops == 1);                                                      // (only the turn that stays: a step, not a flick)
    CHECK(std::fabs(c.at(20, head).r.w) > 0.9999f);
    CHECK(std::fabs(c.at(45, sp).r.w - std::cos(glm::radians(20.0f))) < 1e-4f);      // (the turn is kept)
}
