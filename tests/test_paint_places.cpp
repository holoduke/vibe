// THE PLACES' PAINT FILES (2026-12-11; engine/paint.h, docs/ARCHITECTURE.md "Painted markings"). Every place package
// whose manifest names a paint file (`paint <file>`) ships one the engine's parser takes whole - one mistake and the
// game refuses the file and the place has no markings at all - and whose polygons (fill, hatch) fit the atlas.
#include <catch2/catch_test_macros.hpp>

#include "engine/paint.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

TEST_CASE("paint: every place package's paint file parses whole and bakes", "[paint]") {
    namespace fs = std::filesystem;
    int files = 0;
    for (const auto& dir : fs::directory_iterator("assets/places")) {
        if (!dir.is_directory()) continue;
        std::ifstream m(dir.path() / "place.pkg");
        std::string line;
        while (std::getline(m, line)) {
            if (line.rfind("paint ", 0) != 0) continue;
            std::string name = line.substr(6);
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            const fs::path p = dir.path() / name;
            INFO(p.string());
            std::ifstream f(p, std::ios::binary);
            REQUIRE(f.good());
            std::stringstream ss; ss << f.rdbuf();
            paint::File pf;
            std::string err;
            if (!paint::parse(ss.str(), pf, &err)) FAIL(p.string() << ": " << err);
            CHECK(!pf.items.empty());
            int polys = 0;
            for (const paint::Item& it : pf.items) polys += (it.kind == paint::Kind::kFill || it.kind == paint::Kind::kHatch) ? 1 : 0;
            CHECK(polys <= 64);      // (one atlas layer: render/paint.cpp)
            std::vector<paint::Decal> boxes; std::vector<paint::Tile> tiles;
            paint::bake(pf, boxes, tiles);
            CHECK(boxes.size() >= pf.items.size());
            CHECK(int(tiles.size()) == polys);
            ++files;
        }
    }
    CHECK(files >= 6);      // (the tow yard, the airfield, the hospital, the power station, the castle car park, the shopping centre)
}

// THE SHOPPING CENTRE (2026-12-11, agent "mall5"; tools/mall/make_mall.py writes mall.paint with the model): its markings
// are paint - what the car park and its roads need is in the file, and no model of the package still carries a
// white or blue line as triangles (`line`, `line_b`; `line_y` stays: the studded strips at dropped kerbs and the dock
// doors' yellow edges are things, not paint).
TEST_CASE("paint: the shopping centre's markings are paint, in no model", "[paint]") {
    const std::string dir = "assets/places/mall/";
    std::ifstream f(dir + "mall.paint", std::ios::binary);
    REQUIRE(f.good());
    std::stringstream ss; ss << f.rdbuf();
    paint::File pf; std::string err;
    if (!paint::parse(ss.str(), pf, &err)) FAIL(err);
    int lines = 0, zebras = 0, arrows = 0, chairs = 0, polys = 0;
    for (const paint::Item& it : pf.items) {
        lines += it.kind == paint::Kind::kLine || it.kind == paint::Kind::kPolyline;
        zebras += it.kind == paint::Kind::kZebra;
        arrows += it.kind == paint::Kind::kArrow;
        chairs += it.kind == paint::Kind::kSymbol && it.sub == int(paint::Symbol::kWheelchair);
        polys += it.kind == paint::Kind::kFill || it.kind == paint::Kind::kHatch;
        if (it.kind == paint::Kind::kZebra) { CHECK(it.stripe == 0.5f); CHECK(it.length >= 3.0f); CHECK(it.width >= 2.0f); }
    }
    CHECK(lines >= 300);      // (312 bay lines, the stop and give-way lines, the walkway's edges)
    CHECK(zebras == 13);      // (five over the walkway's aisles, the doors, the west gate; the two roads' mouths, the main gate, the highway's north arm, the depot's arm, the bus stop)
    CHECK(arrows >= 24);      // (a pair in every half aisle twice over, the roads')
    CHECK(chairs >= 4);       // (the blue bays by the doors)
    CHECK(polys == 5);        // (the walkway's four hatched stretches, the dock's hatch)
    for (const char* name : { "mall.mesh", "mall_far.mesh" }) {
        std::ifstream m(dir + name);
        REQUIRE(m.good());
        std::string line;
        while (std::getline(m, line)) {
            if (line.rfind("mesh ", 0) != 0) continue;
            INFO(name << ": " << line);
            const size_t dot = line.find('.');
            const std::string mat = dot == std::string::npos ? std::string() : line.substr(dot + 1, line.find_first_of("@ ", dot) - dot - 1);
            CHECK(mat != "line");
            CHECK(mat != "line_b");
        }
    }
}
