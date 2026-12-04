#pragma once

// ROAD JOINS: the table of every place where two road surfaces meet, and the ruler for them (2026-12-04).
//
// The owner: "het moet echt perfect aansluiten" - where an exit, a car park or a ramp meets a road, the two
// surfaces must read as one. Three rounds looked at single pictures and argued; this is the measure instead.
//
//   table()    every join of the road network, found by rule: each junction record (highway.h Junction - a
//              mouth, a gap, a road's end at a paved plot, a bus bay), each side road that leaves a highway
//              without a record, each ramp's two ends, each end of a bridge / flyover / sheet (a mesh deck
//              meeting a road in the ground), the castle lane's and the haul road's ends. A join is a SEAM:
//              a point, the unit vector across it from side A to side B, and who draws each side.
//   view()     the camera for a picture of it: 3 m and 8 m from the seam at eye height looking ACROSS it,
//              3 m and 8 m looking ALONG it, and from 22 m above.
//   patches()  the two patches that are compared: 0.6 m x 1.2 m of surface, centred 1 m either side of the seam.
//   patch_stat / differ   the picture's colour in a patch (the middle 60 % of its pixels by brightness: a
//              painted line or a pebble does not count) and the difference between two patches in per cent
//              of linear luminance, with the difference in hue beside it.
//
// The pictures and the numbers are made by the game itself (vk_engine/places/join_shots.cpp, VIBE_JOIN_SHOTS)
// and gathered by tools/dev/joins.sh. No engine types here: tests/test_road_joins.cpp, tag [joins].

#include "engine/highway.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace vibe::road_joins {

struct Join {
    std::string name;
    glm::vec3   p{0.0f};          // the seam's middle: x, the surface's height, z (home coordinates)
    glm::vec2   n{1.0f, 0.0f};    // unit, across the seam: from side A to side B
    std::string a, b;             // who draws each side: "ground" (the terrain's road), "mesh", "sheet", "deck", "dirt"
    float       half = 0.0f;      // > 0: side B is a model's paving whose edge is FITTED here (fit_weight), over this far either way along the seam
};

// The road network as the table needs it (from_highway() fills it; a test makes its own).
struct End  { glm::vec3 p{0.0f}; glm::vec2 dir{1.0f, 0.0f}; };          // a line's end and the way the line runs OUT of it
struct Road { std::string name; End first, last; float k = 1.0f; bool ramp = false; bool mouth_record = false; };
struct SpanEnd { glm::vec3 p{0.0f}; glm::vec2 dir{1.0f, 0.0f}; int kind = 0; int line = 0; bool first = true; };
struct Foot { std::string name; glm::vec3 p{0.0f}; glm::vec2 n{1.0f, 0.0f}; bool across = false; };      // a ramp's end beside (or on) a road
struct Net {
    std::vector<highway::Junction> jn;
    std::vector<std::string>       jn_name;     // a kEnd / kSideMouth record's road ("tower", "hospital", "shoreside", "depot"); "" otherwise
    std::vector<Road>              side;        // side roads that begin beside a highway's asphalt and end at a plot
    std::vector<SpanEnd>           spans;
    std::vector<Foot>              feet;
    bool control = false; glm::vec3 control_p{0.0f}; glm::vec2 control_dir{1.0f, 0.0f};      // a seam that is none (one surface both sides)
    bool lane_end = false; glm::vec3 lane_end_p{0.0f}; glm::vec2 lane_end_dir{1.0f, 0.0f};
};
Net from_highway();
std::vector<Join> table(const Net& net);

// THE EDGE OF A MODEL'S PAVING AT A JOIN (2026-12-04). A model's asphalt that met the ground's road lay ON it, a hand
// up, "running out to nothing": its edge stood 3 - 8 cm proud - a lip with a shadow under it, a black line along
// every such join (the service station's way in, Shoreside's street, the hospital's plot, the launch road). THE
// RULE: the ground draws the road through (a junction record paves the ground under the model's last metre:
// road_field.glsl kinds 6 and 7) and the model's paving DIVES UNDER IT - from kFitIn metres inside the model's side
// its vertices go down to kFitDeep under the ground as drawn close by, which they have reached kFitOut metres
// from the seam. The ground's sheet covers the edge: the line where the two meet is where one surface comes out
// of the other, without a step, wherever the model's own idea of the ground was a few centimetres off.
// fit_weight: how far a vertex at (x, z) goes down, 0..1 (0: not this join's). Who has the vertices lowers them:
// y -= w * max(0, y - (ground as drawn - kFitDeep)) - road_joins::fit_mesh, vk_engine/places/join_shots.cpp.
constexpr float kFitOut = 0.2f, kFitIn = 1.0f, kFitDeep = 0.06f, kFitReach = 0.6f;      // (kFitReach: only vertices this near the join's height)
float fit_weight(const Join& j, float x, float z);
// A model's paving is often a few large faces: lowered at its edge vertices alone it would tilt as a whole and lie
// under the ground for metres. fit_cut cuts the triangles that cross the line `c` metres into side B (new vertices
// on their edges, every attribute carried over), so that the paving bends where the rule says. Only triangles near
// the join (its height, its length along the seam). Returns how many triangles were cut.
struct FitVert { glm::vec3 p{0.0f}, n{0.0f, 1.0f, 0.0f}; float u = 0.0f, v = 0.0f; };
int fit_cut(const Join& j, float c, std::vector<FitVert>& verts, std::vector<uint32_t>& idx);

// The pictures of a join.
constexpr int   kViews = 5;
constexpr float kEyeH = 1.7f;
inline const char* view_name(int v) { static const char* k[kViews] = { "x3", "x8", "l3", "l8", "top" }; return k[v < 0 || v >= kViews ? 0 : v]; }
struct Pose { glm::vec3 eye{0.0f}; float yaw = 0.0f, pitch = 0.0f; };      // (yaw: forward = (sin, ., -cos); the engine's)
// `eye_ground`: the surface's height under the eye (asked for by the caller once it knows where the eye stands:
// call with the join's own height first, then again). The camera looks at the seam's middle.
Pose view(const Join& j, int v, float eye_ground);
glm::vec2 view_eye_xz(const Join& j, int v);

// The two patches, corners in order round: [0..3] side A, [4..7] side B; y = the join's height (the caller
// puts each corner on the surface it finds there).
constexpr float kPatchOff = 1.0f, kPatchHalfN = 0.3f, kPatchHalfT = 0.6f;
void patches(const Join& j, glm::vec3 out[8]);

struct Stat { float rgb[3] = { 0.0f, 0.0f, 0.0f }; float sd = 0.0f; int n = 0; };      // mean colour 0..255 (as shown), sd of brightness in per cent of it
// The pixels of an RGB8 picture inside a quad given in pixels (any winding; clipped to the picture).
Stat patch_stat(const uint8_t* rgb, int w, int h, const glm::vec2 quad[4]);
struct Diff { float lum = 0.0f, hue = 0.0f; };
// lum: (B - A) / mean, per cent, of the LINEAR luminance of the shown colours; hue: the greatest difference
// between the three channels' own ratios, per cent (0 = the same colour at another brightness).
Diff differ(const Stat& a, const Stat& b);
constexpr float kTolLum = 4.0f, kTolHue = 3.0f;        // "joins": under these in every light

// THE SEAM ITSELF. Two patches a metre off say whether the two surfaces are one grey; they do not see a line
// between them (a lip in shade, a gap, a kerb's edge) and they take a road's own patchiness (wear, a wheel track)
// for a difference. So the picture is also read as a PROFILE across the seam: a grid of points on the surface,
// 2 m either side of the seam and 1.5 m either way along it, 5 cm apart; for each distance from the seam the
// median brightness along it, paint left out. From that
//   step  the greatest jump between the 30 cm before and the 30 cm after a place within 0.6 m of the seam, in per
//         cent (+: brighter toward B) - a change of tone AT a line, wherever exactly the line is;
//   line  the darkest (-) or brightest (+) 10 cm stripe there against the 25 cm either side of it, in per cent.
constexpr float kProfHalfU = 2.0f, kProfHalfV = 1.5f, kProfCell = 0.05f;
constexpr int   kProfNU = 81, kProfNV = 61;
glm::vec2 profile_xz(const Join& j, int iu, int iv);       // the grid's point (iu across: 40 = on the seam; iv along)
float pixel_lum(const uint8_t* rgb, int w, int h, glm::vec2 px);      // linear luminance of a pixel; < 0: outside the picture
struct Seam { float step = 0.0f, line = 0.0f; int n = 0; };            // n: how many of the 81 distances had a brightness
Seam seam_profile(const float* lum);                       // lum[iu * kProfNV + iv], < 0 where there is none
constexpr float kTolStep = 5.0f, kTolLine = 8.0f;

}  // namespace vibe::road_joins
