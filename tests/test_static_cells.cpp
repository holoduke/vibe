// Static colliders streamed by cell: the arithmetic (src/engine/static_cells.h).
#include "engine/static_cells.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace vibe::static_cells;

TEST_CASE("static cells: keys round-trip, negative cells included", "[static_cells]") {
    for (int x : { -70000, -1, 0, 1, 12345 })
        for (int z : { -90000, -1, 0, 7, 65535 }) {
            const int64_t k = key_of(x, z);
            REQUIRE(key_x(k) == x);
            REQUIRE(key_z(k) == z);
        }
    REQUIRE(key_of(-1, 0) != key_of(0, -1));
    REQUIRE(cell_of(-0.01f, 128.0f) == -1);
    REQUIRE(cell_of(0.0f, 128.0f) == 0);
    REQUIRE(cell_of(127.99f, 128.0f) == 0);
    REQUIRE(cell_of(128.0f, 128.0f) == 1);
}

TEST_CASE("static cells: distance to a cell's square", "[static_cells]") {
    REQUIRE(dist_to_cell(64.0f, 64.0f, 0, 0, 128.0f) == 0.0f);          // inside
    REQUIRE(dist_to_cell(-10.0f, 64.0f, 0, 0, 128.0f) == Catch::Approx(10.0f));
    REQUIRE(dist_to_cell(131.0f, 132.0f, 0, 0, 128.0f) == Catch::Approx(5.0f));   // corner: 3-4-5
    REQUIRE(dist_to_cell(64.0f, -300.0f, 0, -2, 128.0f) == Catch::Approx(44.0f));
}

TEST_CASE("static cells: need by distance, strongest wins, hysteresis keeps", "[static_cells]") {
    std::unordered_map<int64_t, CellNeed> out;
    const Centre c{ 64.0f, 64.0f, 200.0f, 50.0f };      // in the middle of cell (0, 0)
    needs(&c, 1, 128.0f, 64.0f, out);
    REQUIRE(out[key_of(0, 0)].need == kUrgent);
    REQUIRE(out[key_of(1, 0)].need == kWant);             // 64 m away: over the urgent 50
    REQUIRE(out[key_of(1, 0)].dist == Catch::Approx(64.0f));
    REQUIRE(out[key_of(2, 0)].need == kWant);             // 192 m
    REQUIRE(out.count(key_of(3, 0)) == 0);                // 320 m: past want + hysteresis (264)
}

TEST_CASE("static cells: keep band and nothing beyond it", "[static_cells]") {
    std::unordered_map<int64_t, CellNeed> out;
    const Centre c{ 0.0f, 64.0f, 100.0f, 10.0f };        // on the line between cells (-1, 0) and (0, 0)
    needs(&c, 1, 128.0f, 64.0f, out);
    // cell (1, 0) starts 128 m away: past want (100), inside want + hysteresis (164) - kept, not asked for
    REQUIRE(out.count(key_of(1, 0)) == 1);
    REQUIRE(out[key_of(1, 0)].need == kKeep);
    // cell (2, 0) starts 256 m away: nothing
    REQUIRE(out.count(key_of(2, 0)) == 0);
    // both cells either side of the line are needed at once
    REQUIRE(out[key_of(-1, 0)].need == kUrgent);
    REQUIRE(out[key_of(0, 0)].need == kUrgent);
}

TEST_CASE("static cells: several centres, the strongest need and the nearest distance", "[static_cells]") {
    std::unordered_map<int64_t, CellNeed> out;
    const Centre cs[2] = { { 64.0f, 64.0f, 30.0f, 10.0f },          // asks for (0, 0) only
                           { 64.0f + 128.0f * 5.0f, 64.0f, 700.0f, 5.0f } };   // far, wide: wants (0, 0) at 576 m
    needs(cs, 2, 128.0f, 32.0f, out);
    REQUIRE(out[key_of(0, 0)].need == kUrgent);
    REQUIRE(out[key_of(0, 0)].dist == 0.0f);
    REQUIRE(out[key_of(5, 0)].need == kUrgent);
}

TEST_CASE("static cells: a faster body reaches further", "[static_cells]") {
    float w0, u0, w1, u1;
    body_radii(0.0f, w0, u0);
    body_radii(220.0f, w1, u1);     // a bolt
    REQUIRE(w1 > w0);
    REQUIRE(u1 > u0);
    REQUIRE(u1 >= 220.0f / 120.0f * 4.0f);     // at least four 120 Hz steps of travel are there at once
    REQUIRE(w1 >= 220.0f);                     // a second of flight is asked for
    float w2, u2;
    body_radii(1.0e6f, w2, u2);                // a body put somewhere by hand: not the whole world
    REQUIRE(w2 <= 512.0f);
    REQUIRE(u2 <= 64.0f);
}
