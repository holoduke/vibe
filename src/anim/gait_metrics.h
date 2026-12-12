#pragma once
// GAIT METRICS (2026-12-12, agent "animlab"): the numbers a viewer judges a walk by, measured live while a character
// moves - pure maths, no engine types, so the game's animation lab (vk_engine/player/animlab.cpp), an offline harness
// (tools/anim) and the unit tests (tests/anim/test_animlab.cpp) share ONE definition of each.
//
//   foot slide     a planted foot's speed over the ground (cm/s). Planted = the clip says the foot is down (the
//                  animator's contact flag) AND the foot is within kPlantBand of the lowest it has been over its
//                  own ground lately (that floor creeps up at kLowRise) - the same rule as vibe_animbench `slide` (a capture's foot that is down
//                  but lifted by IK or a step is not counted). Mean over the planted frames, and the worst frame.
//   hip wobble     the hips' sideways offset in the body's own frame (model x), its spread about its own mean:
//                  RMS and peak to peak (cm). A clean walk sways a few cm; a drunk-looking one 6+.
//   rates          events per second over the run: the motion matcher's jumps to another clip (from its
//                  cumulative counter), the mirrored flag flipping.
//   pose pop       the largest change of a joint's VELOCITY between two frames, as a distance at 60 Hz (cm):
//                  |v_t - v_{t-1}| / 60, v in model space (m/s). Smooth motion stays near 1 cm at a run's hands;
//                  a pop (a blend that snaps, an IK target that jumps) is 5-20 cm. Frames with dt outside
//                  (1/400 .. 1/10 s) are skipped (a hitch is not the animation's fault).
//   share          a yes/no per frame as a percentage (MotionBricks active).
//   angle          mean and worst of an angle (degrees): the barrel's line against the way to the crosshair.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vibe::anim::gait {

inline constexpr float kPlantBand = 0.03f;     // m over the foot's lowest: still planted
inline constexpr float kLowRise = 0.05f;       // m/s the "lowest" creeps up, so one low frame (a dip, a slope) is forgotten within a second or so
inline constexpr float kMinDt = 1.0f / 400.0f, kMaxDt = 1.0f / 10.0f;

inline bool dt_ok(float dt) { return dt >= kMinDt && dt <= kMaxDt; }

// A planted foot moving over the ground.
struct FootSlide {
    float low[2] = { 1e9f, 1e9f };      // the lowest each foot has been over its ground (m)
    bool  was[2] = { false, false };    // planted the frame before
    glm::vec2 last[2]{};
    double sum = 0.0;                   // cm/s summed over planted frame pairs
    int    n = 0, frames = 0, planted_frames = 0;
    float  worst = 0.0f;                // cm/s
    // foot k at world position `p` (y up), the ground under it `ground_y`, the clip's contact flag.
    void add(int k, glm::vec3 p, float ground_y, bool contact, float dt) {
        const float h = p.y - ground_y;
        low[k] = std::min(low[k] + (dt_ok(dt) ? kLowRise * dt : 0.0f), h);
        const bool planted = contact && h <= low[k] + kPlantBand;
        ++frames;
        if (planted) ++planted_frames;
        const glm::vec2 xz(p.x, p.z);
        if (planted && was[k] && dt_ok(dt)) {
            const float v = glm::length(xz - last[k]) / dt * 100.0f;
            sum += v; ++n; worst = std::max(worst, v);
        }
        was[k] = planted;
        last[k] = xz;
    }
    float mean_cm_s() const { return n ? float(sum / n) : 0.0f; }
    float planted_pct() const { return frames ? 100.0f * float(planted_frames) / float(frames) : 0.0f; }
};

// A value's spread about its own mean (Welford): the hips' sideways sway.
struct Wobble {
    double mean = 0.0, m2 = 0.0;
    int n = 0;
    float lo = 1e9f, hi = -1e9f;
    void add(float x) {
        ++n;
        const double d = double(x) - mean;
        mean += d / n;
        m2 += d * (double(x) - mean);
        lo = std::min(lo, x); hi = std::max(hi, x);
    }
    float rms_cm() const { return n > 1 ? float(std::sqrt(m2 / n)) * 100.0f : 0.0f; }
    float p2p_cm() const { return n ? (hi - lo) * 100.0f : 0.0f; }
};

// Events per second: from a cumulative counter (add_count) or a flag that flips (add_flag).
struct Rate {
    double time = 0.0;
    uint32_t events = 0, last_count = 0;
    bool have = false, last_flag = false;
    void add_count(uint32_t cumulative, float dt) {
        if (have && cumulative >= last_count) events += cumulative - last_count;
        last_count = cumulative; have = true; time += dt;
    }
    void add_flag(bool f, float dt) {
        if (have && f != last_flag) ++events;
        last_flag = f; have = true; time += dt;
    }
    float per_s() const { return time > 1e-6 ? float(events / time) : 0.0f; }
};

// The largest change of a joint's velocity between two frames, as cm at 60 Hz.
struct PosePop {
    std::vector<glm::vec3> p0, v0;
    bool have_p = false, have_v = false;
    float worst = 0.0f;
    int worst_joint = -1;
    void add(std::span<const glm::vec3> joints, float dt) {
        if (!dt_ok(dt) || joints.size() != p0.size()) {     // (a hitch or the first frame: start again from here)
            p0.assign(joints.begin(), joints.end()); have_p = true; have_v = false; return;
        }
        std::vector<glm::vec3> v(joints.size());
        for (size_t i = 0; i < joints.size(); ++i) v[i] = (joints[i] - p0[i]) / dt;
        if (have_v)
            for (size_t i = 0; i < joints.size(); ++i) {
                const float pop = glm::length(v[i] - v0[i]) / 60.0f * 100.0f;
                if (pop > worst) { worst = pop; worst_joint = int(i); }
            }
        v0 = std::move(v); have_v = true;
        p0.assign(joints.begin(), joints.end());
    }
};

struct Share {
    int yes = 0, n = 0;
    void add(bool b) { yes += b ? 1 : 0; ++n; }
    float pct() const { return n ? 100.0f * float(yes) / float(n) : 0.0f; }
};

struct AngleStat {
    double sum = 0.0;
    int n = 0;
    float worst = 0.0f;
    void add(float deg) { sum += deg; ++n; worst = std::max(worst, deg); }
    float mean() const { return n ? float(sum / n) : 0.0f; }
};

// The angle (degrees) at `from` between the direction `dir` and the way to `target`; 0 when target is at `from`.
inline float angle_to_deg(glm::vec3 from, glm::vec3 dir, glm::vec3 target) {
    const glm::vec3 t = target - from;
    const float lt = glm::length(t), ld = glm::length(dir);
    if (lt < 1e-4f || ld < 1e-6f) return 0.0f;
    return glm::degrees(std::acos(std::clamp(glm::dot(dir / ld, t / lt), -1.0f, 1.0f)));
}

// What one run of a scenario measured.
struct Report {
    FootSlide slide;
    Wobble hips;
    Rate switches, flips;
    PosePop pop;
    Share mbricks;
    AngleStat aim;
    float seconds = 0.0f, speed_sum = 0.0f;
    int frames = 0;
    float mean_speed() const { return frames ? speed_sum / float(frames) : 0.0f; }
};

}  // namespace vibe::anim::gait
