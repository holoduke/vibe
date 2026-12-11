// SWAY in the engine: the MetaHuman cast's loose cloth and long hair (engine/sway.h - the method and the solver;
// tools/character/make_mh_people.py "SWAY" - the chains and the skin; docs/ARCHITECTURE.md "Sway").
//   sway_init   reads assets/people_mh/mh_<who>_body[_<outfit>].sway and mh_<who>_hair.sway
//   sway_rows   called by body_push_pose when a MetaHuman's rows are complete: the chains' rows after them - simulated
//               for the people near the eye whose caller said who they are (sway_pending_), on the body for the rest
// VIBE_NO_SWAY=1: nobody is simulated (everything rigid, as before). VIBE_SWAY_WIND=<x>: the wind's share (0.5).
// VIBE_LOG_SWAY=1: every 300 frames how many were simulated / carried and the time it took.
#include "engine/vk_engine.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/sway.h"
#include "engine/people_caps.h"
#include "engine/seg_pack.h"
#include "engine/sway.h"
#include "engine/log.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <unordered_map>

namespace vibe {

namespace pk = people_caps;

struct VulkanEngine::SwayState {
    sway::Def def[kMhIds][1 + mhp::kMaxOutfits];      // per identity and outfit: the outfit's chains and the hair's
    bool any[kMhIds] = {};
    struct Live { sway::State s; uint64_t frame = 0; };
    std::unordered_map<uint32_t, Live> live;
    std::array<int, pk::kJoints> bone{};              // people_caps' joints on the canonical skeleton
    glm::vec3 head_top{ 0.0f };                       // the head's tail from its joint (the soldier's)
    bool off = false, log = false;
    float wind = 0.5f;
    // scratch
    std::vector<glm::vec3> t, tw, pos;
    std::vector<glm::mat3> tilt;
    // what it cost (VIBE_LOG_SWAY)
    uint64_t frame = 0;
    double ms = 0.0, ms_sum = 0.0, ms_max = 0.0;
    int sim = 0, rigid = 0, sim_sum = 0, rigid_sum = 0, frames = 0;
};

void VulkanEngine::sway_init() {
    sway_shutdown();
    if (!people_ || body_bones_.empty()) return;
    PeopleState& P = *people_;
    SwayState& S = *(sway_ = new SwayState());
    S.off = std::getenv("VIBE_NO_SWAY") != nullptr;      // VIBE_NO_SWAY=1: loose cloth and long hair are carried rigidly by the body, as before 2026-12-09 (to compare)
    S.log = std::getenv("VIBE_LOG_SWAY") != nullptr;     // VIBE_LOG_SWAY=1: every 300 frames how many people's cloth and hair were simulated / carried, and the CPU time
    if (const char* w = std::getenv("VIBE_SWAY_WIND")) S.wind = float(std::atof(w));      // VIBE_SWAY_WIND=<x>: how much of the game's wind cloth and hair take (0.5)
    for (int j = 0; j < pk::kJoints; ++j) {
        S.bone[size_t(j)] = body_bone(std::string(pk::kJointBone[j]).c_str());
        if (S.bone[size_t(j)] < 0) { sway_shutdown(); return; }
    }
    const size_t head = size_t(S.bone[pk::Head]);
    S.head_top = body_bones_[head].tail - body_bones_[head].head;
    int chains = 0, people = 0;
    for (int k = 0; k < kMhIds; ++k) {
        if (!P.mh_ok[k] || P.build_joints[kBuildMh + k].size() < body_bones_.size()) continue;
        const std::string who = "assets/people_mh/mh_" + P.mh_name[k];
        const std::vector<glm::vec3>& g = P.build_joints[kBuildMh + k];
        auto read = [&](const std::string& file, sway::Def& d) {
            std::vector<uint8_t> text;
            std::string why;
            if (!segpack::read_file_or_packed(file, text)) return false;
            if (!sway::parse(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()), body_scale_, d, &why)) {
                log::warnf("[sway] %s: %s - carried rigidly", file.c_str(), why.c_str());
                d = sway::Def{};
                return false;
            }
            return true;
        };
        sway::Def hair;
        read(who + "_hair.sway", hair);
        std::array<glm::vec3, pk::kJoints> J{};
        for (int j = 0; j < pk::kJoints; ++j) J[size_t(j)] = g[size_t(S.bone[size_t(j)])] + (j == pk::HeadTop ? S.head_top : glm::vec3(0.0f));
        const std::array<pk::Capsule, pk::kCaps> caps = pk::capsules(J, pk::girth(kBuildMh + k));
        for (int o = 0; o <= mhp::kMaxOutfits; ++o) {
            sway::Def& d = S.def[k][o];
            if (o == 0) read(who + "_body.sway", d);
            else if (size_t(o - 1) < P.mh_rig[k].outfits.more.size()) read(who + "_body_" + P.mh_rig[k].outfits.more[size_t(o - 1)].name + ".sway", d);
            else continue;
            sway::append(d, hair);
            if (d.empty()) continue;
            sway::fit_clearance(d, caps.data());
            S.any[k] = true;
            chains += int(d.c.size());
        }
        people += S.any[k] ? 1 : 0;
    }
    log::infof("[sway] %d of the cast have loose cloth or long hair (%d chains over their outfits)%s", people, chains, S.off ? " - VIBE_NO_SWAY: carried rigidly" : "");
}

void VulkanEngine::sway_shutdown() {
    delete sway_;
    sway_ = nullptr;
    sway_pending_ = nullptr;
}

// Who `a` is for the sway (npc_world.cpp, ragdoll.cpp set sway_pending_ to it round body_push_pose).
bool VulkanEngine::sway_ctx(uint32_t key, int build, uint32_t person, uint8_t dress, const glm::mat4& model, float dt, bool near_eye, SwayCtx& out) const {
    const int mh = mh_of_build(build);
    if (!sway_ || mh < 0 || !sway_->any[mh]) return false;
    out = SwayCtx{ key, 0, model, 1.0f, dt, near_eye };
    if (person) {
        const PersonLook L = people_look(person, dress);
        if (L.mh == mh) out.outfit = mh_outfit_of_slot(L.outfit);
        out.model = model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
        out.wide = L.width;
    } else out.outfit = mh_outfit_of_slot(people_mh_player_look(mh, key == 0xFFFFFFF0u ? player_outfit_now() : 0).outfit);      // (a player: the local one's chosen outfit (player_body.cpp's key), else its first - or the test hook's, VIBE_PLAYER_MH_OUTFIT)
    return true;
}

void VulkanEngine::sway_rows(int build, std::vector<glm::vec4>& rows) {
    const int mh = mh_of_build(build);
    if (!sway_ || mh < 0 || !sway_->any[mh]) return;
    SwayState& S = *sway_;
    const SwayCtx* ctx = sway_pending_;
    const sway::Def& d = S.def[mh][ctx ? std::clamp(ctx->outfit, 0, int(mhp::kMaxOutfits)) : 0];
    if (d.empty()) return;
    const auto t0 = std::chrono::steady_clock::now();
    if (S.frame != frame_number_) {
        if (S.log) {
            S.ms_sum += S.ms; S.ms_max = std::max(S.ms_max, S.ms); S.sim_sum += S.sim; S.rigid_sum += S.rigid;
            if (++S.frames >= 300) {
                log::infof("[sway] a frame: %.1f people simulated, %.1f carried, %.4f ms (worst frame %.4f ms); %zu states", double(S.sim_sum) / S.frames,
                           double(S.rigid_sum) / S.frames, S.ms_sum / S.frames, S.ms_max, S.live.size());
                S.ms_sum = S.ms_max = 0.0; S.sim_sum = S.rigid_sum = S.frames = 0;
            }
        }
        S.ms = 0.0; S.sim = S.rigid = 0;
        S.frame = frame_number_;
        if ((frame_number_ & 255u) == 0)          // (who was not posed for two seconds: forgotten - a reset when seen again)
            for (auto it = S.live.begin(); it != S.live.end();) it = frame_number_ - it->second.frame > 240 ? S.live.erase(it) : std::next(it);
    }
    rows.resize(std::max(rows.size(), size_t(d.last_row()) * 3), glm::vec4(0.0f));
    sway::targets(d, rows, S.t);
    auto found = ctx && ctx->key && !S.off ? S.live.find(ctx->key) : S.live.end();
    const bool simulate = ctx && ctx->key && !S.off && (ctx->near_eye || found != S.live.end());
    if (!simulate) {
        sway::write_rows(d, S.t, rows);
        ++S.rigid;
    } else {
        SwayState::Live& L = found != S.live.end() ? found->second : S.live[ctx->key];
        if (frame_number_ - L.frame > 4 && L.frame) L.s.live = false;      // (not posed for some frames: start again on the body)
        L.frame = frame_number_;
        const glm::mat4& M = ctx->model;
        const size_t n = d.p.size();
        S.tw.resize(n); S.tilt.resize(n);
        glm::mat3 Mr(M);
        const float unit = glm::length(Mr[1]);
        for (int c = 0; c < 3; ++c) Mr[c] = glm::normalize(Mr[c]);
        for (size_t i = 0; i < n; ++i) {
            S.tw[i] = glm::vec3(M * glm::vec4(S.t[i], 1.0f));
            const sway::Particle& p = d.p[i];
            int best = 0;
            for (int q = 1; q < 4; ++q) if (p.w[q] > p.w[best]) best = q;
            S.tilt[i] = Mr * sway::row_turn(&rows[size_t(p.bone[best]) * 3]) * glm::transpose(Mr);
        }
        // the person's capsules of this pose, in the world (people_caps.h: the same the light uses)
        const std::vector<glm::vec3>& g = people_->build_joints[build];
        std::array<glm::vec3, pk::kJoints> J{};
        for (int j = 0; j < pk::kJoints; ++j) {
            const size_t b = size_t(S.bone[size_t(j)]);
            J[size_t(j)] = glm::vec3(M * glm::vec4(sway::row_point(&rows[b * 3], g[b] + (j == pk::HeadTop ? S.head_top : glm::vec3(0.0f))), 1.0f));
        }
        const std::array<pk::Capsule, pk::kCaps> caps = pk::capsules(J, pk::girth(build) * ctx->wide * unit);
        sway::Env env;
        env.wind = glm::vec3(wind_vel_.x, 0.0f, wind_vel_.z) * S.wind;
        env.time = anim_time_;
        sway::step(d, L.s, S.tw, S.tilt, caps.data(), sway::kCapGrow, unit, env, ctx->dt, ctx->near_eye);
        sway::blended(L.s, S.tw, S.pos);
        const glm::mat4 Mi = glm::inverse(M);
        for (size_t i = 0; i < n; ++i) S.pos[i] = glm::vec3(Mi * glm::vec4(S.pos[i], 1.0f));
        sway::write_rows(d, S.pos, rows);
        ++S.sim;
        if (!ctx->near_eye && L.s.blend <= 0.0f) S.live.erase(ctx->key);      // (eased back onto the body: no state, no cost)
    }
    S.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace vibe
