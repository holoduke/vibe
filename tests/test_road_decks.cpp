// Road decks and bridge ends for the physics (engine/bridge_deck.h) and the tyre tracks in the soil
// (engine/soil_tracks.h). 2026-12-05.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/bridge_deck.h"
#include "engine/soil_tracks.h"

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

TEST_CASE("tyre tracks in soil: a pass adds the same wear at any speed, a standing wheel none", "[roads][tracks]") {
    // A place on the ground at x = 0; a wheel of 15 cm half width rolls along x through it at v m/s, 60 frames a second;
    // each frame its capsule runs from where it is back along this frame's move (track_stamp.comp).
    auto pass = [](float v, float lateral) {
        const float r = 0.15f, dt = 1.0f / 60.0f;
        float W = 0.0f;
        for (float x = -1.0f; x < 1.0f; x += v * dt) {
            const float a = x, b = x - v * dt;          // (the capsule along x at `lateral` from the place)
            const float px = std::clamp(0.0f, std::min(a, b), std::max(a, b));
            const float d = std::hypot(px, lateral);
            if (d >= r) continue;
            const float t = std::clamp((d - r) / (0.45f * r - r), 0.0f, 1.0f), cover = t * t * (3.0f - 2.0f * t);
            W = soil_tracks::wear_add(W, soil_tracks::kCarPress, cover, v * dt, r);
        }
        return W;
    };
    const float w1 = pass(1.0f, 0.0f), w5 = pass(5.0f, 0.0f), w20 = pass(20.0f, 0.0f);
    INFO("one pass at 1 / 5 / 20 m/s: " << w1 << " / " << w5 << " / " << w20);
    // (slow: the tyre's soft edge covers a place less than its middle - about 0.73 of a pass; fast: a frame's capsule
    //  covers a place in one or two frames - about 1. The same rut to the eye at any speed.)
    for (float w : { w1, w5, w20 }) { REQUIRE(w > 0.6f); REQUIRE(w < 1.2f); }
    REQUIRE(std::max({ w1, w5, w20 }) / std::min({ w1, w5, w20 }) < 1.5f);
    REQUIRE(pass(5.0f, 0.2f) == 0.0f);                                   // (beside the tyre: nothing)
    REQUIRE(soil_tracks::wear_add(0.5f, 1.0f, 1.0f, 0.0f, 0.15f) == 0.5f);   // (a wheel that stands adds nothing)
    // ruts: about 1.7 cm after one pass, 3 cm after three, never more than 3.5 cm
    REQUIRE(soil_tracks::soil_depth(1.0f) == Catch::Approx(0.0176f).margin(0.002));
    REQUIRE(soil_tracks::soil_depth(3.0f) == Catch::Approx(0.0306f).margin(0.002));
    REQUIRE(soil_tracks::soil_depth(soil_tracks::kWearMax) < 0.035f);
    REQUIRE(soil_tracks::wear_add(5.9f, 1.0f, 1.0f, 1.0f, 0.15f) == soil_tracks::kWearMax);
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
