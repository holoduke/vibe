#pragma once
// A BUILD'S LIMBS FITTED TO WHAT THE CLIP TOUCHES (2026-12-08, agent "mh2": MetaHuman stage 2; docs/ARCHITECTURE.md
// "MetaHuman people, stage 2"). A pose is made on the canonical skeleton (the soldier's proportions) and put on a
// build's joints by turning each bone as the clip does (player_body.cpp body_push_pose): limbs of another length end
// somewhere else. Where that matters - a foot on the floor, a hand on a grip, a counter, a box - the build's own
// limb is bent to reach the clip's point:
//   feet   the ankle as high over the build's own rest height as the clip's is over the soldier's (legs shorter
//          or longer than his: seated, crouched or kneeling the build's feet sank into the floor or hung over it -
//          the MetaHuman man's legs are 4 cm shorter, the women's thighs 2.5 cm)
//   hands  the wrist where the clip's is, by the animator's weight of a hand held to something (a weapon's grip, a
//          carried thing, a counter): CharacterAnimator::hand_pin
// Two bones, the elbow / knee kept on its side; the end joint keeps its turn, what hangs from it goes along.
// No Vulkan, no engine: tests/test_build_fit.cpp "[buildfit]".
#include <glm/glm.hpp>

#include "anim/arm_swivel.h"
#include "anim/finger_wrap.h"
#include "anim/shoulder_girdle.h"

#include <algorithm>
#include <cstdint>
#include <span>

namespace vibe::build_fit {

struct Limb { int root = -1, mid = -1, end = -1; };

// Bends the limb (R: model rotations from rest, P: model positions - the build's joints) so its end comes `w` of the
// way to `target` (as far as the limb reaches). `below`: the joints under the end (fingers, toes), moved with it.
// Returns how far the end moved.
float reach(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& l, glm::vec3 target, float w, std::span<const int> below);

// The foot's target: the build's ankle (Pb_end) at the height over its own rest height (g_y) that the clip's ankle
// has over the soldier's (clip_y - rest_y); the correction is at most `most` metres (a limb never jumps).
// SEATED (seat 0..1, drawn = the body's drawn height scale; see seat_shift): the clip's height over the soldier's is a
// place in the world - the floor, a stool's ring - so it is divided by the drawn scale, and the leg may move further
// (the whole body was lifted onto the seat: up to 25 cm).
inline glm::vec3 foot_target(glm::vec3 Pb_end, float g_y, float clip_y, float rest_y, float most = 0.08f, float drawn = 1.0f, float seat = 0.0f) {
    const float k = 1.0f + seat * (1.0f / std::max(drawn, 0.5f) - 1.0f);
    const float e = (g_y + (clip_y - rest_y) * k) - Pb_end.y;
    most += seat * 0.17f;
    return glm::vec3(Pb_end.x, Pb_end.y + glm::clamp(e, -most, most), Pb_end.z);
}

// A HELD HAND IS THE LAST WORD (2026-12-09; the owner: "the hand is not holding the gun properly anymore"). Whatever a
// later step did to the pose (the human joint ranges: anim/joint_limits.h - a wrist eased into its range, an elbow, a
// chest), a hand that is held to something goes back to where the hold put it: the wrist to `wrist` (the arm bent to it,
// as reach), the hand turned back to `turn`, what hangs from it (the fingers) carried rigidly with it. `w` 0..1: how
// much it is held. The weapon / the wheel / the counter is where it is; the hand follows it, not the other way round.
// Returns how far the wrist was moved back (m).
float hold(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& arm, glm::vec3 wrist, const glm::mat3& turn, float w, std::span<const int> below);

// THE ELBOW WHERE THE FOREARM LINES UP WITH A HELD HAND, AS DRAWN (2026-12-10, agent "guns2"; the owner: "The wrist for the
// machine gun is still wrong. Too much bent"). A held hand is where the hold put it and turned as the grip turns it; what is
// left to a body is where its elbow goes round the shoulder-wrist line. The animator puts it where the forearm is most
// nearly along the hand (anim/arm_swivel.h inline_pole) on the canonical arm; a build's own arm - other lengths from another
// shoulder - is bent to the same wrist by `reach`, its elbow kept on that side, and the wrist came out 20 - 30 degrees more
// bent than the soldier's. Here the whole arm is turned about its shoulder-wrist line (the wrist stays, the hand is not
// touched) to the same rule on the body's own joints: `hand` is the hand's long axis (wrist -> knuckles, model space),
// `top` how high over the shoulder joint the elbow may go (m), `w` how much. Returns the turn (radians).
// AN ARM A PERSON HAS (the owner, same day: the support arm "weirdly twisted, like an impossible rotation of the arm"): the
// elbow's place is chosen with the forearm's pronation and the upper arm's twist inside a person's ranges
// (anim/arm_swivel.h arm_pole / arm_twist) - ArmFrame is what that needs: the hand's long axis and palm normal (model space),
// the side (-1 left, +1 right), the chest's rotation from rest and the upper arm's direction at rest (this body's).
struct ArmFrame { glm::vec3 hand_a{0.0f}, hand_n{0.0f}; float side = 1.0f; glm::mat3 chest{1.0f}; glm::vec3 a0{0.0f, -1.0f, 0.0f}; };
float inline_elbow(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& arm, const ArmFrame& fr, float top, float w);
// ... and then the two bones are TURNED ABOUT THEMSELVES as that arm has them: the upper arm so that the elbow's hinge lies
// in the arm's plane (shoulder, elbow, wrist - where they are), the forearm the hinge's plus half of the hand's turn about
// it (the other half is the wrist's). Before, the bones' rolls were whatever the fits' smallest turns and the turn about
// the shoulder-wrist line left: skin twisted where no arm twists. a0, f0: the upper arm's and the forearm's directions at
// rest (this body's); nothing moves, the hand is not touched. Returns the larger turn (radians).
float settle_arm(std::span<glm::mat3> R, std::span<const glm::vec3> P, const Limb& arm, glm::vec3 a0, glm::vec3 f0, float w);

// THE SUPPORT FINGERS ON THE FORE-END, AS DRAWN (2026-12-10, agent "grip4"; the owner: "fix the grip"). The animator
// closes the fingers round the fore-end on the canonical skeleton's fingers; a build's own (a MetaHuman's longer
// fingers, another palm) carried by the same turns ended up to 2 cm INSIDE the gun on the hero. Here, on the build's own
// joints and after every other step, each finger is closed again by the animator's rule (anim/finger_wrap.h: one curl
// per finger, its bends in the shares `share`, until its tip or a joint touches the cylinder `cyl`) from the bends it has:
// opened when it is in the gun, closed when it stands off. fingers[f][3]: the joints (index, middle, ring, pinky; -1
// absent); tip[f]: the last bone, joint to tip, rest axes (this build's length); bend: the joints' bend axis (rest axes:
// the finger joints' frames are the hand's at rest); `w` how much. Returns the largest change of curl.
struct Wrap { anim::wrap::Cyl cyl; glm::vec3 share{1.0f}; float w = 0.0f; };
float wrap_fingers(std::span<glm::mat3> R, std::span<glm::vec3> P, std::span<const glm::vec3> g, std::span<const int> parent,
                   const int (&fingers)[4][3], const glm::vec3 (&tip)[4], glm::vec3 bend, const Wrap& wr);

// THE SLEEVE IN THE PLAYER'S OWN VIEW (2026-12-10, agent "grip4"; the owner: "fix the grip and sleeve" - the hero's
// sweater sleeve, seen from just behind it, filled the lower left of the picture and the hand showed as a bit of skin at
// its end). cuff_radius: how thick a body's forearm is near the wrist - of the vertices whose strongest bone is the
// forearm (`bone[i] == fore`), those in the last 40 % of the way from the elbow to the wrist, the 90th percentile of
// their distance from that line (model units; 0 when there are too few). A bare forearm is about 3 cm, a sleeve more.
float cuff_radius(std::span<const glm::vec3> pos, std::span<const uint8_t> bone, int fore, glm::vec3 elbow, glm::vec3 wrist);
// The trim: a palette row (three rows of a 3x4 matrix, rest -> model) made thinner about the line through c along d by k
// (0..1; along the line nothing changes) - the forearm's rows, so a sleeve's thickness comes down to a forearm's while the
// hand, on rows of its own, keeps its size.
void thin_row(glm::vec4* row3, glm::vec3 c, glm::vec3 d, float k);

// SEATED (2026-12-08, the skeleton audit: docs/ARCHITECTURE.md "Seated bodies"). A seat holds the buttocks, not the feet.
// The pose's hips (clip_hips, model space) are where the seat is; the body is drawn at `drawn` times its size about the
// model's origin, and a build's hips stand at their own height (build_hips: shorter legs put them lower - right
// standing, wrong on a seat). The whole build is moved by this so that its DRAWN hips are on the seat: `seat` 0..1 is
// how far the pose is on a seat (the engine knows: the seat pose, a seated loop, sitting down / getting up).
// Carried instead (until this rule), a MetaHuman with hips 5 - 8.5 cm under the soldier's sat 7 - 14 cm deep in the seat
// and a small one (drawn 0.88) another 5 - 12 cm. fit_pose then puts the feet back on the floor.
inline glm::vec3 seat_shift(glm::vec3 clip_hips, glm::vec3 build_hips, float drawn, float seat) {
    return (clip_hips / std::max(drawn, 0.5f) - build_hips) * std::clamp(seat, 0.0f, 1.0f);
}

// A FREE ARM ROUND THE BODY'S OWN TRUNK (2026-12-08, the skeleton audit: "forearms in the bellies"). The clips' arm
// paths were made round the soldier's trunk; on a wider or deeper trunk the same path runs through the flesh, and the
// limb guard had to push it all out afterwards. Here an arm that is NOT held to anything (hand_w 0) is swung out
// first: the elbow, then the wrist, as far outside the build's trunk - in the trunk's own measure, 1 on its side - as
// the clip's is outside the soldier's. Out only (a slimmer body keeps the clip's arms), only near the trunk, at most
// 8 cm a joint, smooth in everything; the upper arm turns about the shoulder, the forearm about the elbow.
struct Trunk {                         // a body's trunk at rest against its own Spine joint (rest axes: x right, y up, z)
    glm::vec3 c[3]{};                  // pelvis, belly, chest: each slab's middle minus the Spine joint
    float a[3]{}, b[3]{};              // their half widths (x) and half depths (z)
    float y_chest = 0.2f;              // the Spine2 joint's height over the Spine joint (belly below, chest above)
    float y_top = 0.45f, y_low = -0.3f;// the Neck joint's and the hips' underside: outside these the trunk is not beside the arm
    float arm_r = 0.04f;               // half a forearm's thickness
    bool ok = false;
};
// (from the limb guard's three trunk slabs of a body at rest - middles, half widths, half depths - and its joints)
inline Trunk trunk_of(const glm::vec3 c[3], const float half_w[3], const float half_d[3], glm::vec3 hips, glm::vec3 spine, glm::vec3 spine2, glm::vec3 neck) {
    Trunk t;
    for (int i = 0; i < 3; ++i) { t.c[i] = c[i] - spine; t.a[i] = half_w[i]; t.b[i] = half_d[i]; }
    t.y_chest = spine2.y - spine.y; t.y_top = neck.y - spine.y; t.y_low = hips.y - spine.y - 0.12f;
    t.ok = half_w[1] > 0.02f && half_d[1] > 0.02f && half_w[2] > 0.02f && half_d[2] > 0.02f && half_w[0] > 0.02f && half_d[0] > 0.02f;
    return t;
}
// How far outside the trunk the point q is (q minus the Spine joint, rest axes): 1 on its side, 2 as far out again.
float trunk_rho(const Trunk& t, glm::vec3 q);
// Where the build's joint (q_own) goes so that it is as far outside its trunk as the clip's (q_clip) is outside the soldier's.
glm::vec3 clear_target(const Trunk& clip, const Trunk& own, glm::vec3 q_clip, glm::vec3 q_own, float most = 0.08f);

// The whole pose: both legs to their feet's targets, both arms to the clip's wrists by hand_w[side] (0 = free).
// R, Pb: the build's pose (in place); P, rest: the clip's joints and the soldier's at rest; g: the build's at rest.
// legs / arms: {hip, knee, ankle} / {shoulder, elbow, wrist}; below[0..1] the joints under the ankles, [2..3] under
// the wrists. Returns the largest move (m).
// drawn, seat: see seat_shift - seated, the feet's and the held hands' places are the world's (divided by the drawn scale).
struct Limbs {
    Limb legs[2], arms[2]; std::span<const int> below[4];
    // A HELD HAND BEYOND THIS BODY'S ARM (2026-12-10, agent "grip3": the hero's support hand stopped 7 - 12 cm short of the
    // fore-end at the low ready): the collarbone (clav: the Left/RightShoulder joint; below_clav every joint under it)
    // turns toward the grip, up to clav_most radians, before the arm is bent to it - as the animator does on the soldier.
    int clav[2] = { -1, -1 }; std::span<const int> below_clav[2];
    float clav_most = 0.50f;
    // ... never DOWN past clav_floor[side] (radians: the collarbone's elevation, root -> shoulder joint, model y up; 2026-12-10,
    // agent "shoulder": the low ready's grips lie under the shoulder and the turn sank it out from under the clothes -
    // anim/shoulder_girdle.h). The caller sets it from the animator's pose before its reach (AnimDebug::clav_e0) less kMaxDrop.
    float clav_floor[2] = { anim::girdle::kNoFloor, anim::girdle::kNoFloor };
    int spine = -1, chest = -1;                                  // the Spine and Spine2 joints, and the two trunks (the clip's body, this one):
    const Trunk *trunk_clip = nullptr, *trunk_own = nullptr;     // a free arm is kept round this body's own trunk (nullptr: not)
};
// The collarbone of arm `s` turned so its shoulder joint comes toward `target` when the arm alone is too short for it
// (Limbs::clav; nothing when it reaches). Returns how far the shoulder joint moved.
float clav_reach(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limbs& L, int s, glm::vec3 target);
float fit_pose(std::span<glm::mat3> R, std::span<glm::vec3> Pb, std::span<const glm::vec3> P, std::span<const glm::vec3> rest,
               std::span<const glm::vec3> g, const Limbs& L, const float hand_w[2], float drawn = 1.0f, float seat = 0.0f);

}  // namespace vibe::build_fit
