// NAVIGATION (src/nav; docs/ARCHITECTURE.md "Navigation"): a tile built from a small level, paths round a wall, a
// moving obstacle that closes a gap and opens it again, crowd agents that pass each other, a baked package read back
// and placed by its frame, and the nav thread answering the game's requests (with what that costs the game thread).
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

#include <glm/gtc/matrix_transform.hpp>

#include "nav/nav_build.h"
#include "nav/nav_crowd.h"
#include "nav/nav_doors.h"
#include "nav/nav_file.h"
#include "nav/nav_mesh.h"
#include "nav/nav_world.h"
#include "npc/avoid.h"
#include "test_tmp.h"

using namespace vibe;
using namespace vibe::nav;

namespace {
// THE SMALL LEVEL, all in tile (0, 0): a 30 x 30 m floor; a 3 m wall across the middle (x 15 .. 15.4) from z 1 to z 24
// - the way round it is the gap at its end; a low wall, 1.1 m, at z 20 between x 5 and 12.
std::vector<Box> small_level() {
    return {
        { glm::vec3(1.0f, -0.5f, 1.0f), glm::vec3(31.0f, 0.0f, 31.0f), kAreaPaved },
        { glm::vec3(15.0f, 0.0f, 1.0f), glm::vec3(15.4f, 3.0f, 24.0f), kAreaPaved },
        { glm::vec3(5.0f, 0.0f, 20.0f), glm::vec3(12.0f, 1.1f, 20.4f), kAreaPaved },
    };
}
TileLayers built(const std::vector<Box>& boxes, int tx = 0, int tz = 0) {
    TileInput in; in.tx = tx; in.tz = tz; in.boxes = boxes;
    TileLayers t; std::string why;
    REQUIRE(build_tile(in, t, &why));
    return t;
}
float length(const std::vector<glm::vec3>& p) { float l = 0.0f; for (size_t i = 1; i < p.size(); ++i) l += glm::distance(p[i - 1], p[i]); return l; }
// The fight's stand-in where there is no mesh: a straight line.
struct Straight final : public npc::NavQuery {
    int asked = 0;
    uint32_t request_path(glm::vec3 a, glm::vec3 b, float) override { ++asked; a_ = a; b_ = b; return 7; }
    bool path_ready(uint32_t, std::vector<glm::vec3>& out) override { out = { a_, b_ }; return true; }
    bool raycast_walkable(glm::vec3, glm::vec3) override { return true; }
    bool line_clear(glm::vec3, glm::vec3) override { return true; }
    void cover_candidates(glm::vec3, float, std::vector<npc::CoverPoint>&) override {}
    glm::vec3 a_{0.0f}, b_{0.0f};
};
}  // namespace

TEST_CASE("nav: a tile from a small level - its layers, and cover behind the low wall and at the wall's end", "[nav]") {
    const TileLayers t = built(small_level());
    REQUIRE(t.layers.size() >= 1);
    INFO("build " << t.build_ms << " ms, " << t.cover.size() << " cover points");
    bool low = false, high_corner = false, high_mid = false;
    for (const npc::CoverPoint& c : t.cover) {
        if (c.low && c.pos.x > 5.0f && c.pos.x < 12.0f && std::abs(c.pos.z - 20.2f) < 1.2f) low = true;
        if (!c.low && std::abs(c.pos.x - 15.2f) < 1.2f && c.pos.z > 21.0f && c.pos.z < 25.0f) high_corner = true;
        if (!c.low && std::abs(c.pos.x - 15.2f) < 1.2f && c.pos.z > 8.0f && c.pos.z < 16.0f) high_mid = true;
    }
    REQUIRE(low);
    REQUIRE(high_corner);
    REQUIRE_FALSE(high_mid);           // (high cover only where one can step out: the wall's end, not its middle)
    for (const npc::CoverPoint& c : t.cover) REQUIRE(std::abs(glm::length(c.normal) - 1.0f) < 1e-3f);
}

TEST_CASE("nav: a path goes round the wall; a straight line through it is not walkable", "[nav]") {
    NavMesh m;
    REQUIRE(m.init(64, 32));
    REQUIRE(m.add_tile(built(small_level())));
    std::vector<glm::vec3> p;
    const glm::vec3 a(8.0f, 0.0f, 8.0f), b(24.0f, 0.0f, 8.0f);
    REQUIRE(m.find_path(a, b, p) == PathStatus::Ok);
    REQUIRE(p.size() >= 3);
    REQUIRE(glm::distance(p.back(), b) < 0.3f);
    REQUIRE(length(p) > 34.0f);                                  // (two diagonals up past the wall's end at z 24 and back down: 36.9 m; straight 16)
    bool round = false;
    for (const glm::vec3& q : p) round = round || q.z > 23.5f;
    REQUIRE(round);
    REQUIRE_FALSE(m.raycast(a, b));
    REQUIRE(m.raycast(a, glm::vec3(8.0f, 0.0f, 16.0f)));
    REQUIRE_FALSE(m.on_mesh(glm::vec3(15.2f, 0.0f, 10.0f), 0.1f));      // (the wall's foot, and the walker's radius round it)
}

TEST_CASE("nav: a moving obstacle closes the gap and opens it again", "[nav]") {
    NavMesh m;
    REQUIRE(m.init(64, 32));
    REQUIRE(m.add_tile(built(small_level())));
    const glm::vec3 a(8.0f, 0.0f, 28.0f), b(24.0f, 0.0f, 28.0f);
    REQUIRE(m.raycast(a, b));
    // a car across the gap at the wall's end (z 24 .. 31): 4.7 x 2 m, turned so that its length runs along z
    const uint32_t car = m.add_box(glm::vec3(15.2f, 0.75f, 27.5f), glm::vec3(1.0f, 0.75f, 4.0f), 0.0f);
    REQUIRE(car != 0);
    while (!m.update(50.0f)) {}
    REQUIRE_FALSE(m.raycast(a, b));
    std::vector<glm::vec3> p;
    REQUIRE(m.find_path(a, b, p) != PathStatus::Ok);              // (no way round: the wall and the car close it)
    REQUIRE(m.remove_obstacle(car));
    while (!m.update(50.0f)) {}
    REQUIRE(m.raycast(a, b));
    REQUIRE(m.find_path(a, b, p) == PathStatus::Ok);
}

TEST_CASE("nav: two crowd agents pass each other without touching", "[nav]") {
    NavMesh m;
    REQUIRE(m.init(64, 32));
    REQUIRE(m.add_tile(built(small_level())));
    NavCrowd crowd(m);
    const int a = crowd.add(glm::vec3(20.0f, 0.0f, 10.0f)), b = crowd.add(glm::vec3(28.0f, 0.0f, 10.0f));
    REQUIRE(a >= 0); REQUIRE(b >= 0);
    REQUIRE(crowd.move_to(a, glm::vec3(28.0f, 0.0f, 10.0f)));
    REQUIRE(crowd.move_to(b, glm::vec3(20.0f, 0.0f, 10.0f)));
    float closest = 1e9f;
    for (int i = 0; i < 300; ++i) {
        crowd.update(0.05f);
        closest = std::min(closest, glm::distance(glm::vec2(crowd.pos(a).x, crowd.pos(a).z), glm::vec2(crowd.pos(b).x, crowd.pos(b).z)));
    }
    INFO("closest " << closest);
    REQUIRE(closest > 0.55f);                                      // (two radii are 0.7: a little give is the crowd's)
    REQUIRE(glm::distance(crowd.pos(a), glm::vec3(28.0f, 0.0f, 10.0f)) < 1.0f);
    REQUIRE(glm::distance(crowd.pos(b), glm::vec3(20.0f, 0.0f, 10.0f)) < 1.0f);
}

TEST_CASE("nav: a baked package reads back and is placed by its frame", "[nav]") {
    float ms = 0.0f;
    const Baked bk = bake_boxes(small_level(), &ms);
    REQUIRE(bk.tiles.size() == 1);
    const std::string file = vibe::test::tmp_path("nav_test.navtiles").string();      // (this run's own: two runs at once)
    REQUIRE(write_baked(file, bk));
    Baked back; std::string why;
    REQUIRE(read_baked_file(file, back, &why));
    REQUIRE(back.tiles.size() == 1);
    REQUIRE(back.tiles[0].layers == bk.tiles[0].layers);
    REQUIRE(back.tiles[0].cover.size() == bk.tiles[0].cover.size());
    // the package at (1000, 50, -2000), turned a quarter round: its +x runs along the chart's -z
    NavWorld w;
    w.start();
    glm::dmat4 f = glm::translate(glm::dmat4(1.0), glm::dvec3(1000.0, 50.0, -2000.0)) * glm::rotate(glm::dmat4(1.0), 1.5707963267948966, glm::dvec3(0.0, 1.0, 0.0));
    w.add_package("small", file, f);
    REQUIRE(w.wait_idle());
    const auto to_chart = [&](glm::vec3 p) { return glm::vec3(glm::mat4(f) * glm::vec4(p, 1.0f)); };
    const glm::vec3 a = to_chart(glm::vec3(8.0f, 0.0f, 8.0f)), b = to_chart(glm::vec3(24.0f, 0.0f, 8.0f));
    REQUIRE(w.has_mesh_at(a));
    const uint32_t id = w.request_path(a, b, 0.35f);
    REQUIRE(w.wait_idle());
    std::vector<glm::vec3> p;
    REQUIRE(w.path_ready(id, p));
    REQUIRE(p.size() >= 3);
    REQUIRE(glm::distance(p.back(), b) < 0.3f);
    REQUIRE(length(p) > 34.0f);                                  // (two diagonals up past the wall's end at z 24 and back down: 36.9 m; straight 16)
    REQUIRE_FALSE(w.raycast_walkable(a, b));
    std::vector<npc::CoverPoint> cv;
    w.cover_candidates(to_chart(glm::vec3(8.0f, 0.0f, 20.0f)), 6.0f, cv);
    REQUIRE(!cv.empty());
    w.stop();
    std::remove(file.c_str());
}

TEST_CASE("nav: the thread builds the tiles round a player, answers paths, and costs the game thread little", "[nav]") {
    NavWorld w;
    Straight fb;
    w.set_fallback(&fb);
    w.start();
    w.set_centres({ glm::vec3(16.0f, 0.0f, 16.0f) }, 20.0f, 60.0f);
    const std::vector<Box> lvl = small_level();
    // what the game does every frame: the ground of a wanted tile gathered and handed over
    int given = 0;
    for (int frame = 0; frame < 400 && given < 64; ++frame) {
        int tx = 0, tz = 0;
        while (w.tile_wanted(tx, tz)) {
            TileInput in; in.tx = tx; in.tz = tz;
            const glm::vec4 r = tile_input_rect(tx, tz);
            for (const Box& b : lvl) if (b.hi.x >= r.x && b.lo.x <= r.z && b.hi.z >= r.y && b.lo.z <= r.w) in.boxes.push_back(b);
            w.give_tile(std::move(in));
            ++given;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (given > 0 && w.wait_idle(50) && !w.tile_wanted(tx, tz)) break;
    }
    REQUIRE(w.wait_idle());
    REQUIRE(w.stats().world_tiles >= 4);
    // paths: asked, picked up a frame later; the cost on the asking thread
    const glm::vec3 a(8.0f, 0.0f, 8.0f), b(24.0f, 0.0f, 8.0f);
    std::vector<uint32_t> ids;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) ids.push_back(w.request_path(a, b, 0.35f));
    const double ask_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 50.0;
    REQUIRE(w.wait_idle());
    std::vector<glm::vec3> p;
    const auto t1 = std::chrono::steady_clock::now();
    int ready = 0; float shortest = 1e9f;
    for (uint32_t id : ids) { ready += w.path_ready(id, p) ? 1 : 0; shortest = std::min(shortest, length(p)); }
    const double pick_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t1).count() / 50.0;
    REQUIRE(ready == 50);
    REQUIRE(shortest > 34.0f);
    INFO("ask " << ask_us << " us, pick up " << pick_us << " us, nav thread path " << w.stats().path_us_mean << " us");
    REQUIRE(ask_us < 50.0);
    REQUIRE(pick_us < 50.0);
    // where no tile is: the fallback's way
    const uint32_t far_id = w.request_path(glm::vec3(500.0f, 0.0f, 500.0f), glm::vec3(520.0f, 0.0f, 500.0f), 0.35f);
    REQUIRE(w.wait_idle());
    REQUIRE_FALSE(w.path_ready(far_id, p));                       // (handed to the fallback now ...)
    REQUIRE(w.path_ready(far_id, p));                             // (... and its answer)
    REQUIRE(fb.asked == 1);
    REQUIRE(p.size() == 2);
    // a parked car in the gap: obstacles go in, the gap closes
    w.set_obstacles({ Obstacle{ 1, glm::vec3(15.2f, 0.75f, 27.5f), 0.0f, glm::vec3(1.0f, 0.75f, 4.0f), false } });
    for (int i = 0; i < 100 && w.stats().obstacles == 0; ++i) w.wait_idle(20);
    REQUIRE(w.wait_idle());
    REQUIRE(w.stats().obstacles == 1);
    REQUIRE_FALSE(w.raycast_walkable(glm::vec3(8.0f, 0.0f, 28.0f), glm::vec3(24.0f, 0.0f, 28.0f)));
    // the player walks away: the tiles go
    w.set_centres({ glm::vec3(5000.0f, 0.0f, 5000.0f) }, 20.0f, 60.0f);
    for (int i = 0; i < 100 && w.stats().world_tiles > 0; ++i) w.wait_idle(20);
    REQUIRE(w.stats().world_tiles == 0);
    w.stop();
}

// ------------------------------------------------------------------ round 2 (2026-12-10)
namespace {
// A NavWorld whose world tiles are built from a level as the game gathers them (until none is wanted).
void feed_world(NavWorld& w, const std::vector<Box>& lvl) {
    for (int frame = 0; frame < 400; ++frame) {
        int tx = 0, tz = 0, n = 0;
        while (w.tile_wanted(tx, tz)) {
            TileInput in; in.tx = tx; in.tz = tz;
            const glm::vec4 r = tile_input_rect(tx, tz);
            for (const Box& b : lvl) if (b.hi.x >= r.x && b.lo.x <= r.z && b.hi.z >= r.y && b.lo.z <= r.w) in.boxes.push_back(b);
            w.give_tile(std::move(in));
            ++n;
        }
        w.wait_idle(100);
        if (n == 0 && w.stats().world_tiles > 0) break;               // (nothing more wanted: tile_wanted said no this round)
    }
    REQUIRE(w.wait_idle());
}
}  // namespace

TEST_CASE("nav: a shut door closes its doorway, an open one does not; doors people open never do", "[nav]") {
    NavMesh m;
    REQUIRE(m.init(64, 32));
    REQUIRE(m.add_tile(built(small_level())));
    // a door 7 m wide in the gap at the wall's end (x 15.2, z 24 .. 31): its leaf runs along +z from the hinge
    door::Def d; d.hinge = glm::vec3(15.2f, 0.0f, 24.0f); d.yaw = -1.5707963f; d.width = 7.0f; d.height = 2.2f;
    REQUIRE(glm::distance(door::doorway(d), glm::vec3(15.2f, 0.0f, 27.5f)) < 1e-3f);
    door::State shut, open; open.open = 1.0f;
    REQUIRE(door_blocks(d, shut));
    REQUIRE_FALSE(door_blocks(d, open));
    const Obstacle o = door_obstacle(d, 1);
    const uint32_t ref = m.add_box(o.pos, o.half, o.yaw);
    REQUIRE(ref != 0);
    while (!m.update(50.0f)) {}
    const glm::vec3 a(8.0f, 0.0f, 28.0f), b(24.0f, 0.0f, 28.0f);
    std::vector<glm::vec3> p;
    REQUIRE(m.find_path(a, b, p) != PathStatus::Ok);              // (shut: no way through)
    REQUIRE(m.remove_obstacle(ref));
    while (!m.update(50.0f)) {}
    REQUIRE(m.find_path(a, b, p) == PathStatus::Ok);              // (open)
    door::Def autom = d; autom.flags = door::kAuto;
    REQUIRE_FALSE(door_blocks(autom, shut));
    autom.flags = door::kNpcOpens | door::kLocked;
    REQUIRE(door_blocks(autom, open));                             // (locked: always)
}

TEST_CASE("nav: a walker crosses a package's edge on one path, and a package's islands are joined by the world's mesh", "[nav]") {
    // the package: two decks 0.3 m high on the floor, 3 m apart (a bar's decks on the sand); its bake has only them
    const std::vector<Box> decks = { { glm::vec3(20.0f, 0.0f, 25.0f), glm::vec3(23.0f, 0.3f, 29.0f), kAreaPaved },
                                     { glm::vec3(26.0f, 0.0f, 25.0f), glm::vec3(29.0f, 0.3f, 29.0f), kAreaPaved } };
    const std::string file = vibe::test::tmp_path("nav_test_decks.navtiles").string();
    REQUIRE(write_baked(file, bake_boxes(decks)));
    NavWorld w;
    w.start();
    w.add_package("decks", file, glm::dmat4(1.0));
    // the world's tiles have the level and the decks (the game gathers the packages' colliders too)
    std::vector<Box> lvl = small_level();
    lvl.insert(lvl.end(), decks.begin(), decks.end());
    w.set_centres({ glm::vec3(16.0f, 0.0f, 16.0f) }, 20.0f, 60.0f);
    feed_world(w, lvl);
    const auto ask = [&](glm::vec3 a, glm::vec3 b) {
        const uint32_t id = w.request_path_strict(a, b, 0.35f);
        REQUIRE(w.wait_idle());
        std::vector<glm::vec3> p;
        REQUIRE(w.path_ready(id, p));
        return p;
    };
    // from the floor west of the wall onto a deck: round the wall, up onto the deck, no gap in it
    const glm::vec3 deck_a(21.5f, 0.3f, 27.0f), deck_b(27.5f, 0.3f, 27.0f);
    std::vector<glm::vec3> p = ask(glm::vec3(8.0f, 0.0f, 28.0f), deck_a);
    REQUIRE(p.size() >= 2);
    REQUIRE(glm::distance(p.back(), deck_a) < 0.5f);
    REQUIRE(length(p) < 25.0f);                                    // (14 m straight; round nothing - the gap is open)
    // deck to deck: the bake has no way (two islands); the world's mesh has
    p = ask(deck_a, deck_b);
    REQUIRE(p.size() >= 2);
    REQUIRE(glm::distance(p.back(), deck_b) < 0.5f);
    REQUIRE(length(p) < 9.0f);
    w.stop();
    std::remove(file.c_str());
}

TEST_CASE("nav: crowd avoidance - two who meet pass each other, eight who cross a ring all get through", "[nav]") {
    using npc::AvoidNb;
    // nobody near: the velocity wanted
    REQUIRE(glm::distance(npc::avoid_velocity(glm::vec2(0.0f), glm::vec2(0.0f), glm::vec2(1.4f, 0.0f), 0.34f, 1.6f, nullptr, 0), glm::vec2(1.4f, 0.0f)) < 1e-5f);
    const auto run = [](std::vector<glm::vec2> pos, const std::vector<glm::vec2>& goal, float& closest, int& arrived, double& us) {
        std::vector<glm::vec2> vel(pos.size(), glm::vec2(0.0f));
        closest = 1e9f; arrived = 0; us = 0.0; int calls = 0;
        for (int step = 0; step < 600; ++step) {
            std::vector<glm::vec2> nv(pos.size());
            for (size_t i = 0; i < pos.size(); ++i) {
                const glm::vec2 d = goal[i] - pos[i];
                const float l = glm::length(d);
                const glm::vec2 want = l > 0.1f ? d / l * std::min(1.4f, l * 2.0f) : glm::vec2(0.0f);
                AvoidNb nb[npc::kAvoidNb]; int n = 0;
                for (size_t j = 0; j < pos.size() && n < npc::kAvoidNb; ++j)
                    if (j != i && glm::distance(pos[i], pos[j]) < npc::kAvoidRange) nb[n++] = { pos[j], vel[j], 0.34f };
                const auto t0 = std::chrono::steady_clock::now();
                nv[i] = npc::avoid_velocity(pos[i], vel[i], want, 0.34f, 1.6f, nb, n);
                us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count(); ++calls;
            }
            for (size_t i = 0; i < pos.size(); ++i) { vel[i] += (nv[i] - vel[i]) * 0.5f; pos[i] += vel[i] * 0.05f; }
            for (size_t i = 0; i < pos.size(); ++i) for (size_t j = i + 1; j < pos.size(); ++j) closest = std::min(closest, glm::distance(pos[i], pos[j]));
        }
        for (size_t i = 0; i < pos.size(); ++i) arrived += glm::distance(pos[i], goal[i]) < 0.5f;
        us /= std::max(calls, 1);
    };
    float closest; int arrived; double us;
    run({ glm::vec2(0.0f, 0.0f), glm::vec2(8.0f, 0.05f) }, { glm::vec2(8.0f, 0.0f), glm::vec2(0.0f, 0.05f) }, closest, arrived, us);
    INFO("head on: closest " << closest << " m, " << us << " us a velocity");
    REQUIRE(arrived == 2);
    REQUIRE(closest > 0.6f);                                       // (two radii: 0.68)
    std::vector<glm::vec2> pos, goal;
    for (int k = 0; k < 8; ++k) { const float a = float(k) * 0.785398f; pos.push_back(glm::vec2(std::cos(a), std::sin(a)) * 5.0f); goal.push_back(-pos.back()); }
    run(pos, goal, closest, arrived, us);
    INFO("ring of eight: closest " << closest << " m, " << us << " us a velocity");
    REQUIRE(arrived == 8);
    REQUIRE(closest > 0.5f);
    REQUIRE(us < 50.0);
}

TEST_CASE("nav: a baked file whose layer is smaller than a layer's head is refused, not read past its end", "[nav]") {
    Baked bk = bake_boxes(small_level());
    REQUIRE(bk.tiles.size() == 1);
    REQUIRE_FALSE(bk.tiles[0].layers.empty());
    bk.tiles[0].layers[0].resize(8);                   // (a damaged or made-up package: the sum is right, the layer is not)
    const std::string file = vibe::test::tmp_path("nav_test_short.navtiles").string();
    REQUIRE(write_baked(file, bk));
    Baked back; std::string why;
    REQUIRE_FALSE(read_baked_file(file, back, &why));
    REQUIRE_FALSE(why.empty());
    std::remove(file.c_str());
}

TEST_CASE("nav: a tile whose colliders changed is asked for again and built anew in its place", "[nav]") {
    NavWorld w;
    w.start();
    w.set_centres({ glm::vec3(16.0f, 0.0f, 16.0f) }, 20.0f, 60.0f);
    // what the game does every frame, with the level as it is at that moment
    const auto feed = [&](const std::vector<Box>& lvl) {
        int tx = 0, tz = 0, n = 0;
        while (w.tile_wanted(tx, tz)) {
            TileInput in; in.tx = tx; in.tz = tz;
            const glm::vec4 r = tile_input_rect(tx, tz);
            for (const Box& b : lvl) if (b.hi.x >= r.x && b.lo.x <= r.z && b.hi.z >= r.y && b.lo.z <= r.w) in.boxes.push_back(b);
            w.give_tile(std::move(in));
            ++n;
        }
        return n;
    };
    // the floor alone: the package's walls have not come yet
    const std::vector<Box> floor = { small_level()[0] };
    const glm::vec3 a(8.0f, 0.0f, 8.0f), b(24.0f, 0.0f, 8.0f);
    for (int frame = 0, given = 0; frame < 400; ++frame) {
        given += feed(floor);
        w.wait_idle(20);
        if (given > 0 && w.stats().world_tiles >= 4 && w.stats().wanted == 0) break;
    }
    REQUIRE(w.wait_idle());
    REQUIRE(w.raycast_walkable(a, b));                             // nothing between them yet
    const int tiles = w.stats().world_tiles;
    // the walls come: the tile under them is stale - it is asked for again, the others are not
    w.invalidate_tiles({ { 0, 0 } });
    int again = 0;
    for (int frame = 0; frame < 400 && w.raycast_walkable(a, b); ++frame) { again += feed(small_level()); w.wait_idle(20); }
    REQUIRE(w.wait_idle());
    REQUIRE(again == 1);
    REQUIRE_FALSE(w.raycast_walkable(a, b));                       // the wall is in the mesh now
    REQUIRE(w.stats().world_tiles == tiles);                       // built in its place: no tile was dropped for it
    // a tile handed over BEFORE its colliders changed is thrown away, and asked for again
    w.set_centres({ glm::vec3(5016.0f, 0.0f, 16.0f) }, 20.0f, 60.0f);
    for (int i = 0; i < 100 && w.stats().wanted == 0; ++i) w.wait_idle(20);
    int tx = 0, tz = 0;
    REQUIRE(w.tile_wanted(tx, tz));
    w.invalidate_tiles({ { tx, tz } });
    int tx2 = 0, tz2 = 0;
    bool asked = false;
    for (int i = 0; i < 100 && !asked; ++i) { while (w.tile_wanted(tx2, tz2)) asked = asked || (tx2 == tx && tz2 == tz); w.wait_idle(20); }
    REQUIRE(asked);
}

TEST_CASE("nav: answers nobody picks up are dropped oldest first - the newest is still there", "[nav]") {
    NavWorld w;
    w.start();
    const glm::vec3 a(8.0f, 0.0f, 8.0f), b(24.0f, 0.0f, 8.0f);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 4300; ++i) ids.push_back(w.request_path(a, b, 0.35f));      // (askers who asked again, or are gone)
    REQUIRE(w.wait_idle());
    std::vector<glm::vec3> p;
    REQUIRE(w.path_ready(ids.back(), p));                          // (all 4300 went at once before, the newest with them)
    REQUIRE(p.size() == 2);
    REQUIRE_FALSE(w.path_ready(ids.front(), p));                   // the oldest are gone
}
