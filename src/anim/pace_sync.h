#pragma once
// HUMAN PACE AND SOFT SYNC FOR THE DRAWN BODY (2026-12-12, agent "gait2"; the owner: the player's walk is "still wonkey").
//
// The player's capsule (game/player.h kPlayerMove) reaches the 4 m/s run in about 0.1 s and stands in about 0.3 s - some
// 40 m/s^2, several times what a person does. The motion matcher was asked for that curve as it is (trajectory.cpp): no
// captured start or stop fits it, so it re-searched step after step and the rate / stride warps stretched what it found.
// Gameplay keeps its capsule. The DRAWN body (third person, on foot) gets:
//
//   1. a human pace: the wish (the keys' desired velocity) followed by a critically damped spring - about start_time to
//      the full pace, stop_time to standing - with the direction of a moving body turned toward a new wish at most
//      turn_rate (a reversal of more than 135 degrees goes through standing, as a person's does). The matcher's request
//      and its prediction (predict_trajectory, TrajectoryInput::pace) are this spring's.
//   2. soft sync: the drawn root travels with that pace and is pulled toward the capsule at no more than sync_share of the
//      capsule's speed (sync_min standing), never further from it than max_offset (the "simulation bone" idea: the
//      character's root is not pinned to the collision shape, it follows it).
//
// First person, vehicles, seats and the network are unchanged. Pure (no engine): player_body.cpp and the motion harness
// (gait_harness.h) run the same code; tests [gait].
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::anim {

struct PaceParams {
    float start_time = 0.40f;        // s: rest -> 95 % of the wish
    float stop_time  = 0.35f;        // s: the wish -> 5 % of it
    float turn_rate  = 7.0f;         // rad/s: a moving body's direction toward a new wish
    float sync_share = 0.30f;        // the drawn root closes on the capsule at this share of the capsule's speed ...
    float sync_min   = 0.30f;        // ... at least this many m/s
    float max_offset = 0.15f;        // m: never further from the capsule
};

// the spring constant (Holden's y) that reaches 95 % of a step in `t` seconds: (1 + y t) e^(-y t) = 0.05
inline float pace_y(float t) { return 4.744f / std::max(t, 0.02f); }

// one critically damped step of x (rate v) toward `target`
inline void pace_spring(glm::vec2& x, glm::vec2& v, glm::vec2 target, float y, float dt) {
    const glm::vec2 j0 = x - target, j1 = v + j0 * y;
    const float e = std::exp(-y * dt);
    x = e * (j0 + j1 * dt) + target;
    v = e * (v - j1 * y * dt);
}

// The spring's target for a wish: its direction turned from `dir` (the target's direction so far) at most turn_rate.
inline glm::vec2 pace_target(glm::vec2& dir, glm::vec2 vel, glm::vec2 wish, const PaceParams& p, float dt) {
    const float ws = glm::length(wish);
    if (ws < 1e-4f) return glm::vec2(0.0f);
    const glm::vec2 wd = wish / ws;
    if (glm::dot(dir, dir) < 0.5f || glm::length(vel) < 0.5f || glm::dot(dir, wd) < -0.7071f) { dir = wd; return wish; }
    const float a = std::atan2(dir.x * wd.y - dir.y * wd.x, glm::dot(dir, wd));
    const float s = std::clamp(a, -p.turn_rate * dt, p.turn_rate * dt);
    const float c = std::cos(s), sn = std::sin(s);
    dir = glm::normalize(glm::vec2(dir.x * c - dir.y * sn, dir.x * sn + dir.y * c));
    return dir * ws;
}

struct PaceSync {
    bool      on = false;
    glm::vec2 vel{0.0f}, acc{0.0f};          // the human pace (world x/z) and its rate of change
    glm::vec2 dir{0.0f};                     // the spring target's direction
    glm::vec2 offset{0.0f};                  // the drawn root - the capsule (x/z)
    glm::vec2 drawn_vel{0.0f};               // the drawn root's velocity this step
    glm::vec2 last{0.0f};
    bool      have = false;

    void reset() { *this = PaceSync{}; }

    // `capsule`, `capsule_vel`, `wish`: world x/z. Returns the drawn root's x/z. enabled false: the offset is let go over
    // about a tenth of a second (no pop) and the pace follows the capsule.
    glm::vec2 update(glm::vec2 capsule, glm::vec2 capsule_vel, glm::vec2 wish, const PaceParams& p, float dt, bool enabled) {
        if (dt <= 0.0f) return capsule + offset;
        if (!enabled) {
            on = false;
            vel = capsule_vel; acc = glm::vec2(0.0f); dir = glm::vec2(0.0f);
            offset *= std::exp(-dt * 25.0f);
        } else {
            if (!on) { vel = capsule_vel; acc = glm::vec2(0.0f); dir = glm::vec2(0.0f); on = true; }
            const glm::vec2 target = pace_target(dir, vel, wish, p, dt);
            pace_spring(vel, acc, target, pace_y(glm::length(target) + 1e-3f < glm::length(vel) ? p.stop_time : p.start_time), dt);
            // the drawn root goes with the pace ...
            offset += (vel - capsule_vel) * dt;
            // ... and closes on the capsule at a share of its speed
            const float ol = glm::length(offset);
            const float pull = std::max(p.sync_share * glm::length(capsule_vel), p.sync_min) * dt;
            if (ol > 1e-6f) offset *= std::max(ol - pull, 0.0f) / ol;
            const float ol2 = glm::length(offset);
            if (ol2 > p.max_offset) offset *= p.max_offset / ol2;
        }
        const glm::vec2 now = capsule + offset;
        drawn_vel = have ? (now - last) / dt : capsule_vel;
        if (have && glm::length(now - last) > 2.0f) drawn_vel = capsule_vel;      // (a teleport)
        last = now;
        have = true;
        return now;
    }
};

}  // namespace vibe::anim
