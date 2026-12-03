#pragma once
// VIBE_LOG_NPC_ANIM=1: THE TRANSITION LOG of the NPC people's animation (2026-12-02, the owner:
// "sometimes somebody sits down twice, or moves erratically").
//
// For every body npc_pose poses (npc_world.cpp), each frame it is really posed:
//   * a line for every change of what it is told - pose, act, style, mood, the clip, the clip over part
//     of the body, the seat pose on / off, the level of detail - with this machine's time;
//   * a SPIKE line when a joint of the body turns faster than kSpinMax in the world, or the hips move
//     faster than the person walks plus kHipsSlack: what changed in the last 0.3 s is printed with it
//     (that is the cause: an un-blended change of clip, frame or level);
//   * a RE-SIT when a person begins to sit down on a seat it began to get up from less than 20 s before;
// and every 10 s a census: changes a person-minute, clip changes a person-second, spikes, the fastest
// joint, re-sits. Only this file and the hook in npc_pose; nothing here changes what is shown.
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "anim/character_animator.h"
#include "engine/log.h"
#include "npc/npc.h"

namespace vibe::npc_anim_log {

constexpr float kSpinMax = 14.0f;       // rad/s: faster than any limb of somebody who is not running turns
constexpr float kHipsSlack = 2.2f;      // m/s over the person's own speed

struct Track {
    int pose = -1, act = -1, style = -1, mood = -1, clip = -2, layer = -2, lod = -1, seated = -1;
    glm::vec3 hips{0.0f};
    std::vector<glm::quat> rot;
    std::vector<glm::quat> mrot;         // (the same in the model's own frame: what the animator did, the body's turn left out)
    float yaw = 0.0f;                    // the model frame's heading
    double last_change = -1e9, up_at = -1e9, seen = -1e9;
    uint32_t mm_switches = 0;            // the animator's motion-matching switches so far
    glm::vec3 up_aim{0.0f};
    std::string recent;                  // what changed in the last 0.3 s
};

struct Census {
    double person_s = 0.0, matched_s = 0.0;
    long mm_switches = 0;                // motion-matching jumps (walking and standing without a clip)
    long changes = 0, clip_changes = 0, spikes = 0, resits = 0, sit_downs = 0;
    float worst_spin = 0.0f; std::string worst_what;
};

inline bool on() { static const bool b = std::getenv("VIBE_LOG_NPC_ANIM") != nullptr; return b; }

struct Log {
    std::unordered_map<uint32_t, Track> tracks;
    Census c;
    double next_census = 10.0;

    // One body after it was posed. `dt`: the time this pose covers (a skipped frame's included).
    void body(uint32_t id, const npc::View& v, const anim::CharacterAnimationInput& in, const glm::mat4& model,
              const anim::CharacterAnimator& an, double now, float dt) {
        Track& t = tracks[id];
        const bool fresh = now - t.seen > 0.5;          // (not posed for a while: its old numbers say nothing)
        t.seen = now;
        const auto& rt = *an.set().runtime;
        auto clip_name = [&](int clip) { return clip >= 0 && clip < rt.num_clips() ? rt.clip(anim::ClipId(clip)).name.c_str() : (clip == -1 ? "-" : "?"); };
        const int clip = in.action_clip, layer = in.layer_clip, seated = in.seated ? 1 : 0;
        const int mood = int(v.mood), pose = int(v.pose), act = int(v.act), style = int(v.style);
        char line[768];
        std::string what;
        auto change = [&](const char* nm, int from, int to, const char* a = nullptr, const char* b = nullptr) {
            if (fresh || from == to) return;
            char buf[160];
            if (a) std::snprintf(buf, sizeof buf, " %s %s->%s", nm, a, b);
            else std::snprintf(buf, sizeof buf, " %s %d->%d", nm, from, to);
            what += buf;
        };
        change("pose", t.pose, pose); change("act", t.act, act); change("style", t.style, style); change("mood", t.mood, mood);
        if (!fresh && t.clip != clip) { std::string a = clip_name(t.clip), b = clip_name(clip); change("clip", t.clip, clip, a.c_str(), b.c_str()); if (act == 0 && t.act == act) ++c.clip_changes; }
        if (!fresh && t.layer != layer) { std::string a = clip_name(t.layer), b = clip_name(layer); change("layer", t.layer, layer, a.c_str(), b.c_str()); }
        change("seated", t.seated, seated); change("lod", t.lod, in.lod);
        if (!what.empty()) {
            ++c.changes;
            log::infof("[npc-anim] %.2f person %u%s", now, id, what.c_str());
            if (now - t.last_change > 0.3) t.recent.clear();
            t.recent += what; t.last_change = now;
        } else if (now - t.last_change > 0.3) t.recent.clear();
        // re-sits
        if (!fresh && act != t.act && v.act == npc::Act::SitDown) {
            ++c.sit_downs;
            if (now - t.up_at < 20.0 && glm::distance(v.aim, t.up_aim) < 0.5f) {
                ++c.resits;
                log::infof("[npc-anim] %.2f person %u RE-SIT: sits down again %.1f s after it began to get up from the same seat", now, id, now - t.up_at);
            }
        }
        if (!fresh && act != t.act && v.act == npc::Act::StandUp) { t.up_at = now; t.up_aim = v.aim; }
        // the world motion of the body's joints
        const anim::Rig& rig = rt.rig();
        const auto& M = an.model();
        const glm::mat3 R0(model);
        const int roles = int(anim::Role::Count);
        if (int(t.rot.size()) != roles) { t.rot.assign(size_t(roles), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)); }
        const int hj = rig[anim::Role::Hips];
        const glm::vec3 hips = hj >= 0 && size_t(hj) < M.size() ? glm::vec3(model * M[size_t(hj)][3]) : glm::vec3(model[3]);
        float spin = 0.0f; int spin_j = -1;
        std::vector<glm::quat> rot(static_cast<size_t>(roles), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        std::vector<glm::quat> mrot(static_cast<size_t>(roles), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        if (t.mrot.size() != size_t(roles)) t.mrot.assign(size_t(roles), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        const float yaw = std::atan2(model[2][0], model[2][2]);
        for (int r = 1; r < roles; ++r) {
            const int j = rig[anim::Role(r)];
            if (j < 0 || size_t(j) >= M.size()) continue;
            glm::mat3 W = R0 * glm::mat3(M[size_t(j)]);
            for (int k = 0; k < 3; ++k) W[k] = glm::normalize(W[k]);
            rot[size_t(r)] = glm::quat_cast(W);
            { glm::mat3 Mj(M[size_t(j)]); for (int k = 0; k < 3; ++k) Mj[k] = glm::normalize(Mj[k]); mrot[size_t(r)] = glm::quat_cast(Mj); }
            if (!fresh && t.lod >= 0 && t.lod < 3 && in.lod < 3 && dt > 1e-4f) {
                const glm::quat d = rot[size_t(r)] * glm::inverse(t.rot[size_t(r)]);
                const float ang = 2.0f * std::acos(std::min(std::abs(d.w), 1.0f));
                const float w = ang / dt;
                if (w > spin) { spin = w; spin_j = r; }
            }
        }
        const float hv = (!fresh && t.lod >= 0 && t.lod < 3 && dt > 1e-4f) ? glm::length(hips - t.hips) / dt : 0.0f;
        const bool running = v.pose == npc::Pose::Run;
        if (!running && (spin > kSpinMax || hv > std::abs(v.speed) + kHipsSlack)) {
            ++c.spikes;
            // (round 4, 2026-12-03: how much of it is the joint in the model's own frame, and how fast the frame itself turns)
            float own = 0.0f, turn = 0.0f;
            if (spin_j > 0 && dt > 1e-4f) {
                const glm::quat d = mrot[size_t(spin_j)] * glm::inverse(t.mrot[size_t(spin_j)]);
                own = 2.0f * std::acos(std::min(std::abs(d.w), 1.0f)) / dt;
                turn = std::abs(std::remainder(yaw - t.yaw, 6.2831853f)) / dt;
            }
            char extra[96];
            std::snprintf(extra, sizeof extra, " (own %.1f, the frame turns %.1f rad/s)", double(own), double(turn));
            std::snprintf(line, sizeof line, "[npc-anim] %.2f person %u SPIKE: %s %.1f rad/s%s, hips %.2f m/s (walks %.2f); pose %d act %d (%.2f s) clip %s lod %d seated %d; hands held %u (%.2f / %.2f), on a counter %.2f / %.2f, right grip (%.2f %.2f %.2f); changed:%s",
                          now, id, spin_j > 0 ? anim::role_name(anim::Role(spin_j)) : "-", double(spin), extra, double(hv), double(v.speed), pose, act, double(v.act_t),
                          clip_name(clip), in.lod, seated, unsigned(in.hold_hands), double(an.hold_weight(0)), double(an.hold_weight(1)), double(an.rest_weight(0)), double(an.rest_weight(1)),
                          double(in.hold_grip[1].x), double(in.hold_grip[1].y), double(in.hold_grip[1].z), t.recent.empty() ? " nothing" : t.recent.c_str());
            log::infof("%s", line);
        }
        if (!running && spin > c.worst_spin) {
            c.worst_spin = spin;
            std::snprintf(line, sizeof line, "%s of person %u (clip %s, changed:%s)", spin_j > 0 ? anim::role_name(anim::Role(spin_j)) : "-", id, clip_name(clip), t.recent.empty() ? " nothing" : t.recent.c_str());
            c.worst_what = line;
        }
        {   // motion matching: its jumps while it has the body (no clip, not seated)
            const uint32_t sw = an.debug().switches;
            if (!fresh && clip < 0 && !in.seated && in.lod < 3) { c.mm_switches += long(sw - t.mm_switches); c.matched_s += double(dt); }
            t.mm_switches = sw;
        }
        t.rot.swap(rot); t.hips = hips;
        t.mrot.swap(mrot); t.yaw = yaw;
        t.pose = pose; t.act = act; t.style = style; t.mood = mood; t.clip = clip; t.layer = layer; t.seated = seated; t.lod = in.lod;
        c.person_s += double(dt);
        if (now >= next_census) {
            next_census = now + 10.0;
            const double pm = std::max(c.person_s / 60.0, 1e-6);
            log::infof("[npc-anim] census at %.0f s: %.1f person-minutes posed, %.2f changes a person-minute, %.3f clip changes a person-second, %ld spikes (%.2f a person-minute), %ld sit-downs, %ld re-sits; motion matching %.2f jumps a second (%.1f s matched); fastest joint %.1f rad/s: %s",
                       now, pm, double(c.changes) / pm, double(c.clip_changes) / std::max(c.person_s, 1e-6), c.spikes, double(c.spikes) / pm, c.sit_downs, c.resits,
                       double(c.mm_switches) / std::max(c.matched_s, 1e-6), c.matched_s, double(c.worst_spin), c.worst_what.c_str());
        }
    }
};

inline Log& get() { static Log l; return l; }

}  // namespace vibe::npc_anim_log
