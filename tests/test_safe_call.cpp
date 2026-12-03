// A decode that faults must end the call, not the game (engine/safe_call.h; the skybox EXR load).
#include <catch2/catch_test_macros.hpp>
#include "engine/safe_call.h"

namespace {
struct Job { volatile int* where; int done; };
void write_there(void* p) { Job& j = *static_cast<Job*>(p); *j.where = 7; j.done = 1; }
}

TEST_CASE("a call that writes through a null pointer fails, it does not crash", "[safe]") {
    int cell = 0;
    Job good{ &cell, 0 };
    REQUIRE(vibe::safe_call(write_there, &good));
    REQUIRE(cell == 7);
    REQUIRE(good.done == 1);
#ifdef _MSC_VER
    Job bad{ nullptr, 0 };
    REQUIRE_FALSE(vibe::safe_call(write_there, &bad));
    REQUIRE(bad.done == 0);
    // and the process is whole afterwards: the next call works
    Job again{ &cell, 0 };
    cell = 0;
    REQUIRE(vibe::safe_call(write_there, &again));
    REQUIRE(cell == 7);
#endif
}

TEST_CASE("memory that cannot be had is refused before a decode starts", "[safe]") {
    REQUIRE(vibe::memory_to_spare(0));
    REQUIRE(vibe::memory_to_spare(1u << 20));
    REQUIRE_FALSE(vibe::memory_to_spare(1ull << 62));   // more than any machine has
}
