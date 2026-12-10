// A spoken line's face (engine/face_curve.h): the .face file reads into columns of the 72 weights, plays back
// interpolated between its frames and held at its ends, refuses what is not one; the barkeeper's baked curves
// read and open her mouth while she speaks.
#include "engine/face_curve.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

using namespace vibe::facemorph;
using Catch::Approx;

TEST_CASE("face curve: columns by name, frames interpolated, ends held", "[voice]") {
    const char* text =
        "# a test\n"
        "face 1\n"
        "fps 10\n"
        "keys jawOpen tongueUp someNewShape mouthSmileLeft\n"
        "0 0.5 1 0\n"
        "1 0.5 1 0.4   # a comment\n"
        "\n"
        "0.5 0 1 2\n";      // (2: held to 1)
    FaceCurve c; std::string err;
    REQUIRE(parse_face_curve(text, c, err));
    CHECK(c.fps == 10.0f);
    REQUIRE(c.frames() == 3);
    CHECK(c.seconds() == Approx(0.2f));
    REQUIRE(c.cols.size() == 4);
    CHECK(c.cols[0] == JawOpen);
    CHECK(c.cols[1] == kFaceUnitKeys + 8);      // tongueUp: the ninth tongue weight
    CHECK(c.cols[2] == -1);                     // an unknown name is read and ignored
    CHECK(c.cols[3] == MouthSmileLeft);
    CHECK(c.at(0.05f, JawOpen) == Approx(0.5f));       // half way between frames 0 and 1
    CHECK(c.at(0.15f, JawOpen) == Approx(0.75f));
    CHECK(c.at(-1.0f, JawOpen) == Approx(0.0f));       // before: the first frame
    CHECK(c.at(9.0f, JawOpen) == Approx(0.5f));        // after: the last
    CHECK(c.at(9.0f, MouthSmileLeft) == Approx(1.0f));  // clamped to 0..1 when read
    float w[kWeights] = {};
    w[JawOpen] = 0.1f;
    c.add(0.1f, w, 0.5f);                              // added, times the gain
    CHECK(w[JawOpen] == Approx(0.6f));
    CHECK(w[MouthSmileLeft] == Approx(0.2f));
    CHECK(w[kFaceUnitKeys + 8] == Approx(0.25f));
}

TEST_CASE("face curve: what is not one is refused with the line", "[voice]") {
    FaceCurve c; std::string err;
    CHECK_FALSE(parse_face_curve("", c, err));
    CHECK_FALSE(parse_face_curve("face 2\nkeys jawOpen\n0\n", c, err));
    CHECK_FALSE(parse_face_curve("face 1\n0.5\n", c, err));                 // a frame before the keys
    CHECK(err.find("line 2") != std::string::npos);
    CHECK_FALSE(parse_face_curve("face 1\nkeys jawOpen mouthClose\n0.5\n", c, err));     // too few weights
    CHECK_FALSE(parse_face_curve("face 1\nkeys jawOpen\n", c, err));        // no frames
    CHECK_FALSE(parse_face_curve("face 1\nfps -3\nkeys jawOpen\n0\n", c, err));
}

TEST_CASE("face curve: the barkeeper's lines read, are as long as their recordings and open her mouth", "[voice]") {
    int n = 0;
    for (const auto& e : std::filesystem::directory_iterator(VIBE_SOURCE_DIR "/assets/voice/nadia")) {
        if (e.path().extension() != ".face") continue;
        INFO(e.path().string());
        std::ifstream f(e.path(), std::ios::binary);
        std::stringstream ss; ss << f.rdbuf();
        FaceCurve c; std::string err;
        REQUIRE(parse_face_curve(ss.str(), c, err));
        CHECK(c.fps == 60.0f);
        CHECK(c.seconds() > 1.0f);
        CHECK(c.seconds() < 12.0f);
        CHECK(std::filesystem::exists(std::filesystem::path(e.path()).replace_extension(".ogg")));
        float most = 0.0f;
        for (float t = 0.0f; t < c.seconds(); t += 1.0f / 60.0f) most = std::max(most, c.at(t, JawOpen) + c.at(t, MouthLowerDownLeft));
        CHECK(most > 0.3f);       // (she speaks: the mouth opens)
        ++n;
    }
    CHECK(n == 15);
}

TEST_CASE("face curve: the player's lines read for both bodies, open the mouth, and are at rest at their ends", "[voice]") {
    for (const char* who : { "hero", "heroine" }) {
        int n = 0;
        for (const auto& e : std::filesystem::directory_iterator(std::string(VIBE_SOURCE_DIR "/assets/voice/") + who)) {
            if (e.path().extension() != ".face") continue;
            INFO(e.path().string());
            std::ifstream f(e.path(), std::ios::binary);
            std::stringstream ss; ss << f.rdbuf();
            FaceCurve c; std::string err;
            REQUIRE(parse_face_curve(ss.str(), c, err));
            CHECK(c.fps == 60.0f);
            CHECK(c.seconds() > 0.35f);
            CHECK(c.seconds() < 5.0f);
            CHECK(std::filesystem::exists(std::filesystem::path(e.path()).replace_extension(".ogg")));
            float most = 0.0f;
            for (float t = 0.0f; t < c.seconds(); t += 1.0f / 60.0f) most = std::max(most, c.at(t, JawOpen) + c.at(t, MouthLowerDownLeft));
            CHECK(most > 0.15f);      // (he speaks: the mouth opens - a low, dry voice opens it less than hers)
            CHECK(c.at(c.seconds(), JawOpen) < 0.05f);      // (said: the mouth is shut again - bake_face.py "SHUT IN THE PAUSES")
            ++n;
        }
        INFO(who);
        CHECK(n == 14);
    }
}

TEST_CASE("face curve: a talking mouth opens less, is shut under a small opening, and width and rounding stay", "[voice]") {
    // (2026-12-10: "more with closed lips, it's overly open now" - about a third under the lift of 2026-12-08)
    for (auto [in, was] : { std::pair{ 0.1f, 0.19f }, std::pair{ 0.3f, 0.46f }, std::pair{ 0.6f, 0.80f } }) {
        float w[kWeights] = {};
        w[JawOpen] = in;
        talk_gain_mh(w);
        INFO(in);
        CHECK(w[JawOpen] < 0.72f * was);
        CHECK(w[JawOpen] > 0.55f * was);
    }
    float hair[kWeights] = {};
    hair[JawOpen] = 0.012f; hair[MouthLowerDownLeft] = 0.01f;
    talk_gain_mh(hair);
    CHECK(hair[JawOpen] == 0.0f);                           // (a mouth a hair open is shut)
    CHECK(hair[MouthLowerDownLeft] == 0.0f);
    float prev = 0.0f;
    for (float j = 0.0f; j <= 1.0f; j += 0.01f) {           // (and the jaw never steps or turns back on the way up)
        float w[kWeights] = {};
        w[JawOpen] = j;
        talk_gain_mh(w);
        CHECK(w[JawOpen] >= prev - 1e-6f);
        CHECK(w[JawOpen] - prev < 0.05f);
        CHECK(w[JawOpen] <= 1.0f);
        prev = w[JawOpen];
    }
    float o[kWeights] = {};
    o[JawOpen] = 0.3f; o[MouthFunnel] = 0.5f; o[MouthPucker] = 0.4f; o[MouthStretchLeft] = 0.3f; o[MouthSmileRight] = 0.2f;
    talk_gain_mh(o);
    CHECK(o[MouthFunnel] >= 0.5f);                          // (o / u stay round, e / i stay wide)
    CHECK(o[MouthPucker] >= 0.4f);
    CHECK(o[MouthStretchLeft] == Approx(0.3f));
    CHECK(o[MouthSmileRight] == Approx(0.2f));
    float none[kWeights] = {};
    talk_gain_mh(none);
    for (float x : none) CHECK(x == 0.0f);                  // (a still mouth stays still)
}

TEST_CASE("face curve: p / b / m seal the lips, f / v bring the lower lip to the teeth", "[voice]") {
    // an m as the network gives it: the lips closed over a jaw that is still a little open, the lower lip half down
    float m[kWeights] = {};
    m[JawOpen] = 0.10f; m[MouthClose] = 0.32f; m[MouthLowerDownLeft] = 0.28f; m[MouthLowerDownRight] = 0.28f; m[MouthFunnel] = 0.2f;
    CHECK(talk_seal(m) > 0.95f);
    talk_gain_mh(m);
    CHECK(m[JawOpen] < 0.04f);                              // (the jaw near shut)
    CHECK(m[MouthClose] == Approx(m[JawOpen]).margin(1e-4));       // (and the lips together over what is left)
    CHECK(m[MouthLowerDownLeft] < 0.01f);
    CHECK(m[MouthPressLeft] > 0.5f);
    CHECK(m[MouthFunnel] < 0.06f);
    // an open vowel is not sealed; a rounded w is not either
    float a[kWeights] = {};
    a[JawOpen] = 0.4f; a[MouthClose] = 0.05f;
    CHECK(talk_seal(a) == 0.0f);
    float wv[kWeights] = {};
    wv[JawOpen] = 0.13f; wv[MouthClose] = 0.4f; wv[MouthPucker] = 0.6f;
    CHECK(talk_seal(wv) < 0.5f);
    // f / v: the lower lip rolled in further, not pulled down, the jaw higher than the same mouth without the roll
    float f[kWeights] = {}, plain[kWeights] = {};
    f[JawOpen] = plain[JawOpen] = 0.25f; f[MouthLowerDownLeft] = plain[MouthLowerDownLeft] = 0.3f;
    f[MouthRollLower] = 0.4f;
    talk_gain_mh(f); talk_gain_mh(plain);
    CHECK(f[MouthRollLower] > 0.55f);
    CHECK(f[MouthLowerDownLeft] < 0.4f * plain[MouthLowerDownLeft]);
    CHECK(f[JawOpen] < plain[JawOpen]);
    CHECK(f[MouthUpperUpLeft] > 0.1f);
}
