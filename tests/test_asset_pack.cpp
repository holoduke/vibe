// The release's packed asset formats read back what was written: models (.pmesh,
// game/mesh_pack.h) and textures (.vtex, engine/tex_pack.h).
#include "engine/seg_pack.h"
#include "engine/tex_pack.h"
#include "game/mesh_pack.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace vibe::game;

namespace {
std::string tmp_file(const char* name) {
    return vibe::test::tmp_path(name).string();      // (this process's own: test_tmp.h)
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

// ---- cooked models (.vmk, game/mesh_pack.h "cooked models") ----
namespace {
std::vector<meshcook::Group> cook_sample() {
    std::vector<meshcook::Group> g(2);
    g[0].name = "wall";
    for (int i = 0; i < 4 * 8; ++i) g[0].verts.push_back(float(i) * 0.25f - 3.0f);
    g[0].idx = { 0, 1, 2, 0, 2, 3 };
    g[0].bmin[0] = -3.0f; g[0].bmin[1] = -2.0f; g[0].bmin[2] = -1.0f;
    g[0].bmax[0] = 4.0f;  g[0].bmax[1] = 5.0f;  g[0].bmax[2] = 6.0f;
    g[1].name = "d16_lines.gse_zinc";
    for (int i = 0; i < 3 * 8; ++i) g[1].verts.push_back(float(i * i) * 0.5f);
    g[1].idx = { 2, 1, 0 };
    return g;
}
}  // namespace

TEST_CASE("vmk: a cooked model reads back as it was written", "[asset_pack][mesh_cook]") {
    const std::string file = tmp_file("vibe_test_cook.vmk");
    const meshcook::Key key{ 12345, 987654321, 2 };
    const std::vector<meshcook::Group> src = cook_sample();
    REQUIRE(meshcook::write(file, key, src));
    std::vector<meshcook::Group> got;
    REQUIRE(meshcook::read(file, key, got));
    REQUIRE(got.size() == src.size());
    for (size_t g = 0; g < src.size(); ++g) {
        CHECK(got[g].name == src[g].name);
        CHECK(got[g].verts == src[g].verts);
        CHECK(got[g].idx == src[g].idx);
        for (int k = 0; k < 3; ++k) { CHECK(got[g].bmin[k] == src[g].bmin[k]); CHECK(got[g].bmax[k] == src[g].bmax[k]); }
    }
    std::filesystem::remove(file);
}

TEST_CASE("vmk: another version, another source or a cut file is refused - the model is cooked again", "[asset_pack][mesh_cook]") {
    const std::string file = tmp_file("vibe_test_cook2.vmk");
    const meshcook::Key key{ 500, 77, 1 };
    REQUIRE(meshcook::write(file, key, cook_sample(), meshcook::kVersion));
    std::vector<meshcook::Group> got;
    CHECK(meshcook::read(file, key, got, meshcook::kVersion));
    // a build with another format version
    CHECK_FALSE(meshcook::read(file, key, got, meshcook::kVersion + 1));
    CHECK(got.empty());
    // the source was written again (size, time, or its number of parts)
    CHECK_FALSE(meshcook::read(file, meshcook::Key{ 501, 77, 1 }, got));
    CHECK_FALSE(meshcook::read(file, meshcook::Key{ 500, 78, 1 }, got));
    CHECK_FALSE(meshcook::read(file, meshcook::Key{ 500, 77, 2 }, got));
    // ... and written anew it is taken again
    REQUIRE(meshcook::write(file, meshcook::Key{ 501, 77, 1 }, cook_sample()));
    CHECK(meshcook::read(file, meshcook::Key{ 501, 77, 1 }, got));
    CHECK_FALSE(meshcook::read(file, key, got));
    // a file cut short (the game closed mid-copy, a full disk)
    std::filesystem::resize_file(file, std::filesystem::file_size(file) - 9);
    CHECK_FALSE(meshcook::read(file, meshcook::Key{ 501, 77, 1 }, got));
    CHECK(got.empty());
    // no file
    std::filesystem::remove(file);
    CHECK_FALSE(meshcook::read(file, key, got));
}

TEST_CASE("mesh parts: x.mesh goes on in x.2.mesh, read as one model; the key covers every part", "[asset_pack][mesh_cook]") {
    CHECK(meshcook::part_path("a/b/site.mesh", 1) == "a/b/site.mesh");
    CHECK(meshcook::part_path("a/b/site.mesh", 2) == "a/b/site.2.mesh");
    CHECK(meshpack::packed_path(meshcook::part_path("a/b.c/site.mesh", 3).c_str()) == "a/b.c/site.3.pmesh");
    const std::string p1 = tmp_file("vibe_test_parts.mesh"), p2 = meshcook::part_path(p1.c_str(), 2), p3 = meshcook::part_path(p1.c_str(), 3);
    std::filesystem::remove(p2); std::filesystem::remove(p3);
    auto put = [](const std::string& f, const char* name, float x) {
        FILE* fp = std::fopen(f.c_str(), "w");
        REQUIRE(fp);
        std::fprintf(fp, "mesh %s 1\n", name);
        for (int k = 0; k < 3; ++k) std::fprintf(fp, "%.4f %.4f %.4f 0.000 1.000 0.000 0.0000 0.0000\n", double(x + float(k)), 0.0, double(k == 1 ? 1.0f : 0.0f));
        std::fclose(fp);
    };
    put(p1, "one", 1.0f);
    std::vector<meshpack::SoupGroup> soup;
    REQUIRE(meshpack::read_any(p1.c_str(), soup));
    CHECK(soup.size() == 1);
    meshcook::Key k1; REQUIRE(meshcook::source_key(p1.c_str(), k1));
    CHECK(k1.parts == 1);
    put(p2, "two", 10.0f);
    REQUIRE(meshpack::read_any(p1.c_str(), soup));
    REQUIRE(soup.size() == 2);
    CHECK(soup[0].name == "one");
    CHECK(soup[1].name == "two");
    CHECK(soup[1].v[0] == 10.0f);
    meshcook::Key k2; REQUIRE(meshcook::source_key(p1.c_str(), k2));
    CHECK(k2.parts == 2);
    CHECK(k2.size > k1.size);
    // (a gap ends the model: part 3 without part 2 is not read)
    std::filesystem::remove(p2);
    put(p3, "three", 20.0f);
    REQUIRE(meshpack::read_any(p1.c_str(), soup));
    CHECK(soup.size() == 1);
    std::filesystem::remove(p1); std::filesystem::remove(p3);
    meshcook::Key k0;
    CHECK_FALSE(meshcook::source_key(p1.c_str(), k0));
}

// THE FIRST PART SAYS HOW MANY (mesh_pack.h): a part that goes missing is told, not read as a smaller model.
TEST_CASE("mesh parts: the first part names their number - a missing part is told, a stale one not read", "[asset_pack][mesh_cook]") {
    const std::string p1 = tmp_file("vibe_test_named.mesh"), p2 = meshcook::part_path(p1.c_str(), 2), p3 = meshcook::part_path(p1.c_str(), 3);
    auto put = [](const std::string& f, const char* head, const char* name) {
        FILE* fp = std::fopen(f.c_str(), "w");
        REQUIRE(fp);
        std::fprintf(fp, "%smesh %s 1\n", head, name);
        for (int k = 0; k < 3; ++k) std::fprintf(fp, "%.4f 0.0000 %.4f 0.000 1.000 0.000 0.0000 0.0000\n", double(k), double(k == 1 ? 1.0f : 0.0f));
        std::fclose(fp);
    };
    std::filesystem::remove(p2); std::filesystem::remove(p3);
    std::vector<meshpack::SoupGroup> soup;
    std::string why;
    // one file, no count: whole
    put(p1, "", "one");
    CHECK(meshcook::parts_whole(p1.c_str(), &why));
    // two files and the first does not say so: told (the writers put the count there)
    put(p2, "", "two");
    CHECK_FALSE(meshcook::parts_whole(p1.c_str(), &why));
    CHECK(why.find("parts 2") != std::string::npos);
    // named and there: whole, read as one, and the count comes back
    put(p1, "parts 2\n", "one");
    CHECK(meshcook::parts_whole(p1.c_str(), &why));
    int named = 0;
    REQUIRE(meshpack::read_text(p1.c_str(), soup, &named));
    CHECK(named == 2); CHECK(soup.size() == 1);
    REQUIRE(meshpack::read_any(p1.c_str(), soup));
    CHECK(soup.size() == 2);
    // a stale third part is not more of the model
    put(p3, "", "three");
    REQUIRE(meshpack::read_any(p1.c_str(), soup));
    CHECK(soup.size() == 2);
    CHECK(meshcook::parts_whole(p1.c_str(), &why));
    std::filesystem::remove(p3);
    // THE CASE OF 2026-12-09: the second part deleted. What is left still loads, and it is told.
    std::filesystem::remove(p2);
    REQUIRE(meshpack::read_any(p1.c_str(), soup));
    CHECK(soup.size() == 1);
    CHECK_FALSE(meshcook::parts_whole(p1.c_str(), &why));
    CHECK(why.find("INCOMPLETE") != std::string::npos);
    // the packed copy carries the count (a release has no text)
    const std::string packed = meshpack::packed_path(p1.c_str());
    int dec[8];
    REQUIRE(meshpack::read_text(p1.c_str(), soup, &named));
    REQUIRE(meshpack::text_decimals(p1.c_str(), dec));
    REQUIRE(meshpack::write_packed(packed.c_str(), soup, dec, named));
    std::filesystem::remove(p1);
    named = 0;
    REQUIRE(meshpack::read_packed(packed.c_str(), soup, &named));
    CHECK(named == 2); CHECK(soup.size() == 1);
    CHECK_FALSE(meshcook::parts_whole(p1.c_str(), &why));
    std::filesystem::remove(packed);
}

// EVERY MODEL OF THE REPOSITORY IS WHOLE: a model in parts has all the parts its first part names, and no part
// file lies about without a first part that counts it.
TEST_CASE("mesh parts: every model under assets has all its parts", "[asset_pack][mesh_cook]") {
    namespace fs = std::filesystem;
    int models = 0, in_parts = 0;
    for (const fs::directory_entry& e : fs::recursive_directory_iterator(VIBE_SOURCE_DIR "/assets")) {
        if (!e.is_regular_file() || e.path().extension() != ".mesh") continue;
        const std::string f = e.path().generic_string();
        // ("x.2.mesh": a part - its model is checked through "x.mesh", which must be there and count it)
        const std::string stem = e.path().stem().string();
        const size_t dot = stem.rfind('.');
        const bool part = dot != std::string::npos && dot + 1 < stem.size() && stem.find_first_not_of("0123456789", dot + 1) == std::string::npos;
        INFO(f);
        if (part) {
            const std::string first = (e.path().parent_path() / (stem.substr(0, dot) + ".mesh")).generic_string();
            CHECK(fs::exists(first));
            continue;
        }
        std::string why;
        const bool whole = meshcook::parts_whole(f.c_str(), &why);
        INFO(why);
        CHECK(whole);
        ++models;
        meshcook::Key k;
        if (meshcook::source_key(f.c_str(), k) && k.parts > 1) ++in_parts;
    }
    CHECK(models > 50);
    CHECK(in_parts >= 3);      // (the launch site, the service station, the beach)
}
