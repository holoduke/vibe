// What the camera's height changes in the baked ground (engine/bake_octaves.h): the octave counts each level is made
// with. With the owner's distances the pixel's own limit is below the distance rule at every baked distance for the
// HEIGHT, so a climb from 80 to 350 m changes only the far levels' normal; the near levels never change.
#include "engine/bake_octaves.h"

#include <catch2/catch_test_macros.hpp>

using namespace vibe;

namespace {
bake_octaves::In owner() {
    bake_octaves::In in;
    in.near_m = 136.0f; in.far_m = 2000.0f; in.octaves = 18; in.normal_octaves = 18; in.min_octaves = 5;
    in.t0 = 3.2f; in.pixel = 1.0f / 720.0f; in.normal_px = 0.0f;
    return in;
}
}  // namespace

TEST_CASE("bake octaves: the near levels and the height's octaves never change with the camera's height", "[bakeoct]") {
    bake_octaves::In in = owner();
    in.k = 1.0f;
    const auto ground = bake_octaves::key<10>(in);
    int changed_levels = 0;
    for (float k = 1.0f; k <= 41.0f; k += 0.25f) {
        in.k = k;
        const auto air = bake_octaves::key<10>(in);
        for (int l = 0; l < 10; ++l) {
            if (l < 9) CHECK(air[size_t(3 * l)] == ground[size_t(3 * l)]);         // the height: the pixel's limit rules (level 9, 1.6 km: half an octave once)
            if (l < 7) CHECK(air[size_t(3 * l + 1)] == ground[size_t(3 * l + 1)]);  // the near levels' normal: unchanged
        }
    }
    in.k = 41.0f;
    const auto high = bake_octaves::key<10>(in);
    for (int l = 0; l < 10; ++l) if (high != ground && (high[size_t(3 * l + 1)] != ground[size_t(3 * l + 1)])) ++changed_levels;
    CHECK(changed_levels <= 3);         // only the far levels (7 .. 9) are made again in flight
}

TEST_CASE("bake octaves: with a normal limit set, only the last level changes in flight", "[bakeoct]") {
    bake_octaves::In in = owner();
    in.normal_px = 1.5f;
    in.k = 1.0f;
    const auto ground = bake_octaves::key<10>(in);
    for (float k = 1.0f; k <= 41.0f; k += 0.5f) {
        in.k = k;
        const auto air = bake_octaves::key<10>(in);
        for (int i = 0; i < 27; ++i) CHECK(air[size_t(i)] == ground[size_t(i)]);
    }
}

TEST_CASE("bake octaves: short detail distances do change the far levels, and the key follows", "[bakeoct]") {
    bake_octaves::In in = owner();
    in.near_m = 40.0f; in.far_m = 400.0f; in.min_octaves = 2;
    in.k = 1.0f;
    const auto ground = bake_octaves::key<10>(in);
    in.k = 41.0f;
    const auto air = bake_octaves::key<10>(in);
    CHECK(air != ground);
    CHECK(air[3 * 9 + 2] == 0);                                        // far k beyond every baked distance: no far normal
    CHECK(ground[3 * 9 + 2] == 1);                                     // on the ground level 9 lies beyond far k
    for (int l = 0; l < 4; ++l) CHECK(air[size_t(3 * l)] == ground[size_t(3 * l)]);      // the nearest levels: full detail either way
}
