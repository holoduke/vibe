// The bounce-light cache's rules (engine/gi_cache_rule.h; the shaders hold the same lines).
#include <catch2/catch_test_macros.hpp>

#include "engine/gi_cache_rule.h"

#include <set>

using namespace vibe::gi_cache;

TEST_CASE("every block traces exactly one frame in the period", "[gicache]") {
    for (uint32_t period : { 5u, 17u }) {
        for (uint32_t py = 0; py < 720; py += 8) {
            for (uint32_t px = 0; px < 1280; px += 8) {
                int n = 0;
                for (uint32_t f = 1000; f < 1000 + period; ++f) n += block_feeds(px, py, f, period) ? 1 : 0;
                REQUIRE(n == 1);
            }
        }
    }
}

TEST_CASE("a block traces whole, and the share of a frame is 1 / period", "[gicache]") {
    const uint32_t frame = 4321;
    int on = 0, all = 0;
    for (uint32_t py = 0; py < 720; ++py) {
        for (uint32_t px = 0; px < 1280; ++px) {
            const bool a = block_feeds(px, py, frame, 17);
            REQUIRE(a == block_feeds(px & ~7u, py & ~7u, frame, 17));
            on += a ? 1 : 0; ++all;
        }
    }
    const double share = double(on) / double(all);
    REQUIRE(share > 1.0 / 17.0 * 0.8);
    REQUIRE(share < 1.0 / 17.0 * 1.2);
}

TEST_CASE("a pixel meets every one of the 32 ray direction sets", "[gicache]") {
    // (the lighting pass draws its ray directions from frame & 31: a period that shared a factor
    //  with 32 would give a pixel the same few directions for ever)
    for (uint32_t period : { 5u, 17u }) {
        std::set<uint32_t> seen;
        for (uint32_t f = 0; f < 32 * period; ++f)
            if (block_feeds(40, 72, f, period)) seen.insert(f & 31u);
        REQUIRE(seen.size() == 32);
    }
}

TEST_CASE("a cell whose samples agree is used early, one in broken light waits", "[gicache]") {
    // an open wall: every sample 0.50 +- 0.02
    Cell wall;
    cell_add(wall, 0.50f, 0.50f * 0.50f + 0.02f * 0.02f, 4.0f);
    REQUIRE_FALSE(cell_used(wall, true));              // 4 samples: never
    cell_add(wall, 0.50f, 0.50f * 0.50f + 0.02f * 0.02f, 4.0f);
    REQUIRE(cell_used(wall, true));                    // 8 agreeing samples
    REQUIRE_FALSE(cell_used(wall, false));             // the old rule still waits for 32

    // a leaf in broken light: half the samples 0, half 2 (mean 1, deviation 1)
    Cell leaf;
    cell_add(leaf, 1.0f, 2.0f, 8.0f);
    REQUIRE_FALSE(cell_used(leaf, true));              // standard error 0.35 of a mean of 1
    cell_add(leaf, 1.0f, 2.0f, 16.0f);
    REQUIRE_FALSE(cell_used(leaf, true));
    cell_add(leaf, 1.0f, 2.0f, 8.0f);
    REQUIRE(cell_used(leaf, true));                    // 32 samples: used either way
    REQUIRE(cell_used(leaf, false));

    // the dark: all samples 0 - firm at once (the floor), so a night wall does not trace for ever
    Cell dark;
    cell_add(dark, 0.0f, 0.0f, 8.0f);
    REQUIRE(cell_used(dark, true));
}

TEST_CASE("a settled cell follows slowly and keeps its count capped", "[gicache]") {
    Cell c;
    for (int i = 0; i < 400; ++i) cell_add(c, 1.0f, 1.0f, 16.0f);
    REQUIRE(c.count == 2048.0f);
    cell_add(c, 3.0f, 9.0f, 1.0f);                     // one odd sample: 2 % at most
    REQUIRE(c.mean < 1.05f);
}

TEST_CASE("a calm cell is fed slowly until the light changes", "[gicache]") {
    Cell c;
    // a wall in steady light: 30 frames of 16 samples each, 0.5 +- 0.05
    for (int i = 0; i < 30; ++i) cell_add(c, 0.5f + (i % 2 ? 0.01f : -0.01f), 0.25f + 0.0025f, 16.0f);
    REQUIRE(cell_calm(c));
    // fed at the long period it gets one sample in a frame: a single odd ray is not a change
    cell_add(c, 0.56f, 0.56f * 0.56f, 1.0f);
    REQUIRE(cell_calm(c));
    // a lamp is switched on beside it: three times the light - the first frame's samples say so
    cell_add(c, 1.5f, 2.25f, 2.0f);
    REQUIRE_FALSE(cell_calm(c));
    // ... and it is calm again only after 24 agreeing frames
    for (int i = 0; i < 23; ++i) cell_add(c, c.mean, c.mean_sq, 16.0f);
    REQUIRE_FALSE(cell_calm(c));
    cell_add(c, c.mean, c.mean_sq, 16.0f);
    REQUIRE(cell_calm(c));
}

TEST_CASE("a young cell is never calm", "[gicache]") {
    Cell c;
    for (int i = 0; i < 40; ++i) cell_add(c, 0.3f, 0.09f, 2.0f);      // 80 samples
    REQUIRE_FALSE(cell_calm(c));
}
