// What stands round the dirt race track (src/engine/track_dress.h, 2026-12-06): the rules place many things, none
// of them on the firm dirt (but a ramp's cones), in the access road or in another thing; the things that lie on
// others have something under them; the list is the same every time (a thing's number is its id on the network);
// and the new kinds of breakable thing (src/engine/prop_break.h) cost a car what such a thing would.
// `[track][dress]`, `[break]`.
#include "engine/track_dress.h"
#include "engine/race_track.h"
#include "engine/prop_break.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

using namespace vibe;
using track_dress::What;

namespace {
const race_track::Track& home_track() {
    static race_track::Track T;
    static bool done = false;
    if (!done) {
        std::string err;
        const bool ok = race_track::load(VIBE_SOURCE_DIR "/assets/world/home.track", T, &err);
        INFO(err);
        REQUIRE(ok);
        done = true;
    }
    return T;
}
float seg_dist(glm::vec2 q, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float t = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
    return glm::distance(q, a + ab * t);
}
}  // namespace

TEST_CASE("the dressing: many things along the whole lap, of every kind", "[track][dress]") {
    const race_track::Track& T = home_track();
    const std::vector<track_dress::Thing> D = track_dress::make(T);
    int n[int(What::kCount)] = {};
    for (const auto& t : D) ++n[int(t.what)];
    std::printf("[track dress] %zu things: %d cones, %d drums, %d straw bales, %d hoardings, %d fence panels, %d distance boards, %d flag poles, %d light poles, %d crates, %d that stand\n",
                D.size(), n[int(What::Cone)], n[int(What::Barrel)], n[int(What::StrawBale)], n[int(What::Hoarding)], n[int(What::Fence)], n[int(What::DistBoard)], n[int(What::FlagPole)], n[int(What::LightPole)], n[int(What::Crate)], n[int(What::Stand)]);
    CHECK(D.size() >= 400);
    CHECK(D.size() <= 1400);                     // (a budget: each is drawn - docs/ARCHITECTURE.md gives the measured cost)
    CHECK(n[int(What::Cone)] >= 45);
    CHECK(n[int(What::Barrel)] >= 30);
    CHECK(n[int(What::StrawBale)] >= 100);
    CHECK(n[int(What::Hoarding)] >= 25);
    CHECK(n[int(What::Fence)] >= 50);
    CHECK(n[int(What::FlagPole)] >= 10);
    CHECK(n[int(What::LightPole)] >= 12);
    CHECK(n[int(What::Stand)] >= 6);             // (marshals' posts)
    // along the whole lap: every 100 m of it has something within 25 m of the line
    std::vector<int> per(size_t(T.length / 100.0f) + 1, 0);
    for (const auto& t : D) { race_track::Near nr; if (race_track::nearest(T, t.p.x, t.p.y, 25.0f, nr)) ++per[std::min(per.size() - 1, size_t(nr.s / 100.0f))]; }
    for (size_t i = 0; i + 1 < per.size(); ++i) { INFO("the stretch from " << i * 100 << " m"); CHECK(per[i] >= 4); }
    // the same list every time
    const std::vector<track_dress::Thing> D2 = track_dress::make(T);
    REQUIRE(D2.size() == D.size());
    for (size_t i = 0; i < D.size(); ++i) { CHECK(D[i].piece == D2[i].piece); CHECK(D[i].p == D2[i].p); CHECK(D[i].lift == D2[i].lift); }
}

TEST_CASE("the dressing: nothing on the firm dirt, in the access road, or in another thing", "[track][dress]") {
    const race_track::Track& T = home_track();
    const std::vector<track_dress::Thing> D = track_dress::make(T);
    const float hw = race_track::half_width(T);
    int on_track = 0;
    for (const auto& t : D) {
        INFO(t.piece << " at (" << t.p.x << ", " << t.p.y << ")");
        CHECK(std::abs(glm::length(t.fwd) - 1.0f) < 1e-3f);
        race_track::Near nr;
        const bool near_line = race_track::nearest(T, t.p.x, t.p.y, 40.0f, nr);
        if (t.on_track) {
            // a ramp's cone: on the dirt, on the ramp's side of the line's middle strip - and clear of the way round
            // (a car there: 0.9 m either side of the line + way_round)
            ++on_track;
            REQUIRE(near_line);
            CHECK((t.what == What::Cone || t.piece == "kerb"));
            CHECK(std::abs(nr.d - race_track::way_round(T, nr.s)) > 0.9f + t.r + 0.5f);
        } else if (near_line) {
            CHECK(std::abs(nr.d) >= hw + t.r);                       // (its whole foot off the firm dirt)
        }
        for (size_t i = 0; i + 1 < T.access.size(); ++i)
            CHECK(seg_dist(t.p, glm::vec2(T.access[i].x, T.access[i].z), glm::vec2(T.access[i + 1].x, T.access[i + 1].z)) > hw + t.r);
        CHECK(race_track::pit_distance(T, t.p.x, t.p.y) > race_track::pit_half_width() + t.r);      // (nor on the pit lane's dirt - 2026-12-07)
        // not in the grid, not in the gantry's legs
        for (const race_track::Slot& sl : race_track::grid_slots(T)) CHECK(glm::distance(t.p, glm::vec2(sl.p.x, sl.p.z)) > 2.5f);
    }
    CHECK(on_track >= 6);
    // the pit lane's entry and exit are marked: cones and drums in the gores between it and the track (2026-12-07)
    int gore = 0;
    for (const auto& t : D) if ((t.what == What::Cone || t.what == What::Barrel) && race_track::pit_distance(T, t.p.x, t.p.y) < race_track::pit_half_width() + 3.5f) ++gore;
    CHECK(gore >= 6);
    // no two in each other (on the same level)
    int stacked = 0;
    for (size_t i = 0; i < D.size(); ++i)
        for (size_t j = i + 1; j < D.size(); ++j) {
            if (std::abs(D[i].lift - D[j].lift) > 0.05f) continue;
            const float d = glm::distance(D[i].p, D[j].p);
            if (d < D[i].r + D[j].r - 1e-3f) { INFO(D[i].piece << " and " << D[j].piece << " at (" << D[i].p.x << ", " << D[i].p.y << "), " << d << " m apart"); CHECK(false); }
        }
    // what lies on others has two under it (a straw bale wall's upper rows)
    for (const auto& t : D) {
        if (t.lift <= 0.0f) continue;
        ++stacked;
        int under = 0;
        for (const auto& u : D) if (std::abs(u.lift - (t.lift - 0.36f)) < 0.02f && glm::distance(u.p, t.p) < 0.6f) ++under;
        INFO(t.piece << " at (" << t.p.x << ", " << t.p.y << ") lift " << t.lift);
        CHECK(under == 2);
    }
    CHECK(stacked >= 40);
}

TEST_CASE("the dressing: the file's clusters, and its props stand clear of the track", "[track][dress]") {
    const race_track::Track& T = home_track();
    const float hw = race_track::half_width(T);
    int clusters = 0, stands = 0;
    for (const race_track::Prop& p : T.props) {
        std::vector<track_dress::Thing> cl;
        if (track_dress::cluster(p, cl)) {
            ++clusters;
            CHECK(cl.size() >= 4);
            for (const auto& t : cl) {
                race_track::Near nr;
                if (race_track::nearest(T, t.p.x, t.p.y, 40.0f, nr)) CHECK(std::abs(nr.d) > hw + t.r);
                CHECK(glm::distance(t.p, p.p) < 6.0f);
            }
        } else {
            ++stands;
            race_track::Near nr;
            if (race_track::nearest(T, p.p.x, p.p.y, 40.0f, nr)) { INFO(p.kind); CHECK(std::abs(nr.d) > hw + 2.0f); }
        }
    }
    CHECK(clusters >= 5);
    CHECK(stands >= 20);
    race_track::Prop none; none.kind = "shed";
    std::vector<track_dress::Thing> cl;
    CHECK_FALSE(track_dress::cluster(none, cl));
}

// The new kinds (prop_break.h): light things cost a car almost nothing, the heavier a believable amount - never the
// "almost stops the car" of the signs before 2026-12-05.
TEST_CASE("the track's breakable kinds: what each costs a car at 50 and 100 km/h", "[break][dress]") {
    using prop_break::Kind;
    const float M = 1450.0f;
    struct Band { Kind k; float lo, hi; };      // km/h lost, at both speeds
    const Band bands[] = {
        { Kind::Cone,       0.0f, 0.3f },
        { Kind::StrawBale,  0.1f, 1.5f },
        { Kind::Barrel,     0.2f, 1.8f },
        { Kind::Crate,      0.1f, 1.5f },
        { Kind::Pallet,     0.2f, 1.8f },
        { Kind::FlagPole,   0.0f, 0.6f },
        { Kind::Hoarding,   0.4f, 2.5f },
        { Kind::FencePanel, 0.6f, 3.0f },
        { Kind::LightPole,  1.5f, 5.0f },
    };
    for (const Band& b : bands)
        for (float kmh : { 50.0f, 100.0f }) {
            const prop_break::Strike s = prop_break::car_strike(b.k, M, kmh / 3.6f);
            const float lost = kmh - s.car_v * 3.6f;
            INFO(prop_break::spec(b.k).name << " at " << kmh << " km/h: the car loses " << lost << " km/h");
            REQUIRE(s.breaks);
            CHECK(lost >= b.lo); CHECK(lost <= b.hi);
            CHECK(s.piece_v > s.car_v);                                  // (thrown ahead, not run over at once)
            CHECK(s.dent_speed < (b.k == Kind::LightPole ? 6.0f : 4.0f));      // (a touch, not a crash; a pole is felt)
            // momentum kept, no energy made
            const float m = prop_break::spec(b.k).mass;
            CHECK(M * (kmh / 3.6f - s.car_v) >= m * s.piece_v - 1e-2f * M);
            CHECK(0.5f * M * s.car_v * s.car_v + 0.5f * m * s.piece_v * s.piece_v <= 0.5f * M * (kmh / 3.6f) * (kmh / 3.6f) + 1.0f);
        }
    // what stands free is pushed at any speed; a light pole holds a slow car, a fence a crawling one
    for (Kind k : { Kind::Cone, Kind::Barrel, Kind::StrawBale, Kind::Crate, Kind::Pallet }) CHECK(prop_break::hold_speed(k, M) == 0.0f);
    CHECK(prop_break::hold_speed(Kind::LightPole, M) * 3.6f > 7.0f);
    CHECK(prop_break::hold_speed(Kind::LightPole, M) * 3.6f < 14.0f);
    CHECK(prop_break::hold_speed(Kind::FencePanel, M) * 3.6f < 7.0f);
    // posts and boxes
    CHECK(prop_break::is_post(Kind::FlagPole)); CHECK(prop_break::is_post(Kind::LightPole)); CHECK(prop_break::is_post(Kind::MarkerPost));
    CHECK_FALSE(prop_break::is_post(Kind::Cone)); CHECK_FALSE(prop_break::is_post(Kind::Hoarding)); CHECK_FALSE(prop_break::is_post(Kind::Bale));
    // every kind has its numbers (the table is as long as the list)
    for (int k = 0; k < int(Kind::kCount); ++k) { CHECK(prop_break::spec(Kind(k)).name != nullptr); CHECK(prop_break::spec(Kind(k)).mass > 0.0f); }
}

TEST_CASE("a shot: a cone or a drum is knocked over by one, a hoarding's wood gives after a dozen, no steel holes", "[break][dress]") {
    using prop_break::Kind;
    for (Kind k : { Kind::Cone, Kind::Barrel, Kind::StrawBale, Kind::Crate }) {
        prop_break::State st;
        const prop_break::ShotOut o = prop_break::shot(st, k, false);
        CHECK(o.falls); CHECK_FALSE(o.hole);
    }
    {
        prop_break::State st; int n = 0; bool fell = false;
        while (!fell && n < 40) { const prop_break::ShotOut o = prop_break::shot(st, Kind::Hoarding, false); CHECK_FALSE(o.hole); fell = o.falls; ++n; }
        CHECK(n == prop_break::spec(Kind::Hoarding).post_hits);
    }
    {   // (the old kinds as before: a sign's plate is holed, a round bale takes them)
        prop_break::State st;
        CHECK(prop_break::shot(st, Kind::SignPlate, false).hole);
        CHECK_FALSE(prop_break::shot(st, Kind::Bale, false).hole);
        CHECK_FALSE(prop_break::shot(st, Kind::Bale, false).falls);
        CHECK_FALSE(prop_break::shot(st, Kind::Pallet, false).falls);      // (20 kg: a bullet does not move it... it is its limit)
    }
}

TEST_CASE("a car meets a piece that lies loose: it is knocked on, the car pays its momentum", "[break][dress]") {
    using prop_break::Kind;
    const float M = 1450.0f, v = 60.0f / 3.6f;
    const prop_break::Strike cone = prop_break::car_knock(Kind::Cone, M, v), bale = prop_break::car_knock(Kind::Bale, M, v), lamp = prop_break::car_knock(Kind::LampPost, M, v);
    CHECK(cone.breaks);
    CHECK((v - cone.car_v) * 3.6f < 0.3f);
    CHECK((v - bale.car_v) * 3.6f > 5.0f);          // (a quarter of a tonne: a real shove)
    CHECK((v - bale.car_v) * 3.6f < 15.0f);
    CHECK((v - lamp.car_v) * 3.6f > 3.0f);
    CHECK(cone.piece_v > v);
    CHECK_FALSE(prop_break::car_knock(Kind::Cone, M, 0.0f).breaks);
    for (Kind k : { Kind::Cone, Kind::Bale, Kind::LampPost, Kind::Barrel }) {
        const prop_break::Strike s = prop_break::car_knock(k, M, v);
        const float m = prop_break::spec(k).mass;
        CHECK(M * (v - s.car_v) == Catch::Approx(m * s.piece_v).epsilon(0.001));      // (two free bodies: momentum kept exactly)
        CHECK(0.5f * M * s.car_v * s.car_v + 0.5f * m * s.piece_v * s.piece_v <= 0.5f * M * v * v + 1.0f);
    }
}
