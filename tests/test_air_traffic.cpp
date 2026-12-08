// The air traffic's schedule and routes (game/air_traffic.h): how often what flies, the groups, the routes from the
// sea along the coast and round the area, and that two machines with the same seed and clock agree.
#include "game/air_traffic.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <set>

using namespace vibe::game::air;

namespace {
// A coast like home's: the sea to the east (bearings -75 .. +75 deg), 1.2 - 1.8 km from the middle; land elsewhere.
Coast east_coast() {
    Coast C;
    C.mid = glm::vec2(900.0f, 900.0f);
    C.area_r = 3200.0f;
    C.d.assign(24, -1.0f);
    for (int i = -5; i <= 5; ++i) C.d[size_t((i + 24) % 24)] = 1200.0f + 60.0f * float(i * i);
    return C;
}
bool over_sea(const Coast& C, glm::vec2 p) {
    const glm::vec2 v = p - C.mid;
    const float a = std::atan2(v.y, v.x);
    const int i = int(std::lround(a / (6.2831853f / 24.0f)));
    return C.sea(i) && glm::length(v) > C.at(i);
}
}  // namespace

TEST_CASE("air: an hour of the schedule - a few sorties, never two at once in a stream, the same on every machine", "[air]") {
    for (int level = 1; level <= 3; ++level) {
        Clock a, b;
        std::vector<Sortie> sa, sb;
        // machine A ticks at 60 Hz, machine B at 23 Hz: the same sorties
        for (double t = 0.0; t < 3600.0; t += 1.0 / 60.0) due(42u, level, t, a, sa);
        for (double t = 0.0; t < 3600.0; t += 1.0 / 23.0) due(42u, level, t, b, sb);
        REQUIRE(sa.size() == sb.size());
        for (size_t i = 0; i < sa.size(); ++i) { CHECK(sa[i].k == sb[i].k); CHECK(sa[i].kind == sb[i].kind); CHECK(sa[i].group == sb[i].group); }
        const Density d = density(level);
        int field = 0, patrol = 0, aircraft = 0;
        double last[2] = { -1e9, -1e9 };
        for (const Sortie& s : sa) {
            (s.stream == kField ? field : patrol)++;
            aircraft += s.group;
            const float mean = s.stream == kField ? d.field_s : d.patrol_s;
            CHECK(s.start - last[s.stream] >= 0.39 * mean);           // (never two close together in a stream)
            last[s.stream] = s.start;
        }
        // about 3600 / mean of each (the first comes 0.2 - 0.8 of the mean in)
        CHECK(std::abs(field - int(3600.0f / d.field_s)) <= 2);
        CHECK(std::abs(patrol - int(3600.0f / d.patrol_s)) <= 2);
        if (level == 2) { CHECK(field <= 13); CHECK(patrol <= 7); CHECK(aircraft <= 12 + 6 * 4); }      // (the old waves: ~600 aircraft an hour)
    }
}

TEST_CASE("air: groups - sometimes alone, sometimes 2 - 4; the airfield's both ways", "[air]") {
    int groups[5] = {}, arrive = 0, depart = 0;
    for (int k = 0; k < 2000; ++k) {
        ++groups[sortie(7u, kPatrol, k, 600.0f).group];
        (sortie(7u, kField, k, 300.0f).kind == Kind::Arrive ? arrive : depart)++;
    }
    CHECK(groups[0] == 0);
    CHECK(groups[1] > 650); CHECK(groups[1] < 950);       // ~40 %
    CHECK(groups[2] > 450); CHECK(groups[3] > 280); CHECK(groups[4] > 120);
    CHECK(arrive > 850); CHECK(depart > 850);
}

TEST_CASE("air: a late joiner or a long pause does not fly the past all at once", "[air]") {
    Clock c;
    std::vector<Sortie> s;
    due(3u, 2, 5000.0, c, s);
    CHECK(s.size() <= 2);
    for (const Sortie& x : s) CHECK(5000.0 - x.start <= kStale);
    s.clear();
    due(3u, 2, 9000.0, c, s);      // (an hour later at once)
    for (const Sortie& x : s) CHECK(9000.0 - x.start <= kStale);
    CHECK(s.size() <= 2);
}

TEST_CASE("air: a patrol comes in from the sea, follows the coast, goes round the whole area and leaves over the sea", "[air]") {
    const Coast C = east_coast();
    std::set<long> shapes;
    for (uint32_t seed = 1; seed <= 60; ++seed) {
        const Route r = patrol_route(C, seed * 7919u, false);
        REQUIRE(r.wps.size() >= 10);
        CHECK(over_sea(C, r.spawn));
        CHECK(glm::distance(r.spawn, C.mid) > C.area_r);
        CHECK(over_sea(C, r.wps.back().xz));
        CHECK(r.agl >= 180.0f); CHECK(r.agl <= 650.0f);
        CHECK(r.speed >= 115.0f); CHECK(r.speed <= 150.0f);
        // round the area: the bearings of the waypoints sweep at least 300 degrees in all
        float swept = 0.0f, prev = std::atan2(r.wps[0].xz.y - C.mid.y, r.wps[0].xz.x - C.mid.x);
        for (size_t i = 1; i < r.wps.size(); ++i) {
            const float a = std::atan2(r.wps[i].xz.y - C.mid.y, r.wps[i].xz.x - C.mid.x);
            float da = a - prev;
            while (da > 3.14159265f) da -= 6.2831853f;
            while (da < -3.14159265f) da += 6.2831853f;
            swept += std::abs(da);
            prev = a;
            CHECK(glm::distance(r.wps[i].xz, r.wps[i - 1].xz) > 100.0f);      // (no two waypoints on top of each other)
            CHECK(glm::distance(r.wps[i].xz, C.mid) < 12000.0f);
        }
        CHECK(swept > 5.2f);
        for (const Wp& w : r.wps) CHECK(!w.bomb);           // (no bombs without the setting)
        shapes.insert(long(r.wps[3].xz.x) * 100003L + long(r.wps[3].xz.y));
    }
    CHECK(shapes.size() > 50);                               // not always the same path
    // with bombs on, some routes make a pass over the middle
    int with_bomb = 0;
    for (uint32_t seed = 1; seed <= 100; ++seed) { for (const Wp& w : patrol_route(C, seed, true).wps) if (w.bomb) { ++with_bomb; CHECK(glm::distance(w.xz, C.mid) < 500.0f); } }
    CHECK(with_bomb > 15); CHECK(with_bomb < 60);
}

TEST_CASE("air: a departure leaves over the sea; an arrival appears over the sea", "[air]") {
    const Coast C = east_coast();
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        const Route d = departure_route(C, seed);
        REQUIRE(d.wps.size() == 2);
        CHECK(over_sea(C, d.wps[0].xz));
        CHECK(over_sea(C, d.wps[1].xz));
        CHECK(d.wps[1].agl > d.wps[0].agl);
        CHECK(over_sea(C, arrival_spawn(C, seed)));
    }
    // no sea anywhere: still a route (round the area, out beyond it)
    Coast land = C;
    land.d.assign(24, -1.0f);
    CHECK(patrol_route(land, 5u, false).wps.size() >= 10);
}
