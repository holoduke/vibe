#pragma once
// THE MOTION HARNESS'S METER (2026-12-12, agent "gait2"): one drawn frame of the animator at a time -> the animation lab's
// numbers (anim/gait_metrics.h: the SAME definitions, fed the way vk_engine/player/animlab.cpp feeds them) plus two of
// its own:
//   turn pop    the largest change of a body joint's per-frame TURN (local rotation) between two frames, degrees - it
//               sees a knee that snaps about a still foot, which a position pop of the ankle does not (gait2 found the
//               legs' IK stop this way)
//   knee        the mean bend of the straighter knee (the leg the body stands on), degrees - the upright posture of
//               c23fe74c must not be given away by a fix to the motion
#include "anim/character_animator.h"
#include "anim/gait_metrics.h"

#include <map>
#include <span>
#include <string>
#include <vector>

namespace vibe::anim::gait {

struct Metrics {
    int   frames = 0;
    float speed = 0.0f;                                  // mean ground speed, m/s
    float slide = 0.0f, slide_worst = 0.0f, planted = 0.0f;   // cm/s, cm/s, % of foot-frames (gait_metrics.h FootSlide)
    float hip_rms = 0.0f, hip_p2p = 0.0f;                // cm (Wobble)
    float switches_ps = 0.0f, flips_ps = 0.0f;           // (Rate)
    float pop_cm = 0.0f;                                 // (PosePop, the lab's joints)
    std::string pop_joint;
    float turn_pop = 0.0f, turn_pop_p99 = 0.0f;          // degrees (above)
    std::string turn_pop_joint;
    float turn_pop_time = 0.0f;
    float knee_deg = 0.0f;
    float mbricks = 0.0f;                                // % of frames (the caller's: Share)
    std::string top_clip;                                // the clip played most, with its share
};

class GaitMeter {
public:
    using GroundFn = float (*)(void* user, float x, float z);

    explicit GaitMeter(const IAnimationRuntime& rt) : rt_(rt) {
        const SkeletonDef& sk = rt.skeleton();
        hips_ = sk.find("Hips");
        foot_[0] = sk.find("LeftFoot"); foot_[1] = sk.find("RightFoot");
        up_[0] = sk.find("LeftUpLeg"); up_[1] = sk.find("RightUpLeg");
        lo_[0] = sk.find("LeftLeg"); lo_[1] = sk.find("RightLeg");
        for (const char* n : { "Hips", "Spine2", "Neck", "Head", "LeftArm", "RightArm", "LeftForeArm", "RightForeArm", "LeftHand", "RightHand",
                               "LeftUpLeg", "RightUpLeg", "LeftLeg", "RightLeg", "LeftFoot", "RightFoot" })      // (animlab.cpp's list)
            if (const int j = sk.find(n); j >= 0) { pop_j_.push_back(j); }
        for (int j = 1; j < sk.size(); ++j) if (body_joint(sk.names[size_t(j)])) body_.push_back(j);
        prev_r_.resize(size_t(sk.size()));
        prev2_r_.resize(size_t(sk.size()));
    }

    // One drawn frame. `feet`, `yaw`: where the model stands (world; model -z forward). `count`: false in a run-up (the
    // state goes on, nothing is added). `t`: a clock for the report. `mbricks`: the policy hands this frame to the model.
    void frame(std::span<const glm::mat4> model, std::span<const Transform> local, glm::vec3 feet, float yaw, const AnimDebug& g,
               float ground_speed, float dt, bool count, float t = 0.0f, GroundFn ground = nullptr, void* gu = nullptr, bool mbricks = false) {
        const glm::vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
        auto to_world = [&](glm::vec3 m) { return feet + right * m.x + glm::vec3(0.0f, m.y, 0.0f) - fwd * m.z; };
        // per-frame turns (always: the state runs through the run-up)
        last_pop_ = 0.0f; last_turn_ = 0.0f; last_pop_joint_ = -1;
        for (int j : body_) {
            const glm::quat q = local[size_t(j)].r;
            if (have_ >= 1) {
                const glm::vec3 a1 = quat_to_scaled_axis(q * glm::inverse(prev_r_[size_t(j)]));
                last_turn_ = std::max(last_turn_, glm::degrees(glm::length(a1)));
                if (have_ >= 2) {
                    const glm::vec3 a0 = quat_to_scaled_axis(prev_r_[size_t(j)] * glm::inverse(prev2_r_[size_t(j)]));
                    const float pj = glm::degrees(glm::length(a1 - a0));
                    if (pj > last_pop_) { last_pop_ = pj; last_pop_joint_ = j; }
                }
            }
            prev2_r_[size_t(j)] = prev_r_[size_t(j)];
            prev_r_[size_t(j)] = q;
        }
        have_ = std::min(have_ + 1, 2);
        last_knee_ = 180.0f;
        for (int s = 0; s < 2; ++s) {
            if (up_[s] < 0 || lo_[s] < 0 || foot_[s] < 0) continue;
            const glm::vec3 a(model[size_t(up_[s])][3]), b(model[size_t(lo_[s])][3]), c(model[size_t(foot_[s])][3]);
            const glm::vec3 u = b - a, w = c - b;
            if (glm::dot(u, u) < 1e-8f || glm::dot(w, w) < 1e-8f) continue;
            last_knee_ = std::min(last_knee_, glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(u), glm::normalize(w)), -1.0f, 1.0f))));
        }
        joints_.clear();
        for (int j : pop_j_) joints_.push_back(glm::vec3(model[size_t(j)][3]));
        if (!count) {
            // (the lab's measures start fresh at the first counted frame - as animlab.cpp starts them after its settling)
            return;
        }
        // ---- the lab's numbers (animlab.cpp animlab_after_pose) ----
        R_.seconds += dt; ++R_.frames;
        R_.speed_sum += ground_speed;
        for (int k = 0; k < 2; ++k) {
            if (foot_[k] < 0) continue;
            const glm::vec3 p = to_world(glm::vec3(model[size_t(foot_[k])][3]));
            R_.slide.add(k, p, ground ? ground(gu, p.x, p.z) : feet.y, g.contact[k], dt);
        }
        if (hips_ >= 0) R_.hips.add(model[size_t(hips_)][3].x);
        R_.switches.add_count(g.switches, dt);
        R_.flips.add_flag(g.mirrored, dt);
        R_.pop.add(joints_, dt);
        R_.mbricks.add(mbricks);
        // ---- and the harness's own ----
        if (last_pop_joint_ >= 0 && last_pop_ > turn_pop_) { turn_pop_ = last_pop_; turn_pop_joint_ = last_pop_joint_; turn_pop_time_ = t; }
        pops_.push_back(last_pop_);
        if (last_knee_ < 179.0f) { knee_ += last_knee_; ++knee_n_; }
        ++clips_[g.clip];
    }

    float last_pop() const { return last_pop_; }
    float last_turn() const { return last_turn_; }
    int   last_pop_joint() const { return last_pop_joint_; }
    float last_knee() const { return last_knee_; }
    const Report& report() const { return R_; }

    Metrics result() const {
        Metrics m;
        m.frames = R_.frames;
        m.speed = R_.mean_speed();
        m.slide = R_.slide.mean_cm_s(); m.slide_worst = R_.slide.worst; m.planted = R_.slide.planted_pct();
        m.hip_rms = R_.hips.rms_cm(); m.hip_p2p = R_.hips.p2p_cm();
        m.switches_ps = R_.switches.per_s(); m.flips_ps = R_.flips.per_s();
        m.pop_cm = R_.pop.worst;
        if (R_.pop.worst_joint >= 0 && size_t(R_.pop.worst_joint) < pop_j_.size()) m.pop_joint = rt_.skeleton().names[size_t(pop_j_[size_t(R_.pop.worst_joint)])];
        m.mbricks = R_.mbricks.pct();
        m.turn_pop = turn_pop_;
        if (!pops_.empty()) {
            std::vector<float> v = pops_;
            std::sort(v.begin(), v.end());
            m.turn_pop_p99 = v[std::min(v.size() - 1, size_t(0.99f * float(v.size() - 1) + 0.5f))];
        }
        if (turn_pop_joint_ >= 0) { m.turn_pop_joint = rt_.skeleton().names[size_t(turn_pop_joint_)]; m.turn_pop_time = turn_pop_time_; }
        m.knee_deg = knee_n_ ? float(knee_ / knee_n_) : 0.0f;
        int best = -2, bn = 0;
        for (const auto& [c, cnt] : clips_) if (cnt > bn) { bn = cnt; best = c; }
        if (best >= 0) m.top_clip = rt_.clip(best).name + " " + std::to_string(100 * bn / std::max(R_.frames, 1)) + "%";
        return m;
    }

private:
    static bool body_joint(const std::string& n) {
        for (const char* s : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw", "Tongue", "Teeth", "Cheek", "Lip", "Nose", "Ear", "Twist", "Root" })
            if (n.find(s) != std::string::npos) return false;
        return true;
    }
    const IAnimationRuntime& rt_;
    int hips_ = -1, foot_[2] = { -1, -1 }, up_[2] = { -1, -1 }, lo_[2] = { -1, -1 };
    std::vector<int> body_, pop_j_;
    std::vector<glm::vec3> joints_;
    std::vector<glm::quat> prev_r_, prev2_r_;
    int have_ = 0, last_pop_joint_ = -1, turn_pop_joint_ = -1, knee_n_ = 0;
    float last_pop_ = 0.0f, last_turn_ = 0.0f, last_knee_ = 0.0f, turn_pop_ = 0.0f, turn_pop_time_ = 0.0f;
    double knee_ = 0.0;
    std::vector<float> pops_;
    std::map<int, int> clips_;
    Report R_;
};

}  // namespace vibe::anim::gait
