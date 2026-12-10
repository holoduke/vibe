// The rule for rocks that stand in groups (engine/rock_rule.h): few, apart, unlike, low, not tipped far.
#include <catch2/catch_test_macros.hpp>

#include "engine/rock_rule.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
// A cluster as world_props.cpp lays it out, with the numbers the old rule drew (u1..u3 in 0..1).
struct Member { float x, z, size, sink, squash; };
std::vector<Member> cluster(float x, float z, float size, int n, float seed) {
    std::vector<Member> out;
    for (int k = 0; k < n; ++k) {
        const float u1 = rockrule::hash(seed, float(k), 11.0f), u2 = rockrule::hash(seed, float(k), 12.0f), u3 = rockrule::hash(seed, float(k), 13.0f);
        const float ang = seed + float(k) * 2.4f + u1 * 0.6f;
        float d = k == 0 ? 0.0f : size * (0.6f + 0.6f * u2);
        float s = size * (k == 0 ? 1.0f : 0.45f + 0.45f * u3);
        const float px = x + std::cos(ang) * d, pz = z + std::sin(ang) * d;
        if (!rockrule::member_kept(k, rockrule::hash(px, pz, 3.0f))) continue;
        float sink_k = 1.0f;
        if (k > 0) {
            const float m = rockrule::member_size(rockrule::hash(px, pz, 4.0f));
            d = rockrule::member_apart(d);
            s *= m;
            sink_k = rockrule::member_sink_k(m);
        }
        const float qx = x + std::cos(ang) * d, qz = z + std::sin(ang) * d;
        out.push_back({ qx, qz, s, rockrule::sink_share(rockrule::hash(qx, qz, 1.0f), sink_k), rockrule::member_squash(rockrule::hash(px, pz, 5.0f)) });
    }
    return out;
}
}  // namespace

TEST_CASE("a cluster: the main rock and at most three others, each well away from it", "[rock_rule]") {
    int total = 0, clusters = 0;
    for (int c = 0; c < 400; ++c) {
        const float x = -800.0f + 37.3f * float(c), z = 600.0f - 51.7f * float(c);
        const float size = 2.5f + 4.5f * rockrule::hash(x, z, 20.0f);
        const int n = 3 + c % 4;                                    // (3 - 6 asked for, as the old rule did)
        const std::vector<Member> m = cluster(x, z, size, n, 0.37f * float(c));
        REQUIRE(!m.empty());
        REQUIRE(m.size() <= size_t(rockrule::kMaxMembers));
        REQUIRE(m[0].size == size);                                 // (the main rock is always there, at its size)
        for (size_t i = 1; i < m.size(); ++i) {
            const float d = std::hypot(m[i].x - m[0].x, m[i].z - m[0].z);
            REQUIRE(d >= rockrule::kMinApart * size - 1e-3f);       // (not within the main rock's own width)
            REQUIRE(m[i].size < 0.9f * size + 1e-4f);               // (none as large as the main rock)
        }
        total += int(m.size()); ++clusters;
    }
    // (on average well under the 4.5 the old rule stood)
    REQUIRE(float(total) / float(clusters) < 3.0f);
    REQUIRE(float(total) / float(clusters) > 1.5f);                 // (still a group, not lone rocks)
}

TEST_CASE("every rock of a group lies in the ground: 30 - 72 % of it, the small ones deepest", "[rock_rule]") {
    for (int i = 0; i <= 20; ++i) {
        const float h = float(i) / 20.0f;
        const float lone = rockrule::sink_share(h, 1.0f);
        REQUIRE(lone >= 0.30f - 1e-5f);
        REQUIRE(lone <= 0.62f + 1e-5f);
        // (a member of 42 % size lies deeper than a full one with the same number, and never wholly under)
        const float small = rockrule::sink_share(h, rockrule::member_sink_k(rockrule::member_size(0.0f)));
        REQUIRE(small >= lone);
        REQUIRE(small <= 0.72f + 1e-5f);
        REQUIRE(rockrule::member_squash(h) <= 0.92f + 1e-5f);       // (a member is never taller than it was)
    }
    REQUIRE(rockrule::member_sink_k(1.0f) == 1.0f);
}

TEST_CASE("no rock of a group is tipped past 26 degrees, whatever the region's dip", "[rock_rule]") {
    for (float dip = 0.0f; dip < 1.6f; dip += 0.05f)
        for (int i = 0; i <= 10; ++i) {
            const float h = float(i) / 10.0f;
            REQUIRE(rockrule::tilt(dip, h) <= rockrule::kMaxTilt + 1e-6f);
            REQUIRE(rockrule::tilt(dip, h) <= dip + 1e-6f);
            REQUIRE(rockrule::formation_tilt(dip, h) <= rockrule::kMaxTilt + 1e-6f);
            REQUIRE(rockrule::formation_tilt(dip, h) <= dip + 1e-6f);
        }
    // (two rocks of one cluster do not lean alike: the share of the dip is each rock's own)
    REQUIRE(std::abs(rockrule::tilt(0.4f, 0.1f) - rockrule::tilt(0.4f, 0.9f)) > 0.1f);
}

TEST_CASE("formations beside a road: more bare road between two than the formation is long", "[rock_rule]") {
    for (float w = 4.0f; w <= 40.0f; w += 3.0f)
        for (int i = 0; i <= 10; ++i) {
            const float u = float(i) / 10.0f;
            const float gap = rockrule::lane_gap(w, u);             // (from one's start to where the next may start)
            REQUIRE(gap - w >= 0.9f * w + 12.0f - 1e-3f);            // (the bare stretch after it)
            REQUIRE(gap > 0.85f * w + 14.0f);                       // (more than the old rule's largest)
        }
    REQUIRE(rockrule::lane_gap(10.0f, 1.0f) - rockrule::lane_gap(10.0f, 0.0f) > 20.0f);    // (and the gaps differ)
    // (a fifth to a third of its height in the ground: a 15 m buttress stands 10 - 12 m, not 15)
    REQUIRE(rockrule::lane_bury(15.0f, 0.0f) >= 3.0f - 1e-4f);
    REQUIRE(rockrule::lane_bury(15.0f, 1.0f) <= 5.0f);
    REQUIRE(rockrule::lane_size(1.0f) < 1.0f);
}

// A rock's WHOLE footprint is asked against what is kept clear (2026-12-10): the castle car park had a grassy boulder
// standing up through its asphalt - a cluster member / pavement whose centre lay outside the keep-out discs.
TEST_CASE("a rock whose footprint reaches into a kept-clear place is left out, not only one whose centre is in it", "[rock_rule]") {
    struct Disc { float x, y, z; };
    // the car park's discs as veg_zones.cpp lays them (7.5 m, a 6 x 6.5 m grid over the slab and 2 m round it)
    std::vector<Disc> discs;
    for (float z = 324.0f - 2.0f; z <= 346.0f + 2.1f; z += 6.5f)
        for (float x = 100.0f - 2.0f; x <= 126.0f + 2.1f; x += 6.0f) discs.push_back({ x, z, 7.5f });
    // a 6 m boulder centred 9 m north of the slab's edge: its centre is clear, its footprint is not
    const float s = 6.0f, x = 113.0f, z = 324.0f - 9.0f;
    REQUIRE_FALSE(rockrule::reaches_into(discs, x, z, 0.0f));
    REQUIRE(rockrule::reaches_into(discs, x, z, rockrule::footprint(false, s)));
    // a pavement reaches further than a boulder of the same scale
    REQUIRE(rockrule::footprint(true, s) > rockrule::footprint(false, s));
    // nothing in a kept-clear place's whole slab can take a rock of any size
    for (float px = 100.0f; px <= 126.0f; px += 0.5f)
        for (float pz = 324.0f; pz <= 346.0f; pz += 0.5f) REQUIRE(rockrule::reaches_into(discs, px, pz, rockrule::footprint(false, 0.9f)));
    // and far away nothing is refused
    REQUIRE_FALSE(rockrule::reaches_into(discs, 200.0f, 200.0f, rockrule::footprint(true, 8.0f)));
}
