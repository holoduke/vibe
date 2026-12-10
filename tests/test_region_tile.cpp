// Height tiles (engine/region_tile.h): stored ground added to the formula's - the reading rule
// (bilinear, edge mask), the file, the store, and the loaded set the CPU and the shader share.
#include "engine/region_tile.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <atomic>
#include <thread>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace vibe;
using Catch::Approx;

namespace {
region::Store temp_store(const char* tag) {
    region::Store s;
    const auto root = vibe::test::tmp_path(std::string("region_test_") + tag);      // (this process's own: test_tmp.h)
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    s.local_dir = (root / "assets").string();
    s.cache_dir = (root / "cache").string();
    return s;
}

// The loaded set a streamer would make of these tiles, for a camera at `cam` in `chart`.
std::shared_ptr<region::ActiveSet> set_of(const region::Store& st, const std::vector<sector::Id>& ids,
                                          const globe::Chart& chart, uint32_t serial, glm::dvec2 cam) {
    auto s = std::make_shared<region::ActiveSet>();
    int k = 0;
    for (sector::Id id : ids) {
        auto t = std::make_shared<region::Tile>();
        REQUIRE(st.load_tile(id, *t));
        s->slot[k++].tile = t;
    }
    s->update_fades();
    s->place_windows(chart, serial, cam);
    return s;
}

// shaders/region_tiles.glsl region_delta, line for line, in floats, from the table the shader gets.
float shader_delta(const region::GpuTable& T, const region::ActiveSet& S, glm::vec2 wp) {
    if (T.head[0] < 0.5f) return 0.0f;
    const glm::vec2 bd = wp - glm::vec2(T.head[1], T.head[2]);
    if (glm::dot(bd, bd) > T.head[3] * T.head[3]) return 0.0f;
    for (int k = 0; k < 2; ++k) {
        const region::GpuTable::Win& W = T.win[k];
        const glm::vec2 d = wp - glm::vec2(W.c_anchor[2], W.c_anchor[3]);
        const glm::vec2 cc = glm::vec2(W.c_anchor[0], W.c_anchor[1]) + glm::vec2(W.A[0] * d.x + W.A[1] * d.y, W.A[2] * d.x + W.A[3] * d.y) +
                             0.5f * glm::vec2(W.Hi[0] * d.x * d.x + 2.0f * W.Hi[1] * d.x * d.y + W.Hi[2] * d.y * d.y,
                                              W.Hj[0] * d.x * d.x + 2.0f * W.Hj[1] * d.x * d.y + W.Hj[2] * d.y * d.y);
        if (cc.x < W.lim[0] || cc.y < W.lim[1] || cc.x >= W.lim[2] || cc.y >= W.lim[3]) continue;
        float h = 0.0f;
        for (int l = region::kLevels - 1; l >= 0; --l) {
            const glm::vec2 lc = cc * W.off[l][2] + glm::vec2(W.off[l][0], W.off[l][1]);
            if (lc.x < W.llim[l][0] || lc.y < W.llim[l][1] || lc.x >= W.llim[l][2] || lc.y >= W.llim[l][3]) continue;
            const glm::ivec2 ci(int(lc.x), int(lc.y));
            const int c = ci.y * region::kWin + ci.x;
            const uint32_t s = (T.map[k][l][c >> 4][(c >> 2) & 3] >> ((c & 3) * 8)) & 255u;
            if (s == 0u) continue;
            const glm::vec2 ab = lc - glm::vec2(ci);
            // (the texture holds the tile's samples; the CPU's tile is that texture)
            region::Tile unit = *S.slot[s - 1].tile;
            unit.unit_m = T.slot[s - 1][0];
            h += (region::sample_raw(unit, ab.x, ab.y) - h) * region::edge_mask(ab.x, ab.y, uint32_t(T.slot[s - 1][1] + 0.5f));
        }
        return h;
    }
    return 0.0f;
}
}  // namespace

TEST_CASE("height tile: read bilinear between its samples") {
    region::Tile t(sector::make(2, region::kTileLevel, 8000, 8000));
    for (int ib = 0; ib < region::kTileN; ++ib)
        for (int ia = 0; ia < region::kTileN; ++ia) t.at(ia, ib) = int16_t(3 * ia - 2 * ib + ((ia * 7 + ib * 13) % 11));
    const float u = t.unit_m, s = 1.0f / 512.0f;
    // On a sample: the sample. (No fading: fade = 0.)
    CHECK(region::sample(t, 0, 100 * s, 37 * s) == Approx(float(t.at(100, 37)) * u).margin(1e-5));
    CHECK(region::sample(t, 0, 0.0f, 0.0f) == Approx(float(t.at(0, 0)) * u).margin(1e-5));
    CHECK(region::sample(t, 0, 1.0f, 1.0f) == Approx(float(t.at(512, 512)) * u).margin(1e-5));
    CHECK(region::sample(t, 0, 1.0f, 0.25f) == Approx(float(t.at(512, 128)) * u).margin(1e-5));
    // Half way along a step: the mean of two; in the middle of a cell: the mean of four.
    CHECK(region::sample(t, 0, 100.5f * s, 37 * s) == Approx(0.5f * float(t.at(100, 37) + t.at(101, 37)) * u).margin(1e-4));
    CHECK(region::sample(t, 0, 100.5f * s, 37.5f * s) ==
          Approx(0.25f * float(t.at(100, 37) + t.at(101, 37) + t.at(100, 38) + t.at(101, 38)) * u).margin(1e-4));
    // A quarter of the way: three parts and one.
    CHECK(region::sample(t, 0, 100 * s, 37.25f * s) == Approx((0.75f * float(t.at(100, 37)) + 0.25f * float(t.at(100, 38))) * u).margin(1e-4));
    // Quantising metres.
    CHECK(region::to_sample(1.0f, 1.0f / 64.0f) == 64);
    CHECK(region::to_sample(-1e6f, 1.0f / 64.0f) == -32767);
    CHECK(region::to_sample(1e6f, 1.0f / 64.0f) == 32767);
}

TEST_CASE("height tile: the edge mask is 0 on a fading edge, 1 inside, and has no step") {
    using namespace region;
    const uint32_t all = kW | kE | kN | kS;
    CHECK(edge_mask(0.5f, 0.5f, all) == 1.0f);
    CHECK(edge_mask(0.0f, 0.5f, all) == 0.0f);
    CHECK(edge_mask(1.0f, 0.5f, all) == 0.0f);
    CHECK(edge_mask(0.5f, 0.0f, all) == 0.0f);
    CHECK(edge_mask(0.5f, 1.0f, all) == 0.0f);
    CHECK(edge_mask(kFade, 0.5f, all) == Approx(1.0f));
    CHECK(edge_mask(0.5f * kFade, 0.5f, all) == Approx(0.5f));
    // An edge that continues does not fade.
    CHECK(edge_mask(0.0f, 0.5f, all & ~kW) == 1.0f);
    CHECK(edge_mask(1.0f, 0.5f, kW) == 1.0f);
    CHECK(edge_mask(0.3f, 0.0f, 0) == 1.0f);
    // A corner alone: 0 at the point, 1 a fade's width away, in every direction the same.
    CHECK(edge_mask(0.0f, 0.0f, kNW) == 0.0f);
    CHECK(edge_mask(kFade, 0.0f, kNW) == Approx(1.0f));
    CHECK(edge_mask(0.0f, kFade, kNW) == Approx(1.0f));
    CHECK(edge_mask(1.0f, 1.0f, kSE) == 0.0f);
    CHECK(edge_mask(1.0f, 0.0f, kNE) == 0.0f);
    CHECK(edge_mask(0.0f, 1.0f, kSW) == 0.0f);
    CHECK(edge_mask(0.0f, 1.0f, kNW | kNE | kSE) == 1.0f);
    // Continuous and rising: no step anywhere on the way in.
    float prev = 0.0f;
    for (int k = 0; k <= 2000; ++k) {
        const float a = float(k) / 2000.0f * 0.1f, m = edge_mask(a, a * 0.7f, all | kNW);
        CHECK(m >= prev);
        CHECK(m - prev < 0.002f);
        prev = m;
    }
}

TEST_CASE("height tile: the file reads back, and a damaged or unknown one is refused") {
    region::Tile t(sector::make(2, region::kTileLevel, 8191, 8192));
    t.joined = region::kE | region::kS | region::kSE;
    for (size_t k = 0; k < t.h.size(); ++k) t.h[k] = int16_t((k * 2654435761u) >> 17) / 3;
    t.h[5] = -32767; t.h[6] = 32767;
    std::vector<uint8_t> bytes = region::encode(t);
    CHECK(bytes.size() == 32u + size_t(region::kTileN) * region::kTileN * 2u);
    region::Tile r;
    REQUIRE(region::decode(bytes.data(), bytes.size(), r));
    CHECK(r.id == t.id);
    CHECK(r.joined == t.joined);
    CHECK(r.unit_m == t.unit_m);
    CHECK(r.h == t.h);
    // One bit of the heights turned: the checksum catches it.
    { auto b = bytes; b[1000] ^= 4; CHECK_FALSE(region::decode(b.data(), b.size(), r)); }
    // Cut short; a later format version; a compression this build does not know; not a tile.
    CHECK_FALSE(region::decode(bytes.data(), bytes.size() - 2, r));
    { auto b = bytes; b[4] = 2; CHECK_FALSE(region::decode(b.data(), b.size(), r)); }
    { auto b = bytes; b[21] = 1; CHECK_FALSE(region::decode(b.data(), b.size(), r)); }
    { auto b = bytes; b[0] = 'X'; CHECK_FALSE(region::decode(b.data(), b.size(), r)); }
    CHECK_FALSE(region::decode(bytes.data(), 10, r));
}

TEST_CASE("region store: an index lists tiles; saving a tile lists it") {
    std::vector<sector::Id> ids;
    region::Store::parse_index("# the valley\n"
                               "tile 2-14-8191-8192\n"
                               "tile 2-14-8192-8192   # its neighbour\n"
                               "site harbour-7\n"                // another kind of content: not ours
                               "tile 2-13-1-1\n"                 // not a height tile's level
                               "tile nonsense\n"
                               "tile 2-14-8191-8192\n", ids);    // twice
    REQUIRE(ids.size() == 2);
    CHECK(ids[0] == sector::make(2, 14, 8191, 8192));
    CHECK(ids[1] == sector::make(2, 14, 8192, 8192));
    CHECK(region::Store::tile_file(ids[0]) == "h_2-14-8191-8192.vht");
    CHECK(region::Store::index_file(sector::ancestor(ids[0], region::kIndexLevel)) == "idx_2-8-127-128.txt");

    const region::Store st = temp_store("store");
    const sector::Id sec = sector::ancestor(ids[0], region::kIndexLevel);
    std::vector<sector::Id> listed;
    CHECK_FALSE(st.load_index(sec, listed));                  // nothing there: a server would be asked
    CHECK_FALSE(st.has_tile(ids[0]));
    region::Tile t(ids[0]);
    t.at(10, 20) = 640;
    REQUIRE(st.save_tile(t));
    REQUIRE(st.save_tile(t));                                 // again: listed once
    CHECK(st.has_tile(ids[0]));
    REQUIRE(st.load_index(sec, listed));
    // (the tile, and its coarser copies - made with it: region_tile.h LEVELS OF DETAIL)
    REQUIRE(listed.size() == size_t(region::kLevels));
    CHECK(listed[0] == ids[0]);
    for (int k = 1; k < region::kLevels; ++k) {
        const sector::Id cp = sector::ancestor(ids[0], region::level_of(k));
        CHECK(std::find(listed.begin(), listed.end(), cp) != listed.end());
        CHECK(st.has_tile(cp));
    }
    region::Tile r;
    REQUIRE(st.load_tile(ids[0], r));
    CHECK(r.at(10, 20) == 640);
    CHECK_FALSE(st.load_tile(ids[1], r));
    // A shipped tile and a fetched one in the same sector: both listed.
    region::Tile t2(sector::make(2, 14, 8190, 8192));
    REQUIRE(st.save_tile(t2, true));
    listed.clear();
    REQUIRE(st.load_index(sec, listed));
    CHECK(listed.size() == size_t(region::kLevels) + 1);        // (the two tiles, and the coarser copies they share)
    CHECK(std::find(listed.begin(), listed.end(), t2.id) != listed.end());
}

TEST_CASE("height tiles: a shape over four tiles is whole, and fades where a tile is missing") {
    const region::Store st = temp_store("stamp");
    // The corner four tiles share, near home.
    const sector::Id a = sector::make(2, region::kTileLevel, 8200, 8190);
    const glm::dvec3 G = sector::point(a, 1.0, 1.0);
    const std::vector<sector::Id> ids = region::stamp(st, G, region::Shape::Mesa, 150.0, 20.0);
    REQUIRE(ids.size() == 4);
    const globe::Chart home;
    const glm::dvec2 c = globe::to_chart(home, G);
    auto set = set_of(st, ids, home, 7, c + glm::dvec2(40.0, -25.0));
    CHECK(set->count == 4);
    // All four are joined round the shared corner: nothing fades there, the top is the mesa's.
    CHECK(set->delta_exact(home, c.x, c.y) == Approx(20.0f).margin(0.02));
    CHECK(set->delta_exact(home, c.x + 30.0, c.y - 20.0) == Approx(20.0f).margin(0.02));
    CHECK(set->delta_exact(home, c.x + 200.0, c.y) == 0.0f);
    // Walk across it in 5 cm steps, over both tile borders: no step (the mesa's side is 20 m
    // over 68 m, at its steepest 0.45: 2.3 cm a step).
    const auto walk = [&](const region::ActiveSet& s, glm::dvec2 from, glm::dvec2 to) {
        float worst = 0.0f, prev = s.delta_exact(home, from.x, from.y);
        const int n = int(glm::distance(from, to) / 0.05);
        for (int k = 1; k <= n; ++k) {
            const glm::dvec2 p = glm::mix(from, to, double(k) / n);
            const float v = s.delta_exact(home, p.x, p.y);
            worst = std::max(worst, std::abs(v - prev));
            prev = v;
        }
        return worst;
    };
    CHECK(walk(*set, c + glm::dvec2(-170.0, -13.0), c + glm::dvec2(170.0, 21.0)) < 0.04f);
    CHECK(walk(*set, c + glm::dvec2(9.0, -170.0), c + glm::dvec2(-17.0, 170.0)) < 0.04f);
    CHECK(walk(*set, c + glm::dvec2(-120.0, -120.0), c + glm::dvec2(120.0, 120.0)) < 0.04f);

    // One of the four is not loaded (not fetched yet, or out of slots): the other three fade
    // toward it and toward the corner - lower ground for now, but still no step anywhere.
    for (size_t gone = 0; gone < 4; ++gone) {
        std::vector<sector::Id> three;
        for (size_t k = 0; k < 4; ++k) if (k != gone) three.push_back(ids[k]);
        auto s3 = set_of(st, three, home, 7, c);
        CHECK(s3->count == 3);
        CHECK(s3->delta_exact(home, c.x, c.y) == Approx(0.0f).margin(1e-4));
        // (fading 20 m over 38 m: at its steepest 0.8 - 4 cm a step)
        CHECK(walk(*s3, c + glm::dvec2(-170.0, -13.0), c + glm::dvec2(170.0, 21.0)) < 0.07f);
        CHECK(walk(*s3, c + glm::dvec2(9.0, -170.0), c + glm::dvec2(-17.0, 170.0)) < 0.07f);
        CHECK(walk(*s3, c + glm::dvec2(-120.0, -120.0), c + glm::dvec2(120.0, 120.0)) < 0.07f);
        CHECK(walk(*s3, c + glm::dvec2(-120.0, 120.0), c + glm::dvec2(120.0, -120.0)) < 0.07f);
        // Along the borders themselves, a centimetre to either side.
        CHECK(walk(*s3, c + glm::dvec2(-150.0, 0.01), c + glm::dvec2(150.0, 0.01)) < 0.07f);
        CHECK(walk(*s3, c + glm::dvec2(-150.0, -0.01), c + glm::dvec2(150.0, -0.01)) < 0.07f);
        CHECK(walk(*s3, c + glm::dvec2(0.01, -150.0), c + glm::dvec2(0.01, 150.0)) < 0.07f);
        CHECK(walk(*s3, c + glm::dvec2(-0.01, -150.0), c + glm::dvec2(-0.01, 150.0)) < 0.07f);
    }
    // A lone tile fades on every side where there is ground on its edge (an edge with nothing
    // on it has nothing to fade: the mesa reaches two of this tile's edges).
    auto s1 = set_of(st, { ids[0] }, home, 7, c);
    CHECK(s1->slot[0].fade == (0x0Fu & ~region::level_edges(*s1->slot[0].tile)));
    CHECK(s1->slot[0].fade != 0u);
    CHECK(walk(*s1, c + glm::dvec2(-170.0, -13.0), c + glm::dvec2(170.0, 21.0)) < 0.07f);
}

TEST_CASE("height tiles: the CPU's ground, the shader's series and the exact mapping agree", "[region][hitch]") {
    const region::Store st = temp_store("series");
    const globe::Chart home;
    struct Place { globe::Chart chart; glm::dvec2 at; };
    std::vector<Place> places;
    places.push_back({ home, glm::dvec2(310.0, -140.0) });                    // by the castle
    places.push_back({ home, glm::dvec2(5200.0, 3100.0) });                   // outside the home tile
    {
        const globe::Chart n = globe::near_chart(home, 4.1e6, 2.9e6);         // 5000 km away
        places.push_back({ n, globe::to_chart(n, globe::to_planet(home, 4.1e6, 2.9e6)) + glm::dvec2(150.0, 90.0) });
    }
    uint32_t serial = 100;
    for (const Place& P : places) {
        const glm::dvec3 G = globe::to_planet(P.chart, P.at.x, P.at.y);
        const std::vector<sector::Id> ids = region::stamp(st, G, region::Shape::Crater, 120.0, 14.0);
        REQUIRE(!ids.empty());
        // The camera some way off, as it would be.
        auto set = set_of(st, ids, P.chart, ++serial, P.at + glm::dvec2(700.0, -450.0));
        region::GpuTable T;
        region::fill_gpu(*set, T);
        CHECK(T.head[0] == float(ids.size()));
        float worst_s = 0.0f, worst_g = 0.0f, deepest = 0.0f;
        for (int k = 0; k < 400; ++k) {
            const double ang = 0.61 * k, d = 140.0 * double(k % 40) / 39.0;
            const glm::dvec2 p = P.at + d * glm::dvec2(std::cos(ang), std::sin(ang));
            const float exact = set->delta_exact(P.chart, p.x, p.y);
            worst_s = std::max(worst_s, std::abs(set->delta_series(p.x, p.y) - exact));
            worst_g = std::max(worst_g, std::abs(shader_delta(T, *set, glm::vec2(p)) - exact));
            deepest = std::min(deepest, exact);
        }
        // (the crater's wall is as steep as 0.5: 2 mm of mapping is 1 mm of height; the shader's
        //  floats resolve a millimetre at these coordinates)
        CHECK(worst_s < 0.005f);
        CHECK(worst_g < 0.02f);
        CHECK(deepest == Approx(-14.0f).margin(0.5));
        // Outside every tile's reach: nothing, without looking.
        CHECK(set->delta_series(P.at.x + 5000.0, P.at.y) == 0.0f);
        CHECK(shader_delta(T, *set, glm::vec2(P.at) + glm::vec2(5000.0f, 0.0f)) == 0.0f);
    }
    // ground_delta(): what world_ground_height adds - through the published set.
    {
        const Place& P = places[0];
        CHECK(region::ground_delta(float(P.at.x), float(P.at.y)) == 0.0f);       // nothing loaded
        const glm::dvec3 G = globe::to_planet(P.chart, P.at.x, P.at.y);
        std::vector<sector::Id> ids;
        sector::cover(G, 120.0, region::kTileLevel, ids);
        ids.erase(std::remove_if(ids.begin(), ids.end(), [&](sector::Id id) { return !st.has_tile(id); }), ids.end());
        auto set = set_of(st, ids, P.chart, globe::chart_serial(), P.at);
        region::set_active(set);
        CHECK(region::ground_delta(float(P.at.x), float(P.at.y)) == Approx(-14.0f).margin(0.05));
        // A set made for another chart serial (the frame of a re-centre): the exact way, same answer.
        auto stale = std::make_shared<region::ActiveSet>(*set);
        stale->chart_serial = globe::chart_serial() + 1;
        region::set_active(stale);
        CHECK(region::ground_delta(float(P.at.x), float(P.at.y)) == Approx(-14.0f).margin(0.05));
        region::set_active(nullptr);
        CHECK(region::ground_delta(float(P.at.x), float(P.at.y)) == 0.0f);
        // Read from another thread while the set is replaced over and over (the loaders and the far-shadow bake
        // read it while the main thread publishes): no lock, and a replaced set stays alive (region_tile.cpp
        // g_active_raw) - every read gives the ground or nothing, never freed memory.
        std::atomic<bool> stop{false};
        std::atomic<int> bad{0}, reads{0};
        std::thread reader([&] {
            while (!stop.load()) {
                const float d = region::ground_delta(float(P.at.x), float(P.at.y));
                if (!(d == 0.0f || std::abs(d + 14.0f) < 0.05f)) bad.fetch_add(1);
                reads.fetch_add(1);
            }
        });
        for (int k = 0; k < 200; ++k) region::set_active(k % 3 == 2 ? nullptr : std::make_shared<region::ActiveSet>(*set));
        while (reads.load() < 1000) std::this_thread::yield();
        stop = true;
        reader.join();
        CHECK(bad.load() == 0);
        CHECK(region::retired_sets() > 0);         // (kept: a reader may still be inside one)
        region::set_active(nullptr);
    }
}

TEST_CASE("height tiles: the table the shader reads is the size its block declares") {
    // shaders/region_tiles.glsl: head (1 vec4) + 2 windows of 5 + 2 x levels vec4 + 32 slots + 2 x levels x 16 uvec4.
    CHECK(sizeof(region::GpuTable) == 16u * (1 + 2 * (5 + 2 * region::kLevels) + region::kSlots + 2 * region::kLevels * 16));
    CHECK(region::kWin * region::kWin / 16 == 16);
}

// LEVELS OF DETAIL (region_tile.h): the coarser copies made with a tile, and how a finer tile
// lies over them.
TEST_CASE("height tiles: a tile's coarser copies hold the same ground, and take over where the fine tiles end") {
    const region::Store st = temp_store("levels");
    const sector::Id a = sector::make(2, region::kTileLevel, 8210, 8186);
    const glm::dvec3 G = sector::point(a, 1.0, 1.0);
    const std::vector<sector::Id> fine = region::stamp(st, G, region::Shape::Mesa, 150.0, 20.0);
    REQUIRE(fine.size() == 4);
    const globe::Chart home;
    const glm::dvec2 c = globe::to_chart(home, G);
    std::vector<sector::Id> mid, far;
    for (sector::Id id : fine) {
        const sector::Id m = sector::ancestor(id, region::level_of(1)), f = sector::ancestor(id, region::level_of(2));
        REQUIRE(st.has_tile(m));
        REQUIRE(st.has_tile(f));
        if (std::find(mid.begin(), mid.end(), m) == mid.end()) mid.push_back(m);
        if (std::find(far.begin(), far.end(), f) == far.end()) far.push_back(f);
    }
    const auto walk = [&](const region::ActiveSet& s, glm::dvec2 from, glm::dvec2 to) {
        float worst = 0.0f, prev = s.delta_exact(home, from.x, from.y);
        const int n = int(glm::distance(from, to) / 0.05);
        for (int k = 1; k <= n; ++k) {
            const glm::dvec2 p = glm::mix(from, to, double(k) / n);
            const float v = s.delta_exact(home, p.x, p.y);
            worst = std::max(worst, std::abs(v - prev));
            prev = v;
        }
        return worst;
    };
    // The copies alone: the mesa is there - its top exactly, its side to within their coarser steps.
    auto s_mid = set_of(st, mid, home, 7, c);
    CHECK(s_mid->delta_exact(home, c.x, c.y) == Approx(20.0f).margin(0.05));
    CHECK(s_mid->delta_exact(home, c.x + 40.0, c.y - 30.0) == Approx(20.0f).margin(0.05));
    CHECK(s_mid->delta_exact(home, c.x + 400.0, c.y) == Approx(0.0f).margin(0.01));
    auto s_far = set_of(st, far, home, 7, c);
    CHECK(s_far->delta_exact(home, c.x, c.y) == Approx(20.0f).margin(0.6));
    CHECK(s_far->delta_exact(home, c.x + 400.0, c.y) == Approx(0.0f).margin(0.05));
    // (how far a copy is from the fine ground: within what a sample of it can hold of a 0.45 slope)
    auto s_fine = set_of(st, fine, home, 7, c);
    float worst_mid = 0.0f, worst_far = 0.0f;
    for (double t = -200.0; t <= 200.0; t += 3.7) {
        const float f0 = s_fine->delta_exact(home, c.x + t, c.y + 0.31 * t);
        worst_mid = std::max(worst_mid, std::abs(s_mid->delta_exact(home, c.x + t, c.y + 0.31 * t) - f0));
        worst_far = std::max(worst_far, std::abs(s_far->delta_exact(home, c.x + t, c.y + 0.31 * t) - f0));
    }
    CHECK(worst_mid < 1.5f);
    CHECK(worst_far < 6.0f);
    // Everything loaded: the fine tiles' ground, to the sample.
    std::vector<sector::Id> all = fine;
    all.insert(all.end(), mid.begin(), mid.end());
    all.insert(all.end(), far.begin(), far.end());
    auto s_all = set_of(st, all, home, 7, c);
    for (double t = -200.0; t <= 200.0; t += 7.3)
        CHECK(s_all->delta_exact(home, c.x + t, c.y - 0.4 * t) == Approx(s_fine->delta_exact(home, c.x + t, c.y - 0.4 * t)).margin(0.02));
    // One fine tile not loaded (out of its reach): its part of the mesa is the copy's - not a
    // hole - and there is no step where the loaded fine tiles give way to it.
    for (size_t gone = 0; gone < 4; ++gone) {
        std::vector<sector::Id> part;
        for (size_t k = 0; k < 4; ++k) if (k != gone) part.push_back(fine[k]);
        part.insert(part.end(), mid.begin(), mid.end());
        auto s3 = set_of(st, part, home, 7, c);
        CHECK(s3->delta_exact(home, c.x, c.y) == Approx(20.0f).margin(0.1));
        // (20 cm samples of a walk in 5 cm steps: a fade between two grounds a metre apart at most)
        CHECK(walk(*s3, c + glm::dvec2(-170.0, -13.0), c + glm::dvec2(170.0, 21.0)) < 0.08f);
        CHECK(walk(*s3, c + glm::dvec2(9.0, -170.0), c + glm::dvec2(-17.0, 170.0)) < 0.08f);
        CHECK(walk(*s3, c + glm::dvec2(-120.0, -120.0), c + glm::dvec2(120.0, 120.0)) < 0.08f);
        CHECK(walk(*s3, c + glm::dvec2(-120.0, 120.0), c + glm::dvec2(120.0, -120.0)) < 0.08f);
    }
    // The series, the exact mapping and the shader's lines agree with every level in the set.
    region::GpuTable T;
    region::fill_gpu(*s_all, T);
    for (double t = -260.0; t <= 260.0; t += 11.3) {
        const glm::dvec2 p = c + glm::dvec2(t, 0.57 * t);
        const float ex = s_all->delta_exact(home, p.x, p.y);
        CHECK(s_all->delta_series(p.x, p.y) == Approx(ex).margin(0.02));
        CHECK(shader_delta(T, *s_all, glm::vec2(p)) == Approx(ex).margin(0.05));
    }
    // ... and far from the camera, where only the coarsest copy would be loaded.
    auto s_away = set_of(st, far, home, 7, c + glm::dvec2(9000.0, -6000.0));
    region::fill_gpu(*s_away, T);
    CHECK(s_away->delta_series(c.x, c.y) == Approx(s_far->delta_exact(home, c.x, c.y)).margin(0.3));
    CHECK(shader_delta(T, *s_away, glm::vec2(c)) == Approx(s_far->delta_exact(home, c.x, c.y)).margin(0.5));
}

// 2026-12-04 ("i saw explosions holes in the road. should not be there on startup"): a bomb's hole is the
// session's - in the store's memory, never in a folder; the next start (a new Store on the same folders)
// has the ground as it was stored.
TEST_CASE("region store: a session's crater is read like stored ground and never reaches a folder", "[region][crater]") {
    region::Store st = temp_store("session");
    const globe::Chart home;
    const glm::dvec3 G = globe::to_planet(home, 5000.0, 3000.0);
    const auto files_in = [](const std::string& dir) {
        int n = 0;
        std::error_code ec;
        for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) ++n;
        return n;
    };
    // (a) on untouched land: no file at all
    std::vector<region::Tile> made;
    const auto ids = region::stamp(st, G, region::Shape::Crater, 9.0, 3.0, false, &made, true);
    REQUIRE(!ids.empty());
    REQUIRE(made.size() == ids.size());
    CHECK(files_in(st.cache_dir) == 0);
    CHECK(files_in(st.local_dir) == 0);
    CHECK(st.session_count() == ids.size() + size_t(region::kLevels - 1));       // (the fine tile(s) and their coarser copies)
    // ... and the store answers as if it were stored: listed, there, read with the hole in it
    std::vector<sector::Id> listed;
    CHECK(st.load_index(sector::ancestor(ids[0], region::kIndexLevel), listed));
    CHECK(std::find(listed.begin(), listed.end(), ids[0]) != listed.end());
    CHECK(st.has_tile(ids[0]));
    region::Tile t;
    REQUIRE(st.load_tile(ids[0], t));
    int lowest = 0;
    for (int16_t v : t.h) lowest = std::min(lowest, int(v));
    CHECK(float(lowest) * t.unit_m < -2.0f);
    // a copy of the store (the worker's) sees the same session
    const region::Store copy = st;
    CHECK(copy.has_tile(ids[0]));
    // the next start: nothing
    region::Store next;
    next.local_dir = st.local_dir; next.cache_dir = st.cache_dir;
    CHECK(!next.has_tile(ids[0]));
    listed.clear();
    CHECK(!next.load_index(sector::ancestor(ids[0], region::kIndexLevel), listed));

    // (b) on ground that IS stored (a mesa): the file keeps the mesa without the hole
    region::Store st2 = temp_store("session2");
    const auto mesa = region::stamp(st2, G, region::Shape::Mesa, 60.0, 10.0);
    REQUIRE(!mesa.empty());
    const int files_before = files_in(st2.cache_dir);
    std::vector<std::vector<uint8_t>> bytes_before;
    const auto read_all = [&](std::vector<std::vector<uint8_t>>& out) {
        for (sector::Id id : mesa) {
            std::ifstream f(st2.cache_dir + "/" + region::Store::tile_file(id), std::ios::binary);
            out.emplace_back(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }
    };
    read_all(bytes_before);
    region::stamp(st2, G, region::Shape::Crater, 9.0, 3.0, false, nullptr, true);
    CHECK(files_in(st2.cache_dir) == files_before);
    std::vector<std::vector<uint8_t>> bytes_after;
    read_all(bytes_after);
    CHECK(bytes_before == bytes_after);
    // the session's copy: the mesa with the hole (the mesa's top is 10 m; the hole's floor 3 m under it)
    region::Tile holed, clean;
    REQUIRE(st2.load_tile(mesa[0], holed));
    region::Store next2;
    next2.local_dir = st2.local_dir; next2.cache_dir = st2.cache_dir;
    REQUIRE(next2.load_tile(mesa[0], clean));
    CHECK(holed.h != clean.h);
    // a later save over a session tile (a brush stroke on holed ground) stays in the session
    CHECK(st2.save_tile(holed));
    bytes_after.clear();
    read_all(bytes_after);
    CHECK(bytes_before == bytes_after);
}

// (2026-12-05 review: holes of bombs that builds before 2026-12-04 wrote into the cached tiles stayed on an upgraded install)
TEST_CASE("height tile: a cache of an earlier version is moved aside once, then left alone", "[regions]") {
    const region::Store s = temp_store("upgrade");
    std::error_code ec;
    std::filesystem::create_directories(s.cache_dir, ec);
    { std::ofstream f(s.cache_dir + "/h_old.vht"); f << "a tile with an old crater"; }
    REQUIRE(s.upgrade_cache());                                                   // moved aside, kept there
    REQUIRE(std::filesystem::exists(s.cache_dir + ".before_v" + std::to_string(region::Store::kCacheVersion) + "/h_old.vht"));
    REQUIRE(!std::filesystem::exists(s.cache_dir + "/h_old.vht"));
    REQUIRE(std::filesystem::exists(s.cache_dir + "/cache_version.txt"));
    { std::ofstream f(s.cache_dir + "/h_new.vht"); f << "fetched after"; }
    REQUIRE(!s.upgrade_cache());                                                  // once only
    REQUIRE(std::filesystem::exists(s.cache_dir + "/h_new.vht"));
    // a fresh install (no cache at all): nothing to move, the mark is written
    const region::Store fresh = temp_store("upgrade_fresh");
    REQUIRE(!fresh.upgrade_cache());
    REQUIRE(std::filesystem::exists(fresh.cache_dir + "/cache_version.txt"));
}
