// A layer's place on the caller's clock, back and forth (engine/loop_time.h): never a jump, always inside the clip.
#include "engine/loop_time.h"

#include <catch2/catch_test_macros.hpp>
#include <cmath>

TEST_CASE("loop time: back and forth stays in the clip and never jumps", "[looptime]") {
    const double len = 4.63;
    double prev = looptime::back_and_forth(0.0, len), worst = 0.0;
    for (int i = 1; i < 20000; ++i) {
        const double x = i * (1.0 / 60.0), t = looptime::back_and_forth(x, len);
        CHECK(t >= 0.0);
        CHECK(t <= len);
        worst = std::max(worst, std::abs(t - prev));
        prev = t;
    }
    CHECK(worst <= 1.0 / 60.0 + 1e-9);                 // (a frame's step at most - the wrap of std::fmod would be the whole clip)
    CHECK(std::abs(looptime::back_and_forth(len + 1.0, len) - (len - 1.0)) < 1e-9);
    CHECK(looptime::back_and_forth(-1.0, len) >= 0.0);
    CHECK(looptime::back_and_forth(3.0, 0.0) == 0.0);
}
