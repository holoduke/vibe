#pragma once
// A PLACE PACKAGE'S ROADS, AS DATA (2026-12-09; engine/place_package.h `roads <file>`; built by engine/highway.cpp
// build_package_roads with every other road, at start-up). The first kind: an ACCESS ROAD - asphalt from the main
// road to the place's gate. The file (one statement a line, '#' a comment, home coordinates in metres as the
// places file):
//   road <name>
//     width <m>                  the asphalt's width (6: two narrow lanes, as the side roads)
//     leave <x> <z>              it leaves the main road at that road's point nearest this, square off it for its
//                                first 22 m (a T: a side-mouth junction record)
//     via <x> <z>                points it runs through, in order (a smooth curve through them)
//     arrive <x> <y> <z>         where it ends, at that height: the place's gate. It climbs evenly from the main
//                                road's edge to there. The curve arrives along the line from the last `via`.
//     end <m>                    the road's ground rule stops there square across, that many metres wide - what
//                                lies beyond is the place's own paving (a mesh). Without it the road just ends.
// SINCE 2026-12-09 (step E) every road that is not one of the level's highways is such a file's - also the ones other
// systems drive (the repair teams, the beach's guests, the quarry's lorries): they ask for it BY ITS ID,
// `<package id>/<road name>` (highway::road_line), not by a line number. Further statements:
//     from <road id>             the road it leaves: `course` (the default) or `south` (the south highway)
//     reach <m>                  how far that road may pass from `leave` (120)
//     square <m> <m> [<m>]       its first points, that far out square off the parent's centre line (7 22; a searched road 7 45)
//                                (since 2026-12-11 the stretch is STRAIGHT: with two points between them, with three to the
//                                second - highway.cpp curve_through; without the statement a drawn road is the old curve)
//     ease <m0> <m1>             the even climb begins <m0> along and is done <m1> minus <m0> before the end (3 12)
//     chainage <m>               where its metres start. Everything set along a road (lamps, signs, its paint's dashes)
//                                is placed by its metres: with a number of its own a road keeps what stands along it
//                                when other packages come and go. Roads are built in the order of their chainage.
//     mouth <r>                  the corners of its mouth on the road it leaves rounded to <r> metres (4 without: wider for a
//                                road that lorries and buses turn into; at most what the mouth's record holds - the
//                                builder says so when it cuts it)
//     surface asphalt | dirt     dirt: 5.2 m of earth, no asphalt, no paint (a haul road); its mouth is a dirt mouth
//   A SEARCHED ROAD - its plan is found, not drawn: between the square-off point and each `via` in turn the cheapest way
//   over the land (40 m stations free to lie 150 m either side; dear where it climbs, in water, in what it must avoid),
//   then straight to `arrive`. Its surface is the land's own height, smoothed, held to a grade, pinned at both ends.
//     search grade <g>           the grade at which a metre costs 2.5 metres (0.06)
//     water <below m> <cost>     a station lower than that over the water costs that much (several: the first that fits)
//     avoid rect <x0> <z0> <x1> <z1> | avoid disc <x> <z> <r>
//                                not through there (a yard, a pit, a castle on its rock)
//     bends <r> <passes> straight <e0> <e1>
//                                the plan's bends smoothed (a running mean), the last e0 m kept straight, eased in by e1
//     profile clear <m> smooth <r> <passes> grade <g> pin <m> [again] [level]
//                                the surface: at least <m> over the water, smoothed, nowhere steeper than <g>, at
//                                `arrive`'s height within <m> of it (`again`: set once more after the last smoothing);
//                                `level`: level from bank to bank where it crosses water
// A BUS STOP on a road of the level (2026-12-10; highway.cpp makes its lay-bys, highway::bus_places lists it):
//   busstop <name>
//     on <road id>               the road it is on (`course`: the buses run there)
//     at <x> <z>                 the road's point nearest this is the middle of the bus's place: a stop each side of the
//                                road, each 12 m before it as its bus comes
//     bay                        with a lay-by either side (a bus bay: highway.h Junction::kBay - it takes a junction record)
//     dest <x> <y> <z>           where who gets out there walks to
// No engine types: tests/test_package_levels.cpp.

#include <glm/glm.hpp>

#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::place_roads {

struct AccessRoad {
    std::string name;
    float width = 6.0f;
    glm::vec2 leave{0.0f};
    std::vector<glm::vec2> via;
    glm::vec3 arrive{0.0f};
    float end_width = 0.0f;         // 0: no end record
    bool has_leave = false, has_arrive = false;
    std::string from = "course";
    float reach = 120.0f;
    std::vector<float> square;      // (empty: 7 22, a searched road 7 45)
    float ease0 = 3.0f, ease1 = 12.0f;
    float chainage = -1.0f;         // < 0: not given (the builder gives it one by its place among the unkeyed)
    bool dirt = false;
    float mouth = 0.0f;             // its mouth's corner radius (0: the usual, highway::kJnFlare)
    // a searched road
    bool search = false;
    float grade_ref = 0.06f;
    struct Water { float below = 0.0f, cost = 0.0f; };
    std::vector<Water> water;
    struct Avoid { bool disc = false; glm::vec4 a{0.0f}; };
    std::vector<Avoid> avoid;
    int bend_r = 6, bend_n = 4; float straight0 = 30.0f, straight1 = 60.0f;
    float clear = 3.5f, max_grade = 0.10f, pin = 26.0f;
    int prof_r = 4, prof_n = 3;
    bool pin_again = false, level_water = false;
};


struct BusStop {
    std::string name, on = "course";
    glm::vec2 at{0.0f};
    glm::vec3 dest{0.0f};
    bool bay = false, has_at = false, has_dest = false;
};

inline bool parse(std::string_view text, std::vector<AccessRoad>& out, std::string* error = nullptr, std::vector<BusStop>* stops_out = nullptr) {
    std::vector<AccessRoad> v;
    std::vector<BusStop> stops;
    bool in_stop = false;
    std::istringstream in{ std::string(text) };
    std::string line;
    int n = 0;
    const auto fail = [&](const std::string& why) { if (error) *error = "line " + std::to_string(n) + ": " + why; return false; };
    while (std::getline(in, line)) {
        ++n;
        if (const size_t h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string kw;
        if (!(ls >> kw)) continue;
        if (kw == "road") { AccessRoad r; if (!(ls >> r.name)) return fail("road <name>"); v.push_back(r); in_stop = false; continue; }
        if (kw == "busstop") { BusStop b; if (!(ls >> b.name)) return fail("busstop <name>"); stops.push_back(b); in_stop = true; continue; }
        if (in_stop) {
            BusStop& b = stops.back();
            if (kw == "on") { if (!(ls >> b.on)) return fail("on <road id>"); }
            else if (kw == "at") { if (!(ls >> b.at.x >> b.at.y)) return fail("at <x> <z>"); b.has_at = true; }
            else if (kw == "bay") b.bay = true;
            else if (kw == "dest") { if (!(ls >> b.dest.x >> b.dest.y >> b.dest.z)) return fail("dest <x> <y> <z>"); b.has_dest = true; }
            else return fail("`" + kw + "` is not a statement of a bus stop");
            continue;
        }
        if (v.empty()) return fail("`" + kw + "` before any `road`");
        AccessRoad& r = v.back();
        if (kw == "width") { if (!(ls >> r.width) || !(r.width >= 2.0f && r.width <= 30.0f)) return fail("width <m> (2 .. 30)"); }
        else if (kw == "leave") { if (!(ls >> r.leave.x >> r.leave.y)) return fail("leave <x> <z>"); r.has_leave = true; }
        else if (kw == "via") { glm::vec2 p; if (!(ls >> p.x >> p.y)) return fail("via <x> <z>"); r.via.push_back(p); }
        else if (kw == "arrive") { if (!(ls >> r.arrive.x >> r.arrive.y >> r.arrive.z)) return fail("arrive <x> <y> <z>"); r.has_arrive = true; }
        else if (kw == "end") { if (!(ls >> r.end_width) || !(r.end_width > 0.0f)) return fail("end <m>"); }
        else if (kw == "from") { if (!(ls >> r.from)) return fail("from <road id>"); }
        else if (kw == "reach") { if (!(ls >> r.reach) || !(r.reach > 0.0f)) return fail("reach <m>"); }
        else if (kw == "square") { float v = 0.0f; r.square.clear(); while (ls >> v) r.square.push_back(v); if (r.square.size() < 2 || r.square.size() > 3 || !(r.square[0] > 0.0f) || !(r.square[1] > r.square[0])) return fail("square <m> <m> [<m>], each farther out"); }
        else if (kw == "ease") { if (!(ls >> r.ease0 >> r.ease1) || r.ease0 < 0.0f || !(r.ease1 > r.ease0)) return fail("ease <m0> <m1>"); }
        else if (kw == "chainage") { if (!(ls >> r.chainage) || r.chainage < 0.0f) return fail("chainage <m>"); }
        else if (kw == "mouth") { if (!(ls >> r.mouth) || !(r.mouth >= 1.0f && r.mouth <= 12.0f)) return fail("mouth <r> (1 .. 12)"); }
        else if (kw == "surface") { std::string s; if (!(ls >> s) || (s != "asphalt" && s != "dirt")) return fail("surface asphalt | dirt"); r.dirt = s == "dirt"; }
        else if (kw == "search") { std::string s; if (!(ls >> s >> r.grade_ref) || s != "grade" || !(r.grade_ref > 0.0f)) return fail("search grade <g>"); r.search = true; }
        else if (kw == "water") { AccessRoad::Water w; if (!(ls >> w.below >> w.cost)) return fail("water <below m> <cost>"); r.water.push_back(w); }
        else if (kw == "avoid") {
            std::string s; AccessRoad::Avoid a;
            if (!(ls >> s)) return fail("avoid rect | disc ...");
            if (s == "rect") { if (!(ls >> a.a.x >> a.a.y >> a.a.z >> a.a.w)) return fail("avoid rect <x0> <z0> <x1> <z1>"); }
            else if (s == "disc") { a.disc = true; if (!(ls >> a.a.x >> a.a.y >> a.a.z)) return fail("avoid disc <x> <z> <r>"); }
            else return fail("avoid rect | disc ...");
            r.avoid.push_back(a);
        }
        else if (kw == "bends") { std::string s; if (!(ls >> r.bend_r >> r.bend_n >> s >> r.straight0 >> r.straight1) || s != "straight" || r.bend_r < 0 || r.bend_n < 0 || !(r.straight1 > r.straight0)) return fail("bends <r> <passes> straight <e0> <e1>"); }
        else if (kw == "profile") {
            std::string s;
            while (ls >> s) {
                if (s == "clear") { if (!(ls >> r.clear)) return fail("profile clear <m>"); }
                else if (s == "smooth") { if (!(ls >> r.prof_r >> r.prof_n) || r.prof_r < 0 || r.prof_n < 0) return fail("profile smooth <r> <passes>"); }
                else if (s == "grade") { if (!(ls >> r.max_grade) || !(r.max_grade > 0.0f)) return fail("profile grade <g>"); }
                else if (s == "pin") { if (!(ls >> r.pin) || !(r.pin > 0.0f)) return fail("profile pin <m>"); }
                else if (s == "again") r.pin_again = true;
                else if (s == "level") r.level_water = true;
                else return fail("profile: `" + s + "` is not known");
            }
        }
        else return fail("`" + kw + "` is not a statement of a roads file");
    }
    n = 0;
    for (const AccessRoad& r : v) {
        if (!r.has_leave || !r.has_arrive) return fail("road " + r.name + ": needs `leave` and `arrive`");
        if (!r.search && (!r.water.empty() || !r.avoid.empty())) return fail("road " + r.name + ": `water` and `avoid` are a searched road's (`search grade <g>`)");
        if (r.search && r.via.empty()) return fail("road " + r.name + ": a searched road needs a `via` to search to");
    }
    for (const BusStop& b : stops) if (!b.has_at) return fail("busstop " + b.name + ": needs `at`");
    out = std::move(v);
    if (stops_out) *stops_out = std::move(stops);
    return true;
}

}  // namespace vibe::place_roads
