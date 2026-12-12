#pragma once
// One character's animation: controller state in, pose out.
//
//   CharacterAnimationInput (const)  ->  CharacterAnimator::update  ->  model-space joint matrices
//
// The animator never writes to the controller and has no pointer to it: position, velocity,
// collisions, jumps, aim and fire timing are decided elsewhere and arrive here as numbers.
// For another player they are the interpolated network state; the code path is the same.
//
// Order of evaluation (later steps see the earlier ones' result; IK is last so nothing fights it):
//   1  movement mode from the controller (ground / air / swim)
//   2  lower body: motion matching on the ground, the airborne model in the air
//   3  clip sampling, mirroring, inertialisation of any change of source
//   4  pelvis: crouch depth, landing dip, lean
//   5  orientation warp: legs toward the travel direction, chest stays on the aim
//   6  upper body: the aim pose grid (aim_grid.h; a shouldered rifle, +-60 degrees), the rest of the aim spread over
//      spine / neck / head, recoil
//   7  feet: stride warp, ground height, world locks, pelvis compensation, two-bone fit
//   8  weapon frame (from gameplay aim), reload / equip offsets, both arms fitted to the grips, fingers
// On top of whatever made the pose - locomotion, an action clip, the seat - come the LIFE LAYERS
// (life_layers.cpp; docs/animation/actions.md "Life layers"), always in this order:
//   a  the person's own posture (PersonStyle: constant offsets)           additive
//   b  a clip over part of the body (layer_clip + LayerMask)               override, masked
//   c  breathing, the weight from one side to the other                    additive, own clocks
//   d  a gesture or a fidget (a hand to the head, a look at the wrist)     override, one arm
//   e  the look: head, neck, chest and eyes to what is worth one           within limits
// and only then what fits the body to the world (feet, the seat's hips, hands on a weapon).
#include "anim/airborne.h"
#include "anim/finger_wrap.h"
#include "anim/inertializer.h"
#include "anim/motion_matcher.h"
#include "anim/person_style.h"
#include "anim/posture.h"
#include "anim/runtime.h"
#include "anim/seat_extras.h"
#include "game/physics.h"

#include <memory>
#include <span>

namespace vibe::anim {

// Everything characters share: the runtime (skeleton + clips), the motion database, joint lookups.
struct AnimationSet {
    std::unique_ptr<IAnimationRuntime> runtime;
    MotionDatabase                     db;
    struct Hand {
        int       finger[4][3], thumb[3];     // index, middle, ring, pinky; -1 if absent
        glm::vec3 a0{0.0f}, n0{0.0f}, b0{0.0f};  // at rest: wrist -> knuckles, out of the palm, a0 x n0
        float     palm = 0.08f;               // wrist to knuckles, metres
        float     index_side = 1.0f;          // +1 / -1: the turn about n0 that takes a finger towards the index finger's side
        glm::vec3 tip[4]{};                   // each finger's last bone, its joint to the tip (rest axes; rest_tail)
        bool      ok = false;
    };
    Hand   hand[2]{};                    // left, right
    // The face, if the skeleton has one (Jaw, Left/RightEye, ...UpperLid, ...LowerLid, ...Brow, all
    // on the head; the lids turn about the eye's centre). -1 = absent; `ok` = eyes and upper lids.
    struct Face {
        int  jaw = -1, eye[2] = { -1, -1 }, lid_up[2] = { -1, -1 }, lid_lo[2] = { -1, -1 }, brow[2] = { -1, -1 };
        bool ok = false;
    };
    Face   face{};
    float  stand_hips = 1.0f;            // hips height of the standing idle, metres
    // A weight a joint for every LayerMask (life_layers.cpp build_layer_masks).
    std::vector<float> mask[int(LayerMask::Count)];
    size_t asset_bytes = 0;

    bool load(const char* path, std::string* why = nullptr);
    bool init(const AnimAsset& asset, std::string* why = nullptr);
    void build_masks();
    bool ok() const { return runtime != nullptr && db.ok(); }
};

enum class HeldItem : uint8_t { None, Rifle, Tablet, Torch };

// ONE HAND'S FINGERS ON WHAT IT HOLDS (docs/animation/hands.md). Every finger has its own bend:
// a hand whose four fingers all bend alike is a mitten.
//   curl[finger][joint]: radians each joint is bent towards the palm - index, middle, ring,
//                        pinky; knuckle, middle joint, tip
//   spread[finger]:      radians the finger is fanned away from the middle finger's line
//                        (the middle finger's own: towards the index)
//   thumb:               [0] swung across the palm, [1] bent at its base, [2] at its outer joints
struct HandPose {
    float curl[4][3];
    float spread[4];
    float thumb[3];
};

// Where the hands go on what is carried, in view space (x right, y up, z toward the viewer),
// and how it kicks and reloads. Gameplay aim places the view frame; the hands follow it.
struct WeaponDef {
    // grip_r: the trigger hand's palm centre. grip_l: the middle of the fore-end's UNDERSIDE where the support hand holds
    // it, fore_r its half thickness there (both measured from the drawn model: props.cpp load_gun). fore_r 0: grip_l is
    // the support palm's own place (as before 2026-12-10). grip_l.z -0.47 (was -0.43; the owner, 2026-12-10: "fix the grip hand
    // position as well" - the support hand toward the front of the fore-end, where a person holds it).
    glm::vec3 grip_r{0.165f, -0.300f, -0.120f}, grip_l{0.178f, -0.243f, -0.470f};
    float     fore_r = 0.022f;
    glm::vec3 r_fingers{-0.10f, 0.25f, -1.0f}, r_palm{-1.0f, 0.0f, 0.10f};          // direction of the fingers, palm normal
    // THE SUPPORT HAND ROUND THE FORE-END (2026-12-10, agent "grip3"; the owner: "the hand is not holding the gun
    // properly"): the palm against the fore-end's lower near (left) side, facing its axis (l_palm: from the palm to the
    // axis), the hand pointing forward along the gun and across under it (l_fingers), so the fingers wrap round the far
    // side and the thumb lies along the near one. Was (0.95, 0.20, -0.35) / (0.05, 1.0, 0.15): straight across, palm up,
    // its centre under a 4.5 cm gun - the heel and the open palm stood out to the left, facing the player's eye.
    // (2026-12-10, grip5: both turned 0.4 rad about the bore, the hand a little more under the fore-end, from (0.70, -0.50,
    //  -0.50) / (0.62, 0.78, 0.06): the fingers pointed 30 degrees down and the forearm rose into them - a 63 degree wrist)
    glm::vec3 l_fingers{0.84f, -0.19f, -0.50f}, l_palm{0.27f, 0.96f, 0.06f};
    // (2026-12-10, grip5) the support elbow turned round the shoulder-wrist line toward where the forearm is in line with
    // the hand (anim/arm_swivel.h; l_inline 0..1 how far, 0 = the old fixed pole), never higher than l_elbow_top over the
    // shoulder joint (m)
    float     l_inline = 1.0f, l_elbow_top = 0.0f;
    // (2026-12-10, agent "guns2"; the owner: "The wrist for the machine gun is still wrong. Too much bent") THE HANDS TAKE THE
    // FOREARM'S LINE as far as a grip lets a hand turn (character_animator.cpp arms rifle_hand): the support hand goes round
    // the fore-end (l_roll, radians either way from l_palm) and points more along it or more across (its long axis
    // l_along_min .. l_along_max radians from the bore toward the muzzle; l_follow 0..1 how much of it, 0: as before); the
    // trigger hand turns on the pistol grip about its palm's normal (r_follow radians at most). The trigger elbow goes
    // round like the support one (r_inline, r_elbow_top).
    float     l_follow = 1.0f, l_roll = 0.75f, l_along_min = 0.70f, l_along_max = 1.60f;
    float     l_roll_twist = 1.4f;           // radians the support hand goes round the fore-end further when the forearm's pronation would be outside a person's range (anim/arm_swivel.h)
    float     r_follow = 0.35f, r_inline = 1.0f, r_elbow_top = 0.0f;
    float     fp_follow = 1.0f;              // in the own view the hands turn on their grips this much of what they would (the shoulder does the rest; the hand keeps its look)
    float     fp_elbow_under = 0.66f;        // the support elbow in the own view: under the eye's line by at least this much of its distance out (0.5625 is the picture's lower edge at 90 degrees across 16:9)
    float     fp_pron_l = -50.0f, fp_pron_r = -10.0f;      // degrees: the forearms' pronation the own view's shoulder rule gives the support and the trigger arm (anim/arm_swivel.h arm_twist)
    float     fp_shoulder_move = 0.30f;      // m: in the own view a rifle hand's shoulder joint may go this far to where the forearm lines up with the hand (0: not)
    // (2026-12-10, agent "guns3": aimed through the sight - the owner's "under 25 degrees" - the support wrist was 24 - 30 on the
    //  cast: the elbow held under a picture that is narrower then. Aimed the picture's lower edge is fp_aim_view of its distance
    //  at the ready (world_render.cpp: the aimed view is 0.72 of the view's height), the support forearm turns further and the
    //  shoulder joint may go further; blended by the own view's aim weight, ads.)
    float     fp_aim_view = 0.72f, fp_pron_l_aimed = -55.0f, fp_shoulder_move_aimed = 0.40f;
    float     finger_r = 0.011f;     // half a finger's thickness: the support fingers close until they are this far off the fore-end
    // (2026-12-10, grip4) how the support fingers curl round it: the knuckle, middle and last joint's bends per unit of the one
    // curl that closes each finger until it touches (anim/finger_wrap.h; radians)
    glm::vec3 wrap_share{1.10f, 1.00f, 0.50f};
    float     wrap_across = 1.05f, wrap_fan = 0.42f;      // radians: the support fingers point this far off the bore, turned at the knuckles by at most wrap_fan when the hand lies more along it (character_animator.cpp arms)
    // The right hand on a pistol grip: three fingers wrapped, tighter towards the little finger
    // (it has the least to go round); the index finger laid on the trigger, hardly bent; the
    // thumb round the other side, pointing forward.
    HandPose  pose_r{ { { 0.30f, 0.62f, 0.30f }, { 1.02f, 1.32f, 0.80f }, { 1.10f, 1.38f, 0.85f }, { 1.18f, 1.42f, 0.88f } },
                      { 0.10f, 0.0f, 0.03f, 0.07f }, { 0.85f, 0.30f, 0.45f } };
    // The left hand under the fore-end: the palm carries it, the fingers come up round its far
    // side, a little fanned along it; the thumb lies along the near side.
    // (2026-12-10: the fingers less fanned - 0.13 / 0.02 / 0.07 / 0.16 read as a spread, open hand on a bare hand - and
    //  the thumb's first bone then laid along the fore-end toward the muzzle: l_thumb, character_animator.cpp arms)
    HandPose  pose_l{ { { 0.50f, 1.20f, 0.70f }, { 0.58f, 1.28f, 0.78f }, { 0.64f, 1.30f, 0.80f }, { 0.72f, 1.34f, 0.84f } },
                      { 0.05f, 0.0f, 0.03f, 0.07f }, { 0.22f, 0.10f, 0.22f } };
    glm::vec3 l_thumb{0.10f, 0.35f, -1.0f};                // the support hand's thumb: along the fore-end's near (left) side toward the muzzle, in toward it and up over its shoulder - a clamp, not a thumb laid alongside (weapon frame; 0.08, 0.10 until 2026-12-10, guns3: "not really having a strong grip")
    glm::vec3 muzzle{0.18f, -0.18f, -0.72f};
    glm::vec3 butt{0.172f, -0.175f, 0.03f};                // the end of the stock (weapon frame)
    glm::vec3 shoulder_offset{-0.035f, 0.020f, -0.07f};    // where the butt sits from the right shoulder joint (aim frame: +x right, -z forward)
    // (2026-12-10, agent "kit") 1: a long gun, its butt in the shoulder. 0: a pistol held out in two hands - the shouldered
    // pose turns no collarbone to the "butt" (the slide's rear), cants no head to a stock, leans the chest half as much
    float     stock = 1.0f;
    float     recoil_stroke = 0.05f;     // metres the weapon comes back
    float     recoil_duration = 0.14f;
    float     recoil_pitch = 0.035f;     // radians the muzzle climbs
    float     reload_time = 1.5f;        // seconds
    glm::vec3 reload_hand{0.10f, -0.42f, -0.16f};      // where the support hand fetches the magazine
    // At the ready (not aiming) the weapon points where the view does, like the aimed one: only
    // lower. Seen from outside the butt comes down from the shoulder to the ribs; in the player's
    // own view it sits lower and a little canted. (ready_pitch / ready_yaw let the muzzle hang
    // while nothing is fired; 0 = it never does. It read as a weapon pointing the wrong way.)
    glm::vec3 ready_shift{0.015f, -0.135f, 0.015f};     // aim frame, added to shoulder_offset
    float     ready_pitch = 0.0f, ready_yaw = 0.0f;     // radians: muzzle down, and to the left
    glm::vec3 ready_shift_fp{0.015f, 0.070f, 0.020f};       // (2026-12-10, grip4: 0.050 -> 0.070, the support hand higher in the picture; was -0.045: the owner, "head slightly to the left, the gun more to the right"; before that 0.020, -0.045, 0.030: only the barrel's end showed in the corner)
    float     ready_pitch_fp = 0.0f, ready_yaw_fp = 0.0f, ready_roll_fp = -0.07f;
    // Aiming, in the player's own view only: the weapon comes to the middle of the screen, its
    // sights under the crosshair. Nobody else sees this: for them it is in the shoulder.
    // (LR-9: brings its holo sight, at (0.162, -0.119) in the weapon frame, onto the crosshair.)
    glm::vec3 ads_shift_fp{-0.162f, 0.119f, -0.120f};
    // THROUGH THE SIGHT, seen from outside (third person, aiming at a known point: CharacterAnimator
    // ::arms): the rear sight's place in the weapon frame (the line of sight runs along -z through
    // it) and how far behind it the eye is held. The engine sets it from the drawn gun's lens.
    glm::vec3 sight{0.162f, -0.119f, -0.15f};
    float     eye_relief = 0.07f;
    glm::vec3 shoulder_pocket{-0.08f, 0.03f, -0.06f};    // where the butt sits from the right shoulder joint, aimed (aim frame: just inside it, in front, up toward the collarbone - the head stays upright)
    float     hip_fire_hold = 0.7f;     // seconds a weapon fired from the hip stays level before it sinks again
    // CARRIED (CharacterAnimationInput::carry; seen from outside): not aimed at all - the rifle
    // held across the body at the low ready, as a soldier runs with it. About the butt: the muzzle
    // turned to the left and down, the weapon canted; the butt comes off the shoulder to the
    // right of the belly. Independent of where the head looks (the view's pitch is not followed).
    float     carry_yaw = 0.62f, carry_pitch = -0.58f, carry_roll = 0.35f;   // radians: left, down (-), cant
    glm::vec3 carry_shift{-0.03f, -0.30f, -0.10f};      // aim frame, added to shoulder_offset (+x right, +y up, -z forward)
    glm::vec3 tablet_centre{0.155f, -0.165f, -0.40f};   // the tablet in the weapon frame (as drawn)
    // the tablet hand's thumb turned about the hand's long axis (radians; + away from the palm side, under the tablet) and bent in
    // (2026-12-10, guns3: it stood 3.5 cm up through the screen - "fingertip blobs on its screen with no hand"; test "[tablet]")
    float     tablet_thumb = 1.1f, tablet_thumb_bend = 0.0f;      // (test [tablet]: with tablet_roll -0.45, 1.0 and up keeps every joint and tip under the screen; 0 stood 2.3 cm through it)
    float     tablet_roll = -0.45f;   // radians the tablet hand is turned about its long axis: its forearm's pronation -80, in a person's range (guns3: -104 measured with 0, palm straight up)
    glm::vec3 tablet_chest{0.10f, -0.20f, -0.30f};      // ... and from the neck joint when seen from outside (model axes)
};
const WeaponDef& default_rifle();

struct AnimTuning {
    MatcherParams  matcher;
    AirborneParams air;
    physics::MoveParams move;            // the controller's movement model (set from game::kPlayerMove)
    float inertial_halflife = 0.085f;    // seconds; shorter = snappier, more visible changes
    bool  predict_slow_push = true;      // the prediction has the controller's slow-pace push (trajectory.h TrajectoryInput::slow_push)
    float min_rate = 0.75f, max_rate = 1.5f;           // playback rate fitted to the real speed
    float min_stride = 0.7f, max_stride = 4.5f;        // then stride length
    float stride_reach = 0.72f;                        // a striding foot goes this share of the leg's length from the hip at most
    float stride_leg = 0.90f;                          // ... and is lifted off the ground where the leg would be longer than this share
    float stride_drop = 0.04f, max_stride_drop = 0.10f;// metres the hips come down per unit of extra stride, and at most
    float max_orient_warp = 1.45f;       // radians the legs may turn away from the capture's travel direction
    float max_hips_warp = 1.05f;         // radians of it the hips and legs take (60 degrees: a human twist under the chest); the feet step the rest (2026-12-02)
    float strafe_run_speed = 2.0f;       // (3.2 until 2026-12-02, when the sideways gallops left the capture: its sidestep tops out at 1.2; was 5.5 with the old 8 m/s run) m/s: faster than this sideways, the legs run forward turned to the side (no sidestep)
    float lean_strength = 1.0f;          // 0 = none
    float accel_lean = 0.012f;           // radians per m/s^2 (turning at speed is an acceleration too)
    float speed_lean = 0.010f;           // radians per m/s, into the direction of travel
    float turn_lean_ahead = 0.020f;      // radians per m/s^2 of the sideways acceleration the input's future (has_future) has over its first third of a second: the lean into a turn begins before it
    float turn_lean_mix = 0.6f;          // ... that share of the lean's sideways part is the coming turn's, the rest the acceleration now
    float max_lean = 0.22f;
    float flinch = 0.22f;                // radians the torso gives under an ordinary hit (0 = none)
    // The face (seen from outside, full detail only). The three *_hold values are for looking at
    // it: they force the lids shut / the jaw open / the eyes to a side, whatever else is going on.
    float face = 1.0f;                   // 0 = a still face
    float blink_hold = 0.0f, jaw_hold = 0.0f, eyes_hold = 0.0f;
    float idle_look = 1.0f;              // not aiming: the head looks about, at others, or nowhere for a while (0 = never)
    float idle_sway = 1.0f;              // standing, not aiming: breathing and a shift of weight now and then (0 = none)
    // How far a look may turn the head from the way the chest faces (radians; the eyes do the
    // rest), what is added by the look included to what the clip already has.
    float look_yaw_max = 1.05f, look_pitch_up = 0.45f, look_pitch_down = 0.60f;
    // HOW the head gets there (2026-12-08, agent "anim2": "no snapping or whipping necks"): a head turns at most
    // look_speed_max radians a second (200 deg/s; busy - an aim, a shot - look_speed_busy) and speeds up by at most
    // look_accel_max rad/s^2 (no jerk at the start of a turn; braking is the spring's). The eyes are there first
    // (face_layer). Beyond look_chest_from radians the chest takes look_chest_share of the rest of a turn.
    float look_speed_max = 3.5f, look_speed_busy = 7.0f, look_accel_max = 30.0f;
    float look_chest_from = 0.55f, look_chest_share = 0.35f;
    float layer_halflife = 0.16f;        // seconds: a clip over part of the body comes and goes this fast
    float lod_halflife = 0.12f;          // seconds: a change of the level of detail (feet, fingers, life layers on or off) is carried over this fast
    float head_to_sights = 1.0f;         // seen from outside: the head leans to the stock (0 = stays upright)
    float aim_data = 1.0f;               // (2026-12-11) how much of the captured aim's upper body is taken when aiming a long gun (0 = the built pose only; needs lafan_aim_stand)
    float aim_blade = 0.3f;              // (2026-12-11) share of the captured aim's blade (the chest turned against the gun) that is kept
    // (2026-12-12, agent "aimgrid") THE AIM POSE GRID (anim/aim_grid.h; docs/animation/aim_grid.md): how much of the authored
    // nine-way upper-body poses a shouldered rifle aim takes, seen from outside (in.sight_aim) - within +-60 degrees of pitch
    // and yaw it takes the place of the procedural spread below (spine_pitch_share, spine_aim_weights, the neck's and head's
    // shares); beyond, the procedural spread does the rest. 0 = the procedural spread alone (as before).
    float aim_grid = 1.0f;
    float chest_keep = 0.35f;            // share of the torso's lean away from its rest place that is kept (1 = all of it)
    // POSTURE SEEN FROM OUTSIDE (2026-12-02, posture.h; everybody but the player's own first-person body):
    //   the trunk's lean follows the pace (trunk_lean), not the take - the clip's slow lean is moved onto it,
    //   its step-to-step rocking kept; the head is steadied (head_steady of its fast swing taken out while
    //   moving); with a rifle in both hands the chest's twist from the facing is damped (carry_twist_damp) and
    //   the rifle hanging at the ready or carried low takes the chest's swing (rifle_follow; aimed or fired: none).
    bool  posture_tp = true;
    TrunkLean trunk_lean{};
    float head_steady = 0.65f, head_steady_tau = 0.25f;
    float counter_rotation = 0.4f;       // at a run (from 1.5 m/s, fully at 3) the chest turns against the hips' swing by this share of it (0 = off; a take that already counters is left)
    float carry_twist_damp = 0.55f;
    float rifle_follow = 0.8f, chest_swing_tau = 0.35f;
    float spine_pitch_share = 0.30f;     // share of the aim pitch taken by the spine (third person)
    float spine_pitch_share_fp = 0.10f;  // ... when seen from the character's own eyes
    float spine_aim_weights[3] = { 0.20f, 0.35f, 0.45f };   // how the aim's pitch (that share) and yaw are spread: lower spine, chest, upper chest
    float aim_pitch_down = 1.22f, aim_pitch_up = 1.40f;     // radians the body follows the aim (-70 .. +80 degrees)
    float aim_yaw_max = 1.6f;            // radians the chest twists from the hips at most
    float sight_halflife = 0.07f;        // seconds: the rifle comes up to the eye (and goes down to the hip) - a critically damped spring, settled in about 0.2 s
    float foot_ik_weight = 1.0f;
    float foot_lock_max_speed = 20.0f;   // m/s: above it feet are never held (was 4: at a walk and a sprint a planted foot slid 9 - 11 % of the speed; held, 0 %)
    float foot_lock_break_fast = 0.10f;  // metres a held foot may lag at 5.5 m/s and more (foot_lock_break below 2.5; between: in proportion) - a long hold at speed snapped the knee on release
    float foot_lock_max_accel = 1000.0f; // m/s^2: a hard start or stop lets go at once (2026-12-01: was 30 - the planted foot slid 2 - 3.6 m/s through a reversal; now held, and a recovery step when it falls too far behind)
    float foot_lock_break = 0.22f;       // metres a held foot may lag before it is let go
    float lock_reach = 0.65f;            // share of the leg's length a held foot may be from its hip (across the ground) before it is let go (0 = no limit)
    float pivot_step_min = 0.06f;        // metres: recover_step_min through such a pivot
    float pivot_warp_rate = 9.0f;
    float pivot_break = 0.45f, pivot_accel = 8.0f;    // metres a planted foot is held while the body accelerates harder than pivot_accel m/s^2 (fully at twice it): the plant of a change of direction
    bool  touchdown = true;              // a foot taken hold of is held where it was drawn the frame before, not where the pose has it now (round 3, 2026-12-02)
    float touchdown_share = 0.15f;        // ... by at most this share of what a held foot may lag at that pace (foot_lock_break .. _fast)
    bool  reach_keep = true;             // a foot not held is kept within lock_reach of its hip (below 5 m/s; and in a recovery step)
    float foot_release_halflife = 0.09f; // seconds: a foot let go eases back to where the pose has it
    // SOFT LEGS (2026-12-12, "gait2"; vibe_animgait motion): the legs' IK eases off over the last leg_soft share of the leg's
    // length instead of stopping dead at 0.998 of it. A held foot falls behind the pose's in the push-off (the capture's ankle
    // rolls forward over the toes while its contact still says "down"); the leg was driven to the stop, straight, for the
    // whole of it, and when the hold let go the knee caught up with the capture's bend at once - 17 - 19 degrees in one frame
    // at every step of a walk since the cook straightened the knees (c23fe74c), 30 at a sprint. 0.02 (LaFAN cook v2, the
    // largest change of a joint's turn between frames): walk 18.8 -> 11.6, run 18 -> 10.1, a start and stop 22 -> 10.9, the
    // slope 16.6 -> 10.3 degrees; the feet slide no more; the carrying knee 2 degrees more bent on average (16.3 -> 18.4 at
    // the walk - 0.03 halves the pops further but gives 4). 0: the old dead stop.
    float leg_soft = 0.02f;
    float recover_step_min = 0.20f;      // metres: a held foot let go further than this from its place steps there (lifted), not slides
    float recover_step_time = 0.16f;     // seconds such a step takes (at least; and no faster than recover_step_speed)
    float recover_step_speed = 3.0f;     // m/s a recovery step covers its way at most on average (a 0.5 m step in 0.16 s bent the knee at 44 rad/s)
    float lock_max_warp_rate = 6.0f;     // rad/s (through a pivot - pivot_accel - up to pivot_warp_rate: at 6 a strafe flip at a run let both feet go and skated 1.1 m/s; 9 everywhere snapped a steady diagonal sprint's knee, 46 rad/s): the orientation warp swinging the legs faster than this lets a held foot go (2 until the recovery step)
    float foot_ground_range = 0.40f;     // metres up / down a foot follows the ground
    float land_dip = 0.022f;             // metres of pelvis dip per m/s of impact
    float max_land_dip = 0.14f;          // (0.28 while the feet went down with the hips - into the ground; the knees take it now)
    // TURN IN PLACE (2026-12-01): standing, the hips and legs stay where they face in the world while
    // the facing turns (the spine takes the twist); past turn_start - or a smaller twist held still
    // for a moment - they turn after it at turn_rate, and the feet STEP round (each held foot that
    // has fallen step_trigger behind its place is lifted over step_time, one foot at a time).
    bool  turn_in_place = true;
    float turn_start = 0.70f;            // radians the hips are left behind before they turn
    float turn_max = 1.40f;              // radians they are left behind at most (beyond, they are dragged round)
    float turn_rate = 4.5f;              // radians a second the hips turn in place
    float step_trigger = 0.10f;          // metres a held foot may be off its place, standing, before it steps
    float step_time = 0.26f;             // seconds a step takes
    float step_height = 0.07f;           // metres a stepping foot is lifted at most
    // FIRST-PERSON WEAPON MOTION (2026-12-01): what the player's own weapon (and the hands on it) does
    // with the body - lag behind a turn of the view and behind a change of speed, a bob in step with
    // the hips of the gait (so with the footfalls), the sprint pose, the jump and the landing. 0 = none.
    float fp_motion = 1.0f;
    // FIRST-PERSON CAMERA BOB (2026-12-01): at each foot plant of the played gait the camera dips,
    // sways a little toward the planted foot and rolls a hair, then comes back (critically damped).
    // Scales with the speed; aiming takes 80 % away. 0 = none. The caller moves its camera by
    // fp_camera_bob().
    float fp_camera_bob = 1.0f;
    float airborne_pose_strength = 1.0f; // 0 = keep standing pose in the air (comparison)
    float air_sway = 1.0f;               // movement of the limbs through a long fall
    bool  shoulder_weapon = true;        // seen from outside, the rifle's butt is in the shoulder (off: where the player's own view has it)
    float clav_drop_max = 0.05f;         // radians a collarbone may sink under the pose's own when a reach turns it (anim/shoulder_girdle.h kMaxDrop; < 0: no floor, as before 2026-12-10)
    // THE GUN COMES TO THE ARMS (2026-12-10, agent "guns2"; character_animator.cpp arms): seen from outside a rifle whose grips
    // the drawn body's arms (in.body_rest) cannot hold is turned about its butt (gun_turn_max radians at most) and moved
    // (gun_move_max m) toward the shoulder that is short; an arm counts as reaching to gun_arm_reach of its length; a
    // trigger hand nearer its own shoulder than gun_near (m) pushes the gun out. false: the gun where the butt's anchor puts it.
    float stow_halflife = 0.07f;         // seconds (a spring: there in about 0.3 s)
    bool  gun_to_arms = true;
    float gun_turn_max = 0.25f, gun_move_max = 0.12f, gun_arm_reach = 0.90f, gun_near = 0.16f;
    float gun_slide = 0.05f, gun_girdle = 0.02f;      // (m: what the support hand's slide back along the fore-end and the shoulder's coming forward are counted on for before the gun turns)
    float gun_halflife = 0.10f;          // seconds: the gun's move and turn toward the arms, eased
    bool  stride_warp = true, orient_warp = true, foot_ik = true, foot_lock = true, hand_ik = true;
};

struct BaseOverride;                     // (anim/mbricks_hook.h)

struct CharacterAnimationInput {
    float     dt = 0.0f;
    // A BASE POSE FROM ELSEWHERE (2026-12-10, MotionBricks for the player: anim/mbricks_hook.h). On foot only: it takes
    // the place of the motion matcher's pose by its weight, before every layer (lean, aim, feet, arms, hands, face).
    const BaseOverride* base_override = nullptr;
    glm::vec3 position{0.0f};            // world: the model's origin (on the ground under the body)
    glm::vec3 velocity{0.0f};            // world
    glm::vec3 desired_velocity{0.0f};    // world, horizontal: wish direction x wish speed
    glm::vec3 ground_velocity{0.0f};     // world: what the character stands on moves like this
    // THE WAY AHEAD FROM THE CALLER (2026-12-11, agent "npcturn"; anim/future_path.h - the NPC people: their planned way, or
    // their drawn motion carried on). has_future: the motion matcher is asked with `future` (the character frame, as
    // predict_trajectory gives it) instead of the path predicted from the controller's movement model, and the trunk leans
    // into the turn that is coming (AnimTuning::turn_lean_ahead). turn_start >= 0: radians of twist after which the hips
    // follow the facing in a turn in place (AnimTuning::turn_start otherwise) - an NPC's start or arrival turns on its feet.
    // THE DRAWN BODY'S OWN PACE (2026-12-12, agent "gait2"; anim/pace_sync.h - the player in third person on foot): `velocity`
    // is the drawn root's, `pace_vel` / `pace_acc` the human-pace spring's (world), and the matcher's prediction runs that
    // spring (start / stop times, turn rate) instead of the capsule's 40 m/s^2.
    bool       pace = false;
    glm::vec3  pace_vel{0.0f}, pace_acc{0.0f};
    float      pace_start_time = 0.40f, pace_stop_time = 0.35f, pace_turn_rate = 7.0f;
    // THE BODY TURNS TO ITS TRAVEL (2026-12-12, "gait2"; tps.cpp, third person not aiming): the prediction turns the facing
    // toward the predicted travel (face_halflife, as tps.cpp springs it) and the wish with the VIEW's turn (view_yaw_rate,
    // smoothed by the caller) - not with the body's.
    bool       face_travel = false;
    float      face_halflife = 0.12f;
    float      view_yaw_rate = 0.0f;
    bool       has_future = false;
    Trajectory future{};
    float      turn_start = -1.0f;
    float     facing_yaw = 0.0f;         // the body's and the aim's yaw (0 looks down -Z, + turns right)
    float     aim_pitch = 0.0f;          // + up
    // AIM OFFSET (2026-12-01, third person): the aim's yaw from facing_yaw (radians, + right). The
    // chest twists to it over the three spine joints (AnimTuning::spine_aim_weights), the weapon
    // frame turns with it; the hips and legs stay on facing_yaw (the caller turns facing_yaw when
    // the twist grows too far: a turn in place). 0 for everybody who faces the aim.
    float     aim_yaw = 0.0f;
    // What the rifle's line must pass through (model space), when the caller knows it: the weapon
    // is turned about its butt so the bore goes through it exactly (the eye's aim is a few cm off
    // the shoulder's - at 10 m about a degree). Weighted by how far the rifle is up (aiming, a
    // fresh shot); a point within 0.5 m of the muzzle or behind it is ignored.
    bool      has_aim_point = false;
    glm::vec3 aim_point{0.0f, 1.5f, -10.0f};
    bool      aim_point_always = false;  // ... also at the ready (hip fire): the rifle held low but pointed at it
    // Seen from outside, AIMING (`aiming`) a rifle is the shouldered pose: the butt in the shoulder's
    // pocket, the line of sight through the aim point (or 60 m along the aim without one), the head
    // down onto the stock, the eye eye_relief behind the sight (CharacterAnimator::arms). Players
    // (the own third-person body and other players' copies); off for the NPC world's people.
    bool      sight_aim = false;

    bool      grounded = true;
    bool      swimming = false;
    bool      wants_jump = false;
    float     crouch = 0.0f;             // 0 standing .. 1 lowest
    float     gravity = 25.0f;
    glm::vec3 eye_local{0.0f, 1.6f, 0.0f};             // the eye in model space (the weapon hangs on it)
    float     stand_eye_height = 1.6f;
    HeldItem  held = HeldItem::Rifle;
    glm::vec3 torch_pos{0.0f}, torch_fwd{0.0f, 0.0f, -1.0f}, torch_right{1.0f, 0.0f, 0.0f};   // model space, HeldItem::Torch
    uint32_t  shot_seq = 0;              // counts shots; a change kicks the recoil
    uint32_t  reload_seq = 0;            // counts reload starts
    uint32_t  hit_seq = 0;               // counts hits taken; a change makes the body flinch
    // Killed: 0 -> 1 over the moment before the body is the physics' (a ragdoll). The legs give,
    // the torso goes the way the last shot went (hit_dir), the head drops, the weapon sinks.
    float     dying = 0.0f;
    glm::vec3 hit_dir{0.0f, 0.0f, 1.0f};  // model space: the way the shot travelled
    float     hit_power = 1.0f;          // 1 = an ordinary hit
    // A BULLET'S IMPACT (2026-11-30): where it struck (model space) and its push; a change of
    // impact_seq gives the struck bone and the ones above it a turn, r x J over each one's reach
    // (impact_layer). Every mode - on foot, seated, in a clip (a death reaction) - takes it.
    uint32_t  impact_seq = 0;
    glm::vec3 impact_point{0.0f};
    glm::vec3 impact_dir{0.0f, 0.0f, 1.0f};
    float     impact_power = 0.0f;           // 1 = a rifle bullet; 0 = none
    bool      impact_limp = false;           // the body is dying: it does not come back from it
    bool      reloading = false;         // false while a reload runs = it was interrupted
    // Aiming (the player holds the aim button): the rifle is up in the shoulder, the head on the
    // sights. Not aiming it is carried at the ready - lower, canted, the muzzle down until a
    // shot is fired from the hip. Default true: the stance everything had before there were two.
    bool      aiming = true;
    // Carried, not held at the ready (0 .. 1): the low ready of somebody running with a rifle he is
    // not about to use (WeaponDef carry_*). A shot brings it level for hip_fire_hold, then it goes
    // back; aiming overrides it. Followed in about a quarter of a second.
    float     carry = 0.0f;
    // At the wheel of a vehicle: the pose is a driver's - the model's hips where they are at
    // rest (the caller puts them on the seat), the legs forward to the pedals (seat_legs: 0 an
    // upright seat, 1 a low one with the legs stretched out), the hands on the wheel's rim.
    bool      seated = false;
    glm::vec3 seat_hand_l{0.0f}, seat_hand_r{0.0f};      // model space: where the wrists go
    float     seat_legs = 0.0f;
    // What the car itself knows of its seat (SeatExtras, below; take_seat() fills these). Model space.
    //   seat_wheel: the hands HOLD a wheel. seat_hand_* are then points on its rim (not
    //     wrists), seat_hub is its middle and seat_axis the column, pointing at the driver: the
    //     palm lies on the outside of the rim, the knuckles along it, the fingers round it.
    //   seat_feet: the feet have places. seat_heel_* on the floor, seat_ball_* where the ball
    //     of the foot presses (the accelerator's pad; the floor or the foot rest).
    //   seat_back: degrees the backrest leans back (negative: as seat_legs says, as before).
    //   seat_steer: -1 .. 1, how far the wheel is turned to the right (the head goes into the bend).
    bool      seat_wheel = false, seat_feet = false;
    glm::vec3 seat_hub{0.0f}, seat_axis{0.0f, 0.0f, 1.0f};
    glm::vec3 seat_heel_l{0.0f}, seat_ball_l{0.0f}, seat_heel_r{0.0f}, seat_ball_r{0.0f};
    float     seat_back = -1.0f, seat_steer = 0.0f;
    //   seat_lie_l / seat_lie_r (2026-12-06; with seat_feet): LYING with the legs out - a sunbed, a towel. Above 0 the
    //     ankle is slid along the line from the hip through its place until the leg is stretched to this share of
    //     its length (0.97 nearly straight, 0.88 a knee a little drawn up). Legs differ in length by build: a heel
    //     at a fixed distance gave everybody both knees in the air. The head then rests back with the trunk
    //     instead of being held level.
    float     seat_lie_l = 0.0f, seat_lie_r = 0.0f;
    //   seat_fingers_* / seat_palm_* (2026-12-10; model space, zero = not given): a hand that LIES somewhere - on the
    //     belly, on a mattress - has its fingers along the first and its palm facing the second (what it lies on).
    //     Without them the hand points forward and a little down in the MODEL's space, which is a hand on a knee on an
    //     upright seat and a hand sticking up into the air on a body tipped back to lie.
    glm::vec3 seat_fingers_l{0.0f}, seat_fingers_r{0.0f}, seat_palm_l{0.0f}, seat_palm_r{0.0f};
    // (the same in the caller's space - the world - brought into the model's)
    using SeatExtras = ::vibe::anim::SeatExtras;      // (anim/seat_extras.h)
    void take_seat(const SeatExtras& e, const glm::mat4& to_model) {
        auto pt = [&](glm::vec3 p) { return glm::vec3(to_model * glm::vec4(p, 1.0f)); };
        seat_wheel = e.wheel; seat_feet = e.feet;
        seat_hub = pt(e.hub); seat_axis = glm::vec3(to_model * glm::vec4(e.axis, 0.0f));
        seat_heel_l = pt(e.heel_l); seat_ball_l = pt(e.ball_l); seat_heel_r = pt(e.heel_r); seat_ball_r = pt(e.ball_r);
        seat_back = e.back; seat_steer = e.steer;
    }
    // AN ACTION: something done once, from a clip played by name (IAnimationRuntime::find_clip;
    // clips tagged kTagAction) instead of locomotion - sitting down, getting up, getting into
    // a car. The caller owns its time (action_time, seconds into the clip) and where the model
    // stands; the clip's own travel from its first frame is kept (the body really steps back
    // on to the seat). The change into it, between two of them and out of it is inertialised.
    //   Motion warping: with action_warp the hips are carried, over the clip, to
    //   action_hips (model space) - the seat this chair really has, not the one the capture
    //   had. action_warp_from_start: the clip BEGINS there instead (getting up).
    //   Full-body follow-through: feet that stand on the ground stay where the clip put
    //   them while the hips are moved (the legs are solved again).
    ClipId    action_clip = kNoClip;
    float     action_time = 0.0f;
    bool      action_warp = false, action_warp_from_start = false;
    // The clip's own travel is taken out again over its length, so that it ENDS where the
    // model stands (getting up from a seat: the caller has the character standing at one
    // known place afterwards, wherever the capture walked to).
    bool      action_end_at_origin = false;
    // LOOPS. action_in_place: the clip's travel over the ground is left out altogether - the
    // caller moves the model (a way of walking played round and round while the character is
    // walked along its path). action_warp_full: the hips are at action_hips for the whole
    // clip, not carried there over it (somebody who sits, eating: every loop on the seat).
    bool      action_in_place = false, action_warp_full = false;
    // ON A STOOL (2026-12-10, agent "guns3"): the seat is higher than the clip's own (the bar clips were made on a stool 0.52 m
    // high, the game's are 0.75 - 0.78): the feet go up with the hips - onto the stool's ring - instead of staying on the floor.
    // Held on the floor, a leg 0.23 m short ran straight down to it: the guest stood at the counter (the owner's tour).
    bool      action_feet_up = false;
    glm::vec3 action_hips{0.0f};
    // Something worth a look (another player), model space; the head turns to it now and then
    // while the character is not aiming. `variation` makes two characters not move in step.
    // THE FACE'S EXPRESSION, the part the face's bones make (the mouth's shape is the engine's:
    // cube_skin.vert): the jaw open (radians), the brows up (-1 .. 1; 1 = 4.5 mm), the lids
    // (-1 wide open .. 0 .. 1 nearly shut). Eased here; a hit, dying and a blink come on top.
    float     face_jaw = 0.0f, face_brow = 0.0f, face_lid = 0.0f;
    bool      has_look_at = false;
    glm::vec3 look_at{0.0f, 1.6f, -5.0f};
    uint32_t  variation = 0;
    // ---- LIFE LAYERS (see the top of this file; PersonStyle in person_style.h) ----
    // individuality: how much of this person's own posture (person_style(variation)) is put on
    //   top of what is played. 0 = nobody in particular (the players' soldiers).
    // life_on_clip: an action clip or the seat pose also breathes, shifts its weight, looks
    //   and fidgets, as locomotion always does. Off for something done once (sitting down).
    // look_weight: how much of the time the head goes to look_at (1 = now and then, 2.5 = most
    //   of the time: who is talked to; 4 and more = fixed on it). look_id: what is looked at -
    //   a change is something new that catches the eye soon.
    // fidgets: how often a hand goes to the head or the wrist by itself (0 never, 1 every
    //   quarter of a minute or so). fidget_arms: which hands are free for it (1 left, 2 right).
    // gesture + gesture_seq: one asked for (a change of gesture_seq starts it).
    // layer_clip: a clip over part of the body (layer_mask) while the rest goes on as it was -
    //   an upper body that talks on legs that sit, a head that looks about on a body that
    //   walks. The animator owns its time (layer_rate) and its coming and going; it is played
    //   round and round and let go for a moment where it wraps.
    // action_mirror: the action clip is played left for right.
    float     individuality = 0.0f;
    // presence 0 .. 1: standing tall (posture.h upright_turns) - a straight back, an open chest, the shoulders back, the
    //   chin level - on top of whatever is played. The local player in a talk; 0 = as the takes stand.
    float     presence = 0.0f;
    bool      life_on_clip = false;
    float     look_weight = 1.0f;
    uint32_t  look_id = 0;
    // THE HELD LOOK (2026-12-11, agent uniform; a story scene's `gaze` - Ritler looking out of the bus's window): the head
    // turned to a set way and held there, whatever the clip or the seat does - head_look_yaw / _pitch radians from the
    // body's forward (model -Z; + yaw to the right, + pitch up), head_look_w 0 .. 1 how much (eased by the animator, so a
    // switch in one frame still turns as a head does). Shared by the chest, the neck, the head and the eyes, within a
    // neck's reach (anim/look_split.h: how it is shared, look::kYawMax, kPitchUp / kPitchDown). Runs when the idle look does not (seated, a clip).
    float     head_look_w = 0.0f, head_look_yaw = 0.0f, head_look_pitch = 0.0f;
    float     fidgets = 0.0f;
    uint8_t   fidget_arms = 3;
    Gesture   gesture = Gesture::None;
    uint32_t  gesture_seq = 0;
    glm::vec3 gesture_at{0.0f, 1.2f, -1.0f};   // model space: what Gesture::Point points at
    // CALM TALK (2026-12-08, the owner: "when people talk, don't let the arms move so erratically ... calm movements"):
    // gesture_amp: how far the arm goes from where it was toward the gesture's place (1 all the way; 0.4: a hand lifted a
    // little), and the size of the hand's stir within it; gesture_rate: the pace of that stir (1 as made, 0.5 half as
    // fast); gesture_blend: seconds the arm takes to go in and to come out again (0: the gesture's own, about 1 s).
    // Read when a gesture begins and while it plays; the defaults are the gestures as before.
    float     gesture_amp = 1.0f, gesture_rate = 1.0f, gesture_blend = 0.0f;
    // SPEAKING (2026-12-10; anim/speak_body.h): head_nod - radians the head dips (a nod with a stressed syllable), head_tilt -
    // radians it leans to its right (+) or left. Added after the look, not eased here (the caller's are); neck and head share them.
    float     head_nod = 0.0f, head_tilt = 0.0f;
    // AT A DESK (with `seated`, not at a wheel): seat_hand_* are the wrists over a keyboard, a
    // mouse or the desk - the hands lie flat, fingers forward. seat_typing 0 .. 1: how busily
    // the fingers go.
    bool      seat_desk = false;
    float     seat_typing = 0.0f;
    ClipId    layer_clip = kNoClip;
    LayerMask layer_mask = LayerMask::UpperBody;
    float     layer_rate = 1.0f, layer_weight = 1.0f;
    // layer_time >= 0: the CALLER owns the layer's time (seconds into the clip, not wrapped, no let-go at the ends) and
    // may change the clip at once - a passenger leaning out of a window plays car_lean_out by how far out he is,
    // car_lean_in coming back (2026-11-28).
    float     layer_time = -1.0f;
    bool      action_mirror = false;
    // HOLDING something that is not a weapon (a cup, a box, a bag - npc_world.cpp "WHAT THEY CARRY"):
    // each hand in hold_hands (1 left, 2 right) goes to its grip after everything else - hold_grip the
    // middle of the palm, hold_fingers the way the fingers point, hold_palm the way the palm faces,
    // model space - eased in and out by the animator (hold_halflife); hold_curl: how far its fingers
    // close round it (0 open .. 1 a fist). A hand let go goes back to what the layers below have.
    uint8_t   hold_hands = 0;
    glm::vec3 hold_grip[2]{};
    glm::vec3 hold_fingers[2]{ glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
    glm::vec3 hold_palm[2]{ glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f) };
    float     hold_curl[2]{ 1.0f, 1.0f };
    float     hold_halflife = 0.12f;
    // RESTING THE FOREARMS on a surface in front of the body (a bar counter: npc_world.cpp "AT THE
    // BAR"). A clip made without the surface has the hands where ITS surface was - in the air, the
    // arms out straight. Each hand in rest_hands (1 left, 2 right) that the layers below have out in
    // front at about the surface's height is put on it: the wrist rest_wrist_up over rest_top (model
    // y), between rest_edge + 0.06 and rest_edge + rest_reach in front of the model's origin (model
    // -z), the palm down, the elbow bent down and out. A hand the clip lifts (a glass to the mouth)
    // or keeps in the lap is left as it is (eased by its height and how far in front it is).
    uint8_t   rest_hands = 0;
    float     rest_top = 1.0f, rest_edge = 0.45f, rest_reach = 0.16f, rest_wrist_up = 0.035f;
    // THE BODY THE POSE IS DRAWN ON (2026-12-10, agent "guns2"): its joints at rest, in the canonical skeleton's order and
    // units (the engine's build joints; empty: the canonical skeleton itself). The arms' reach to what is held is this
    // body's - its shoulder joints where its own collarbones put them, its own arm lengths and palm: the held gun is
    // brought to where THESE arms hold it (character_animator.cpp arms "THE GUN COMES TO THE ARMS").
    std::span<const glm::vec3> body_rest;
    // STOWED (2026-12-10, agent "guns2"): what is held is not in use - a talk, a shop. Seen from outside the rifle hangs at the
    // right side in the trigger hand, its muzzle to the ground, the support arm free (as the clip has it); in the player's
    // own view it goes down out of the picture. Eased (AnimTuning::stow_halflife).
    bool      stow = false;
    bool      first_person = false;
    bool      teleported = false;        // position jumped: drop every world-space memory
    // THE FRAME MOVED (2026-12-02): the caller placed the model somewhere else than it would have by the motion
    // alone - sitting down ended and the model is now the seat's, getting up began and it is where the feet
    // are. `frame_shift` is last frame's model frame seen from this one's (inverse(model) * model_before):
    // what was shown is kept where it was in the world and blended out from there.
    bool      frame_shift_on = false;
    glm::mat4 frame_shift{1.0f};
    int       lod = 0;                   // 0 full .. 3 no pose (see anim_lod.h)
    // Height of the ground at a world (x, z); nullptr = flat at position.y.
    float   (*ground_height)(void* user, float x, float z) = nullptr;
    void*     ground_user = nullptr;
};

struct AnimDebug {
    const char* mode = "ground";
    int   clip = -1;  float clip_time = 0.0f;  bool mirrored = false;
    MotionMatch match;  float current_cost = 0.0f;  bool fallback = false;
    uint32_t searches = 0, switches = 0, flights = 0, invalid_poses = 0;
    Trajectory traj;
    AirPhase air_phase = AirPhase::Ground;  float time_to_contact = 0.0f, impact = 0.0f;
    float rate = 1.0f, stride = 1.0f, warp = 0.0f, lean_roll = 0.0f, lean_pitch = 0.0f;
    float anim_speed = 0.0f, speed = 0.0f, inertial_energy = 0.0f, pelvis_offset = 0.0f;
    bool  contact[2]{}, locked[2]{};
    float lock_lag[2]{};      // metres a foot is drawn from where the pose has it (the foot lock's offset; tests, vibe_animgait)
    glm::vec3 foot_target[2]{}, hand_target[2]{};      // model space
    glm::vec3 grip_point[2]{};      // model space: where each held hand's palm centre belongs on what it holds (the support hand's as slid along the fore-end); a free hand: its wrist
    float clav_e0[2]{};       // each collarbone's elevation (radians, model space) as the pose had it before the arms' reach (anim/shoulder_girdle.h)
    float recoil = 0.0f, reload = 0.0f, equip = 0.0f;
    int   lod = 0;
    float update_ms = 0.0f, search_ms = 0.0f;
};

class CharacterAnimator {
public:
    explicit CharacterAnimator(const AnimationSet& set);

    AnimTuning tuning;
    WeaponDef  weapon = default_rifle();

    void reset();
    // An action clip's travel from its first frame to `t` seconds (see CharacterAnimationInput::action_clip).
    Transform action_root(ClipId clip, float t) const;
    void update(const CharacterAnimationInput& in);

    std::span<const glm::mat4> model() const { return model_; }       // joint matrices, model space
    std::span<const Transform> local() const { return pose_; }
    // What is carried is drawn at  view frame * weapon_offset()  (recoil, reload, equip).
    const glm::mat4& weapon_offset() const { return weapon_offset_; }
    // Where the weapon is the moment a shot leaves it: as weapon_offset, but level (a weapon at
    // the ready comes level to fire) and before the recoil. What a tracer starts from.
    const glm::mat4& weapon_fire_offset() const { return weapon_fire_offset_; }
    // The weapon frame the hands were fitted to, in model space (tests, the grip log).
    const glm::mat4& weapon_frame() const { return weapon_frame_; }
    // What the head is doing (debug views, tests): 0 at rest, 1 looking to a side, 2 looking at
    // look_at, 3 a slow sweep.
    int   gaze_mode() const { return gaze_mode_; }
    float gaze_yaw() const { return gaze_yaw_; }       // radians, + right
    float gaze_pitch() const { return gaze_pitch_; }   // radians, + up
    // The face: how far the lids are shut (0 open, 1 shut), the eyes off straight ahead, the jaw open.
    float lids() const { return lid_; }
    glm::vec2 eyes() const { return glm::vec2(eye_yaw_, eye_pitch_); }      // radians: + right, + up
    float jaw() const { return jaw_; }                                      // radians
    // The life layers (debug views, tests): the gesture in hand and how far it is in (0 .. 1),
    // how far the clip over part of the body is in, this person's style.
    Gesture gesture() const { return gest_; }
    float   gesture_weight() const { return gest_w_; }
    float   layer_weight() const { return layer_w_; }
    const PersonStyle& style() const { return style_; }
    int   blinks() const { return blinks_; }
    // Model-space muzzle position and direction (effects; never hit registration).
    glm::vec3 muzzle_position() const { return muzzle_pos_; }
    // The magazine in the support hand through the middle of a reload: its place in the weapon
    // frame (drawn at view * weapon_offset * this), and whether there is one to draw.
    bool      magazine_in_hand() const { return mag_visible_; }
    glm::vec3 magazine_position() const { return mag_pos_; }
    glm::vec3 muzzle_direction() const { return muzzle_dir_; }
    // Third person, aimed through the sight: how far up (0 at the hip .. 1 at the eye), the eye to
    // the rear sight and the butt to the shoulder joint (metres; tests and logs).
    float sight_weight() const { return sight_w_; }
    float eye_to_sight() const { return eye_sight_; }
    float butt_to_shoulder() const { return butt_shoulder_; }
    float eye_off_sight_line() const { return eye_line_; }
    float eye_off_side() const { return eye_side_; }       // (+ right of the line of sight)
    float eye_off_up() const { return eye_up_; }           // (+ above it)
    float aim_grid_weight() const { return grid_w_; }         // how much of the aim pose grid is on this frame (0 .. 1; anim/aim_grid.h)
    float head_pitch() const { return head_pitch_; }          // radians, + up: where the head looks, shouldered
    float sight_line_pitch() const { return line_pitch_; }    // radians: the line of sight's pitch, shouldered
    float butt_to_shoulder_joint() const { return butt_joint_; }
    const AnimDebug& debug() const { return dbg_; }
    const AnimationSet& set() const { return set_; }

private:
    void apply_base_override(const BaseOverride& o);      // (anim/mbricks_hook.cpp)
    float base_w_ = 0.0f;                                 // the base override's weight this frame
    void lower_body(const CharacterAnimationInput& in, glm::vec2 v_local, float speed, float yaw_rate, float ground_dist);
    void pelvis_and_warp(const CharacterAnimationInput& in, glm::vec2 v_local, float speed, float yaw_rate, glm::vec2 accel_local);
    void upper_body(const CharacterAnimationInput& in);
    // (2026-12-11) The upper body of a real aim (LaFAN1's lafan_aim_stand, cooked on this machine) under the aim, before the
    // grips are reached for: spine and collarbones. Nothing when the set has no such clip (the shipped database).
    void aim_data_layer(const CharacterAnimationInput& in);
    ClipId aim_clip_ = -2;                     // (-2: not looked up yet)
    float  aim_clip_t_ = 0.0f;
    std::vector<Transform> aim_src_;
    std::vector<glm::mat4> aim_model_;         // (scratch: the aim clip in model space)
    float  aim_delta_ = 0.0f;                  // (the clip's gun line against its root's facing, radians: taken off)
    void feet(const CharacterAnimationInput& in, glm::vec2 v_local, float speed, float accel);
    void arms(const CharacterAnimationInput& in);
    void seated(const CharacterAnimationInput& in);
    void action(const CharacterAnimationInput& in);
    // The life layers: `base` 0 locomotion, 1 the seat pose, 2 an action clip.
    void life_layers(const CharacterAnimationInput& in, int base);
    void posture_layer(const CharacterAnimationInput& in, bool sitting);
    void clip_layer(const CharacterAnimationInput& in, float dt);
    void gesture_layer(const CharacterAnimationInput& in, float dt, bool alive, bool sitting, bool moving);
    void look_layer(const CharacterAnimationInput& in, float dt, bool busy, bool moving, bool sitting);
    void hold_look(const CharacterAnimationInput& in, float dt);      // the held look (head_look_*): life_layers.cpp
    void hold_layer(const CharacterAnimationInput& in, float dt);       // hands on what is carried (hold_layer.cpp)
    void rest_layer(const CharacterAnimationInput& in);                 // forearms on a counter (hold_layer.cpp)
    void impact_layer(const CharacterAnimationInput& in, float dt);     // a bullet's push on the bones it reaches (character_animator.cpp)
    glm::vec3 rest_from_[2]{};                                          // (the wrists as the layers below had them; model space)
    float rest_k_[2] = { 0.0f, 0.0f };                                  // (how much each was put on the surface)
    // A blend of two rotations that goes on the way it went last frame (steady_mix, hold_layer.cpp).
  public:
    struct SteadyBlend { glm::quat a{1.0f, 0.0f, 0.0f, 0.0f}, b{1.0f, 0.0f, 0.0f, 0.0f}; bool on = false; };
  private:
    SteadyBlend rest_blend_[2], hold_blend_[2][3];
    glm::vec3 hold_grip_[2]{}, hold_fingers_[2]{}, hold_palm_[2]{};    // (the last grip each hand was given: it lets go from there)
    float hold_curl_[2] = { 1.0f, 1.0f };
  public:
    glm::vec3 rest_wrist_before(int side) const { return rest_from_[side & 1]; }
    float rest_weight(int side) const { return rest_k_[side & 1]; }
  private:
    float hold_w_[2] = { 0.0f, 0.0f };
    // How far each hand is on what it carries (0 .. 1; tests, the renderer: an item follows the hand while it comes).
public:
    float hold_weight(int side) const { return hold_w_[side & 1]; }
    // How much each hand is held to a point this frame - a weapon's grip, what it carries, a counter (0 .. 1): a body of other
    // proportions bends its own arm to that point (engine/build_fit.h, player_body.cpp body_push_pose; 2026-12-08)
    float hand_pin(int side) const { return std::max(grip_pin_[side & 1], std::max(hold_w_[side & 1], rest_k_[side & 1])); }
public:
    // The fore-end the support fingers closed on this frame (anim/finger_wrap.h, model space) and how much (0: none): a body
    // of other finger lengths closes its own on it as drawn (engine/build_fit.h wrap_fingers; 2026-12-10, grip4)
    const wrap::Cyl& support_wrap() const { return wrap_cyl_; }
    float support_wrap_weight() const { return wrap_w_; }
    // How far each arm's elbow is to be put where the forearm lines up with the held hand (0: not; a rifle's hands), and how
    // high over the shoulder joint it may go (m): the drawn body does it again on its own arm (engine/build_fit.h inline_elbow).
    float arm_inline(int side) const { return inline_w_[side & 1]; }
    float arm_inline_top(int side) const { return inline_top_[side & 1]; }
private:
    float grip_pin_[2] = { 0.0f, 0.0f };      // (the hand on the held weapon / torch / tablet: character_animator.cpp)
    float inline_w_[2] = { 0.0f, 0.0f }, inline_top_[2] = { 0.0f, 0.0f };
    float stow_w_ = 0.0f, stow_v_ = 0.0f;     // (the weapon stowed, eased: in.stow)
    float l_roll_s_ = 0.0f, l_roll_v_ = 0.0f; bool l_roll_init_ = false;      // (the support hand's place round the fore-end, eased: arms())
    glm::vec3 gun_mov_s_{0.0f}, gun_mov_v_{0.0f}, gun_rot_s_{0.0f}, gun_rot_v_{0.0f}; bool gun_init_ = false;      // (the gun brought to the arms, eased: arms())
    glm::vec3 pole_prev_[2]{}; bool pole_prev_ok_[2] = { false, false };      // (each rifle arm's elbow side last frame: arm_pole's hint)
    std::vector<int> left_arm_;              // (the joints from the left collarbone down: given back to the clip while stowed)
public:
    float stow_weight() const { return stow_w_; }
private:
    wrap::Cyl wrap_cyl_{};
    float     wrap_w_ = 0.0f;
    void rotate_in_model(int joint, const glm::quat& q);              // turns a joint about model axes (local pose)
    glm::quat model_rotation(int joint) const;                        // from pose_, by walking the parents
    // soft > 0: the reach eases off over the last `soft` share of the limb's length (soft IK) instead of stopping dead at it
    void fit_limb(int a, int b, int c, glm::vec3 target, const glm::vec3* pole, bool from_rest = false, float soft = 0.0f);
    float ground_at(const CharacterAnimationInput& in, glm::vec3 model_point) const;   // metres above the model's origin plane

    const AnimationSet& set_;
    std::unique_ptr<EvalContext> ctx_;
    std::vector<Transform> pose_, src_, next_, scratch_, good_;
    std::vector<glm::mat4> model_, good_model_;
    Inertializer inert_;
    // (2026-12-02) Over the FINISHED pose: a change of the level of detail turns whole stages on or off - the
    // feet's fitting, the fingers, the life layers, the gestures - and each such change was a pop (people
    // round 12 m from the eye went from one level to the other and back). It is carried over here.
    Inertializer post_;
    int       post_lod_ = -1;                  // the level the last pose was made at (3: none was made)
    glm::vec3 warp_carry_{0.0f}, warp_last_{0.0f};   // action(): the hips' warp of the clip before, carried into the next clip's and let go
    bool      warp_had_ = false;
    bool      frame_jump_ = false;             // this update: the caller's frame moved (CharacterAnimationInput::frame_shift)
    std::vector<int> root_children_;
    int       last_mode_ = 0;                  // what made the last pose: 0 locomotion, 1 the seat, 2 an action
    ClipId    action_clip_ = kNoClip;          // the action playing
    float     action_last_t_ = 0.0f;           // its time last frame (a jump back = it loops: blended)
    float     calm_blend_ = 0.0f;              // seconds left of a slow blend: somebody who stays changed what they do (an idle clip, its loop, back to the stand)
    glm::vec3 action_ref_hips_{0.0f};          // where that clip has the hips at its end (or start), model space
    MatcherState match_;
    AirborneState air_;
    MatcherOutput cur_;                   // what the lower body is playing
    bool   started_ = false, have_good_ = false;
    float  prev_yaw_ = 0.0f, yaw_rate_ = 0.0f;
    glm::vec3 prev_vel_{0.0f}, accel_{0.0f};
    float  rate_ = 1.0f, stride_ = 1.0f, warp_ = 0.0f;
    float  hips_warp_ = 0.0f, foot_warp_ = 0.0f;   // the orientation warp split: the hips' share (<= max_hips_warp) and the feet's rest
    float  pelvis_ik_target_ = 0.0f;    // the hips' ground offset last asked for by a standing foot
    float  pelvis_drop_ = 0.0f;         // metres the hips were lowered for a crouch or a landing this frame (feet() keeps the feet on the ground)
    float  pelvis_yaw_lp_ = 0.0f;       // (counter_rotation: the hips' slow yaw)
    float  chest_yaw_lp_ = 0.0f, swing_hh_ = 0.0f, swing_ch_ = 0.0f;   // (counter_rotation: chest slow yaw, running hips-hips / chest-hips swing moments)
    float  warp_rate_ = 0.0f;           // radians a second the legs are being turned by the orientation warp (a held foot lets go while they swing)
    float  aim_w_ = 1.0f;                // 1 = aiming, 0 = at the ready
    float  grid_w_ = 0.0f;               // the aim pose grid's weight this frame (upper_body)
    float  sight_w_ = 0.0f, sight_w_v_ = 0.0f;   // third person, aimed at a known point: 1 = the eye behind the sight (spring)
    float  eye_sight_ = 0.0f, butt_shoulder_ = 0.0f;   // ... the eye to the rear sight, the butt to the shoulder pocket (metres, this frame)
    float  eye_line_ = 0.0f, butt_joint_ = 0.0f;       // ... the eye off the line of sight, the butt to the shoulder joint itself
    float  eye_side_ = 0.0f, eye_up_ = 0.0f;           // ... the eye off the line: to the rifle's right, above it (metres)
    float  head_pitch_ = 0.0f, line_pitch_ = 0.0f;     // ... where the head looks (radians, + up; from its rest frame) and the line of sight's pitch
    glm::quat rest_head_q_{1.0f, 0.0f, 0.0f, 0.0f};    // the head's model rotation in the rest pose (for head_pitch_)
    bool   rest_head_ok_ = false;
    // posture seen from outside (posture.h): the joints' rest rotations in the model, the slow parts of the
    // head's and the chest's turns, the chest's swing this frame (the rifle at the ready takes it), the clip's slow lean
    std::vector<glm::quat> rest_model_q_;
    glm::quat head_lp_{1.0f, 0.0f, 0.0f, 0.0f}, chest_lp_{1.0f, 0.0f, 0.0f, 0.0f}, chest_swing_{1.0f, 0.0f, 0.0f, 0.0f};
    float  lean_lp_ = 0.0f;
    bool   posture_init_ = false;
    void   posture_steady(const CharacterAnimationInput& in);
  public:
    glm::quat chest_swing() const { return chest_swing_; }     // (tests)
  private:
    float  level_s_ = 0.0f, level_v_ = 0.0f;           // the weapon brought level by a shot from the hip: a quick spring, no snap
    float  since_shot_ = 1e9f;           // seconds: a weapon fired from the hip stays level for a moment
    float  carry_w_ = 0.0f;              // the low carry, as it is now (eased)
    float  snap_axis_ = 0.0f;            // the captured direction (a multiple of 90 degrees) a diagonal request is turned onto
    bool   snap_on_ = false, strafe_run_ = false;
    float  lean_roll_ = 0.0f, lean_roll_v_ = 0.0f, lean_pitch_ = 0.0f, lean_pitch_v_ = 0.0f;
    float  dip_ = 0.0f, dip_v_ = 0.0f, pelvis_ik_ = 0.0f, pelvis_ik_v_ = 0.0f;
    float  air_blend_ = 0.0f, time_ = 0.0f, stand_hips_ = 0.0f;
    // (step >= 0: the foot is stepping to its place, 0 .. 1 of the step; step_from: its offset when it began)
    struct Lock { bool on = false, broken = false; glm::vec3 world{0.0f}, off{0.0f}, off_v{0.0f}; float ground = 0.0f, ground_v = 0.0f;
                  float step = -1.0f; glm::vec3 step_from{0.0f}; bool quick = false;     // (quick: a recovery step while moving)
                  float pitch = 0.0f, pitch_v = 0.0f, roll = 0.0f, roll_v = 0.0f;
                  glm::vec3 drawn{0.0f}; bool have_drawn = false; } lock_[2];     // (where the foot was drawn last frame: touchdown)     // (the sole's tilt to the ground, eased)
    // turn in place: the legs' yaw from the facing (+ right), whether they are turning, seconds the body has been still
    float  legs_yaw_ = 0.0f, dyaw_ = 0.0f, still_t_ = 0.0f;
    bool   legs_turning_ = false;
    void   turn_in_place(const CharacterAnimationInput& in, float speed);
    // first-person weapon motion (fp_weapon_motion): look sway, inertia, bob, sprint, landing
    glm::mat4 fp_weapon_motion(const CharacterAnimationInput& in);
    float  prev_pitch_ = 0.0f, pitch_rate_ = 0.0f;
    glm::vec2 fp_sway_{0.0f}, fp_sway_v_{0.0f};
    glm::vec3 fp_lag_{0.0f}, fp_lag_v_{0.0f}, fp_hips_mean_{0.0f};
    float  fp_sprint_ = 0.0f, fp_sprint_v_ = 0.0f, fp_air_ = 0.0f, fp_air_v_ = 0.0f, fp_land_ = 0.0f, fp_land_v_ = 0.0f;
    bool   fp_init_ = false;
    glm::vec4 cam_bob_{0.0f}, cam_bob_v_{0.0f};       // (view x right, y up, z back; w roll)
    bool   cam_contact_[2] = { false, false };
  public:
    // First person: where the camera is moved by the feet's plants (view space metres; w = roll, radians).
    glm::vec4 fp_camera_bob() const { return cam_bob_; }
    float  legs_yaw() const { return legs_yaw_; }          // (tests, debug)
    bool   stepping(int side) const { return lock_[side & 1].step >= 0.0f; }
    bool   lock_broken(int side) const { return lock_[side & 1].broken; }
  private:
    uint32_t shot_seq_ = 0, reload_seq_ = 0;
    float  recoil_t_ = 0.0f, reload_t_ = -1.0f, reload_u_ = 0.0f, reload_w_ = 0.0f, equip_t_ = 1.0f;
    HeldItem held_ = HeldItem::Rifle;
    glm::mat4 weapon_offset_{1.0f};
    glm::mat4 weapon_frame_{1.0f};
    glm::vec3 muzzle_pos_{0.0f}, muzzle_dir_{0.0f, 0.0f, -1.0f};
    glm::vec3 mag_pos_{0.0f};
    glm::mat4 weapon_fire_offset_{1.0f};
    // idle life: where the head looks, and the weight on the feet
    uint32_t  rng_ = 0x9E3779B9u;
    bool      rng_seeded_ = false;
    int       gaze_mode_ = 0;
    float     gaze_left_ = 0.0f;                       // seconds until the next choice
    float     gaze_yaw_t_ = 0.0f, gaze_pitch_t_ = 0.0f;   // what a glance looks at
    float     gaze_half_ = 0.45f;                      // how quickly this turn of the head is made (spring halflife, s)
    float     gaze_sweep_ = 0.0f;                      // a sweep: radians a second, toward gaze_sweep_to_
    float     gaze_sweep_to_ = 0.0f;
    float     gaze_yaw_ = 0.0f, gaze_yaw_v_ = 0.0f, gaze_pitch_ = 0.0f, gaze_pitch_v_ = 0.0f, gaze_w_ = 0.0f;
    float     shift_left_ = 3.0f, shift_t_ = 0.0f, shift_ = 0.0f, shift_v_ = 0.0f;
    float     rnd();                                   // 0 .. 1, this animator's own sequence
    // the face
    float     blink_left_ = 2.0f, blink_t_ = -1.0f, lid_ = 0.0f;
    int       blinks_ = 0;
    float     eye_yaw_ = 0.0f, eye_pitch_ = 0.0f, dart_yaw_ = 0.0f, dart_pitch_ = 0.0f, dart_left_ = 1.0f;
    float     jaw_ = 0.0f, jaw_v_ = 0.0f, brow_ = 0.0f, brow_v_ = 0.0f;
    float     face_lid_ = 0.0f, face_lid_v_ = 0.0f;
    float     gaze_want_yaw_ = 0.0f, gaze_want_pitch_ = 0.0f;     // where the head is being turned to (the eyes are there first)
    void      face_layer(const CharacterAnimationInput& in);
    bool      mag_visible_ = false;
    // the life layers
    PersonStyle style_{};
    uint32_t  style_of_ = 0;
    bool      action_mirror_ = false;
    ClipId    layer_clip_ = kNoClip;
    LayerMask layer_mask_ = LayerMask::UpperBody;
    float     layer_t_ = 0.0f, layer_w_ = 0.0f, layer_wv_ = 0.0f;
    Gesture   gest_ = Gesture::None;
    int       gest_side_ = 1;                          // 0 left, 1 right
    float     gest_t_ = 0.0f, gest_dur_ = 0.0f, gest_w_ = 0.0f, fidget_left_ = 6.0f;
    uint32_t  gesture_seq_ = 0, look_id_ = 0;
    float     gest_look_yaw_ = 0.0f, gest_look_pitch_ = 0.0f;     // where a gesture takes the head
    // the held look (CharacterAnimationInput::head_look_*): its weight and way as the head has them now, their speeds, and the
    // part the eyes take this frame (face layer: hlook_eye_*)
    float     hlook_w_ = 0.0f, hlook_wv_ = 0.0f, hlook_yaw_ = 0.0f, hlook_yaw_v_ = 0.0f, hlook_pitch_ = 0.0f, hlook_pitch_v_ = 0.0f;
    bool      hlook_set_ = false;
    float     hlook_eye_yaw_ = 0.0f, hlook_eye_pitch_ = 0.0f;
    // (a blend of two poses of a joint keeps the way round it chose when it began: see blend_kept)
    std::vector<glm::quat> layer_pa_, layer_pb_;
    glm::quat gest_pa_[3]{}, gest_pb_[3]{};
    float     layer_prev_eff_ = 0.0f, gest_prev_w_ = 0.0f;
    float     layer_eff_ = 0.0f;                       // the weight of the clip layer this frame (0: not there)
    float     hips_shift_ = 0.0f;                      // metres the layers moved the hips sideways this frame
    float     warp_carry_t_ = 0.0f;                    // seconds since the warp's carry began to be let go
    float     sit_w_ = -1.0f;                          // how much the weight's shift is a seated one (eased; -1: not yet)
    uint32_t  hit_seq_ = 0;
    uint32_t  impact_seq_ = 0;
    std::vector<glm::vec3> imp_th_, imp_w_;     // per bone: the turn a bullet gave it (model space, axis x angle) and its rate
    bool      imp_on_ = false;
    float     flinch_pitch_ = 0.0f, flinch_pitch_v_ = 0.0f, flinch_roll_ = 0.0f, flinch_roll_v_ = 0.0f;
    AnimDebug dbg_;
};

}  // namespace vibe::anim
