// Face shapes (engine/face_morph_data.h): the section a full-detail head's .qchar ends in reads back entry for entry,
// an old file without it is no error, a bad one is caught; the expression's channels and the visemes give the
// face units they should; a real head file of the game has its shapes.
#include "engine/face_morph_data.h"
#include "engine/seg_pack.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cstring>
#include <string>
#include <vector>

using namespace vibe::facemorph;
using Catch::Approx;

namespace {
template <class T> void put(std::vector<uint8_t>& b, T v) { const uint8_t* p = reinterpret_cast<const uint8_t*>(&v); b.insert(b.end(), p, p + sizeof(T)); }

// A character file: one bone, nv vertices, one triangle - then, when `keys` is not empty, a QFM1 section.
std::vector<uint8_t> qchar(uint32_t nv, const std::vector<std::string>& keys,
                           const std::vector<std::vector<std::pair<int, float>>>& per_vertex) {
    std::vector<uint8_t> b = { 'Q', 'C', 'H', '1' };
    put<uint32_t>(b, 1); put<uint32_t>(b, nv); put<uint32_t>(b, 3);
    char name[32] = "Root"; b.insert(b.end(), name, name + 32); put<int32_t>(b, -1);
    for (int i = 0; i < 6; ++i) put<float>(b, 0.0f);
    for (uint32_t v = 0; v < nv; ++v) { for (int i = 0; i < 8; ++i) put<float>(b, float(v)); for (int i = 0; i < 8; ++i) b.push_back(0); }
    put<uint32_t>(b, 0); put<uint32_t>(b, 1 % nv); put<uint32_t>(b, 2 % nv);
    if (keys.empty()) return b;
    b.insert(b.end(), { 'Q', 'F', 'M', '1' });
    put<uint32_t>(b, uint32_t(keys.size()));
    for (const std::string& k : keys) { char n[32] = {}; std::memcpy(n, k.c_str(), std::min<size_t>(k.size(), 31)); b.insert(b.end(), n, n + 32); }
    uint32_t E = 0;
    for (const auto& pv : per_vertex) E += uint32_t(pv.size());
    put<uint32_t>(b, nv); put<uint32_t>(b, E);
    uint32_t o = 0; put<uint32_t>(b, 0);
    for (uint32_t v = 0; v < nv; ++v) { o += v < per_vertex.size() ? uint32_t(per_vertex[v].size()) : 0u; put<uint32_t>(b, o); }
    for (uint32_t v = 0; v < nv && v < per_vertex.size(); ++v)
        for (const auto& [k, d] : per_vertex[v]) {
            b.push_back(uint8_t(k)); b.push_back(0);
            put<uint16_t>(b, float_to_half(d)); put<uint16_t>(b, float_to_half(-d)); put<uint16_t>(b, float_to_half(2.0f * d));
            put<uint16_t>(b, float_to_half(0.5f)); put<uint16_t>(b, float_to_half(0.0f)); put<uint16_t>(b, float_to_half(-0.25f));
        }
    return b;
}
}  // namespace

TEST_CASE("face shapes: half floats round-trip to their precision", "[people][face]") {
    for (float f : { 0.0f, 0.001f, -0.0123f, 0.0391f, 1.0f, -2.5f, 3.0e-6f })
        CHECK(half_to_float(float_to_half(f)) == Approx(f).margin(std::abs(f) * 1e-3f + 1e-7f));
}

TEST_CASE("face shapes: a head's section reads back entry for entry, keys mapped by name", "[people][face]") {
    // file keys: jawOpen, an unknown one, mouthSmileLeft - vertex 0 two entries, vertex 1 none, vertex 2 one
    const auto b = qchar(3, { "jawOpen", "notAKey", "mouthSmileLeft" }, { { { 0, 0.02f }, { 2, -0.004f } }, {}, { { 1, 0.01f }, { 0, 0.005f } } });
    HeadShapes h;
    std::string why;
    REQUIRE(parse_qchar_face_shapes(b.data(), b.size(), h, &why));
    CHECK(why.empty());
    CHECK(h.vertex_count == 3);
    REQUIRE(h.offsets.size() == 4);
    CHECK(h.offsets[0] == 0); CHECK(h.offsets[1] == 2); CHECK(h.offsets[2] == 2); CHECK(h.offsets[3] == 3);   // (the unknown key's entry dropped)
    REQUIRE(h.entries() == 3);
    auto key = [&](size_t e) { return int(h.packed[e * 4] & 255u); };
    auto dx = [&](size_t e) { return half_to_float(uint16_t(h.packed[e * 4] >> 16)); };
    auto dz = [&](size_t e) { return half_to_float(uint16_t(h.packed[e * 4 + 1] >> 16)); };
    auto nz = [&](size_t e) { return half_to_float(uint16_t(h.packed[e * 4 + 3] & 0xFFFFu)); };
    CHECK(key(0) == JawOpen);
    CHECK(dx(0) == Approx(0.02f).margin(1e-5));
    CHECK(dz(0) == Approx(0.04f).margin(2e-5));
    CHECK(nz(0) == Approx(-0.25f));
    CHECK(key(1) == MouthSmileLeft);
    CHECK(dx(1) == Approx(-0.004f).margin(1e-5));
    CHECK(key(2) == JawOpen);
    CHECK(dx(2) == Approx(0.005f).margin(1e-5));
}

TEST_CASE("face shapes: an old file has none and is no error; a broken section is caught", "[people][face]") {
    const auto old = qchar(3, {}, {});
    HeadShapes h;
    std::string why = "x";
    CHECK_FALSE(parse_qchar_face_shapes(old.data(), old.size(), h, &why));
    CHECK(why.empty());
    auto bad = qchar(3, { "jawOpen" }, { { { 0, 0.01f } } });
    bad.resize(bad.size() - 5);                       // (cut short)
    CHECK_FALSE(parse_qchar_face_shapes(bad.data(), bad.size(), h, &why));
    CHECK_FALSE(why.empty());
}

TEST_CASE("face shapes: the expression's channels become the face units they stand for", "[people][face]") {
    float w[kWeights] = {};
    const float happy[8] = { 0.65f, 0.2f, 0.0f, 0.6f, 0.0f, 0.19f, 0.2f, 0.18f };
    emotion_weights(happy, w);
    CHECK(w[MouthSmileLeft] == Approx(0.65f)); CHECK(w[MouthSmileRight] == Approx(0.65f));
    CHECK(w[MouthFrownLeft] == 0.0f);
    CHECK(w[MouthStretchLeft] == Approx(0.2f));
    CHECK(w[CheekSquintRight] == Approx(0.6f));
    CHECK(w[JawOpen] == Approx(0.19f / kJawOpenRadians));
    CHECK(w[BrowOuterUpLeft] == Approx(0.2f));
    CHECK(w[EyeBlinkLeft] == Approx(0.55f * 0.18f));
    float s[kWeights] = {};
    const float sad[8] = { -0.65f, -0.1f, -0.8f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f };
    emotion_weights(sad, s);
    CHECK(s[MouthFrownRight] == Approx(0.65f));
    CHECK(s[MouthPucker] == Approx(0.08f));
    CHECK(s[BrowInnerUp] == Approx(0.8f));
    CHECK(s[EyeWideLeft] == Approx(0.5f));
    CHECK(s[MouthSmileLeft] == 0.0f);
    // (pairs: the eyes' Left and Right are seven apart, the rest side by side)
    CHECK(right_of(EyeBlinkLeft) == EyeBlinkRight);
    CHECK(right_of(EyeWideLeft) == EyeWideRight);
    CHECK(right_of(MouthSmileLeft) == MouthSmileRight);
    CHECK(right_of(BrowOuterUpLeft) == BrowOuterUpRight);
    CHECK(right_of(CheekSquintLeft) == CheekSquintRight);
}

TEST_CASE("face shapes: visemes and a spoken line", "[people][face]") {
    float w[kWeights] = {};
    REQUIRE(viseme_weights("aa", 1.0f, w));
    CHECK(w[JawOpen] > 0.4f);
    CHECK_FALSE(viseme_weights("nope", 1.0f, w));
    const auto track = parse_viseme_track("sil:0.2 aa:0.2 PP:0.1");
    REQUIRE(track.size() == 3);
    CHECK(track[1].t0 == Approx(0.2f));
    CHECK(track[2].t0 == Approx(0.4f));
    float mid[kWeights] = {};
    track_weights(track, 0.3f, mid);                  // (in the middle of "aa": the jaw open)
    CHECK(mid[JawOpen] == Approx(0.55f).margin(0.02f));
    float lips[kWeights] = {};
    track_weights(track, 0.45f, lips);                // (in "PP": the lips pressed, the jaw nearly shut)
    CHECK(lips[MouthPressLeft] > 0.4f);
    CHECK(lips[JawOpen] < 0.1f);
}

TEST_CASE("face shapes: the game's full-detail heads carry their shapes", "[people][face]") {
    for (int h : { 0, 5, 8 }) {
        std::vector<uint8_t> bytes;
        const std::string p = std::string(VIBE_SOURCE_DIR) + "/assets/character/people_head_" + std::to_string(h) + ".qchar";
        REQUIRE(vibe::segpack::read_file_or_packed(p, bytes));
        HeadShapes hs;
        std::string why;
        REQUIRE(parse_qchar_face_shapes(bytes.data(), bytes.size(), hs, &why));
        CHECK(hs.entries() > 30000);
        CHECK(hs.entries() < 120000);
        // every key of the mouth and the brows moves something
        bool seen[kFaceUnitKeys] = {};
        for (size_t e = 0; e < hs.entries(); ++e) seen[hs.packed[e * 4] & 255u] = true;
        for (int k : { int(JawOpen), int(MouthSmileLeft), int(MouthSmileRight), int(MouthFunnel), int(MouthRollLower), int(BrowInnerUp), int(EyeBlinkLeft) })
            CHECK(seen[k]);
    }
}

TEST_CASE("face shapes: a section alone (a MetaHuman's .qfm) reads as in a head file; tongue weights keep their place", "[people][face]") {
    // (mh_<who>_head_lod<n>.qfm, tools/character/mh_face_shapes.py: the section without the character file before it)
    const auto whole = qchar(3, { "jawOpen", "tongueTipUp", "tongueNarrow" }, { { { 0, 0.02f }, { 1, 0.003f } }, {}, { { 2, -0.001f } } });
    const size_t at = 16 + 60 + 3 * 40 + 3 * 4;
    const std::vector<uint8_t> qfm(whole.begin() + std::ptrdiff_t(at), whole.end());
    HeadShapes h;
    std::string why;
    REQUIRE(parse_face_shapes_section(qfm.data(), qfm.size(), 3, h, &why));
    CHECK(why.empty());
    REQUIRE(h.entries() == 3);
    CHECK(int(h.packed[0] & 255u) == JawOpen);
    CHECK(int(h.packed[4] & 255u) == kFaceUnitKeys + 0);          // tongueTipUp: weight 52
    CHECK(int(h.packed[8] & 255u) == kFaceUnitKeys + 15);         // tongueNarrow: weight 67
    CHECK(int(h.packed[8] & 255u) < kWeights);
    // for a mesh of another vertex count: refused with a reason
    CHECK_FALSE(parse_face_shapes_section(qfm.data(), qfm.size(), 4, h, &why));
    CHECK_FALSE(why.empty());
}

TEST_CASE("face shapes: pair correctives - their names find weights 68 .. 71, driven by the product of the two units", "[people][face]") {
    // (MetaHumans stage 5: tools/character/mh_face_shapes.py PAIRS; an unknown pair name is still dropped)
    const auto whole = qchar(2, { "pair_jawOpen_mouthPucker", "pair_smileR_stretchR", "pair_jawOpen_mouthSmile" }, { { { 0, 0.004f }, { 2, 0.01f } }, { { 1, -0.002f } } });
    const size_t at = 16 + 60 + 2 * 40 + 3 * 4;
    const std::vector<uint8_t> qfm(whole.begin() + std::ptrdiff_t(at), whole.end());
    HeadShapes h;
    std::string why;
    REQUIRE(parse_face_shapes_section(qfm.data(), qfm.size(), 2, h, &why));
    REQUIRE(h.entries() == 2);
    CHECK(int(h.packed[0] & 255u) == kPairBase + 0);
    CHECK(int(h.packed[4] & 255u) == kPairBase + 3);
    CHECK(kPairBase + kPairKeys <= kWeights);
    float w[kWeights] = {};
    w[JawOpen] = 0.5f; w[MouthPucker] = 0.8f; w[MouthSmileLeft] = 1.0f; w[MouthStretchLeft] = 0.25f;
    pair_weights(w);
    CHECK(w[kPairBase + 0] == Approx(0.4f));        // jaw x pucker
    CHECK(w[kPairBase + 1] == Approx(0.0f));        // funnel x pucker (no funnel)
    CHECK(w[kPairBase + 2] == Approx(0.25f));       // smile x stretch, left
    CHECK(w[kPairBase + 3] == Approx(0.0f));
}

TEST_CASE("face shapes: a facial-hair binding reads back, and one made for other meshes is refused", "[people][face]") {
    // (mh_<who>_hair_lod<n>.qfb, tools/character/mh_beard.py: the hair's last vertices follow the head's)
    std::vector<uint8_t> b = { 'Q', 'F', 'B', '1' };
    put<uint32_t>(b, 10); put<uint32_t>(b, 100); put<uint32_t>(b, 7); put<uint32_t>(b, 3);
    put<uint32_t>(b, 5u | (9u << 14) | (15u << 28));
    put<uint32_t>(b, 99u | (0u << 14));
    put<uint32_t>(b, kBindNone);
    FaceBind fb;
    std::string why;
    REQUIRE(parse_face_bind(b.data(), b.size(), 10, 100, fb, &why));
    CHECK(fb.first == 7);
    REQUIRE(fb.bind.size() == 3);
    CHECK(bind_own(fb.bind[0]) == 5);
    CHECK(bind_root(fb.bind[0]) == 9);
    CHECK(bind_t(fb.bind[0]) == Approx(1.0f));
    CHECK(bind_t(fb.bind[1]) == Approx(0.0f));
    CHECK(fb.bind[2] == kBindNone);
    CHECK_FALSE(parse_face_bind(b.data(), b.size(), 11, 100, fb, &why));      // the hair cooked since
    CHECK_FALSE(why.empty());
    CHECK_FALSE(parse_face_bind(b.data(), b.size(), 10, 99, fb, &why));       // the head cooked since (and 99 is past it)
    CHECK_FALSE(parse_face_bind(b.data(), b.size() - 4, 10, 100, fb, &why));  // truncated
}
