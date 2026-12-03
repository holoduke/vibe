// Blood as a fluid on the ground (engine/blood_fluid.h): the height-field flow keeps its volume, stays
// stable at any frame time, pools on a level floor with a finite edge, runs downhill, gathers in
// hollows, soaks and dries; the store wakes, sleeps and gives up grids.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "engine/blood_fluid.h"

using namespace vibe;
using namespace vibe::blood_fluid;
using Catch::Approx;

namespace {
Grid make(const std::function<float(float, float)>& f, float porosity = 0.0f) {
    Grid g;
    g.init(glm::vec3(10.0f, 5.0f, 20.0f), f, porosity);
    return g;
}
double books(const Grid& g) { return g.volume() + g.soaked + g.dried + g.lost; }
struct Shape { double area = 0.0, cx = 0.0, cz = 0.0, deepest = 0.0; int wet = 0; bool bad = false; };
Shape shape(const Grid& g) {
    Shape s; double m = 0.0;
    for (int z = 0; z < kN; ++z)
        for (int x = 0; x < kN; ++x) {
            const float d = g.h[size_t(Grid::at(x, z))];
            if (!(d >= 0.0f) || !std::isfinite(d)) s.bad = true;
            if (d > kFilm * 1.5f) { ++s.wet; s.cx += double(d) * x; s.cz += double(d) * z; m += d; }
            s.deepest = std::max(s.deepest, double(d));
        }
    s.area = s.wet * double(kCell) * double(kCell);
    if (m > 0.0) { s.cx /= m; s.cz /= m; }
    return s;
}
const float kMid = 0.5f * kSize;
}  // namespace

TEST_CASE("blood fluid: what goes in is in the grid, soaked, dried or over the edge - nothing else", "[bloodfluid]") {
    for (float porosity : { 0.0f, 0.4f, 1.0f }) {
        Grid g = make([](float x, float z) { return 5.0f + 0.03f * x + 0.01f * std::sin(z * 4.0f); }, porosity);
        for (int i = 0; i < 900; ++i) {
            if (i < 300 && i % 3 == 0) g.add(g.origin.x + kMid + 0.3f, g.origin.z + kMid, 2.0e-6f, 0.03f);      // 200 ml over 5 s
            g.step(1.0f / 60.0f);
            REQUIRE_FALSE(shape(g).bad);
        }
        CHECK(g.injected == Approx(2.0e-4).epsilon(0.001));
        CHECK(books(g) == Approx(g.injected).epsilon(0.002));
        if (porosity == 0.0f) CHECK(g.soaked == 0.0);
        else CHECK(g.soaked > 0.0);
    }
}

TEST_CASE("blood fluid: stable at any frame time, never negative, never deeper than what was poured", "[bloodfluid]") {
    for (float dt : { 1.0f / 240.0f, 1.0f / 60.0f, 1.0f / 20.0f, 0.1f, 0.25f }) {
        Grid g = make([](float, float) { return 5.0f; });
        g.add(g.origin.x + kMid, g.origin.z + kMid, 3.0e-4f, 0.05f);          // 300 ml at once in a hand's width
        const double first = shape(g).deepest;
        double deepest = first;
        for (float t = 0.0f; t < 20.0f; t += dt) {
            g.step(dt);
            const Shape s = shape(g);
            REQUIRE_FALSE(s.bad);
            REQUIRE(s.deepest <= deepest + 1e-6);       // (it only spreads: no cell rises above the highest there was)
            deepest = std::max(s.deepest, 0.0);
        }
        CHECK(deepest < 0.5 * first);
        CHECK(books(g) == Approx(g.injected).epsilon(0.002));
    }
}

TEST_CASE("blood fluid: on a level floor a pool - round, a few millimetres deep, with an edge that stops", "[bloodfluid]") {
    Grid g = make([](float, float) { return 5.0f; });
    for (int i = 0; i < 60 * 40; ++i) {
        if (i < 600) g.add(g.origin.x + kMid, g.origin.z + kMid, 5.0e-7f, 0.03f);      // 300 ml over 10 s
        g.step(1.0f / 60.0f);
    }
    const Shape s = shape(g);
    CHECK(s.cx == Approx(kN / 2 - 0.5).margin(0.6));
    CHECK(s.cz == Approx(kN / 2 - 0.5).margin(0.6));
    CHECK(s.area > 0.05);                               // more than a hand's width ...
    CHECK(s.area < 0.35);                               // ... and it has not run over the whole grid (8.3 m2)
    CHECK(s.deepest > 0.0008);
    CHECK(s.deepest < 0.006);
    CHECK(g.lost == 0.0);
    // round: as wide as it is long, and the same to both sides
    int xa = kN, xb = -1, za = kN, zb = -1;
    for (int z = 0; z < kN; ++z) for (int x = 0; x < kN; ++x) if (g.h[size_t(Grid::at(x, z))] > kFilm * 1.5f) { xa = std::min(xa, x); xb = std::max(xb, x); za = std::min(za, z); zb = std::max(zb, z); }
    CHECK(std::abs((xb - xa) - (zb - za)) <= 1);
    // it has stopped: another ten seconds wet no new cell
    const int wet = s.wet;
    for (int i = 0; i < 600; ++i) g.step(1.0f / 60.0f);
    CHECK(shape(g).wet <= wet + 4);
}

TEST_CASE("blood fluid: down a slope it runs, and leaves a film where it went", "[bloodfluid]") {
    // 8 % down towards +x
    Grid g = make([](float x, float) { return 5.0f - 0.08f * x; });
    const float sx = g.origin.x + 0.6f, sz = g.origin.z + kMid;
    for (int i = 0; i < 60 * 25; ++i) {
        if (i < 300) g.add(sx, sz, 5.0e-7f, 0.03f);     // 150 ml
        g.step(1.0f / 60.0f);
    }
    const Shape s = shape(g);
    const double src_cell = (sx - g.origin.x) / kCell;
    CHECK(s.cx > src_cell + 8.0);                       // its weight is well downhill of where it fell
    CHECK(std::abs(s.cz - (kN / 2 - 0.5)) < 3.0);       // straight down, not sideways
    // nothing ran uphill beyond the splash itself
    for (int z = 0; z < kN; ++z) CHECK(g.stain[size_t(Grid::at(int(src_cell) - 6, z))] == 0.0f);
    // the trail: stained from the source on down
    CHECK(g.stain[size_t(Grid::at(int(src_cell) + 5, kN / 2))] > 0.0f);
    CHECK(books(g) == Approx(g.injected).epsilon(0.002));
}

TEST_CASE("blood fluid: it gathers in a hollow and stands level there", "[bloodfluid]") {
    // a shallow dish 0.5 m off the middle: 2 cm deep, 0.5 m across; the floor falls gently towards it
    Grid g = make([](float x, float z) {
        const float dx = x - (10.0f + 0.5f), dz = z - 20.0f;
        const float r2 = (dx * dx + dz * dz) / (0.25f * 0.25f);
        return 5.0f - 0.03f * (x - 10.0f) - 0.02f * std::max(0.0f, 1.0f - r2);
    });
    for (int i = 0; i < 60 * 40; ++i) {
        if (i < 600) g.add(10.0f - 0.4f, 20.0f, 5.0e-7f, 0.03f);     // 300 ml uphill of it
        g.step(1.0f / 60.0f);
    }
    // the deepest cell is in the dish, and the liquid's surface across the dish is level within half a millimetre
    int bx = 0, bz = 0; float best = 0.0f;
    for (int z = 0; z < kN; ++z) for (int x = 0; x < kN; ++x) if (g.h[size_t(Grid::at(x, z))] > best) { best = g.h[size_t(Grid::at(x, z))]; bx = x; bz = z; }
    const float wx = g.origin.x + (float(bx) + 0.5f) * kCell, wz = g.origin.z + (float(bz) + 0.5f) * kCell;
    CHECK(std::hypot(wx - 10.5f, wz - 20.0f) < 0.15f);
    CHECK(best > 0.004f);
    float lo = 1e9f, hi = -1e9f;
    for (int z = 0; z < kN; ++z) for (int x = 0; x < kN; ++x) {
        const size_t i = size_t(Grid::at(x, z));
        if (g.h[i] > 0.002f) { lo = std::min(lo, g.floor[i] + g.h[i]); hi = std::max(hi, g.floor[i] + g.h[i]); }
    }
    CHECK(hi - lo < 0.0012f);
}

TEST_CASE("blood fluid: the ground drinks it by its porosity; what is left dries and the grid sleeps", "[bloodfluid]") {
    Store st;
    const auto level = [](float, float) { return 5.0f; };
    Grid& g = st.grid_for(glm::vec3(10.0f, 5.0f, 20.0f), level, 1.0f);
    g.add(10.0f, 20.0f, 1.0e-4f, 0.05f);
    for (int i = 0; i < 60 * 30; ++i) st.step(1.0f / 60.0f);
    CHECK(st.grids[0].soaked > 0.3 * st.grids[0].injected);
    for (int i = 0; i < 60 * 400 && !st.grids[0].asleep; ++i) st.step(1.0f / 60.0f);
    CHECK(st.grids[0].asleep);
    CHECK(st.grids[0].volume() < 1.0e-7);
    CHECK(books(st.grids[0]) == Approx(st.grids[0].injected).epsilon(0.002));
    // the stain stays, dry
    const size_t mid = size_t(Grid::at(kN / 2, kN / 2));
    CHECK(st.grids[0].stain[mid] > 0.0f);
    CHECK(st.grids[0].dry[mid] == 1.0f);
    CHECK(st.step(1.0f / 60.0f) == 0);                  // asleep: not stepped
    // a new drop in it wakes it - the same grid, not a new one
    Grid& again = st.grid_for(glm::vec3(10.3f, 5.02f, 20.1f), level, 1.0f);
    CHECK(&again == &st.grids[0]);
    again.add(10.3f, 20.1f, 1.0e-5f, 0.02f);
    CHECK_FALSE(st.grids[0].asleep);
    CHECK(st.step(1.0f / 60.0f) == 1);
}

TEST_CASE("blood fluid: the store keeps so many grids; a full one gives up a sleeping grid first, and says so", "[bloodfluid]") {
    Store st; st.max_grids = 3;
    int dropped = 0; uint32_t dropped_id = 99;
    st.on_drop = [&](const Grid& g) { ++dropped; dropped_id = g.id; };
    const auto level = [](float, float) { return 0.0f; };
    for (int i = 0; i < 3; ++i) st.grid_for(glm::vec3(10.0f * float(i), 0.0f, 0.0f), level, 0.0f).add(10.0f * float(i), 0.0f, 1e-5f, 0.03f);
    CHECK(st.grids.size() == 3);
    CHECK(dropped == 0);
    // ids are the texture layers: all different, all under the limit
    CHECK(st.grids[0].id != st.grids[1].id); CHECK(st.grids[1].id != st.grids[2].id); CHECK(st.grids[0].id != st.grids[2].id);
    for (const Grid& g : st.grids) CHECK(g.id < 3);
    st.grids[1].asleep = true;
    const uint32_t id1 = st.grids[1].id;
    Grid& g = st.grid_for(glm::vec3(100.0f, 0.0f, 0.0f), level, 0.0f);
    CHECK(dropped == 1);
    CHECK(dropped_id == id1);
    CHECK(g.id == id1);                                 // its layer is used again
    CHECK(st.grids.size() == 3);
    // a floor above or below (another storey) is another grid
    Grid* up = st.find(100.0f, 3.0f, 0.0f);
    CHECK(up == nullptr);
    CHECK(st.find(100.0f, 0.05f, 0.0f) == &g);
    // a point near a grid's rim is not taken by it (the pool would run off its edge)
    CHECK(st.find(100.0f + 0.5f * kSize - 0.1f, 0.0f, 0.0f) == nullptr);
}

TEST_CASE("blood fluid: a calm grid costs an eighth of the steps; a pool that stands is calm", "[bloodfluid]") {
    Store st;
    const auto dish = [](float x, float z) { const float dx = x - 10.0f, dz = z - 20.0f; return 5.0f + 0.2f * (dx * dx + dz * dz); };
    Grid& g = st.grid_for(glm::vec3(10.0f, 5.0f, 20.0f), dish, 0.0f);
    g.add(10.0f, 20.0f, 2.0e-4f, 0.05f);
    for (int i = 0; i < 60 * 30; ++i) st.step(1.0f / 60.0f);
    int stepped = 0;
    for (int i = 0; i < 80; ++i) stepped += st.step(1.0f / 60.0f);
    CHECK(stepped == 10);
    // ... and the time is not lost: it ages and dries on
    CHECK(st.grids[0].age == Approx(31.33f).margin(0.2f));
}
