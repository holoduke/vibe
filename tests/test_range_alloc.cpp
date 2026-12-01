#include "engine/range_alloc.h"

#include <catch2/catch_test_macros.hpp>

using vibe::RangeAlloc;

TEST_CASE("RangeAlloc: first fit, release merges neighbours", "[range_alloc]") {
    RangeAlloc a;
    a.reset(100);
    const uint32_t r0 = a.alloc(10), r1 = a.alloc(20), r2 = a.alloc(30);
    REQUIRE(r0 == 0);
    REQUIRE(r1 == 10);
    REQUIRE(r2 == 30);
    REQUIRE(a.used() == 60);
    REQUIRE(a.alloc(41) == RangeAlloc::kFail);      // 40 left
    a.release(r1, 20);
    REQUIRE(a.alloc(15) == 10);                       // first fit: the hole
    a.release(10, 15);
    a.release(r0, 10);
    a.release(r2, 30);
    REQUIRE(a.used() == 0);
    REQUIRE(a.free_ranges() == 1);                    // all merged back into one
    REQUIRE(a.alloc(100) == 0);
}

TEST_CASE("RangeAlloc: zero and failed ranges are no-ops", "[range_alloc]") {
    RangeAlloc a;
    a.reset(8);
    REQUIRE(a.alloc(0) == RangeAlloc::kFail);
    a.release(RangeAlloc::kFail, 4);
    REQUIRE(a.used() == 0);
    REQUIRE(a.alloc(8) == 0);
    REQUIRE(a.alloc(1) == RangeAlloc::kFail);
}

TEST_CASE("RangeAlloc: grow adds room at the end, joined to a free tail", "[range_alloc]") {
    RangeAlloc a;
    a.reset(100);
    const uint32_t r0 = a.alloc(60);
    REQUIRE(a.alloc(50) == RangeAlloc::kFail);        // 40 left
    a.grow(200);
    REQUIRE(a.capacity() == 200);
    REQUIRE(a.used() == 60);
    REQUIRE(a.free_ranges() == 1);                    // the old tail and the new room are one
    REQUIRE(a.alloc(140) == 60);
    a.grow(150);                                      // (never shrinks)
    REQUIRE(a.capacity() == 200);
    a.release(r0, 60);
    a.release(60, 140);
    REQUIRE(a.used() == 0);
    REQUIRE(a.free_ranges() == 1);
}
