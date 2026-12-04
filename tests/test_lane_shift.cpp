// A vehicle moves over beside its way by steering, never by sliding (npc/lane_shift.h).
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "npc/lane_shift.h"

using namespace vibe::npc;

namespace {
struct Shifted { float length = 0.0f, max_slope = 0.0f, max_curv = 0.0f, overshoot = 0.0f, end_lat = 0.0f, end_slope = 0.0f; };
// drives `metres` at `v` m/s in steps of 0.1 s toward `to`
Shifted drive(LaneShift& s, float to, float v, float metres, float curv) {
    Shifted r;
    const float from = s.lat;
    bool there = false;
    for (float x = 0.0f; x < metres; x += v * 0.1f) {
        const float slope0 = s.slope;
        lane_shift_step(s, to, v * 0.1f, curv);
        r.max_slope = std::max(r.max_slope, std::abs(s.slope));
        r.max_curv = std::max(r.max_curv, std::abs(s.slope - slope0) / (v * 0.1f));
        if (to > from) r.overshoot = std::max(r.overshoot, s.lat - to); else r.overshoot = std::max(r.overshoot, to - s.lat);
        if (!there && std::abs(s.lat - to) < 0.05f) { there = true; r.length = x + v * 0.1f; }
    }
    r.end_lat = s.lat; r.end_slope = s.slope;
    return r;
}
}  // namespace

TEST_CASE("lane shift: standing, a vehicle does not move across at all", "[shift]") {
    LaneShift s;
    for (int i = 0; i < 100; ++i) lane_shift_step(s, 3.5f, 0.0f, 0.15f);
    CHECK(s.lat == 0.0f);
    CHECK(s.slope == 0.0f);
}

TEST_CASE("lane shift: over and straight again, no tighter than it steers, never past where it goes", "[shift]") {
    for (float curv : { shift_curvature(3.6f, 0.50f), shift_curvature(3.3f, 0.60f), shift_curvature(2.7f, 0.60f) })
        for (float to : { 1.1f, -3.4f, 5.0f })
            for (float v : { 0.4f, 1.5f, 6.0f, 20.0f }) {
                LaneShift s;
                const Shifted r = drive(s, to, v, 80.0f, curv);
                INFO("curvature " << curv << ", to " << to << " at " << v << " m/s: there after " << r.length << " m, slope " << r.max_slope << ", curvature used " << r.max_curv << ", overshoot " << r.overshoot);
                CHECK(std::abs(r.end_lat - to) < 0.02f);
                CHECK(std::abs(r.end_slope) < 0.03f);
                CHECK(r.max_slope <= kShiftSlopeMax + 1e-4f);
                CHECK(r.max_curv <= curv * 1.001f + 1e-4f);
                CHECK(r.overshoot < 0.03f);
                CHECK(r.length > 0.0f);
                if (v <= 6.0f) CHECK(r.length <= shift_length(to, curv) + 2.0f * v * 0.1f);      // (what a planner is told it takes)
            }
    // a long lorry takes longer over the same shift than a van
    LaneShift a, b;
    CHECK(drive(a, 3.5f, 1.5f, 80.0f, shift_curvature(3.6f, 0.50f)).length > drive(b, 3.5f, 1.5f, 80.0f, shift_curvature(2.7f, 0.60f)).length + 0.5f);
}

TEST_CASE("lane shift: a new place half way - it steers back without a jump", "[shift]") {
    const float curv = shift_curvature(3.6f, 0.50f);
    LaneShift s;
    drive(s, 3.5f, 1.5f, 5.0f, curv);            // on its way out ...
    const float lat_mid = s.lat;
    CHECK(lat_mid > 0.2f);
    const Shifted r = drive(s, 0.0f, 1.5f, 60.0f, curv);      // ... and called back
    CHECK(r.max_curv <= curv * 1.001f + 1e-4f);
    CHECK(std::abs(r.end_lat) < 0.02f);
}
