// A place as a package of data (engine/place_package.h) read through the resource layer (engine/resource.h): the
// manifest, the seal (sizes and checksums), the URIs, the newest copy of an id, the fetcher's hook - and the proof:
// the demo pavilion, a package that lies OUTSIDE assets/ (tests/data/place_pkg), loads, checks and joins home's level.
#include "engine/place_package.h"
#include "engine/resource.h"
#include "engine/world_places.h"
#include "game/level.h"

#include "home_level.h"
#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;
namespace fs = std::filesystem;

namespace {
std::string tmp_dir(const char* name) {
    const fs::path p = vibe::test::tmp_path(std::string("pkg_test_") + name);      // (this process's own: test_tmp.h)
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p);
    return p.generic_string();
}
void put(const std::string& path, const std::string& s) { std::ofstream f(path, std::ios::binary); f << s; }
std::string sum_line(const std::string& name, const std::string& s) {
    return "file " + name + " " + std::to_string(s.size()) + " " + res::hex64(res::fnv1a64(s.data(), s.size())) + "\n";
}
// A sealed package `id` of `version` in folder `dir` with one place at (x, 0, z).
void make_pkg(const std::string& dir, const std::string& id, int version, float x, float z) {
    fs::create_directories(dir);
    const std::string places = "place " + id + "\n  shape disc " + std::to_string(x) + " " + std::to_string(z) + " 20\n  at " + std::to_string(x) + " 0 " + std::to_string(z) + "\n";
    const std::string mesh = "mesh a.stone 1\n0 0 0 0 1 0 0 0\n1 0 0 0 1 0 1 0\n0 0 -1 0 1 0 0 1\n";
    const std::string col = "box -1 0 -1 1 2 1\nlight 0 3 0\n";
    put(dir + "/p.places", places); put(dir + "/m.mesh", mesh); put(dir + "/c.col", col);
    put(dir + "/place.pkg", "vibe-place 1\nid " + id + "\nversion " + std::to_string(version) + "\nplaces p.places\nmodel m.mesh\ncol c.col\n"
                            "material stone 7 1 1 1 tile 2\n" + sum_line("p.places", places) + sum_line("m.mesh", mesh) + sum_line("c.col", col));
}
}  // namespace

TEST_CASE("packages: the manifest, and what it refuses", "[package]") {
    place_package::Package p;
    std::string err;
    REQUIRE(place_package::parse("vibe-place 1\nid shop_a\nversion 3\nplaces a.places\nmodel m.mesh\nmodel n.mesh\ncol c.col\n"
                                 "material brick 4 1 0.9 0.8 tile 2 glow 0 0 0\nnav a.nav\n", p, &err));
    CHECK(p.id == "shop_a");
    CHECK(p.version == 3);
    CHECK(p.models.size() == 2);
    CHECK(!p.sealed());
    REQUIRE(p.material("brick"));
    CHECK(p.material("brick")->tex == 4);
    CHECK(p.material("brick")->tile == 2.0f);
    CHECK(p.uri("m.mesh") == "pkg:shop_a/m.mesh");
    CHECK(!place_package::parse("vibe-place 3\nid a\n", p, &err));                  // a newer format: refused, not guessed
    CHECK(err.find("newer") != std::string::npos);
    CHECK(!place_package::parse("id a\nvibe-place 1\n", p, &err));                  // the format first
    CHECK(!place_package::parse("vibe-place 1\nid a\nmodel ../../secret.mesh\n", p, &err));      // nothing outside its folder
    CHECK(!place_package::parse("vibe-place 1\nid a\nmodel c:/x.mesh\n", p, &err));
    CHECK(!place_package::parse("vibe-place 1\nid a\nspawn dragons\n", p, &err));   // unknown statements are refused
    CHECK(!place_package::parse("vibe-place 1\nid a\nmodel m.mesh\nfile x.col 3 0123456789abcdef\n", p, &err));      // sealed: m.mesh unlisted
    CHECK(!place_package::parse("vibe-place 1\nversion 2\n", p, &err));              // no id
}

TEST_CASE("packages: a sealed package outside assets/ loads through pkg: URIs; a changed byte refuses it", "[package]") {
    const std::string d = tmp_dir("seal");
    make_pkg(d + "/kiosk", "kiosk", 1, 100.0f, 200.0f);
    place_package::Package p;
    std::string err;
    REQUIRE(place_package::load(d + "/kiosk", p, &err));
    CHECK(p.sealed());
    CHECK(res::mounted("kiosk") == d + "/kiosk");
    const res::Blob b = res::read("pkg:kiosk/c.col");
    REQUIRE(b.ok);
    CHECK(b.text().find("light 0 3 0") != std::string_view::npos);
    CHECK(place_package::level_text(p).find("place kiosk") != std::string::npos);
    {   // the model reads through the layer's path as every model does
        const auto groups = game::load_mesh_groups(res::resolve("pkg:kiosk/m.mesh").c_str());
        REQUIRE(groups.size() == 1);
        CHECK(groups[0].name == "a.stone");
        CHECK(groups[0].mesh.idx.size() == 3);
    }
    // one byte changed: the checksum refuses it (and the size, when it grows)
    put(d + "/kiosk/c.col", "box -1 0 -1 1 2 1\nlight 0 4 0\n");
    place_package::Package q;
    CHECK(!place_package::load(d + "/kiosk", q, &err));
    CHECK(err.find("checksum") != std::string::npos);
    put(d + "/kiosk/c.col", "box -1 0 -1 1 2 1\nlight 0 3 0\n# more\n");
    CHECK(!place_package::load(d + "/kiosk", q, &err));
    CHECK(err.find("bytes") != std::string::npos);
    fs::remove(d + "/kiosk/c.col");
    CHECK(!place_package::load(d + "/kiosk", q, &err));
    CHECK(err.find("not there") != std::string::npos);
}

TEST_CASE("packages: of two copies of one id the newer stands; the fetcher is asked once for what is missing", "[package]") {
    const std::string d = tmp_dir("discover");
    res::set_root("asset", d + "/assets");
    res::set_root("cache", d + "/cache");
    make_pkg(d + "/assets/places/hut", "hut", 1, 0.0f, 0.0f);          // shipped
    make_pkg(d + "/cache/places/hut", "hut", 2, 5.0f, 5.0f);           // fetched later, newer
    make_pkg(d + "/assets/places/mill", "mill", 4, 50.0f, 0.0f);
    make_pkg(d + "/cache/places/mill", "mill", 3, 60.0f, 0.0f);        // an older copy in the cache does not win
    const auto all = place_package::discover();
    REQUIRE(all.size() == 2);
    for (const auto& p : all) {
        if (p.id == "hut") { CHECK(p.version == 2); CHECK(res::mounted("hut") == d + "/cache/places/hut"); }
        if (p.id == "mill") { CHECK(p.version == 4); CHECK(res::mounted("mill") == d + "/assets/places/mill"); }
    }
    // A server client: told the URI of a file that is wanted and missing, once; it puts it where resolve looks.
    std::vector<std::string> asked;
    res::set_fetch([&](const std::string& uri) {
        asked.push_back(uri);
        fs::create_directories(d + "/cache/places/tower");
        put(d + "/cache/places/tower/place.pkg", "vibe-place 1\nid tower\nversion 1\n");
    });
    CHECK(res::resolve("cache:places/tower/place.pkg").empty());       // not there: asked for
    CHECK(res::resolve("cache:places/tower/place.pkg") == d + "/cache/places/tower/place.pkg");      // there now
    CHECK(res::resolve("cache:places/nothing.txt").empty());
    CHECK(res::resolve("cache:places/nothing.txt").empty());
    CHECK(asked.size() == 2);                                           // once per URI
    res::set_fetch(nullptr);
    res::forget_asked();
    res::set_root("asset", "");
    res::set_root("cache", "");
}

TEST_CASE("packages: the demo pavilion outside assets/ is whole and joins home's level", "[package]") {
    const std::string dir = VIBE_SOURCE_DIR "/tests/data/place_pkg/pavilion";
    REQUIRE(place_package::folders(VIBE_SOURCE_DIR "/tests/data/place_pkg").size() == 1);
    place_package::Package p;
    std::string err;
    const bool loaded = place_package::load(dir, p, &err);       // (tools/place_pkg/make_demo.pl writes it; its checksums are in place.pkg)
    INFO(err);
    REQUIRE(loaded);
    CHECK(p.sealed());
    std::stringstream ss(test::home_level_text());
    places::Registry R;
    REQUIRE(R.parse(ss.str() + "\n" + place_package::level_text(p), &err));
    const places::Place* pl = R.find("demo_pavilion");
    REQUIRE(pl);
    CHECK(pl->has_at);
    CHECK(R.blocked(R.layer("trees"), pl->at.x, pl->at.z));             // its claims: no trees on it
    const auto groups = game::load_mesh_groups(res::resolve(p.uri("pavilion.mesh")).c_str());
    CHECK(groups.size() == 12);
    for (const auto& g : groups) {
        const size_t dot = g.name.find('.');
        REQUIRE(dot != std::string::npos);
        CHECK(p.material(g.name.substr(dot + 1)) != nullptr);          // every group has its material in the manifest
    }
    // the shader's cells hold every ground shape with the pavilion's
    places::GpuGround gs;
    R.fill_gpu_grid(gs, glm::vec2(0.0f));
    CHECK(gs.left_out == 0); CHECK(gs.dropped == 0);
}

TEST_CASE("resources: asset: finds the shipped files, file: and plain paths are as they are", "[package]") {
    CHECK(res::exists("asset:world/home.places"));
    CHECK(!res::read("asset:world/home.places").text().empty());
    CHECK(res::where("file:x/y.txt") == "x/y.txt");
    CHECK(res::where("some/path.txt") == "some/path.txt");
    CHECK(res::where("pkg:not_mounted/a.txt").empty());
    uint64_t v = 0;
    CHECK(res::parse_hex64(res::hex64(0xcbf29ce484222325ull), v));
    CHECK(v == 0xcbf29ce484222325ull);
    CHECK(res::fnv1a64("", 0) == 14695981039346656037ull);
    CHECK(res::fnv1a64("a", 1) == 0xaf63dc4c8601ec8cull);      // (the published test vector)
}

TEST_CASE("packages: a sidecar's lamp inside - all round, or a spot with its axis and cone", "[package]") {
    place_package::RoomLamp L;
    REQUIRE(place_package::parse_lightin("lightin 1 2 3", L));
    CHECK(L.pos == glm::vec3(1.0f, 2.0f, 3.0f)); CHECK(L.strength == 0.8f); CHECK(!L.spot());
    REQUIRE(place_package::parse_lightin("lightin 1 2 3 1.5", L));
    CHECK(L.strength == 1.5f); CHECK(!L.spot());
    REQUIRE(place_package::parse_lightin("lightin -4 7.4 35 2.0 spot 0 -2 0 10 25", L));
    CHECK(L.spot()); CHECK(L.strength == 2.0f);
    CHECK(L.dir.y == -1.0f);                                         // (made unit)
    CHECK(std::abs(L.cos_inner - std::cos(glm::radians(10.0f))) < 1e-5f);
    CHECK(std::abs(L.cos_outer - std::cos(glm::radians(25.0f))) < 1e-5f);
    CHECK(L.cos_inner > L.cos_outer);
    // refused: a spot aimed nowhere, inner over outer, a cone of 90 degrees or more, a `spot` half written, junk after it
    CHECK(!place_package::parse_lightin("lightin 0 0 0 1 spot 0 0 0 10 20", L));
    CHECK(!place_package::parse_lightin("lightin 0 0 0 1 spot 0 -1 0 30 20", L));
    CHECK(!place_package::parse_lightin("lightin 0 0 0 1 spot 0 -1 0 10 90", L));
    CHECK(!place_package::parse_lightin("lightin 0 0 0 1 spot 0 -1 0", L));
    CHECK(!place_package::parse_lightin("lightin 0 0 0 1 spot 0 -1 0 10 20 x", L));
    CHECK(!place_package::parse_lightin("light 0 0 0", L));
}
