// People's capsules for the light (engine/people_caps.h: the rule and why; shaders/people_caps.glsl: the
// shade they give). Each frame the nearest people_caps::kPeople people within kRange of the eye who were posed
// this frame - the NPC world's, other players, bodies on the ground - each as kCaps capsules in world space,
// into the scene block: people_caps (two rows a capsule: a.xyz r, b.xyz), people_cbound (a sphere round
// each person's capsules), people_info.z = how many people.
#include "engine/vk_engine.h"
#include "engine/vk_engine/scene_ubo.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/people_caps.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>

namespace vibe {

namespace pk = people_caps;
static_assert(sizeof(SceneUBO::people_caps) == sizeof(glm::vec4) * 2 * pk::kCaps * pk::kPeople, "two rows a capsule");
static_assert(sizeof(SceneUBO::people_cbound) == sizeof(glm::vec4) * pk::kPeople, "a sphere a person");

void VulkanEngine::people_caps_fill(SceneUBO& d) {
    for (glm::vec4& v : d.people_caps) v = glm::vec4(0.0f);
    for (glm::vec4& v : d.people_cbound) v = glm::vec4(0.0f, -1e6f, 0.0f, 0.0f);
    d.people_info.z = 0.0f;
    // VIBE_OLD_PEOPLE_LIGHT=1: people's light as after round one (2b7d917f) - no fine occlusion, hair, skin / cloth /
    // leather finish or lamp shade by the capsules of round two (people_info.y 0.25: the shaders' p2 test)
    static const bool old2 = std::getenv("VIBE_OLD_PEOPLE_LIGHT") != nullptr;      // VIBE_OLD_PEOPLE_LIGHT=1: people lit as after round one of 2026-12-07 (to compare round two)
    if (old2 && d.people_info.y < 0.5f) d.people_info.y = 0.25f;
    static const bool off =std::getenv("VIBE_NO_PEOPLE_CAPS") != nullptr;      // VIBE_NO_PEOPLE_CAPS=1: no capsules - people's shade as before 2026-12-07 (to compare)
    if (off) return;
    // (the capsules are on: people_caps.glsl takes the place of the long rays). VIBE_PEOPLE_CAPS_DEBUG=<1 the occlusion with the
    // capsules, 2 the capsules alone, 3 the bounce light, 4 the lamps' shade by the capsules, 5 the fine occlusion alone (round two)>:
    // drawn grey over everything (deferred_lighting.frag)
    static const float dbg = std::getenv("VIBE_PEOPLE_CAPS_DEBUG") ? float(std::atoi(std::getenv("VIBE_PEOPLE_CAPS_DEBUG"))) : 0.0f;
    d.people_info.w = 1.0f + dbg;
    // the bones the joints are read from, found by name once
    static std::array<int, pk::kJoints> bone{};
    static bool found = false;
    if (!found) {
        if (body_bones_.empty()) return;
        for (int j = 0; j < pk::kJoints; ++j) {
            bone[size_t(j)] = -1;
            for (size_t i = 0; i < body_bones_.size(); ++i)
                if (body_bones_[i].name == pk::kJointBone[j]) { bone[size_t(j)] = int(i); break; }
            if (bone[size_t(j)] < 0) { d.people_info.w = 0.0f; return; }     // (a skeleton without one of them: no capsules)
        }
        found = true;
    }
    const glm::vec3 eye = current_frame_view_.eye_pos;
    struct Cand { float d2; const MpAvatar* a; };
    Cand cand[96]; int nc = 0;
    auto add = [&](const MpAvatar& a) {
        if (!a.drawn || a.pose_rows.size() < body_bones_.size() * 3 || nc >= int(std::size(cand))) return;
        const glm::vec3 c = glm::vec3(a.model[3]) + glm::vec3(0.0f, 0.9f, 0.0f) - eye;
        const float d2 = glm::dot(c, c);
        if (d2 < pk::kRange * pk::kRange) cand[nc++] = { d2, &a };
    };
    for (const MpAvatar& a : npc_bodies_) add(a);
    if (net_) for (const MpAvatar& a : mp_->avatars) add(a);
    for (const Corpse& c : corpses_) if (c.rag) add(c.av);
    std::sort(cand, cand + nc, [](const Cand& x, const Cand& y) { return x.d2 < y.d2; });
    // VIBE_PEOPLE_CAPS_MAX=<n>: at most n people (default and most pk::kPeople) - to weigh the cost
    static const int cap_max = std::getenv("VIBE_PEOPLE_CAPS_MAX") ? std::clamp(std::atoi(std::getenv("VIBE_PEOPLE_CAPS_MAX")), 0, pk::kPeople) : pk::kPeople;
    const int n = std::min(nc, cap_max);
    for (int k = 0; k < n; ++k) {
        const MpAvatar& a = *cand[k].a;
        glm::mat4 bm = a.model;
        float wide = 1.0f;
        if (!a.corpse && a.person) {
            const PersonLook L = people_look(a.person, a.dress);
            bm = bm * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
            wide = L.width;
        }
        const std::vector<glm::vec3>* g = a.build > 0 && a.build < kPeopleBuilds && people_ && people_->build_joints[a.build].size() >= body_bones_.size()
                                        ? &people_->build_joints[a.build] : nullptr;
        std::array<glm::vec3, pk::kJoints> J{};
        for (int j = 0; j < pk::kJoints; ++j) {
            const size_t i = size_t(bone[size_t(j)]);
            const glm::vec4* r = &a.pose_rows[i * 3];
            // (the head's tail: the soldier's head - every build wears his neck and head)
            const glm::vec3 rest = j == pk::HeadTop ? body_bones_[i].tail : (g ? (*g)[i] : body_bones_[i].head);
            const glm::vec3 posed(glm::dot(glm::vec3(r[0]), rest) + r[0].w, glm::dot(glm::vec3(r[1]), rest) + r[1].w, glm::dot(glm::vec3(r[2]), rest) + r[2].w);
            J[size_t(j)] = glm::vec3(bm * glm::vec4(posed, 1.0f));
        }
        const std::array<pk::Capsule, pk::kCaps> caps = pk::capsules(J, pk::girth(a.build) * wide);
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (int i = 0; i < pk::kCaps; ++i) {
            const pk::Capsule& c = caps[size_t(i)];
            d.people_caps[size_t(k * pk::kCaps + i) * 2 + 0] = glm::vec4(c.a, c.r);
            d.people_caps[size_t(k * pk::kCaps + i) * 2 + 1] = glm::vec4(c.b, 0.0f);
            lo = glm::min(lo, glm::min(c.a, c.b) - c.r); hi = glm::max(hi, glm::max(c.a, c.b) + c.r);
        }
        // (round two: w < 0 marks one of the bodies in the ray-traced scene - its lamp shadows are traced, so the
        //  capsules' lamp shade - people_caps.glsl people_caps_light - leaves it out; the frame's list or the last's)
        bool traced = false;
        for (const RtBodyInstance& b : body_rt_list_)
            if (glm::distance(glm::vec3(b.model[3]), glm::vec3(a.model[3])) < 0.25f) { traced = true; break; }
        const float rad = glm::length(hi - lo) * 0.5f;
        d.people_cbound[size_t(k)] = glm::vec4((lo + hi) * 0.5f, traced ? -rad : rad);
    }
    d.people_info.z = float(n);
}

} // namespace vibe
