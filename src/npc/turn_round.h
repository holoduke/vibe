#pragma once
// TURNING ROUND IN THE ROAD (2026-12-03, the owner: "when a car explodes, let other cars move around it or
// turn around" - the long-open half of it: "turning round when no side ever clears").
//
// A vehicle that has waited at something that stands for good - a wreck, a hole, a body - and has found
// no way round it does what a driver does: it turns round where it stands and goes another way. On a road
// wider than the car is long that is a turn in three (or five) moves WITHIN the road's width:
//   forward on full lock toward the far side until its front would leave the asphalt,
//   back on the opposite lock until its tail would,
//   forward again - until it faces the way it came from.
// On a road too narrow for that (turn_fits false: a one-lane road, a ramp) nobody turns: such a vehicle
// backs up along its own way to the last junction (the caller's: it knows its way), or waits and is taken
// off the road out of sight, as before.
//
// This file is the turn itself as ONE decision for every system that drives a bicycle model (the traffic:
// npc.cpp; the commuters: commute.cpp; the police off the course): turn_step says, each step, which way
// to steer, whether to back, and how fast - from where the vehicle is in the road's strip. The caller
// moves the vehicle (its own model, its steering rate) and THE GUARD (npc/vehicle_space.h) still has the
// last word: a move it refuses is told here as `blocked`, and the turn takes its next move from there -
// never through another vehicle. Pure numbers: tests/test_turn_round.cpp.
#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

namespace vibe::npc {

struct TurnRound {
    bool  on = false;
    bool  reverse = false;      // the move it is making: backing
    int   moves = 0;            // moves made so far (3 on a wide road)
    int   side = -1;            // forward moves steer left (-1: across the road, where traffic drives on the right) or right
    float goal = 0.0f;          // the heading to end with (a View's yaw: forward = (sin, -cos))
    float pause = 0.0f;         // seconds yet between two moves (the car stands, the wheel is turned)
    float moved = 0.0f;         // metres in this move
    float t = 0.0f;             // seconds since it began
    float stuck = 0.0f;         // seconds the guard has refused the present move without a metre made
    float radius = 3.95f;       // its turning circle's radius on full lock (wheelbase 2.7 m, lock 0.6 rad)
    void begin(float goal_yaw, int side_ = -1) { *this = TurnRound(); on = true; goal = goal_yaw; side = side_ < 0 ? -1 : 1; }
};

struct TurnCmd {
    float steer = 0.0f;         // the wheel's angle asked for (+ = to the right)
    float v = 0.0f;             // m/s (never negative; `reverse` says which way)
    bool  reverse = false;
    bool  done = false;         // it faces the goal: drive on
    bool  failed = false;       // it cannot be done here (boxed in): the caller's fallback
};

// Can a vehicle `len` long turn round within a strip `width` wide? (Every move must gain heading: the strip
// must be wider than the vehicle is long, and a little.)
inline bool turn_fits(float width, float len) { return width >= len + 1.2f; }

inline float turn_wrap(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }

// One step. `pos`: the vehicle's middle (x, z); `yaw` its heading. The road's strip: a point `line_p` on its
// centre line, the line's direction `line_d` (unit), and how far the vehicle's corners may go right of it
// (`lat_hi`) and left of it (`lat_lo`, negative). `hl`, `hw`: its half length and width. `blocked`: the
// guard refused the last move. `advanced`: metres it moved in the last step.
inline TurnCmd turn_step(TurnRound& T, glm::vec2 pos, float yaw, glm::vec2 line_p, glm::vec2 line_d, float lat_lo, float lat_hi,
                         float hl, float hw, float max_steer, bool blocked, float advanced, float dt) {
    TurnCmd c;
    if (!T.on) { c.done = true; return c; }
    T.t += dt;
    const float err = turn_wrap(T.goal - yaw);
    if (std::abs(err) < 0.26f && !T.reverse) { T.on = false; c.done = true; return c; }      // (15 degrees: the lane's own steering takes it from here)
    if (T.t > 90.0f || T.moves > 14) { T.on = false; c.failed = true; return c; }
    T.moved += std::abs(advanced);
    const glm::vec2 fwd(std::sin(yaw), -std::cos(yaw)), right(std::cos(yaw), std::sin(yaw));
    const glm::vec2 perp(-line_d.y, line_d.x);                       // right of the line
    const glm::vec2 m = T.reverse ? -fwd : fwd;                      // the way it moves
    // (would its leading corners leave the strip within the next 0.7 m?)
    bool edge = false;
    for (float s : { -1.0f, 1.0f }) {
        const glm::vec2 q = pos + m * (hl + 0.7f) + right * (s * hw);
        const float lat = glm::dot(q - line_p, perp), out = glm::dot(m, perp);
        if ((lat > lat_hi && out > 0.02f) || (lat < lat_lo && out < -0.02f)) edge = true;
    }
    // (backing: no further than it needs - once the forward move from here would bring it round, or it has backed 6 m)
    // No further than it needs: once the forward move from here would bring it round WITHIN the strip. That last
    // arc (on full lock, radius T.radius, from this heading to the goal) carries it sideways by
    // R (cos 15 deg - cos err), toward the side its nose points to; where that leaves its far side inside the
    // edge, it has backed enough - so it ends by the far edge, which is the right-hand lane of the way back, and
    // not in the lane it came in, nose to nose with the queue behind it.
    const float lat_now = glm::dot(pos - line_p, perp);
    const float sgn = glm::dot(fwd, perp) >= 0.0f ? 1.0f : -1.0f;
    const float lat_end = lat_now + sgn * T.radius * (0.966f - std::cos(std::min(std::abs(err), 3.14159265f)));
    const bool fits_now = sgn > 0.0f ? lat_end <= lat_hi - hw - 0.35f : lat_end >= lat_lo + hw + 0.35f;
    const bool enough_back = T.reverse && ((fits_now && T.moved > 0.5f) || std::abs(err) < 0.5f || T.moved > 6.0f);
    T.stuck = blocked && T.moved < 0.3f ? T.stuck + dt : 0.0f;
    const bool next = edge || enough_back || (blocked && T.moved >= 0.3f) || T.stuck > 4.0f;
    if (next && T.pause <= 0.0f) {
        // (a move that made no way at all, twice running: boxed in)
        if (T.moved < 0.05f && T.stuck > 4.0f && T.moves > 0 && T.t > 30.0f) { T.on = false; c.failed = true; return c; }
        T.reverse = !T.reverse; ++T.moves; T.pause = 0.6f; T.moved = 0.0f; T.stuck = 0.0f;
    }
    c.reverse = T.reverse;
    // forward: the wheel toward the side it turns to; backing: the other lock (the nose keeps swinging the same way)
    c.steer = float(T.side) * max_steer * (T.reverse ? -1.0f : 1.0f);
    if (T.pause > 0.0f) { T.pause -= dt; c.v = 0.0f; return c; }
    c.v = T.reverse ? 1.3f : 1.7f;
    return c;
}

}  // namespace vibe::npc
