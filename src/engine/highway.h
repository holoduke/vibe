#pragma once

// Highways: roads made from a line.
//
// A highway is a centre line (points a few metres apart, each with the height of the road's
// surface there). Everything else follows from the line by rule:
//
//   * the ground: a level shelf along it, cut into slopes and built up over hollows and
//     water (ground(): the physics and everything placed on the land read it; the terrain
//     shader does the same from the field below),
//   * the surface: asphalt, a gravel verge, lane markings (the terrain shader),
//   * what does not grow there: woods (terrain.cpp world_forest), grass (the near-field bake).
//
// Where the lines come from is a separate matter. build() makes the one the game has today:
// the course - a closed road round home, along the coast past the launch pad, round the
// castle's country and through the mountains, found by a search over the landscape (see
// build() in highway.cpp). Lines from data (a file, a server) would be added to the same
// table (add_line).
//
// For the shader the lines near the camera are baked into a field (bake()): for every 4 m of a
// 4096 m window, the signed distance to the nearest centre line, the road's height there and
// the distance along the road. Distance, height and length are all linear across a straight
// stretch, so the shader's bilinear read of the field is exact to the centimetre, and one
// texture fetch replaces any search through line segments.
//
// The lines are kept in home coordinates (x east, z south, metres). In home's chart those are
// the engine's own; in another chart near home (engine/globe.h Ring) they are carried over:
// the CPU's queries by the caller (terrain.cpp home_coords), the field and the roadside
// objects by the ring's mapping.

#include "engine/globe.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::highway {

// The cross-section (m from the centre line). Shaders: the same numbers in
// terrain_rm_noise_road.glsl (rm_highway) and terrain_rm_main_ground.glsl.
constexpr float kPaved   = 5.5f;      // asphalt to here: two 3.75 m lanes and a strip beyond each edge line
constexpr float kDirtK   = 0.47f;     // a DIRT road's width class (5.2 m): no asphalt, no paint - terrain_rm_main_ground.glsl hw_dirt knows it by this number
// A CUT TRACK's width class (2026-12-04, the hill track: a bed of 3.6 m): dirt as kDirtK, and its ground is CARVED - a cut
// bank, a ditch and a fill (engine/cut_track.h carve), not a highway's shelf. The shaders know it by this number
// (terrain_rm_noise_road.glsl rm_highway, terrain_rm_main_ground.glsl hw_cut) - keep it apart from the castle
// lane's 0.364 by more than a texel's rounding (the field stores the width x 255).
constexpr float kCutK    = 0.33f;
// THE DIRT RACE TRACK's width class (2026-12-04; engine/race_track.h): 10.1 m of firm dirt, the shelf level over 14.7 m.
// Dirt as kDirtK is (the ground shader knows it by this number too: terrain_rm_main_ground.glsl hw_dirt), loose to the
// shelf's edge for the cars (on_dirt). Its lines - the loop and its access road - come after every road in the table:
// line_count() does not count them (no traffic, signs, rails, walls or rocks along them).
constexpr float kTrackK  = 0.92f;
constexpr float kVerge   = 8.0f;      // gravel to here; the shelf is level this far
constexpr float kBlend   = 30.0f;     // the cut / fill has met the natural ground by here
// The field (bake()).
constexpr int   kFieldN    = 1024;    // texels a side
constexpr float kFieldCell = 4.0f;    // metres a texel
constexpr float kFieldSide = kFieldN * kFieldCell;      // 4096 m
constexpr float kFieldMaxD = 64.0f;   // distances are stored to this
constexpr float kFieldHLo  = -64.0f, kFieldHSpan = 512.0f;   // heights stored in [lo, lo + span)

// Makes the coast road and its spur (once; later calls do nothing). Needs the landscape
// formula (terrain.cpp), so call it when the water level is known and before any ground
// height is asked for that should include the road.
void build(float water_level);
bool ready();

// A line from data: points on the ground plan with the surface height (y). Thread-safe only
// before the first query.
// `width`: the road's size against a highway's (1 = the cross-section above). A road of width
// w is the same road w times as large across: asphalt to 5.5 w, verge to 8 w, the cut and
// fill met by 30 w. The castle lane (one lane, 4 m of asphalt) is 0.364.
void add_line(const std::vector<glm::vec3>& pts, float s0 = 0.0f, float width = 1.0f);

// The nearest centre line within `reach` of (x, z): false when there is none. d: signed
// distance (left of the line's direction is negative), h: surface height, s: metres along.
// DISTANCES ARE IN THE ROAD'S OWN MEASURE: metres divided by its width (above). For a highway
// that is metres; 5.5 is the asphalt's edge on any road, 8 its verge's. So whoever asks "is
// this on the asphalt" needs to know nothing of how wide the road is. `reach` likewise.
// "Nearest" is by that measure too (beside a junction a point belongs to the road whose
// cross-section it lies further inside).
bool nearest(float x, float z, float reach, float& d, float& h, float& s);
bool nearest(float x, float z, float reach, float& d, float& h, float& s, int& line);
float line_width(int line);
// Distance to the nearest centre line (1e9 beyond 64 m).
float distance(float x, float z);
// The ground with the shelf: `h` is the natural height at (x, z).
float ground(float h, float x, float z);
// How far the surface lies under the centre line's height, `ad` metres from it (the crown).
float cross_fall(float ad);
// The south highway (highway.cpp build_south_highway: from the course past the tower): false when there is none.
bool south_highway(float& length, float& lowest, float& highest, float& steepest, int& line);
// The interchange where the south highway meets the course (highway.cpp build_interchange): its four ramps'
// lengths, false when there is none.
bool interchange(float len[4]);
// The lines of the interchange's ramps (r = 0..3: R1 course eastbound -> south, R2 south -> course eastbound,
// R4 south -> course westbound, R3 course westbound -> south; highway.cpp build_interchange - r 2 and 3 have
// their points AGAINST the traffic's way) and of the side road to the tower's car park; -1: none.
int ramp_line(int r);
// ROADS BY NAME (2026-12-09): a road's line by its stable id - `course`, `south`, `tower`, `hospital`, and
// `<place package>/<road>` for a package's (its roads file: `works_depot/access`, `quarry/haul`, `mall/access` ..);
// -1: no such road. The functions below named after one road are these, kept for their callers.
int road_line(std::string_view id);
std::string road_id(int line);          // (every line has one since 2026-12-10: the ramps `interchange/r1` .. `r4`, `hill_track`, `track/loop`, `track/access`, `track/pit`)
uint64_t road_print(int line);          // its points and metres as one number (tests, the log: the same road or not)
// ROADS BY ID AND CHAINAGE (2026-12-10, "highways as data" step 2). A place on the network is (road id, metres along
// it): the metres are the road's own chainage (`s` of nearest / point_on - a road's metres need not start at 0: the
// castle lane's start at 20 000, a package road's at its file's `chainage`). Line numbers are an accident of the order
// roads are built in and of which roads exist; new code speaks ids. (Line numbers still work: the functions above.)
struct RoadAt {
    std::string id;                     // the road
    float s = 0.0f;                     // metres along it (its chainage)
    float d = 0.0f;                     // signed distance from its centre line, in its own measure (nearest)
    float h = 0.0f;                     // its centre line's height there
};
std::vector<std::string> road_ids();                                     // every road and track, in line order
bool road_nearest(float x, float z, float reach, RoadAt& at);             // nearest(), answered as (id, chainage)
bool road_point(std::string_view id, float s, glm::vec3& pos, glm::vec2& dir);      // point_on() by id
bool road_range(std::string_view id, float& s0, float& s1);              // its chainage at its first and last point
float road_width(std::string_view id);                                   // its width class (line_width); 0: no such road
const std::vector<glm::vec3>* road_points(std::string_view id);          // its centre line (line_points), nullptr: none
int tower_road_line();
// The tower road's points from the highway to the car park's GATE: where the traffic's road ends and the gate
// stands. (The line itself runs on 10 m under the gate to the car park's slab, so that the ground draws the
// asphalt and its lines all the way: tower_road_under_gate.)
std::vector<glm::vec3> tower_road_to_gate();
bool tower_road_under_gate();
int hospital_road_line();         // (the side road to the hospital; -1 none)
int shoreside_road_line();        // (the side road from the south highway down to Shoreside, the residential quarter: engine/residential.h; -1 none)
int depot_road_line();            // (the side road from the south highway to the road works depot: engine/works_depot.h; -1 none)
int power_road_line();              // the power station's road off the course's north side (engine/power_station.h), -1 = none
// Is (x, z) on a DIRT road's earth (kDirtK; not on the asphalt apron of its mouth) or on the race track's (kTrackK,
// out to its shelf's edge)? What rolls there throws
// dust and leaves ruts, not rubber (jeep.cpp).
bool on_dirt(float x, float z);
int quarry_road_line();            // (the haul road from the castle lane to the quarry's yard: highway.cpp build_quarry_road; -1 none)
int hill_track_line();             // (the dirt track from the castle lane over the river up to the saddle above the airfield: highway.cpp build_hill_track; -1 none)
// The hill track's pull-out (a widened bed by the owner's spot, where cars stand): its middle on the centre line, the
// way along the track and the way out to its back edge (units). False: none.
bool hill_pullout(glm::vec2& centre, glm::vec2& along, glm::vec2& out);
// Is (x, z) in a CUT TRACK's earthwork - its bed, ditch, cut bank or fill (kCutK; cut_track.h carve)? What grows or lies on
// the land keeps off it (trees, bushes, grass, rocks); `margin` metres more round it. Home coordinates.
bool in_track_works(float x, float z, float margin = 0.0f);
// FLYOVERS (a ramp carried over another road). The searches above do not see them - the road beneath is
// the road there. What drives on one asks by name:
//   on_line   the line the thing at (x, y, z) is on: a flyover's when it is on its deck (within its width and
//             at its height), else the road in the ground within its asphalt, else -1;
//   deck_of   the deck of `line`'s flyover at (x, z): its surface height;
//   road_under  a road in the ground other than `line` within `reach` (its own measure) of (x, z): no pier there.
// A span's kind (highway.cpp Span): 0 a bridge over water, 1 a flyover, 2 a slip lane (a sheet of asphalt on a
// road's shoulder), 3 a cover (the same over a ramp in the ground). slip_lane_at: one of 2 / 3 within `reach` metres.
// A ramp (any stretch: sheet or deck) with its asphalt within `reach` metres of (x, z); h: its height there.
// What is put in the world asks this as well as `nearest` / `deck`, which do not tell of ramps (highway.cpp ramp_dist).
bool ramp_at(float x, float z, float reach, float& h);
int  span_kind(int i);
bool line_is_ramp(int line);        // (highway.cpp Line::ramp: its surface is a mesh, in the ground a shelf only)
bool slip_lane_at(float x, float z, float reach);
int  on_line(float x, float z, float y);
bool deck_of(int line, float x, float z, float& h);
bool road_under(int line, float x, float z, float reach);
// [roads 2026-12-05] For the road probe (vk_engine/places/bridges.cpp road_probe_log):
// the surface of road `line` at (x, z) as its ground is made: the height of its NEAREST point less the cross-fall
// there (a cut track's bed: its own camber) - not the point square across from a segment, which on the inside of a
// bend on a grade lies metres along from it; false beyond its verge or where it has no ground (a flyover).
bool line_surface(int line, float x, float z, float& h);
// Where the ground at (x, z) is made from ANOTHER road than `line` (not a ramp): true, and that ground's surface - the
// road nearest in its own measure, or at the castle lane's junction the highway's asphalt with the lane laid over it
// (ground: "nothing of it inside the highway's asphalt, all of it 8 m on").
bool other_paving(int line, float x, float z, float& h);
// The length of the first line (the course), metres.
float course_length();
// Bridges: the stretches of the course over ground that is under water. No shelf is made
// there (ground(), the baked field): the land and the water stay as they are, and a bridge
// carries the road (vk_engine/bridges.cpp). `bridge`: its ends, in point_along's metres.
int   bridge_count();
void  bridge(int i, float& s0, float& s1);
// Every road's bridges (the two above are the course's only): which line, and from where to
// where in that line's own metres (point_on).
int   span_count();
void  span(int i, int& line, float& s0, float& s1);
bool  point_on(int line, float s, glm::vec3& pos, glm::vec2& dir);
// On a bridge's deck: its surface height at (x, z).
bool  deck(float x, float z, float& h);

// The field around `center` (rounded by the caller): two RGBA8 images, kFieldN a side.
//   a: R,G = signed distance (16 bit over +-64 m), B,A = surface height (16 bit over 512 m)
//   b: R,G,B = metres along the road less s_ref, in millimetres + 2^23; A = the road's width x 255
//   (the distance is in the road's own measure - see nearest())
// bbox: min x, min z, max x, max z of where the shelf is, inside the window (the shader reads
// the field only there). Returns false when no road is in the window.
// `ring`: when the engine is in a chart that is not home's (engine/globe.h Ring, `on`), the
// field is laid out in that chart's coordinates: the lines are carried into it first.
// `jn`: the junctions' records for the shaders (4 x kJnMax vec4: record r at jn[4 r]), in the
// field's coordinates (below).
bool bake(glm::vec2 center, std::vector<uint8_t>& a, std::vector<uint8_t>& b, glm::vec4& bbox, const globe::Ring& ring, glm::vec4* jn = nullptr);

// THE JUNCTION: where the castle lane leaves the coast road.
// The field holds ONE road per texel (the nearest), read bilinearly - so where two roads meet,
// distance, height and metres along are mixed between unlike texels: torn markings, a seam in
// the shelf, the one road's lines running onto the other. A junction is therefore not left to
// the field. It is a record: the point J on the highway's centre line, the way the lane leaves
// (unit, level; straight for its first 48 m), and the lane's heights at 0, 8 .. 56 m. Round it
//   * the field holds the highway alone (bake: the lane's texels are left out for its first
//     35 m), so the highway's surface, markings and wear run through undisturbed;
//   * the lane is worked out from the record, laid OVER the highway's ground: nothing inside
//     the highway's asphalt, all of its own section by 8 m beyond it - one surface;
//   * the paving is the union of the two roads with the corners rounded (kJnFlare);
//   * 41..46 m out the lane is handed back to the field.
// ground() and the shader (terrain_rm_noise_road.glsl rm_jn_*) work by the same rule and the
// same numbers - keep them in step.
// u: metres from J along the lane, v: metres to the side of the lane's axis.
constexpr float kJnFlare = 4.0f;                      // the mouth's corner radius (m)
constexpr float kJnU0 = -8.0f, kJnU1 = 46.0f, kJnV = 24.0f;      // the junction's box
constexpr float kJnFieldU = 35.0f;                    // the field holds the highway alone to here
constexpr float kJnStopA = 4.80f, kJnStopB = 5.25f;   // the stop line: a bar from here to here from the highway's centre line (its edge line is at 3.75)
// TWO KINDS (2026-11-27). `kLane`: the side road is a line of this system (the castle lane) - all
// of the above. `kMouth`: the side road is somebody else's paving (the airfield's access road, a
// model on its terrace: airfield.h) - the junction gives only the highway's side of it: the paving's
// union with the rounded corners out to kJnMouthU, the highway's edge line broken across the mouth,
// the stop line (only on `stop_side`: the half of a two-lane road that drives up to the highway),
// and the furniture (a stop sign; no lamp, reflector post or rail in the mouth). Its ground is left
// to the model's terrace. The shaders get kJnMax records (scene.hw_jn[4 * kJnMax]).
// A THIRD KIND (2026-12-03). `kDirtMouth`: a DIRT road (kDirtK: the quarry's haul road) leaves. It is a road
// line of this system, square off the highway and straight for its first 30 m (build_quarry_road), but it needs
// none of a lane's ground work (its line starts beside the asphalt at the shelf's height). Round J (u -8 .. 22 m,
// |v| < 16 m) the shaders work the two roads out from the record alone - the field's texels there mix a highway's
// distance with a dirt road's of the other sign (the "ragged" mouth: streaks of asphalt across the dirt) -: the
// paving's union with the corners rounded (kJnFlare), the highway's edge line broken across the mouth, NO stop
// line and no paint, and an APRON: the highway's asphalt runs on into the mouth and the earth begins on it,
// ragged, with gravel spilt over it (road_surface.h dirt_apron). No stop sign of its own (highway_furniture.cpp).
// A FOURTH KIND (signs round 2, 2026-12-03). `kBay`: a BUS BAY - no side road at all, the highway's own paving
// widened beside a bus stop so that the bus stands out of the lane. The record: J on the centre line at the
// middle of the bus's PLACE (its two stops stand kBayStopOff before it, one each side), w = the right of the
// way the line's points run, k = how deep the bay is (kBayDepth), hs[0] / hs[1] = where along v the bay of the
// +u / -u side has its middle, hs[2] = half its full-depth length, hs[3] = the length of each taper.
// The rule (ground_but, distance and the shaders' rm_bay_* - keep in step): beside the bay the distance from
// the centre line is taken `bay_widen` SHORTER beyond kBayIn (bay_ad) - so the asphalt, the verge, the shelf
// and everything that goes by that distance moves out with it, and the cross fall runs on over the bay. The
// edge line is broken into dashes along the bay and a line is painted along its kerb (rm_hw_jn_surface); the
// kerb itself is a mesh (highway_furniture.cpp). VIBE_NO_BUS_BAY=1: the stop without a bay.
// A FIFTH KIND (2026-12-03). `kSideMouth`: a PAVED side road of this system that leaves square and straight and whose
// line begins beside the highway's asphalt (Shoreside's road on the south highway) - the dirt mouth's rule with
// asphalt: both roads worked out from the record round J, the paving's union with rounded corners, the highway's
// edge line broken across the mouth, the side road's own lines up to the highway's edge, give-way dashes across
// the half that drives up to the highway. No apron. Any highway (the record's own metres), not the coast road only.
// A SIXTH KIND (2026-12-04, third round). `kGap`: somebody else's paving reaches the highway's asphalt edge and has
// its own corners, kerbs and paint (the service station's flared way in and out: a model). The record does ONE
// thing: the highway's edge line on that side (u > 0) is broken into dashes across the opening, |v| < kPaved * k -
// it ran unbroken across the station's entry and exit. No paving of the ground's, no stop line, no furniture rule
// (the model has them); distance() and ground() do not know it. VIBE_NO_STATION_GAP=1: none.
// A SEVENTH KIND (2026-12-04, third round). `kEnd`: a drawn road ends at open paving that is a mesh (the tower road
// at the car park's slab). Asphalt on a mesh takes its place on the road from the highway's field (road_mesh.glsl):
// on a slab a road runs up to, that drew the road's wheel tracks and dusty edges on as a fan round its end. Beyond
// the record's line (u > 0, |v| < kPaved * k) a mesh's asphalt is open paving - nothing else. distance(), ground()
// and the roadside furniture do not know it. VIBE_NO_ROAD_END=1: none.
//   A BELL MOUTH (2026-12-10, the owner: "the road ending at the car park for the castle bridge is not a nice
//   connection - must really be nice"). `flare` > 0 (metres; [1].z of the record): the road widens into the slab
//   with a quarter circle of that radius each side - from its own edge `flare` metres before the record's line, to
//   kPaved * k_road + flare from its axis at the line (end_mouth_out: the rule, here and in road_field.glsl
//   rm_hw_ad - keep in step). Its edge lines end where the widening begins. The castle lane's end at its car park.
constexpr float kLaneMouthR = 3.0f;                   // the castle lane's bell mouth: its corners' radius (m)
// Metres OUTSIDE the paving of a road's end with a bell mouth (negative inside): u metres along the record's way
// (the slab from 0 on), v to the side, hw the road's half width of asphalt (m), R the corners' radius.
inline float end_mouth_out(float u, float v, float hw, float R) {
    const float av = std::abs(v);
    if (av <= hw || u <= -R) return av - hw;
    if (av <= hw + R) {
        if (u >= 0.0f) return av - (hw + R);
        const float du = u + R, dv = av - (hw + R);
        return R - std::sqrt(du * du + dv * dv);      // (the corner's arc, centre at (-R, hw + R))
    }
    if (u >= 0.0f) return av - (hw + R);
    const float du = u, dv = av - (hw + R);
    return std::sqrt(du * du + dv * dv);
}
constexpr float kBayDepth = 3.0f, kBayHalf = 10.0f, kBayTaper = 14.0f, kBayStopOff = 12.0f, kBayIn = 4.0f;
// And the verge beside a bay is half the bay's depth wider (the stop's platform stands on it: no grass through it).
inline float bay_ad(float ad, float widen) {
    if (ad <= kBayIn) return ad;
    const float a = std::max(kBayIn, ad - widen), t = std::clamp((a - 5.5f) / 3.0f, 0.0f, 1.0f);
    return a - 0.5f * widen * t * t * (3.0f - 2.0f * t);
}
constexpr int   kJnMax = 32;                            // (32 since 2026-12-07, the engine round: 16 were all taken by the power station's road - the shaders' loops stop at the first empty record, so a larger list costs nothing where it is not used; 16 since 2026-12-04, the race track's access road: the 12 were all taken; 12 since 2026-12-04, third round: the service station's mouth is the seventh, and there is room; 6 before)
constexpr float kJnMouthU = 12.0f;                    // a mouth's paving from J out to here (the model's beyond)
struct Junction {
    enum Kind { kLane = 1, kMouth = 2, kDirtMouth = 3, kBay = 4, kSideMouth = 5, kGap = 6, kEnd = 7 };
    enum Tag { kTagAirfield = 0, kTagLaunch = 1 };
    bool      on = false;
    int       kind = kLane;
    int       tag = 0;             // whose mouth (kMouth): kTagAirfield, kTagLaunch - each model builds its own last stretch
    float     stop_side = 0.0f;    // the stop line across the whole road (0), or only where v has this sign (kSideMouth: 2 - a T with traffic lights, no give-way dashes)
    int       line = 1;            // the side road
    glm::vec2 j{0.0f}, w{0.0f};    // J (x, z) and the way the lane leaves, home coordinates
    float     k = 1.0f;            // the lane's width class
    float     km = 1.0f;           // the width class of the road it leaves (kDirtMouth: 1 a highway; the castle lane's 0.364 for the hill track's mouth)
    float     s0 = 0.0f;           // the lane's metres at J
    float     flare = 0.0f;        // kEnd: a bell mouth's corner radius (m), 0 none (end_mouth_out)
    float     hs[8]{};             // the lane's centre line heights at u = 0, 8 .. 56
};
const Junction& junction();                     // the castle lane's (on = false when there is none)
const std::vector<Junction>& junctions();       // every junction, in the order of the shaders' records
// True when the field's "far" (no road within kFieldMaxD in a road's measure) means that no road changes the ground
// there: the shelf, a bay, a cut track and the station's ramp all end short of it by their own rules; a lane's
// junction (kLane: rm_jn_ground lays the lane's first 46 m, which the field does not hold) is the one rule that is
// not tied to the field's distance - so every point where a lane's junction lays ground is looked up here: the road
// it leaves must be within the field's reach there (it is not for a lane leaving a narrow road, or under a bridge,
// where the field says "far"). The terrain's hit pass then hands the land back at once far from the roads
// (scene hw_info.z = 2; measured 2026-12-10: 1.6 of 3.8 ms from the air). Worked out once after the roads are made.
bool  far_is_plain();
// The side road's centre line height u metres from J (0..48), as its line has it (a mouth: level).
float junction_lane_h(const Junction& J, float u);
// "How far from the asphalt" at the junction, as a distance from a centre line in a road's
// measure (5.5 = the edge of the paving): the two roads and the rounded corners between them.
// xh: metres from the highway's centre line.
float junction_ad(const Junction& J, float u, float v, float xh);
// How much wider the highway's paving is at (x, z) for a bus bay (0: none there).
float bay_widen(float x, float z);
// The bus's place by the mine's haul road: the point of the coast road's centre line its two stops are laid out
// about (false: none - no haul road, or VIBE_NO_MINE_STOP=1). `bay`: it has a bay (a kBay junction).
bool  mine_stop(glm::vec2& at, bool* bay = nullptr);

// BUS STOPS FROM DATA (2026-12-10; a place package's roads file, `busstop`: engine/place_roads.h): the middle of the bus's
// place on the centre line of its road, whether it has lay-bys (a kBay record), where who gets out walks to (y = 0 and
// x, z of `at` when the file gives none). The stops of a place stand kBayStopOff before `at` as each bus comes, one each side.
struct BusPlace { std::string id; int line = 0; glm::vec2 at{0.0f}; bool bay = false; glm::vec3 dest{0.0f}; };
const std::vector<BusPlace>& bus_places();

// The lines themselves (for what is built along them: vk_engine/highway_furniture.cpp). The ROADS only: the race
// track's lines (kTrackK) follow them in the table and are not counted (track_lines).
int line_count();
// The race track's lines (highway.cpp build_tracks): the loop and its access road; -1 none.
void track_lines(int& loop, int& access);
// The race track's pit lane (2026-12-07; a kDirtK line after the track's two; -1: none).
int track_pit_line();
const std::vector<glm::vec3>& line_points(int line);

// The castle lane's end (where its car park begins) and the way the road arrives there.
bool lane_end(glm::vec3& pos, glm::vec3& dir);

// The coast road's tightest bend: where (xyz) and its radius in metres (w).
glm::vec4 tightest_bend();

// For tests and captures: a point of the coast road `metres` along it from the spur's
// junction (negative: the other way), and the road's direction there.
bool point_along(float metres, glm::vec3& pos, glm::vec2& dir);

}  // namespace vibe::highway
