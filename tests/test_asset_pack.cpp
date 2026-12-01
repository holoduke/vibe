// The release's packed asset formats read back what was written: models (.pmesh,
// game/mesh_pack.h) and textures (.vtex, engine/tex_pack.h).
#include "engine/seg_pack.h"
#include "engine/tex_pack.h"
#include "game/mesh_pack.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace vibe::game;

namespace {
std::string tmp_file(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}
}  // namespace

TEST_CASE("pmesh: a model's text reads back from its packed copy number for number", "[asset_pack]") {
    const std::string text = tmp_file("vibe_test_pack.mesh"), packed = meshpack::packed_path(text.c_str());
    {
        FILE* fp = std::fopen(text.c_str(), "w");
        REQUIRE(fp);
        // two groups; shared corners, negative zeros, a large coordinate, the text's own precision
        std::fprintf(fp, "mesh wall 3\n");
        const char* rows[] = {
            "-74.0000 0.0000 -8.0000 0.000 0.000 1.000 -74.0000 -0.0000",
            "-71.3000 0.0000 -8.0000 0.000 0.000 1.000 -71.3000 -0.0000",
            "-71.3000 0.9500 -8.0000 0.000 0.000 1.000 -71.3000 -0.9500",
            "-74.0000 0.0000 -8.0000 0.000 0.000 1.000 -74.0000 -0.0000",
            "-71.3000 0.9500 -8.0000 0.000 0.000 1.000 -71.3000 -0.9500",
            "-74.0000 0.9500 -8.0000 0.000 0.000 1.000 -74.0000 -0.9500",
            "1234.5678 -0.0001 9.9999 -0.577 0.577 -0.577 0.1234 99.9999",
            "1234.5679 -0.0002 9.9998 -0.577 0.577 0.577 0.1235 99.9998",
            "1234.5680 -0.0003 9.9997 0.577 0.577 -0.577 0.1236 99.9997",
        };
        for (const char* r : rows) std::fprintf(fp, "%s\n", r);
        std::fprintf(fp, "mesh glass_b 1\n");
        std::fprintf(fp, "0.5000 1.0000 2.0000 0.000 -1.000 0.000 0.0000 0.0000\n");
        std::fprintf(fp, "0.5000 1.0000 2.5000 0.000 -1.000 0.000 0.0000 1.0000\n");
        std::fprintf(fp, "1.0000 1.0000 2.0000 0.000 -1.000 0.000 1.0000 0.0000\n");
        std::fclose(fp);
    }
    std::vector<meshpack::SoupGroup> a, b;
    int dec[8];
    REQUIRE(meshpack::read_text(text.c_str(), a));
    REQUIRE(meshpack::text_decimals(text.c_str(), dec));
    CHECK(dec[0] == 4); CHECK(dec[3] == 3); CHECK(dec[7] == 4);
    REQUIRE(a.size() == 2);
    REQUIRE(meshpack::write_packed(packed.c_str(), a, dec));
    REQUIRE(meshpack::read_packed(packed.c_str(), b));
    REQUIRE(b.size() == a.size());
    for (size_t g = 0; g < a.size(); ++g) {
        CHECK(b[g].name == a[g].name);
        REQUIRE(b[g].v.size() == a[g].v.size());
        for (size_t i = 0; i < a[g].v.size(); ++i) CHECK(b[g].v[i] == a[g].v[i]);   // (the same float: -0 == 0)
    }
    // read_any: the text while it is there, the packed copy once it is not
    std::vector<meshpack::SoupGroup> c;
    std::filesystem::remove(text);
    REQUIRE(meshpack::read_any(text.c_str(), c));
    CHECK(c.size() == 2);
    CHECK(c[0].v == b[0].v);
    // a damaged packed file is refused, not half read
    {
        FILE* fp = std::fopen(packed.c_str(), "r+b");
        REQUIRE(fp);
        std::fseek(fp, 0, SEEK_END);
        const long n = std::ftell(fp);
        REQUIRE(n > 60);
        std::fclose(fp);
        std::filesystem::resize_file(packed, std::uintmax_t(n - 7));
    }
    CHECK_FALSE(meshpack::read_packed(packed.c_str(), c));
    std::filesystem::remove(packed);
}

TEST_CASE("vtex: write, read back, skip the larger mips", "[asset_pack]") {
    const std::string src = tmp_file("vibe_test_pack_src.png"), packed = vibe::texpack::packed_path(src);
    vibe::texpack::Image img;
    img.width = 64; img.height = 32;
    img.mips = vibe::texpack::full_mip_count(64, 32);
    CHECK(img.mips == 7);
    CHECK(vibe::texpack::mip_bytes(64, 32, 0) == 16u * 8u * 16u);
    CHECK(vibe::texpack::mip_bytes(64, 32, 4) == 16u);       // 4 x 2: one block
    CHECK(vibe::texpack::mip_bytes(64, 32, 6) == 16u);       // 1 x 1
    img.data.resize(vibe::texpack::mip_offset(64, 32, img.mips));
    for (size_t i = 0; i < img.data.size(); ++i) img.data[i] = uint8_t(i * 7 + 3);
    {   // a source to be keyed to
        FILE* fp = std::fopen(src.c_str(), "wb");
        REQUIRE(fp);
        std::fputs("source", fp);
        std::fclose(fp);
    }
    REQUIRE(vibe::texpack::source_key(src, img.src_size, img.src_time));
    REQUIRE(vibe::texpack::write(packed, img));

    vibe::texpack::Image back;
    REQUIRE(vibe::texpack::read(packed, back));
    CHECK(back.width == 64); CHECK(back.height == 32); CHECK(back.mips == 7);
    CHECK(back.data == img.data);
    // max 16: mips 64 and 32 are skipped, 16 x 8 is the largest read
    REQUIRE(vibe::texpack::read(packed, back, 16));
    CHECK(back.width == 16); CHECK(back.height == 8); CHECK(back.mips == 5);
    const size_t at = vibe::texpack::mip_offset(64, 32, 2);
    CHECK(std::vector<uint8_t>(img.data.begin() + long(at), img.data.end()) == back.data);

    // usable while the source is the one it was made from, and when there is no source
    CHECK(vibe::texpack::usable_packed(src) == packed);
    {
        FILE* fp = std::fopen(src.c_str(), "ab");
        REQUIRE(fp);
        std::fputs(" changed", fp);
        std::fclose(fp);
    }
    CHECK(vibe::texpack::usable_packed(src).empty());
    std::filesystem::remove(src);
    CHECK(vibe::texpack::usable_packed(src) == packed);
    CHECK(vibe::texpack::source_or_packed_exists(src));
    std::filesystem::remove(packed);
    CHECK_FALSE(vibe::texpack::source_or_packed_exists(src));

    // plain RGBA8 mips (a map BC7 keeps badly): 4 bytes a texel, the same skipping
    vibe::texpack::Image raw;
    raw.width = 8; raw.height = 4; raw.format = vibe::texpack::kFormatRGBA8;
    raw.mips = vibe::texpack::full_mip_count(8, 4);
    CHECK(vibe::texpack::mip_bytes(8, 4, 0, raw.format) == 8u * 4u * 4u);
    CHECK(vibe::texpack::mip_bytes(8, 4, 3, raw.format) == 4u);
    raw.data.resize(vibe::texpack::mip_offset(8, 4, raw.mips, raw.format));
    for (size_t i = 0; i < raw.data.size(); ++i) raw.data[i] = uint8_t(255 - i);
    REQUIRE(vibe::texpack::write(packed, raw));
    REQUIRE(vibe::texpack::read(packed, back, 4));
    CHECK(back.format == vibe::texpack::kFormatRGBA8);
    CHECK(back.width == 4); CHECK(back.height == 2); CHECK(back.mips == 3);
    CHECK(std::vector<uint8_t>(raw.data.begin() + 8 * 4 * 4, raw.data.end()) == back.data);
    std::filesystem::remove(packed);
}

TEST_CASE("vpk: a character file packs and unpacks to the same bytes", "[asset_pack]") {
    // QCH1: magic, bones, vertices, indices; two bones, 5 vertices of 40 bytes, 2 triangles, a tail
    std::vector<uint8_t> raw;
    auto put = [&](const void* p, size_t n) { const uint8_t* b = static_cast<const uint8_t*>(p); raw.insert(raw.end(), b, b + n); };
    auto put32 = [&](uint32_t x) { put(&x, 4); };
    put("QCH1", 4); put32(2); put32(5); put32(6);
    for (int b = 0; b < 2; ++b) { char bone[60] = {}; bone[0] = char('A' + b); put(bone, 60); }
    for (int v = 0; v < 5; ++v) {
        const float f[8] = { float(v), 0.5f * float(v), -1.25f, 0.0f, 1.0f, 0.0f, 0.1f * float(v), 0.9f };
        put(f, 32);
        const uint8_t bw[8] = { 0, 1, 0, 0, 200, 55, 0, 0 };
        put(bw, 8);
    }
    for (uint32_t i : { 0u, 1u, 2u, 2u, 3u, 4u }) put32(i);
    put("tail", 4);
    std::vector<vibe::segpack::Segment> segs;
    REQUIRE(vibe::segpack::split_qchar(raw, segs));
    CHECK(segs.size() == 4);
    std::vector<uint8_t> packed, back;
    REQUIRE(vibe::segpack::pack(raw, segs, packed));
    REQUIRE(vibe::segpack::unpack(packed.data(), packed.size(), back));
    CHECK(back == raw);
    // the reader takes the packed copy when the file is not there
    const std::string file = tmp_file("vibe_test_pack.qchar"), pk = vibe::segpack::packed_path(file);
    std::filesystem::remove(file);
    {
        FILE* fp = std::fopen(pk.c_str(), "wb");
        REQUIRE(fp);
        std::fwrite(packed.data(), 1, packed.size(), fp);
        std::fclose(fp);
    }
    CHECK(vibe::segpack::file_or_packed_exists(file));
    std::vector<uint8_t> got;
    REQUIRE(vibe::segpack::read_file_or_packed(file, got));
    CHECK(got == raw);
    // damaged: refused
    packed.resize(packed.size() - 3);
    CHECK_FALSE(vibe::segpack::unpack(packed.data(), packed.size(), back));
    std::filesystem::remove(pk);
}
