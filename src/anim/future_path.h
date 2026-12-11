#pragma once
// THE WAY AHEAD, FROM WHOEVER KNOWS IT (2026-12-11, agent "npcturn"; the owner: the NPC people's turns "look very robotic").
//
// The motion matcher asks where the body will be and which way it will face at the database's horizons (1/3, 2/3 and
// 1 s: MotionDatabase::horizon). For the player that is predicted from the controller (trajectory.h). Somebody of the NPC
// world who walks a PLANNED way has it written down: the NPC world publishes six samples 0.2 - 1.4 s ahead and the stop at
// the end (npc/walk_ahead.h). This turns such samples - or, without them, the drawn motion itself - into the matcher's
// Trajectory, so a corner is in the request a second before the body gets there (the search picks a turning step, the
// lean begins, the feet plant), and a stop is in it before the speed falls.
//
//   future_from_path    the samples of a plan. Their clock: t = 0 is `shift` seconds AFTER the moment that is drawn (the
//                       NPC world's views are a blend `lag` seconds behind its last step, and the slot may have been
//                       written `age` seconds before that step: shift = lag - age). A horizon h of the drawn moment is
//                       the samples' t = h - shift. Between the drawn moment and the first sample: interpolated from the
//                       drawn body (its place, its facing). Beyond the last: straight on at its speed, or at the stop.
//   future_from_motion  no plan (a client - the NPC world's plans are the host's -, somebody who runs from a shot, a
//                       hiker): the drawn motion carried on - the speed changed by its acceleration (down to a stop), the
//                       way turned by its yaw rate dying out over turn_hold seconds.
//
// Both give the same quality of request: the client's copy of a walker is not stiffer than the host's.
// No engine headers: the NPC side (npc/walk_ahead.h) is turned into a PathAhead by the caller (npc_world.cpp).
#include "anim/trajectory.h"

namespace vibe::anim {

constexpr int kPathAheadMax = 8;

struct PathAhead {
    int       n = 0;                              // samples, t ascending
    float     t[kPathAheadMax] = {};              // seconds on the samples' clock (see above)
    glm::vec2 pos[kPathAheadMax] = {};            // world x/z
    glm::vec2 dir[kPathAheadMax] = {};            // the way the body faces there, unit, world x/z (yaw 0 = (0, -1))
    float     speed[kPathAheadMax] = {};          // m/s
    bool      stop = false;                       // the way ends with a stop ...
    glm::vec2 stop_pos{0.0f}, stop_dir{0.0f, -1.0f};
    float     stop_in = -1.0f;                    // ... this many seconds on the samples' clock (-1: not within them)
};

struct MotionNow {                                // the body as it is drawn this frame
    glm::vec2 pos{0.0f};                          // world x/z
    float     yaw = 0.0f;                         // facing (0 looks down -Z, + turns right)
    glm::vec2 vel{0.0f};                          // world x/z, m/s
    float     yaw_rate = 0.0f;                    // rad/s, + right (the caller's smoothed estimate)
    float     accel = 0.0f;                       // m/s^2 along the way, + faster (smoothed)
};

struct FutureParams {
    float turn_hold = 0.5f;                       // motion: seconds over which a turn in progress dies out
    float max_decel = 2.0f, max_accel = 1.2f;     // motion: m/s^2 the speed is carried on with at most (the walkers' own)
    float wish_at = 0.2f;                         // seconds after the drawn moment the wish (Future::wish) is read
    float step = 1.0f / 60.0f;                    // motion: integration step
};

struct Future {
    Trajectory traj;                              // character frame of the drawn body (as predict_trajectory)
    glm::vec2  wish{0.0f};                        // world x/z: the velocity the way has wish_at seconds on
    float      bend = 0.0f;                       // radians: the largest turn of the facing from now within the way known
    float      stop_in = -1.0f;                   // seconds after the drawn moment the body stands (-1: not within it)
    float      stop_turn = 0.0f;                  // radians (+ right): the facing at that stop against the facing now
    bool       planned = false;                   // from a plan (else from the motion)
};

// The samples at time tq of their clock: place, facing, speed (the drawn body as a sample at t = -shift; beyond the last
// sample straight on at its speed, or at the stop).
void path_at(const PathAhead& p, float shift, const MotionNow& now, float tq, glm::vec2& pos, glm::vec2& dir, float& speed);

Future future_from_path(const PathAhead& p, float shift, const MotionNow& now, const float* horizons, const FutureParams& prm = {});
Future future_from_motion(const MotionNow& now, const float* horizons, const FutureParams& prm = {});

}  // namespace vibe::anim
