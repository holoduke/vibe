// Trees and bushes: detail levels, their borders with a memory, the blends between levels and
// the streamed woods' thinning (engine/veg_lod.h - the numbers shaders/veg_cull.comp uses).
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/veg_lod.h"

#include <vector>

using namespace vibe;
using Catch::Approx;

TEST_CASE("veglod: the size on the screen follows resolution and field of view", "[veglod]") {
    // 80 degrees at 1440 rows: 858 pixels a radian; a 6 m crown 100 m off is 51 px of radius.
    const float ppr = veglod::pixels_per_radian(1440.0f);
    CHECK(ppr == Approx(858.1f).margin(0.5f));
    // Twice the rows, twice the pixels; a narrower view, more pixels; twice as far, half.
    CHECK(veglod::pixels_per_radian(2880.0f) == Approx(2.0f * ppr));
    CHECK(veglod::pixels_per_radian(1440.0f, 0.7f) > ppr * 1.9f);
    const float a = veglod::screen_px(6.0f, 100.0f, ppr, 0.0f), b = veglod::screen_px(6.0f, 200.0f, ppr, 0.0f);
    CHECK(a == Approx(2.0f * b));
    // A tree's own number moves its borders by at most +- 13 %.
    for (float ph = 0.0f; ph < 6.3f; ph += 0.1f) {
        const float k = veglod::inst_dither(ph);
        CHECK(k >= 0.88f);
        CHECK(k <= 1.13f);
    }
}

TEST_CASE("veglod: detail falls smoothly with size and never under its floor", "[veglod]") {
    float last = 2.0f;
    for (float px = 200.0f; px > 0.5f; px *= 0.9f) {
        const float d = veglod::tree_detail(px, false, 0.0f, 20000.0f);
        CHECK(d <= last);
        CHECK(d >= 0.03f);
        CHECK(d <= 1.0f);
        last = d;
    }
    CHECK(veglod::tree_detail(60.0f, false, 0.0f, 1.0f) == Approx(1.0f));
    CHECK(veglod::tree_detail(30.0f, false, 0.0f, 1.0f) == Approx(0.379f).margin(0.005f));     // half the size: 38 %
    CHECK(veglod::tree_detail(25.0f, true, 0.0f, 1.0f) == Approx(1.0f));                         // a bush is whole from 25 px
    // The triangle budget: a 20 000-triangle tree at 30 px may show 1 triangle a pixel of its disc.
    CHECK(veglod::tree_detail(30.0f, false, 1.0f, 20000.0f) == Approx(3.14159f * 900.0f / 20000.0f).margin(1e-3f));
}

TEST_CASE("veglod: the levels are ordered and cover every detail", "[veglod]") {
    CHECK(veglod::detail_bucket(1.0f) == 0);
    CHECK(veglod::detail_bucket(0.51f) == 0);
    CHECK(veglod::detail_bucket(0.5f) == 1);
    CHECK(veglod::detail_bucket(0.23f) == 1);
    CHECK(veglod::detail_bucket(0.1f) == 2);
    CHECK(veglod::detail_bucket(0.03f) == 3);
    int last = 0;
    for (float d = 1.0f; d > 0.02f; d -= 0.001f) {
        const int b = veglod::detail_bucket(d);
        CHECK(b >= last);
        CHECK(b - last <= 1);
        last = b;
    }
}

TEST_CASE("veglod: nine draw buckets - each holds the detail, the built meshes are the even ones", "[veglod]") {
    for (float d = 0.03f; d <= 1.0f; d += 0.001f) {
        const int b = veglod::draw_bucket(d);
        REQUIRE(b >= 0);
        REQUIRE(b < veglod::kDrawBuckets);
        CHECK(veglod::kDrawDetail[b] >= d);                              // every element the tree shows is in the bucket
        if (b + 1 < veglod::kDrawBuckets) CHECK(veglod::kDrawDetail[b + 1] < d);      // ... and the next one would be too small
        CHECK(veglod::bucket_mesh(b) == veglod::detail_bucket(d));                        // the ray-tracing shape is the built mesh of the pair
        if (d >= veglod::kDetailMin) CHECK(d / veglod::kDrawDetail[b] > 0.54f);      // (second round: also under the coarsest built mesh - it was 33 % there)
        if (d > 0.09f) CHECK(d / veglod::kDrawDetail[b] > 0.63f);        // at most 37 % of a submitted tree is left out (it was 56 %)
    }
    for (int l = 0; l < veglod::kMeshLevels; ++l) CHECK(veglod::kDrawDetail[veglod::bucket_of_level(l)] == (l == 0 ? 1.0f : veglod::kBucketDetail[l - 1]));
    // Which element a vertex belongs to: a branch tube (material 8) carries floor(priority x 1023)
    // + its radius, a leaf card (7, 9 ..) four times that + its corner; anything else is no element.
    CHECK(veglod::element_priority(511.0f + 0.25f, 8.0f) == Approx(511.0f / 1023.0f));
    CHECK(veglod::element_priority(4.0f * 700.0f + 3.0f, 7.0f) == Approx(700.0f / 1023.0f));
    CHECK(veglod::element_priority(4.0f * 100.0f + 1.0f, 11.0f) == Approx(100.0f / 1023.0f));
    CHECK(veglod::element_priority(0.4f, 0.0f) < 0.0f);
    CHECK(veglod::element_priority(0.4f, 4.0f) < 0.0f);
}

TEST_CASE("veglod: a level with a memory does not flip at a border", "[veglod]") {
    // Hovering 5 % either side of the 0.5 border: without a memory the level flips every step,
    // with it it stays where it was.
    int flips_plain = 0, flips_hyst = 0, lvl = veglod::detail_bucket(0.52f), plain = lvl;
    for (int i = 0; i < 100; ++i) {
        const float d = 0.5f * (i % 2 ? 1.05f : 0.95f);
        const int p = veglod::detail_bucket(d);
        if (p != plain) { ++flips_plain; plain = p; }
        const int h = veglod::detail_bucket_hyst(d, lvl);
        if (h != lvl) { ++flips_hyst; lvl = h; }
    }
    CHECK(flips_plain >= 99);
    CHECK(flips_hyst == 0);
    // Well past the border it does change - in both directions, and by more than one level at once.
    CHECK(veglod::detail_bucket_hyst(0.40f, 0) == 1);
    CHECK(veglod::detail_bucket_hyst(0.46f, 0) == 0);        // within 15 %: stays
    CHECK(veglod::detail_bucket_hyst(0.60f, 1) == 0);
    CHECK(veglod::detail_bucket_hyst(0.55f, 1) == 1);        // within 15 %: stays
    CHECK(veglod::detail_bucket_hyst(0.04f, 0) == 3);
    CHECK(veglod::detail_bucket_hyst(0.9f, 3) == 0);
    CHECK(veglod::detail_bucket_hyst(0.3f, -1) == 1);        // no memory: the plain level
    // A steady approach changes level exactly three times, a steady retreat too, and the
    // border going out lies beyond the border coming in.
    int changes = 0; lvl = 3; float in_at = 0.0f, out_at = 0.0f;
    for (float d = 0.03f; d < 1.0f; d *= 1.01f) { const int n = veglod::detail_bucket_hyst(d, lvl); if (n != lvl) { ++changes; if (n == 0) in_at = d; lvl = n; } }
    CHECK(changes == 3);
    changes = 0;
    for (float d = 1.0f; d > 0.03f; d /= 1.01f) { const int n = veglod::detail_bucket_hyst(d, lvl); if (n != lvl) { ++changes; if (lvl == 0) out_at = d; lvl = n; } }
    CHECK(changes == 3);
    CHECK(in_at > 0.5f);
    CHECK(out_at < 0.5f);
}

TEST_CASE("veglod: mesh and card share the pixels over a band", "[veglod]") {
    const float imp = 24.0f;
    // Above the hand-over size: the mesh alone. Under the band: the card alone.
    auto b = veglod::card_blend(30.0f, imp, true);
    CHECK(b.mesh); CHECK_FALSE(b.card);
    b = veglod::card_blend(imp * veglod::kCardBandLo * 0.99f, imp, true);
    CHECK(b.card); CHECK_FALSE(b.mesh);
    // In the band both; the mesh's share falls from 1 to 0 without a step.
    float last = 1.0f;
    for (float px = imp - 0.01f; px > imp * veglod::kCardBandLo; px -= 0.05f) {
        b = veglod::card_blend(px, imp, true);
        CHECK(b.card);
        CHECK(b.f <= last + 1e-6f);
        CHECK(last - b.f < 0.01f);
        last = b.f;
    }
    CHECK(last < 0.01f);
    // The band is wide enough to be a fade, not a switch: at least 40 % of the size.
    CHECK(veglod::kCardBandLo <= 0.6f);
    // No card: always the mesh.
    b = veglod::card_blend(2.0f, imp, false);
    CHECK(b.mesh); CHECK_FALSE(b.card);
}

TEST_CASE("veglod: presence fades over a band, never in a step", "[veglod]") {
    // The reach: whole to 86 % of it, gone at it, monotone in between.
    CHECK(veglod::presence_reach(1000.0f, 500.0f) == 1.0f);
    CHECK(veglod::presence_reach(1000.0f, 860.0f) == Approx(1.0f));
    CHECK(veglod::presence_reach(1000.0f, 1000.0f) == Approx(0.0f).margin(1e-6f));
    CHECK(veglod::presence_reach(1000.0f, 5000.0f) == 0.0f);
    CHECK(veglod::presence_reach(0.0f, 5000.0f) == 1.0f);        // no reach: no limit
    float last = 1.0f;
    for (float d = 800.0f; d < 1010.0f; d += 1.0f) {
        const float p = veglod::presence_reach(1000.0f, d);
        CHECK(p <= last + 1e-6f);
        CHECK(last - p < 0.02f);                                   // a metre is at most 2 % of the fade
        last = p;
    }
    // The far end: before its last fifth every plant is whole, at the end none is left, and each
    // plant's own fade is gradual.
    for (float keep = 0.0f; keep < 1.0f; keep += 0.05f) {
        CHECK(veglod::presence_far(keep, 0.79f * 3800.0f, 3800.0f) == 1.0f);
        CHECK(veglod::presence_far(keep, 3800.0f, 3800.0f) == 0.0f);
        float l2 = 1.0f;
        for (float d = 3000.0f; d < 3800.0f; d += 2.0f) {
            const float p = veglod::presence_far(keep, d, 3800.0f);
            CHECK(p <= l2 + 1e-6f);
            CHECK(l2 - p < 0.06f);
            l2 = p;
        }
    }
    // The last pixel: gone at 0.9 .. 1.6 px, whole 30 % above that.
    CHECK(veglod::presence_size(0.0f, 0.9f) == Approx(0.0f).margin(1e-6f));
    CHECK(veglod::presence_size(0.0f, 0.9f * 1.3f) == Approx(1.0f));
    CHECK(veglod::presence_size(1.0f, 1.6f) == Approx(0.0f).margin(1e-6f));
    CHECK(veglod::presence_size(1.0f, 3.0f) == 1.0f);
    // What the cull hands on: 32 steps; 32 = nothing drawn.
    CHECK(veglod::hide_steps(1.0f) == 0);
    CHECK(veglod::hide_steps(0.5f) == 16);
    CHECK(veglod::hide_steps(0.0f) == 32);
}

TEST_CASE("veglod: a streamed tree is out of sight whenever its cell's level would add or drop it", "[veglod]") {
    // A cell of 80 trees, of which 11 / 7 / 4 are under the three far rank limits.
    const uint32_t n = 80, nf[3] = { 11, 7, 4 };
    std::vector<float> reach(n);
    for (uint32_t i = 0; i < n; ++i) reach[i] = veglod::tree_reach(i, n, nf);
    // The first trees have no limit; after them the reach only falls with the rank.
    for (uint32_t i = 0; i < nf[2]; ++i) CHECK(reach[i] == 0.0f);
    for (uint32_t i = nf[2] + 1; i < n; ++i) CHECK(reach[i] < reach[i - 1]);
    CHECK(reach[n - 1] > veglod::kFullTo);                         // every tree stands to kFullTo
    // Walk the camera in from far away and out again. At every step: a tree that is NOT live
    // must have no presence - wherever in the cell it stands (up to kCellMargin from the middle,
    // nearer to the camera than the middle is).
    int level = veglod::kCellLevels;
    auto check = [&](float d_cell) {
        level = veglod::cell_level(d_cell, level);
        const uint32_t live = veglod::live_trees(level, n, nf);
        for (uint32_t i = live; i < n; ++i) {
            const float d_tree = d_cell - veglod::kCellMargin;      // the nearest it can be
            INFO("cell at " << d_cell << " m, level " << level << ", tree " << i << " reach " << reach[i]);
            CHECK(veglod::presence_reach(reach[i], d_tree) == 0.0f);
        }
    };
    for (float d = 4200.0f; d > 0.0f; d -= 3.0f) check(d);
    CHECK(level == 0);
    for (float d = 0.0f; d < 4200.0f; d += 3.0f) check(d);
    // From the air the same holds with the camera's height in place of the distance (both the
    // cell's level and the tree's presence take the larger of the two).
    // The bushes: live at level 0 only.
    for (float u = 0.0f; u <= 1.0f; u += 0.1f) {
        const float r = veglod::bush_reach(u);
        CHECK(r >= veglod::kBushLo);
        CHECK(veglod::presence_reach(r, veglod::kCellReach[0] - veglod::kCellMargin) == 0.0f);
    }
}

TEST_CASE("veglod: the wood thins evenly - no ring where a share of the trees goes at once", "[veglod]") {
    // A big cell: the share of trees present at a distance follows wood_share within a few
    // per cent, and one metre never takes more than 0.6 % of the wood (it was 50 % at a border).
    const uint32_t n = 2000, nf[3] = { 280, 170, 100 };
    auto share = [&](float d) {
        double s = 0.0;
        for (uint32_t i = 0; i < n; ++i) s += veglod::presence_reach(veglod::tree_reach(i, n, nf), d);
        return float(s / double(n));
    };
    CHECK(share(veglod::kFullTo * veglod::kReachBand) == Approx(1.0f));      // (the first tree to go starts fading here)
    float last = 1.0f;
    for (float d = 400.0f; d < 3600.0f; d += 1.0f) {
        const float s = share(d);
        CHECK(s <= last + 1e-5f);
        CHECK(last - s < 0.006f);
        last = s;
    }
    for (float d : { 700.0f, 1000.0f, 1500.0f, 2000.0f, 2800.0f })
        CHECK(share(d) == Approx(veglod::wood_share(d * 1.07f)).margin(0.05f));      // (the fade band: a tree is half gone 7 % before its reach)
    CHECK(share(3500.0f) == Approx(0.05f).margin(0.002f));
}

TEST_CASE("veglod: the home tile's trees thin as the streamed woods do", "[veglod]") {
    // By a number of the tree's own: the share present follows wood_share, nothing goes at once.
    const int n = 4000;
    auto share = [&](float d) {
        double s = 0.0;
        for (int i = 0; i < n; ++i) s += veglod::presence_reach(veglod::home_reach((float(i) + 0.5f) / float(n)), d);
        return float(s / double(n));
    };
    CHECK(share(veglod::kFullTo * veglod::kReachBand) == Approx(1.0f));
    float last = 1.0f;
    for (float d = 400.0f; d < 3600.0f; d += 1.0f) {
        const float s = share(d);
        CHECK(s <= last + 1e-5f);
        CHECK(last - s < 0.006f);
        last = s;
    }
    for (float d : { 700.0f, 1000.0f, 1500.0f, 2000.0f, 2800.0f })
        CHECK(share(d) == Approx(veglod::wood_share(d * 1.07f)).margin(0.05f));
    CHECK(share(3500.0f) == Approx(0.05f).margin(0.002f));
    CHECK(veglod::home_reach(0.01f) == 0.0f);                       // one in twenty stands to the draw distance
    CHECK(veglod::home_reach(0.999f) == Approx(veglod::kFullTo).margin(2.0f));
}

TEST_CASE("veglod: the ground takes the field's colour as the meadow's clumps go", "[veglod]") {
    // 12 px at 720 lines and an 80 degree view: the limit as height over distance.
    const float lim = 12.0f / veglod::pixels_per_radian(720.0f);
    CHECK(veglod::meadow_gone(5.0f, lim) == 0.0f);                  // close by every clump stands
    CHECK(veglod::meadow_gone(100.0f, 0.0f) == 0.0f);               // no cut, nothing gone
    float last = 0.0f, first = -1.0f;
    for (float d = 1.0f; d < 230.0f; d += 0.25f) {
        const float g = veglod::meadow_gone(d, lim);
        CHECK(g >= 0.0f); CHECK(g <= 1.0f);
        CHECK(g - last < 0.03f);                                    // no step: no ring where the blend starts
        CHECK(g >= last - 0.03f);                                   // (the clumps left grow with distance: it may give a little back)
        if (g > 0.0f && first < 0.0f) first = d;
        last = g;
    }
    CHECK(first > 20.0f); CHECK(first < 80.0f);                     // the cut starts some 45 m out at this size
    CHECK(veglod::meadow_gone(220.0f, lim) > 0.8f);                 // far off the ground is the field
    // A finer picture pushes the cut out.
    CHECK(veglod::meadow_gone(60.0f, 12.0f / veglod::pixels_per_radian(2160.0f)) == 0.0f);
    // The limit rides in the field's frayed edge without changing it.
    for (float fray : { 0.0f, 12.5f, 30.0f })
        for (float l : { 0.0f, 0.004f, 0.028f, 0.1f }) {
            const float w = veglod::pack_field_w(fray, l);
            CHECK(std::floor(w * 2.0f) * 0.5f == fray);
            CHECK((w * 2.0f - std::floor(w * 2.0f)) * 0.5f == Approx(l).margin(1e-4f));
        }
}

TEST_CASE("veglod: the field's limit for the ground follows the settings' view only", "[veglod]") {
    // What the scene block carries (and the baked ground texture hashes): 12 px at 720 lines, 80 degrees.
    const float fov = 1.3962634f;
    CHECK(veglod::field_limit(12.0f, 720.0f, fov) == Approx(12.0f / veglod::pixels_per_radian(720.0f)).epsilon(1e-6));
    // The same call gives the same bits: nothing else goes in (the frame's projection used to).
    CHECK(veglod::field_limit(12.0f, 720.0f, fov) == veglod::field_limit(12.0f, 720.0f, fov));
    // A finer picture and a narrower setting push the cut out; no cut stays no cut; a window of no height is safe.
    CHECK(veglod::field_limit(12.0f, 1440.0f, fov) == Approx(0.5f * veglod::field_limit(12.0f, 720.0f, fov)).epsilon(1e-5));
    CHECK(veglod::field_limit(12.0f, 720.0f, 1.0f) < veglod::field_limit(12.0f, 720.0f, fov));
    CHECK(veglod::field_limit(0.0f, 720.0f, fov) == 0.0f);
    CHECK(std::isfinite(veglod::field_limit(12.0f, 0.0f, fov)));
    // It fits the fraction it rides in at every size and view the game offers.
    for (float h : { 360.0f, 720.0f, 1440.0f, 2160.0f })
        for (float f : { 0.6f, 1.0f, fov, 1.9f }) CHECK(veglod::field_limit(12.0f, h, f) < 0.24f);
}

TEST_CASE("veglod: the turf thins with distance as the meadow does", "[veglod]") {
    const veglod::GrassThin& T = veglod::kTurfThin;
    // Close by (to where the thinning starts, 9 m): every clump, each exactly as large as before.
    for (float d = 0.0f; d <= T.fade0 * T.range; d += 0.25f) {
        CHECK(veglod::thin_drawn(T, d) == 1.0f);
        CHECK(veglod::thin_size(T, d) == Approx(veglod::old_turf_size(d, T.range)).epsilon(1e-5));
    }
    // Beyond, the cover stays what it was where the thinning starts while the clumps that stand thin out
    // (no ring: the size of the kept ones has no step), down to the kept fifth.
    const float g0 = veglod::thin_size(T, T.fade0 * T.range);
    float last = g0;
    for (float d = T.fade0 * T.range; d < T.range; d += 0.25f) {
        if (veglod::thin_ramp(T, d) > 0.2f) CHECK(veglod::thin_cover(T, d) == Approx(g0 * g0).epsilon(1e-4));
        const float s = veglod::thin_size(T, d);
        CHECK(s - last < 0.02f); CHECK(s >= last - 1e-5f);
        last = s;
    }
    CHECK(veglod::thin_drawn(T, T.fade1 * T.range + 1.0f) == Approx(T.share));
    // The meadow's numbers are what they were (its old growth term was never applied in this branch).
    for (float d = 0.0f; d < veglod::kMeadowRange; d += 1.0f)
        CHECK(veglod::thin_size(veglod::kMeadowThin, d) == Approx(veglod::meadow_growth(d)).epsilon(1e-5));
    // Fewer clumps: far fewer past ~20 m at 720 lines (the old turf's grown clumps all passed the
    // size cut), still fewer at 1440, and the same within 9 m.
    for (float lines : { 720.0f, 1440.0f }) {
        const float ppm = veglod::pixels_per_radian(lines);
        const double old_n = veglod::turf_clumps(false, 0.0f, 75.0f, ppm, 9.0f), new_n = veglod::turf_clumps(true, 0.0f, 75.0f, ppm, 9.0f);
        CHECK(new_n < (lines < 1000.0f ? 0.8 : 0.7) * old_n);                                       // (720: 0.77, 1440: 0.64)
        CHECK(veglod::turf_clumps(true, 22.0f, 48.0f, ppm, 9.0f) < 0.55 * veglod::turf_clumps(false, 22.0f, 48.0f, ppm, 9.0f));      // (0.52, 0.37)
        CHECK(veglod::turf_clumps(true, 0.0f, 9.0f, ppm, 9.0f) == Approx(veglod::turf_clumps(false, 0.0f, 9.0f, ppm, 9.0f)).epsilon(1e-6));
        // The kept clumps are grown by the thinning and then by the size cut up to the limit's height. Where the cut
        // works (30 m on at 720 lines) they are at most 12 % taller than the old turf's: at the meadow's 12 px a third
        // taller there and stood out of the flower field as a green band. Nearer, or at 1440 lines before the cut works,
        // the kept fifth stands up to 1.8 x the old height at most (the meadow's rule: what stands keeps the cover).
        for (float d = 9.0f; d < 70.0f; d += 0.5f) {
            const float h = T.height * 0.85f;
            auto drawn_h = [&](float size) { const float hpx = h * size / d * ppm; return hpx >= 9.0f ? h * size : 9.0f * d / ppm; };
            const float now = drawn_h(veglod::thin_size(T, d)), was = drawn_h(std::max(veglod::old_turf_size(d, T.range), 1e-3f));
            CHECK(now <= 1.8f * was);
            if (lines < 1000.0f && d >= 30.0f) CHECK(now <= 1.12f * was);
        }
    }
}

TEST_CASE("veglod: the turf is left out under a flower field, blended at its edge", "[veglod]") {
    for (float d = 0.0f; d < veglod::kTurfFieldCut0; d += 0.25f)
        for (float fw = 0.0f; fw <= 1.0f; fw += 0.05f) CHECK(veglod::turf_field_keep(fw, d) == 1.0f);       // near by: as it was
    for (float d = 0.0f; d < 75.0f; d += 0.25f) {
        CHECK(veglod::turf_field_keep(0.0f, d) == 1.0f);                                               // outside a field: as it was
        float last = 1.0f;
        for (float fw = 0.0f; fw <= 1.0001f; fw += 0.01f) {
            const float k = veglod::turf_field_keep(fw, d);
            CHECK(k + fw >= 0.999f);                       // the meadow (by fw) and the turf left: never a bald band
            CHECK(last - k <= 0.0101f);                    // across the frayed edge: no step
            last = k;
        }
    }
    CHECK(veglod::turf_field_keep(1.0f, 20.0f) == 0.0f);                                               // inside, beyond 14 m: none
}

TEST_CASE("veglod: the grass placement has no rows", "[veglod]") {
    // The turf's cells (half side 25 m, 6750 points of 5 clumps each), four of them, away from the axes.
    const float cs = 25.0f;
    const uint32_t per_cell = 6750u * 5u, kind = 977u;
    const float mids[4][2] = { { 75.0f, 75.0f }, { 125.0f, 75.0f }, { 75.0f, 125.0f }, { 125.0f, 125.0f } };
    std::vector<float> kx, kz, ox, oz;      // the kept fifth now, and as the old pick chose it
    std::vector<float> all_x[4], all_z[4];
    for (int c = 0; c < 4; ++c) {
        const int cx = int(std::lround(mids[c][0] / cs)), cz = int(std::lround(mids[c][1] / cs));
        for (uint32_t n = 0; n < per_cell; ++n) {
            float x, z;
            veglod::cl_candidate(mids[c][0], mids[c][1], cs, n, kind, x, z);
            all_x[c].push_back(x); all_z[c].push_back(z);
            if (veglod::cl_keep_pick(cx, cz, n, kind) < 0.2f) { kx.push_back(x); kz.push_back(z); }
            if (veglod::cl_old_pick(x, z) < 0.2f) { ox.push_back(x); oz.push_back(z); }
        }
    }
    CHECK(double(kx.size()) / (4.0 * per_cell) == Approx(0.2).margin(0.005));
    // Rows show as a strong Fourier component of the kept clumps' positions: |mean exp(2 pi i k.p)|.
    auto power = [](const std::vector<float>& x, const std::vector<float>& z, float kxv, float kzv) {
        double re = 0.0, im = 0.0;
        for (size_t i = 0; i < x.size(); ++i) { const double ph = 6.283185307 * (double(kxv) * x[i] + double(kzv) * z[i]); re += std::cos(ph); im += std::sin(ph); }
        return std::sqrt(re * re + im * im) / double(x.size());
    };
    CHECK(power(ox, oz, 0.7548776f, 0.5698403f) > 0.5);              // the old pick: one plane wave a metre long
    double worst = 0.0;
    for (float len : { 0.25f, 0.5f, 0.75f, 0.9463f, 1.0f, 1.5f, 2.0f })
        for (int a = 0; a < 180; a += 2) {
            const float r = float(a) * 3.14159265f / 180.0f;
            worst = std::max(worst, power(kx, kz, len * std::cos(r), len * std::sin(r)));
        }
    CHECK(worst < 0.03);                                             // now: no direction, no spacing stands out
    // Neighbouring cells no longer hold the same pattern shifted by a cell side.
    double same = 0.0;
    for (uint32_t n = 0; n < per_cell; n += 97u)
        same += std::hypot(all_x[1][n] - all_x[0][n] - 2.0f * cs, all_z[1][n] - all_z[0][n]) < 0.05f ? 1.0 : 0.0;
    CHECK(same / double(per_cell / 97u + 1u) < 0.01);
}

TEST_CASE("veglod: the reach rides in the archetype number without changing it", "[veglod]") {
    for (int arch = 0; arch < 96; ++arch)
        for (float r : { 0.0f, 150.0f, 559.0f, 809.0f, 1309.0f, 2509.0f, 3209.0f, 4096.0f }) {
            const float y = veglod::encode_reach(arch, r);
            CHECK(veglod::decode_arch(y) == arch);                  // what every reader does: uint(y + 0.5)
            CHECK(veglod::decode_reach(y) == Approx(r).margin(0.5f));
        }
    CHECK(veglod::decode_reach(17.0f) == 0.0f);                     // the home tile's plants: no reach
}

TEST_CASE("veglod: the far turf carries the turf on past 75 m by the quality's grass distance", "[veglod][grassfar]") {
    // The near turf is what it was at every setting; the far ring only where the grass distance reaches past it.
    for (float g : { 60.0f, 100.0f, 150.0f, 220.0f, 350.0f }) CHECK(veglod::near_turf_range(g) == std::clamp(g, 24.0f, 75.0f));
    CHECK(veglod::far_turf_range(60.0f) == 0.0f);                   // low: no far ring (cheap stays cheap)
    CHECK(veglod::far_turf_range(80.0f) == 0.0f);                   // (not worth a dispatch for 5 m)
    CHECK(veglod::far_turf_range(100.0f) == Approx(160.0f));      // (2026-12-11: 1.6 x the grass distance - twice as far as it was seen)
    CHECK(veglod::far_turf_range(150.0f) == Approx(240.0f));
    CHECK(veglod::far_turf_range(220.0f) == Approx(352.0f));
    CHECK(veglod::far_turf_range(350.0f) == Approx(560.0f));      // insane: 560 m (was 300)
    CHECK(veglod::far_turf_range(500.0f) == veglod::kFarTurfMax); // (the placement's own limit)
    CHECK(veglod::far_turf_range(350.0f, 0.0f) == 0.0f);            // VIBE_GRASS_FAR=0: as before
    CHECK(veglod::far_turf_range(60.0f, 200.0f) == 200.0f);         // VIBE_GRASS_FAR=<m> overrides the setting
    // It dissolves in exactly where the near turf dissolves out: the two add up to one at every distance of the band.
    for (float g : { 100.0f, 350.0f }) {
        const float R = veglod::near_turf_range(g), band = veglod::kTurfThin.band * R;
        const float a = veglod::far_turf_fade_in0(g), b = veglod::far_turf_fade_in1(g);
        CHECK(a == Approx(R - band)); CHECK(b == Approx(R));
        for (float d = a; d <= b; d += 0.1f) {
            const float near_out = 1.0f - veglod::saturate((d - (R - band)) / band), far_in = veglod::saturate((d - a) / (b - a));
            CHECK(near_out + far_in == Approx(1.0f).margin(1e-5));
        }
    }
    // Its clumps are the near turf's kept share: as many a square metre and as large, so the cover has no step.
    const veglod::GrassThin& T = veglod::kTurfThin;
    CHECK(veglod::far_turf_growth() == Approx(veglod::thin_size(T, T.range - 0.1f)).epsilon(1e-5));
    CHECK(veglod::far_turf_candidates() * veglod::far_turf_growth() * veglod::far_turf_growth() ==
          Approx(veglod::thin_cover(T, T.range - 0.1f)).epsilon(1e-4));
    // What it costs: past where the size cut starts the clumps drawn grow with the logarithm of the range. At 720 lines
    // (the cut from ~38 m) 75 .. 300 m draws about twice what 37.5 .. 75 m does today, 75 .. 150 m about as much; at
    // 1440 lines (the cut from ~76 m) 3.8 x and 1.9 x - the kept band is not thinned at all there today.
    for (float lines : { 720.0f, 1440.0f }) {
        const float ppm = veglod::pixels_per_radian(lines);
        const double today = veglod::kept_turf_clumps(37.5f, 75.0f, ppm, 9.0f);
        CHECK(veglod::kept_turf_clumps(75.0f, 300.0f, ppm, 9.0f) < (lines < 1000.0f ? 2.1 : 4.0) * today);
        CHECK(veglod::kept_turf_clumps(75.0f, 150.0f, ppm, 9.0f) < (lines < 1000.0f ? 1.05 : 2.0) * today);
        // The far ring's limit rising to 1.7 x by 190 m (as it was to 2026-12-11): about half the instances (the cover is the same).
        const double ring300_old = veglod::kept_turf_clumps(75.0f, 300.0f, ppm, 9.0f, true, 1.7f);
        CHECK(ring300_old < (lines < 1000.0f ? 1.2 : 2.2) * today);       // (720: 1.12 x, 1440: 2.1 x - against 2.0 x and 3.8 x with a flat limit)
        // TWICE AS FAR (2026-12-11): the ring to 560 m with its limit rising to 2.2 x draws no more than the ring to 300 m did
        // with 1.7 x (the model: 0.95 x at 720, 1112 and 1440 lines) - the same instances, spread twice as far.
        CHECK(veglod::kept_turf_clumps(75.0f, 560.0f, ppm, 9.0f, true) <= 1.0 * ring300_old);
    }
    // The limit starts at the near kind's (no step at the band) and rises without a step.
    CHECK(veglod::far_turf_limit(75.0f, 75.0f, 9.0f) == Approx(9.0f));
    CHECK(veglod::far_turf_limit(300.0f, 75.0f, 9.0f) == Approx(9.0f * veglod::kFarTurfLimit));
    for (float d = 75.0f; d < 300.0f; d += 0.5f) CHECK(veglod::far_turf_limit(d + 0.5f, 75.0f, 9.0f) - veglod::far_turf_limit(d, 75.0f, 9.0f) < 0.08f);      // (at most 0.072 px a half metre with the 2.2 x top)
}

TEST_CASE("veglod: grass clumps fade at the size cut instead of popping", "[veglod][grassfar]") {
    // The mean opacity over the clumps' numbers is the share (the cover the hard cut gave) up to 0.6, and a little
    // more toward a share of 1, where it reaches 1.
    for (float s = 0.01f; s <= 1.0f; s += 0.01f) {
        double sum = 0.0; const int n = 20000;
        for (int i = 0; i < n; ++i) sum += veglod::cut_fade(s, (float(i) + 0.5f) / float(n));
        if (s <= 0.6f) CHECK(sum / n == Approx(s).margin(2e-3));
        else { CHECK(sum / n >= s - 2e-3); CHECK(sum / n <= s + 0.1); }
    }
    // No step where the cut begins: at a share of 1 every clump is whole.
    for (float u = 0.0f; u < 1.0f; u += 0.01f) CHECK(veglod::cut_fade(1.0f, u) == 1.0f);
    // A clump's opacity changes smoothly as its share does (the camera walking toward it): no jump of more than a few
    // per cent for a 0.5 % change of the share, anywhere - the hard cut jumped from 0 to 1.
    for (float u = 0.005f; u < 1.0f; u += 0.0137f)
        for (float s = 0.02f; s < 1.0f; s *= 1.005f)
            CHECK(std::abs(veglod::cut_fade(s * 1.005f, u) - veglod::cut_fade(s, u)) < 0.04f);
    // The thinning's end: dissolved out by a fifth of the size (where the clump was dropped), whole from two fifths.
    CHECK(veglod::thin_fade(0.2f) == 0.0f); CHECK(veglod::thin_fade(0.4f) == 1.0f);
    CHECK(veglod::thin_fade(0.3f) == Approx(0.5f));
}
