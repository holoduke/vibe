// THE LIMB GUARD in the game (anim/limb_guard.h: the rule; assets/character/limb_guard.txt: which shapes a body has,
// by bone names; docs/ARCHITECTURE.md "Limb guard"). At start each build's shapes are measured on its own mesh (the
// barest outfit and a head of its sex). Each frame, for the people near and on screen, the pose is corrected just
// before its palette is written (body_push_pose): no hand in the chest, no forearm through the belly, no knees
// through each other, no hand through the counter or the car's door - and what is around (World) comes from the
// caller, who knows the place: npc_world.cpp (stool, counter, table, desk, sunbed, car seat), player_body.cpp
// (the player's car seat, third person), multiplayer.cpp (other players).
#include "engine/vk_engine.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/limb_guard.h"
#include "engine/seg_pack.h"
#include "anim/limb_guard.h"
#include "engine/log.h"
#include "engine/sway.h"

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <iterator>

namespace vibe {

namespace {

// A character file's vertices at rest (x scale) and each one's strongest bone - what the fit measures.
bool read_mesh(const std::string& file, float scale, std::vector<glm::vec3>& pos, std::vector<uint8_t>& bone) {
    std::vector<uint8_t> b;
    if (!segpack::read_file_or_packed((file.rfind("mh_", 0) == 0 ? "assets/people_mh/" : "assets/character/") + file, b) || b.size() < 16 || std::memcmp(b.data(), "QCH1", 4) != 0) return false;
    uint32_t nb = 0, nv = 0;
    std::memcpy(&nb, b.data() + 4, 4);
    std::memcpy(&nv, b.data() + 8, 4);
    const size_t at = 16 + size_t(nb) * 60;
    if (b.size() < at + size_t(nv) * 40) return false;
    pos.resize(nv);
    bone.resize(nv);
    for (uint32_t i = 0; i < nv; ++i) {
        const uint8_t* v = b.data() + at + size_t(i) * 40;
        float p[3];
        std::memcpy(p, v, 12);
        pos[i] = glm::vec3(p[0], p[1], p[2]) * scale;
        const uint8_t* bi = v + 32;
        const uint8_t* w = v + 36;
        int best = 0;
        for (int k = 1; k < 4; ++k) if (w[k] > w[best]) best = k;
        bone[i] = bi[best];
    }
    return true;
}

}  // namespace

void VulkanEngine::init_limb_guard() {
    destroy_limb_guard();
    limb_guard_ = new LimbGuardState();
    LimbGuardState& G = *limb_guard_;
    if (std::getenv("VIBE_NO_LIMB_GUARD") || body_bones_.empty()) {      // VIBE_NO_LIMB_GUARD=1: limbs as the animation has them (to compare)
        log::info("[limbguard] off");
        return;
    }
    std::vector<uint8_t> text;
    anim::limb::BodySpec spec;
    std::string why;
    if (!segpack::read_file_or_packed("assets/character/limb_guard.txt", text) ||
        !anim::limb::parse_spec(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()), spec, &why)) {
        log::warnf("[limbguard] assets/character/limb_guard.txt: %s - limbs are not guarded", why.empty() ? "missing" : why.c_str());
        return;
    }
    const size_t nb = body_bones_.size();
    std::vector<std::string> names(nb);
    std::vector<int> parents(nb);
    std::vector<glm::vec3> tails(nb);
    for (size_t i = 0; i < nb; ++i) { names[i] = body_bones_[i].name; parents[i] = body_bones_[i].parent; tails[i] = body_bones_[i].tail; }
    int fitted = 0;
    for (int b = 0; b < kPeopleBuilds; ++b) {
        const bool woman = b >= kBuildWoman && b < kBuildWoman + 3;
        std::vector<glm::vec3> heads(nb);
        const bool own = b > 0 && people_ && people_->build_joints[b].size() >= nb;
        if (b > 0 && !own) continue;
        for (size_t i = 0; i < nb; ++i) heads[i] = own ? people_->build_joints[b][i] : body_bones_[i].head;
        // (the build at its barest - its skin is what the limbs meet; the soldier in his kit, as most of his are drawn)
        // (a MetaHuman: its body in its one outfit and its own head - assets/people_mh)
        const int mh = mh_of_build(b);
        const std::string who = mh >= 0 ? "mh_" + people_->mh_name[mh] : std::string();
        const std::string body = mh >= 0 ? who + "_body_lod1.qchar" : b == 0 ? std::string("soldier_fp_lod1.qchar") : std::string("people_body_") + (woman ? "bikini" : "swim") + "_b" + std::to_string(b) + "_lod1.qchar";
        const std::string head = mh >= 0 ? who + "_head_lod1.qchar" : woman ? "people_head_8_lod1.qchar" : "soldier_head_lod1.qchar";
        std::vector<glm::vec3> p0, p1;
        std::vector<uint8_t> b0, b1;
        if (!read_mesh(body, body_scale_, p0, b0) || !read_mesh(head, body_scale_, p1, b1)) { log::warnf("[limbguard] build %d: %s or %s not read", b, body.c_str(), head.c_str()); continue; }
        {   // (SWAY - engine/sway.h: vertices on a chain bone are loose cloth, not the body: left out of what the shapes are fitted to)
            size_t n = 0;
            for (size_t i = 0; i < b0.size(); ++i) if (int(b0[i]) < sway::kFirstRow) { p0[n] = p0[i]; b0[n] = b0[i]; ++n; }
            p0.resize(n); b0.resize(n);
        }
        if (mh >= 0) {          // (a MetaHuman's own joints - twists, metacarpals, the spine's and neck's between - count as the joint they ride on)
            for (std::vector<uint8_t>* bs : { &b0, &b1 })
                for (uint8_t& v : *bs) {
                    if (v < nb) continue;
                    int to = body_bone("Head");
                    for (const mhp::Extra& e : people_->mh_rig[mh].extras) if (e.row == int(v)) { to = e.kind == mhp::Kind::Slerp && e.t > 0.5f ? e.b : e.a; break; }
                    v = uint8_t(std::max(to, 0));
                }
        }
        // (a head file's bones are the body's - the same skeleton, written whole)
        const anim::limb::MeshView mv[2] = { { p0, b0 }, { p1, b1 } };
        const anim::limb::Skeleton sk{ names, parents, heads, tails };
        if (!anim::limb::fit_body(spec, mv, sk, G.body[b], &why)) { log::warnf("[limbguard] build %d: %s", b, why.c_str()); continue; }
        const anim::limb::Body& B = G.body[b];
        {      // (the trunk for build_fit's free arms: pelvis, belly, chest - parts 0..2)
            glm::vec3 c[3]; float hw[3], hd[3];
            for (int i = 0; i < 3; ++i) { c[i] = B.rest[i].c; hw[i] = B.rest[i].h[0] + B.rest[i].r; hd[i] = B.rest[i].r; }
            const int jh = body_bone("Hips"), js = body_bone("Spine"), j2 = body_bone("Spine2"), jn = body_bone("Neck");
            if (B.parts >= 3 && jh >= 0 && js >= 0 && j2 >= 0 && jn >= 0) G.trunk[b] = build_fit::trunk_of(c, hw, hd, heads[size_t(jh)], heads[size_t(js)], heads[size_t(j2)], heads[size_t(jn)]);
        }
        {      // (the forearm near the wrist, both sides: the sleeve trim in the player's own view - player_body.cpp body_push_pose)
            float r = 0.0f; int k = 0;
            for (const char* s : { "Left", "Right" }) {
                const int fa = body_bone((std::string(s) + "ForeArm").c_str()), hd = body_bone((std::string(s) + "Hand").c_str());
                if (fa < 0 || hd < 0) continue;
                const float c = build_fit::cuff_radius(p0, b0, fa, heads[size_t(fa)], heads[size_t(hd)]);
                if (c > 0.0f) { r += c; ++k; }
            }
            G.cuff[b] = k ? r / float(k) : 0.0f;
        }
        log::infof("[limbguard] build %d: chest %.2f x %.2f m, belly %.2f x %.2f, upper arm r %.3f, forearm %.3f, thigh %.3f, shin %.3f, forearm at the wrist r %.3f",
                   b, 2.0f * (B.rest[2].h[0] + B.rest[2].r), 2.0f * B.rest[2].r, 2.0f * (B.rest[1].h[0] + B.rest[1].r), 2.0f * B.rest[1].r,
                   B.rest[5].r, B.rest[6].r, B.rest[11].r, B.rest[12].r, G.cuff[b]);
        ++fitted;
    }
    G.on = fitted > 0;
    log::infof("[limbguard] %d bodies measured, %d parts and %d limbs each", fitted, int(spec.parts.size()), int(spec.chains.size()));
}

void VulkanEngine::destroy_limb_guard() {
    delete limb_guard_;
    limb_guard_ = nullptr;
}

float VulkanEngine::limb_guard_weight(glm::vec3 c) const {
    if (!limb_guard_ || !limb_guard_->on) return 0.0f;
    const float d = glm::distance(c, current_frame_view_.eye_pos);
    if (d > 30.0f) return 0.0f;
    // (on screen, with a body's margin: what is off it needs nothing - it comes in eased by nothing, but a limb
    //  inside a body at the screen's edge for a frame is not seen)
    const glm::vec4 q = current_frame_view_.vp * glm::vec4(c, 1.0f);
    if (d > 2.0f && (q.w < -1.2f || std::abs(q.x) > q.w * 1.25f + 1.2f || std::abs(q.y) > q.w * 1.25f + 1.2f)) return 0.0f;
    return 1.0f - glm::smoothstep(25.0f, 30.0f, d);
}

void VulkanEngine::limb_guard_apply(std::vector<glm::vec3>& joints, int build, const anim::limb::World* world) {
    if (!limb_guard_ || !limb_guard_->on || !world || world->weight <= 0.0f) return;
    LimbGuardState& G = *limb_guard_;
    const anim::limb::Body& B = G.body[build > 0 && build < kPeopleBuilds && G.body[build].ok ? build : 0];
    if (!B.ok) return;
    const auto t0 = std::chrono::steady_clock::now();
    anim::limb::Stats st;
    // (the pose as it comes, for the easing below)
    static const bool kNoEase = std::getenv("VIBE_NO_GUARD_EASE") != nullptr;      // VIBE_NO_GUARD_EASE=1: the limb guard's correction as each frame's pose gives it, not eased in time (as before 2026-12-09, to compare)
    thread_local std::vector<glm::mat3> R_in;
    thread_local std::vector<glm::vec3> P_in;
    const size_t nj = std::min({ body_R_.size(), joints.size(), body_bones_.size() });
    const bool ease = !kNoEase && G.key != nullptr && nj > 0;
    if (ease) { R_in.assign(body_R_.begin(), body_R_.begin() + ptrdiff_t(nj)); P_in.assign(joints.begin(), joints.begin() + ptrdiff_t(nj)); }
    anim::limb::guard_pose(B, std::span<glm::mat3>(body_R_.data(), body_R_.size()), std::span<glm::vec3>(joints.data(), joints.size()), *world, &st);
    // THE CORRECTION EASED IN TIME (anim/limb_guard.h ease_correction; 2026-12-09): what the guard changed goes from last
    // frame's to this frame's over about a fifth of a second - a body posed last frame or the one before (a far body is
    // posed every other frame); anybody else starts with the guard's own pose
    if (ease) {
        LimbGuardState::Kept& K = G.kept[G.key];
        const uint64_t gap = frame_number_ - K.frame;
        if (K.frame == 0 || gap == 0 || gap > 3) K.e.have = false;
        K.frame = frame_number_;
        thread_local std::vector<int> parents;
        parents.resize(nj);
        for (size_t i = 0; i < nj; ++i) parents[i] = body_bones_[i].parent;
        const float dt = glm::clamp(last_frame_dt_, 0.001f, 0.05f) * float(std::max<uint64_t>(gap, 1));
        anim::limb::ease_correction(R_in, P_in, std::span<glm::mat3>(body_R_.data(), nj), std::span<glm::vec3>(joints.data(), nj), parents, K.e, 1.0f - std::exp(-dt / 0.07f));
        // (bodies that are gone: forgotten now and then)
        if (frame_number_ % 1800 == 0)
            for (auto it = G.kept.begin(); it != G.kept.end();) it = frame_number_ - it->second.frame > 600 ? G.kept.erase(it) : std::next(it);
    }
    G.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++G.calls;
    G.moved += st.moved > 0;
    if (st.deepest > G.deepest) { G.deepest = st.deepest; G.worst_build = build; G.worst_limb = st.what_limb; G.worst_in = st.what_in; G.worst_world = world->n; }
    static const bool kLog = std::getenv("VIBE_LOG_LIMBS") != nullptr;      // VIBE_LOG_LIMBS=1: the limb guard's cost and work, every 600 frames
    if (kLog && frame_number_ >= G.frame + 600) {
        if (G.frame) log::infof("[limbguard] %.1f people a frame, %.3f ms a frame (%.1f us each), %.0f%% corrected, deepest %.3f m (build %d, limb %d in %d of %d around)",
                                double(G.calls) / 600.0, G.ms / 600.0, G.calls ? 1000.0 * G.ms / double(G.calls) : 0.0,
                                G.calls ? 100.0 * double(G.moved) / double(G.calls) : 0.0, double(G.deepest), G.worst_build, G.worst_limb, G.worst_in, G.worst_world);
        G.frame = frame_number_; G.ms = 0.0; G.calls = 0; G.moved = 0; G.deepest = 0.0f;
    }
}

}  // namespace vibe
