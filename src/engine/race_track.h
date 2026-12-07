#pragma once
// THE DIRT RACE TRACK (2026-12-04, the owner: "add a dirt race track somewhere, between some areas. make it a nice
// race track with hills, corners and jumps"). docs/ARCHITECTURE.md "The dirt race track".
//
// A level's race track is DATA: assets/world/<level>.track (home.track). This header reads it and works out from
// it everything that is not drawing or streaming - no engine types, tested by tests/test_race_track.cpp [track].
//
// How the track becomes ground (the two layers the architecture has for designed ground):
//   1. ITS CENTRE LINE IS A ROAD LINE of the road system (engine/highway.h): a closed loop of the width class
//      kTrackK. The road system makes the ground a SHELF along it (level across, the surface height of the line,
//      cut into the hills and built over the hollows, the natural ground back by 30 x the class), draws it as
//      DIRT (terrain_rm_main_ground.glsl: no asphalt, no paint, ruts, loose edges), keeps woods and grass off it,
//      and a car on it rolls on loose ground (highway::on_dirt). The line's heights are the file's: the hills, the
//      crest, the dip and the drops are the points' heights, Catmull-Rom between them.
//      The ACCESS ROAD from the road network to the paddock is a second line of the same class, with a dirt mouth
//      on the road it leaves (highway.h Junction::kDirtMouth). Both lines come AFTER the roads in the road system's
//      table: highway::line_count() does not count them - no traffic, signs, rails or walls are made for them.
//   2. WHAT IS FINER THAN THE ROAD'S 4 M FIELD - the banking, the berms, the off-camber corner, the kickers and the
//      landing ramps, the spectators' earth banks - is a DELTA laid over the shelf in height tiles of the region
//      system (engine/region_tile.h, 1.2 m a sample): `delta()` below. The tiles are made from this file at start-up
//      for the session only (nothing is written to disk: Store::Session), so the file is the one source.
//      CPU and GPU read the tiles by the same rule, so what the car feels is what is drawn.
//
// The file (text, one statement a line, `#` comments; a line not understood refuses the whole file, with its number):
//   track <name>                       begins the track (one a file today)
//   width <k>                          its width class (highway.h kTrackK: 0.88 - 9.7 m of firm dirt, loose to 14 m)
//   p <x> <z> <h> [name]               a point of the loop, in the order it is driven (home coordinates, h = the
//                                      surface's height); the loop is a closed Catmull-Rom curve through them
//   bank <i0> <i1> <degrees>           the surface tilted across from point i0 to point i1 (ramped in and out over
//                                      kRamp m): + raises the OUTSIDE of the bend (pivot on the inside edge), - lowers
//                                      it (off-camber: pivot on the inside edge, the outside falls away)
//   berm <i0> <i1> <height>            an earth lip along the outside edge of the bend
//   jump <i> <ahead> <height> <run>    a kicker whose lip is <ahead> m past point i: it rises <height> over <run> m
//                                      before the lip and falls away within kBack m after it (the ground the car lands
//                                      on is the line's own: put a jump where the line goes downhill)
//   table <i> <ahead> <height> <run> <top> <land>
//                                      a tabletop: up over <run>, a level top of <top> m, a landing ramp of <land> m
//   ramp <i> <ahead> <height> <run> <top> <land> <left|right>
//                                      a JUMP RAMP ON ONE HALF of the track (2026-12-06): its lip <ahead> m past point i,
//                                      up over <run>, a level top of <top> m, a landing ramp of <land> m (0: a kicker -
//                                      it falls away within kBack m); it lies on that side of the centre line only
//                                      (from kRampIn m past the line to the firm dirt's edge), the other half stays
//                                      level: THE WAY ROUND (way_round) for a driver who does not want it
//   mound <i0> <i1> <left|right> <height> <offset>
//                                      a spectators' earth bank beside the track, its crest <offset> m from the line
//   start <i> <ahead>                  the start / finish line, <ahead> m past point i (the gantry stands there)
//   grid <n> <step> <apart>            <n> grid slots behind the line, two abreast <apart> m apart, a row each <step> m
//                                      (the second of each row half a step further back)
//   access <x> <z> <h>                 the access road's points, from the road network toward the track, with the
//                                      surface's height (the first point is joined square to the nearest road and
//                                      takes that road's height - its h is not read; the last ends on the track)
//   pit <from> <to> <offset> <in> <out>
//                                      THE PIT LANE (2026-12-07): a dirt lane (5.2 m to drive: kPitK) beside the line,
//                                      its middle <offset> m to the right (+) or left (-), level with the track from
//                                      <from> to <to> m past the start line (negative: before it); it leaves the
//                                      track over the <in> m before <from> and joins it again over the <out> m after
//                                      <to> (pit_lane: its line; highway.cpp lays it in the road system as dirt)
//   paddock <x0> <z0> <x1> <z1>        the paddock's rectangle (its ground is a `ground flat` of home.places)
//   prop <kind> <x> <z> <yaw deg>      a thing that stands in the paddock (shed, trailer, cabin, light, flag ...)
//
// THE GRID FOR RACE CARS: grid_slots() - where each car stands and which way it faces, slot 0 = pole. The place
// `track_paddock` of home.places is the paddock; `track_grid` is the grid's box with its `at` on pole.
#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::race_track {

constexpr float kRamp = 14.0f;      // a bank or berm comes in over this many metres along the line
constexpr float kBack = 2.4f;       // a kicker's back falls away within this
constexpr float kStep = 1.0f;       // the dense line's spacing (m)
constexpr float kRampIn = 0.3f;     // a half-width ramp begins this far past the centre line, on its side ...
constexpr float kRampSide = 1.2f;   // ... and is at its full height this much further out (one sample of the height tiles)
constexpr float kRoundD = 2.9f;     // the way round a ramp: this far from the centre line on the other side
constexpr float kPitK = 0.47f;      // the pit lane's DRIVING width, as a width class (5.2 m between its wall and the garages; it is drawn as wide as the track: highway.cpp build_pit_lane)
constexpr float kPitEnd = 2.5f;     // the pit lane's middle at its two ends: this far from the centre line, on the track's own half
constexpr float kPitStep = 2.0f;    // the pit lane's points every this many metres

struct Feature {
    enum Kind { Bank, Berm, Jump, Table, Mound, Ramp };
    int   kind = Bank;
    int   i0 = 0, i1 = 0;           // points (Jump, Table: i0 only)
    float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f, e = 0.0f;   // Bank: degrees. Berm: height. Jump: ahead, height, run. Table, Ramp: ahead, height, run, top, land. Mound: height, offset
    int   side = 1;                 // Mound, Ramp: -1 left, +1 right of the way it is driven. Bank, Berm: the bend's outside (make())
};
struct Prop { std::string kind; glm::vec2 p{0.0f}; float yaw = 0.0f; };
struct Slot { glm::vec3 p{0.0f}; float yaw = 0.0f; };     // yaw: radians, forward = (sin yaw, 0, -cos yaw) (the game's)

struct Track {
    std::string name;
    float width = 0.88f;
    std::vector<glm::vec3> pts;                 // x, h, z (y = the surface's height)
    std::vector<std::string> names;
    std::vector<Feature> feats;
    std::vector<glm::vec3> access;              // x, h, z
    glm::vec4 paddock{0.0f};                    // x0, z0, x1, z1
    std::vector<Prop> props;
    int   start_i = 0; float start_ahead = 0.0f;
    int   grid_n = 0; float grid_step = 8.0f, grid_apart = 5.0f;
    bool  has_pit = false; float pit_from = 0.0f, pit_to = 0.0f, pit_off = 0.0f, pit_in = 30.0f, pit_out = 30.0f;
    // ---- made by make() ----
    std::vector<glm::vec3> line;                // the closed loop every kStep m (line.back() == line.front())
    std::vector<float> s;                       // metres along, per line point
    std::vector<float> knot;                    // metres along at each of `pts`
    std::vector<float> curv;                    // signed curvature per line point (1/m; + bends right)
    float length = 0.0f;
    glm::vec4 box{0.0f};                        // round the loop and everything of delta(), x0 z0 x1 z1
    // (a grid over the line's segments: nearest() looks in one cell and its neighbours)
    glm::vec2 g0{0.0f}; int gnx = 0, gnz = 0;
    std::vector<std::vector<uint32_t>> grid;
    std::vector<glm::vec3> pit_line;            // THE PIT LANE's middle, entry to exit, every kPitStep m (x, h, z; empty: none)
    std::vector<float> pit_s;                   // the loop's metres beside each of its points
};

bool parse(std::string_view text, Track& out, std::string* error = nullptr);
bool load(const std::string& path, Track& out, std::string* error = nullptr);
// The dense loop, its metres, curvature, box and grid. Called by parse().
void make(Track& t);

// The nearest point of the loop to (x, z) within `reach`: metres along, signed distance (+ right of the way it is
// driven), the line's height, its direction. False beyond reach.
struct Near { float s = 0.0f, d = 0.0f, h = 0.0f; glm::vec2 dir{0.0f, -1.0f}; float curv = 0.0f; };
bool nearest(const Track& t, float x, float z, float reach, Near& out);
// The point of the loop `s` metres along (wraps): position (y = height) and direction.
glm::vec3 at(const Track& t, float s, glm::vec2* dir = nullptr);

// The metres the region tiles add over the road system's shelf at (x, z): banks, berms, kickers, tabletops, mounds.
// 0 away from the track (and nowhere outside `box`).
float delta(const Track& t, float x, float z);
// The same along the centre line only, as a function of metres along and the signed distance (the bench, tests).
float delta_at(const Track& t, float s, float d);
// The surface height the car meets at (s, d) on the track: the line's height + the delta (+ the road's 2 % crown
// that the road system lays across: highway::cross_fall - not here; under 15 cm across the firm part).
float surface(const Track& t, float s, float d);

// The start / finish line: where on the loop (metres along).
float start_s(const Track& t);
// THE GRID: n slots behind the start line, two abreast, staggered; pole first.
std::vector<Slot> grid_slots(const Track& t);
// The track's corners for boards and tyre walls: where the curvature is over 1 / r_max for a stretch. For each:
// the metres along where it is tightest, its radius there, and which way (+1 right, -1 left).
struct Corner { float s = 0.0f, r = 0.0f; int dir = 1; float s0 = 0.0f, s1 = 0.0f; };
std::vector<Corner> corners(const Track& t, float r_max = 60.0f);
// The half-width of the track's firm dirt (highway.h kPaved x width: the ground shader's dirt body).
float half_width(const Track& t);
// The jumps' lips: metres along, and their kind (Jump / Table) - the bench and the props (hay bales, boards).
struct Lip { float s = 0.0f; int kind = Feature::Jump; float height = 0.0f; };
std::vector<Lip> lips(const Track& t);

// THE HALF-WIDTH RAMPS (2026-12-06): where each is (its lip's metres along, from where its face begins to where its
// landing ends), its height, its side (-1 left, +1 right), the middle of its level part across (signed, from the line).
struct Ramp { float s = 0.0f, s0 = 0.0f, s1 = 0.0f, height = 0.0f; int side = 1; float mid_d = 0.0f; bool table = false; };
std::vector<Ramp> ramps(const Track& t);
// THE WAY ROUND: the signed distance from the centre line of a line that keeps clear of every half-width ramp - 0 away
// from them, kRoundD on the other side beside one, eased in over 30 m before it and out over 20 m after. A driver (the
// bench, an AI) who follows the centre line + this never touches a ramp: a car's width of level dirt lies round it.
float way_round(const Track& t, float s);

// THE PIT LANE (2026-12-07). Its middle's signed distance from the centre line at the loop's metres `s` (0: it is not
// beside the track there); its firm dirt's half-width; the distance from (x, z) to its middle (1e9: no pit lane).
float pit_offset(const Track& t, float s);
float pit_half_width();
float pit_distance(const Track& t, float x, float z);
// The loop's metres where the lane leaves the track (its first point) and where it is back on it (its last).
float pit_entry_s(const Track& t);
float pit_exit_s(const Track& t);

// The home level's track, read once from assets/world/home.track (null when there is none or it does not parse;
// VIBE_NO_TRACK=1: none).
const Track* home();

}  // namespace vibe::race_track
