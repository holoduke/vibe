// Which block format a texture is kept in (engine/tex_format.h): the choice rule, the bars, the
// encoders' round trip, the z a two-channel normal map leaves to the shader, and the cook's version.
#include "engine/tex_format.h"
#include "engine/tex_pack.h"

#include <catch2/catch_approx.hpp>
#include "test_tmp.h"
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace vibe;

namespace {
uint32_t rnd(uint32_t& s) { s = s * 1664525u + 1013904223u; return s >> 8; }

// A bumpy unit-normal map (what a baked normal map holds), opaque.
std::vector<uint8_t> normal_map(int w, int h) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float nx = 0.45f * std::sin(float(x) * 0.37f) * std::cos(float(y) * 0.11f);
            const float ny = 0.45f * std::cos(float(x) * 0.21f + float(y) * 0.29f);
            const float nz = std::sqrt(1.0f - nx * nx - ny * ny);
            uint8_t* p = &px[(size_t(y) * w + x) * 4];
            p[0] = uint8_t(std::lround((nx * 0.5f + 0.5f) * 255.0f));
            p[1] = uint8_t(std::lround((ny * 0.5f + 0.5f) * 255.0f));
            p[2] = uint8_t(std::lround((nz * 0.5f + 0.5f) * 255.0f));
            p[3] = 255;
        }
    return px;
}
// A height map: one channel in r, g and b.
std::vector<uint8_t> height_map(int w, int h) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t v = uint8_t(std::lround(127.5f + 120.0f * std::sin(float(x) * 0.09f) * std::sin(float(y) * 0.07f)));
            uint8_t* p = &px[(size_t(y) * w + x) * 4];
            p[0] = p[1] = p[2] = v; p[3] = 255;
        }
    return px;
}
// Busy colour: two colours a block and a little noise (brick, gravel) - what BC1 keeps well.
std::vector<uint8_t> busy_colour(int w, int h) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    uint32_t s = 7u;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool a = ((x / 2) + (y / 2)) & 1;
            const int n = int(rnd(s) % 5u) - 2;
            uint8_t* p = &px[(size_t(y) * w + x) * 4];
            p[0] = uint8_t((a ? 150 : 96) + n); p[1] = uint8_t((a ? 82 : 60) + n); p[2] = uint8_t((a ? 60 : 48) + n); p[3] = 255;
        }
    return px;
}
// A slow gradient whose colour turns one way across and another way down (a sky toward the sun, skin,
// paint in a light): the colours of a block lie on a plane, BC1 has one line of four 5:6:5 steps for them.
std::vector<uint8_t> slow_gradient(int w, int h) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &px[(size_t(y) * w + x) * 4];
            p[0] = uint8_t(40 + (x * 180) / w);
            p[1] = uint8_t(128 + ((x + y) * 20) / (w + h));
            p[2] = uint8_t(230 - (y * 180) / h);
            p[3] = 255;
        }
    return px;
}
}  // namespace

TEST_CASE("texformat: what the pixels say", "[texformat]") {
    const auto n = normal_map(64, 64), hm = height_map(64, 64), col = busy_colour(64, 64);
    texfmt::Traits t = texfmt::analyse(n.data(), 64, 64);
    CHECK(t.opaque); CHECK_FALSE(t.grey); CHECK(t.unit_normal);
    t = texfmt::analyse(hm.data(), 64, 64);
    CHECK(t.opaque); CHECK(t.grey); CHECK_FALSE(t.unit_normal);
    t = texfmt::analyse(col.data(), 64, 64);
    CHECK(t.opaque); CHECK_FALSE(t.grey); CHECK_FALSE(t.unit_normal);
    // a normal map with a height in its alpha is not "nothing but a normal": it keeps all four channels
    auto nh = n;
    for (size_t i = 3; i < nh.size(); i += 4) nh[i] = uint8_t(i % 251);
    t = texfmt::analyse(nh.data(), 64, 64);
    CHECK_FALSE(t.opaque); CHECK_FALSE(t.unit_normal);
    // a flattened normal map (z scaled down) is not a unit normal: its own z is kept
    auto flat = n;
    for (size_t i = 2; i < flat.size(); i += 4) flat[i] = uint8_t(128 + (flat[i] - 128) / 2);
    CHECK_FALSE(texfmt::analyse(flat.data(), 64, 64).unit_normal);
}

TEST_CASE("texformat: the name that says normal map", "[texformat]") {
    CHECK(texfmt::label_says_normal("office/normal"));
    CHECK(texfmt::label_says_normal("assets/tex/Bricks078/Bricks078_8K-JPG_NormalGL.jpg"));
    CHECK(texfmt::label_says_normal("foliage/timber_n"));
    CHECK(texfmt::label_says_normal("assets/x/wall_n.png"));
    CHECK_FALSE(texfmt::label_says_normal("assets/tex/Bricks078/Bricks078_8K-JPG_Color.jpg"));
    CHECK_FALSE(texfmt::label_says_normal("Rock035"));            // (a terrain set: normal + height, read whole by the ground's shaders)
    CHECK_FALSE(texfmt::label_says_normal("normals/brick_colour.png"));      // (the folder does not count)
}

TEST_CASE("texformat: the choice rule", "[texformat]") {
    texfmt::Traits normal; normal.opaque = true; normal.unit_normal = true;
    texfmt::Traits grey; grey.opaque = true; grey.grey = true;
    texfmt::Traits opaque; opaque.opaque = true;
    texfmt::Traits alpha;
    CHECK(texfmt::first_choice(normal, false, true) == texpack::kFormatBC5);
    CHECK(texfmt::first_choice(normal, false, false) == texpack::kFormatBC7);     // not named a normal map: some shader may read its blue
    CHECK(texfmt::first_choice(normal, true, true) == texpack::kFormatBC1);       // sampled as colour: it is colour
    CHECK(texfmt::first_choice(grey, false, false) == texpack::kFormatBC4);
    CHECK(texfmt::first_choice(grey, false, true) == texpack::kFormatBC4);
    CHECK(texfmt::first_choice(grey, true, false) == texpack::kFormatBC1);        // (no sRGB one-channel format)
    CHECK(texfmt::first_choice(opaque, true, false) == texpack::kFormatBC1);
    CHECK(texfmt::first_choice(opaque, false, false) == texpack::kFormatBC7);     // linear data in three channels
    CHECK(texfmt::first_choice(alpha, true, false) == texpack::kFormatBC7);       // colour with alpha
    CHECK(texfmt::first_choice(alpha, false, true) == texpack::kFormatBC7);       // normal + height
}

TEST_CASE("texformat: the bars", "[texformat]") {
    texfmt::Quality q;
    q.worst = 36.0;
    CHECK(texfmt::passes(texpack::kFormatBC5, q, "office/normal", false));
    q.worst = 34.0;
    CHECK_FALSE(texfmt::passes(texpack::kFormatBC5, q, "office/normal", false));
    // BC4: the label's limit (heights 46 dB, else 35)
    q.worst = 40.0;
    CHECK(texfmt::passes(texpack::kFormatBC4, q, "station/mask", false));
    CHECK_FALSE(texfmt::passes(texpack::kFormatBC4, q, "assets/tex/Tiles074_Displacement.jpg", false));
    // BC1: PSNR and the smooth blocks
    q = texfmt::Quality{}; q.worst = 42.0; q.smooth_share = 0.5; q.smooth_rms = 0.8;
    CHECK(texfmt::passes(texpack::kFormatBC1, q, "office/albedo", true));
    q.smooth_rms = 2.5;
    CHECK_FALSE(texfmt::passes(texpack::kFormatBC1, q, "office/albedo", true));      // bands in its gradients
    q.smooth_share = 0.005;
    CHECK(texfmt::passes(texpack::kFormatBC1, q, "office/albedo", true));            // hardly any smooth block: nothing to band
    q.worst = 33.0;
    CHECK_FALSE(texfmt::passes(texpack::kFormatBC1, q, "office/albedo", true));
}

TEST_CASE("texformat: sizes of the block formats", "[texformat]") {
    CHECK(texpack::mip_bytes(64, 32, 0, texpack::kFormatBC1) == 16u * 8u * 8u);
    CHECK(texpack::mip_bytes(64, 32, 0, texpack::kFormatBC4) == 16u * 8u * 8u);
    CHECK(texpack::mip_bytes(64, 32, 0, texpack::kFormatBC5) == 16u * 8u * 16u);
    CHECK(texpack::mip_bytes(64, 32, 6, texpack::kFormatBC1) == 8u);       // 1 x 1: one block
    CHECK(texpack::mip_offset(64, 64, 2, texpack::kFormatBC4) == (256u + 64u) * 8u);
}

TEST_CASE("texformat: a normal map with its height in the alpha, split in two the cook keeps small", "[texformat]") {
    // (2026-12-05, vk_engine/nheight.h) the start-up surfaces' normal + height maps: RGBA8 before, BC5 + BC4 now
    auto px = normal_map(64, 64);
    const auto hm = height_map(64, 64);
    for (size_t i = 0; i < size_t(64) * 64; ++i) px[i * 4 + 3] = hm[i * 4];
    std::vector<uint8_t> nrm, hgt;
    texfmt::split_normal_height(px.data(), 64, 64, nrm, hgt);
    REQUIRE(nrm.size() == px.size());
    REQUIRE(hgt.size() == px.size());
    bool same = true;
    for (size_t i = 0; i < size_t(64) * 64; ++i) {
        same = same && nrm[i * 4] == px[i * 4] && nrm[i * 4 + 1] == px[i * 4 + 1] && nrm[i * 4 + 2] == px[i * 4 + 2] && nrm[i * 4 + 3] == 255;
        same = same && hgt[i * 4] == px[i * 4 + 3] && hgt[i * 4 + 1] == px[i * 4 + 3] && hgt[i * 4 + 2] == px[i * 4 + 3] && hgt[i * 4 + 3] == 255;
    }
    CHECK(same);
    // together they had to stay four channels; apart, a two-channel normal and a one-channel height
    CHECK(texfmt::cook("office/normal", px.data(), 64, 64, false, 2).format != texpack::kFormatBC5);
    CHECK(texfmt::cook("office/normal", nrm.data(), 64, 64, false, 2).format == texpack::kFormatBC5);
    CHECK(texfmt::cook("height/office/normal", hgt.data(), 64, 64, false, 2).format == texpack::kFormatBC4);
    // nothing to split: no texels
    texfmt::split_normal_height(px.data(), 0, 0, nrm, hgt);
    CHECK(nrm.empty());
    CHECK(hgt.empty());
}

TEST_CASE("texformat: the cook keeps a normal map as two channels, a height as one, busy colour as BC1", "[texformat]") {
    const auto n = normal_map(64, 64), hm = height_map(64, 64), col = busy_colour(64, 64), sky = slow_gradient(64, 64);
    texfmt::Cooked c = texfmt::cook("test/normal", n.data(), 64, 64, false, 2);
    CHECK(c.format == texpack::kFormatBC5);
    CHECK(c.q.worst >= texfmt::kMinPsnrNormal);
    CHECK(c.data.size() == texpack::mip_offset(64, 64, c.mips, texpack::kFormatBC5));
    // the same pixels under a name that does not say normal map: all channels kept
    c = texfmt::cook("test/thing", n.data(), 64, 64, false, 2);
    CHECK(c.format == texpack::kFormatBC7);

    c = texfmt::cook("test/mask", hm.data(), 64, 64, false, 2);
    CHECK(c.format == texpack::kFormatBC4);
    CHECK(c.data.size() == texpack::mip_offset(64, 64, c.mips, texpack::kFormatBC4));

    c = texfmt::cook("test/brick_colour", col.data(), 64, 64, true, 2);
    CHECK(c.format == texpack::kFormatBC1);
    CHECK(c.q.worst >= texfmt::kMinPsnrBc1);

    // a slow gradient: BC1 is tried, refused for its bands, BC7 kept
    c = texfmt::cook("test/sky_colour", sky.data(), 64, 64, true, 2);
    CHECK(c.tried == texpack::kFormatBC1);
    CHECK(c.tried_q.smooth_rms > texfmt::kMaxSmoothRms);
    CHECK(c.format == texpack::kFormatBC7);
    CHECK(c.q.smooth_rms < c.tried_q.smooth_rms);
}

TEST_CASE("texformat: z is rebuilt from a two-channel normal, and left alone in a full one", "[texformat]") {
    CHECK(texfmt::normal_z(0.0f, 0.0f) == Catch::Approx(1.0f));
    CHECK(texfmt::normal_z(0.6f, 0.0f) == Catch::Approx(0.8f));
    CHECK(texfmt::normal_z(0.8f, 0.8f) == 0.0f);           // (x, y past the unit circle - a filtered texel: z 0, never NaN)
    // a two-channel image samples blue as 0
    const float bc5[3] = { 0.8f, 0.5f, 0.0f };
    float n[3];
    texfmt::nm_unpack(bc5, n);
    CHECK(n[0] == Catch::Approx(0.6f));
    CHECK(n[1] == Catch::Approx(0.0f).margin(1e-6));
    CHECK(n[2] == Catch::Approx(0.8f));
    CHECK(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] == Catch::Approx(1.0f));
    // a full texel keeps its own z - also a flattened one (not unit length)
    const float full[3] = { 0.8f, 0.5f, 0.75f };
    texfmt::nm_unpack(full, n);
    CHECK(n[2] == Catch::Approx(0.5f));
    // every texel of a unit-normal map: the rebuilt z is the stored one to within the 8-bit steps
    const auto map = normal_map(32, 32);
    for (size_t i = 0; i < map.size(); i += 4) {
        const float two[3] = { float(map[i]) / 255.0f, float(map[i + 1]) / 255.0f, 0.0f };
        texfmt::nm_unpack(two, n);
        CHECK(std::abs(n[2] - (float(map[i + 2]) / 255.0f * 2.0f - 1.0f)) < 0.02f);
    }
}

TEST_CASE("texformat: an older cook's packed file is stale next to its source, and plays without one", "[texformat]") {
    const std::string src = vibe::test::tmp_path("texformat_src.png").string();      // (this process's own: test_tmp.h)
    const std::string packed = texpack::packed_path(src);
    { std::ofstream f(src, std::ios::binary); f << "not a picture - only its size and time are read"; }
    texpack::Image img;
    img.width = 16; img.height = 16; img.mips = texpack::full_mip_count(16, 16);
    img.format = texpack::kFormatBC5;
    img.data.assign(texpack::mip_offset(16, 16, img.mips, img.format), uint8_t(0x5a));
    REQUIRE(texpack::source_key(src, img.src_size, img.src_time));
    REQUIRE(texpack::write(packed, img));
    texpack::Header h{};
    REQUIRE(texpack::read_header(packed, h));
    CHECK(h.cook == texpack::kCookVersion);
    CHECK(h.format == texpack::kFormatBC5);
    CHECK(texpack::usable_packed(src) == packed);
    CHECK(texpack::stale_packed(src).empty());
    texpack::Image back;
    REQUIRE(texpack::read(packed, back, 8));
    CHECK(back.format == texpack::kFormatBC5);
    CHECK(back.width == 8u);
    CHECK(back.data.size() == texpack::mip_offset(8, 8, back.mips, texpack::kFormatBC5));

    // the same file as an older cook wrote it: BC7, version 0
    img.format = texpack::kFormatBC7; img.cook = 0;
    img.data.assign(texpack::mip_offset(16, 16, img.mips, img.format), uint8_t(0x33));
    REQUIRE(texpack::write(packed, img));
    CHECK(texpack::usable_packed(src).empty());            // made again...
    CHECK(texpack::stale_packed(src) == packed);           // ...and shown meanwhile, as the BC7 it says it is
    REQUIRE(texpack::read(packed, back));
    CHECK(back.format == texpack::kFormatBC7);
    CHECK(back.cook == 0u);

    // the new copy made meanwhile takes its place at the next start
    img.format = texpack::kFormatBC5; img.cook = texpack::kCookVersion;
    img.data.assign(texpack::mip_offset(16, 16, img.mips, img.format), uint8_t(0x11));
    REQUIRE(texpack::write(texpack::packed_path(src + ".next"), img));
    texpack::promote_next(src);
    CHECK(texpack::usable_packed(src) == packed);
    CHECK_FALSE(std::filesystem::exists(texpack::packed_path(src + ".next")));

    // a release: no source - the packed file is played whatever cook made it
    img.format = texpack::kFormatBC7; img.cook = 0;
    img.data.assign(texpack::mip_offset(16, 16, img.mips, img.format), uint8_t(0x33));
    REQUIRE(texpack::write(packed, img));
    std::filesystem::remove(src);
    CHECK(texpack::usable_packed(src) == packed);
    CHECK(texpack::stale_packed(src).empty());
    std::filesystem::remove(packed);
}

// The cache's start-up clean-up (2026-12-06): which copies of an older cook go.
#include "engine/tex_cache.h"
TEST_CASE("texformat: an older cook's cached copies go, this cook's stay", "[texformat]") {
    using namespace vibe::texcache;
    NameParts n;
    REQUIRE(parse_name("office_normal-1506fc2e5559a753-v5.vtex", n));
    CHECK(n.base == "office_normal-1506fc2e5559a753"); CHECK(n.cook == 5); CHECK(n.ext == "vtex");
    REQUIRE(parse_name("office_normal-1506fc2e5559a753.keep", n));
    CHECK(n.cook == 0); CHECK(n.ext == "keep");
    REQUIRE(parse_name("a-v2_b.png-0123456789abcdef-v12.vtex", n));      // (a label may hold "-v")
    CHECK(n.base == "a-v2_b.png-0123456789abcdef"); CHECK(n.cook == 12);
    CHECK_FALSE(parse_name("office_normal-1506fc2e5559a753-v5.tmp", n));
    CHECK_FALSE(parse_name("readme.vtex", n));
    CHECK_FALSE(parse_name("x-1506fc2e5559a75Z.vtex", n));

    NameParts v3{ "t-0123456789abcdef", 3, "vtex" }, v0{ "t-0123456789abcdef", 0, "vtex" }, v5{ "t-0123456789abcdef", 5, "vtex" };
    CHECK(old_cook_copy_goes(v3, 5, 100.0, false));        // nobody but a cook-3 build reads it, and none did for 3 days
    CHECK_FALSE(old_cook_copy_goes(v3, 5, 10.0, false));   // a cook-3 build used it today
    CHECK_FALSE(old_cook_copy_goes(v0, 5, 100.0, false));  // still what the texture is drawn from until this cook's copy is made
    CHECK(old_cook_copy_goes(v0, 5, 100.0, true));
    CHECK_FALSE(old_cook_copy_goes(v5, 5, 500.0, true));   // this cook's: the 30-day rule's business
    CHECK_FALSE(old_cook_copy_goes(NameParts{ "t-0123456789abcdef", 6, "vtex" }, 5, 500.0, true));   // a newer build's
}
