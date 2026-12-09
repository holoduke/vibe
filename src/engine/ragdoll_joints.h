// How a fallen body's joints may bend (2026-12-01; the owner: "the limbs move to impossible positions").
//
// The ragdoll (vk_engine/ragdoll.cpp, PhysicsWorld::add_ragdoll) is eleven capsules. Each joint's
// range is given here ANATOMICALLY - in the frame of the body (right, up, forward) of the parent's
// bone as it stands in the skeleton's rest pose - and not, as it was, as a symmetric cone round
// whatever direction the limb had at the moment of death (an elbow could bend 69 degrees the wrong
// way, a thigh 51 degrees behind the body, a knee hinge about the thigh bone's own x axis, which is
// not the same side on the left and the right leg).
//   - Cones (spine, neck, shoulders, hips): the centre of the range and two half-angles - fore/aft
//     (toward / away from forward) and sideways - plus a twist range about the limb. The centre is
//     tilted where the range is lopsided (a hip flexes 100 degrees forward, extends 20 back).
//   - Hinges (elbows, knees): one axis, flexion only, 0 = straight; `bend` says where the limb goes
//     when it flexes (a forearm forward, a shin back), so the axis' sign cannot come out reversed.
// Pure arithmetic on glm: tests/test_ragdoll_joints.cpp.
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::ragdoll {

constexpr float kDeg = 3.14159265f / 180.0f;
constexpr int kParts = 11;
// (the parts: 0 pelvis, 1 torso, 2 head, 3/4 upper arm L/R, 5/6 forearm L/R, 7/8 thigh L/R, 9/10 shin L/R)

struct V3 { float out, up, fwd; };      // a direction in the body's frame; `out` toward the limb's own side

struct Joint {
    const char* name;
    int   side;               // -1 left, +1 right, 0 the middle
    bool  hinge;
    V3    centre;             // cone: the middle of the range (in the parent's frame)
    float fore_half;          //   half the range fore and aft (rad)
    float side_half;          //   half the range sideways (rad)
    float twist_min, twist_max;   // about the limb (rad)
    float flex_min, flex_max; // hinge: 0 straight, + flexed (rad)
    V3    bend;               // hinge: where the child goes as it flexes
    float friction;           // joint friction, N m (a little: a limb does not flop, nor freeze)
};

// The table (index = part; part 0 hangs on nothing).
inline const Joint kJoints[kParts] = {
    { "pelvis",      0, false, {0, 0, 0},              0, 0, 0, 0, 0, 0, {0, 0, 0}, 0 },
    // spine: flexes ~48 forward, extends ~28, bends 28 to a side, turns 26 each way
    { "spine",       0, false, {0.0f, 0.985f, 0.17f},  38 * kDeg, 28 * kDeg, -26 * kDeg, 26 * kDeg, 0, 0, {0, 0, 0}, 20.0f },
    // neck: ~49 forward, ~37 back, 30 to a side, 34 each way
    { "neck",        0, false, {0.0f, 0.995f, 0.1f},   43 * kDeg, 30 * kDeg, -34 * kDeg, 34 * kDeg, 0, 0, {0, 0, 0}, 4.0f },
    // shoulders: a cone of 83 degrees round down-out-forward: the arm hangs, reaches forward, out to
    // the side, across the chest - not straight back, not far behind the back
    { "shoulder L", -1, false, {0.6f, -0.55f, 0.55f},  83 * kDeg, 83 * kDeg, -46 * kDeg, 46 * kDeg, 0, 0, {0, 0, 0}, 3.0f },
    { "shoulder R", +1, false, {0.6f, -0.55f, 0.55f},  83 * kDeg, 83 * kDeg, -46 * kDeg, 46 * kDeg, 0, 0, {0, 0, 0}, 3.0f },
    // elbows: 0..145, the forearm toward the front
    { "elbow L",    -1, true,  {0, 0, 0}, 0, 0, 0, 0, -3 * kDeg, 145 * kDeg, {0.0f, 0.0f, 1.0f}, 2.0f },
    { "elbow R",    +1, true,  {0, 0, 0}, 0, 0, 0, 0, -3 * kDeg, 145 * kDeg, {0.0f, 0.0f, 1.0f}, 2.0f },
    // hips: centre 40 forward of straight down and 10 out; +-62 fore/aft (flexes to ~102, extends ~22),
    // +-45 sideways (out to ~55, across ~35), turns 29 each way
    { "hip L",      -1, false, {0.17f, -0.75f, 0.63f}, 62 * kDeg, 45 * kDeg, -29 * kDeg, 29 * kDeg, 0, 0, {0, 0, 0}, 8.0f },
    { "hip R",      +1, false, {0.17f, -0.75f, 0.63f}, 62 * kDeg, 45 * kDeg, -29 * kDeg, 29 * kDeg, 0, 0, {0, 0, 0}, 8.0f },
    // knees: 0..150, the shin toward the back
    { "knee L",     -1, true,  {0, 0, 0}, 0, 0, 0, 0, -3 * kDeg, 150 * kDeg, {0.0f, 0.0f, -1.0f}, 5.0f },
    { "knee R",     +1, true,  {0, 0, 0}, 0, 0, 0, 0, -3 * kDeg, 150 * kDeg, {0.0f, 0.0f, -1.0f}, 5.0f },
};

// The body's frame: right, up, forward (orthonormal; f = cross(u, r)).
struct Frame { glm::vec3 r{1, 0, 0}, u{0, 1, 0}, f{0, 0, -1}; };

// A frame from the hips (left hip joint -> right hip joint) and up: the rest pose's (model space), or
// one turned by a bone's rotation.
inline Frame frame_from(glm::vec3 left_hip, glm::vec3 right_hip, glm::vec3 up) {
    Frame F;
    F.u = glm::normalize(up);
    glm::vec3 r = right_hip - left_hip;
    r -= F.u * glm::dot(r, F.u);
    F.r = glm::dot(r, r) > 1e-10f ? glm::normalize(r) : glm::vec3(1, 0, 0);
    F.f = glm::normalize(glm::cross(F.u, F.r));
    return F;
}

inline glm::vec3 dir_in(V3 v, int side, const Frame& F) {
    const float s = side < 0 ? -1.0f : 1.0f;
    return glm::normalize(v.out * s * F.r + v.up * F.u + v.fwd * F.f);
}

inline glm::vec3 perp_to(glm::vec3 v, glm::vec3 axis, glm::vec3 fallback) {
    glm::vec3 p = v - axis * glm::dot(v, axis);
    if (glm::dot(p, p) < 1e-8f) p = fallback - axis * glm::dot(fallback, axis);
    return glm::normalize(p);
}

inline float signed_angle(glm::vec3 a, glm::vec3 b, glm::vec3 axis) {
    return std::atan2(glm::dot(glm::cross(a, b), axis), glm::dot(a, b));
}

// The rotation taking unit a onto unit b by the shortest arc, applied to v.
inline glm::vec3 arc_apply(glm::vec3 a, glm::vec3 b, glm::vec3 v) {
    const glm::vec3 c = glm::cross(a, b);
    const float s = glm::length(c), co = glm::dot(a, b);
    if (s < 1e-6f) {
        if (co > 0.0f) return v;
        const glm::vec3 ax = perp_to(glm::vec3(0, 1, 0), a, glm::vec3(1, 0, 0));      // (half a turn about any perpendicular)
        return 2.0f * ax * glm::dot(ax, v) - v;
    }
    const glm::vec3 k = c / s;
    return v * co + glm::cross(k, v) * s + k * glm::dot(k, v) * (1.0f - co);
}

// A cone's frame in the parent: the centre (twist axis) and the plane axis (fore/aft swings toward it).
struct ConeAxes { glm::vec3 twist, plane; };
inline ConeAxes cone_axes(const Joint& j, const Frame& parent) {
    ConeAxes a;
    a.twist = dir_in(j.centre, j.side, parent);
    a.plane = perp_to(parent.f, a.twist, parent.u);
    return a;
}

// Where a direction lies in a cone: 0 at the centre, 1 on its edge (an ellipse of the two half-angles).
inline float cone_measure(const Joint& j, const ConeAxes& c, glm::vec3 dir) {
    dir = glm::normalize(dir);
    const float th = std::acos(std::clamp(glm::dot(dir, c.twist), -1.0f, 1.0f));
    if (th < 1e-5f) return 0.0f;
    const glm::vec3 n = glm::cross(c.twist, c.plane);
    const float a = glm::dot(dir, c.plane), b = glm::dot(dir, n), l = std::max(std::sqrt(a * a + b * b), 1e-9f);
    const float ea = th * a / l / std::max(j.fore_half, 1e-3f), eb = th * b / l / std::max(j.side_half, 1e-3f);
    return std::sqrt(ea * ea + eb * eb);
}

// The twist of a child whose reference (perpendicular to its axis) is `ref2`, against the parent's
// reference `ref1` carried along the swing from the cone's centre to the child's axis.
inline float twist_of(const ConeAxes& c, glm::vec3 child_axis, glm::vec3 ref2) {
    const glm::vec3 carried = arc_apply(c.twist, glm::normalize(child_axis), c.plane);
    return signed_angle(perp_to(carried, child_axis, ref2), perp_to(ref2, child_axis, carried), glm::normalize(child_axis));
}

// A hinge's axis in the REST pose, oriented so that flexion is positive: the parent bone's rest
// direction crossed with where the child goes as it flexes (`bend`: forward for an elbow, back for a
// knee). A thigh hangs (-r: a knee's axis), an arm in a T-pose reaches out (up: the elbow's).
inline glm::vec3 rest_hinge_axis(glm::vec3 rest_parent_dir, glm::vec3 bend_dir) {
    glm::vec3 a = glm::cross(glm::normalize(rest_parent_dir), glm::normalize(bend_dir));
    if (glm::dot(a, a) < 1e-8f) a = glm::cross(glm::normalize(rest_parent_dir), glm::vec3(0, 1, 0));      // (a bone along `bend` at rest: none in a skeleton)
    return glm::normalize(a);
}

// The hinge's axis now: `want` is the rest axis turned with the parent bone (anatomical, it never
// comes out reversed); the bend the limb has wins when it is one worth trusting and a flexion (then
// the joint starts exactly in its plane: no snap at the hand-over).
inline glm::vec3 hinge_axis(glm::vec3 parent_dir, glm::vec3 child_dir, glm::vec3 want) {
    parent_dir = glm::normalize(parent_dir); child_dir = glm::normalize(child_dir);
    want = perp_to(want, parent_dir, glm::vec3(0, 1, 0));
    const glm::vec3 c = glm::cross(parent_dir, child_dir);
    const float lc = glm::length(c);
    const float bend = std::atan2(lc, glm::dot(parent_dir, child_dir));
    if (lc > 1e-4f && bend > 12.0f * kDeg) {
        const glm::vec3 have = c / lc;
        // (a bend the other way is a hyperextension - the pose's own error: the anatomical axis wins
        //  unless the bend is large, which no living joint does backwards)
        if (glm::dot(have, want) > -0.2f || bend > 40.0f * kDeg) return have;
    }
    return want;
}

// The flexion of a hinge: the angle from the parent's direction to the child's about the axis.
inline float flexion(glm::vec3 parent_dir, glm::vec3 child_dir, glm::vec3 axis) {
    return signed_angle(glm::normalize(parent_dir), glm::normalize(child_dir), axis);
}

// EACH BODY'S OWN THICKNESS (2026-12-08, MetaHuman stage 2b). The parts' sizes are fitted once on the soldier's mesh in
// his kit (ragdoll.cpp); a civilian or a MetaHuman is slimmer, so its corpse lay a few cm over the ground on the
// soldier's thickness. The limb guard measures every build's flesh the same way (limb_guard.txt's parts, in that file's
// order: pelvis, belly, chest, neck, head, upper arm / forearm / hand L, the same R, thigh / shin / foot L, the same R) -
// the ragdoll takes each part's size times the build's share of the soldier's: radius by radius (the torso by the deeper of belly and chest), a box's width (x) and
// depth (z) by the slab's, the hand / foot / skull box by its part's radius. Shares outside 0.6 .. 1.4 (a missing
// measurement) are held there.
constexpr int kGuardParts = 17;
struct GuardSizes { float r[kGuardParts]{}, half_w[kGuardParts]{}; };      // radius (a slab: half its depth), half its width
struct PartScale { float radius[kParts]; glm::vec3 box[kParts]; };
inline PartScale part_scale(const GuardSizes& b, const GuardSizes& s) {
    auto q = [](float x, float y) { return y > 1e-4f && x > 1e-4f ? std::clamp(x / y, 0.6f, 1.4f) : 1.0f; };
    PartScale p;
    for (int k = 0; k < kParts; ++k) { p.radius[k] = 1.0f; p.box[k] = glm::vec3(1.0f); }
    p.radius[0] = q(b.r[0], s.r[0]);
    p.box[0] = glm::vec3(q(b.half_w[0], s.half_w[0]), 1.0f, p.radius[0]);
    p.radius[1] = q(std::max(b.r[1], b.r[2]), std::max(s.r[1], s.r[2]));          // (the torso's box holds belly and chest: the deeper, the wider)
    p.box[1] = glm::vec3(q(std::max(b.half_w[1], b.half_w[2]), std::max(s.half_w[1], s.half_w[2])), 1.0f, p.radius[1]);
    p.radius[2] = q(b.r[4], s.r[4]);
    p.box[2] = glm::vec3(p.radius[2]);
    const int arm[2] = { 5, 8 }, leg[2] = { 11, 14 };
    for (int side = 0; side < 2; ++side) {
        p.radius[3 + side] = q(b.r[arm[side]], s.r[arm[side]]);
        p.radius[5 + side] = q(b.r[arm[side] + 1], s.r[arm[side] + 1]);
        p.box[5 + side] = glm::vec3(q(b.r[arm[side] + 2], s.r[arm[side] + 2]));     // (the hand)
        p.radius[7 + side] = q(b.r[leg[side]], s.r[leg[side]]);
        p.radius[9 + side] = q(b.r[leg[side] + 1], s.r[leg[side] + 1]);
        p.box[9 + side] = glm::vec3(q(b.r[leg[side] + 2], s.r[leg[side] + 2]));     // (the foot)
    }
    return p;
}

// WHERE EACH BODY'S FLESH IS AGAINST ITS OWN JOINT (2026-12-08, the skeleton audit). The boxes (pelvis, trunk, skull,
// hands, feet) are fitted once on the soldier's mesh and hung on a joint. Another body's flesh lies elsewhere against
// the same joint - a MetaHuman's spine runs through the middle of its trunk (0.5 - 0.65 of its depth from the back), the
// soldier's along the back (0.33): 5 - 6 cm. The limb guard knows each build's parts at rest (their middles, c[] here
// MINUS the joint the box hangs on: Hips, Spine, Head, hands, feet): a box is moved by the build's minus the soldier's.
// The trunk's box holds belly and chest (guard parts 1 and 2): their mean. At most 12 cm a part (a missing or odd measurement).
struct GuardCentres { glm::vec3 c[kGuardParts]{}; bool have[kGuardParts]{}; };
struct BoxShift { glm::vec3 d[kParts]{}; };
inline BoxShift box_shift(const GuardCentres& b, const GuardCentres& s) {
    BoxShift o;
    auto diff = [&](int i) { return b.have[i] && s.have[i] ? b.c[i] - s.c[i] : glm::vec3(0.0f); };
    auto held = [](glm::vec3 v) { const float l = glm::length(v); return l > 0.12f ? v * (0.12f / l) : v; };
    o.d[0] = held(diff(0));
    o.d[1] = held((diff(1) + diff(2)) * 0.5f);
    o.d[2] = held(diff(4));
    o.d[5] = held(diff(7));  o.d[6] = held(diff(10));
    o.d[9] = held(diff(13)); o.d[10] = held(diff(16));
    return o;
}

// A LIMP BODY DOES NOT STAND, SQUAT OR KNEEL (2026-12-09; the owner: "ragdoll very unrealistic", shot bodies that ended
// squatting or kneeling, the hips 0.3 - 0.55 m up). The eleven parts have no ankles (a foot is a box on its shin) and
// their joints stop at their limits: a body that buckles straight down comes to rest ON those limits - the knees
// folded as far as they go, the trunk leaning forward against the hips' flexion limit, two flat feet or two shins
// under it - a frame as stiff as a stool, with nothing sideways to bring it down. A dead body has no muscle that holds it.
// So while the body is held up - its trunk's axis more than kLimpUp over the level, or its pelvis more than kLimpHips
// over the ground (kneeling, bent far forward: the trunk is nearly level, the hips half a metre up) - and is not flying
// (its pelvis slower than kLimpSlow), the trunk is pulled SIDEWAYS - the way it already leans, else the side given - as
// hard as its own weight pulls it down, and harder the longer it has stood (limp_pull: the chest's and head's weight at
// first - most go over within 0.2 s of that - three times that after a second; one body stood 2.5 s under the weight
// alone). The frame tips over its feet and the body lies on its side, knees bent. For kLimpMost seconds a body at most:
// one that lies over a bench or a bonnet with its hips up is not dragged along it for good.
// (Tried first: a couple - the chest one way, the pelvis the other, a third of the weight. The hips' cone has no room
// sideways at the end of its flexion, the frame stayed: 3 of 6 bodies still squatted.)
// Returns the pull's direction times its share 0 .. 1 (level; zero: nothing to do). trunk_up: from the spine's base to
// the neck; right: the pelvis's left hip to right; pelvis_up: the pelvis's middle over the ground, metres.
constexpr float kLimpUp = 0.42f;       // sin of 25 degrees
constexpr float kLimpHips = 0.40f;     // m (lying on its side a pelvis is 0.18 - 0.26 m up, over its own folded legs 0.37)
constexpr float kLimpSlow = 3.0f;      // m/s (a body thrown through the air is left alone)
constexpr float kLimpFrom = 0.35f;     // s after the hand-over (a fall from standing is under way by then)
constexpr float kLimpMost = 1.6f;      // s of pulling, a body
constexpr float kLimpWeight = 1.0f;    // of the chest's and head's weight, sideways, to begin with
inline float limp_pull(float stood) { return kLimpWeight * (1.0f + 2.0f * std::clamp(stood, 0.0f, 1.0f)); }
inline glm::vec3 limp_topple(glm::vec3 trunk_up, glm::vec3 right, float pelvis_up, float pelvis_speed, float age, bool to_right) {
    const float lu = glm::length(trunk_up);
    if (age < kLimpFrom || pelvis_speed > kLimpSlow || lu < 1e-4f) return glm::vec3(0.0f);
    // (full while it is well up, fading out as it comes down: no kick at the edge)
    const float k = std::max(std::clamp((trunk_up.y / lu - kLimpUp) / 0.15f, 0.0f, 1.0f), std::clamp((pelvis_up - kLimpHips) / 0.08f, 0.0f, 1.0f));
    if (k <= 0.0f) return glm::vec3(0.0f);
    glm::vec3 side(right.x, 0.0f, right.z);
    const float ls = glm::length(side);
    if (ls < 0.3f * glm::length(right) || ls < 1e-4f) {      // (the pelvis on its side under an upright trunk: any level way across the trunk)
        side = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(trunk_up.z, 0.0f, -trunk_up.x));
        side = glm::dot(side, side) > 1e-6f ? side : glm::vec3(1.0f, 0.0f, 0.0f);
    }
    side = glm::normalize(side);
    const float lean = glm::dot(trunk_up, side) / lu;
    const float sign = std::abs(lean) > 0.03f ? (lean > 0.0f ? 1.0f : -1.0f) : (to_right ? 1.0f : -1.0f);
    return side * (sign * k);
}

}  // namespace vibe::ragdoll

