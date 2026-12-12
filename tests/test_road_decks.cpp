// Road decks and bridge ends for the physics (engine/bridge_deck.h) and the tyre tracks in the soil
// (engine/soil_tracks.h). 2026-12-05.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/bridge_deck.h"
#include "engine/soil_tracks.h"
#include "engine/ramp_gore.h"
#include "engine/ramp_taper.h"
#include "engine/road_walk.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace vibe;

namespace {
// A deck as bridges.cpp lays it out: stations 2 m apart along a line `yaw` off the x axis, climbing `grade`.
std::vector<bridge_deck::Station> deck_line(float yaw, float grade, float len) {
    std::vector<bridge_deck::Station> st;
    const glm::vec3 t(std::cos(yaw), 0.0f, std::sin(yaw)), r(-t.z, 0.0f, t.x);
    for (float s = 0.0f; s <= len + 1e-3f; s += 2.0f) st.push_back({ glm::vec3(100.0f, 30.0f, -50.0f) + t * s + glm::vec3(0.0f, grade * s, 0.0f), r });
    return st;
}
// The old colliders (before 2026-12-05): a box axis-aligned round each metre of deck, its top 5.5 cm under the crown.
float old_box_top_under(const bridge_deck::Section& S, float yaw, float grade, float len, glm::vec2 q) {
    const glm::vec3 t(std::cos(yaw), 0.0f, std::sin(yaw)), r(-t.z, 0.0f, t.x);
    float best = -1e9f;
    for (float s = 0.0f; s <= len; s += 1.0f) {
        const glm::vec3 p = glm::vec3(100.0f, 30.0f, -50.0f) + t * s + glm::vec3(0.0f, grade * s, 0.0f);
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (float a : { -S.half, S.half }) for (float c : { -0.5f, 0.5f }) { const glm::vec3 w = p + r * a + t * c; lo = glm::min(lo, glm::vec2(w.x, w.z)); hi = glm::max(hi, glm::vec2(w.x, w.z)); }
        if (q.x >= lo.x && q.x <= hi.x && q.y >= lo.y && q.y <= hi.y) best = std::max(best, p.y - S.cf * 0.5f);
    }
    return best;
}
}  // namespace

TEST_CASE("a deck's colliders are the deck as drawn: no step under a wheel, on any heading and grade", "[roads][deck]") {
    bridge_deck::Section S;
    S.pave = 0.42f * 5.5f; S.half = S.pave + 0.55f; S.cf = 0.11f;      // (a ramp's deck: bridges.cpp, width class 0.42)
    for (float yaw : { 0.0f, 0.6f, 0.785f }) for (float grade : { 0.0f, 0.06f, -0.075f }) {
        const float len = 60.0f;
        std::vector<glm::vec3> tris;
        bridge_deck::collider_tris(deck_line(yaw, grade, len), S, tris);
        REQUIRE(!tris.empty());
        const glm::vec3 t(std::cos(yaw), 0.0f, std::sin(yaw)), r(-t.z, 0.0f, t.x);
        float worst_new = 0.0f, worst_old = 0.0f;
        for (float s = 4.0f; s <= len - 4.0f; s += 0.25f)
            for (float o = -S.pave + 0.1f; o <= S.pave - 0.1f; o += 0.3f) {
                const glm::vec3 c = glm::vec3(100.0f, 30.0f, -50.0f) + t * s + glm::vec3(0.0f, grade * s, 0.0f) + r * o;
                const float drawn = c.y + bridge_deck::top_at(S, o);
                float h = 0.0f;
                REQUIRE(bridge_deck::highest_under(tris, c.x, c.z, drawn + 0.5f, h));
                worst_new = std::max(worst_new, std::abs(h - drawn));
                worst_old = std::max(worst_old, old_box_top_under(S, yaw, grade, len, glm::vec2(c.x, c.z)) - drawn);
            }
        INFO("yaw " << yaw << " grade " << grade << ": new " << worst_new << " m, the old boxes stood " << worst_old << " m over the road");
        REQUIRE(worst_new < 0.002f);                         // the wheel's ground is the drawn surface
        if (yaw > 0.3f && std::abs(grade) > 0.03f) REQUIRE(worst_old > 0.10f);      // (what was wrong: a step of a hand's height and more)
    }
}

TEST_CASE("a deck's parapets stand on both edges and nothing stands on the road", "[roads][deck]") {
    bridge_deck::Section S;
    std::vector<glm::vec3> tris;
    bridge_deck::collider_tris(deck_line(0.3f, 0.04f, 20.0f), S, tris);
    // no face that looks up lies above the walkway's level anywhere inside the parapets but the parapets' tops
    const glm::vec3 t(std::cos(0.3f), 0.0f, std::sin(0.3f)), r(-t.z, 0.0f, t.x);
    for (float o = -S.half + 0.3f; o <= S.half - 0.3f; o += 0.1f) {
        const glm::vec3 c = glm::vec3(100.0f, 30.0f, -50.0f) + t * 10.0f + glm::vec3(0.0f, 0.4f, 0.0f) + r * o;
        float h = 0.0f;
        REQUIRE(bridge_deck::highest_under(tris, c.x, c.z, c.y + 3.0f, h));
        REQUIRE(h <= c.y - S.cf + S.kerb + 1e-3f);
    }
    // the parapet's top 1.15 m over the walkway on each side
    for (float sd : { -1.0f, 1.0f }) {
        const glm::vec3 c = glm::vec3(100.0f, 30.0f, -50.0f) + t * 10.0f + glm::vec3(0.0f, 0.4f, 0.0f) + r * (sd * (S.half - S.rail_in));
        float h = 0.0f;
        REQUIRE(bridge_deck::highest_under(tris, c.x, c.z, c.y + 3.0f, h));
        REQUIRE(h == Catch::Approx(c.y - S.cf + S.kerb + S.rail_h).margin(1e-3));
    }
}

TEST_CASE("a bridge's ends: the shelf runs under the deck, the deck answers for its overrun", "[roads][deck]") {
    // a bridge over water from 100 to 196 m along its line
    REQUIRE(!bridge_deck::field_far(100.0f, 196.0f, 0, 103.0f));       // (the road's shelf still there, under the deck)
    REQUIRE(bridge_deck::field_far(100.0f, 196.0f, 0, 110.0f));
    REQUIRE(!bridge_deck::field_far(100.0f, 196.0f, 0, 193.0f));
    REQUIRE(bridge_deck::on_deck(100.0f, 196.0f, 0, 95.0f));          // (the deck's overrun onto the land)
    REQUIRE(!bridge_deck::on_deck(100.0f, 196.0f, 0, 93.0f));
    REQUIRE(bridge_deck::on_deck(100.0f, 196.0f, 0, 201.0f));
    // the shelf's fade (one 4 m texel of the field either side of where "far" begins) lies under the drawn deck
    REQUIRE(bridge_deck::kShelfIn >= 4.0f);
    REQUIRE(bridge_deck::kOn >= 4.0f);
    // a short bridge keeps half of itself "far"
    REQUIRE(bridge_deck::field_far(100.0f, 116.0f, 0, 108.0f));
    // flyovers (1) and slip lanes (2) as before; a cover (3) is never one
    REQUIRE(bridge_deck::field_far(100.0f, 196.0f, 1, 100.5f));
    REQUIRE(!bridge_deck::on_deck(100.0f, 196.0f, 1, 99.0f));
    REQUIRE(!bridge_deck::on_deck(100.0f, 196.0f, 3, 150.0f));
    // VIBE_OLD_BRIDGE_ENDS: as before
    REQUIRE(bridge_deck::field_far(100.0f, 196.0f, 0, 100.5f, true));
    REQUIRE(!bridge_deck::on_deck(100.0f, 196.0f, 0, 99.0f, true));
}

TEST_CASE("a flyover's foot is square, a deck's section runs out over its overrun", "[roads][deck]") {
    // the road in the ground ends square where its flyover begins and ends - not at a bridge over water or a slip lane
    REQUIRE(bridge_deck::square_end(100.0f, 300.0f, 1, 100.0f));
    REQUIRE(bridge_deck::square_end(100.0f, 300.0f, 1, 300.2f));
    REQUIRE(!bridge_deck::square_end(100.0f, 300.0f, 1, 150.0f));
    REQUIRE(!bridge_deck::square_end(100.0f, 300.0f, 0, 100.0f));
    REQUIRE(!bridge_deck::square_end(100.0f, 300.0f, 2, 100.0f));
    // the abutment holds the texel of the field in which the shelf ends
    REQUIRE(bridge_deck::kAbutIn >= 4.0f);

    // THE DECK'S SECTION over its overrun: whole from the span's end inward, nothing left of walkway, kerb and parapet at its end
    REQUIRE(bridge_deck::end_taper(94.0f, 306.0f, 6.0f, 94.0f) == 0.0f);
    REQUIRE(bridge_deck::end_taper(94.0f, 306.0f, 6.0f, 100.0f) == 1.0f);
    REQUIRE(bridge_deck::end_taper(94.0f, 306.0f, 6.0f, 200.0f) == 1.0f);
    REQUIRE(bridge_deck::end_taper(94.0f, 306.0f, 6.0f, 306.0f) == 0.0f);
    bridge_deck::Section S;
    const bridge_deck::Section E = bridge_deck::section_at(S, 0.0f);
    REQUIRE(E.half == S.pave); REQUIRE(E.kerb == 0.0f); REQUIRE(E.rail_h == 0.0f);
    // the colliders follow: at the tapered end nothing stands over the asphalt's edge level, mid-deck the parapet stands
    std::vector<bridge_deck::Station> st = deck_line(0.0f, 0.0f, 20.0f);
    for (bridge_deck::Station& P : st) P.w = bridge_deck::end_taper(0.0f, 1e6f, 6.0f, P.p.x - 100.0f);
    std::vector<glm::vec3> tris;
    bridge_deck::collider_tris(st, S, tris);
    float h = 0.0f;
    const float z_edge = -50.0f + (S.half - S.rail_in);      // (deck_line at yaw 0: across is +z)
    REQUIRE(bridge_deck::highest_under(tris, 110.0f, z_edge, 40.0f, h));
    REQUIRE(h == Catch::Approx(30.0f - S.cf + S.kerb + S.rail_h).margin(1e-3));
    if (bridge_deck::highest_under(tris, 100.3f, z_edge, 40.0f, h)) REQUIRE(h < 30.0f - S.cf + 0.2f);
    REQUIRE(bridge_deck::highest_under(tris, 100.3f, -50.0f, 40.0f, h));          // (the asphalt is there to the last metre)
    REQUIRE(h == Catch::Approx(30.0f).margin(1e-3));
}

TEST_CASE("tyre tracks in soil: a pass adds the same wear at any speed, a standing wheel none", "[roads][tracks]") {
    // A place on the ground at x = 0; a wheel of 15 cm half width rolls along x through it at v m/s, 60 frames a second;
    // each frame its capsule runs from where it is back along this frame's move (track_stamp.comp).
    // [ruts 2026-12-05] the rule now (soil_field.h stamp, track_coarse.comp): a frame's capsule adds to a place only when the
    // wheel's middle passes it in this frame's move ([b, a): once a pass) - exactly press x cover at any speed or frame rate.
    const soil_tracks::Press pr = soil_tracks::press_of(soil_tracks::Ground::Field, 0.0f);
    auto pass = [&](float v, float lateral) {
        const float r = 0.15f, dt = 1.0f / 60.0f;
        float W = 0.0f;
        for (float x = -1.0f; x < 1.0f; x += v * dt) {
            const float a = x, b = x - v * dt;
            const float u = (0.0f - b) / (a - b);
            if (u < 0.0f || u >= 1.0f) continue;
            const float d = std::abs(lateral);
            if (d >= r) continue;
            W = soil_tracks::wear_add(W, pr.press, pr.cap, soil_tracks::cover(d, r));
        }
        return W;
    };
    const float w1 = pass(1.0f, 0.0f), w5 = pass(5.0f, 0.0f), w20 = pass(20.0f, 0.0f);
    INFO("one pass at 1 / 5 / 20 m/s: " << w1 << " / " << w5 << " / " << w20);
    for (float w : { w1, w5, w20 }) REQUIRE(w == Catch::Approx(pr.press));
    REQUIRE(pass(5.0f, 0.2f) == 0.0f);                                   // (beside the tyre: nothing)
    REQUIRE(pass(5.0f, 0.1f) < pr.press);                                // (its edge: less)
    // ruts on grass: about 1.6 cm after one pass, never pressed more than 3.5 cm (engine/soil_tracks.h press_of)
    REQUIRE(soil_tracks::soil_depth(pr.press) == Catch::Approx(0.0165f).margin(0.002));
    REQUIRE(soil_tracks::soil_depth(pr.cap) == Catch::Approx(0.035f).margin(0.001));
    REQUIRE(soil_tracks::wear_add(pr.cap - 0.01f, 1.0f, pr.cap, 1.0f) == pr.cap);
    REQUIRE(soil_tracks::wear_add(pr.cap + 1.0f, 1.0f, pr.cap, 1.0f) == pr.cap + 1.0f);     // (a deeper rut from another kind is kept)
    // they fade over minutes: a third of it left after ten
    REQUIRE(soil_tracks::wear_fade(3.0f, 600.0f) == Catch::Approx(3.0f / std::exp(1.0f)).margin(1e-3));
}

#include "engine/road_profile.h"

TEST_CASE("a climb between two fixed levels: an even grade, eased, and the approach to a landing kept to its limit", "[roads][profile]") {
    // the hospital's road: 8 m up over 52 m, eased over 6 m at each end
    const float L = 52.0f, e = 6.0f, rise = 8.0f;
    float steepest = 0.0f, prev = 0.0f;
    for (float x = 0.25f; x <= L; x += 0.25f) {
        const float y = rise * road_profile::eased_even(x, L, e);
        steepest = std::max(steepest, (y - prev) / 0.25f);
        REQUIRE(y >= prev - 1e-5f);                     // (never down)
        prev = y;
    }
    REQUIRE(road_profile::eased_even(0.0f, L, e) == Catch::Approx(0.0f).margin(1e-6));
    REQUIRE(road_profile::eased_even(L, L, e) == Catch::Approx(1.0f).margin(1e-5));
    REQUIRE(steepest == Catch::Approx(rise / (L - e)).margin(0.005));      // 17.4 %
    REQUIRE(steepest * 0.5f < 0.10f);                                       // (the probe's step: 10 cm in half a metre)
    // (a smoothstep over the same way: 1.5 x the mean - 23 %, and the old road's over 70 % of it: 34 %)
    REQUIRE(1.5f * rise / L > 0.20f);

    // the castle lane's landing: points 8 m apart, the last two level at the gate's height, the lane below coming up
    // 2.4 m in its last 22 m - a 26 % pitch before. Limited to 12 %: nothing steeper, the far points untouched.
    std::vector<float> h = { 31.8f, 32.76f, 33.72f, 34.0f, 34.0f, 36.4f, 36.4f };
    const std::vector<float> run(h.size() - 1, 8.0f);
    std::vector<bool> fixed(h.size(), false); fixed[5] = fixed[6] = true;
    road_profile::limit_to_fixed(h, run, fixed, 0.12f);
    for (size_t i = 0; i + 1 < h.size(); ++i) REQUIRE(std::abs(h[i + 1] - h[i]) / 8.0f <= 0.12f + 1e-4f);
    REQUIRE(h[0] == 31.8f); REQUIRE(h[1] == 32.76f); REQUIRE(h[2] == 33.72f);
    REQUIRE(h[5] == 36.4f);
    REQUIRE(h[4] == Catch::Approx(36.4f - 0.96f));
}

// [marks 2026-12-05] The owner: "there are no dirt marks when driving on dirt road". The marks' colour goes by the wear
// (soil_tracks::mark, track_soil.glsl track_soil_mark), not by the depth a dirt road's packed body leaves (60 %).
TEST_CASE("tyre tracks in soil: one pass of a car marks the ground clearly, a walker faintly, and it fades over minutes", "[roads][tracks]") {
    using namespace vibe;
    // [ruts 2026-12-05] by the wear itself (the kinds of ground press differently: a compacted road's rut is shallow)
    using soil_tracks::Ground;
    const float firm = soil_tracks::mark(soil_tracks::press_of(Ground::Firm, 0.0f).press);
    const float one_pass = soil_tracks::mark(soil_tracks::press_of(Ground::Field, 0.0f).press);
    REQUIRE(one_pass > 0.95f);                                                          // (a car in a field: one pass marks fully)
    REQUIRE(firm > 0.9f);                                                               // (the haul road: 1 cm deep, still clearly marked)
    REQUIRE(soil_tracks::mark(soil_tracks::kFootPress) < 0.3f);                         // (a walker's path stays faint)
    REQUIRE(soil_tracks::mark(0.0f) == 0.0f);
    // fading slowly: still clearly there after five minutes, a third left after ten, almost gone after half an hour
    const float w1 = soil_tracks::press_of(Ground::Loose, 0.0f).press;
    REQUIRE(soil_tracks::mark(soil_tracks::wear_fade(w1, 300.0f)) > 0.6f);
    const float ten = soil_tracks::mark(soil_tracks::wear_fade(0.5f, 600.0f));
    REQUIRE(ten > 0.3f);
    REQUIRE(ten < 0.8f);
    REQUIRE(soil_tracks::mark(soil_tracks::wear_fade(w1, 1800.0f)) < 0.2f);
    // the grass along the wheel's line is held down while the mark lasts
    REQUIRE(soil_tracks::grass_down(1.0f) == Catch::Approx(soil_tracks::kGrassDownMax));
    REQUIRE(soil_tracks::grass_down(0.0f) == 0.0f);
    for (float w = 0.0f; w < soil_tracks::kWearMax; w += 0.25f)
        REQUIRE(soil_tracks::mark(w + 0.25f) >= soil_tracks::mark(w));
}

// [marks 2026-12-05] THE ROOT CAUSE: the wear is stored as a half float and the GPU rounds toward zero when it writes one.
// A fade of exp(-dt / 600) every frame is under the half float's spacing - each frame took a whole step off, and the
// ruts were gone in seconds. In steps of soil_tracks::kFadeStepSeconds the stored wear fades as it should.
#include <cstdint>
#include <cstring>
static float half_rtz(float v) {          // (a float as a half float rounded toward zero: 10 bits of mantissa kept)
    uint32_t b; std::memcpy(&b, &v, 4);
    b &= ~((1u << 13) - 1u);
    float r; std::memcpy(&r, &b, 4);
    return r;
}
TEST_CASE("tyre tracks in soil: the fade survives the half float the wear is stored in", "[roads][tracks]") {
    using namespace vibe;
    const float dt = 1.0f / 165.0f;
    float old_w = 1.0f, new_w = 1.0f, acc = 0.0f;
    float old_gone_at = -1.0f;
    for (int f = 1; f <= int(120.0f / dt); ++f) {
        old_w = half_rtz(old_w * std::exp(-dt / soil_tracks::kFadeSeconds));          // (as before: a little every frame)
        new_w = half_rtz(new_w * soil_tracks::fade_step(acc, dt));                     // (now: in steps)
        if (old_gone_at < 0.0f && old_w < 0.25f) old_gone_at = float(f) * dt;
    }
    REQUIRE(old_gone_at > 0.0f);
    REQUIRE(old_gone_at < 20.0f);                                                       // (the owner's "no marks": gone in seconds)
    REQUIRE(new_w == Catch::Approx(soil_tracks::wear_fade(1.0f, 120.0f)).margin(0.01)); // (two minutes on: as the formula says)
    // between the steps the factor is exactly one; a step takes about 1 %, far over the half float's spacing at kWearMax
    float a2 = 0.0f; int steps = 0;
    for (int f = 0; f < 165 * 60; ++f) { const float k = soil_tracks::fade_step(a2, dt); if (k != 1.0f) { ++steps; REQUIRE(k < 0.9902f); REQUIRE(k > 0.98f); } }
    REQUIRE(steps >= 9); REQUIRE(steps <= 10);
    REQUIRE(half_rtz(soil_tracks::kWearMax * 0.99f) < soil_tracks::kWearMax);
}

// [marks2 2026-12-05] The snow's refill through the same half float: in steps of 1 %, and "for ever" stays.
TEST_CASE("tracks: the snow's refill survives the half float too", "[roads][tracks]") {
    using namespace vibe;
    const float dt = 1.0f / 165.0f, tau = 4000.0f;      // (light snowfall: 80 s / 0.02)
    float old_d = 0.1f, new_d = 0.1f, folds = 0.0f;
    for (int f = 0; f < int(60.0f / dt); ++f) {
        old_d = half_rtz(old_d * std::exp(-dt / tau));
        new_d = half_rtz(new_d * soil_tracks::fade_folds(folds, dt, tau));
    }
    REQUIRE(old_d < 0.05f);                                                  // (as it was: half gone in a minute - it should be 1.5 %)
    REQUIRE(new_d == Catch::Approx(0.1f * std::exp(-60.0f / tau)).margin(0.0005));
    float fz = 0.0f;
    for (int f = 0; f < 1000; ++f) REQUIRE(soil_tracks::fade_folds(fz, dt, 1e30f) == 1.0f);   // (lying snow, nothing falling: kept)
    float f6 = 0.0f, d6 = 0.1f;
    for (int f = 0; f < int(30.0f / dt); ++f) d6 = half_rtz(d6 * soil_tracks::fade_folds(f6, dt, 6.0f));
    REQUIRE(d6 == Catch::Approx(0.1f * std::exp(-5.0f)).margin(0.0005));    // (no snow: gone in half a minute, as meant)
}

// [marks2 2026-12-05] The soil's wear in world-anchored tiles: a tile keeps its slot while marked, a lap of the race track
// fits the pool, a full pool gives up the tile marked longest ago, two tiles 4096 m apart share a table entry, faded
// tiles are freed.
TEST_CASE("tyre tracks in the world: the tiles' pool keeps a lap", "[roads][tracks]") {
    using namespace vibe::soil_tracks;
    REQUIRE(kTileM == 64.0f);
    REQUIRE(tile_of(-0.1f) == -1); REQUIRE(tile_of(0.0f) == 0); REQUIRE(tile_of(1162.0f) == 18);
    REQUIRE(table_index(-1, 0) == kTableN - 1); REQUIRE(table_index(kTableN, 1) == kTableN);
    REQUIRE(coarse_radius(0.15f) == kTileTexel);
    TilePool P;
    int ev = -1; bool ch = false;
    const int s0 = P.ensure(18, 36, 0.0, ev, ch);
    REQUIRE(ev == s0); REQUIRE(ch);                                  // (new: cleared, table written)
    REQUIRE(P.ensure(18, 36, 1.0, ev, ch) == s0); REQUIRE(ev == -1); REQUIRE_FALSE(ch);
    // a lap of the race track (x 974..1350, z 2140..2520): its tiles, every one marked, all kept
    int lap = 0;
    for (int tz = tile_of(2140.0f); tz <= tile_of(2520.0f); ++tz)
        for (int tx = tile_of(974.0f); tx <= tile_of(1350.0f); ++tx) { P.ensure(tx, tz, 2.0 + lap, ev, ch); ++lap; }
    REQUIRE(lap <= kPoolSlots);
    for (int tz = tile_of(2140.0f); tz <= tile_of(2520.0f); ++tz)
        for (int tx = tile_of(974.0f); tx <= tile_of(1350.0f); ++tx) REQUIRE(P.find(tx, tz) >= 0);
    // the pool full: the tile marked longest ago goes, the newest stay
    for (int k = 0; P.used() < kPoolSlots; ++k) P.ensure(100 + k, 0, 100.0 + k, ev, ch);
    const int s_old = P.find(tile_of(974.0f), tile_of(2140.0f));
    REQUIRE(s_old >= 0);
    const int s_new = P.ensure(-50, -50, 500.0, ev, ch);
    REQUIRE(s_new == s_old); REQUIRE(ev == s_old);
    REQUIRE(P.find(tile_of(974.0f), tile_of(2140.0f)) == -1);
    REQUIRE(P.find(-50, -50) == s_new); REQUIRE(P.used() == kPoolSlots);
    // two tiles 4096 m apart share an entry: the newer takes it, the older is dropped
    const int s_far = P.ensure(-50 + kTableN, -50, 501.0, ev, ch);
    REQUIRE(P.find(-50, -50) == -1); REQUIRE(P.find(-50 + kTableN, -50) == s_far);
    // faded: freed after kTileLife without a mark
    REQUIRE(P.expire(501.0 + kTileLife - 1.0) < kPoolSlots);
    REQUIRE(P.find(-50 + kTableN, -50) == s_far);
    P.expire(501.0 + kTileLife + 1.0);
    REQUIRE(P.used() == 0);
    for (int t : P.table) REQUIRE(t == -1);
}

// [marks3 2026-12-05] Only wheels on soil claim a tile: a car on the highway claims none, so a lap of the race track
// keeps all its tiles with the highway's traffic beside it (before: the traffic had the 64 slots full in seconds).
TEST_CASE("tyre tracks in the world: a wheel on a hard road claims no tile", "[roads][tracks]") {
    using namespace vibe::soil_tracks;
    REQUIRE_FALSE(claims_tile(false, 1.8f, false));       // (the highway's lane)
    REQUIRE_FALSE(claims_tile(false, 5.6f, false));       // (its edge strip)
    REQUIRE_FALSE(claims_tile(true, 0.0f, true));         // (a dirt track's bridge deck)
    REQUIRE_FALSE(claims_tile(false, 40.0f, true));       // (a bridge's deck)
    REQUIRE(claims_tile(true, 0.5f, false));              // (the race track, a dirt road)
    REQUIRE(claims_tile(false, 6.0f, false));             // (the verge's grass)
    REQUIRE(claims_tile(false, 1e9f, false));             // (a field, no road near)
    // a lap of the race track (x 974..1350, z 2140..2520), then traffic on a highway along x = 1440 for ten minutes:
    // wheels in its two lanes and on its edge strip, every frame of it; the lap's tiles all stay
    auto lane_dist = [](float x) { return std::abs(x - 1440.0f); };      // (the highway's measure, along a line x = 1440)
    TilePool P;
    int ev = -1; bool ch = false;
    std::vector<std::pair<int, int>> lap;
    double now = 0.0;
    for (int tz = tile_of(2140.0f); tz <= tile_of(2520.0f); ++tz)
        for (int tx = tile_of(974.0f); tx <= tile_of(1350.0f); ++tx) { P.ensure(tx, tz, now, ev, ch); lap.push_back({ tx, tz }); now += 1.0; }
    int claimed_by_traffic = 0;
    for (int f = 0; f < 600 * 10; ++f, now += 0.1) {
        for (float x : { 1436.2f, 1443.8f, 1445.4f }) {
            for (float z = 1500.0f; z < 4000.0f; z += 73.0f) {
                const float zz = z + float(f) * 2.5f;
                if (claims_tile(false, lane_dist(x), false)) { P.ensure(tile_of(x), tile_of(zz), now, ev, ch); ++claimed_by_traffic; }
            }
        }
    }
    REQUIRE(claimed_by_traffic == 0);
    for (const auto& t : lap) REQUIRE(P.find(t.first, t.second) >= 0);
    // (the same traffic WITHOUT the rule - every wheel claiming - would have pushed the lap out: the case it fixes)
    TilePool Q;
    for (const auto& t : lap) Q.ensure(t.first, t.second, 0.0, ev, ch);
    for (int f = 0; f < 600; ++f)
        for (float z = 1500.0f; z < 4000.0f; z += 73.0f) Q.ensure(tile_of(1443.8f), tile_of(z + float(f) * 2.5f), 100.0 + f, ev, ch);
    int kept = 0;
    for (const auto& t : lap) kept += Q.find(t.first, t.second) >= 0 ? 1 : 0;
    REQUIRE(kept < int(lap.size()));
}

// THE GORES (engine/ramp_gore.h): a ramp that parts from a straight road - its edge on the road's at first, then away
// at 1 in 12 - is paved between the two while they are within kGoreW, and gets a nose where they part further.
TEST_CASE("a ramp's gore is paved while it is narrow, and ends in a nose", "[roads][gore]") {
    std::vector<glm::vec2> road, ramp;
    for (float x = -100.0f; x <= 200.0f; x += 4.0f) road.push_back(glm::vec2(x, 0.0f));
    // the ramp: beside the road's edge (centre 7.8 m out: its 2.3 m half width on the road's 5.5), then turning away
    for (float x = 0.0f; x <= 120.0f; x += 2.0f) ramp.push_back(glm::vec2(x, 7.8f + (x > 20.0f ? (x - 20.0f) / 12.0f : 0.0f)));
    const std::vector<ramp_gore::Other> others{ { &road, 5.5f, 7 } };
    const std::vector<ramp_gore::Gore> g = ramp_gore::find(ramp, 2.3f, others);
    REQUIRE(g.size() == 1);
    CHECK(g[0].nose_at == 1);
    // from where the gap opens (x 21) to where it is 3 m wide (x 56)
    CHECK(g[0].st.front().a.x < 23.0f);
    CHECK(g[0].st.back().a.x == Catch::Approx(56.0f).margin(1.5f));
    for (const ramp_gore::Station& s : g[0].st) {
        CHECK(s.other == 7);
        CHECK(s.gap <= ramp_gore::kGoreW);
        CHECK(std::abs(s.b.y - 5.5f) < 0.01f);              // (on the road's edge)
        CHECK(std::abs(s.a.y - s.b.y - s.gap) < 0.05f);     // (the ramp's edge across from it)
    }
}

// THE TAPER (engine/ramp_taper.h): a ramp that begins as a lane on a straight road's shoulder (its centre 5.8 m out)
// and turns away after 180 m - its outer line starts on the road's own edge line and reaches the lane's full width in
// kLen metres; its inner side and its far end (out in the land) are as they were.
TEST_CASE("a slip lane opens over a taper from the road's edge line", "[roads][taper]") {
    std::vector<glm::vec2> road, ramp, lane;
    for (float x = -100.0f; x <= 400.0f; x += 4.0f) road.push_back(glm::vec2(x, 0.0f));
    for (float x = 0.0f; x <= 300.0f; x += 4.0f) ramp.push_back(glm::vec2(x, 5.8f + (x > 180.0f ? (x - 180.0f) / 6.0f : 0.0f)));
    const std::vector<ramp_taper::Road> roads{ { &road, 5.5f, 1.0f } };
    const float hw = 2.31f;
    const ramp_taper::Ramp R = ramp_taper::make(ramp, hw, roads);
    REQUIRE(R.end[0].on);
    CHECK_FALSE(R.end[1].on);                               // (its far end lies in the land)
    // the road lies toward -z: with the points running +x the left normal is (0, 1), so the road is on the right hand
    CHECK(R.end[0].side == -1.0f);
    bool tapered = false;
    // at the tip: the line on the road's edge line (5.1 m from its centre), the asphalt 26 cm beyond - never under kMinHalf
    CHECK(5.8f + R.line_at(glm::vec2(0.0f, 5.8f), 1.0f, &tapered) == Catch::Approx(5.1f).margin(0.01f));
    CHECK(tapered);
    CHECK(R.half_at(glm::vec2(0.0f, 5.8f), 1.0f) == Catch::Approx(ramp_taper::kMinHalf).margin(0.001f));
    // it only widens, and is at full width from kLen on
    float last = 0.0f;
    for (float x = 0.0f; x <= 80.0f; x += 2.0f) { const float h = R.half_at(glm::vec2(x, 5.8f), 1.0f); CHECK(h >= last - 1e-4f); CHECK(h <= hw + 1e-4f); last = h; }
    CHECK(R.half_at(glm::vec2(ramp_taper::kLen + 1.0f, 5.8f), 1.0f) == Catch::Approx(hw));
    CHECK(R.line_at(glm::vec2(ramp_taper::kLen + 1.0f, 5.8f), 1.0f, &tapered) == Catch::Approx(hw - ramp_taper::kEdgeIn));
    CHECK_FALSE(tapered);
    // the inner side (toward the road) keeps its width from the first metre
    CHECK(R.half_at(glm::vec2(2.0f, 5.8f), -1.0f) == Catch::Approx(hw));
    // a lane OF the road (its centre 3.15 m out: where two ramps become a highway's lanes) is no slip lane
    for (float x = 0.0f; x <= 100.0f; x += 4.0f) lane.push_back(glm::vec2(x, 3.15f));
    CHECK_FALSE(ramp_taper::find_end(lane, false, hw, roads).on);
}

// THE PAVEMENTS (engine/road_walk.h): both kerbs of a straight side road off a straight main road - round the mouth's
// corners onto the main road's edge, along the side road kKerbIn inside its asphalt, dropped at the crossing only.
TEST_CASE("a side road's pavements go round its mouth's corners and drop at the crossing", "[roads][walk]") {
    road_walk::Mouth M;
    M.on = true; M.j = glm::vec2(0.0f); M.w = glm::vec2(0.0f, 1.0f); M.half = 3.0f; M.main_half = 5.5f; M.r = 4.0f;
    std::vector<glm::vec2> road;
    for (float z = 7.0f; z <= 70.0f; z += 4.0f) road.push_back(glm::vec2(0.0f, z));
    const std::vector<road_walk::Kerb> K = road_walk::kerbs(road, 3.0f, M);
    REQUIRE(K.size() == 2);
    for (const road_walk::Kerb& k : K) {
        // it begins on the main road's edge, 6 m out from the corner
        CHECK(k.p.front().y == Catch::Approx(5.5f - road_walk::kKerbIn));
        CHECK(std::abs(k.p.front().x) == Catch::Approx(3.0f + 4.0f + road_walk::kRunOn));
        // it ends a metre short of the road's end, 20 cm inside its asphalt
        CHECK(k.p.back().y == Catch::Approx(66.0f).margin(1.01f));
        CHECK(std::abs(k.p.back().x) == Catch::Approx(3.0f - road_walk::kKerbIn));
        // nothing of it on the side road's asphalt or the main road's, and the kerb whole except at the crossing
        float dropped_from = 1e9f, dropped_to = -1e9f;
        for (size_t i = 0; i < k.p.size(); ++i) {
            CHECK((std::abs(k.p[i].x) >= 3.0f - road_walk::kKerbIn - 0.01f || k.p[i].y <= 5.5f));
            if (k.drop[i] > 0.99f) { dropped_from = std::min(dropped_from, k.p[i].y); dropped_to = std::max(dropped_to, k.p[i].y); }
        }
        CHECK(dropped_from >= 9.5f + road_walk::kCrossU - 0.5f * road_walk::kDropLen - 0.01f);
        CHECK(dropped_to <= 9.5f + road_walk::kCrossU + 0.5f * road_walk::kDropLen + 0.01f);
    }
}

// THE PAVEMENTS' FLOOR (road_walk::Floor): what is drawn is what is stood on - the footway's top over every point of
// it, its fall along a climbing road and its dropped kerb followed, nothing on the asphalt or behind the paving.
TEST_CASE("a pavement is a floor: its top where it lies, nothing beside it", "[roads][walk]") {
    road_walk::Mouth M;
    M.on = true; M.j = glm::vec2(0.0f); M.w = glm::vec2(0.0f, 1.0f); M.half = 3.0f; M.main_half = 5.5f; M.r = 4.0f;
    std::vector<glm::vec2> road;
    for (float z = 7.0f; z <= 70.0f; z += 4.0f) road.push_back(glm::vec2(0.0f, z));
    const float walk = 2.0f;
    auto ground = [](glm::vec2 p) { return 50.0f + 0.05f * p.y; };      // (the road climbs 5 %)
    road_walk::Floor F;
    float h = 0.0f;
    CHECK_FALSE(F.at(4.0f, 40.0f, h));                                  // (an empty floor)
    for (const road_walk::Kerb& k : road_walk::kerbs(road, 3.0f, M)) {
        // (as bridges.cpp lays it: the footway from the kerb `walk` outward, at the kerb's height)
        std::vector<glm::vec3> in, out;
        for (size_t i = 0; i < k.p.size(); ++i) {
            const glm::vec2 t = glm::normalize(k.p[std::min(i + 1, k.p.size() - 1)] - k.p[i > 0 ? i - 1 : 0]);
            glm::vec2 o(-t.y, t.x);
            // (away from the asphalt: toward the middle of the corner's circle, which lies in the paving)
            const glm::vec2 c(k.p[i].x > 0.0f ? 7.0f : -7.0f, 9.5f);
            if (glm::distance(k.p[i] + o, c) > glm::distance(k.p[i] - o, c)) o = -o;
            const float y = ground(k.p[i]) + road_walk::kKerbH + (road_walk::kDropH - road_walk::kKerbH) * k.drop[i];
            const glm::vec2 q = k.p[i] + o * walk;
            in.push_back(glm::vec3(k.p[i].x, y, k.p[i].y)); out.push_back(glm::vec3(q.x, y, q.y));
        }
        for (size_t i = 0; i + 1 < in.size(); ++i) F.add_quad(in[i], in[i + 1], out[i + 1], out[i]);
    }
    // on the footway either side, well up the road: the kerb's height over the road there
    for (float z = 20.0f; z <= 60.0f; z += 0.7f)
        for (float sx : { -1.0f, 1.0f })
            for (float o : { 2.85f, 3.6f, 4.75f }) {
                INFO("at " << sx * o << ", " << z);
                REQUIRE(F.at(sx * o, z, h));
                CHECK(h == Catch::Approx(50.0f + 0.05f * z + road_walk::kKerbH).margin(0.01f));
            }
    // at the crossing (9.5 + kCrossU up the road): dropped to 2 cm
    REQUIRE(F.at(3.5f, 9.5f + road_walk::kCrossU, h));
    CHECK(h == Catch::Approx(50.0f + 0.05f * (9.5f + road_walk::kCrossU) + road_walk::kDropH).margin(0.01f));
    // not on the asphalt, not behind the paving, not past the road's end, not far away
    CHECK_FALSE(F.at(0.0f, 40.0f, h));
    CHECK_FALSE(F.at(2.5f, 40.0f, h));
    CHECK_FALSE(F.at(5.1f, 40.0f, h));
    CHECK_FALSE(F.at(3.5f, 71.0f, h));
    CHECK_FALSE(F.at(500.0f, 40.0f, h));
    // round the mouth's corner and along the main road's edge
    CHECK(F.at(3.0f + 4.0f + 3.0f, 5.5f + 1.0f, h));
}
