#pragma once
// THE JUNCTIONS' RULER (2026-12-11, agent "junctions"; docs/ARCHITECTURE.md "Junctions, measured").
// The owner: "make sure that all intersections everywhere are nice and correct, no weird bendings and morphing roads".
// Every place where a road of the network (engine/highway.h) begins or ends on another road - a side road's mouth, a
// ramp's merge, a lane's junction - and where it ends at a plot's paving, is found from the lines themselves (no list
// to keep up), and its ARM - the first metres of the road that meets - is measured as the game has it: its centre
// line (heading, bends), the paving across it (highway::distance: the same rule as the ground's shader) and the surface
// (highway::ground: the edges' heights). The limits below are the rules a junction keeps; `vibe_roadbake --junctions`
// prints every arm with its numbers and fails on a breach with `--strict` (the [roadbake] test runs it strict on the
// network the builder makes - a new bad junction cannot come in unseen).
#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace vibe::highway::junction_check {

// What meets what: the rules differ by it.
enum class Kind {
    kSide,        // a paved side road begins on another road (a stop or give-way line where it meets it)
    kDirt,        // a dirt road / track begins on another road
    kLane,        // a narrow lane (one lane of asphalt: the castle lane) begins on another road
    kRamp,        // a ramp of the interchange runs onto or off a road, or any road runs onto another under 30 deg (a merge:
                  // it may meet at a shallow angle; its surface where it does is a mesh sheet - only its bends are measured)
    kEnd,         // a road ends at a plot's paving (a kEnd record: a mesh's slab)
    kMouth,       // a model's paving meets a road (a kMouth / kGap record: no line of its own - only its way is measured)
};
const char* kind_name(Kind k);

// THE LIMITS (per kind; metres, degrees, fractions). "Within the arm": from where the arm's paving clears the road it
// meets (that road's asphalt edge plus its mouth's corner radius) to kArmLen metres along the arm.
struct Limits {
    float arm_len;          // how far along the arm it is measured (m)
    float min_angle;        // the arm's way against the road it meets, at least (deg; 0: any - a merge)
    float min_radius;       // the arm's tightest bend within the arm, at least (m)
    float min_straight;     // straight (within 4 deg of its way at the meeting) from the road's asphalt edge, at least (m)
    float max_dwidth;       // how fast its paving narrows or widens, at most (m of width a m along) - "morphing"
    float max_dwidth_abs;   // how far its paving's width strays from its own, at most (m)
    float max_twist;        // how fast its cross fall changes (edge to edge), at most (per m) - "edges that twist"
    float max_flip;         // its cross fall's swing from one side to the other, at most (fraction: 0.04 = 4 %)
    float max_step;         // a step or kink in an edge's height (second difference over 0.5 m), at most (m)
    float min_lane;         // a slip lane (a ramp's end on a road's shoulder): metres beside the road, taper included, at least
    float min_parent_r;     // the road it meets: its tightest bend within 16 m of the meeting, at least (m) - a mouth's
                            // corners are laid square to a straight road
};
const Limits& limits(Kind k);

struct Arm {
    std::string road;        // the road whose end this is (its id)
    std::string parent;      // the road it meets ("" for a plot's paving)
    bool  at_start = true;   // the road's first point (else its last)
    Kind  kind = Kind::kSide;
    glm::vec2 at{0.0f};      // where it meets (x, z): the foot on the parent's centre line, or the road's end at a plot
    glm::vec2 way{0.0f};     // the arm's way at the meeting (unit, away from the parent)
    float foot = 0.0f;       // metres from the parent's centre line to the road's end point
    // the measures (the worst within the arm)
    float angle = 90.0f;     // deg, 0..90
    float r_min = 1e9f;      // m
    float straight = 0.0f;   // m from the parent's asphalt edge
    float dwidth = 0.0f;     // m per m
    float dwidth_abs = 0.0f; // m
    float twist = 0.0f;      // per m
    float flip = 0.0f;       // fraction
    float step = 0.0f;       // m
    float parent_r = 1e9f;   // m
    float worst_at = 0.0f;   // metres along the arm of the worst breach (for the pictures)
    // THE EXIT STANDARD (2026-12-12, agent "exits"; docs/ARCHITECTURE.md "Exits and junctions: the standard")
    bool  slip = false;      // a ramp's end that is a lane on a road's shoulder (engine/ramp_taper.h)
    bool  taper = false;     // ... and it opens / closes over a taper
    float lane = 0.0f;       // ... metres it runs beside the road, taper included
    float lane_parent_r = 1e9f;      // ... the tightest bend of the road it lies on, along the lane (m)
    bool  solid_across = false;      // a solid line of the world's paint (home.paint) runs across its mouth
    int   signed_for = -1;   // 1: a destination of home.signs is reached by it (direction boards before it, a fingerpost at
                             // it - engine/road_signs.h); 0: none; -1: not asked (a merge, a road's end at a plot, no sign rules)
    std::vector<std::string> breaches;      // the limits it breaks, as text with the numbers (empty: none)
    std::string known;                      // a KNOWN breach (known() below): why it is left, and its breaches here instead
    std::vector<std::string> known_breaches;
};

// KNOWN BREACHES: arms whose fix is not the road system's alone - a place's model is laid along the road as it is
// (its pavements, islands, signs: a road moved without the model would leave them beside it). Each says why and what
// would fix it; the ruler reports them as KNOWN and --strict does not fail on them. Keep it short: a new junction
// never goes in here, it is laid out right.
struct Known { std::string road; bool at_start; std::string why; };
const std::vector<Known>& known();

// WHERE THE LEVEL'S SIGN RULES LEAD (assets/world/home.signs `dest`): each destination's point - where its road is left
// for it (`turn`), else where it is (`at`, or its place in the registry). An arm that leaves a through road must be
// the way to one of them: the sign rules then put a direction board before it and a fingerpost at it. Empty without
// the file (the check is then not made).
std::vector<glm::vec2> destinations();

// Every arm of the network that is built now (highway::ready()). `wl` the water level (the natural ground under the
// roads). Takes about a second (the paving is measured by marching across it).
std::vector<Arm> measure(float wl);
// One line of text for an arm: kind, road, parent, where, the numbers, the breaches.
std::string describe(const Arm& a);

}  // namespace vibe::highway::junction_check
