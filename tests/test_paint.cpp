// PAINTED MARKINGS (engine/paint.h): the `vibe-paint 1` file - every item, its options, what it refuses - and the
// bake: boxes where the paint is, tiles whose signed distance is negative inside the shape and positive outside.
#include "engine/paint.h"
#include "engine/place_package.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "test_tmp.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace vibe;
using Catch::Approx;

namespace {
const char* kSample = R"(vibe-paint 1
wear_seed 42
# a bay row, a dashed centre line, a curve
line 0 0.05 0  0 0.05 5  0.12 white
line 0 0 0  20 0 0  0.15 yellow dash 3 3 wear 0.3 order 2
polyline 0.1 rgb 1 0.5 0 surface any n 3  0 0 0  5 0 0  5 0 5
fill blue order 1 n 4  0 0 0  2 0 0  2 0 3  0 0 3
hatch 0.3 1.2 45 white wear 0 n 3  0 0 0  10 0 0  0 0 3
zebra 5 0 5  1.5708 7 3 0.5 0.5 white
arrow 1 0 1  0 left 5 white
text 2 0 2  3.14159 2.5 white "P 12-A./B"
symbol 3 0 3  0 1.5 wheelchair white surface any wear 0.5
)";
}  // namespace

TEST_CASE("paint: every item of the file, with its options", "[paint]") {
    paint::File f;
    std::string err;
    REQUIRE(paint::parse(kSample, f, &err));
    REQUIRE(f.format == 1);
    REQUIRE(f.wear_seed == 42);
    REQUIRE(f.items.size() == 9);
    const auto& I = f.items;
    CHECK(I[0].kind == paint::Kind::kLine); CHECK(I[0].pts.size() == 2); CHECK(I[0].width == Approx(0.12f)); CHECK(I[0].wear == Approx(paint::kDefaultWear)); CHECK(I[0].order == 0); CHECK_FALSE(I[0].any);
    CHECK(I[1].dash_on == Approx(3.0f)); CHECK(I[1].dash_off == Approx(3.0f)); CHECK(I[1].wear == Approx(0.3f)); CHECK(I[1].order == 2);
    CHECK(I[2].kind == paint::Kind::kPolyline); CHECK(I[2].pts.size() == 3); CHECK(I[2].any); CHECK(I[2].colour.y == Approx(0.5f));
    CHECK(I[3].kind == paint::Kind::kFill); CHECK(I[3].pts.size() == 4); CHECK(I[3].order == 1);
    CHECK(I[4].kind == paint::Kind::kHatch); CHECK(I[4].spacing == Approx(1.2f)); CHECK(I[4].angle_deg == Approx(45.0f)); CHECK(I[4].wear == 0.0f);
    CHECK(I[5].kind == paint::Kind::kZebra); CHECK(I[5].length == Approx(7.0f)); CHECK(I[5].width == Approx(3.0f)); CHECK(I[5].stripe == Approx(0.5f));
    CHECK(I[6].kind == paint::Kind::kArrow); CHECK(I[6].sub == int(paint::Arrow::kLeft)); CHECK(I[6].length == Approx(5.0f));
    CHECK(I[7].kind == paint::Kind::kText); CHECK(I[7].text == "P 12-A./B"); CHECK(I[7].height == Approx(2.5f));
    CHECK(I[8].kind == paint::Kind::kSymbol); CHECK(I[8].sub == int(paint::Symbol::kWheelchair)); CHECK(I[8].size == Approx(1.5f)); CHECK(I[8].any); CHECK(I[8].wear == Approx(0.5f));
}

TEST_CASE("paint: the draw range - `range R`, and by the item's size without it", "[paint]") {
    paint::File f;
    std::string err;
    REQUIRE(paint::parse("vibe-paint 1\n"
                         "line 0 0 0 900 0 0 0.9 white\n"                                  // a runway's centre line
                         "line 0 0 0 5 0 0 0.1 white\n"                                    // a bay line
                         "line 0 0 0 5 0 0 0.1 white range 1800 order 2\n"                 // tagged, among the other options
                         "polyline 0.2 yellow range 60 n 2 0 0 0 4 0 0\n"                  // (before n)
                         "text 0 0 0 0 9 white range 3000 \"27\"\n"                        // (before the string)
                         "zebra 0 0 0 0 6 10 3 1 white\n"                                  // wide bars: past the near range
                         "line 0 0 0 5 0 0 0.1 white range 25000\n",                       // over kRangeMax: refused
                         f, &err) == false);
    CHECK(err.find("line 8") != std::string::npos);
    CHECK(err.find("range") != std::string::npos);
    auto bad = [&](const std::string& body) { err.clear(); return !paint::parse("vibe-paint 1\n" + body + "\n", f, &err); };
    CHECK(bad("line 0 0 0 1 0 0 0.1 white range"));
    CHECK(bad("line 0 0 0 1 0 0 0.1 white range 0"));
    CHECK(bad("line 0 0 0 1 0 0 0.1 white range -5"));
    REQUIRE(paint::parse("vibe-paint 1\n"
                         "line 0 0 0 900 0 0 0.9 white\n"
                         "line 0 0 0 5 0 0 0.1 white\n"
                         "line 0 0 0 5 0 0 0.1 white range 1800 order 2\n"
                         "polyline 0.2 yellow range 60 n 2 0 0 0 4 0 0\n"
                         "text 0 0 0 0 9 white range 3000 \"27\"\n"
                         "zebra 0 0 0 0 6 10 3 1 white\n", f, &err));
    REQUIRE(f.items.size() == 6);
    const auto& I = f.items;
    CHECK(paint::draw_range(I[0]) == Approx(1350.0f));                      // 1500 x 0.9 m
    CHECK(paint::draw_range(I[1]) == Approx(paint::kRangeMin));             // (thin: never under the old 320 m)
    CHECK(I[2].range == Approx(1800.0f)); CHECK(I[2].order == 2); CHECK(paint::draw_range(I[2]) == Approx(1800.0f));
    CHECK(paint::draw_range(I[3]) == Approx(60.0f));                        // (a tag may also draw it less far)
    CHECK(paint::draw_range(I[4]) == Approx(3000.0f));
    CHECK(paint::draw_range(I[5]) == Approx(paint::kRangeAutoMax));         // (by size: at most the near range)
    // the bake carries it to every box of the item
    std::vector<paint::Decal> D; std::vector<paint::Tile> T;
    paint::bake(f, D, T);
    for (const paint::Decal& d : D) {
        if (d.seq == 4) CHECK(d.range == Approx(3000.0f));
        if (d.seq == 0) { CHECK(d.range == Approx(1350.0f)); CHECK(d.feature == Approx(0.9f)); }
    }
}

TEST_CASE("paint: what the file refuses, by its line", "[paint]") {
    paint::File f;
    std::string err;
    auto bad = [&](const std::string& body) { err.clear(); return !paint::parse("vibe-paint 1\n" + body + "\n", f, &err); };
    CHECK_FALSE(paint::parse("line 0 0 0 1 0 0 0.1 white\n", f, &err));          // (no header)
    CHECK_FALSE(paint::parse("vibe-paint 2\n", f, &err));                         // (newer)
    CHECK(err.find("newer") != std::string::npos);
    CHECK(bad("line 0 0 0 1 0 0 0.1 mauve")); CHECK(err.find("line 2") != std::string::npos);
    CHECK(bad("line 0 0 0 1 0 0 -0.1 white"));
    CHECK(bad("line 0 0 0 1 0 0 0.1 white wear 2"));
    CHECK(bad("line 0 0 0 1 0 0 0.1 white glossy"));
    CHECK(bad("fill white dash 1 1 n 3 0 0 0 1 0 0 0 0 1"));                      // (no dashes on a fill)
    CHECK(bad("fill white n 2 0 0 0 1 0 0"));                                     // (too few corners)
    CHECK(bad("fill white n 3 0 0 0 1 0 0 0 0"));                                 // (a number short)
    CHECK(bad("hatch 0.5 0.4 30 white n 3 0 0 0 1 0 0 0 0 1"));                   // (spacing under the width)
    CHECK(bad("arrow 0 0 0 0 sideways 5 white"));
    CHECK(bad("symbol 0 0 0 0 1 unicorn white"));
    CHECK(bad("text 0 0 0 0 1 white \"A&B\""));
    CHECK(bad("text 0 0 0 0 1 white NOQUOTES"));
    CHECK(bad("text 0 0 0 0 1 white \"OPEN"));
    CHECK(bad("splat 0 0 0"));
    CHECK(bad("line 0 0 0 1 0 0 0.1 rgb 1 2 0"));
    // and what it takes: comments, blank lines, lower case letters, the options in any order
    REQUIRE(paint::parse("vibe-paint 1\n\n# nothing\nline 0 0 0 1 0 0 0.1 white order -3 surface any wear 0.2 # done\ntext 0 0 0 0 1 red order 1 \"bay 7\"\n", f, &err));
    REQUIRE(f.items.size() == 2);
    CHECK(f.items[0].order == -3); CHECK(f.items[0].any); CHECK(f.items[1].text == "BAY 7");
}

TEST_CASE("paint: the bake - stripes, dashes, zebras, tiles where the shapes are", "[paint]") {
    paint::File f;
    REQUIRE(paint::parse(kSample, f));
    std::vector<paint::Decal> D;
    std::vector<paint::Tile> T;
    paint::bake(f, D, T);
    // drawn by order, then the file's order: the yellow dashes (order 2) last, the fill (order 1) before them
    REQUIRE(!D.empty());
    for (size_t i = 1; i < D.size(); ++i) CHECK((D[i - 1].order < D[i].order || (D[i - 1].order == D[i].order && D[i - 1].seq <= D[i].seq)));
    CHECK(D.back().order == 2);
    // the first line: 5 m along +z, 0.12 wide, its middle between its ends
    const paint::Decal& L = D[0];
    CHECK(L.shape == paint::kShapeRect);
    CHECK(L.hu == Approx(2.5f)); CHECK(L.hv == Approx(0.06f)); CHECK(L.c.z == Approx(2.5f)); CHECK(std::abs(L.u.z) == Approx(1.0f));
    CHECK(L.colour.x < 0.92f);                         // (linear: sRGB 0.92 is 0.83)
    // the dashed line: on 3, off 3, from its first point
    const paint::Decal& Y = D.back();
    CHECK(Y.s.x == Approx(3.0f)); CHECK(Y.s.y == Approx(3.0f)); CHECK(Y.s.z == Approx(0.0f));
    // the polyline: two stripes, the second's dashes go on from the first's metres, each runs on past the joint
    int poly = 0;
    for (const paint::Decal& d : D) if (d.seq == 2) ++poly;
    CHECK(poly == 2);
    // the zebra: 7 m over the road, bars 0.5 + 0.5: seven bars, 0.25 m bare at either end
    for (const paint::Decal& d : D) if (d.seq == 5) { CHECK(d.hu == Approx(3.5f)); CHECK(d.hv == Approx(1.5f)); CHECK(d.s.x == Approx(0.5f)); CHECK(d.s.z == Approx(-0.25f)); }
    // the text: one box a letter (spaces none): "P 12-A./B" is 8 letters
    int letters = 0;
    for (const paint::Decal& d : D) if (d.seq == 7) { ++letters; CHECK(d.tile >= 0); CHECK(d.tile < paint::kGlyphTiles); }
    CHECK(letters == 8);
    // two polygons (the fill and the hatch): two tiles of the package's own
    REQUIRE(T.size() == 2);
    for (const paint::Decal& d : D) if (d.shape == paint::kShapeTile && d.seq == 3) {
        CHECK(d.tile == paint::kGlyphTiles);
        // the fill's box holds the 2 x 3 m rectangle with a little room round it; its middle is inside, a corner of the box not
        CHECK(d.hu > 1.0f); CHECK(d.hu < 1.2f); CHECK(d.hv > 1.5f); CHECK(d.hv < 1.8f);
        CHECK(paint::tile_distance(T[0], 0.5f, 0.5f) < -3.0f);
        CHECK(paint::tile_distance(T[0], 0.01f, 0.01f) > 1.0f);
    }
    for (const paint::Decal& d : D) if (d.seq == 4) { CHECK(d.s.z == Approx(1.2f)); CHECK(d.s.w == Approx(0.3f)); CHECK(glm::length(glm::vec2(d.s.x, d.s.y)) == Approx(1.0f)); }
}

// `anchor` (2026-12-12): a hatch's stripes are counted from that point, whatever the polygon's own box - the box's
// middle lies a whole number of spacings from the anchor across the stripes (the shader counts from the middle).
TEST_CASE("paint: a hatch's anchor - a stripe's middle passes through it", "[paint]") {
    paint::File f;
    REQUIRE(paint::parse("vibe-paint 1\nhatch 0.3 2.0 37.0 white anchor 3.7 -1.2 n 4  0 0 0  9 0 0.5  9.5 0 7  1 0 6\n"
                         "hatch 0.3 2.0 37.0 white n 4  0 0 0  9 0 0.5  9.5 0 7  1 0 6\n", f));
    REQUIRE(f.items.size() == 2);
    CHECK(f.items[0].has_anchor);
    CHECK_FALSE(f.items[1].has_anchor);
    std::vector<paint::Decal> D;
    std::vector<paint::Tile> T;
    paint::bake(f, D, T);
    REQUIRE(D.size() == 2);
    const float q = glm::dot(glm::vec2(D[0].c.x, D[0].c.z) - glm::vec2(3.7f, -1.2f), glm::vec2(D[0].s.x, D[0].s.y));
    CHECK(std::abs(q - 2.0f * std::round(q / 2.0f)) < 1e-3f);
    // the box only grew: it still holds the polygon
    CHECK(D[0].hu >= D[1].hu - 1e-4f);
    CHECK(D[0].hv >= D[1].hv - 1e-4f);
    CHECK(D[0].c.x - D[0].hu <= 0.0f);
    CHECK(D[0].c.x + D[0].hu >= 9.5f);
    CHECK(D[0].c.z - D[0].hv <= 0.0f);
    CHECK(D[0].c.z + D[0].hv >= 7.0f);
}

TEST_CASE("paint: the shared tiles - letters, arrows and symbols are where their boxes say", "[paint]") {
    const std::vector<paint::Tile>& G = paint::glyph_tiles();
    REQUIRE(G.size() <= size_t(paint::kGlyphTiles));
    REQUIRE(G.size() == 39 + 6 + 5);
    REQUIRE(paint::glyph_of(' ') < 0);
    REQUIRE(paint::glyph_of('a') == paint::glyph_of('A'));
    // every tile has paint and bare ground, and none touches its edge (the edge texels are outside)
    for (const paint::Tile& t : G) {
        int in = 0;
        for (uint8_t b : t.sdf) in += b > 128 ? 1 : 0;
        CHECK(in > 20); CHECK(in < paint::kTile * paint::kTile / 2);
        for (int k = 0; k < paint::kTile; ++k) {
            CHECK(t.sdf[size_t(k)] < 128); CHECK(t.sdf[size_t(paint::kTile - 1) * paint::kTile + size_t(k)] < 128);
            CHECK(t.sdf[size_t(k) * paint::kTile] < 128); CHECK(t.sdf[size_t(k) * paint::kTile + paint::kTile - 1] < 128);
        }
    }
    // 'I': its stem down the middle; '-': its bar across the middle, nothing over it
    const paint::Tile& I = G[size_t(paint::glyph_of('I'))];
    CHECK(paint::tile_distance(I, 0.5f, 0.5f) < 0.0f);
    CHECK(paint::tile_distance(I, 0.2f, 0.5f) > 0.0f);
    const paint::Tile& M = G[size_t(paint::glyph_of('-'))];
    CHECK(paint::tile_distance(M, 0.5f, 0.5f) < 0.0f);
    CHECK(paint::tile_distance(M, 0.5f, 0.2f) > 0.0f);
    // the arrow ahead: its point at the forward end (tile y small), its shaft at the back, bare beside the shaft
    const paint::Tile& A = G[size_t(paint::arrow_tile(paint::Arrow::kAhead))];
    CHECK(paint::tile_distance(A, 0.5f, 0.15f) < 0.0f);
    CHECK(paint::tile_distance(A, 0.5f, 0.85f) < 0.0f);
    CHECK(paint::tile_distance(A, 0.15f, 0.85f) > 0.0f);
}

TEST_CASE("paint: a package names its paint file - fetched with it, and its index goes stale when the paint changes", "[paint][package]") {
    namespace fs = std::filesystem;
    const fs::path dir = vibe::test::tmp_path("paint_pkg");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "pp");
    auto put = [](const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; };
    put(dir / "pp" / "place.pkg", "vibe-place 2\nid pp\nversion 1\nplaces a.places\nstream main m.mesh read 400 free 500\nlevel near draw main:*\npaint pp.paint\n");
    put(dir / "pp" / "a.places", "place pp\n  shape rect 0 0 50 50\n");
    put(dir / "pp" / "m.mesh", "\n");
    put(dir / "pp" / "pp.paint", "vibe-paint 1\nline 0 0 0 1 0 0 0.1 white\n");
    place_package::Package p;
    std::string err;
    {
        std::ifstream in(dir / "pp" / "place.pkg", std::ios::binary);
        const std::string m((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        REQUIRE(place_package::parse(m, p, &err));
    }
    CHECK(p.file_of("paint") == "pp.paint");
    bool named = false;
    for (const std::string& n : p.named_files()) named = named || n == "pp.paint";
    CHECK(named);
    // the packed index: fresh, then the paint changes in as many bytes - stale
    const std::string d = dir.generic_string(), file = (dir / place_package::kIndexFile).generic_string();
    size_t n = 0;
    REQUIRE(place_package::write_index(d, &n, &err));
    std::vector<place_package::Record> recs;
    REQUIRE(place_package::read_index(file, d, recs, &err));
    REQUIRE(place_package::index_fresh(d, recs, &err));
    put(dir / "pp" / "pp.paint", "vibe-paint 1\nline 0 0 0 2 0 0 0.1 white\n");
    CHECK_FALSE(place_package::index_fresh(d, recs, &err));
    CHECK(err.find("paint") != std::string::npos);
    fs::remove_all(dir, ec);
}
