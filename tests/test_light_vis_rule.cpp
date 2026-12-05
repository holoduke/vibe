// The visibility pass's rules (engine/light_vis_rule.h; shaders/light_vis_common.glsl holds the same lines).
#include <catch2/catch_test_macros.hpp>

#include "engine/light_vis_rule.h"

#include <set>
#include <utility>
#include <vector>

using namespace vibe::lv;

TEST_CASE("the lit materials are the ones the lighting pass traces for", "[lightvis]") {
    for (int m : { 1, 2, 3, 4, 9, 10, 11, 12, 13, 14, 15, 16 }) CHECK(lit_material(m));
    for (int m : { 0, 5, 6, 7, 8, 17, 255 }) CHECK_FALSE(lit_material(m));
    CHECK(lit_pixel(1, 0.3f, 0.5f));
    CHECK_FALSE(lit_pixel(1, 0.3f, 1.0f));        // the sky
    CHECK_FALSE(lit_pixel(1, 0.0f, 0.5f));        // nothing written there
    CHECK_FALSE(lit_pixel(8, 0.3f, 0.5f));        // the raymarched ground: lit by its own pass
}

TEST_CASE("a tile's class: sky and self-lit tiles are not listed, a tile turned from the sun asks no sun", "[lightvis]") {
    CHECK(pixel_class(false, false, 1.0f, true) == 0u);
    CHECK(pixel_class(true, false, 0.5f, true) == (kTileLit | kTileSun));
    CHECK(pixel_class(true, false, -0.9f, true) == kTileLit);
    CHECK(pixel_class(true, true, -0.9f, true) == (kTileLit | kTileSun));      // a leaf is lit from behind too
    CHECK(pixel_class(true, false, 0.5f, false) == kTileLit);                    // the sun's shadows are off
    const uint32_t e = tile_pack(159, 89, kTileLit | kTileSun);
    CHECK(tile_x(e) == 159); CHECK(tile_y(e) == 89); CHECK(tile_class(e) == 3u);
    const uint32_t big = tile_pack(479, 269, kTileLit);                          // 3840 x 2160 in 8-pixel tiles
    CHECK(tile_x(big) == 479); CHECK(tile_y(big) == 269); CHECK(tile_class(big) == 1u);
}

TEST_CASE("the tiles cover the screen and the rows cover the list", "[lightvis]") {
    CHECK(tiles_across(1280, 3) == 160); CHECK(tiles_across(720, 3) == 90);
    CHECK(tiles_across(1280, 4) == 80);  CHECK(tiles_across(720, 4) == 45);
    CHECK(tiles_across(1281, 4) == 81);  CHECK(tiles_across(1, 3) == 1);
    CHECK(rows(0) == 0u); CHECK(rows(1) == 1u); CHECK(rows(256) == 1u); CHECK(rows(257) == 2u);
    // (the shader's own count: the tile at index i asks for i / 256 + 1 rows)
    for (uint32_t n : { 1u, 255u, 256u, 257u, 14400u }) CHECK(rows(n) == (n - 1) / kRow + 1);
}

TEST_CASE("every pixel is traced exactly once in four frames", "[lightvis]") {
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 6; ++x)
            for (int f0 : { 0, 1, 2, 3, 61, 1022 }) {
                int n = 0;
                for (int f = f0; f < f0 + 4; ++f) n += traced({ x, y }, f) ? 1 : 0;
                CHECK(n == 1);
            }
    // one pixel of each 2 x 2 block a frame
    for (int f = 0; f < 8; ++f) {
        int n = 0;
        for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) n += traced({ x, y }, f) ? 1 : 0;
        CHECK(n == 1);
    }
}

TEST_CASE("the tracing threads of a quarter-rate tile are that frame's traced pixels, each once", "[lightvis]") {
    for (int f = 0; f < 4; ++f) {
        std::set<std::pair<int, int>> seen;
        for (int ly = 0; ly < 8; ++ly)
            for (int lx = 0; lx < 8; ++lx) {
                const Px p = trace_pixel(3, 2, lx, ly, true, f);
                CHECK(traced(p, f));
                CHECK(p.x >= 48); CHECK(p.x < 64); CHECK(p.y >= 32); CHECK(p.y < 48);
                seen.insert({ p.x, p.y });
            }
        CHECK(seen.size() == 64u);
    }
    // the full rate: every pixel of the 8 x 8 tile
    std::set<std::pair<int, int>> all;
    for (int ly = 0; ly < 8; ++ly) for (int lx = 0; lx < 8; ++lx) { const Px p = trace_pixel(1, 1, lx, ly, false, 2); all.insert({ p.x, p.y }); }
    CHECK(all.size() == 64u);
}

TEST_CASE("the four samples round a pixel are traced ones and enclose it", "[lightvis]") {
    for (int f = 0; f < 4; ++f)
        for (int y = 0; y < 9; ++y)
            for (int x = 0; x < 9; ++x) {
                const Px b = base({ x, y }, f);
                CHECK(b.x <= x); CHECK(b.x >= x - 1); CHECK(b.y <= y); CHECK(b.y >= y - 1);
                CHECK(((b.x - phase(f).x) & 1) == 0);
                CHECK(((b.y - phase(f).y) & 1) == 0);
                if (b.x >= 0 && b.y >= 0) CHECK(traced(b, f));
                if (traced({ x, y }, f)) { CHECK(b.x == x); CHECK(b.y == y); }
            }
}

TEST_CASE("the stamp keeps the frame and the age apart, exactly in a half float's integers", "[lightvis]") {
    for (int frame : { 0, 1, 63, 64, 65, 100000 })
        for (float age : { 0.0f, 1.0f, 5.0f, 6.0f, 15.0f }) {
            const float s = stamp(frame, age);
            CHECK(s < 2048.0f);                    // integers are exact in a half float up to 2048
            CHECK(s == std::floor(s));
            CHECK(stamp_frame(s) == (frame & 63));
            CHECK(stamp_age(s) == age);
        }
    CHECK(stamp_age(stamp(7, 40.0f)) == 15.0f);
}

TEST_CASE("last frame's value stands in only for the same surface, young, from last frame", "[lightvis]") {
    const int f = 100;
    const float prev = stamp(f - 1, 1.0f);
    CHECK(history_ok(10.0f, 10.1f, stamp_frame(prev), f, stamp_age(prev), 0.99f, false));
    CHECK_FALSE(history_ok(10.0f, 11.0f, stamp_frame(prev), f, stamp_age(prev), 0.99f, false));     // another depth: something else was there
    CHECK_FALSE(history_ok(10.0f, 10.1f, stamp_frame(prev), f, stamp_age(prev), 0.5f, false));      // another way up
    CHECK_FALSE(history_ok(10.0f, 10.1f, stamp_frame(stamp(f - 2, 1.0f)), f, 1.0f, 0.99f, false));  // not last frame's
    CHECK_FALSE(history_ok(10.0f, 10.1f, stamp_frame(prev), f, kMaxAge, 0.99f, false));             // carried too long
    CHECK_FALSE(history_ok(-1.0f, 0.02f, stamp_frame(prev), f, 0.0f, 0.99f, false));                // nothing lit was there
    // what moves on its own is held to half the tolerance
    CHECK(history_ok(10.0f, 10.3f, stamp_frame(prev), f, 1.0f, 0.99f, false));
    CHECK_FALSE(history_ok(10.0f, 10.3f, stamp_frame(prev), f, 1.0f, 0.99f, true));
    // the frame counter wraps at 64
    CHECK(history_ok(5.0f, 5.0f, stamp_frame(stamp(63, 0.0f)), 64, 0.0f, 1.0f, false));
    // the clear value of a new picture (-1, 2000) is never taken
    CHECK_FALSE(history_ok(-1.0f, 5.0f, stamp_frame(2000.0f), f, stamp_age(2000.0f), 1.0f, false));
}

TEST_CASE("a carried value cannot differ where this frame's samples agree: nothing trails", "[lightvis]") {
    // the shadow has left: every sample of now says lit (0) - a carried 1 becomes 0
    CHECK(clamp_carried(1.0f, 0.0f, 0.0f) == 0.0f);
    // the shadow has arrived
    CHECK(clamp_carried(0.0f, 1.0f, 1.0f) == 1.0f);
    // at an edge the samples differ: the carried value is kept
    CHECK(clamp_carried(0.3f, 0.0f, 1.0f) == 0.3f);
    // a carried value walked through four frames of samples that all say lit stays lit
    float v = 1.0f;
    for (int i = 0; i < 4; ++i) v = clamp_carried(v, 0.0f, 0.0f);
    CHECK(v == 0.0f);
}

TEST_CASE("a carried value gives way to this frame's samples as its surface moves", "[lightvis]") {
    CHECK(carry_share(0.0f) == 1.0f);
    CHECK(carry_share(0.5f) == 1.0f);          // the picture's own jitter: still
    CHECK(carry_share(1.6f) > 0.3f); CHECK(carry_share(1.6f) < 0.7f);
    CHECK(carry_share(2.5f) == 0.0f);
    CHECK(carry_share(30.0f) == 0.0f);         // a fast turn: nothing of last frame
    for (float m = 0.0f; m < 4.0f; m += 0.1f) CHECK(carry_share(m + 0.1f) <= carry_share(m));
}

TEST_CASE("this frame's samples are joined only along one surface", "[lightvis]") {
    CHECK(join_w(10.0f, 10.0f, 1.0f) == 1.0f);
    CHECK(join_w(10.0f, 10.05f, 0.98f) > 0.5f);          // the same wall, a pixel on
    CHECK(join_w(10.0f, 12.0f, 1.0f) < 0.05f);           // a depth edge: left out (the join's threshold is 0.05)
    CHECK(join_w(10.0f, 10.0f, 0.5f) < 0.05f);           // a corner: the other face
    CHECK(join_w(10.0f, 10.0f, -0.3f) == 0.0f);
    CHECK(join_w(1.0f, 1.2f, 1.0f) < join_w(100.0f, 100.2f, 1.0f));      // the same step is a jump close by, nothing far off
}

TEST_CASE("the lamps' pick record keeps the ids, the count, the pick and this frame's stamp", "[lightvis]") {
    const uint32_t w0 = sel_ids(0, 4095), w1 = sel_ids(17, -1);
    CHECK(sel_id(w0, 0) == 0); CHECK(sel_id(w0, 1) == 4095);
    CHECK(sel_id(w1, 0) == 17); CHECK(sel_id(w1, 1) == -1);
    for (int f : { 0, 1, 63, 64, 1000 }) {
        const uint32_t h = sel_head(f, 3, 2);
        CHECK(sel_now(h, f)); CHECK_FALSE(sel_now(h, f + 1)); CHECK_FALSE(sel_now(h, f - 1));
        CHECK(sel_count(h) == 3); CHECK(sel_pick(h) == 2);
    }
    CHECK(sel_pick(sel_head(5, 4, -1)) == -1);
    CHECK(sel_count(sel_head(5, 0, -1)) == 0);
    CHECK_FALSE(sel_now(0u, 0));            // a cleared picture is never this frame's (frame 0 included)
    CHECK_FALSE(sel_now(0u, 64));
}

TEST_CASE("a pixel takes the pick of the most alike near sample, never one of another surface", "[lightvis]") {
    // its own 2 x 2's traced pixel (offset 0 / -1) before the far ones (+2), at equal likeness
    {
        const float w[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, dx[4] = { -1, 1, -1, 1 }, dy[4] = { 0, 0, 2, 2 };
        CHECK(sel_choose(w, dx, dy) == 0);
    }
    {
        const float w[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, dx[4] = { 0, 2, 0, 2 }, dy[4] = { 0, 0, 2, 2 };
        CHECK(sel_choose(w, dx, dy) == 0);  // the traced pixel itself
    }
    // the near sample on another surface (a depth edge): a farther one of this surface
    {
        const float w[4] = { 0.02f, 0.9f, 0.0f, 0.0f }, dx[4] = { 0, 2, 0, 2 }, dy[4] = { -1, -1, 1, 1 };
        CHECK(sel_choose(w, dx, dy) == 1);
    }
    // a sample at the far corner still serves when it is the only one of this surface
    {
        const float w[4] = { 0.0f, 0.0f, 0.0f, 0.8f }, dx[4] = { -1, 1, -1, 1 }, dy[4] = { -1, -1, 1, 1 };
        CHECK(sel_choose(w, dx, dy) == 3);
        const float w2[4] = { 0.0f, 0.0f, 0.0f, 0.8f }, ex[4] = { -1, 2, -1, 2 }, ey[4] = { -1, -1, 2, 2 };
        CHECK(sel_choose(w2, ex, ey) == 3);
    }
    // none alike enough: the pixel picks for itself
    {
        const float w[4] = { 0.29f, 0.1f, 0.0f, 0.05f }, dx[4] = { 0, 2, 0, 2 }, dy[4] = { 0, 0, 2, 2 };
        CHECK(sel_choose(w, dx, dy) == -1);
    }
    CHECK(join_w(10.0f, 10.05f, 0.98f) >= kSelMinW);     // the same wall a pixel on: taken
    CHECK(join_w(10.0f, 12.0f, 1.0f) < kSelMinW);        // a depth edge: not
    CHECK(join_w(10.0f, 10.0f, 0.8f) < kSelMinW);        // a corner: not
}

TEST_CASE("a light-sprite sum far brighter than its alike neighbours is left out of their join", "[lightvis]") {
    {
        const float l[4] = { 0.10f, 0.11f, 0.09f, 0.10f }, w[4] = { 1, 1, 1, 1 };
        CHECK(spr_outlier(l, w) == -1);     // the same light everywhere
    }
    {
        const float l[4] = { 0.10f, 0.11f, 2.50f, 0.10f }, w[4] = { 1, 1, 1, 1 };
        CHECK(spr_outlier(l, w) == 2);      // one rare draw scaled up
    }
    {
        const float l[4] = { 0.10f, 2.50f, 0.0f, 0.0f }, w[4] = { 1, 1, 0, 0 };
        CHECK(spr_outlier(l, w) == -1);     // two alike: no majority to tell
    }
    {
        const float l[4] = { 0.0f, 0.0f, 0.0015f, 0.0f }, w[4] = { 1, 1, 1, 1 };
        CHECK(spr_outlier(l, w) == -1);     // near dark: under the floor
    }
    {
        const float l[4] = { 0.10f, 0.9f, 0.10f, 0.12f }, w[4] = { 1, 0, 1, 1 };
        CHECK(spr_outlier(l, w) == -1);     // the bright one is another surface (weight 0): not counted
    }
}
