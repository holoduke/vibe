#pragma once
// SHORESIDE: the residential quarter between the south highway and the coast - WHERE IT IS and the
// logic of its layout (no engine types: tests/test_residential.cpp).
//
// The quarter is made by tools/residential/make_shoreside.py (assets/residential): five house
// DESIGNS, each one plot of 18 x 22 m in the plot's own frame, and a street model that says
// where every plot stands:
//     house <design> <mirrored 0|1> <colours> <number> <x> <y> <z> <quarter turns>
// A plot is an INSTANCE of its design: turned by quarter turns (so every box stays a box), moved
// to its place, mirrored or not, in one of four colour sets. This file is that rule - a point,
// a box, a matrix carried from a plot's frame to the quarter's - and the rule that picks what
// is drawn of a house at which distance. The engine side: vk_engine/residential.cpp.
//
// Frames (game space: x east, y up, z south). The plot's: x along the street (to the right,
// seen from the street), z toward the street (the house stands at negative z), origin at the
// middle of the plot's front edge on the terrace. The quarter's: origin kOrigin.

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vibe::resi {

// Where it stands (assets/world/home.places `shoreside`: keep in step - a test holds them together).
constexpr float kOriginX = 1916.0f, kOriginY = 48.5f, kOriginZ = 2715.0f;
constexpr float kBox[4] = { 1862.0f, 2655.0f, 1970.0f, 2775.0f };       // min x, min z, max x, max z
// Its road from the south highway (engine/highway.cpp build_south_highway): the highway's point
// nearest kRoadFrom, then down the slope through these points to the gate - the west end of the
// quarter's north street - which it enters heading east.
constexpr float kRoadFrom[2] = { 1731.0f, 2575.0f };
constexpr float kRoadVia[5][2] = { { 1812.0f, 2566.0f }, { 1836.0f, 2605.0f }, { 1838.0f, 2640.0f }, { 1843.0f, 2666.0f }, { 1853.0f, 2681.0f } };
constexpr float kGateX = 1862.0f, kGateZ = 2682.0f;
constexpr float kStreetTop = 0.06f;             // the asphalt's top over the terrace (make_shoreside.py ZA)
// THE CAR PARK (make_shoreside.py STREETS: the aisle north off the north street's east end, a dead end; its bays are
// street.col's `bay` lines), in the quarter's frame: the aisle's mouth, how long it is, the north street's middle.
// The bays a car can turn into AND back out of (npc/beach_cars.h usable) - 26 since the aisle runs on north to 49 m
// (2026-12-07; 6 of 15 before) - are kept free of the quarter's own parked cars: the beach's guests park there
// (npc/npc_beach.cpp). make_shoreside.py PARK_END = 36 + kParkLength; home.places `shoreside_park` is its terrace.
constexpr float kParkMouthX = 27.0f, kParkMouthZ = -36.0f, kParkLength = 49.0f, kNorthStreetZ = -33.0f, kBayPitch = 2.6f;

struct Plot {
    char      design = 'a';
    bool      mirror = false;
    int       colours = 0;        // 0 .. 3
    int       number = 0;         // the house number
    glm::vec3 at{0.0f};           // the plot's origin in the quarter's frame
    int       turns = 0;          // quarter turns counter-clockwise seen from above (0: the house faces south)
};

inline bool parse_house(const char* line, Plot& p) {
    char d[8] = {}; int m = 0, c = 0, n = 0, t = 0; float x = 0.0f, y = 0.0f, z = 0.0f;
    if (std::sscanf(line, "house %7s %d %d %d %f %f %f %d", d, &m, &c, &n, &x, &y, &z, &t) != 8) return false;
    if (d[0] < 'a' || d[0] > 'z' || d[1] != 0) return false;
    p.design = d[0]; p.mirror = m != 0; p.colours = ((c % 4) + 4) % 4; p.number = n; p.at = glm::vec3(x, y, z); p.turns = ((t % 4) + 4) % 4;
    return true;
}

// A direction turned by quarter turns about the up axis (exact: no trigonometry).
inline glm::vec3 turned(glm::vec3 v, int turns) {
    switch (turns & 3) {
    case 1: return glm::vec3(v.z, v.y, -v.x);
    case 2: return glm::vec3(-v.x, v.y, -v.z);
    case 3: return glm::vec3(-v.z, v.y, v.x);
    }
    return v;
}
// A point of the plot's frame in the quarter's.
inline glm::vec3 to_site(const Plot& p, glm::vec3 local) {
    if (p.mirror) local.x = -local.x;
    return p.at + turned(local, p.turns);
}
// A box of the plot's frame in the quarter's (still a box: quarter turns).
inline void box_to_site(const Plot& p, glm::vec3 lo, glm::vec3 hi, glm::vec3& out_lo, glm::vec3& out_hi) {
    const glm::vec3 a = to_site(p, lo), b = to_site(p, hi);
    out_lo = (glm::min)(a, b); out_hi = (glm::max)(a, b);      // (in brackets: min and max are macros where windows.h came first)
}
// The matrix that carries the plot's MODEL to the world. The model of a mirrored plot is made
// mirrored (its triangles turned over), so this is a turn and a move and nothing else.
inline glm::mat4 matrix(const Plot& p, glm::vec3 origin) {
    glm::mat4 m(1.0f);
    const glm::vec3 ex = turned(glm::vec3(1.0f, 0.0f, 0.0f), p.turns), ez = turned(glm::vec3(0.0f, 0.0f, 1.0f), p.turns);
    m[0] = glm::vec4(ex, 0.0f); m[2] = glm::vec4(ez, 0.0f); m[3] = glm::vec4(origin + p.at, 1.0f);
    return m;
}
// The way the house's front faces (unit, level), and that as a yaw (0 = toward -z, + toward +x).
inline glm::vec3 front(const Plot& p) { return turned(glm::vec3(0.0f, 0.0f, 1.0f), p.turns); }

inline float box_distance(glm::vec3 eye, glm::vec3 lo, glm::vec3 hi) { return glm::distance(eye, glm::clamp(eye, lo, hi)); }

// WHAT IS DRAWN OF A HOUSE. Three levels, each a model of its own (made by the script, not by a
// simplifier): kNear the whole shell (walls with both skins, frames, sills, gutters), kMid plain
// walls with window and door quads and the roof's planes (~150 triangles), kFar a box under its
// roof (~60). Near the shell come the PROPS (bins, mailbox, patio) and nearer still the ROOMS
// (furniture: its own files, read only while the eye is in the quarter). Every change has slack
// both ways, so that a house does not flicker between two levels at a boundary.
enum Level : int { kNear = 0, kMid = 1, kFar = 2 };
constexpr float kNearIn = 75.0f, kNearOut = 88.0f;
constexpr float kMidIn = 380.0f, kMidOut = 430.0f;
constexpr float kPropsIn = 110.0f, kPropsOut = 128.0f;
constexpr float kRoomsIn = 28.0f, kRoomsOut = 36.0f;          // (from the house's walls: across the street its furniture still shows through the windows)
// The whole quarter as ONE far model (the far boxes of all houses merged by colour): beyond this from its box.
constexpr float kMergedIn = 520.0f, kMergedOut = 470.0f;
// The rooms' files: read within this of the quarter's box, given back beyond.
constexpr float kRoomsRead = 170.0f, kRoomsFree = 260.0f;
// The models: read within this, given back beyond.
constexpr float kRead = 3200.0f, kFree = 3800.0f;

inline int pick_level(int now, float d) {
    switch (now) {
    case kNear: return d > kMidOut ? kFar : d > kNearOut ? kMid : kNear;
    case kMid:  return d < kNearIn ? kNear : d > kMidOut ? kFar : kMid;
    case kFar:  return d < kNearIn ? kNear : d < kMidIn ? kMid : kFar;
    }
    return d < kNearIn ? kNear : d < kMidIn ? kMid : kFar;
}
// Shown within `in`, gone beyond `out` (out > in), as it was between.
inline bool shown(bool now, float d, float in, float out) { return d < in ? true : d > out ? false : now; }

// THE WINDOWS AT NIGHT (2026-12-03, round 2). Every window of a design is in one of four groups
// (make_shoreside.py window(): win_a .. win_d, the same window in the same group at every level). A
// house lights two or three of its groups, which ones differs from house to house, and one house in
// six is dark but for one group (somebody is still up) - a street of identical glowing fronts reads
// as a backdrop. Each lit group has a colour of its own: lamps behind shades and curtains are warm
// and not all the same, and now and then a room is lit by a screen.
constexpr int kWindowGroups = 4;
inline unsigned window_hash(int plot) { unsigned h = unsigned(plot) * 2654435761u + 0x9e3779b9u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return h; }
inline bool window_lit(int plot, int group) {
    static constexpr unsigned kTwoThree[10] = { 0x3u, 0x5u, 0x6u, 0x9u, 0xAu, 0xCu, 0x7u, 0xBu, 0xDu, 0xEu };     // every pick of two and of three groups
    const unsigned h = window_hash(plot);
    const unsigned pat = h % 6u == 0u ? 1u << ((h >> 8) & 3u) : kTwoThree[(h >> 8) % 10u];
    return ((pat >> unsigned(group & 3)) & 1u) != 0u;
}
// The TONE of a lit group - one of eleven (so that the one far model of the whole quarter stays a handful
// of parts): five warm colours, each dim (one lamp on) or bright, and a screen's blue.
constexpr int kWindowTones = 11;
inline int window_tone(int plot, int group) {
    const unsigned h = window_hash(plot * 4 + (group & 3) + 101);
    if (h % 11u == 0u) return 10;
    return int((h >> 6) % 5u) * 2 + int((h >> 12) & 1u);
}
// ... and its colour (linear, 1 = the strength the game gives a lit window).
inline glm::vec3 window_colour(int tone) {
    static constexpr float kWarm[5][3] = { { 1.00f, 0.66f, 0.30f }, { 1.00f, 0.74f, 0.42f }, { 1.00f, 0.58f, 0.22f }, { 0.95f, 0.80f, 0.55f }, { 1.00f, 0.50f, 0.20f } };
    if (tone >= 10) return glm::vec3(0.42f, 0.55f, 0.80f);
    const float* c = kWarm[(tone / 2) % 5];
    return glm::vec3(c[0], c[1], c[2]) * ((tone & 1) ? 1.15f : 0.8f);
}
// Is anybody home at night (a house's rooms lit as seen through its real glass, near by)? As window_lit: the
// house that shows one lit group far off is the one whose rooms are dim near by.
inline bool house_home(int plot) { return window_hash(plot) % 6u != 0u; }

}  // namespace vibe::resi
