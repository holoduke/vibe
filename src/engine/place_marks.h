// MARKS in a place's sidecar (2026-12-10; docs/ARCHITECTURE.md "Kestrel Court's entrances"): places for whoever stands
// signals and handles crossings, written by the place's script, skipped by the sidecar's other readers.
//   mark signal   <x> <y> <z> <yaw> <name>                       a pole's foot; yaw: the way the traffic it faces drives
//   mark stopline <x> <y> <z> <yaw> <width> <name>               its middle, the way the traffic drives
//   mark crossing <x> <y> <z> <yaw> <across> <width> <name> [refuge]   its middle, the way one walks, metres over the road, the zebra's width
//   mark busstop  <x> <y> <z> <yaw> <name>                       the kerb's middle, the way the bus drives
//   mark walk     <x> <y> <z> <yaw> <name>                       a point of a way to walk, in the file's order (2026-12-11: `bus`,
//                                                                the way from the shopping centre's bus stop to its doors)
// In the place's frame (x east, y up, z south; forward = (sin yaw, ., -cos yaw)); parse() carries them to `base`.
// No engine types: tests/test_crossing.cpp.
#pragma once
#include <glm/glm.hpp>

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::place_marks {

struct Mark {
    std::string kind, name;
    glm::vec3 p{0.0f};
    float yaw = 0.0f;
    float a = 0.0f, b = 0.0f;      // stopline: width, -; crossing: across, width
    bool  refuge = false;
    glm::vec2 fwd() const { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
};

inline std::vector<Mark> parse(std::string_view text, glm::vec3 base) {
    std::vector<Mark> out;
    size_t at = 0;
    while (at < text.size()) {
        size_t e = text.find('\n', at);
        if (e == std::string_view::npos) e = text.size();
        const std::string line(text.substr(at, e - at));
        at = e + 1;
        if (line.compare(0, 5, "mark ") != 0) continue;
        char kind[24] = {}, name[64] = {}, extra[16] = {};
        Mark m; float x = 0.0f, y = 0.0f, z = 0.0f;
        if (std::sscanf(line.c_str(), "mark %23s %f %f %f %f", kind, &x, &y, &z, &m.yaw) != 5) continue;
        m.kind = kind; m.p = base + glm::vec3(x, y, z);
        bool ok = false;
        if (m.kind == "signal" || m.kind == "busstop" || m.kind == "walk") ok = std::sscanf(line.c_str(), "mark %*s %*f %*f %*f %*f %63s", name) == 1;
        else if (m.kind == "stopline") ok = std::sscanf(line.c_str(), "mark %*s %*f %*f %*f %*f %f %63s", &m.a, name) == 2;
        else if (m.kind == "crossing") { const int n = std::sscanf(line.c_str(), "mark %*s %*f %*f %*f %*f %f %f %63s %15s", &m.a, &m.b, name, extra); ok = n >= 3; m.refuge = n == 4 && !std::strcmp(extra, "refuge"); }
        if (!ok) continue;
        m.name = name;
        out.push_back(std::move(m));
    }
    return out;
}

// The first mark of that kind and name, nullptr: none.
inline const Mark* find(const std::vector<Mark>& v, std::string_view kind, std::string_view name, int nth = 0) {
    for (const Mark& m : v) if (m.kind == kind && m.name == name && nth-- == 0) return &m;
    return nullptr;
}

}  // namespace vibe::place_marks
