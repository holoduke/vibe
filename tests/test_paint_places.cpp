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
    CHECK(files >= 5);      // (the tow yard, the airfield, the hospital, the power station, the castle car park)
}
