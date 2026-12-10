// The places' index (engine/place_index.h): which place packages are within reach of a point, through the planet's
// sectors - the same answer as walking the whole list, from any chart, with a handful of records looked at. And the
// level's ground shapes for the shader (places::Registry::fill_gpu_grid): every place of a level of thousands is in the
// shader's cells, a few a cell.
#include "engine/place_index.h"
#include "engine/place_package.h"
#include "engine/world_places.h"
#include "engine/place_roads.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace vibe;

namespace {
uint32_t rnd(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
float rnd01(uint32_t& s) { return float(rnd(s) & 0xFFFFFFu) / 16777216.0f; }
float box_dist(const glm::vec4& b, float x, float z) {
    const float dx = std::max(std::max(b.x - x, x - b.z), 0.0f), dz = std::max(std::max(b.y - z, z - b.w), 0.0f);
    return std::sqrt(dx * dx + dz * dz);
}
}  // namespace

TEST_CASE("place index: the records within reach are the ones a walk of the whole list finds", "[package][placeindex]") {
    place_index::Index I;
    uint32_t s = 12345u;
    const int n = 5000;
    for (int i = 0; i < n; ++i) {
        const float x = (rnd01(s) - 0.5f) * 20000.0f, z = (rnd01(s) - 0.5f) * 20000.0f, hx = 20.0f + rnd01(s) * 80.0f, hz = 20.0f + rnd01(s) * 80.0f;
        I.add({ "p" + std::to_string(i), glm::vec4(x - hx, z - hz, x + hx, z + hz), 300.0f + rnd01(s) * 2700.0f, i });
    }
    REQUIRE(I.size() == size_t(n));
    // (a sector lists only what can reach it: far fewer than the level holds)
    REQUIRE(I.largest_cell() < size_t(n) / 2);
    const globe::Chart home;
    size_t found = 0, looked = 0;
    for (int q = 0; q < 400; ++q) {
        const float x = (rnd01(s) - 0.5f) * 21000.0f, z = (rnd01(s) - 0.5f) * 21000.0f;
        std::vector<uint32_t> got;
        I.within(home, double(x), double(z), got);
        std::vector<uint32_t> want;
        for (uint32_t k = 0; k < I.size(); ++k) {
            const place_index::Entry& e = I.at(k);
            const float d = box_dist(e.box, x, z);
            // (the home coordinates the index works with went to the planet and back: a point within a millimetre of
            //  a reach's end may fall either way)
            if (std::abs(d - (e.reach + place_index::kSlack)) < 0.01f) { if (std::find(got.begin(), got.end(), k) != got.end()) want.push_back(k); continue; }
            if (d <= e.reach + place_index::kSlack) want.push_back(k);
        }
        REQUIRE(got == want);
        found += got.size(); looked += got.size();
    }
    REQUIRE(found > 400);       // (the test asked where there was something to find)
    // nothing at all where no record reaches
    std::vector<uint32_t> none;
    I.within(home, 400000.0, 0.0, none);
    REQUIRE(none.empty());
}

TEST_CASE("place index: the same answer from another chart", "[package][placeindex]") {
    place_index::Index I;
    I.add({ "a", glm::vec4(5000.0f, 2000.0f, 5100.0f, 2100.0f), 900.0f, 0 });
    I.add({ "b", glm::vec4(-3000.0f, -3000.0f, -2900.0f, -2900.0f), 500.0f, 1 });
    const globe::Chart home;
    // a near chart taken up 5.6 km east of home: the same ground, other numbers
    const globe::Chart nc = globe::near_chart(home, 5600.0, 2050.0);
    REQUIRE_FALSE(nc.home);
    const glm::dvec2 in_nc = globe::to_chart(nc, globe::to_planet(home, 5600.0, 2050.0));
    std::vector<uint32_t> h, c;
    I.within(home, 5600.0, 2050.0, h);
    I.within(nc, in_nc.x, in_nc.y, c);
    REQUIRE(h == std::vector<uint32_t>{ 0u });
    REQUIRE(c == h);
    h.clear(); c.clear();
    const glm::dvec2 far_nc = globe::to_chart(nc, globe::to_planet(home, 7000.0, 2050.0));
    I.within(home, 7000.0, 2050.0, h);
    I.within(nc, far_nc.x, far_nc.y, c);
    REQUIRE(h.empty()); REQUIRE(c.empty());
}

TEST_CASE("place index: a level of thousands has its ground shapes in the shader's cells, a few a cell", "[package][placeindex]") {
    std::string text;
    uint32_t s = 777u;
    const int n = 5000;
    char line[200];
    for (int i = 0; i < n; ++i) {
        const float x = (rnd01(s) - 0.5f) * 40000.0f, z = (rnd01(s) - 0.5f) * 40000.0f;
        std::snprintf(line, sizeof(line), "place p%d\n  shape rect %.1f %.1f %.1f %.1f\n  ground sink 0.5 feather -2 -1\n", i, double(x - 30.0f), double(z - 30.0f), double(x + 30.0f), double(z + 30.0f));
        text += line;
    }
    places::Registry R;
    std::string err;
    REQUIRE(R.parse(text, &err));
    REQUIRE(R.stamps().size() == size_t(n));
    size_t most_fine = 0, most_coarse = 0;
    for (int q = 0; q < 12; ++q) {
        const glm::vec2 cam((rnd01(s) - 0.5f) * 30000.0f, (rnd01(s) - 0.5f) * 30000.0f);
        places::GpuGround G;
        R.fill_gpu_grid(G, cam, 262144);            // (ground_shapes.cpp kMaxV: what the game's buffer holds)
        REQUIRE(G.left_out == 0); REQUIRE(G.dropped == 0);
        int near = 0;
        // EVERY place has its ground on the GPU, not the nearest 40: at its middle, and the land beside it
        for (int i = 0; i < n; ++i) {
            const glm::vec4 b = R.stamps()[size_t(i)].box;
            const float x = 0.5f * (b.x + b.z), z = 0.5f * (b.y + b.w);
            INFO("camera " << cam.x << " " << cam.y << " shape " << i);
            // (the 512 m cells reach 26 km and more from the camera on every side; a place beyond that is the land's)
            if (std::abs(x - cam.x) < 26000.0f && std::abs(z - cam.y) < 26000.0f) { REQUIRE(std::abs(R.ground_gpu(G, 10.0f, x, z) - R.ground(10.0f, x, z)) < 1e-4f); REQUIRE(R.ground_gpu(G, 10.0f, x, z) < 9.6f); ++near; }
        }
        REQUIRE(G.shapes >= near); REQUIRE(near > 3000);
        const size_t cells = size_t(places::kGgWin) * places::kGgWin;
        for (size_t c = 0; c < cells; ++c) { most_fine = std::max(most_fine, size_t(G.cell[c] & 255u)); most_coarse = std::max(most_coarse, size_t(G.cell[cells + c] & 255u)); }
    }
    // THE COST OF A HEIGHT IS ITS CELL'S SHAPES: 5 000 places at this density (12 a square kilometre) are a handful in a
    // 64 m cell near the camera, a dozen or two in a far 512 m cell - not 5 000, and not the 40 of the list before
    INFO("most shapes in a cell: " << most_fine << " (64 m), " << most_coarse << " (512 m)");
    REQUIRE(most_fine <= 6);
    REQUIRE(most_coarse <= 32);
    // the ground itself is every shape's
    const glm::vec4 b = R.stamps()[1234].box;
    REQUIRE(std::abs(R.ground(10.0f, 0.5f * (b.x + b.z), 0.5f * (b.y + b.w)) - 9.5f) < 1e-4f);
}

TEST_CASE("place index: a package with `model` lines is streamed as one level; the bench's spots", "[package][placeindex]") {
    place_package::Package p;
    std::string err;
    REQUIRE(place_package::parse("vibe-place 1\nid demo\nversion 1\nmodel a.mesh\nmodel b.mesh\ncol c.col\n", p, &err));
    REQUIRE(p.streamed()); REQUIRE(p.implicit);
    REQUIRE(p.streams.size() == 2); REQUIRE(p.levels.size() == 1);
    REQUIRE(p.streams[1].file == "b.mesh"); REQUIRE(p.streams[0].read == place_package::kModelRead); REQUIRE(p.streams[0].free_m == place_package::kModelFree);
    REQUIRE(p.levels[0].draw.size() == 2); REQUIRE(p.levels[0].draw[0].set == "*");
    REQUIRE(p.is_model("a.mesh")); REQUIRE_FALSE(p.is_model("c.col"));
    // (no hook set in a test run: no made-up packages; their spots are the same for everyone who asks)
    REQUIRE(place_index::bench_count() == 0);
    for (int i = 0; i < 200; ++i) {
        const glm::vec2 a = place_index::bench_spot(i), b = place_index::bench_spot(i);
        REQUIRE(a == b);
        REQUIRE(std::abs(a.x) <= 30000.0f); REQUIRE(std::abs(a.y) <= 30000.0f);
    }
    REQUIRE(place_index::bench_spot(1) != place_index::bench_spot(2));
}

// THE PACKED INDEX (step F): one file with every package's record; what it gives back is what the manifests give.
#include <filesystem>
#include <fstream>
#include <sstream>

TEST_CASE("place index: a folder's packed index gives the records its manifests give, texts and all", "[package][placeindex][packed]") {
    namespace fs = std::filesystem;
    const fs::path dir = vibe::test::tmp_path("packed_index");      // (this process's own: test_tmp.h)
    std::error_code ec;
    fs::remove_all(dir, ec);
    for (int i = 0; i < 3; ++i) {
        const std::string id = "pk" + std::to_string(i);
        fs::create_directories(dir / id);
        std::ofstream(dir / id / "place.pkg", std::ios::binary) << "vibe-place 2\nid " << id << "\nversion " << (i + 1) << "\nplaces a.places\n" << (i == 1 ? "roads a.roads\nbox plot -40 -30 50 60\n" : "")
            << "stream far f.mesh read 3000 free " << (3500 + 100 * i) << "\nstream main m.mesh read 400 free 500\nlevel near in 300 out 350 draw main:*\nlevel far draw far:*\n";
        std::ofstream(dir / id / "a.places", std::ios::binary) << "# the place of " << id << "\nplace " << id << "\n  shape rect " << 100 * i << " 0 " << 100 * i + 50 << " 50\n  at " << 100 * i << " 7 0\n  ground flat 7 blend 5\n";
        if (i == 1) std::ofstream(dir / id / "a.roads", std::ios::binary) << "road access\n  leave 1 2\n  arrive 3 4 5\n";
        std::ofstream(dir / id / "f.mesh") << "\n"; std::ofstream(dir / id / "m.mesh") << "\n";
    }
    size_t n = 0;
    std::string err;
    REQUIRE(place_package::write_index(dir.generic_string(), &n, &err));
    REQUIRE(n == 3);
    std::vector<place_package::Record> recs;
    REQUIRE(place_package::read_index((dir / place_package::kIndexFile).generic_string(), dir.generic_string(), recs, &err));
    REQUIRE(recs.size() == 3);
    for (int i = 0; i < 3; ++i) {
        place_package::Record m;
        REQUIRE(place_package::make_record((dir / ("pk" + std::to_string(i))).generic_string(), m, &err));
        const place_package::Record& r = recs[size_t(i)];
        REQUIRE(r.id == m.id); REQUIRE(r.version == i + 1); REQUIRE(r.root == m.root);
        REQUIRE(r.reach == float(3500 + 100 * i));
        REQUIRE(r.has_box == (i == 1));
        if (i == 1) { REQUIRE(r.box == glm::vec4(-40.0f, -30.0f, 50.0f, 60.0f)); REQUIRE(r.roads_text == m.roads_text); REQUIRE(r.roads_text.find("arrive 3 4 5") != std::string::npos); }
        else REQUIRE(r.roads_text.empty());
        REQUIRE(r.places_text == m.places_text);
        // (the text is the file's own bytes: it parses as the file does)
        places::Registry R;
        REQUIRE(R.parse(r.places_text, &err));
        REQUIRE(R.find(r.id) != nullptr);
    }
    // a file cut short, or of another format, is refused whole
    const std::string whole = [&] { std::ifstream in(dir / place_package::kIndexFile, std::ios::binary); std::stringstream ss; ss << in.rdbuf(); return ss.str(); }();
    std::ofstream(dir / "cut.index", std::ios::binary) << whole.substr(0, whole.size() - 40);
    REQUIRE_FALSE(place_package::read_index((dir / "cut.index").generic_string(), dir.generic_string(), recs, &err));
    std::ofstream(dir / "other.index", std::ios::binary) << "vibe-place-index 99\n";
    REQUIRE_FALSE(place_package::read_index((dir / "other.index").generic_string(), dir.generic_string(), recs, &err));
    // (review 2026-12-10) a record whose folder name leads out of the places folder, or whose lengths wrap, is refused
    // (a remote's index is read from the network: engine/place_fetch.h)
    const std::string head = "vibe-place-index " + std::to_string(place_package::kIndexFormat) + "\n";
    std::ofstream(dir / "out.index", std::ios::binary) << head << "package evil 1 .. 100.000 0 0.000 0.000 0.000 0.000 0 0 0 0000000000000000 - -\n\n\n";
    REQUIRE_FALSE(place_package::read_index((dir / "out.index").generic_string(), dir.generic_string(), recs, &err));
    std::ofstream(dir / "wrap.index", std::ios::binary) << head << "package evil 1 evil 100.000 0 0.000 0.000 0.000 0.000 0 18446744073709551615 5 0000000000000000 - -\n\n\n";
    REQUIRE_FALSE(place_package::read_index((dir / "wrap.index").generic_string(), dir.generic_string(), recs, &err));
    std::ofstream(dir / "fine.index", std::ios::binary) << head << "package fine 1 fine 100.000 0 0.000 0.000 0.000 0.000 0 0 0 0000000000000000 - -\n\n\n";
    REQUIRE(place_package::read_index((dir / "fine.index").generic_string(), dir.generic_string(), recs, &err));
    fs::remove_all(dir, ec);
}

TEST_CASE("place index: every shipped package gives a record - a reach, its blocks, its roads", "[package][placeindex][packed]") {
    int with_places = 0, with_roads = 0;
    for (const std::string& folder : place_package::folders(VIBE_SOURCE_DIR "/assets/places")) {
        place_package::Record r;
        std::string err;
        INFO(folder);
        REQUIRE(place_package::make_record(folder, r, &err));
        REQUIRE(r.reach > 0.0f);
        with_places += r.places_text.empty() ? 0 : 1;
        with_roads += r.roads_text.empty() ? 0 : 1;
        if (!r.roads_text.empty()) { std::vector<place_roads::AccessRoad> roads; REQUIRE(place_roads::parse(r.roads_text, roads, &err)); REQUIRE(!roads.empty()); }
    }
    REQUIRE(with_places >= 8);      // (all but the service station's detail, whose place is the level's own)
    REQUIRE(with_roads >= 5);       // (the shopping centre's, Shoreside's, the depot's, the quarry's, the power station's)
}
