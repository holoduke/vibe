#pragma once
// DESIGNS ON PLOTS (2026-12-09; engine/place_package.h `design` / `plot` / `plots`; the game's side:
// vk_engine/places/package_stream.cpp). A package may hold DESIGNS - a model and a sidecar in the design's own frame -
// and PLOTS that each place one: moved, turned by QUARTER TURNS (never by an angle: every box stays a box, every
// collider, roof and pad of the design's sidecar is carried over exactly), mirrored or not, in one of its colour
// sets. A design is on the GPU once (and once more mirrored); a plot is an instance. This file is the rule that
// carries a point, a box and a model from a design's frame to the package's, and what the night does to a plot's
// windows. No engine types: tests/test_place_plots.cpp. (The rules were Shoreside's own: engine/residential.h.)
//
// Frames (game space: x east, y up, z south). The design's: x to the right seen from its front, z toward the front
// (the building stands at negative z), origin at the middle of the plot's front edge on the ground.

#include <glm/glm.hpp>

namespace vibe::plots {

struct Placement {
    glm::vec3 at{0.0f};           // the plot's origin in the package's frame
    int       turns = 0;          // quarter turns counter-clockwise seen from above (0: the front faces south)
    bool      mirror = false;
};

// A direction turned by quarter turns about the up axis (exact: no trigonometry).
inline glm::vec3 turned(glm::vec3 v, int turns) {
    switch (turns & 3) {
    case 1: return glm::vec3(v.z, v.y, -v.x);
    case 2: return glm::vec3(-v.x, v.y, -v.z);
    case 3: return glm::vec3(-v.z, v.y, v.x);
    }
    return v;
}
// A point of the design's frame in the package's.
inline glm::vec3 to_site(const Placement& p, glm::vec3 local) {
    if (p.mirror) local.x = -local.x;
    return p.at + turned(local, p.turns);
}
// A box of the design's frame in the package's (still a box: quarter turns).
inline void box_to_site(const Placement& p, glm::vec3 lo, glm::vec3 hi, glm::vec3& out_lo, glm::vec3& out_hi) {
    const glm::vec3 a = to_site(p, lo), b = to_site(p, hi);
    out_lo = (glm::min)(a, b); out_hi = (glm::max)(a, b);      // (in brackets: min and max are macros where windows.h came first)
}
// The matrix that carries the plot's MODEL to the world. The model of a mirrored plot is made mirrored (its
// triangles turned over) when it is read, so this is a turn and a move and nothing else.
inline glm::mat4 matrix(const Placement& p, glm::vec3 origin) {
    glm::mat4 m(1.0f);
    const glm::vec3 ex = turned(glm::vec3(1.0f, 0.0f, 0.0f), p.turns), ez = turned(glm::vec3(0.0f, 0.0f, 1.0f), p.turns);
    m[0] = glm::vec4(ex, 0.0f); m[2] = glm::vec4(ez, 0.0f); m[3] = glm::vec4(origin + p.at, 1.0f);
    return m;
}
// The way the plot's front faces (unit, level).
inline glm::vec3 front(const Placement& p) { return turned(glm::vec3(0.0f, 0.0f, 1.0f), p.turns); }
// A direction given in quarter turns in the design's frame, as quarter turns in the package's.
inline int turns_to_site(const Placement& p, int t) { return (p.turns + (p.mirror ? -t : t) + 8) & 3; }

inline float box_distance(glm::vec3 eye, glm::vec3 lo, glm::vec3 hi) { return glm::distance(eye, glm::clamp(eye, lo, hi)); }

// THE WINDOWS AT NIGHT. Every window of a design is in one of four groups (a material each: `night windows <group>`
// in the manifest - the same window in the same group at every level). A plot lights two or three of its groups,
// which ones differs from plot to plot, and one plot in six is dark but for one group (somebody is still up) - a
// street of identical glowing fronts reads as a backdrop. Each lit group has a colour of its own: lamps behind shades
// and curtains are warm and not all the same, and now and then a room is lit by a screen.
constexpr int kWindowGroups = 4;
inline unsigned window_hash(int plot) { unsigned h = unsigned(plot) * 2654435761u + 0x9e3779b9u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return h; }
inline bool window_lit(int plot, int group) {
    static constexpr unsigned kTwoThree[10] = { 0x3u, 0x5u, 0x6u, 0x9u, 0xAu, 0xCu, 0x7u, 0xBu, 0xDu, 0xEu };     // every pick of two and of three groups
    const unsigned h = window_hash(plot);
    const unsigned pat = h % 6u == 0u ? 1u << ((h >> 8) & 3u) : kTwoThree[(h >> 8) % 10u];
    return ((pat >> unsigned(group & 3)) & 1u) != 0u;
}
// The TONE of a lit group - one of eleven (so that the one far model of all plots stays a handful of parts): five
// warm colours, each dim (one lamp on) or bright, and a screen's blue.
constexpr int kWindowTones = 11;
inline int window_tone(int plot, int group) {
    const unsigned h = window_hash(plot * 4 + (group & 3) + 101);
    if (h % 11u == 0u) return 10;
    return int((h >> 6) % 5u) * 2 + int((h >> 12) & 1u);
}
// ... and its colour (linear, 1 = the strength the manifest gives a lit window).
inline glm::vec3 window_colour(int tone) {
    static constexpr float kWarm[5][3] = { { 1.00f, 0.66f, 0.30f }, { 1.00f, 0.74f, 0.42f }, { 1.00f, 0.58f, 0.22f }, { 0.95f, 0.80f, 0.55f }, { 1.00f, 0.50f, 0.20f } };
    if (tone >= 10) return glm::vec3(0.42f, 0.55f, 0.80f);
    const float* c = kWarm[(tone / 2) % 5];
    return glm::vec3(c[0], c[1], c[2]) * ((tone & 1) ? 1.15f : 0.8f);
}
// Is anybody home at night (a plot's rooms lit as seen through its real glass, near by)? As window_lit: the plot
// that shows one lit group far off is the one whose rooms are dim near by.
inline bool home(int plot) { return window_hash(plot) % 6u != 0u; }
constexpr float kAwayRoomLight = 0.1f;        // (the share of the rooms' night light a plot keeps when nobody is home)

}  // namespace vibe::plots
