// THE ROAD NETWORK AS A FILE (engine/highway_roadnet.h; docs/ARCHITECTURE.md "Highways as data: the bake").
// The game reads assets/world/home.roadnet instead of searching the roads at every start. These hold the bake to the
// search: a searched network written and read back is the same state bit for bit and answers every query alike; the
// shipped file, when it claims today's inputs, IS today's search; the signature moves with what the roads are made of.
#include <catch2/catch_test_macros.hpp>

#include "engine/highway.h"
#include "engine/highway_roadnet.h"
#include "engine/road_paint.h"
#include "engine/paint.h"
#include "engine/junction_check.h"
#include "engine/resource.h"
#include "engine/water_course.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

namespace {
constexpr float kWl = highway::roadnet::kWaterLevel;

// What the network answers at points along and beside every road (the cell index is made again when a bake is read:
// the queries must not know the difference).
std::string answers() {
    std::ostringstream o;
    auto bits = [&](float f) { uint32_t u; std::memcpy(&u, &f, 4); o << u << ' '; };
    for (int li = 0; li < highway::line_count(); ++li) {
        const std::vector<glm::vec3>& P = highway::line_points(li);
        for (size_t i = 0; i < P.size(); i += 37) {
            for (float off : { 0.0f, 3.1f, -6.7f, 12.5f, 40.0f }) {
                const float x = P[i].x + off, z = P[i].z - 0.5f * off;
                float d = 0, h = 0, s = 0; int l = -1;
                o << highway::nearest(x, z, 64.0f, d, h, s, l) << ' ' << l << ' ';
                bits(d); bits(h); bits(s);
                bits(highway::distance(x, z)); bits(highway::ground(10.0f, x, z));
                float dk = 0; o << highway::deck(x, z, dk) << ' '; bits(dk);
                o << highway::on_line(x, z, P[i].y) << ' ' << highway::on_dirt(x, z) << ' ' << highway::in_track_works(x, z) << '\n';
            }
        }
    }
    o << highway::road_line("course") << highway::road_line("south") << highway::road_line("quarry/haul") << highway::junctions().size();
    return o.str();
}
std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

// (one case: the search takes most of a second)
TEST_CASE("roadbake: a searched network written and read back is the same, bit for bit; the shipped bake is today's search", "[roadbake]") {
    // (the game builds the roads BEFORE the streams are laid out - world.cpp -, and the natural ground carves a stream once there
    //  is one: another test of this process may have left one - test_water_course.cpp. Without it, as at the game's start.)
    wc::build_streams({}, kWl, [](float, float) { return 0.0f; }, [](float, float) { return kWl; });
    highway::roadnet::reset();
    highway::roadnet::search(kWl);
    REQUIRE(highway::ready());
    REQUIRE(std::string(highway::roadnet::source()) == "search");
    REQUIRE(highway::line_count() > 10);
    // (the terrain's hit pass hands the land back at once far from every road - highway.h far_is_plain: every lane's
    //  junction of the level lies where the field holds the road it leaves. A lane off a narrow road, or one under a
    //  bridge, turns this off - the picture stays right, the march from the air is 1.3 ms slower: look at the lane.)
    REQUIRE(highway::far_is_plain());
    // EVERY JUNCTION KEEPS THE RULES (engine/junction_check.h; `vibe_roadbake --junctions` prints the numbers): no arm that
    // meets its road at an odd angle, bends or S-bends in its mouth, narrows or widens, twists or steps.
    {
        const std::vector<highway::junction_check::Arm> arms = highway::junction_check::measure(kWl);
        CHECK(arms.size() > 20);
        for (const highway::junction_check::Arm& a : arms) {
            INFO(highway::junction_check::describe(a));
            CHECK(a.breaches.empty());
        }
    }
    const std::string searched = highway::roadnet::state();
    const std::string q_searched = answers();
    const std::vector<uint8_t> file = highway::roadnet::save(kWl);
    REQUIRE(!file.empty());

    // read back into a fresh network
    highway::roadnet::reset();
    REQUIRE_FALSE(highway::ready());
    std::string why;
    REQUIRE(highway::roadnet::load(file, kWl, &why));
    REQUIRE(std::string(highway::roadnet::source()) == "bake");
    REQUIRE(highway::far_is_plain());      // (asked again of the network read back)
    CHECK(highway::roadnet::state() == searched);
    CHECK(answers() == q_searched);

    // ROADS BY ID AND CHAINAGE (highway.h RoadAt): every line has an id of its own, and the id answers as the line does
    {
        const std::vector<std::string> ids = highway::road_ids();
        std::set<std::string> seen;
        for (size_t li = 0; li < ids.size(); ++li) {
            INFO("line " << li << " id '" << ids[li] << "'");
            CHECK(!ids[li].empty());
            CHECK(ids[li].rfind("line/", 0) != 0);          // (a line nobody named)
            CHECK(seen.insert(ids[li]).second);
            CHECK(highway::road_line(ids[li]) == int(li));
            float s0 = 0, s1 = 0;
            REQUIRE(highway::road_range(ids[li], s0, s1));
            CHECK(highway::road_width(ids[li]) == highway::line_width(int(li)));
            CHECK(highway::road_points(ids[li]) == &highway::line_points(int(li)));
            glm::vec3 pa, pb; glm::vec2 da, db;
            const float s = 0.37f * s0 + 0.63f * s1;
            REQUIRE(highway::road_point(ids[li], s, pa, da));
            REQUIRE(highway::point_on(int(li), s, pb, db));
            CHECK(pa == pb);
            CHECK(da == db);
        }
        const char* ramps[4] = { "interchange/r1", "interchange/r2", "interchange/r4", "interchange/r3" };
        for (int r = 0; r < 4; ++r) CHECK(highway::road_line(ramps[r]) == highway::ramp_line(r));
        CHECK(highway::road_line("quarry/haul") == highway::quarry_road_line());
        CHECK(highway::road_line("hill_track") == highway::hill_track_line());
        CHECK(highway::road_line("track/pit") == highway::track_pit_line());
        int loop = -1, access = -1; highway::track_lines(loop, access);
        CHECK(highway::road_line("track/loop") == loop);
        CHECK(highway::road_line("track/access") == access);
        // (road_nearest is nearest() as (id, chainage))
        const std::vector<glm::vec3>& C = highway::line_points(highway::road_line("course"));
        for (size_t i = 0; i < C.size(); i += 101) {
            highway::RoadAt at; float d, h, s; int l = -1;
            REQUIRE(highway::road_nearest(C[i].x + 2.0f, C[i].z, 64.0f, at));
            REQUIRE(highway::nearest(C[i].x + 2.0f, C[i].z, 64.0f, d, h, s, l));
            CHECK(at.id == ids[size_t(l)]);
            CHECK(at.s == s); CHECK(at.d == d); CHECK(at.h == h);
        }
    }

    // THE INTERCHANGE'S PAINT (engine/road_paint.h): what vibe_roadbake writes as assets/world/home.paint parses with the
    // engine's own parser (engine/paint.h), has both edge lines of every ramp and a gore at least where each ramp leaves
    // or joins a road, its polygons within one atlas layer; the shipped file, when there is one, is today's.
    {
        highway::roadnet::PaintStats ps;
        const std::string text = highway::roadnet::paint_text(&ps);
        paint::File pf;
        std::string err;
        if (!paint::parse(text, pf, &err)) FAIL("home.paint does not parse: " << err);
        CHECK(ps.ramps == 4);
        CHECK(ps.edge_lines >= 8);
        CHECK(ps.gores >= 4);
        int polys = 0;
        for (const paint::Item& it : pf.items) polys += (it.kind == paint::Kind::kFill || it.kind == paint::Kind::kHatch) ? 1 : 0;
        CHECK(polys == 2 * ps.gores);          // (a gore: two mirrored hatched halves - chevrons)
        CHECK(ps.tapers >= 5);                 // (the slip lanes' ends: their outer line runs out from the road's - engine/ramp_taper.h)
        for (const paint::Item& it : pf.items) if (it.kind == paint::Kind::kHatch) CHECK(it.has_anchor);
        CHECK(polys <= 64);
        // (every slip lane the junction check finds has its taper in the paint)
        { int slips = 0; for (const highway::junction_check::Arm& a : highway::junction_check::measure(kWl)) slips += a.slip ? 1 : 0; CHECK(slips == ps.tapers); }
        std::vector<paint::Decal> boxes; std::vector<paint::Tile> tiles;
        paint::bake(pf, boxes, tiles);
        CHECK(!boxes.empty());
        const res::Blob shipped_paint = res::read(highway::roadnet::kPaintFile);
        if (shipped_paint.ok) { INFO("assets/world/home.paint is not today's: run vibe_roadbake from the project root"); CHECK(shipped_paint.text() == text); }
    }

    // a bake for another water level, or a damaged one, is refused and changes nothing
    highway::roadnet::reset();
    CHECK_FALSE(highway::roadnet::load(file, kWl + 1.0f, &why));
    std::vector<uint8_t> bad = file;
    bad[bad.size() / 2] ^= 0x10;
    CHECK_FALSE(highway::roadnet::load(bad, kWl, &why));
    CHECK_FALSE(highway::ready());

    // THE SHIPPED FILE: when it claims today's inputs it must be today's search (else the game would draw a road the
    // builder no longer makes). When its inputs are not today's the game searches (a slower start, the right roads):
    // a warning here, not a failure - `vibe_roadbake` writes it again.
    const std::vector<uint8_t> shipped = read_file(res::where(highway::roadnet::kFile));
    if (highway::roadnet::load(shipped, kWl, &why)) {
        INFO("assets/world/home.roadnet claims today's inputs but is not today's search: the builder changed without "
             "kBuilderVersion being bumped. Run vibe_roadbake from the project root (build_<name>/vibe_roadbake.exe).");
        { const std::string sh = highway::roadnet::state(); size_t i = 0; while (i < sh.size() && i < searched.size() && sh[i] == searched[i]) ++i; INFO("first difference at byte " << i << " of " << sh.size() << " / " << searched.size()); CHECK(sh == searched); }
    } else {
        WARN("assets/world/home.roadnet is not used by the game now (" << why << "): run vibe_roadbake from the project root");
    }
    highway::roadnet::reset();
}

TEST_CASE("roadbake: the signature moves with the water level and the hooks, and every hook of the builder is in it", "[roadbake]") {
    const uint64_t a = highway::roadnet::inputs(kWl);
    CHECK(highway::roadnet::inputs(kWl) == a);
    CHECK(highway::roadnet::inputs(kWl + 0.1f) != a);
    const char* hook = highway::roadnet::hooks().front();
    REQUIRE(std::getenv(hook) == nullptr);
    _putenv_s(hook, "1");
    CHECK(highway::roadnet::inputs(kWl) != a);
    _putenv_s(hook, "");
    CHECK(highway::roadnet::inputs(kWl) == a);

    // every getenv of the builder's file is a hook of the signature (or one of the few named here that build does not read)
    std::ifstream f(VIBE_SOURCE_DIR "/src/engine/highway.cpp", std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    const std::string src = ss.str();
    const std::set<std::string> not_build = { "VIBE_OLD_BRIDGE_ENDS", "VIBE_ROAD_BAKE", "VIBE_ROAD_BAKE_VERIFY" };
    std::set<std::string> listed;
    for (const char* h : highway::roadnet::hooks()) listed.insert(h);
    const std::regex re("getenv\\(\"(VIBE_[A-Z0-9_]+)\"\\)");
    int n = 0;
    for (auto it = std::sregex_iterator(src.begin(), src.end(), re); it != std::sregex_iterator(); ++it) {
        const std::string name = (*it)[1].str();
        ++n;
        if (not_build.count(name)) continue;
        INFO("highway.cpp reads " << name << ": add it to kBakeHooks (highway.cpp) - it changes what build() makes");
        CHECK(listed.count(name) == 1);
    }
    CHECK(n > 20);
}
