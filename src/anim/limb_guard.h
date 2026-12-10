#pragma once
// LIMBS NEVER INSIDE A BODY OR WHAT IT TOUCHES (2026-12-07, the owner: "is it possible in our animations that limbs
// can never go inside another limb? ... yes do it. also make sure that objects around it are part of it").
//
// A body is a handful of simple shapes - rounded boxes, of which a capsule (a limb, the neck) and a slab (the trunk,
// wider than it is deep) are special cases - each carried by one bone. WHICH shapes a body has and which bones
// carry them is DATA (a spec: assets/character/limb_guard.txt for the current skeleton - bone names, nothing
// else); HOW BIG each is comes from the body's own mesh (fit_body: the vertices each part's bones move, at rest).
// A new body or a new skeleton needs a new spec, not new code or numbers (docs/ARCHITECTURE.md "Limb guard").
//
// After a pose is made (blends included - they make new overlaps), guard_pose() looks at each limb: the arms
// against the trunk, the head, the thighs and the other arm; the legs against each other; all of them against
// the shapes of what is around (a counter, a stool, a table, a car's seat and door, a sunbed - World). Where a
// limb is in something:
//   - its middle joint (elbow, knee) is swung round the line from its root to its end - the hand or the foot
//     stays where it is - or, on a limb that is nearly straight, the limb is turned at its root;
//   - its end (wrist, ankle) is moved out by a two-bone fit, the hand / foot keeping its turn;
//   - shapes that CARRY the body (a seat, a sunbed's mattress) lift the whole body out of them first.
//   - an arm AT REST (World::settle: somebody lying) has its hand let down onto what is under it - the body, the bed.
// The correction grows with the depth (depths, not yes/no) and `weight` fades it in and out with distance; guard_pose
// itself has no state and allocates nothing. Where its answer still jumps from one pose to the next (the way out of a
// shape changes side) the caller eases what it changed from frame to frame: ease_correction, below.
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::anim::limb {

// The points within r of the box c + s u0 h0 + t u1 h1 + w u2 h2 (s, t, w in [-1, 1]; u orthonormal; any h may be 0).
struct Shape {
    glm::vec3 c{0.0f};
    glm::vec3 u[3]{ glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1) };
    float     h[3]{ 0.0f, 0.0f, 0.0f };
    float     r = 0.0f;
};
Shape capsule(glm::vec3 a, glm::vec3 b, float r);
Shape box(glm::vec3 c, glm::vec3 half, const glm::mat3& axes = glm::mat3(1.0f), float r = 0.0f);
// Signed distance from p to the shape's surface (negative inside) and the way out (unit).
float distance(const Shape& s, glm::vec3 p, glm::vec3& out_dir);

// ---- the body: what the spec names, what fit_body measures ----
enum class Group : uint8_t { Trunk, Head, ArmL, ArmR, LegL, LegR };
struct PartSpec {
    std::string name;
    bool        slab = false;            // a slab (as wide as the part, as deep) or a capsule
    Group       group = Group::Trunk;
    std::string from, to;                 // the joints its core runs between (rest); `to` "" = the `from` bone's tail
    std::vector<std::string> bones;      // the bones whose vertices are its flesh; the first carries it
};
struct ChainSpec {
    bool        leg = false;
    Group       group = Group::ArmL;
    std::string part[3];                  // upper, lower, end (upper arm, forearm, hand / thigh, shin, foot)
    std::string joint[3];                 // root, middle, end joint (shoulder, elbow, wrist / hip, knee, ankle)
};
struct BodySpec {
    std::vector<PartSpec>  parts;
    std::vector<ChainSpec> chains;
    std::vector<std::pair<Group, std::string>> ignore;      // a chain's group never tested against that part
    float inside = 0.92f;                                     // the fitted radii's share of the skin's (contact without a gap)
};
bool parse_spec(std::string_view text, BodySpec& out, std::string* why = nullptr);

// A body's mesh at rest, as the fit reads it: positions and each vertex's strongest bone (an index into `bones`).
struct MeshView {
    std::span<const glm::vec3> pos;
    std::span<const uint8_t>   bone;
};
struct Skeleton {                         // the joints the pose is on (the body's own rest joints)
    std::span<const std::string> names;
    std::span<const int>         parents;      // parents before children
    std::span<const glm::vec3>   head, tail;   // rest, model space
};

constexpr int kMaxParts = 24, kMaxChains = 4;
struct Body {
    int   parts = 0;
    Shape rest[kMaxParts]{};             // at rest, model space
    int   bone[kMaxParts]{};             // the joint that carries each
    Group group[kMaxParts]{};
    bool  slab[kMaxParts]{};
    struct Chain {
        bool leg = false; Group group = Group::ArmL;
        int  part[3]{ -1, -1, -1 }, joint[3]{ -1, -1, -1 };
        std::vector<int> below[3];       // joint k and everything under it
        uint32_t ignore = 0;             // bit per part never tested
    } chain[kMaxChains];
    int   chains = 0;
    int   joints = 0;
    std::vector<glm::vec3> rest_head;     // the rest joints the pose is measured from
    bool  ok = false;
};
// Measures each part of `spec` on the mesh(es) and the skeleton. `why` names what is missing.
bool fit_body(const BodySpec& spec, std::span<const MeshView> meshes, const Skeleton& skel, Body& out, std::string* why = nullptr);

// ---- what is around ----
struct World {
    static constexpr int kMax = 12;
    int   n = 0;
    Shape shape[kMax]{};                 // in the pose's model space
    uint8_t touch[kMax]{};               // which may push what: kArms | kLegs | kCarry
    bool  free_feet = false;             // the feet may be moved (seated, lying): standing feet stay where they are
    uint8_t skip_arms = 0;               // arms left alone (1 left, 2 right): a hand on a rifle, on what it carries
    uint8_t settle = 0;                  // arms AT REST (1 left, 2 right): the hand is let down onto what is under it - guard_pose step 3, kSettle*
    glm::vec3 down{0.0f, -1.0f, 0.0f};   // the way things fall, in the pose's space (a lying body's model is tipped back): settle
    float weight = 1.0f;                 // 0 .. 1: how much of the correction is applied (near people 1, far 0)
    float drawn = 1.0f;                  // the height the body is drawn at against the pose's model space (a person's look: the engine
                                         // draws model * scale) - a seated body is set on its seat by it (engine/build_fit.h seat_shift)
    void add(const Shape& s, uint8_t t) { if (n < kMax) { shape[n] = s; touch[n] = t; ++n; } }
};
constexpr uint8_t kArms = 1, kLegs = 2, kCarry = 4;
// A TOP (2026-12-09, the owner: "the arm goes below and up the table very quickly"). A table's, a counter's or a desk's
// top is what hands lie ON: a thin box, and a box sends what is in it out through its NEAREST face - a wrist a
// centimetre over the board's middle went up, a centimetre under it DOWN through the underside; and of a limb's samples
// the deepest one says which way, so one of them a little lower turned the whole forearm round. An arm that rests at
// about the top's height snapped 10 - 15 cm between the two as it breathed. With kTop the shape's u[1] is its up and an
// ARM only ever comes UP out of it, onto its top face - every sample the same way; the lift fades out for what is well
// under the board (a hand in the lap under a table is left alone: kTopFull .. kTopNone under its UNDERSIDE) and over
// its edges. The legs meet it as the plain box it is.
constexpr uint8_t kTop = 8;
constexpr float kTopFull = 0.05f, kTopNone = 0.13f;
// How far the point p (a sample of radius r) is over the top face of a kTop shape (negative: lift it by that along dir).
float top_distance(const Shape& s, glm::vec3 p, float r, glm::vec3& out_dir);
// AT REST THE HANDS LIE ON SOMETHING (World::settle; 2026-12-10, the owner: "people on beach chairs are lying, but some
// have their hands half in the air"). A resting pose's wrists are places made for ONE body - a hand's breadth over the
// soldier's belly, 7 cm over a mattress - and every other body's belly and hips are somewhere else: the guard took a
// hand out of a deeper belly sideways and left it there, and a hand that was over the surface stayed over it. The caller
// gives places a little ABOVE any body and names the arms in `settle`: after the pushes, such an arm's hand comes down
// (World::down) until it lies on what is under it - its own body, the bed. Within kSettleNear over it the whole way;
// the fall fades to nothing at kSettleMost (a hand held up on purpose stays up).
constexpr float kSettleNear = 0.14f, kSettleMost = 0.24f;

// THE CORRECTION EASED IN TIME (2026-12-09). guard_pose is a function of ONE pose, and not a smooth one everywhere: a
// sample that passes the middle of what it is in goes out the other way, the deepest of a limb's samples decides for all
// of them, a nearly straight limb is turned another way than a bent one. Each is right for its pose and a jump between
// two frames - measured on the bar's keeper working over her counter: a drawn wrist moved up to 25 cm in a frame with
// the guard on, 1.6 cm with it off. So what the guard CHANGED - per joint its turn against the pose it was given, and the
// whole body's shift - is eased from frame to frame (`alpha`: the share of the way to this frame's correction, 1 - exp(-dt
// / tau)) and the pose is made again from the eased turns, every bone carried by its parent (rigid). A correction that
// holds is reached exactly; one that flips arrives over a few frames; one that flickers settles between. `e`: one per
// body, kept by the caller; `have` false = a body not seen last frame (the first pose is the guard's own).
struct Eased { std::vector<glm::quat> dq; glm::vec3 shift{0.0f}; bool have = false; };
// R_in / P_in: the pose before guard_pose; R / P: after it (eased in place). parents: before children.
void ease_correction(std::span<const glm::mat3> R_in, std::span<const glm::vec3> P_in, std::span<glm::mat3> R, std::span<glm::vec3> P,
                     std::span<const int> parents, Eased& e, float alpha);

// (what_*: the deepest one - the limb (chain index) and what it was in: a part of the body, or 100 + a World shape)
struct Stats { int tests = 0; float deepest = 0.0f; int moved = 0; int what_limb = -1, what_in = -1; };

// The pose: per joint its model rotation from rest (R) and its position (P), in the space of `body`.
// Both are corrected in place.
void guard_pose(const Body& body, std::span<glm::mat3> R, std::span<glm::vec3> P, const World& world, Stats* stats = nullptr);

// How deep the limbs of a pose are in the body and in what is around, metres (the deepest; tests, logs).
float deepest(const Body& body, std::span<const glm::mat3> R, std::span<const glm::vec3> P, const World& world);

}  // namespace vibe::anim::limb
