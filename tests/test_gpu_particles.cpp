// GPU particles, the CPU's side (engine/gpu_particles.h): bursts packed into requests, rates.
#include <catch2/catch_test_macros.hpp>
#include "engine/gpu_particles.h"

using namespace vibe;

TEST_CASE("gpu particles: bursts pack into requests with running first numbers", "[gpup]") {
    gpup::set_ready(true);
    gpup::clear_queue();
    gpup::Burst a; a.kind = gpup::Dust; a.count = 10;
    gpup::Burst b; b.kind = gpup::Spark; b.count = 5;
    gpup::Burst c; c.kind = gpup::Smoke; c.count = 7;
    gpup::emit(a); gpup::emit(b); gpup::emit(c);
    std::vector<gpup::GpuRequest> r;
    const uint32_t n = gpup::pack(r, 1000, 16, 1);
    REQUIRE(n == 22);
    REQUIRE(r.size() == 3);
    CHECK(r[0].meta.x == 0);  CHECK(r[0].meta.y == 10); CHECK(r[0].meta.z == uint32_t(gpup::Dust));
    CHECK(r[1].meta.x == 10); CHECK(r[1].meta.y == 5);  CHECK(r[1].meta.z == uint32_t(gpup::Spark));
    CHECK(r[2].meta.x == 15); CHECK(r[2].meta.y == 7);
    CHECK(gpup::queued() == 0);                 // (drained)
    gpup::set_ready(false);
}

TEST_CASE("gpu particles: the frame's limits cut the last burst and drop the rest", "[gpup]") {
    gpup::set_ready(true);
    gpup::clear_queue();
    for (int i = 0; i < 4; ++i) { gpup::Burst b; b.count = 10; gpup::emit(b); }
    std::vector<gpup::GpuRequest> r;
    CHECK(gpup::pack(r, 25, 16, 2) == 25);      // 10 + 10 + 5, the fourth dropped
    REQUIRE(r.size() == 3);
    CHECK(r[2].meta.y == 5);
    for (int i = 0; i < 4; ++i) { gpup::Burst b; b.count = 1; gpup::emit(b); }
    CHECK(gpup::pack(r, 100, 2, 3) == 2);       // at most two requests
    gpup::set_ready(false);
}

TEST_CASE("gpu particles: nothing is queued while off", "[gpup]") {
    gpup::set_ready(false);
    gpup::clear_queue();
    gpup::Burst b; b.count = 3;
    gpup::emit(b);
    CHECK(gpup::queued() == 0);
}

TEST_CASE("gpu particles: a rate gives whole spawns and keeps the fraction", "[gpup]") {
    float acc = 0.0f;
    uint32_t total = 0;
    for (int i = 0; i < 100; ++i) total += gpup::take_rate(acc, 25.0f, 0.01f);   // 25 a second for 1 s
    CHECK(total >= 24); CHECK(total <= 25);
    CHECK(acc >= 0.0f); CHECK(acc < 1.0f);
    CHECK(gpup::take_rate(acc, -5.0f, 1.0f) == 0);
}
