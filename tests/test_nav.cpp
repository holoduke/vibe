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
#include "nav/nav_file.h"
#include "nav/nav_mesh.h"
#include "nav/nav_world.h"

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
    const std::string file = "build_nav_test.navtiles";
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
