// A place package in several streamed levels (engine/place_package.h format 2, engine/package_levels.h,
// engine/place_roads.h): the manifest's statements and what is refused, the level by distance without flicker, which
// bays have a car - and the first such package, the shopping centre (assets/places/mall): its manifest, its place,
// its road and its sidecar agree with each other (they were constants in code, held together by a header).
#include "engine/package_levels.h"
#include "engine/place_package.h"
#include "engine/place_plots.h"
#include "engine/place_roads.h"
#include "engine/world_places.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

namespace {
std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
const char* kHead = "vibe-place 2\nid demo\nversion 1\n";
bool parses(const std::string& body, std::string* err = nullptr) {
    place_package::Package p;
    return place_package::parse(std::string(kHead) + body, p, err);
}
}  // namespace

TEST_CASE("package levels: the level goes by distance and does not flicker at a boundary", "[package][pkglevels]") {
    const float in[] = { 170.0f, 650.0f, 0.0f }, out[] = { 195.0f, 720.0f, 0.0f };
    auto pick = [&](int now, float d) { return pkg_levels::pick_level(now, d, in, out, 3); };
    REQUIRE(pick(-1, 10.0f) == 0);
    REQUIRE(pick(-1, 400.0f) == 1);
    REQUIRE(pick(-1, 2000.0f) == 2);
    // between an `in` and its `out` the level stays what it was
    REQUIRE(pick(0, 180.0f) == 0);
    REQUIRE(pick(1, 180.0f) == 1);
    REQUIRE(pick(1, 700.0f) == 1);
    REQUIRE(pick(2, 700.0f) == 2);
    // a jump (the travel menu) lands on the right one at once
    REQUIRE(pick(2, 5.0f) == 0);
    REQUIRE(pick(0, 5000.0f) == 2);
    REQUIRE(pick(0, 300.0f) == 1);
    REQUIRE(pick(2, 180.0f) == 1);
    REQUIRE(pick(0, 700.0f) == 1);
    // walked through every metre both ways: never more than one step at a time, never a change back within the slack
    int now = -1, changes = 0;
    for (float d = 0.0f; d < 1000.0f; d += 1.0f) { const int l = pick(now, d); if (now >= 0) { REQUIRE(l >= now); REQUIRE(l - now <= 1); changes += l != now; } now = l; }
    REQUIRE(changes == 2);
    for (float d = 1000.0f; d > 0.0f; d -= 1.0f) { const int l = pick(now, d); REQUIRE(l <= now); REQUIRE(now - l <= 1); now = l; }
    REQUIRE(now == 0);
    // one level: always it
    REQUIRE(pkg_levels::pick_level(-1, 123.0f, in, out, 1) == 0);

    REQUIRE(pkg_levels::shown(false, 74.0f, 75.0f, 90.0f));
    REQUIRE_FALSE(pkg_levels::shown(true, 91.0f, 75.0f, 90.0f));
    REQUIRE(pkg_levels::shown(true, 76.0f, 75.0f, 90.0f));
    REQUIRE_FALSE(pkg_levels::shown(false, 76.0f, 75.0f, 90.0f));

    REQUIRE(pkg_levels::rect_distance(5.0f, 5.0f, 0.0f, 0.0f, 10.0f, 10.0f) == 0.0f);
    REQUIRE(std::abs(pkg_levels::rect_distance(40.0f, 5.0f, 0.0f, 0.0f, 10.0f, 10.0f) - 30.0f) < 1e-4f);
    REQUIRE(std::abs(pkg_levels::rect_distance(-3.0f, -4.0f, 0.0f, 0.0f, 10.0f, 10.0f) - 5.0f) < 1e-4f);
}

TEST_CASE("package levels: the share of bays with a car, the same every run", "[package][pkglevels]") {
    int far_n = 0, near_n = 0;
    for (int i = 0; i < 4000; ++i) { far_n += pkg_levels::bay_taken(i, 0.0f, 0.18f, 0.60f) ? 1 : 0; near_n += pkg_levels::bay_taken(i, 1.0f, 0.18f, 0.60f) ? 1 : 0; }
    REQUIRE(far_n > 4000 * 0.14); REQUIRE(far_n < 4000 * 0.22);
    REQUIRE(near_n > 4000 * 0.55); REQUIRE(near_n < 4000 * 0.65);
    int none = 0, all = 0;
    for (int i = 0; i < 500; ++i) { none += pkg_levels::bay_taken(i, 0.5f, 0.0f, 0.0f); all += pkg_levels::bay_taken(i, 0.5f, 1.0f, 1.0f); }
    REQUIRE(none == 0); REQUIRE(all == 500);
    int kinds[6] = {}, backed = 0;
    for (int i = 0; i < 4000; ++i) {
        const pkg_levels::BayCar a = pkg_levels::bay_car(i, 6, 8), b = pkg_levels::bay_car(i, 6, 8);
        REQUIRE(a.kind == b.kind); REQUIRE(a.paint == b.paint);
        REQUIRE(a.kind >= 0); REQUIRE(a.kind < 6); REQUIRE(a.paint >= 0); REQUIRE(a.paint < 8);
        ++kinds[a.kind]; backed += a.backed;
        REQUIRE(pkg_levels::bay_car(i, 3, 8).kind < 3);      // (fewer car models than the rule knows: the last)
    }
    for (int k : kinds) REQUIRE(k > 200);
    REQUIRE(backed > 300); REQUIRE(backed < 700);
}

TEST_CASE("package levels: the manifest's streamed statements, and what is refused", "[package][pkglevels]") {
    const std::string ok =
        "places p.places\ncol c.col\nroads r.roads\n"
        "box building -60 8 60 72 top 14\n"
        "stream far f.mesh read 7000 free 8000\n"
        "stream main m.mesh read 900 free 1150\n"
        "stream inside i.mesh read 180 free 260 from building after main\n"
        "level near in 170 out 195 draw main:s,p cars\n"
        "level mid in 650 out 720 draw main:l1 carboxes\n"
        "level far draw far:*\n"
        "detail shops in 75 out 90 from building with near draw inside:*\n"
        "parked take 0.18 0.60 with main\n"
        "roomlights 60 90 from building\n"
        "material wall 48 0.8 0.8 0.8 tile 2 own 0.1 0.1 0.1\n"
        "material s.wall 48 0.8 0.8 0.8 tile 2 own 0.1 0.1 0.1 night room 0.7 0.6 0.5\n"
        "material lamp -1 1 1 1 glow 3 3 3 night lamp 0.5 4\n"
        "material sign -1 1 1 1 glow 2 2 2 day\n"
        "material line -1 1 1 1 nolod\n"
        "material win -1 0 0 0 night window 2 2 1\n"
        "material fence -2 0.5 0.5 0.5 near 320\n"
        "material shell 40 0.5 0.5 0.5 tile 2 blast\n"
        "material beacon -1 1 0.1 0.1 glow 3 0.3 0.2 day point 0.6\n";
    place_package::Package p;
    std::string err;
    REQUIRE(place_package::parse(std::string(kHead) + ok, p, &err));
    // (fine detail by material, a shell that stops a bomb, an obstruction light)
    REQUIRE(p.material("fence")->near_m == 320.0f); REQUIRE(p.material("shell")->blast); REQUIRE(p.material("beacon")->point == 0.6f);
    REQUIRE_FALSE(p.material("wall")->blast); REQUIRE(p.material("wall")->near_m == 0.0f);
    { place_package::Package q; REQUIRE_FALSE(place_package::parse(std::string(kHead) + "material x -1 1 1 1 near 0\n", q, &err)); }
    REQUIRE(p.streamed());
    REQUIRE(p.streams.size() == 3); REQUIRE(p.levels.size() == 3); REQUIRE(p.details.size() == 1);
    REQUIRE(p.boxes.size() == 2); REQUIRE(p.boxes[0].name == "plot"); REQUIRE(p.boxes[1].has_top); REQUIRE(p.boxes[1].top == 14.0f);
    REQUIRE(p.streams[2].box == 1); REQUIRE(p.streams[2].after == 1); REQUIRE(p.streams[0].after == -1);
    REQUIRE(p.levels[0].draw.size() == 2); REQUIRE(p.levels[0].draw[1].set == "p"); REQUIRE(p.levels[0].cars); REQUIRE(p.levels[1].carboxes);
    REQUIRE(p.levels[2].draw[0].set == "*"); REQUIRE(p.levels[2].draw[0].stream == 0);
    REQUIRE(p.details[0].with == 0); REQUIRE(p.details[0].box == 1);
    REQUIRE(p.parked.on); REQUIRE(p.parked.stream == 1); REQUIRE(p.parked.take_near == 0.60f);
    REQUIRE(p.roomlights); REQUIRE(p.room_box == 1); REQUIRE(p.room_fade1 == 90.0f);
    REQUIRE(p.file_of("roads") == "r.roads"); REQUIRE(p.file_of("nav").empty());
    // a group's material: its set's own first
    REQUIRE(p.material("s", "wall")->night == place_package::Material::kRoom);
    REQUIRE(p.material("i", "wall")->night == place_package::Material::kNone);
    REQUIRE_FALSE(p.material("i", "wall")->full);            // (`own`: a little light, not a lamp)
    REQUIRE(p.material("", "lamp")->full); REQUIRE(p.material("", "lamp")->night == place_package::Material::kLamp);
    REQUIRE(p.material("", "sign")->by_day); REQUIRE(p.material("", "line")->nolod);
    REQUIRE(p.material("", "nothing") == nullptr);
    // every file it names is a file of the package (the seal covers the streams)
    const auto files = p.named_files();
    REQUIRE(std::count(files.begin(), files.end(), std::string("i.mesh")) == 1);
    REQUIRE(std::count(files.begin(), files.end(), std::string("r.roads")) == 1);

    // refused, each with its reason
    REQUIRE_FALSE(place_package::parse("vibe-place 1\nid demo\nstream a a.mesh read 10 free 20\n", p, &err));      // (format 1 has no streams)
    REQUIRE(err.find("vibe-place 2") != std::string::npos);
    REQUIRE_FALSE(place_package::parse("vibe-place 3\nid demo\n", p, &err));                                         // (a newer format: an old build does not guess)
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 90\nlevel l draw a:*\n"));                                   // free within read
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\n"));                                                    // nothing draws it
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel l draw b:*\n"));                                  // no such stream
    REQUIRE_FALSE(parses("stream a ../a.mesh read 100 free 200\nlevel l draw a:*\n"));                               // a file outside the package
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel n in 50 out 40 draw a:x\nlevel f draw a:y\n"));  // out within in
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel n draw a:x\nlevel f draw a:y\n"));               // only the last level may be without distances
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel n in 50 out 60 draw a:x\nlevel m in 55 out 70 draw a:y\nlevel f draw a:z\n"));      // not nearest first
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel n in 150 out 160 draw a:x\nlevel f draw a:y\n", &err));                              // drawn before it can be read
    REQUIRE(err.find("must be read from beyond") != std::string::npos);
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel l draw a:*\ndetail d in 150 out 160 with l draw a:*\n"));                            // the same for a detail
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel l draw a:*\nmodel m.mesh\n"));                    // streamed OR in the level's meshes
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200 from yard\nlevel l draw a:*\n"));                        // no such box
    REQUIRE_FALSE(parses("box plot 0 0 1 1\nbox plot 0 0 2 2\n"));                                                   // `plot` once: the manifest's own (a place whose outline is a rule in code)
    { place_package::Package q; REQUIRE(place_package::parse("vibe-place 2\nid demo\nbox plot -180 -40 90 90\n", q)); REQUIRE(q.plot_given); REQUIRE(q.boxes.size() == 1); REQUIRE(q.boxes[0].x0 == -180.0f); REQUIRE(q.boxes[0].z1 == 90.0f); }
    REQUIRE_FALSE(parses("stream a a.mesh read 100 free 200\nlevel l draw a:*\nparked take 0.2 0.5 with b\n"));
    REQUIRE_FALSE(parses("material lamp -1 1 1 1 night disco 1 2 3\n"));
    REQUIRE(parses("stream a a.mesh read 100 free 200\nlevel l draw a:*\n"));                                        // the least: one file, one level
}

// NOT READ FROM THE AIR (2026-12-11, agent "mall5": `stream .. below <m>` - the shopping centre's inside was read by an
// aircraft passing over its roof, a 20 - 25 ms frame when it landed).
TEST_CASE("package levels: a stream with `below` is not read from the air", "[package][pkglevels]") {
    const std::string head = "vibe-place 2\nid t\nversion 1\nplaces p.places\nbox building -60 -72 60 -8 top 14\nbox yard 0 0 10 10\nstream main m.mesh read 900 free 1150\n";
    const std::string tail = "level near draw main:*\n";
    place_package::Package p; std::string err;
    REQUIRE(place_package::parse(head + "stream inside i.mesh read 180 free 260 below 90 from building after main\n" + tail, p, &err));
    REQUIRE(p.streams.size() == 2); REQUIRE(p.streams[1].below == 90.0f); REQUIRE(p.streams[0].below == 0.0f);
    REQUIRE_FALSE(place_package::parse(head + "stream inside i.mesh read 180 free 260 below 0 from building\n" + tail, p, &err));
    REQUIRE_FALSE(place_package::parse(head + "stream inside i.mesh read 180 free 260 below 90 from yard\n" + tail, p, &err));      // (a box without a top)
    REQUIRE(err.find("top") != std::string::npos);
    // the rule: on the ground and up to the limit the box's distance as it is ..
    REQUIRE(pkg_levels::read_distance(50.0f, -12.0f, 90.0f, 180.0f) == 50.0f);
    REQUIRE(pkg_levels::read_distance(120.0f, 90.0f, 90.0f, 180.0f) == 120.0f);
    REQUIRE(pkg_levels::read_distance(120.0f, 100.0f, 0.0f, 180.0f) == 120.0f);     // (no `below`: from any height)
    // .. over it never within `read` (an aircraft 120 m over the roof was 120 m from the box: read), ..
    REQUIRE(pkg_levels::read_distance(120.0f, 120.0f, 90.0f, 180.0f) >= 180.0f);
    REQUIRE(pkg_levels::read_distance(90.5f, 90.5f, 90.0f, 180.0f) >= 180.0f);
    // .. and a stream that is in is given back once the eye is (free - read) over the limit, not at the limit itself
    REQUIRE(pkg_levels::read_distance(100.0f, 100.0f, 90.0f, 180.0f) <= 260.0f);
    REQUIRE(pkg_levels::read_distance(171.0f, 171.0f, 90.0f, 180.0f) > 260.0f);
    REQUIRE(pkg_levels::read_distance(400.0f, 100.0f, 90.0f, 180.0f) == 400.0f);    // (far away it is the distance)
    // the shopping centre uses it, with room for what its `shops` detail shows through the roof's glass
    place_package::Package m;
    REQUIRE(place_package::parse(slurp(std::string(VIBE_SOURCE_DIR) + "/assets/places/mall/place.pkg"), m, &err));
    const int in = m.stream_at("inside");
    REQUIRE(in >= 0); REQUIRE(m.streams[size_t(in)].below > 0.0f);
    for (const place_package::Detail& d : m.details) for (const place_package::DrawRef& r : d.draw) if (r.stream == in) REQUIRE(m.streams[size_t(in)].below >= d.out);
}

TEST_CASE("package levels: a hook's list of package ids", "[package][pkglevels]") {
    REQUIRE_FALSE(place_package::hook_names(nullptr, "mall"));
    REQUIRE_FALSE(place_package::hook_names("", "mall"));
    REQUIRE(place_package::hook_names("mall", "mall"));
    REQUIRE(place_package::hook_names("spotting,mall", "mall"));
    REQUIRE_FALSE(place_package::hook_names("mall2,spotting", "mall"));
    REQUIRE(place_package::hook_names("all", "anything")); REQUIRE(place_package::hook_names("1", "anything"));
    REQUIRE(place_package::hook_names("mall:1", "mall"));
    REQUIRE(place_package::hook_value("mall:1,spotting:0", "mall", -1) == 1);
    REQUIRE(place_package::hook_value("mall:1,spotting:0", "spotting", -1) == 0);
    REQUIRE(place_package::hook_value("mall:1", "quarry", -1) == -1);
    REQUIRE(place_package::hook_value(nullptr, "mall", -1) == -1);
}

TEST_CASE("package levels: a roads file", "[package][pkglevels]") {
    std::vector<place_roads::AccessRoad> v;
    std::string err;
    REQUIRE(place_roads::parse("# a road\nroad access\n  width 6\n  leave 10 20\n  via 30 40\n  via 50 60\n  arrive 70 5.5 80\n  end 160\n", v, &err));
    REQUIRE(v.size() == 1);
    REQUIRE(v[0].name == "access"); REQUIRE(v[0].width == 6.0f); REQUIRE(v[0].via.size() == 2);
    REQUIRE(v[0].leave == glm::vec2(10.0f, 20.0f)); REQUIRE(v[0].arrive == glm::vec3(70.0f, 5.5f, 80.0f)); REQUIRE(v[0].end_width == 160.0f);
    REQUIRE_FALSE(place_roads::parse("width 6\n", v, &err));                              // before any road
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n", v, &err));                  // no arrive
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  width 99\n", v, &err));
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  bridge 4\n", v, &err));
    REQUIRE(v.size() == 1);                                                               // (a refused file changes nothing)
    // STEP E: the road it leaves, its chainage, a dirt surface, a searched plan - and the defaults of a plain access road
    REQUIRE(v[0].from == "course"); REQUIRE(v[0].chainage < 0.0f); REQUIRE_FALSE(v[0].dirt); REQUIRE_FALSE(v[0].search); REQUIRE(v[0].square.empty());
    REQUIRE(v[0].ease0 == 3.0f); REQUIRE(v[0].ease1 == 12.0f); REQUIRE(v[0].reach == 120.0f);
    REQUIRE(place_roads::parse("road haul\n  from course\n  reach 5000\n  surface dirt\n  chainage 90000\n  leave -300 1900\n  search grade 0.06\n  water 1.0 4000\n"
                               "  avoid rect -1000 280 -320 580\n  avoid disc 0 0 140\n  via -290 390\n  arrive -340 92 390\n  bends 6 4 straight 30 60\n"
                               "  profile clear 3.5 smooth 4 3 grade 0.10 pin 26 level\n"
                               "road access\n  from south\n  square 7 20 30\n  ease 3 9\n  chainage 75000\n  leave 1 2\n  arrive 3 4 5\n", v, &err));
    REQUIRE(v.size() == 2);
    REQUIRE(v[0].dirt); REQUIRE(v[0].search); REQUIRE(v[0].chainage == 90000.0f); REQUIRE(v[0].grade_ref == 0.06f); REQUIRE(v[0].reach == 5000.0f);
    REQUIRE(v[0].water.size() == 1); REQUIRE(v[0].water[0].cost == 4000.0f); REQUIRE(v[0].avoid.size() == 2); REQUIRE(v[0].avoid[1].disc); REQUIRE(v[0].avoid[1].a.z == 140.0f);
    REQUIRE(v[0].bend_r == 6); REQUIRE(v[0].straight1 == 60.0f); REQUIRE(v[0].max_grade == 0.10f); REQUIRE(v[0].pin == 26.0f); REQUIRE(v[0].level_water); REQUIRE_FALSE(v[0].pin_again);
    REQUIRE(v[1].from == "south"); REQUIRE(v[1].square.size() == 3); REQUIRE(v[1].square[2] == 30.0f); REQUIRE(v[1].ease1 == 9.0f);
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  search grade 0.06\n", v, &err));           // a searched road needs a via
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  water 1 4000\n", v, &err));              // water without search
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  surface gravel\n", v, &err));
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  square 22 7\n", v, &err));              // each farther out
    REQUIRE(v.size() == 2);
    // 2026-12-10 (agent "mallroad"): a wider mouth on the road it leaves
    REQUIRE(v[0].mouth == 0.0f);
    REQUIRE(place_roads::parse("road main\n  width 11\n  leave 1 2\n  arrive 3 4 5\n  end 40\n  mouth 8\n", v, &err));
    REQUIRE(v.size() == 1); REQUIRE(v[0].mouth == 8.0f); REQUIRE(v[0].width == 11.0f);
    REQUIRE_FALSE(place_roads::parse("road a\n  leave 1 2\n  arrive 1 2 3\n  mouth 40\n", v, &err));
    REQUIRE(v.size() == 1);
    // ... and a bus stop on a road of the level: its own block, after or between the roads
    std::vector<place_roads::BusStop> stops;
    REQUIRE(place_roads::parse("busstop coast\n  on course\n  at 10 20\n  bay\n  dest 1 2 3\nroad a\n  leave 1 2\n  arrive 1 2 3\nbusstop plain\n  at 5 6\n", v, &err, &stops));
    REQUIRE(v.size() == 1); REQUIRE(v[0].name == "a"); REQUIRE(stops.size() == 2);
    REQUIRE(stops[0].name == "coast"); REQUIRE(stops[0].on == "course"); REQUIRE(stops[0].at == glm::vec2(10.0f, 20.0f)); REQUIRE(stops[0].bay); REQUIRE(stops[0].dest == glm::vec3(1.0f, 2.0f, 3.0f));
    REQUIRE_FALSE(stops[1].bay); REQUIRE_FALSE(stops[1].has_dest); REQUIRE(stops[1].on == "course");
    REQUIRE_FALSE(place_roads::parse("busstop x\n  on course\n", v, &err, &stops));                                  // needs `at`
    REQUIRE_FALSE(place_roads::parse("busstop x\n  at 1 2\n  width 6\n", v, &err, &stops));                         // a road's statement in a stop
    REQUIRE(stops.size() == 2);
}

// THE SHOPPING CENTRE AS A PACKAGE: its files agree with each other.
TEST_CASE("package levels: the shopping centre's package - manifest, place, road and sidecar agree", "[package][pkglevels]") {
    const std::string dir = VIBE_SOURCE_DIR "/assets/places/mall/";
    place_package::Package p;
    std::string err;
    REQUIRE(place_package::parse(slurp(dir + "place.pkg"), p, &err));
    REQUIRE(p.id == "mall"); REQUIRE(p.streamed());
    REQUIRE(p.levels.size() == 3); REQUIRE(p.parked.on); REQUIRE(p.roomlights);
    for (const std::string& f : p.named_files()) { INFO(f); REQUIRE(std::ifstream(dir + f).good()); }

    places::Registry R;
    REQUIRE(R.parse(slurp(dir + p.places), &err));
    const places::Place* pl = R.find("mall");
    REQUIRE(pl != nullptr); REQUIRE(pl->has_at); REQUIRE(pl->shape == places::Shape::Rect);
    REQUIRE(R.find("mall_paving") != nullptr);
    const glm::vec3 at = pl->at;
    const float x0 = pl->a.x, z0 = pl->a.y, x1 = pl->a.z, z1 = pl->a.w;
    REQUIRE(at.x == 0.5f * (x0 + x1)); REQUIRE(at.z == 0.5f * (z0 + z1));      // (the model's origin is the plot's middle)
    const float hx = 0.5f * (x1 - x0), hz = 0.5f * (z1 - z0);

    // the roads arrive on the plot's edge at the car park's level; their last `via` lies outside the plot
    std::vector<place_roads::AccessRoad> roads;
    REQUIRE(place_roads::parse(slurp(dir + p.file_of("roads")), roads, &err));
    // (2026-12-10, agent "mallroad": TWO entrances, each with its own chainage, so that what stands along them keeps its
    //  place. 2026-12-11, agent "mall4": the centre moved south and turned to face south - `main` off the south highway at
    //  the road works depot's crossroads to the SOUTH edge, `west` off the coast road to the WEST edge)
    REQUIRE(roads.size() == 2);
    const place_roads::AccessRoad& road = roads[0];
    const place_roads::AccessRoad& east = roads[1];      // (the second entrance: `west`)
    REQUIRE(road.name == "main"); REQUIRE(road.from == "south"); REQUIRE(road.mouth > 4.0f);
    REQUIRE(road.arrive.z == z1); REQUIRE(road.arrive.x > x0); REQUIRE(road.arrive.x < x1);
    REQUIRE(road.arrive.y > at.y); REQUIRE(road.arrive.y < at.y + 0.2f);
    REQUIRE_FALSE(road.via.empty()); REQUIRE(road.via.back().y > z1); REQUIRE(road.via.back().x == road.arrive.x);      // (it arrives square)
    REQUIRE(east.name == "west"); REQUIRE(east.from == "course");
    REQUIRE(east.arrive.x == x0); REQUIRE(east.arrive.z > z0); REQUIRE(east.arrive.z < z1); REQUIRE(east.arrive.y == road.arrive.y);
    REQUIRE_FALSE(east.via.empty()); REQUIRE(east.via.back().x < x0); REQUIRE(east.via.back().y == east.arrive.z);
    REQUIRE(road.chainage >= 0.0f); REQUIRE(east.chainage > road.chainage);

    // the sidecar: the building where the manifest's box has it, the gate where the road arrives, every collider
    // on the plot, the bays on the asphalt south of the building and apart
    const int bi = p.box_at("building");
    REQUIRE(bi > 0);
    const place_package::Box& B = p.boxes[size_t(bi)];
    std::istringstream in(slurp(dir + p.cols.at(0)));
    struct Bay { float x, z, yaw, toward; };
    std::vector<Bay> bays;
    float b[4] = {}, gate[2][3] = {};
    bool has_building = false;
    int gates = 0, marks = 0;
    int boxes = 0, lamps = 0, cuts = 0;
    std::string line;
    while (std::getline(in, line)) {
        Bay v{}; float y = 0.0f, f[6];
        if (std::sscanf(line.c_str(), "building %f %f %f %f", &b[0], &b[1], &b[2], &b[3]) == 4) has_building = true;
        else if (gates < 2 && std::sscanf(line.c_str(), "gate %f %f %f", &gate[gates][0], &gate[gates][1], &gate[gates][2]) == 3) ++gates;
        else if (line.rfind("mark ", 0) == 0) ++marks;
        else if (std::sscanf(line.c_str(), "bay %f %f %f %f %f", &v.x, &y, &v.z, &v.yaw, &v.toward) == 5) { bays.push_back(v); REQUIRE(std::abs(at.y + y - road.arrive.y) < 1e-3f); }
        else if (std::sscanf(line.c_str(), "box %f %f %f %f %f %f", &f[0], &f[1], &f[2], &f[3], &f[4], &f[5]) == 6) {
            ++boxes;
            REQUIRE(f[0] <= f[3]); REQUIRE(f[1] <= f[4]); REQUIRE(f[2] <= f[5]);
            REQUIRE(f[0] >= -hx - 340.0f); REQUIRE(f[3] <= hx + 140.0f);                  // (on the plot, or along its roads: pavements, lamps, signs - and the pavement to the bus stop, 320 m west)
            REQUIRE(f[2] >= -hz - 140.0f); REQUIRE(f[5] <= hz + 300.0f);                  // (... and down the main road to the crossroads on the south highway, 210 m south, and the board 70 m beyond it)
        }
        else if (std::sscanf(line.c_str(), "light %f %f %f", &f[0], &f[1], &f[2]) == 3) ++lamps;
        else if (std::sscanf(line.c_str(), "nograss %f %f %f %f", &f[0], &f[1], &f[2], &f[3]) == 4) { if (f[0] <= -hx && f[2] >= hx && f[1] <= -hz && f[3] >= hz) ++cuts; }      // (one covers the plot; small ones lie under the pavement to the bus stop)
    }
    REQUIRE(has_building); REQUIRE(gates == 2); REQUIRE(cuts == 1);
    REQUIRE(marks >= 12);                                             // (the places for signal heads, the stop lines, the crossings)
    REQUIRE(std::abs(b[0] - B.x0) < 1e-3f); REQUIRE(std::abs(b[1] - B.z0) < 1e-3f); REQUIRE(std::abs(b[2] - B.x1) < 1e-3f); REQUIRE(std::abs(b[3] - B.z1) < 1e-3f);
    REQUIRE(std::abs(at.x + gate[0][0] - road.arrive.x) < 1e-3f); REQUIRE(std::abs(at.z + gate[0][2] - road.arrive.z) < 1e-3f);
    REQUIRE(std::abs(at.x + gate[1][0] - east.arrive.x) < 1e-3f); REQUIRE(std::abs(at.z + gate[1][2] - east.arrive.z) < 1e-3f);
    REQUIRE(boxes > 100); REQUIRE(lamps >= 20);
    REQUIRE(bays.size() >= 250);
    for (size_t i = 0; i < bays.size(); ++i) {
        const Bay& v = bays[i];
        REQUIRE(std::abs(v.x) < hx - 6.0f);                            // (clear of the ring road)
        REQUIRE(v.z < hz - 7.0f); REQUIRE(v.z > B.z1 + 20.0f);         // (south of the plaza)
        REQUIRE(v.toward >= 0.0f); REQUIRE(v.toward <= 1.0f);
        REQUIRE(std::abs(std::sin(v.yaw)) < 1e-3f);                    // (a bay lies along z)
        for (size_t j = i + 1; j < bays.size(); ++j)
            REQUIRE((std::abs(bays[j].x - v.x) > 2.5f || std::abs(bays[j].z - v.z) > 4.9f));
    }
    // every group of the three models has a material in the manifest, and every level draws something that exists
    std::vector<std::string> sets_seen;
    for (const place_package::Stream& s : p.streams) {
        std::ifstream m(dir + s.file);
        REQUIRE(m.good());
        std::string l;
        while (std::getline(m, l)) {
            if (l.rfind("mesh ", 0) != 0) continue;
            std::string name = l.substr(5, l.find(' ', 5) - 5);
            const size_t dot = name.find('.');
            REQUIRE(dot != std::string::npos);
            std::string mat = name.substr(dot + 1);
            if (const size_t a = mat.find('@'); a != std::string::npos) mat.resize(a);
            INFO(name);
            REQUIRE(p.material(name.substr(0, dot), mat) != nullptr);
            sets_seen.push_back(s.name + ":" + name.substr(0, dot));
        }
    }
    for (const place_package::Level& L : p.levels)
        for (const place_package::DrawRef& d : L.draw) {
            if (d.set == "*") continue;
            INFO(L.name << " draws " << d.set);
            REQUIRE(std::count(sets_seen.begin(), sets_seen.end(), p.streams[size_t(d.stream)].name + ":" + d.set) > 0);
        }
}

// EVERY SHIPPED PACKAGE (assets/places/*): its manifest parses, every file it names is there, and every group of
// every model it streams has a material in the manifest (`sway_<material>`: the cloth's material).
TEST_CASE("package levels: every shipped package is whole - files there, a material for every group", "[package][pkglevels]") {
    const std::vector<std::string> dirs = place_package::folders(VIBE_SOURCE_DIR "/assets/places");
    REQUIRE(dirs.size() >= 3);
    for (const std::string& dir : dirs) {
        INFO(dir);
        place_package::Package p;
        std::string err;
        REQUIRE(place_package::parse(slurp(dir + "/place.pkg"), p, &err));
        REQUIRE(p.streamed());
        for (const std::string& f : p.named_files()) { INFO(f); REQUIRE(std::ifstream(dir + "/" + f).good()); }
        std::vector<std::string> models;      // (the streams' files and, of designs on plots, every design's model and rooms)
        for (const place_package::Stream& s : p.streams) if (!s.file.empty()) models.push_back(s.file);
        for (const place_package::Design& d : p.designs) { models.push_back(d.model); if (!d.rooms.empty()) models.push_back(d.rooms); }
        for (const std::string& file : models) {
            // (a model in parts, "x.mesh" + "x.2.mesh" ..: all of them - the beach's second part was deleted as
            //  "unused" on 2026-12-09 and nothing said so. tests/test_asset_pack.cpp checks that no part is missing.)
            int stream = -1;
            for (size_t si = 0; si < p.streams.size(); ++si) if (p.streams[si].kind == place_package::Stream::kFile && p.streams[si].file == file) stream = int(si);
            for (int part = 1; part < 64; ++part) {
            struct { std::string file; } s{ part == 1 ? file : file.substr(0, file.rfind('.')) + "." + std::to_string(part) + file.substr(file.rfind('.')) };
            std::ifstream m(dir + "/" + s.file);
            if (!m.good()) break;
            std::string l;
            while (std::getline(m, l)) {
                if (l.rfind("mesh ", 0) != 0) continue;
                const std::string name = l.substr(5, l.find(' ', 5) - 5);
                const size_t dot = name.find('.');
                std::string mat = dot == std::string::npos ? name : name.substr(dot + 1);
                if (const size_t a = mat.find('@'); a != std::string::npos) mat.resize(a);
                if (mat.rfind("sway_", 0) == 0) mat = mat.substr(5);
                INFO(s.file << ": " << name);
                const std::string set = dot == std::string::npos ? std::string() : name.substr(0, dot);
                REQUIRE(p.material(set, mat) != nullptr);
                // EVERY GROUP OF A STREAM IS DRAWN SOMEWHERE: some level or detail names its set (or `*`). A set no
                // line draws would be read, kept in memory and never seen.
                if (stream < 0) continue;      // (a design's model: its sets are the plot rules')
                bool drawn = false;
                for (const place_package::Level& lv : p.levels) for (const place_package::DrawRef& d : lv.draw) drawn = drawn || (d.stream == stream && (d.set == "*" || d.set == set));
                for (const place_package::Detail& dt : p.details) for (const place_package::DrawRef& d : dt.draw) drawn = drawn || (d.stream == stream && (d.set == "*" || d.set == set));
                REQUIRE(drawn);
            }
            }
        }
    }
    place_package::Package p;
    REQUIRE(place_package::parse("vibe-place 2\nid demo\nlamps code\n", p));
    REQUIRE(p.lamps_code);
    REQUIRE(place_package::parse("vibe-place 2\nid demo\nroomlights 110 150 night\n", p));
    REQUIRE(p.room_night); REQUIRE(p.room_fade1 == 150.0f);
    REQUIRE_FALSE(place_package::parse("vibe-place 2\nid demo\nlamps off\n", p));
}

// DESIGNS ON PLOTS (engine/place_plots.h, the manifest's `design` / `plot` / `plots` / `colour`).
TEST_CASE("plots: quarter turns carry a design's frame to the package's - points, boxes, the model's matrix", "[package][plots]") {
    const glm::vec3 p(2.0f, 1.0f, -5.0f);
    for (int t = 0; t < 4; ++t)
        for (int mir = 0; mir < 2; ++mir) {
            const plots::Placement L{ glm::vec3(10.0f, 0.5f, -20.0f), t, mir != 0 };
            // the matrix carries the MIRRORED model (x turned over when it is read) to where to_site carries the point
            const glm::vec3 m = glm::vec3(plots::matrix(L, glm::vec3(100.0f, 0.0f, 200.0f)) * glm::vec4(mir ? -p.x : p.x, p.y, p.z, 1.0f));
            CHECK(glm::distance(m, glm::vec3(100.0f, 0.0f, 200.0f) + plots::to_site(L, p)) < 1e-4f);
            // a box stays a box, with its corners in order
            glm::vec3 lo, hi;
            plots::box_to_site(L, glm::vec3(-1.0f, 0.0f, -3.0f), glm::vec3(4.0f, 2.0f, 0.0f), lo, hi);
            CHECK(lo.x < hi.x); CHECK(lo.z < hi.z);
            CHECK(std::abs((hi.x - lo.x) * (hi.z - lo.z) - 15.0f) < 1e-3f);
            CHECK(std::abs(glm::length(plots::front(L)) - 1.0f) < 1e-6f);
            // four quarter turns are none
            CHECK(glm::distance(plots::turned(plots::turned(p, t), 4 - t), p) < 1e-6f);
            CHECK(plots::turns_to_site(L, 0) == t);
        }
    CHECK(glm::distance(plots::turned(glm::vec3(0.0f, 0.0f, 1.0f), 1), glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-6f);      // (one turn: the front faces east)
}

TEST_CASE("plots: which windows a plot lights at night differs from plot to plot, and a plot in six is away", "[package][plots]") {
    int away = 0, lit_groups = 0;
    for (int pi = 0; pi < 600; ++pi) {
        int n = 0;
        for (int g = 0; g < plots::kWindowGroups; ++g) { n += plots::window_lit(pi, g) ? 1 : 0; const int tone = plots::window_tone(pi, g); CHECK(tone >= 0); CHECK(tone < plots::kWindowTones); }
        CHECK(n >= 1); CHECK(n <= 3);
        if (!plots::home(pi)) { ++away; CHECK(n == 1); }      // (the plot whose rooms are dim near by shows one lit group far off)
        lit_groups += n;
    }
    CHECK(away > 60); CHECK(away < 140);
    CHECK(lit_groups > 1200);
}

TEST_CASE("plots: the manifest's designs, plots, colour sets, and what is refused", "[package][plots]") {
    const std::string ok =
        "stream main street.mesh read 3200 free 3800 joins\n"
        "design a model a.mesh col a.col rooms a_in.mesh doors a.doors\n"
        "design b model b.mesh col b.col\n"
        "plots read 3200 free 3800 shell s 75 88 props p 110 128 plain l1 380 430 box l2 rooms 28 36 170 260\n"
        "level near in 470 out 520 draw main:s plots cars\n"
        "level far draw main:l2 merged\n"
        "parked take 0.4 0.7 with main within 70 82\n"
        "plot a 0 0 1 -32 0 -19 3\n"
        "plot b 1 7 6 10 0 5\n"
        "colour 0 brick 37 1 1 1\ncolour 3 brick 37 0.5 0.5 0.5\ncolour 1 roof 13 0.9 0.6 0.5\n"
        "material win_a -1 0.05 0.07 0.09 night windows 2 2.2\n";
    place_package::Package p;
    std::string err;
    INFO(err);
    REQUIRE(place_package::parse(std::string(kHead) + ok, p, &err));
    REQUIRE(p.designs.size() == 2);
    CHECK(p.designs[0].rooms == "a_in.mesh"); CHECK(p.designs[0].doors == "a.doors"); CHECK(p.designs[1].rooms.empty());
    REQUIRE(p.plots.size() == 2);
    CHECK(p.plots[0].design == 0); CHECK(p.plots[0].turns == 1); CHECK(p.plots[0].number == 3); CHECK_FALSE(p.plots[0].mirror);
    CHECK(p.plots[1].design == 1); CHECK(p.plots[1].mirror); CHECK(p.plots[1].turns == 2); CHECK(p.plots[1].number == 0);      // (6 quarter turns are 2; no number given)
    // the designs are two streams of the loader: the models, and the rooms that wait for them
    REQUIRE(p.streams.size() == 3);
    CHECK(p.streams[0].joins);
    CHECK(p.streams[1].kind == place_package::Stream::kDesigns); CHECK(p.streams[1].read == 3200.0f);
    CHECK(p.streams[2].kind == place_package::Stream::kDesignRooms); CHECK(p.streams[2].after == 1); CHECK(p.streams[2].free_m == 260.0f);
    CHECK(p.levels[0].plots); CHECK_FALSE(p.levels[0].merged); CHECK(p.levels[1].merged);
    CHECK(p.parked.in == 70.0f); CHECK(p.parked.out == 82.0f);
    CHECK(p.plot_rules.plain == "l1"); CHECK(p.plot_rules.rooms_out == 36.0f);
    // a plot's own colour of a material: its set (wrapped into the sets there are), else the material's
    CHECK(p.colour_sets == 4);
    REQUIRE(p.colour(3, "brick")); CHECK(p.colour(3, "brick")->tint.x == 0.5f);
    CHECK(p.colour(7, "brick") == p.colour(3, "brick"));
    CHECK(p.colour(1, "brick") == nullptr); CHECK(p.colour(0, "roof") == nullptr);
    REQUIRE(p.material("win_a")); CHECK(p.material("win_a")->night == place_package::Material::kPlotWindow); CHECK(p.material("win_a")->night_v.x == 2.0f); CHECK(p.material("win_a")->night_v.y == 2.2f);
    // every file a design names is a file of the package (a sealed one must list them), its models are checked by the worker
    const std::vector<std::string> files = p.named_files();
    for (const char* f : { "street.mesh", "a.mesh", "a.col", "a_in.mesh", "a.doors", "b.mesh", "b.col" }) { INFO(f); CHECK(std::find(files.begin(), files.end(), std::string(f)) != files.end()); }
    CHECK(p.is_model("a_in.mesh")); CHECK_FALSE(p.is_model("a.col"));
    // refused
    const std::string base = "stream main street.mesh read 3200 free 3800\ndesign a model a.mesh col a.col\n";
    const std::string rules = "plots read 3200 free 3800 shell s 75 88 props p 110 128 plain l1 380 430 box l2\n";
    CHECK(parses(base + rules + "level near draw main:s plots\nplot a 0 0 0 0 0 0\n"));
    CHECK_FALSE(parses(base + rules + "level near draw main:s plots\nplot z 0 0 0 0 0 0\n"));                    // a design that was not given
    CHECK_FALSE(parses(base + rules + "level near draw main:s plots\nplot a 2 0 0 0 0 0\n"));                    // mirrored is 0 or 1
    CHECK_FALSE(parses(base + "level near draw main:s plots\nplot a 0 0 0 0 0 0\n"));                            // plots without their rules
    CHECK_FALSE(parses(base + rules + "level near draw main:s\nplot a 0 0 0 0 0 0\n"));                          // no level draws them
    CHECK_FALSE(parses(base + "plots read 300 free 3800 shell s 75 88 props p 110 128 plain l1 380 430 box l2\nlevel near draw main:s plots\n"));       // the plain model reaches beyond where the designs are read
    CHECK_FALSE(parses(base + "plots read 3200 free 3800 shell s 75 88 props p 110 128 plain l1 80 430 box l2\nlevel near draw main:s plots\n"));      // the plain model begins inside the shell's slack
    CHECK_FALSE(parses(base + rules + "level near in 4000 out 4500 draw main:s plots\nlevel far draw main:l2 merged\n"));                              // the designs read from nearer than the level's `in`
    CHECK_FALSE(parses(base + "design a model a2.mesh col a.col\n" + rules + "level near draw main:s plots\n"));                                       // a design twice
    CHECK_FALSE(parses(base + rules + "level near draw main:s plots\ncolour 99 brick 37 1 1 1\n"));
    CHECK_FALSE(parses("stream main street.mesh read 900 free 1100\nlevel near draw main:s\nparked take 0.2 0.5 with main within 80 70\n"));
}

TEST_CASE("plots: Shoreside's package - five designs on seventeen plots, each design's files there, a bay on every drive", "[package][plots]") {
    const std::string dir = VIBE_SOURCE_DIR "/assets/places/shoreside";
    place_package::Package p;
    std::string err;
    INFO(err);
    REQUIRE(place_package::parse(slurp(dir + "/place.pkg"), p, &err));
    REQUIRE(p.designs.size() == 5);
    REQUIRE(p.plots.size() == 17);
    REQUIRE(p.plot_rules.on);
    REQUIRE(p.parked.on);
    bool mirrored = false;
    for (const place_package::Plot& q : p.plots) mirrored = mirrored || q.mirror;
    CHECK(mirrored);
    for (const place_package::Design& d : p.designs) {
        INFO(d.name);
        const std::string col = slurp(dir + "/" + d.col);
        CHECK(col.find("\npark ") != std::string::npos);
        CHECK(col.find("\nwalk ") != std::string::npos);
        CHECK(col.find("\nshelter ") != std::string::npos);
        CHECK(col.find("\nnumber ") == std::string::npos);       // (the numbers' figures are the street model's)
        CHECK_FALSE(slurp(dir + "/" + d.doors).empty());
        // its model has the four sets the rules name
        const std::string mesh = slurp(dir + "/" + d.model);
        for (const std::string* set : { &p.plot_rules.shell, &p.plot_rules.props, &p.plot_rules.plain, &p.plot_rules.box }) { INFO(*set); CHECK(mesh.find("mesh " + *set + ".") != std::string::npos); }
    }
    // the four window groups: a material each
    for (const char* w : { "win_a", "win_b", "win_c", "win_d" }) { REQUIRE(p.material(w)); CHECK(p.material(w)->night == place_package::Material::kPlotWindow); }
    // the street: the lamps' heads are a set of their own (drawn at every distance), the numbers are in it
    const std::string street = slurp(dir + "/street.mesh");
    CHECK(street.find("mesh lamp.lamp ") != std::string::npos);
    CHECK(street.find("mesh p.number@38 ") != std::string::npos);
    CHECK(street.find("mesh p.lamp") == std::string::npos);
}

// STEP E: the four roads that were functions in highway.cpp are their packages' roads files. Other code still reads the
// gates' places from the engine's headers (the gate's booms, the guests' ways, the repair teams' bays): the files agree.
#include "engine/power_station.h"
#include "engine/quarry.h"
#include "engine/residential.h"
#include "engine/works_depot.h"

TEST_CASE("roads: the packages' roads files are the roads the code built - ids, parents, gates, chainage", "[package][pkglevels][roads]") {
    auto road = [](const char* pkg, const char* file) {
        std::ifstream in(std::string(VIBE_SOURCE_DIR "/assets/places/") + pkg + "/" + file, std::ios::binary);
        REQUIRE(in.good());
        std::stringstream ss; ss << in.rdbuf();
        std::vector<place_roads::AccessRoad> v;
        std::string err;
        INFO(pkg << ": " << err);
        REQUIRE(place_roads::parse(ss.str(), v, &err));
        REQUIRE(v.size() == 1);
        return v[0];
    };
    const place_roads::AccessRoad sh = road("shoreside", "shoreside.roads"), dp = road("works_depot", "depot.roads"), qr = road("quarry", "quarry.roads"), pw = road("power_station", "station.roads");
    // Shoreside's and the depot's leave the south highway, drawn; the gate is the quarter's / the yard's
    REQUIRE(sh.name == "access"); REQUIRE(sh.from == "south"); REQUIRE_FALSE(sh.search); REQUIRE(sh.chainage == 70000.0f);
    REQUIRE(sh.arrive.x == resi::kGateX); REQUIRE(sh.arrive.z == resi::kGateZ); REQUIRE(std::abs(sh.arrive.y - (resi::kOriginY + resi::kStreetTop)) < 1e-3f);
    REQUIRE(sh.leave == glm::vec2(resi::kRoadFrom[0], resi::kRoadFrom[1])); REQUIRE(sh.via.size() == std::size(resi::kRoadVia));
    for (size_t i = 0; i < std::size(resi::kRoadVia); ++i) REQUIRE(sh.via[i] == glm::vec2(resi::kRoadVia[i][0], resi::kRoadVia[i][1]));
    REQUIRE(dp.name == "access"); REQUIRE(dp.from == "south"); REQUIRE(dp.chainage == 75000.0f);
    REQUIRE(dp.arrive.x == works_depot::kGateX); REQUIRE(dp.arrive.z == works_depot::kGateZ); REQUIRE(std::abs(dp.arrive.y - (works_depot::kOriginY + works_depot::kSlabTop)) < 1e-3f);
    // the quarry's is dirt and searched, to the yard's gate at the yard's level; the power station's searched, to the plot's edge
    REQUIRE(qr.name == "haul"); REQUIRE(qr.from == "course"); REQUIRE(qr.dirt); REQUIRE(qr.search); REQUIRE(qr.level_water); REQUIRE(qr.chainage == 90000.0f);
    REQUIRE(qr.arrive == glm::vec3(quarry::kGateX, quarry::kF, quarry::kGateZ)); REQUIRE(qr.via.size() == 1); REQUIRE(qr.via[0] == glm::vec2(quarry::kGateX + 50.0f, quarry::kGateZ));
    REQUIRE(pw.name == "access"); REQUIRE(pw.from == "course"); REQUIRE(pw.search); REQUIRE_FALSE(pw.dirt); REQUIRE(pw.pin_again); REQUIRE(pw.chainage == 150000.0f);
    REQUIRE(pw.arrive.x == power_station::kRoadX); REQUIRE(pw.arrive.z == power_station::kEdgeZ);
    REQUIRE(pw.via.size() == std::size(power_station::kRoadVia)); REQUIRE(pw.leave == glm::vec2(power_station::kRoadFrom[0], power_station::kRoadFrom[1]));
    // every road its own chainage: what stands along one is placed by its metres
    REQUIRE(sh.chainage != dp.chainage); REQUIRE(qr.chainage != pw.chainage);
}
