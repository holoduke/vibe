// THE BANGER (engine/banger.h; tools/banger/make_banger.py -> assets/banger; jeep.cpp "THE BANGER").
// The race number's segments, the spawn list's format, the files a livery needs and the kind's rows.
#include "engine/banger.h"
#include "engine/tyre_brush.h"
#include "npc/car_handling.h"
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

using namespace vibe;

namespace {
std::string read_file(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}
std::string digit_of(int number, int pos) {
    std::string s;
    for (char c = 'a'; c <= 'g'; ++c) if (banger::segment_on(number, pos, c)) s += c;
    return s;
}
}  // namespace

TEST_CASE("the race number: seven segments a digit, no tens digit under 10", "[banger]") {
    CHECK(digit_of(88, 0) == "abcdefg");
    CHECK(digit_of(88, 1) == "abcdefg");
    CHECK(digit_of(7, 0).empty());
    CHECK(digit_of(7, 1) == "abc");
    CHECK(digit_of(41, 0) == "bcfg");
    CHECK(digit_of(41, 1) == "bc");
    CHECK(digit_of(23, 0) == "abdeg");
    CHECK(digit_of(23, 1) == "abcdg");
    CHECK(digit_of(10, 1) == "abcdef");      // (a nought in the units)
    CHECK(digit_of(0, 1).empty());           // (the model's own car.json: no number)
    CHECK(digit_of(100, 1).empty());
    CHECK(!banger::segment_on(8, 1, 'h'));
    int pos = -1; char seg = 0;
    CHECK(banger::segment_of("s_seg1g", pos, seg));
    CHECK(pos == 1); CHECK(seg == 'g');
    CHECK(banger::segment_of("s_seg0a", pos, seg));
    CHECK(pos == 0); CHECK(seg == 'a');
    CHECK(!banger::segment_of("s_seg2a", pos, seg));
    CHECK(!banger::segment_of("s_seg0h", pos, seg));
    CHECK(!banger::segment_of("s_paint", pos, seg));
    CHECK(!banger::segment_of("s_seg0ab", pos, seg));
}

TEST_CASE("the bangers' places: one line a car, '#' comments", "[banger]") {
    const auto s = banger::parse_spawns("# a comment\n\n1795.0 4169.2 -1.5708   # nose east\n  1801.5 4169.2 -1.5708\nnot a line\n12 34\n");
    REQUIRE(s.size() == 2);
    CHECK(s[0].x == 1795.0f); CHECK(s[0].z == 4169.2f); CHECK(s[0].yaw == -1.5708f);
    CHECK(s[1].x == 1801.5f);
    CHECK(banger::parse_spawns("").empty());
    CHECK(banger::is_banger_dir("assets/banger"));
    CHECK(banger::is_banger_dir("banger"));
    CHECK(!banger::is_banger_dir("assets/muscle"));
    CHECK(!banger::is_banger_dir("assets/bangers"));
    // (the shipped list: every line a slot of the race track's starting grid - assets/world/home.places track_grid)
    const auto shipped = banger::load_spawns("assets/banger/spawns.txt");
    REQUIRE(!shipped.empty());
    for (const auto& p : shipped) { CHECK(p.x > 1320.0f); CHECK(p.x < 1370.0f); CHECK(p.z > 2280.0f); CHECK(p.z < 2340.0f); }
}

TEST_CASE("the banger's files: the model with every segment, a json a livery", "[banger]") {
    const std::string mesh = read_file("assets/banger/body.mesh");
    REQUIRE(!mesh.empty());
    std::set<std::string> segs;
    std::istringstream in(mesh);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, 5, "mesh ") != 0) continue;
        std::istringstream ls(line.substr(5));
        std::string g; ls >> g;
        int pos; char seg;
        if (banger::segment_of(g, pos, seg)) segs.insert(g);
    }
    CHECK(segs.size() == 14);
    for (const char* f : { "wheel.mesh", "steering.mesh", "car.json" }) { INFO(f); CHECK(!read_file(std::string("assets/banger/") + f).empty()); }
    for (int n : { 7, 23, 41, 88 }) {
        const std::string js = read_file("assets/banger/car_" + std::to_string(n) + ".json");
        INFO(n);
        REQUIRE(!js.empty());
        CHECK(js.find("\"race_number\": " + std::to_string(n)) != std::string::npos);
    }
    // its engine: the baked loops and the live engine's script
    CHECK(!read_file("assets/sounds/engines/banger.txt").empty());
    CHECK(!read_file("assets/engine_sim/banger.mr").empty());
    CHECK(!read_file("assets/engine_sim/engines/vibe/banger_v8.mr").empty());
}

TEST_CASE("the banger's kind: driven by its cage, soft long springs, a stiff body", "[banger]") {
    const npc::CarHandling* h = npc::car_handling("banger");
    REQUIRE(h != nullptr);
    CHECK(h->on);
    CHECK(!h->locked_diff);      // (limited-slip: welded, it stepped its tail out 31 deg lifting off at the limit - [tyre_bench])
    const npc::CarHandling* muscle = npc::car_handling("muscle");
    REQUIRE(muscle != nullptr);
    CHECK(h->spring_hz < muscle->spring_hz);          // (softer)
    CHECK(h->travel_up > muscle->travel_up);          // (longer travel)
    CHECK(h->chassis_k > muscle->chassis_k);          // (a caged, plated shell: stiffer)
    CHECK(npc::car_entry_kind("banger") != nullptr);
    CHECK(tyre::kind_stability("banger") > 0.0f);
    CHECK(tyre::kind_stability("banger") < tyre::kind_stability("saloon") + 1e-4f);
}
