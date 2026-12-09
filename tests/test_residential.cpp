// Shoreside, the residential quarter (engine/residential.h): a plot's frame carried to the quarter's,
// what is drawn of a house at which distance, and the model's layout as the script wrote it
// (assets/places/shoreside/place.pkg): no two plots overlap, none stands on a street, all are on the terrace.
#include "engine/residential.h"
#include "engine/place_package.h"
#include "engine/world_places.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "game/player.h"
#include "game/collision.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "home_level.h"
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

static bool near3(glm::vec3 a, glm::vec3 b) { return glm::distance(a, b) < 1e-4f; }

TEST_CASE("resi: a house line is read, a wrong one refused", "[resi]") {
    resi::Plot p;
    REQUIRE(resi::parse_house("house c 1 3 5 -32.000 0.000 -1.000 1\n", p));
    REQUIRE(p.design == 'c');
    REQUIRE(p.mirror);
    REQUIRE(p.colours == 3);
    REQUIRE(p.number == 5);
    REQUIRE(near3(p.at, glm::vec3(-32.0f, 0.0f, -1.0f)));
    REQUIRE(p.turns == 1);
    REQUIRE(resi::parse_house("house a 0 6 1 0 0 0 -1", p));
    REQUIRE(p.colours == 2);          // (wrapped into 0 .. 3)
    REQUIRE(p.turns == 3);
    REQUIRE_FALSE(resi::parse_house("house a 0 0 1 0 0", p));
    REQUIRE_FALSE(resi::parse_house("box 0 0 0 1 1 1", p));
    REQUIRE_FALSE(resi::parse_house("house ab 0 0 1 0 0 0 0", p));
}

TEST_CASE("resi: quarter turns carry a plot's frame to the quarter's", "[resi]") {
    // a plot's front (+z of its frame) faces the street: south, east, north, west for 0 .. 3 turns
    resi::Plot p;
    const glm::vec3 want[4] = { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 0, -1 }, { -1, 0, 0 } };
    for (int t = 0; t < 4; ++t) { p.turns = t; REQUIRE(near3(resi::front(p), want[t])); }
    // four quarter turns are none; a turn keeps lengths and the height
    const glm::vec3 v(3.0f, 2.0f, -5.0f);
    REQUIRE(near3(resi::turned(resi::turned(resi::turned(resi::turned(v, 1), 1), 1), 1), v));
    REQUIRE(near3(resi::turned(resi::turned(v, 1), 2), resi::turned(v, 3)));
    for (int t = 0; t < 4; ++t) { REQUIRE(resi::turned(v, t).y == v.y); REQUIRE(std::abs(glm::length(resi::turned(v, t)) - glm::length(v)) < 1e-5f); }
    // a point: mirrored first (in the plot's frame), then turned, then moved
    p.turns = 1; p.mirror = true; p.at = glm::vec3(10.0f, 0.0f, 20.0f);
    REQUIRE(near3(resi::to_site(p, glm::vec3(2.0f, 1.0f, -6.0f)), glm::vec3(10.0f - 6.0f, 1.0f, 20.0f + 2.0f)));
    // a box stays a box, with min under max
    glm::vec3 lo, hi;
    resi::box_to_site(p, glm::vec3(-1.0f, 0.0f, -8.0f), glm::vec3(4.0f, 3.0f, -2.0f), lo, hi);
    REQUIRE(lo.x <= hi.x); REQUIRE(lo.y <= hi.y); REQUIRE(lo.z <= hi.z);
    REQUIRE(std::abs((hi.x - lo.x) - 6.0f) < 1e-4f);          // (its length along the plot's z lies along x now)
    REQUIRE(std::abs((hi.z - lo.z) - 5.0f) < 1e-4f);
    // the matrix of an unmirrored plot does what to_site does
    p.mirror = false;
    const glm::vec3 origin(1916.0f, 48.5f, 2715.0f), q(2.0f, 1.0f, -6.0f);
    for (int t = 0; t < 4; ++t) {
        p.turns = t;
        const glm::mat4 M = resi::matrix(p, origin);
        REQUIRE(glm::distance(glm::vec3(M * glm::vec4(q, 1.0f)), origin + resi::to_site(p, q)) < 1e-3f);
        REQUIRE(std::abs(glm::determinant(glm::mat3(M)) - 1.0f) < 1e-5f);      // (a turn, never a mirror: the triangles keep their winding)
    }
}

TEST_CASE("resi: the level of a house goes by distance and does not flicker at a boundary", "[resi]") {
    REQUIRE(resi::pick_level(-1, 10.0f) == resi::kNear);
    REQUIRE(resi::pick_level(-1, 200.0f) == resi::kMid);
    REQUIRE(resi::pick_level(-1, 900.0f) == resi::kFar);
    // between `in` and `out` a house stays as it is, whichever way it came
    const float mid = 0.5f * (resi::kNearIn + resi::kNearOut);
    REQUIRE(resi::pick_level(resi::kNear, mid) == resi::kNear);
    REQUIRE(resi::pick_level(resi::kMid, mid) == resi::kMid);
    const float fard = 0.5f * (resi::kMidIn + resi::kMidOut);
    REQUIRE(resi::pick_level(resi::kMid, fard) == resi::kMid);
    REQUIRE(resi::pick_level(resi::kFar, fard) == resi::kFar);
    // a walk out and back: the level never goes back and forth while the distance goes one way
    int lv = resi::kNear, changes = 0;
    for (float d = 0.0f; d < 600.0f; d += 0.5f) { const int n = resi::pick_level(lv, d); REQUIRE(n >= lv); changes += n != lv; lv = n; }
    REQUIRE(lv == resi::kFar);
    REQUIRE(changes == 2);
    for (float d = 600.0f; d > 0.0f; d -= 0.5f) { const int n = resi::pick_level(lv, d); REQUIRE(n <= lv); lv = n; }
    REQUIRE(lv == resi::kNear);
    // a jump (the eye put somewhere else) lands on the right level at once
    REQUIRE(resi::pick_level(resi::kFar, 5.0f) == resi::kNear);
    REQUIRE(resi::pick_level(resi::kNear, 5000.0f) == resi::kFar);
    // rooms are drawn only where the whole shell is; props go before the shell does not
    REQUIRE(resi::kRoomsOut < resi::kNearIn);
    REQUIRE(resi::kPropsIn > resi::kNearOut);
    REQUIRE(resi::shown(false, resi::kRoomsIn - 1.0f, resi::kRoomsIn, resi::kRoomsOut));
    REQUIRE_FALSE(resi::shown(true, resi::kRoomsOut + 1.0f, resi::kRoomsIn, resi::kRoomsOut));
    REQUIRE(resi::shown(true, 0.5f * (resi::kRoomsIn + resi::kRoomsOut), resi::kRoomsIn, resi::kRoomsOut));
    REQUIRE_FALSE(resi::shown(false, 0.5f * (resi::kRoomsIn + resi::kRoomsOut), resi::kRoomsIn, resi::kRoomsOut));
    // the one far model takes over beyond every house's own change to a box, and is read from farther than that
    REQUIRE(resi::kMergedOut > resi::kMidOut);
    REQUIRE(resi::kMergedIn > resi::kMergedOut);
    REQUIRE(resi::kRead > resi::kMergedIn);
    REQUIRE(resi::kRoomsRead > resi::kRoomsOut);
    // some windows of every house are lit at night, and not the same ones everywhere
    int count[5] = {}, patterns = 0; bool seen[16] = {};
    for (int p = 0; p < 18; ++p) {
        int n = 0, pat = 0;
        for (int g = 0; g < resi::kWindowGroups; ++g) if (resi::window_lit(p, g)) { ++n; pat |= 1 << g; }
        REQUIRE(n >= 1);
        REQUIRE(n <= 3);
        REQUIRE((n == 1) == !resi::house_home(p));           // (the house with one lit group is the one nobody is home in)
        ++count[n];
        if (!seen[pat]) { seen[pat] = true; ++patterns; }
        for (int g = 0; g < resi::kWindowGroups; ++g) {       // a lit window is warm or a screen's blue - never grey, never dark
            const int tone = resi::window_tone(p, g);
            REQUIRE(tone >= 0);
            REQUIRE(tone < resi::kWindowTones);
            const glm::vec3 c = resi::window_colour(tone);
            REQUIRE(std::max({ c.r, c.g, c.b }) > 0.6f);
            REQUIRE(std::abs(c.r - c.b) > 0.25f);
        }
    }
    REQUIRE(count[2] + count[3] >= 12);
    REQUIRE(patterns >= 6);
}

TEST_CASE("resi: the quarter's plots as the model has them - on the terrace, apart, off the streets", "[resi]") {
    // (the quarter is the place package assets/places/shoreside: the plots are its manifest's `plot` lines)
    std::ifstream man(VIBE_SOURCE_DIR "/assets/places/shoreside/place.pkg");
    REQUIRE(man.good());
    const std::string text((std::istreambuf_iterator<char>(man)), std::istreambuf_iterator<char>());
    place_package::Package pk;
    std::string err;
    INFO(err);
    REQUIRE(place_package::parse(text, pk, &err));
    REQUIRE(pk.id == "shoreside");
    REQUIRE(pk.designs.size() == 5);
    REQUIRE(pk.colour_sets == 4);
    std::vector<resi::Plot> plots;
    for (const place_package::Plot& q : pk.plots) {
        resi::Plot p;
        p.design = pk.designs[size_t(q.design)].name[0]; p.mirror = q.mirror; p.colours = q.colours; p.number = q.number; p.at = q.at; p.turns = q.turns;
        plots.push_back(p);
    }
    std::ifstream in(VIBE_SOURCE_DIR "/assets/places/shoreside/street.col");
    REQUIRE(in.good());
    struct Rect { float x0, z0, x1, z1; };
    std::vector<Rect> pads;
    std::string line;
    while (std::getline(in, line)) {
        Rect r; float h0, h1;
        if (std::sscanf(line.c_str(), "pad %f %f %f %f %f %f", &r.x0, &r.z0, &r.x1, &r.z1, &h0, &h1) == 6 && h0 < 0.1f) pads.push_back(r);      // (the asphalt: the pavements are 0.2 up)
    }
    REQUIRE(plots.size() >= 14);
    REQUIRE(plots.size() <= 24);
    REQUIRE_FALSE(pads.empty());
    // a plot: 18 m along the street, 22 m deep behind its front edge (make_shoreside.py), in the quarter's frame
    auto box = [](const resi::Plot& p, glm::vec3& lo, glm::vec3& hi) {
        resi::Plot q = p; q.mirror = false;
        resi::box_to_site(q, glm::vec3(-9.0f, 0.0f, -22.0f), glm::vec3(9.0f, 0.0f, 0.0f), lo, hi);
    };
    bool designs[5] = {};
    for (size_t i = 0; i < plots.size(); ++i) {
        glm::vec3 lo, hi;
        box(plots[i], lo, hi);
        REQUIRE(plots[i].design >= 'a'); REQUIRE(plots[i].design <= 'e');
        designs[plots[i].design - 'a'] = true;
        // inside the terrace's rectangle
        REQUIRE(resi::kOriginX + lo.x >= resi::kBox[0] - 0.01f); REQUIRE(resi::kOriginX + hi.x <= resi::kBox[2] + 0.01f);
        REQUIRE(resi::kOriginZ + lo.z >= resi::kBox[1] - 0.01f); REQUIRE(resi::kOriginZ + hi.z <= resi::kBox[3] + 0.01f);
        // no two plots share ground
        for (size_t j = i + 1; j < plots.size(); ++j) {
            glm::vec3 lo2, hi2;
            box(plots[j], lo2, hi2);
            const bool apart = lo.x >= hi2.x - 0.01f || lo2.x >= hi.x - 0.01f || lo.z >= hi2.z - 0.01f || lo2.z >= hi.z - 0.01f;
            INFO("plots " << plots[i].number << " and " << plots[j].number);
            REQUIRE(apart);
        }
        // none on a street's asphalt
        for (const Rect& r : pads) {
            const bool apart = lo.x >= r.x1 - 0.01f || r.x0 >= hi.x - 0.01f || lo.z >= r.z1 - 0.01f || r.z0 >= hi.z - 0.01f;
            INFO("plot " << plots[i].number);
            REQUIRE(apart);
        }
        // every house number once
        for (size_t j = i + 1; j < plots.size(); ++j) REQUIRE(plots[i].number != plots[j].number);
    }
    for (bool d : designs) REQUIRE(d);         // (all five designs are built)
}

TEST_CASE("resi: home's level file has the quarter where the code has it", "[resi]") {
    std::stringstream ss(test::home_level_text());      // (home.places and the place packages' own blocks: tests/home_level.h)
    places::Registry R;
    R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
    R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
    std::string err;
    REQUIRE(R.parse(ss.str(), &err));
    REQUIRE(R.find("shoreside") != nullptr);
    REQUIRE(R.find("shoreside_paving") != nullptr);
    const glm::vec3 o = R.origin("shoreside", glm::vec3(0.0f));
    REQUIRE(near3(o, glm::vec3(resi::kOriginX, resi::kOriginY, resi::kOriginZ)));
    // the gate is on the terrace's west edge, and the road's last points come to it from the west
    REQUIRE(resi::kGateX == resi::kBox[0]);
    REQUIRE(resi::kGateZ > resi::kBox[1]); REQUIRE(resi::kGateZ < resi::kBox[3]);
    REQUIRE(resi::kRoadVia[4][0] < resi::kGateX);
}

// A PLAYER WALKS EVERY HOUSE (2026-12-03, round 2). Each design's .col file has a tour (`walk x y z`, written by
// make_shoreside.py beside the walls it passes): from the pavement in at the front door, through every room, up
// the stairs where there are any, the rooms upstairs, down again and out. Here the game's own player - his box,
// his step height, his slide move (game/player.h update_player) - walks it against the design's colliders, as it
// is and mirrored: every point must be reached, and indoors with his feet on that floor (a fall through a floor,
// stairs that do not carry or a table behind a door fail here, with the place). The game's hook for the same
// walk in the running game: VIBE_TEST_RESI_WALK (residential.cpp).
namespace {
struct ResiTour { std::vector<collision::AABB> cols; std::vector<glm::vec4> pts; };
ResiTour resi_tour(char design, bool mirror) {
    ResiTour T;
    std::ifstream in(std::string(VIBE_SOURCE_DIR "/assets/places/shoreside/house_") + design + ".col");
    std::string line;
    auto box = [&](glm::vec3 a, glm::vec3 b) {
        if (mirror) { a.x = -a.x; b.x = -b.x; }
        T.cols.push_back({ glm::min(a, b), glm::max(a, b) });
    };
    while (std::getline(in, line)) {
        glm::vec3 p, q; float h0 = 0.0f, h1 = 0.0f;
        if (std::sscanf(line.c_str(), "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) box(p, q);
        else if (std::sscanf(line.c_str(), "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) box(glm::vec3(p.x, -0.7f, p.z), glm::vec3(q.x, std::max(h0, h1), q.z));      // (the paving is solid: paved_colliders)
        else if (std::sscanf(line.c_str(), "walk %f %f %f", &p.x, &p.y, &p.z) == 3) T.pts.push_back(glm::vec4(mirror ? -p.x : p.x, std::max(p.y, 0.0f), p.z, p.y > -0.5f ? 1.0f : 0.0f));
    }
    T.cols.push_back({ glm::vec3(-60.0f, -4.0f, -60.0f), glm::vec3(60.0f, 0.0f, 60.0f) });      // the terrace
    return T;
}
}  // namespace

TEST_CASE("resi: a player walks every design - in at the front door, every room, up the stairs, down and out", "[resi][walk]") {
    for (char d = 'a'; d <= 'e'; ++d)
        for (int mirror = 0; mirror < 2; ++mirror) {
            const ResiTour T = resi_tour(d, mirror != 0);
            INFO("house_" << d << (mirror ? " mirrored" : ""));
            REQUIRE(T.pts.size() >= 20);
            REQUIRE(T.cols.size() > 40);
            bool upstairs = false;
            for (const glm::vec4& p : T.pts) upstairs = upstairs || p.y > 2.5f;
            REQUIRE(upstairs == (d == 'b' || d == 'c' || d == 'e'));       // (the two-storey designs' tours go up)
            game::Player P;
            const float half = game::Player::kHalfExtents.y, dt = 1.0f / 60.0f;
            P.position = glm::vec3(T.pts[0]) + glm::vec3(0.0f, half + 0.3f, 0.0f);
            for (int i = 0; i < 60; ++i) game::update_player(P, game::PlayerInput{}, T.cols, dt);
            for (size_t k = 0; k < T.pts.size(); ++k) {
                const glm::vec4 tg = T.pts[k];
                float best = 1e9f; int since = 0; bool reached = false;
                for (int step = 0; step < 60 * 40 && !reached; ++step) {
                    const float dx = tg.x - P.position.x, dz = tg.z - P.position.z, dist = std::sqrt(dx * dx + dz * dz);
                    if (dist < 0.25f && (tg.w < 0.5f || P.on_ground)) { reached = true; break; }      // (there, and landed: he comes off the stairs in a hop)
                    if (dist < best - 0.04f) { best = dist; since = 0; } else if (++since > 300) break;
                    game::PlayerInput in;
                    P.yaw = std::atan2(dx, -dz); P.pitch = 0.0f;
                    in.ay = std::clamp(dist * 1.6f, 0.35f, 1.0f);
                    game::update_player(P, in, T.cols, dt);
                }
                INFO("point " << k << " of " << T.pts.size() << " (" << tg.x << ", " << tg.y << ", " << tg.z << "): he stands at (" << P.position.x << ", " << P.position.y - half << ", " << P.position.z << ")");
                REQUIRE(reached);
                if (tg.w > 0.5f) REQUIRE(std::abs((P.position.y - half) - tg.y) < 0.30f);
            }
        }
}
