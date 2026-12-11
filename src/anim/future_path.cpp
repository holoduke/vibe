#include "anim/future_path.h"

#include <algorithm>
#include <cmath>

namespace vibe::anim {

namespace {
constexpr float kPi = 3.14159265f;
float wrap(float a) { return std::remainder(a, 2.0f * kPi); }
float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }
glm::vec2 dir_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
float max_horizon(const float* h) { float m = 0.0f; for (int i = 0; i < MotionSchema::kHorizons; ++i) m = std::max(m, h[i]); return m; }
}  // namespace

void path_at(const PathAhead& p, float shift, const MotionNow& now, float tq, glm::vec2& pos, glm::vec2& dir, float& speed) {
    // (the drawn body is the first sample, at -shift on the samples' clock)
    float     pt = -shift;
    glm::vec2 pp = now.pos;
    float     py = now.yaw;
    float     ps = glm::length(now.vel);
    if (tq <= pt) { pos = pp; dir = dir_of(py); speed = ps; return; }
    for (int i = 0; i < std::min(p.n, kPathAheadMax); ++i) {
        if (p.t[i] <= pt + 1e-4f) continue;                     // (already behind what is drawn: an old slot)
        const float y = glm::length(p.dir[i]) > 1e-4f ? yaw_of(p.dir[i]) : py;
        if (tq <= p.t[i]) {
            const float f = (tq - pt) / (p.t[i] - pt);
            pos = pp + (p.pos[i] - pp) * f;
            dir = dir_of(py + wrap(y - py) * f);
            speed = ps + (p.speed[i] - ps) * f;
            return;
        }
        pt = p.t[i]; pp = p.pos[i]; py = y; ps = p.speed[i];
    }
    // beyond the last sample: at the stop once it is reached, else straight on
    if (p.stop && p.stop_in >= 0.0f && tq >= p.stop_in) { pos = p.stop_pos; dir = glm::length(p.stop_dir) > 1e-4f ? glm::normalize(p.stop_dir) : dir_of(py); speed = 0.0f; return; }
    dir = dir_of(py);
    speed = ps;
    pos = pp + dir * (ps * (tq - pt));
}

Future future_from_path(const PathAhead& p, float shift, const MotionNow& now, const float* horizons, const FutureParams& prm) {
    Future f;
    f.planned = true;
    const float hmax = max_horizon(horizons);
    for (int i = 0; i < MotionSchema::kHorizons; ++i) {
        glm::vec2 pos, dir; float sp;
        path_at(p, shift, now, horizons[i] - shift, pos, dir, sp);
        f.traj.pos[i] = world_to_facing(pos - now.pos, now.yaw);
        f.traj.dir[i] = world_to_facing(dir, now.yaw);
        if (horizons[i] >= hmax - 1e-5f) f.traj.vel_end = world_to_facing(dir * sp, now.yaw);
    }
    {
        glm::vec2 pos, dir; float sp;
        path_at(p, shift, now, prm.wish_at - shift, pos, dir, sp);
        f.wish = dir * sp;
    }
    for (int i = 0; i < std::min(p.n, kPathAheadMax); ++i)
        if (p.t[i] > -shift && glm::length(p.dir[i]) > 1e-4f) f.bend = std::max(f.bend, std::abs(wrap(yaw_of(p.dir[i]) - now.yaw)));
    if (p.stop && p.stop_in >= 0.0f) {
        f.stop_in = std::max(p.stop_in + shift, 0.0f);
        f.stop_turn = glm::length(p.stop_dir) > 1e-4f ? wrap(yaw_of(p.stop_dir) - now.yaw) : 0.0f;
        f.bend = std::max(f.bend, std::abs(f.stop_turn));
    }
    return f;
}

Future future_from_motion(const MotionNow& now, const float* horizons, const FutureParams& prm) {
    Future f;
    const float s0 = glm::length(now.vel);
    const float head0 = s0 > 0.1f ? yaw_of(now.vel) : now.yaw;
    const float a = s0 > 0.05f ? std::clamp(now.accel, -prm.max_decel, prm.max_accel) : 0.0f;
    const float rate = std::clamp(now.yaw_rate, -6.0f, 6.0f);
    const float hold = std::max(prm.turn_hold, 0.05f);
    auto turned = [&](float t) { return rate * hold * (1.0f - std::exp(-t / hold)); };
    auto speed = [&](float t) { return std::max(s0 + a * t, 0.0f); };
    const float t_stop = a < -1e-4f ? s0 / -a : 1e30f;
    const float hmax = max_horizon(horizons);
    const float h = std::clamp(prm.step, 1.0f / 240.0f, 0.05f);
    glm::vec2 pos(0.0f);
    bool done[MotionSchema::kHorizons] = {};
    const int steps = int(std::ceil(hmax / h));
    for (int k = 1; k <= steps + 1; ++k) {
        const float t1 = float(k) * h, tm = t1 - 0.5f * h;
        pos += dir_of(head0 + turned(tm)) * (speed(tm) * h);
        for (int i = 0; i < MotionSchema::kHorizons; ++i) {
            if (done[i] || t1 + 1e-5f < horizons[i]) continue;
            done[i] = true;
            f.traj.pos[i] = world_to_facing(pos, now.yaw);
            f.traj.dir[i] = world_to_facing(dir_of(now.yaw + turned(horizons[i])), now.yaw);
            if (horizons[i] >= hmax - 1e-5f) f.traj.vel_end = world_to_facing(dir_of(head0 + turned(horizons[i])) * speed(horizons[i]), now.yaw);
        }
    }
    f.wish = dir_of(head0 + turned(prm.wish_at)) * speed(prm.wish_at);
    f.bend = std::abs(turned(1.4f));
    if (t_stop <= 1.4f) { f.stop_in = t_stop; f.stop_turn = turned(t_stop); }
    return f;
}

}  // namespace vibe::anim
