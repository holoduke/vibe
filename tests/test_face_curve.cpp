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
    CHECK(n == 16);
}

TEST_CASE("face curve: a MetaHuman's mouth is lifted, the soft part most, and p / b / m stay sealed", "[voice]") {
    float w[kWeights] = {};
    w[JawOpen] = 0.1f; w[MouthClose] = 0.08f; w[MouthLowerDownLeft] = 0.4f;
    talk_gain_mh(w);
    CHECK(w[JawOpen] > 0.17f);                              // (a soft opening lifted by more than half)
    CHECK(w[MouthClose] / w[JawOpen] == Approx(0.8f));      // (the seal keeps its share of the jaw)
    CHECK(w[MouthLowerDownLeft] == Approx(0.5f));
    float big[kWeights] = {};
    big[JawOpen] = 0.9f;
    talk_gain_mh(big);
    CHECK(big[JawOpen] <= 1.0f);
    CHECK(big[JawOpen] > 0.9f);
    float none[kWeights] = {};
    talk_gain_mh(none);
    for (float x : none) CHECK(x == 0.0f);                  // (a still mouth stays still)
}
