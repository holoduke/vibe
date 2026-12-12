#pragma once
// THE MOTION HARNESS (2026-12-12, agent "gait2"; the owner, playing d17a7e77: the player's animations are "still wonkey" -
// the stills stand upright since c23fe74c, the trouble is in the MOTION). Drives the real runtime path without the game:
// the player's capsule (game::update_player at the game's 120 Hz), the third-person body frame as tps.cpp makes it (the
// body springs after the aim - or its travel, not aiming -, the feet 0.11 m behind the eye), the drawn body's human pace
// and soft sync (pace_sync.h, as player_body.cpp), and CharacterAnimator (matcher, inertialiser, warps, foot lock) at
// 60 Hz - with scripted stick input - and measures it with gait_meter.h (the animation lab's gait_metrics.h) (foot slide, hips sway, matcher switches and
// mirror flips, pops) plus the share of frames the MotionBricks policy (mbricks_policy.h, selective) would take.
//
// vibe_animgait `motion` prints the table and draws frame strips; tests/anim/test_gait.cpp ([gait]) holds bounds.
// VIBE_GAIT_TRACE=<scenario|*>: every frame of a run on stdout (clip, switch, locks, lag, leg extension, warps).
#include "anim/character_animator.h"
#include "anim/gait_meter.h"
#include "anim/pace_sync.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vibe::anim::gait {

struct Keys {                        // what the player does at a moment
    float ax = 0.0f, ay = 0.0f;      // the stick (x right, y forward; keys = 1)
    bool  sprint = false, aiming = false;
    float view_yaw = 0.0f;           // radians (the mouse)
};

struct Scenario {
    std::string name;                // (lab_<name>: the animation lab's own script - game/animlab_script.h - on flat ground)
    float preroll;                   // seconds run before measuring (the input of t = 0 held from the start)
    float seconds;                   // measured
    float slope_deg;                 // the ground rises ahead along -z
    std::function<Keys(float)> keys; // t from the start of the measured part (0 in the preroll)
};

const std::vector<Scenario>& scenarios();
const Scenario* find_scenario(const std::string& name);

struct Frame {                                           // one drawn moment (strips)
    std::vector<glm::vec3> model;                        // joint positions, model space
    glm::vec3 feet{0.0f};                                // world
    float yaw = 0.0f;
    bool  mirrored = false, switched = false;
};

struct Options {
    MatcherParams* matcher = nullptr;                    // (a tuning to try in place of the animator's own)
    float inertial_halflife = -1.0f;
    bool  face_travel = true;                            // tps.cpp: the body turns to its travel unless aiming (false: third_person_strafe)
    bool  pace = false;                                  // pace_sync.h: the drawn root's human pace and soft sync (settings tps_pace, off)
    bool  pace_sync = true;                              // ... and the drawn root follows its own pace (false: the request only)
    PaceParams pace_params{};
    bool  slow_push = true;                              // the prediction's slow-pace push (AnimTuning::predict_slow_push)
    std::vector<std::pair<std::string, float>> tune;     // AnimTuning switches by name (gait_harness.cpp apply_tune)
};

Metrics run(const AnimationSet& set, const Scenario& sc, std::vector<Frame>* frames = nullptr, const Options& opt = {});

}  // namespace vibe::anim::gait
