// The small plants drawn before the ground, and the ground's ray quarters (engine/vk_engine/state/plants_first.h -
// the numbers shaders/terrain_raymarch.frag uses).
#include <catch2/catch_test_macros.hpp>

#include "engine/vk_engine/state/plants_first.h"

TEST_CASE("plants first: only where the hit pass can use it", "[plantsfirst]") {
    using plants_first::wanted;
    CHECK(wanted(true, -1, true, false, true, true));
    CHECK_FALSE(wanted(false, -1, true, false, true, true));      // the setting
    CHECK(wanted(false, 1, true, false, true, true));             // the hook wins over the setting
    CHECK_FALSE(wanted(true, 0, true, false, true, true));
    CHECK_FALSE(wanted(true, -1, false, false, true, true));      // mesh terrain: no hit pass
    CHECK_FALSE(wanted(true, -1, true, true, true, true));        // low-resolution terrain: its own targets
    CHECK_FALSE(wanted(true, -1, true, false, false, true));      // the split passes are still compiling
    CHECK_FALSE(wanted(true, -1, true, false, true, false));      // nothing placed
    CHECK_FALSE(wanted(true, 1, true, true, true, true));         // the hook cannot force it where it cannot work
}

TEST_CASE("ray quarters: the four lanes of a quad trace the whole set, once", "[plantsfirst]") {
    using plants_first::quarter_rays;
    for (int n = 1; n <= 40; ++n) {
        int sum = 0;
        for (int k = 0; k < 4; ++k) {
            sum += quarter_rays(n, k);
            // counted the way the shader's loop runs: for (i = k; i < n; i += 4)
            int loop = 0;
            for (int i = k; i < n; i += 4) ++loop;
            CHECK(quarter_rays(n, k) == loop);
        }
        CHECK(sum == n);
    }
}

TEST_CASE("ray quarters: a pixel alone never has an empty quarter", "[plantsfirst]") {
    using plants_first::lone_quarter;
    using plants_first::quarter_rays;
    for (int n = 1; n <= 40; ++n)
        for (int lane = 0; lane < 4; ++lane) {
            const int q = lone_quarter(n, lane);
            CHECK(q >= 0);
            CHECK(q < 4);
            CHECK(quarter_rays(n, q) >= 1);
            if (n >= 4) CHECK(q == lane);      // a full set: every lane its own quarter, so neighbours differ
        }
}

TEST_CASE("plants first: the stop past a plant is tighter than past an object", "[plantsfirst]") {
    for (float t : { 0.5f, 3.0f, 20.0f, 150.0f }) {
        CHECK(plants_first::plant_stop_t(t) > t);
        CHECK(plants_first::plant_stop_t(t) < t * 1.02f + 0.3f);
    }
}
