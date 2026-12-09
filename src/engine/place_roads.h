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
};

inline bool parse(std::string_view text, std::vector<AccessRoad>& out, std::string* error = nullptr) {
    std::vector<AccessRoad> v;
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
        if (kw == "road") { AccessRoad r; if (!(ls >> r.name)) return fail("road <name>"); v.push_back(r); continue; }
        if (v.empty()) return fail("`" + kw + "` before any `road`");
        AccessRoad& r = v.back();
        if (kw == "width") { if (!(ls >> r.width) || !(r.width >= 2.0f && r.width <= 30.0f)) return fail("width <m> (2 .. 30)"); }
        else if (kw == "leave") { if (!(ls >> r.leave.x >> r.leave.y)) return fail("leave <x> <z>"); r.has_leave = true; }
        else if (kw == "via") { glm::vec2 p; if (!(ls >> p.x >> p.y)) return fail("via <x> <z>"); r.via.push_back(p); }
        else if (kw == "arrive") { if (!(ls >> r.arrive.x >> r.arrive.y >> r.arrive.z)) return fail("arrive <x> <y> <z>"); r.has_arrive = true; }
        else if (kw == "end") { if (!(ls >> r.end_width) || !(r.end_width > 0.0f)) return fail("end <m>"); }
        else return fail("`" + kw + "` is not a statement of a roads file");
    }
    n = 0;
    for (const AccessRoad& r : v) if (!r.has_leave || !r.has_arrive) return fail("road " + r.name + ": needs `leave` and `arrive`");
    out = std::move(v);
    return true;
}

}  // namespace vibe::place_roads
