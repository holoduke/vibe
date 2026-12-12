#include "anim/trajectory.h"
#include "anim/pace_sync.h"

#include <algorithm>
#include <cmath>

namespace vibe::anim {

glm::vec2 world_to_facing(glm::vec2 w, float yaw) {
    const float s = std::sin(yaw), c = std::cos(yaw);
    // right = (cos, sin), forward = (sin, -cos); local z points back
    return glm::vec2(w.x * c + w.y * s, -(w.x * s - w.y * c));
}

glm::vec2 facing_to_world(glm::vec2 l, float yaw) {
    const float s = std::sin(yaw), c = std::cos(yaw);
    return glm::vec2(l.x * c - l.y * s, l.x * s + l.y * c);
}

Trajectory predict_trajectory(const TrajectoryInput& in, const physics::MoveParams& move, const float* horizons,
                              const TrajectoryParams& p) {
    Trajectory out;
    float max_h = 0.0f;
    for (int i = 0; i < MotionSchema::kHorizons; ++i) max_h = std::max(max_h, horizons[i]);
    const float h = std::clamp(p.step, 1.0f / 240.0f, 0.05f);
    const int steps = int(std::ceil(max_h / h));
    glm::vec3 vel(in.velocity.x, 0.0f, in.velocity.y);
    glm::vec2 pos(0.0f);
    const float wish_speed = glm::length(in.desired_velocity);
    const glm::vec2 wish0 = wish_speed > 1e-4f ? in.desired_velocity / wish_speed : glm::vec2(0.0f);
    // (the wish turns with the view: the body's own turn when it faces the view, the view's when it faces its travel)
    const float rate = std::clamp(in.face_travel ? in.view_yaw_rate : in.yaw_rate, -12.0f, 12.0f);
    // the facing that turns to the travel (tps.cpp: a critically damped spring of the body's yaw)
    float face = 0.0f, face_v = std::clamp(in.yaw_rate, -12.0f, 12.0f);
    const float face_y = 2.0f * 0.69314718f / std::max(in.face_halflife, 1e-3f);
    // the human pace (pace_sync.h): the spring's state
    glm::vec2 pv(in.velocity), pa(in.pace_acc), pdir(0.0f);
    PaceParams pp;
    pp.turn_rate = in.pace_turn_rate;
    // (the controller's slow-pace push: game/player.cpp)
    const float push = in.slow_push && wish_speed > 1e-4f ? std::max(wish_speed, move.stop_speed) / wish_speed : 1.0f;
    int next = 0;
    float t = 0.0f;
    // horizons are sorted ascending in the database; handle any order anyway
    bool done[MotionSchema::kHorizons] = {};
    for (int k = 1; k <= steps + 1 && next < MotionSchema::kHorizons; ++k) {
        t += h;
        const float turned = rate * p.turn_decay * (1.0f - std::exp(-t / p.turn_decay));
        glm::vec2 wd = wish0;
        if (p.desired_follows_view && wish_speed > 1e-4f) {
            const float s = std::sin(turned), c = std::cos(turned);
            wd = glm::vec2(wish0.x * c - wish0.y * s, wish0.x * s + wish0.y * c);
        }
        const glm::vec3 wishdir(wd.x, 0.0f, wd.y);
        if (in.pace && in.grounded) {
            const glm::vec2 target = pace_target(pdir, pv, wd * wish_speed, pp, h);
            pace_spring(pv, pa, target, glm::length(target) + 1e-3f < glm::length(pv) ? in.pace_y_stop : in.pace_y_start, h);
            vel = glm::vec3(pv.x, 0.0f, pv.y);
        } else if (in.grounded) {
            vel = physics::apply_friction(vel, move.ground_friction, move.stop_speed, h, 0.05f);
            vel = physics::accelerate(vel, wishdir, wish_speed, move.ground_accel * push, h);
        } else {
            vel = physics::air_accelerate(vel, wishdir, wish_speed, move.air_accel, move.air_wish_cap, h);
        }
        float facing = turned;
        if (in.face_travel) {
            const glm::vec2 lv = world_to_facing(glm::vec2(vel.x, vel.z), in.facing_yaw);
            float target = face;
            if (wish_speed > 1e-4f && glm::dot(lv, lv) > 0.36f) target = std::atan2(lv.x, -lv.y);
            const float tgt = face + std::remainder(target - face, 6.2831853f);
            const float j0 = face - tgt, j1 = face_v + j0 * face_y;
            const float e = std::exp(-face_y * h);
            face = e * (j0 + j1 * h) + tgt;
            face_v = e * (face_v - j1 * face_y * h);
            facing = face;
        }
        pos += glm::vec2(vel.x, vel.z) * h;
        for (int i = 0; i < MotionSchema::kHorizons; ++i) {
            if (done[i] || t + 1e-5f < horizons[i]) continue;
            done[i] = true;
            ++next;
            out.pos[i] = world_to_facing(pos, in.facing_yaw);
            out.dir[i] = glm::vec2(std::sin(facing), -std::cos(facing));
            if (horizons[i] >= max_h - 1e-5f) out.vel_end = world_to_facing(glm::vec2(vel.x, vel.z), in.facing_yaw);
        }
    }
    return out;
}

}  // namespace vibe::anim
