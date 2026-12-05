#include <catch2/catch_test_macros.hpp>

#include "engine/frame_stats.h"

TEST_CASE("frame stats skip the start-up frames and count the slow ones", "[frame_stats]") {
    framestats::Stats s;
    s.skip = 10;
    for (uint64_t f = 1; f <= 10; ++f) REQUIRE_FALSE(s.add(f, 400.0));     // start-up: never counted
    REQUIRE(s.counted == 0);
    REQUIRE(s.worst_ms[0] == 0.0);
    REQUIRE_FALSE(s.add(11, 16.0));
    REQUIRE_FALSE(s.add(12, 25.0));        // "over" 25, not 25 itself
    REQUIRE(s.add(13, 25.1));
    REQUIRE(s.add(14, 60.0));
    REQUIRE(s.add(15, 180.0));
    REQUIRE(s.add(16, 30.0));
    REQUIRE(s.counted == 6);
    REQUIRE(s.over25 == 4);
    REQUIRE(s.over17 == 5);
    REQUIRE(s.over50 == 2);
    REQUIRE(s.worst_frame[0] == 15);
    REQUIRE(s.worst_ms[0] == 180.0);
    REQUIRE(s.worst_frame[1] == 14);
    REQUIRE(s.worst_frame[2] == 16);
    REQUIRE(s.worst_frame[3] == 13);
}

TEST_CASE("frame stats keep only the worst few, longest first", "[frame_stats]") {
    framestats::Stats s;
    s.skip = 0;
    for (uint64_t f = 1; f <= 100; ++f) s.add(f, double(f));
    for (int i = 0; i < framestats::Stats::kWorst; ++i) {
        REQUIRE(s.worst_frame[i] == uint64_t(100 - i));
        REQUIRE(s.worst_ms[i] == double(100 - i));
    }
    REQUIRE(s.over25 == 75);
    REQUIRE(s.over50 == 50);
}

TEST_CASE("frame stats: the mean, the slowest hundredth and the frames that stand out", "[frame_stats]") {
    framestats::Stats s;
    s.skip = 0;
    for (uint64_t f = 1; f <= 1000; ++f) s.add(f, f % 100 == 0 ? 20.0 : 10.0);      // ten frames of 20 ms among 990 of 10
    REQUIRE(s.counted == 1000);
    REQUIRE(s.mean() > 10.09);
    REQUIRE(s.mean() < 10.11);
    REQUIRE(s.slowest(0.01) > 9.9);          // the 11th slowest frame is an ordinary one
    REQUIRE(s.slowest(0.01) < 10.1);
    REQUIRE(s.slowest(0.005) > 19.9);        // the 6th slowest is a long one
    REQUIRE(s.over_run == 10);               // every long frame stood out; the mean did not follow them
    REQUIRE(s.run_ms < 10.5);
    // a scene that is slow all the time has no hitches
    framestats::Stats t;
    t.skip = 0;
    for (uint64_t f = 1; f <= 500; ++f) t.add(f, 30.0 + double(f % 3));
    REQUIRE(t.over_run == 0);
    REQUIRE(t.over17 == 500);
    // a frame longer than the table still counts, in the last bin
    t.add(501, 900.0);
    REQUIRE(t.last_over);
    REQUIRE(t.slowest(0.0) > 99.0);
}
