// Loops from generated takes (anim/offline/beat_loop.h): the beat found, a whole number of beats kept, resampled
// to 120 beats a minute, the seam closed, frame 0 on the beat with the hips low, the body facing forward.
#include <stdexcept>

#include "fixtures.h"
#include "anim/offline/beat_loop.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using namespace fx;
using Catch::Matchers::WithinAbs;

namespace {
// A dance by formula at `bpm`: the hips bob down on every beat, sway over two beats, the arms swing over four;
// the root drifts a little and turns a little; noise of its own so no two beats are quite the same.
RawClip make_dance(const SkeletonDef& s, float bpm, float seconds, float rate = 30.0f) {
    const int frames = int(seconds * rate) + 1;
    RawClip c = make_clip(s, "dance", frames, rate, 0.0f);
    const int hips = s.find("Hips"), la = s.find("LeftArm"), ra = s.find("RightArm"), lu = s.find("LeftUpLeg"), ru = s.find("RightUpLeg");
    for (int f = 0; f < frames; ++f) {
        const float t = float(f) / rate, b = t * bpm / 60.0f;
        const float w = 6.2831853f * b;
        c.at(f, 0).t = glm::vec3(0.02f * t, 0.0f, 0.01f * std::sin(t));
        c.at(f, 0).r = quat_yaw(0.03f * std::sin(0.3f * t));
        c.at(f, hips).t = s.rest_local(hips) + glm::vec3(0.04f * std::sin(w * 0.5f), -0.03f * (0.5f + 0.5f * std::cos(w)) + 0.002f * std::sin(7.3f * t), 0.0f);
        c.at(f, la).r = glm::angleAxis(0.6f * std::sin(w * 0.25f), glm::vec3(1, 0, 0));
        c.at(f, ra).r = glm::angleAxis(-0.6f * std::sin(w * 0.25f), glm::vec3(1, 0, 0));
        c.at(f, lu).r = glm::angleAxis(0.15f * (0.5f + 0.5f * std::cos(w)), glm::vec3(1, 0, 0));
        c.at(f, ru).r = glm::angleAxis(0.15f * (0.5f + 0.5f * std::cos(w)), glm::vec3(1, 0, 0));
    }
    return c;
}
}  // namespace

TEST_CASE("loops: a dance becomes a closed loop of whole beats at 120 a minute, frame 0 on the beat", "[anim][loop]") {
    const SkeletonDef s = make_skeleton();
    for (float bpm : { 96.0f, 112.0f, 128.0f }) {
        const RawClip in = make_dance(s, bpm, 10.0f);
        RawClip out;
        LoopReport rep;
        LoopParams lp;
        lp.clean_feet = false;
        std::string why;
        REQUIRE(make_loop(s, in, lp, out, rep, &why));
        CHECK_THAT(rep.bpm, WithinAbs(bpm, bpm * 0.03));
        CHECK((rep.beats == 8 || rep.beats == 4));
        CHECK(out.info.loop);
        CHECK_THAT(out.info.duration, WithinAbs(float(rep.beats) * 0.5f, 1e-4));
        CHECK(out.frames == rep.beats * 15 + 1);
        // the last frame is the first
        for (int j = 0; j < out.joints; ++j) {
            CHECK(glm::length(out.at(out.frames - 1, j).t - out.at(0, j).t) < 1e-5f);
            CHECK(std::abs(std::abs(glm::dot(out.at(out.frames - 1, j).r, out.at(0, j).r)) - 1.0f) < 1e-5f);
        }
        // the root starts at the origin, on the ground
        CHECK(glm::length(out.at(0, 0).t) < 1e-5f);
        // the hips are low on every beat (frames 0, 15, 30 ...) and high between
        const int hips = s.find("Hips");
        float on = 0.0f, off = 0.0f;
        for (int b = 0; b < rep.beats; ++b) { on += out.at(b * 15, hips).t.y; off += out.at(b * 15 + 7, hips).t.y; }
        CHECK(on < off - 0.02f * float(rep.beats));
        CHECK(rep.bob_cm > 2.0f);
        CHECK(rep.seam_cm < 3.0f);
        CHECK(std::isfinite(rep.lean_deg));
    }
}

TEST_CASE("loops: without a beat, a loop of 3 .. 7 s at the take's own pace", "[anim][loop]") {
    const SkeletonDef s = make_skeleton();
    const RawClip in = make_dance(s, 60.0f, 10.0f);
    RawClip out;
    LoopReport rep;
    LoopParams lp;
    lp.beat = false;
    lp.clean_feet = false;
    REQUIRE(make_loop(s, in, lp, out, rep));
    CHECK(rep.length_s >= 3.0f - 1e-3f);
    CHECK(rep.length_s <= 7.0f + 1e-3f);
    CHECK_THAT(out.info.duration, WithinAbs(rep.length_s, 0.04));
    // (the arms repeat every four beats = 4 s: the loop is a multiple of it)
    CHECK(std::fmod(rep.length_s + 0.2f, 4.0f) < 0.4f);
}
