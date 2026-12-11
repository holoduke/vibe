// Ragdolls: a killed player's body, handed to the physics.
//
// At the moment of death the soldier's pose (whatever the motion capture had it doing) becomes
// eleven capsules joined at the joints - pelvis, torso, head, upper arms, forearms, thighs,
// shins - moving at the speed the player had. The shot that killed pushes the part of the body
// it hit, in the direction it flew, and gives the whole body a shove; from there it is the
// physics: it folds, spins and falls as its weight and the ground decide. Every frame the
// capsules' positions are read back into the skeleton and the mesh is skinned from them.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "npc/npc.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/sway.h"
#include "engine/vk_engine/state/limb_guard.h"
#include "engine/vk_engine/state/jeep.h"
#include "npc/hit_physics.h"
#include "engine/cpu_prof.h"
#include "engine/log.h"
#include "engine/ragdoll_joints.h"
#include "engine/vk_engine/ground_close.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

namespace {

struct PartDef {
    const char* bone;       // the bone this part moves
    const char* from;       // capsule: from this bone's joint ...
    const char* to;         // ... to this one's ("" = along the bone itself)
    float radius, mass;
    int   parent;
    float cone;
    bool  hinge;
};
// (parents before children; the order is the part index)
const PartDef kParts[11] = {
    { "Hips",         "LeftUpLeg",    "RightUpLeg",   0.110f, 12.0f, -1, 0.0f,  false },
    { "Spine",        "Spine",        "Neck",         0.140f, 28.0f,  0, 0.45f, false },
    { "Neck",         "Neck",         "",             0.100f,  5.0f,  1, 0.60f, false },
    { "LeftArm",      "LeftArm",      "LeftForeArm",  0.050f,  2.5f,  1, 1.30f, false },
    { "RightArm",     "RightArm",     "RightForeArm", 0.050f,  2.5f,  1, 1.30f, false },
    { "LeftForeArm",  "LeftForeArm",  "LeftHandMiddle1",  0.045f, 2.0f, 3, 1.20f, false },
    { "RightForeArm", "RightForeArm", "RightHandMiddle1", 0.045f, 2.0f, 4, 1.20f, false },
    { "LeftUpLeg",    "LeftUpLeg",    "LeftLeg",      0.075f,  8.0f,  0, 0.90f, false },
    { "RightUpLeg",   "RightUpLeg",   "RightLeg",     0.075f,  8.0f,  0, 0.90f, false },
    { "LeftLeg",      "LeftLeg",      "LeftFoot",     0.055f,  5.0f,  7, 0.0f,  true  },
    { "RightLeg",     "RightLeg",     "RightFoot",    0.055f,  5.0f,  8, 0.0f,  true  },
};

// WHAT EACH BODY'S JOINTS DID AND WHERE IT CAME TO LIE (said once, with "fell within"): per joint its
// axes in the parent part's own frame (a capsule's axis is its local y), how far into its range it
// started and the most it reached - a cone: 1 = on the limit; a hinge: the flexion's least and most -
// and the lowest part's bottom against the ground drawn under it. One per corpse slot.
struct RagWatch {
    float start[11]{}, worst[11]{}, flex_lo[11]{}, flex_hi[11]{};
    glm::vec3 c_loc[11]{}, pl_loc[11]{}, ax_loc[11]{};
};
RagWatch rag_watch_[6];

// A BODY LIES ON THE LAND AS DRAWN (2026-12-04; npc/foot_height.h lying_lift, vk_engine/ground_close.h).
// The physics' ground under a body is what people stand on (people_ground, a height every half metre). The
// picture draws more over open land: within 26 m of the eye the close relief (5 to 20 cm of rills and clods),
// and away from home every octave of the formula. A body on the physics' ground lay that deep IN the land as
// drawn. The fall stays as it is; the DRAWN body is moved by one amount (`lift`): as far as the part that lies
// deepest in the drawn land needs - measured against the land as the eye sees it NOW (the relief fades with
// the eye's distance, as under the feet of somebody who stands: ground_close), eased, and worked out again
// for a body at rest only when the eye has moved. Not in a car, not in the water. One per corpse slot.
// VIBE_NO_LIE_RELIEF=1: without (as before). VIBE_LOG_LIE=1: the log's "lies" lines against the land as
// drawn, and what a height field of that land would miss there.
struct LieState { float lift = 0.0f, want = 0.0f; glm::vec3 eye{1e9f}; };
LieState lie_[6];
float limp_[6]{};      // (seconds each body's upright trunk was leant over: ragdoll_joints.h limp_topple; said with "fell within")

float seg_dist(glm::vec3 p, glm::vec3 a, glm::vec3 b) {
    const glm::vec3 ab = b - a;
    const float t = glm::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-8f), 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}

}  // namespace

// Where the ragdoll's parts are (their capsules' middles, in the world) in the pose that was
// made last (body_P_): two of these a frame apart say how fast each part moves.
bool VulkanEngine::corpse_part_centres(const glm::mat4& model, glm::vec3* out) const {
    if (body_bones_.empty()) return false;
    const glm::mat3 Mr(model);
    const glm::vec3 o(model[3]);
    for (int k = 0; k < kCorpseParts; ++k) {
        const PartDef& d = kParts[k];
        const int bf = body_bone(d.from), bt = d.to[0] ? body_bone(d.to) : -1;
        if (bf < 0) return false;
        const glm::vec3 a = o + Mr * body_P_[size_t(bf)];
        out[k] = bt >= 0 ? (a + o + Mr * body_P_[size_t(bt)]) * 0.5f : a;
    }
    return true;
}

void VulkanEngine::corpse_spawn(const glm::mat4& model, const glm::mat4& view_inv, glm::vec3 velocity,
                                glm::vec3 hit_pos, glm::vec3 hit_dir, float power, const glm::vec3* part_velocity,
                                const MpAvatar* from, const CorpseBlow* blow) {
    if (!physics_ || body_bones_.empty()) return;
    // WHO FELL. The body keeps the look it had alive (people_look: outfit, face, skin, hair,
    // headgear, height and breadth): the person and dress go over to the body drawn. A player's
    // own soldier is person 0. The build (taller / broader) is put into the pose here, so the
    // capsules fit the body that is drawn; the body is then drawn without it (draw_player_body).
    const uint32_t person = from ? from->person : 0u;
    const uint8_t dress = from ? from->dress : uint8_t(0);
    const PersonLook look = person ? people_look(person, dress) : people_soldier_look();
    const glm::mat4 build = glm::scale(glm::mat4(1.0f), glm::vec3(look.width, look.height, look.width));
    // (a player's soldier is drawn smaller than the model: its matrix carries that - net_anim.h player_body_frame)
    const float body_sc = glm::length(glm::vec3(model[0]));
    static_assert(kCorpseParts == 11, "parts table");
    // A free slot, or the oldest.
    Corpse* c = nullptr;
    for (Corpse& k : corpses_) if (!k.rag) { c = &k; break; }
    if (!c) {
        c = &corpses_[0];
        for (Corpse& k : corpses_) if (k.age > c->age) c = &k;
        physics_->remove_ragdoll(c->rag);
        c->rag = 0;
    }
    const size_t nb = body_bones_.size();
    // The pose, in the world (positions relative to the feet: small numbers).
    const glm::mat3 Mr(model * build);
    c->origin = glm::vec3(model[3]);
    c->R0.resize(nb);
    c->P0.resize(nb);
    // ON ITS OWN JOINTS (2026-12-08, the skeleton audit). The pose is the soldier's (body_P_); a build is drawn with that
    // pose carried onto ITS joints (body_push_pose). The parts were made between the soldier's joints and the fallen pose
    // carried over afterwards: a MetaHuman's spine is 5 - 6 cm further forward in its trunk, its hips up to 8.5 cm lower,
    // its legs shorter - the drawn flesh was not where the parts held it up (a body on its back in the ground, on its
    // belly over it; feet and hands off the parts' ends). Now the pose is carried here, once, and the parts are made
    // between the build's joints; what comes back from the physics is already on them (body_push_pose on_build).
    // VIBE_RAG_SOLDIER_JOINTS=1: as before (to compare).
    const int bld = from ? int(from->build) : player_build_;
    static const bool kSoldierJoints = std::getenv("VIBE_RAG_SOLDIER_JOINTS") != nullptr;
    const std::vector<glm::vec3>* gj = !kSoldierJoints && bld > 0 && bld < kPeopleBuilds && people_ && people_->build_joints[bld].size() >= std::min<size_t>(nb, kSkinBones) ? &people_->build_joints[bld] : nullptr;
    const size_t ng = gj ? gj->size() : 0;
    auto rj = [&](int i) -> glm::vec3 { return size_t(i) < ng ? (*gj)[size_t(i)] : body_bones_[size_t(i)].head; };      // (this body's joint at rest)
    c->on_build = gj != nullptr;
    std::vector<glm::vec3> pbv(nb);
    for (size_t i = 0; i < nb; ++i) {
        c->R0[i] = Mr * body_R_[i];
        glm::vec3 pb = body_P_[i];
        if (gj) {      // (as body_push_pose carries it: the parent's turn along the build's own bone, plus what the pose moves beyond that)
            const int p = body_bones_[i].parent;
            const glm::vec3& h = body_bones_[i].head;
            if (p < 0 || size_t(p) >= i) pb = body_P_[i] + body_R_[i] * (rj(int(i)) - h);
            else pb = pbv[size_t(p)] + body_R_[size_t(p)] * (rj(int(i)) - rj(p)) + (body_P_[i] - body_P_[size_t(p)] - body_R_[size_t(p)] * (h - body_bones_[size_t(p)].head));
        }
        pbv[i] = pb;
        c->P0[i] = Mr * pb;
    }
    c->eye0 = view_inv;
    c->eye0[3] = glm::vec4(glm::vec3(view_inv[3]) - c->origin, 1.0f);

    // THE SHAPES FITTED TO THE DRAWN FLESH (2026-12-01; a body at rest lay 1 cm into the ground by its
    // capsules but its drawn mesh 10 cm: the capsules were thinner than the flesh and ended at the ankle,
    // the wrist and the hips' joints - the foot, the hand, the buttocks were held by nothing). Once,
    // from the soldier's mesh the CPU keeps (level 2, body and head) in the rest pose: per part, its
    // radius is the 90th percentile of its flesh's distance from the capsule's line; the flesh it carries
    // beyond its joint (the foot, the hand, the skull) and the pelvis's own get a box (rest axes).
    struct Fit { bool tried = false; float radius[kCorpseParts]{}; bool box[kCorpseParts]{}; int box_bone[kCorpseParts]{}; glm::vec3 box_c[kCorpseParts]{}, box_he[kCorpseParts]{}; };
    static Fit fit;
    if (!fit.tried) {
        fit.tried = true;
        const size_t nbn = body_bones_.size();
        int pb[kCorpseParts];
        for (int k = 0; k < kCorpseParts; ++k) pb[k] = body_bone(kParts[k].bone);
        std::vector<int> part_of_bone(nbn, 0);
        for (size_t b = 0; b < nbn; ++b) {
            int x = int(b), found = -1;
            while (x >= 0 && found < 0) { for (int k = 0; k < kCorpseParts; ++k) if (pb[k] == x) found = k; if (found < 0) x = body_bones_[size_t(x)].parent; }
            part_of_bone[b] = found < 0 ? 0 : found;
        }
        const char* box_bone_name[kCorpseParts] = { "Hips", "Spine", "Head", "", "", "LeftHand", "RightHand", "", "", "LeftFoot", "RightFoot" };
        std::vector<float> dist[kCorpseParts];
        glm::vec3 lo[kCorpseParts], hi[kCorpseParts];
        for (int k = 0; k < kCorpseParts; ++k) { lo[k] = glm::vec3(1e9f); hi[k] = glm::vec3(-1e9f); fit.box_bone[k] = box_bone_name[k][0] ? body_bone(box_bone_name[k]) : -1; }
        for (size_t i = 0; i < body_rt_rest_.size() && i < body_rt_skin_.size(); ++i) {
            const Vertex& s = body_rt_skin_[i];
            const float bi[4] = { s.position.x, s.position.y, s.position.z, s.normal.x }, bw[4] = { s.normal.y, s.normal.z, s.uv.x, s.uv.y };
            int best = 0; for (int q = 1; q < 4; ++q) if (bw[q] > bw[best]) best = q;
            const size_t db = size_t(bi[best]);
            if (db >= nbn) continue;
            const int k = part_of_bone[db];
            const glm::vec3 v = body_rt_rest_[i].position;
            // (the pelvis and the trunk: all their flesh is the box's - a trunk is flat, wider than deep, and its flesh reaches below the spine's joint; the others: the flesh of the bones it carries past its end)
            if (fit.box_bone[k] >= 0 && (k <= 1 || int(db) != pb[k])) { lo[k] = glm::min(lo[k], v); hi[k] = glm::max(hi[k], v); continue; }
            const PartDef& d = kParts[k];
            const int bf = body_bone(d.from), bt = d.to[0] ? body_bone(d.to) : -1;
            if (bf < 0) continue;
            const glm::vec3 a = body_bones_[size_t(bf)].head;
            const glm::vec3 b = bt >= 0 ? body_bones_[size_t(bt)].head : a + (body_bones_[size_t(bf)].tail - body_bones_[size_t(bf)].head) * 2.2f;
            dist[k].push_back(seg_dist(v, a, b));
        }
        for (int k = 0; k < kCorpseParts; ++k) {
            fit.radius[k] = kParts[k].radius * body_scale_;
            if (dist[k].size() >= 20) {
                std::sort(dist[k].begin(), dist[k].end());
                fit.radius[k] = glm::clamp(dist[k][dist[k].size() * 4 / 5], 0.03f, 0.16f);
            }
            if (fit.box_bone[k] >= 0 && hi[k].x > lo[k].x) {
                fit.box[k] = true;
                fit.box_c[k] = (lo[k] + hi[k]) * 0.5f;
                fit.box_he[k] = glm::max((hi[k] - lo[k]) * 0.5f - glm::vec3(0.008f), glm::vec3(0.015f));      // (just inside the flesh)
                // (the pelvis's and the trunk's capsules inside their box: the box is the flesh)
                if (k <= 1) fit.radius[k] = std::min(fit.radius[k], std::min(fit.box_he[k].x, fit.box_he[k].z));
            }
        }
        log::infof("[ragdoll] shapes fitted to the flesh: radii (cm) pelvis %.1f torso %.1f head %.1f arm %.1f forearm %.1f thigh %.1f shin %.1f; boxes (cm) hips %.0fx%.0fx%.0f foot %.0fx%.0fx%.0f hand %.0fx%.0fx%.0f",
                   fit.radius[0] * 100.0, fit.radius[1] * 100.0, fit.radius[2] * 100.0, fit.radius[3] * 100.0, fit.radius[5] * 100.0, fit.radius[7] * 100.0, fit.radius[9] * 100.0,
                   fit.box_he[0].x * 200.0, fit.box_he[0].y * 200.0, fit.box_he[0].z * 200.0, fit.box_he[9].x * 200.0, fit.box_he[9].y * 200.0, fit.box_he[9].z * 200.0,
                   fit.box_he[5].x * 200.0, fit.box_he[5].y * 200.0, fit.box_he[5].z * 200.0);
    }
    // EACH BODY'S OWN THICKNESS (2026-12-08; ragdoll_joints.h part_scale): the soldier's fitted sizes times the build's share of
    // his, part by part, from the limb guard's measurements of each build's flesh (none: the soldier's, as before).
    ragdoll::PartScale ps = ragdoll::part_scale({}, {});
    glm::vec3 box_off[kCorpseParts]{};      // (the box's middle against its joint: this build's minus the soldier's, rest axes)
    static const bool kSoldierSizes = std::getenv("VIBE_RAG_SOLDIER_SIZE") != nullptr;      // VIBE_RAG_SOLDIER_SIZE=1: every body on the soldier's part sizes (as before 2026-12-08)
    if (!kSoldierSizes && limb_guard_ && bld > 0 && bld < kPeopleBuilds && limb_guard_->body[bld].ok && limb_guard_->body[0].ok &&
        limb_guard_->body[bld].parts >= ragdoll::kGuardParts && limb_guard_->body[0].parts >= ragdoll::kGuardParts) {
        ragdoll::GuardSizes gb, gs;
        for (int i = 0; i < ragdoll::kGuardParts; ++i) {
            const anim::limb::Shape &b = limb_guard_->body[bld].rest[i], &s = limb_guard_->body[0].rest[i];
            gb.r[i] = b.r; gb.half_w[i] = b.h[0] + b.r; gs.r[i] = s.r; gs.half_w[i] = s.h[0] + s.r;
        }
        ps = ragdoll::part_scale(gb, gs);
        // (and where each build's flesh is against its own joint: ragdoll_joints.h box_shift - the trunk's depth above all)
        if (gj) {
            static const char* kGuardBone[ragdoll::kGuardParts] = { "Hips", "Spine", "Spine", "", "Head", "", "", "LeftHand", "", "", "RightHand", "", "", "LeftFoot", "", "", "RightFoot" };
            ragdoll::GuardCentres cb, cs;
            for (int i = 0; i < ragdoll::kGuardParts; ++i) {
                const int b = kGuardBone[i][0] ? body_bone(kGuardBone[i]) : -1;
                if (b < 0) continue;
                cb.have[i] = cs.have[i] = true;
                cb.c[i] = limb_guard_->body[bld].rest[i].c - rj(b);
                cs.c[i] = limb_guard_->body[0].rest[i].c - body_bones_[size_t(b)].head;
            }
            const ragdoll::BoxShift bs = ragdoll::box_shift(cb, cs);
            for (int k = 0; k < kCorpseParts; ++k) box_off[k] = bs.d[k];
            log::infof("[ragdoll] build %d on its own joints: the flesh against the joint, vs the soldier's (cm, right / up / forward) - pelvis %+.1f %+.1f %+.1f, torso %+.1f %+.1f %+.1f, foot %+.1f %+.1f %+.1f",
                       bld, double(bs.d[0].x * 100), double(bs.d[0].y * 100), double(bs.d[0].z * 100), double(bs.d[1].x * 100), double(bs.d[1].y * 100), double(bs.d[1].z * 100),
                       double(bs.d[9].x * 100), double(bs.d[9].y * 100), double(bs.d[9].z * 100));
        }
        log::infof("[ragdoll] build %d: its parts x the soldier's - pelvis %.2f, torso depth %.2f width %.2f, head %.2f, upper arm %.2f, forearm %.2f, thigh %.2f, shin %.2f, foot %.2f",
                   bld, double(ps.radius[0]), double(ps.radius[1]), double(ps.box[1].x), double(ps.radius[2]), double(ps.radius[3]), double(ps.radius[5]), double(ps.radius[7]), double(ps.radius[9]), double(ps.box[9].x));
    }
    PhysicsWorld::RagdollPart parts[kCorpseParts];
    for (int k = 0; k < kCorpseParts; ++k) {
        const PartDef& d = kParts[k];
        const int bf = body_bone(d.from), bt = d.to[0] ? body_bone(d.to) : -1;
        if (bf < 0) return;
        PhysicsWorld::RagdollPart& p = parts[k];
        p.a = c->origin + c->P0[bf];
        p.b = bt >= 0 ? c->origin + c->P0[bt]
                      : p.a + c->R0[bf] * (body_bones_[bf].tail - body_bones_[bf].head) * 2.2f;      // (the head: neck to crown)
        p.radius = fit.radius[k] * look.width * body_sc * ps.radius[k];
        if (fit.box[k] && fit.box_bone[k] >= 0) {
            const int fb = fit.box_bone[k];
            const glm::mat3& R = c->R0[size_t(fb)];
            p.box = true;
            p.box_center = c->origin + c->P0[size_t(fb)] + R * (fit.box_c[k] - body_bones_[size_t(fb)].head + box_off[k]);
            p.box_half = fit.box_he[k] * glm::vec3(look.width, look.height, look.width) * body_sc * ps.box[k];
            // (the trunk's capsule runs along the joints; where the flesh lies off them it must not stand out of the box)
            if (k <= 1) p.radius = std::max(std::min(p.radius, p.box_half.z - std::abs(box_off[k].z) * look.width * body_sc), 0.04f);
            glm::mat3 Q;            // (R carries the build's scale: its turn alone)
            Q[0] = glm::normalize(R[0]);
            Q[1] = glm::normalize(R[1] - Q[0] * glm::dot(R[1], Q[0]));
            Q[2] = glm::cross(Q[0], Q[1]);
            p.box_rot = glm::quat_cast(Q);
        }
        p.mass = d.mass;
        p.parent = d.parent;
        p.cone = d.cone;
        p.hinge = d.hinge;
    }
    // The pelvis hangs on nothing; what hangs on it is joined where it starts. The torso starts
    // at the spine's base, between the hips.
    // THE JOINTS' RANGES (2026-12-01, the owner: "the limbs move to impossible positions"): from the
    // anatomical table (engine/ragdoll_joints.h) in the frame of the body - right, up, forward of the
    // rest pose, turned by the parent's bone as it is now (body_R_ is each bone's turn from rest). Was:
    // a round cone about each limb as it happened to be (an elbow bent 69 degrees backwards, a thigh 51
    // behind the body) and knee hinges about the thigh bone's own x axis (not the same way on both legs).
    {
        const int lh = body_bone("LeftUpLeg"), rh = body_bone("RightUpLeg");
        if (lh < 0 || rh < 0) return;
        const ragdoll::Frame Fr = ragdoll::frame_from(rj(lh), rj(rh), glm::vec3(0.0f, 1.0f, 0.0f));
        // a bone's frame now: the rest frame turned with it (R0 carries the build's scale: re-squared)
        auto frame_now = [&](int bone) {
            ragdoll::Frame F;
            F.r = glm::normalize(c->R0[size_t(bone)] * Fr.r);
            F.u = ragdoll::perp_to(c->R0[size_t(bone)] * Fr.u, F.r, glm::vec3(0.0f, 1.0f, 0.0f));
            F.f = glm::normalize(glm::cross(F.u, F.r));
            return F;
        };
        // a part's capsule direction in the rest pose
        auto rest_dir = [&](int k) {
            const int bf = body_bone(kParts[k].from), bt = kParts[k].to[0] ? body_bone(kParts[k].to) : -1;
            const glm::vec3 v = bt >= 0 ? rj(bt) - rj(bf)
                                        : body_bones_[size_t(bf)].tail - body_bones_[size_t(bf)].head;
            return glm::normalize(v);
        };
        int widened = 0;
        for (int k = 1; k < kCorpseParts; ++k) {
            const ragdoll::Joint& j = ragdoll::kJoints[k];
            PhysicsWorld::RagdollPart& p = parts[k];
            const int bf = body_bone(kParts[k].from);
            const glm::vec3 child = glm::normalize(p.b - p.a);
            p.friction = j.friction;
            if (j.hinge) {
                const int par = kParts[k].parent;
                const int pb = body_bone(kParts[par].bone);
                const glm::vec3 pdir = glm::normalize(parts[par].b - parts[par].a);
                const glm::vec3 want = c->R0[size_t(pb)] * ragdoll::rest_hinge_axis(rest_dir(par), ragdoll::dir_in(j.bend, j.side, Fr));
                const glm::vec3 ax = ragdoll::hinge_axis(pdir, child, want);
                const float now = ragdoll::flexion(pdir, child, ax);
                p.hinge = true;
                p.axis = ax;
                p.lim_min = j.flex_min - now;          // (0 = as it is now: add_ragdoll keeps 0 inside the range)
                p.lim_max = j.flex_max - now;
                rag_watch_[size_t(c - corpses_.data())].start[k] = now;
                continue;
            }
            // the cone: round a direction fixed in the parent (the skeleton parent of this part's bone - the
            // clavicle for an arm, the chest for the neck, the hips for the spine and the thighs)
            int fb = body_bones_[size_t(bf)].parent;
            if (fb < 0) fb = body_bone(kParts[kParts[k].parent].bone);
            const ragdoll::ConeAxes ca = ragdoll::cone_axes(j, frame_now(fb));
            // the child's twist reference: the cone's plane axis carried (shortest arc) from the centre to the
            // limb's rest direction, in the rest pose - then turned with the limb's bone
            const ragdoll::ConeAxes cr = ragdoll::cone_axes(j, Fr);
            const glm::vec3 ref_rest = ragdoll::arc_apply(cr.twist, rest_dir(k), cr.plane);
            p.twist1 = ca.twist; p.plane1 = ca.plane;
            p.twist2 = child;
            p.plane2 = ragdoll::perp_to(c->R0[size_t(bf)] * ref_rest, child, ca.plane);
            p.cone = j.fore_half; p.cone_side = j.side_half;
            p.twist_min = j.twist_min; p.twist_max = j.twist_max;
            // (a pose at death past a limit - the animation's own reach - widens that joint just to hold it, rather than snap it back)
            const float m = ragdoll::cone_measure(j, ca, child);
            if (m > 0.97f) {
                const float s = m / 0.97f;
                p.cone = std::min(p.cone * s, 2.9f); p.cone_side = std::min(p.cone_side * s, 2.9f);
                ++widened;
            }
            const float tw = ragdoll::twist_of(ca, child, p.plane2);
            if (tw < p.twist_min + 0.03f || tw > p.twist_max - 0.03f) {
                p.twist_min = std::max(std::min(p.twist_min, tw - 0.05f), -3.0f);
                p.twist_max = std::min(std::max(p.twist_max, tw + 0.05f), 3.0f);
                ++widened;
            }
            rag_watch_[size_t(c - corpses_.data())].start[k] = m;
        }
        if (widened) log::infof("[ragdoll] %d joint limit(s) widened to hold the pose at death", widened);
    }
    // The ground it falls on: the ground the player walks on, which is not everywhere the
    // physics' own (the paved road lies higher; beyond the home terrain there is none).
    // (2026-11-30, "dying people falling through ground" / "why not using terrain and object
    // physics?": this was a flat slab at the bare terrain's height - a body on a paved pad or a
    // floor fell through what it stood on. Now the body has THE REAL GROUND under it in the
    // physics, as a car has: a height field 32 m across, a height every half metre, of the
    // ground with its paved pads and their edges (people_ground). It lies on the slope as it is,
    // rolls down a bank, hangs over a pad's edge. What stands on the ground - walls, furniture,
    // trees, rocks - is the physics' own already. Only a body that stood still on a floor the
    // physics does not have (nothing solid found under its feet) still gets a flat slab there.)
    constexpr int kGN = 64; constexpr float kGCell = 0.5f;
    const glm::vec2 g_org(std::floor(c->origin.x / kGCell) * kGCell - 0.5f * float(kGN) * kGCell, std::floor(c->origin.z / kGCell) * kGCell - 0.5f * float(kGN) * kGCell);
    std::vector<float> gh(size_t(kGN) * size_t(kGN));
    for (int j = 0; j < kGN; ++j)
        for (int i = 0; i < kGN; ++i) gh[size_t(j) * kGN + size_t(i)] = people_ground(g_org.x + float(i) * kGCell, g_org.y + float(j) * kGCell);
    // (VIBE_RAG_FIELD_CLOSE=1: the field made of the land AS DRAWN from close by instead - the attempt of
    //  2026-12-04 that left bodies in the ground, kept to compare: half a metre between two heights cannot
    //  carry that land. The drawn body is moved onto it instead: corpses_update, "A BODY LIES ON THE LAND AS DRAWN".)
    if (static const bool field_close = std::getenv("VIBE_RAG_FIELD_CLOSE") != nullptr; field_close) {
        const int oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24);
        for (int j = 0; j < kGN; ++j)
            for (int i = 0; i < kGN; ++i)
                gh[size_t(j) * kGN + size_t(i)] = ground_lying(g_org.x + float(i) * kGCell, g_org.y + float(j) * kGCell, [this](float x, float z) { return people_ground(x, z); },
                                                               [this](float x, float z) { return sample_terrain_height(x, z); }, rt_.water_level, oct, true);
    }
    lie_[size_t(c - corpses_.data())] = LieState{};
    float rag_raise = 0.0f;
    {   // (how the pose that is handed over stands on that ground: a part that begins under it is not pushed back up)
        float worst = 1e9f, axis = 1e9f; int wk = 0;
        for (int k = 0; k < kCorpseParts; ++k)
            for (const glm::vec3& e : { parts[k].a, parts[k].b }) {
                const float d = e.y - people_ground(e.x, e.z);
                if (d - parts[k].radius < worst) { worst = d - parts[k].radius; axis = d; wk = k; }
            }
        (axis < 0.0f ? log::warnf : log::infof)("[ragdoll] handed over with its %s %.1f cm %s the ground (that end of its axis %.1f cm %s it)", kParts[wk].bone,
            double(std::abs(worst) * 100.0f), worst < 0.0f ? "INTO" : "over", double(std::abs(axis) * 100.0f), axis < 0.0f ? "UNDER" : "over");
        if (std::getenv("VIBE_LOG_LIE")) {
            std::string s; char b[80];
            for (int k = 0; k < kCorpseParts; ++k) { std::snprintf(b, sizeof(b), " %s %.0f..%.0f r%.0f", kParts[k].bone, double((parts[k].a.y - model[3].y) * 100.0f), double((parts[k].b.y - model[3].y) * 100.0f), double(parts[k].radius * 100.0f)); s += b; }
            log::infof("[ragdoll] lie: the pose's parts, cm over the model's feet line (%.3f; the ground there %.3f):%s", double(model[3].y), double(people_ground(model[3].x, model[3].z)), s.c_str());
        }
        // THE CAUSE OF "BODIES SINK INTO THE GROUND" (2026-12-04; a test body 27 - 36 cm in the field at
        // (1500, 900)): the pose came with its lower legs UNDER the ground (the dying body's dip lowered the hips
        // and the feet with them: character_animator.cpp pelvis), and the ground under a body is a height field -
        // a surface with one side. What begins under it is not pushed up: the shins hung through the ground for
        // good and the body sat on its thighs. So the physics gets the pose raised until no part is in the
        // ground (at most kRagRaise), and the DRAWN body starts lower by as much (LieState::lift) and is eased
        // up while it falls: nothing jumps. VIBE_NO_RAG_RAISE=1: as before.
        static const bool no_raise = std::getenv("VIBE_NO_RAG_RAISE") != nullptr;
        constexpr float kRagRaise = 0.6f;
        if (!no_raise && worst < -0.02f && worst > -kRagRaise) {
            for (int k = 0; k < kCorpseParts; ++k) { parts[k].a.y -= worst; parts[k].b.y -= worst; }
            lie_[size_t(c - corpses_.data())].lift = worst;
            rag_raise = -worst;
        }
    }
    glm::vec3 fp = c->origin;
    fp.y = people_ground(fp.x, fp.z);
    bool slab = false;
    {
        float low = 1.0e9f;
        for (int k = 0; k < kCorpseParts; ++k) low = std::min(low, std::min(parts[k].a.y, parts[k].b.y) - parts[k].radius);
        if (low > fp.y + 0.6f && low < fp.y + 40.0f && std::abs(velocity.y) < 1.0f) {
            const PhysicsWorld::RayHit under = physics_->raycast(glm::vec3(fp.x, low + 0.5f, fp.z), glm::vec3(0.0f, -1.0f, 0.0f), 1.0f);
            if (!under.hit || under.dynamic) { fp.y = low; slab = true; }
        }
    }
    c->rag = physics_->add_ragdoll(parts, kCorpseParts, velocity, slab ? &fp : nullptr, glm::vec3(0.0f, 1.0f, 0.0f), gh.data(), kGN, g_org, kGCell);
    if (!c->rag) return;
    const int blow_kind = blow ? blow->kind : 0;
    c->blow = uint8_t(blow_kind); c->fate = blow ? int8_t(blow->fate) : int8_t(-1);
    c->walk = blow && blow_kind == 0 ? blow->walk : glm::length(glm::vec2(velocity.x, velocity.z));
    c->held = 0.0f; c->expect = 0.0f; limp_[size_t(c - corpses_.data())] = 0.0f;
    // (it was in the middle of a movement: each part goes on as it went - a SHOT body no faster than a body
    //  falls, its middle no faster along the ground than it walked and a toppling body's own: npc/hit_physics.h.
    //  The reactions' clips move a body at up to 7 m/s along the ground at the moment the physics takes over.)
    glm::vec3 pv[kCorpseParts];
    {
        glm::vec3 mom(0.0f); float msum = 0.0f;
        const float lim = hit::shot_part_speed_limit(physics_->gravity());
        for (int k = 0; k < kCorpseParts; ++k) {
            pv[k] = part_velocity ? part_velocity[k] : velocity;
            if (blow_kind == 0 && part_velocity) pv[k] = hit::limit_speed(pv[k], lim);
            mom += pv[k] * parts[k].mass; msum += parts[k].mass;
        }
        if (blow_kind == 0 && part_velocity && msum > 0.0f) {
            const glm::vec3 com = mom / msum, held = hit::limit_ground_speed(com, hit::shot_ground_speed_limit(c->walk));
            if (held != com) {
                log::infof("[ragdoll] the reaction handed the body over at %.1f m/s along the ground: held to %.1f", double(glm::length(glm::vec2(com.x, com.z))), double(glm::length(glm::vec2(held.x, held.z))));
                for (int k = 0; k < kCorpseParts; ++k) pv[k] += held - com;
            }
        }
        if (std::getenv("VIBE_LOG_RAG_FLY")) {
            glm::vec3 m2(0.0f); float top = 0.0f; int tk = 0;
            for (int k = 0; k < kCorpseParts; ++k) { m2 += pv[k] * parts[k].mass; if (glm::length(pv[k]) > top) { top = glm::length(pv[k]); tk = k; } }
            if (msum > 0.0f) m2 /= msum;
            log::infof("[rag-fly] handed over (blow %d, walk %.1f, %s): middle v (%.2f %.2f %.2f), fastest %s %.1f m/s, raised %.2f m", blow_kind, double(c->walk),
                       part_velocity ? "the clip's part velocities" : "one velocity", double(m2.x), double(m2.y), double(m2.z), kParts[tk].bone, double(top), double(rag_raise));
        }
    }
    for (int k = 0; k < kCorpseParts; ++k) {
        c->q0[k] = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        c->p0[k] = (parts[k].a + parts[k].b) * 0.5f;
        physics_->ragdoll_part(c->rag, size_t(k), c->p0[k], c->q0[k]);
        c->half0[k] = (parts[k].b - parts[k].a) * 0.5f; c->rad[k] = parts[k].radius; c->mass[k] = parts[k].mass;
        if (part_velocity) physics_->ragdoll_set_velocity(c->rag, size_t(k), pv[k]);
    }
    {
        RagWatch& w = rag_watch_[size_t(c - corpses_.data())];
        for (int k = 1; k < kCorpseParts; ++k) {
            const glm::quat qi = glm::inverse(c->q0[kParts[k].parent]);
            w.c_loc[k] = qi * parts[k].twist1; w.pl_loc[k] = qi * parts[k].plane1; w.ax_loc[k] = qi * parts[k].axis;
            w.worst[k] = w.start[k]; w.flex_lo[k] = w.flex_hi[k] = w.start[k];
        }
    }
    // WHAT STRUCK IT (2026-12-03, npc/hit_physics.h; the owner: "shooting people sometimes result in people
    // flying 5 meters. unrealistic ... proper hit physics. right direction"). Was: speeds picked by hand - a
    // shove of 0.9 m/s for the whole body and 60 kg m/s on the trunk for a chest shot, the legs kicked out at
    // 1.6 m/s for a leg shot - and 22 kg m/s more for every further bolt through the body (corpse_bolt_hits):
    // six bullets' worth each, so a burst pushed a body along the ground and off it. Now the momentum of what
    // struck, where it struck, the way it went:
    //   a shot   one bullet's 3.6 kg m/s at the point it went in, on that part, along the shot: the limb jerks,
    //            the body (80 kg: 0.045 m/s) falls under its own weight;
    //   a car    every part gets the blow's speed by its height against the car's front edge - the legs go
    //            with the car, the trunk and head lag and come down on the bonnet (the car's own body in the
    //            physics); from a throw's speed on the bonnet's slope lifts it;
    //   a blast  every part the blast's speed, away from it and up: the only thing that throws.
    if (blow_kind == 1 || blow_kind == 2) {
        const float gain = glm::length(glm::vec2(blow->vel.x, blow->vel.z));
        const float up = blow_kind == 1 ? hit::scoop_up(gain, blow->edge) : 0.0f;
        float share = 0.0f, msum = 0.0f;
        for (int k = 0; k < kCorpseParts; ++k) {
            const float sh = blow_kind == 1 ? hit::part_share(c->p0[k].y - c->origin.y, blow->edge) : 1.0f;
            physics_->ragdoll_set_velocity(c->rag, size_t(k), pv[k] + blow->vel * sh + glm::vec3(0.0f, up * sh, 0.0f));
            share += sh * parts[k].mass; msum += parts[k].mass;
        }
        // (how far its middle's speed should take it: the parts' shares by their weight)
        c->expect = hit::throw_distance(glm::length(blow->vel) * (msum > 0.0f ? share / msum : 1.0f), physics_->gravity());
        log::infof("[ragdoll] %s: the body leaves at %.1f m/s (%.0f km/h)%s, toward (%.2f, %.2f); it should come to lie about %.1f m on", blow_kind == 1 ? "struck by a car" : "thrown by a blast",
                   double(gain), double(gain * 3.6f), up > 0.0f ? ", lifted by the bonnet" : "", gain > 1e-3f ? blow->vel.x / gain : 0.0f, gain > 1e-3f ? blow->vel.z / gain : 0.0f, double(c->expect));
    } else if (power > 0.0f && glm::dot(hit_dir, hit_dir) > 0.25f) {
        const glm::vec3 dir = glm::normalize(hit_dir);
        int near_k = 1;
        float near_d = 1e9f;
        for (int k = 0; k < kCorpseParts; ++k) {
            const float dd = seg_dist(hit_pos, parts[k].a, parts[k].b) - parts[k].radius;
            if (dd < near_d) { near_d = dd; near_k = k; }
        }
        const float J = hit::bullet_impulse(power);
        // (at the point the shot struck, brought onto the part: off its centre it spins it)
        const glm::vec3 ab = parts[near_k].b - parts[near_k].a;
        const float tt = glm::clamp(glm::dot(hit_pos - parts[near_k].a, ab) / std::max(glm::dot(ab, ab), 1e-8f), 0.0f, 1.0f);
        const glm::vec3 on = parts[near_k].a + ab * tt;
        physics_->ragdoll_impulse(c->rag, size_t(near_k), dir * J, on);
        // (the wound bleeds: npc_hits.cpp blood_wound - on the capsule's surface where the shot went in)
        {
            glm::vec3 out = hit_pos - on;
            out = glm::dot(out, out) > 1e-6f ? glm::normalize(out) : -dir;
            blood_wound(int(c - corpses_.data()), near_k, glm::inverse(c->q0[near_k]) * (on + out * parts[near_k].radius - c->p0[near_k]));
        }
        log::infof("[ragdoll] shot in the %s: %.1f kg m/s along (%.2f, %.2f, %.2f) - that part +%.2f m/s, the whole body +%.3f m/s", kParts[near_k].bone, double(J), dir.x, dir.y, dir.z,
                   double(hit::delta_v(J, parts[near_k].mass)), double(hit::delta_v(J, hit::kBodyMass)));
    }
    c->age = 0.0f;
    c->went = c->fastest = 0.0f; c->told = false; c->pelvis_last = c->p0[0];
    // (the raise is the physics' alone: the drawn body is taken from where each part WAS in the pose - corpses_update)
    if (rag_raise > 0.0f) for (int k = 0; k < kCorpseParts; ++k) c->p0[k].y -= rag_raise;
    c->car_pin = 0; c->pin_tried = false;
    c->av.id = 1;
    c->av.corpse = true;
    c->av.drawn = true;
    c->av.model = c->av.prev_model = glm::translate(glm::mat4(1.0f), c->origin);
    c->av.person = person;
    c->av.wounds = {}; c->av.wound_next = 0;
    if (from) { c->av.wounds = from->wounds; c->av.wound_next = from->wound_next; }      // (the bullet holes go with the body)
    c->av.dress = dress;
    c->av.build = from ? from->build : uint8_t(player_build_);
    c->av.outfit = from ? from->outfit : uint8_t(player_outfit_now());      // (what he wore: a player's chosen outfit)      // (no avatar: the local player's own body - a MetaHuman when player_mh says so)
    c->av.unarmed = true;
    // (no pop on the frame of the hand-over: the same mesh level, and last frame's pose and place
    //  of the body that was drawn, so its motion vectors go on - corpses_update shifts them on)
    c->av.mesh_lod = from ? from->mesh_lod : 0;
    c->av.palette = from ? from->palette_prev : -1;
    if (from && from->palette_prev >= 0) c->av.prev_model = from->prev_model * build;
    c->av.view_inv = view_inv;
    c->av.muzzle_t = 0.0f;
    c->av.recoil_t = 0.0f;
    c->av.settle = 0.0f;        // frames skinned since the physics went to sleep
    corpse_obstacles(0.0f);     // (the cars beside it are there before it falls)
    medic_corpse_fell(*c, hit_pos, from);      // (a case for the ambulances - dead, or wounded: medic_world.cpp)
}

// A bolt through a body that fell or is falling. The bolt's own body does not touch it (the
// physics' CORPSE layer: it would throw it out of sight); the part it passes through gets a
// knock a body can take - it jerks, and bleeds. True: the bolt ends here.
bool VulkanEngine::corpse_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit) {
    if (!physics_ || std::getenv("VIBE_TEST_BOLTS_HIT_BODIES")) return false;
    const glm::vec3 d = b - a;
    const float dd = glm::dot(d, d);
    if (dd < 1e-8f) return false;
    Corpse* best_c = nullptr; int best_k = -1; float best_t = 2.0f;
    for (Corpse& c : corpses_) {
        if (!c.rag) continue;
        for (int k = 0; k < kCorpseParts; ++k) {
            glm::vec3 p = c.p0[k]; glm::quat q = c.q0[k];
            if (!physics_->ragdoll_part(c.rag, size_t(k), p, q)) continue;
            if (glm::distance(p, a) > glm::length(d) + 1.5f) continue;
            // (the nearest the bolt's path comes to the part's axis: a few samples along the capsule do)
            const glm::vec3 h = (q * glm::inverse(c.q0[k])) * c.half0[k];
            for (int s = -2; s <= 2; ++s) {
                const glm::vec3 w = p + h * (float(s) * 0.5f);
                const float t = glm::clamp(glm::dot(w - a, d) / dd, 0.0f, 1.0f);
                if (glm::distance(a + d * t, w) < c.rad[k] + 0.05f && t < best_t) { best_t = t; best_c = &c; best_k = k; }
            }
        }
    }
    if (!best_c) return false;
    hit = a + d * best_t;
    const glm::vec3 dir = glm::normalize(d);
    // (one bullet's momentum, 3.6 kg m/s - npc/hit_physics.h. Was mass x 2.5, up to 22 kg m/s a bolt: a burst pushed the
    //  body along. VIBE_TEST_OLD_KNOCK=1: as it was, to show the fault.)
    static const bool old_knock = std::getenv("VIBE_TEST_OLD_KNOCK") != nullptr;
    physics_->ragdoll_impulse(best_c->rag, size_t(best_k), dir * (old_knock ? std::min(best_c->mass[best_k] * 2.5f, 22.0f) : hit::bullet_impulse()), hit);
    avatar_wound(best_c->av, hit, dir);
    spawn_blood(hit, dir);
    return true;
}

// WHAT A BODY THAT FELL LIES ON. The physics' world (Jolt, NON_MOVING) has the level's boxes -
// castle, walls, the station's and the pavilion's .col boxes (tables, counters, booths, stools,
// benches, desks), trees, rocks, bridges - the home terrain and each body's own floor slab; the
// driven car is a vehicle of the physics (layer CAR). It did NOT have what is no obstacle to a
// walker: the chairs (a chair is sat on: the station's 16 diner chairs, the pavilion's desk and
// meeting chairs, its sofas have no collider at all) and every car but the driven one (the
// parked cars and the NPC engine's have no physics). A body shot beside them fell through.
// Now, in the physics' CORPSE layer (only fallen bodies meet them; walkers, bolts and the driven
// car do not): a seat and a backrest box for every such seat of the sites' .nav files (made
// once), and the cars within 9 m of a body as bodies moved with them (PhysicsWorld::
// corpse_cars_set; while any body lies there). VIBE_LOG_CORPSE_OBST=1: what was added.
void VulkanEngine::corpse_obstacles(float dt) {
    if (!physics_) return;
    static const bool lg = std::getenv("VIBE_LOG_CORPSE_OBST") != nullptr;
    if (!corpse_props_made_) {
        corpse_props_made_ = true;
        std::vector<PhysicsWorld::CorpseProp> props;
        auto read = [&](const char* path, glm::vec3 base) {
            if (base == glm::vec3(0.0f)) return;                      // (the site is not placed)
            FILE* fp = std::fopen(path, "r");
            if (!fp) return;
            char line[256], kind[32];
            int n = 0;
            while (std::fgets(line, sizeof(line), fp)) {
                float x, y, z, yaw;
                if (std::sscanf(line, "seat %31s %f %f %f %f", kind, &x, &y, &z, &yaw) != 5) continue;
                const std::string k(kind);
                // seat half width / half depth / height under the top, the back's offset behind,
                // its height above the seat and its half width (the models: tools/gasstation
                // chair(), tools/office chair() and sofa())
                float hw, hd, h, back, bh, bw;
                if (k == "chair")                    { hw = 0.21f; hd = 0.21f; h = 0.50f; back = 0.215f; bh = 0.42f; bw = 0.20f; }
                else if (k == "desk" || k == "meet") { hw = 0.24f; hd = 0.22f; h = 0.40f; back = 0.25f;  bh = 0.55f; bw = 0.22f; }
                else if (k == "sofa")                { hw = 0.40f; hd = 0.30f; h = 0.42f; back = 0.36f;  bh = 0.40f; bw = 0.40f; }
                else continue;                        // (stools, booths, benches, picnic tables: colliders of their own)
                const glm::vec3 s = base + glm::vec3(x, y, z);
                const glm::vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw));
                // (a box turned by -yaw about y has its x axis along the seat's right: (cos yaw, 0, sin yaw))
                props.push_back({ s - glm::vec3(0.0f, 0.5f * h, 0.0f), glm::vec3(hw, 0.5f * h, hd), -yaw });
                props.push_back({ s - fwd * back + glm::vec3(0.0f, 0.5f * bh + 0.05f, 0.0f), glm::vec3(bw, 0.5f * bh, 0.03f), -yaw });
                ++n;
            }
            std::fclose(fp);
            log::infof("[ragdoll] %d seats of %s are something a fallen body lies on", n, path);
        };
        read("assets/gasstation/gasstation.nav", station_pos_);
        read("assets/office/office.nav", office_pos_);
        if (!props.empty()) physics_->corpse_props_add(props.data(), props.size());
    }
    // THE BUS STOPS' SHELTERS (2026-12-01): the bench, the glass back and ends and the bin
    // (tools/bus/make_bus.py stop(): x along the kerb, y back from it, z up; the strip itself is
    // ground: people_ground). Nothing else had them: a body fell through the bench and the glass.
    // Once per stop, when the NPC world has laid them out (four stops: twenty boxes).
    if (static int stops_done = 0; npc_) {
        glm::vec3 kerb; float yaw = 0.0f;
        std::vector<PhysicsWorld::CorpseProp> props;
        int i = stops_done;
        for (; npc_->bus_stop(i, kerb, yaw); ++i) {
            const glm::vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
            auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
                const glm::vec3 m = kerb - fwd * (0.5f * (x0 + x1)) + right * (0.5f * (y0 + y1)) + glm::vec3(0.0f, 0.5f * (z0 + z1), 0.0f);
                // (a box turned by -yaw: its x along `right` - the stop's depth - its z along the kerb)
                props.push_back({ m, glm::vec3(0.5f * (y1 - y0), 0.5f * (z1 - z0), 0.5f * (x1 - x0)), -yaw });
            };
            box(-1.5f, 2.30f, 0.14f, 1.5f, 2.70f, 0.57f);         // the bench (slats, legs; 4 cm under its top: one shot sitting on it is not inside it)
            box(-2.0f, 2.86f, 0.14f, 2.0f, 2.94f, 2.45f);         // the glass back and its posts
            box(-2.04f, 1.85f, 0.34f, -1.96f, 2.90f, 2.35f);      // the glass ends
            box(1.96f, 1.85f, 0.34f, 2.04f, 2.90f, 2.35f);
            box(-3.1f, 2.0f, 0.14f, -2.7f, 2.4f, 1.0f);           // the bin
        }
        if (i > stops_done) {
            physics_->corpse_props_add(props.data(), props.size());
            log::infof("[ragdoll] %d bus stop shelter(s) are something a fallen body lies on", i - stops_done);
            stops_done = i;
        }
    }
    // The cars near any body that lies or falls.
    static std::vector<PhysicsWorld::CorpseCar> cars;
    cars.clear();
    // (2026-12-01: round where the pelvis IS - a body in a car that rolls on goes with it - and a body
    //  in a car's cabin gets the cabin's inside and is held in its seat: jeep.cpp car_inside)
    uint32_t inside_of[6] = {};
    static_assert(std::tuple_size<decltype(corpses_)>::value == 6, "inside_of");
    for (size_t ci = 0; ci < corpses_.size(); ++ci) {
        const Corpse& c = corpses_[ci];
        if (!c.rag) continue;
        glm::vec3 pel = c.p0[0]; glm::quat pq;
        physics_->ragdoll_part(c.rag, 0, pel, pq);
        const size_t before = cars.size();
        corpse_car_bodies(pel, 9.0f, cars);
        for (size_t i = before; i < cars.size(); ++i) if (cars[i].key & 0x40000000u) inside_of[ci] = cars[i].key;
        // (one car near two bodies: once)
        for (size_t i = before; i < cars.size();) {
            bool dup = false;
            for (size_t j = 0; j < before; ++j) if (cars[j].key == cars[i].key) dup = true;
            if (dup) cars.erase(cars.begin() + ptrdiff_t(i)); else ++i;
        }
    }
    // (a car with a body inside is its inside only: its solid boxes round the same body would throw it out)
    {
        std::vector<uint32_t> inside;
        for (const auto& o : cars) if (o.key & 0x40000000u) inside.push_back(o.key & ~0x40000000u);
        if (!inside.empty())
            cars.erase(std::remove_if(cars.begin(), cars.end(), [&](const PhysicsWorld::CorpseCar& k) {
                return !(k.key & 0x40000000u) && std::find(inside.begin(), inside.end(), k.key) != inside.end(); }), cars.end());
    }
    const size_t had = physics_->corpse_cars_count();
    physics_->corpse_cars_set(cars.data(), cars.size(), dt);
    if (lg && had != physics_->corpse_cars_count()) log::infof("[ragdoll] %zu car(s) are something a fallen body lies on", physics_->corpse_cars_count());
    // (the seat belt: once, the moment it falls; VIBE_NO_CAR_PIN=1 leaves it loose in the cabin)
    static const bool no_pin = std::getenv("VIBE_NO_CAR_PIN") != nullptr;
    for (size_t ci = 0; ci < corpses_.size(); ++ci) {
        Corpse& c = corpses_[ci];
        if (!c.rag || c.pin_tried) continue;
        c.pin_tried = true;
        if (!inside_of[ci]) continue;
        c.car_pin = (!no_pin && physics_->ragdoll_pin_to_corpse_car(c.rag, 0, inside_of[ci], 0.12f)) ? inside_of[ci] : 0u;
        log::infof("[ragdoll] a body died in a car (key %u): it stays in the cabin%s", inside_of[ci] & 0xFFFFu, c.car_pin ? ", its pelvis held to the seat" : " (not held)");
    }
}

void VulkanEngine::corpses_update(float dt) {
    if (!physics_) return;
    corpse_obstacles(dt);
    static const float kLife = 25.0f;
    const size_t nb = body_bones_.size();
    // A BODY LIES ON THE LAND AS DRAWN (LieState, above). The land as the eye sees it at a point - what people
    // stand on where that is not open land (a pad, a deck) or the point is beyond the close land's reach:
    static const bool no_lie = std::getenv("VIBE_NO_LIE_RELIEF") != nullptr || std::getenv("VIBE_RAG_FIELD_CLOSE") != nullptr;
    static const bool log_lie = std::getenv("VIBE_LOG_LIE") != nullptr;
    const glm::vec3 lie_eye = current_frame_view_.eye_pos;
    const int lie_oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24);
    const auto drawn_at = [&](float x, float z, float stand) {
        const float ed = glm::distance(glm::vec3(x, stand, z), lie_eye);
        const float cl = ed < 60.0f ? ground_close(x, z, stand, sample_terrain_height(x, z), rt_.water_level, lie_oct, ed) : kGroundNotLand;
        return cl > kGroundNotLand * 0.5f ? std::clamp(cl, stand - npc::kCloseMax, stand + npc::kCloseMax) : stand;
    };
    // (both ends of every part's capsule: `need` the most an underside lies under the drawn land, `gap` the
    //  least it is over the physics' ground - npc/foot_height.h lying_lift)
    const auto lie_measure = [&](const Corpse& c, float& need, float& gap) {
        need = npc::kNoSolid; gap = 1e9f;
        for (int k = 0; k < kCorpseParts; ++k) {
            glm::vec3 p = c.p0[k]; glm::quat q = c.q0[k];
            if (!physics_->ragdoll_part(c.rag, size_t(k), p, q)) continue;
            const glm::vec3 h = (q * glm::inverse(c.q0[k])) * c.half0[k];
            const float hl = std::max(glm::length(h), 1e-4f), r = std::min(c.rad[k], 2.0f * hl * 0.49f);
            const glm::vec3 hc = h * (std::max(hl - r, 0.0f) / hl);
            // (its two ends, and a little beyond each: the hand, the foot - flesh the capsules do not reach; 6 cm: with more a body on a slope hung a hand over the land)
            const glm::vec3 beyond = h * ((hl + 0.06f) / hl);
            for (int e = 0; e < 4; ++e) {
                const glm::vec3 end = e == 0 ? p - hc : e == 1 ? p + hc : e == 2 ? p - beyond : p + beyond;
                const float bottom = end.y - (e < 2 ? r : std::min(r, 0.045f)), stand = people_ground(end.x, end.z);
                gap = std::min(gap, bottom - stand);
                if (bottom - stand > 0.6f) continue;                 // (held up in the air: it rests on nothing here)
                need = std::max(need, drawn_at(end.x, end.z, stand) - bottom);
            }
        }
    };
    for (Corpse& c : corpses_) {
        if (!c.rag) continue;
        c.av.palette_prev = c.av.palette;        // (on the first frame: the living body's last pose, set by corpse_spawn)
        if (c.age > 0.0f) c.av.prev_model = c.av.model;
        c.av.palette = -1;
        c.age += dt;
        if (c.age > kLife && !medic_keeps_corpse(c)) {          // (an ambulance on its way: it stays - medic_world.cpp)
            physics_->remove_ragdoll(c.rag);
            c.rag = 0;
            c.av.drawn = false;
            continue;
        }
        // A SHOT BODY FALLS (npc/hit_physics.h): the first second no part of it moves faster than a body falls,
        // whatever pushes it - a seat it was shot on, a wall it stood in. Not while a car that moves is at it:
        // that is a blow of its own. What had to be held is said with the rest ("pushed to").
        // (2026-12-05, npc/hit_physics.h "THE LAST WAYS A SHOT BODY FLEW": kShotHold, its middle held too, and only a
        //  car that touches it - its footprint - lets it go; a car that passes a lane over is no blow)
        if (c.blow == 0 && c.age < hit::kShotHold && !c.car_pin) {
            glm::vec3 pel = c.p0[0]; glm::quat pq;
            physics_->ragdoll_part(c.rag, 0, pel, pq);
            bool car = false;
            for (const JeepState* J : jeep_all_)
                if (J && J->posed && glm::length(J->st.velocity) > 1.0f) {
                    const glm::vec3 f = glm::vec3(J->st.body[2]);      // (its body's z: the car's length)
                    if (hit::car_at_body(glm::vec3(J->st.body[3]), std::atan2(-f.x, f.z), 2.6f, 1.1f, pel)) car = true;
                }
            for (const npc::View& v : npc_views_) if (v.kind == npc::Kind::Car && !v.hidden && std::abs(v.speed) > 1.0f && hit::car_at_body(v.pos, v.yaw, 2.6f, 1.1f, pel)) car = true;
            if (!car) {
                const float lim = std::max(hit::shot_part_speed_limit(physics_->gravity()), c.walk + 6.0f);
                const float top = physics_->ragdoll_limit_speed(c.rag, lim);
                if (top > lim) c.held = std::max(c.held, top);
                // its middle: no faster along the ground than it walked and a topple (every part alike: the fall is kept)
                glm::vec3 mom(0.0f); float msum = 0.0f;
                for (int k = 0; k < kCorpseParts; ++k) { mom += physics_->ragdoll_part_velocity(c.rag, size_t(k)) * c.mass[k]; msum += c.mass[k]; }
                if (msum > 0.0f) {
                    const glm::vec3 com = mom / msum, fix = hit::shot_hold_correction(com, c.walk);
                    if (glm::dot(fix, fix) > 1e-6f) {
                        for (int k = 0; k < kCorpseParts; ++k) physics_->ragdoll_set_velocity(c.rag, size_t(k), physics_->ragdoll_part_velocity(c.rag, size_t(k)) + fix);
                        c.held = std::max(c.held, glm::length(glm::vec2(com.x, com.z)));
                    }
                }
            }
        }
        // A LIMP BODY DOES NOT STAND, SQUAT OR KNEEL (engine/ragdoll_joints.h limp_topple): a body held up on its own folded
        // legs is pulled over sideways until it lies. Not a body held in a car's seat.
        // VIBE_NO_LIMP_TOPPLE=1: without (as before, to compare).
        float fly_pull = 0.0f;
        if (static const bool no_limp = std::getenv("VIBE_NO_LIMP_TOPPLE") != nullptr; !no_limp && !c.car_pin && limp_[size_t(&c - corpses_.data())] < ragdoll::kLimpMost && dt > 0.0f) {
            glm::vec3 pp0 = c.p0[0], pp1 = c.p0[1]; glm::quat q0 = c.q0[0], q1 = c.q0[1];
            if (physics_->ragdoll_part(c.rag, 0, pp0, q0) && physics_->ragdoll_part(c.rag, 1, pp1, q1)) {
                const glm::vec3 a = ragdoll::limp_topple((q1 * glm::inverse(c.q0[1])) * c.half0[1], (q0 * glm::inverse(c.q0[0])) * c.half0[0], pp0.y - people_ground(pp0.x, pp0.z),
                                                         glm::length(physics_->ragdoll_part_velocity(c.rag, 0)), c.age, ((&c - corpses_.data()) & 1) != 0);
                if (glm::dot(a, a) > 0.0f) {
                    fly_pull = glm::length(a) * ragdoll::limp_pull(limp_[size_t(&c - corpses_.data())]);
                    physics_->ragdoll_impulse(c.rag, 1, a * (ragdoll::limp_pull(limp_[size_t(&c - corpses_.data())]) * physics_->gravity() * (c.mass[1] + c.mass[2]) * std::min(dt, 0.05f)), pp1);      // (it wakes a body that fell asleep standing)
                    limp_[size_t(&c - corpses_.data())] += dt;
                }
            }
        }
        // VIBE_LOG_RAG_FLY=1: every frame of a body's first 0.6 s - its pelvis over the ground and its velocity, the body's
        // middle's velocity, its fastest part, and the limp pull (in the chest's and head's weights) put on it this frame.
        if (static const bool log_fly = std::getenv("VIBE_LOG_RAG_FLY") != nullptr; log_fly && c.age < 0.6f) {
            glm::vec3 pp = c.p0[0]; glm::quat pq;
            physics_->ragdoll_part(c.rag, 0, pp, pq);
            const glm::vec3 pv = physics_->ragdoll_part_velocity(c.rag, 0);
            glm::vec3 mom(0.0f); float msum = 0.0f, top = 0.0f; int tk = 0;
            for (int k = 0; k < kCorpseParts; ++k) {
                const glm::vec3 v = physics_->ragdoll_part_velocity(c.rag, size_t(k));
                mom += v * c.mass[k]; msum += c.mass[k];
                if (glm::length(v) > top) { top = glm::length(v); tk = k; }
            }
            const glm::vec3 cm = msum > 0.0f ? mom / msum : glm::vec3(0.0f);
            log::infof("[rag-fly] body %d t %.3f: pelvis %.2f m up, %.2f m from where it stood, v (%.2f %.2f %.2f); middle v (%.2f %.2f %.2f); fastest %s %.1f m/s; pull %.2f",
                       int(&c - corpses_.data()), double(c.age), double(pp.y - people_ground(pp.x, pp.z)), double(glm::length(glm::vec2(pp.x - c.origin.x, pp.z - c.origin.z))),
                       double(pv.x), double(pv.y), double(pv.z), double(cm.x), double(cm.y), double(cm.z), kParts[tk].bone, double(top), double(fly_pull));
        }
        if (!c.told && c.age >= 3.0f) {
            c.told = true;
            if (const float lt = limp_[size_t(&c - corpses_.data())]; lt > 0.0f) log::infof("[ragdoll] it was held up on its own folded legs for %.2f s: pulled over sideways (limp_topple)", double(lt));
            if (c.held > 0.0f) log::warnf("[ragdoll] a shot body was pushed to %.1f m/s by what it stood or sat in: held to a fall's speed", double(c.held));
            if (c.car_pin) log::infof("[ragdoll] a body in a car went %.1f m with it from (%.1f, %.1f, %.1f), top speed %.1f m/s", double(c.went), c.p0[0].x, c.p0[0].y, c.p0[0].z, double(c.fastest));
            else if (c.blow != 0) log::infof("[ragdoll] %s: it went %.1f m from (%.1f, %.1f, %.1f) (about %.1f m expected), top speed %.1f m/s", c.blow == 1 ? "struck by a car" : "thrown by a blast", double(c.went), c.p0[0].x, c.p0[0].y, c.p0[0].z, double(c.expect), double(c.fastest));
            else if (c.went > 3.0f) log::warnf("[ragdoll] a body flew %.1f m from (%.1f, %.1f, %.1f), top speed %.1f m/s", double(c.went), c.p0[0].x, c.p0[0].y, c.p0[0].z, double(c.fastest));
            else log::infof("[ragdoll] fell within %.1f m of (%.1f, %.1f, %.1f), top speed %.1f m/s", double(c.went), c.p0[0].x, c.p0[0].y, c.p0[0].z, double(c.fastest));
            // where it lies: the lowest part's bottom against the ground drawn under it (people_ground: land, pads,
            // a bus stop's strip, a deck) and against what the physics has there (a ray at the static world)
            {
                int lk = 0; float low_gap = 1e9f, low_y = 0.0f, low_g = 0.0f;
                for (int k = 0; k < kCorpseParts; ++k) {
                    glm::vec3 p = c.p0[k]; glm::quat q = c.q0[k];
                    if (!physics_->ragdoll_part(c.rag, size_t(k), p, q)) continue;
                    // (the capsule as the physics has it: its radius at most 0.49 of its length - add_ragdoll - and the
                    //  half-length from the middle to a cap's tip, so the cylinder's end is that less the radius)
                    const glm::vec3 h = (q * glm::inverse(c.q0[k])) * c.half0[k];
                    const float hl = std::max(glm::length(h), 1e-4f), r = std::min(c.rad[k], 2.0f * hl * 0.49f);
                    const glm::vec3 hc = h * (std::max(hl - r, 0.0f) / hl);
                    const glm::vec3 lowest = p - glm::vec3(0.0f, r, 0.0f) + (hc.y > 0.0f ? -hc : hc);
                    const float g = people_ground(lowest.x, lowest.z);
                    if (lowest.y - g < low_gap) { low_gap = lowest.y - g; lk = k; low_y = lowest.y; low_g = g; }
                }
                glm::vec3 lp = c.p0[lk]; glm::quat lq;
                physics_->ragdoll_part(c.rag, size_t(lk), lp, lq);
                const PhysicsWorld::RayHit rh = physics_->raycast_static(glm::vec3(lp.x, lp.y + 1.0f, lp.z), glm::vec3(0.0f, -1.0f, 0.0f), 4.0f);
                (low_gap < -0.03f ? log::warnf : log::infof)("[ragdoll] lies with its %s %.1f cm %s the ground drawn there (part bottom %.3f, ground %.3f, the physics' ground %s%.3f)",
                    kParts[lk].bone, double(std::abs(low_gap) * 100.0f), low_gap < 0.0f ? "INTO" : "over", double(low_y), double(low_g), rh.hit ? "" : "none ", double(rh.position.y));
                // ... and against the land AS DRAWN from where the eye is (LieState: the drawn body is moved onto it)
                {
                    const LieState& L = lie_[size_t(&c - corpses_.data())];
                    float need = 0.0f, gap = 0.0f;
                    lie_measure(c, need, gap);
                    const float in = need > npc::kNoSolid * 0.5f ? need - L.lift : 0.0f;       // (> 0: that far in the drawn land)
                    (in > 0.03f ? log::warnf : log::infof)("[ragdoll] on the land as drawn from %.1f m: the drawn body moved %+.1f cm; its deepest part %.1f cm %s that land (without the move %.1f cm %s)",
                        double(glm::distance(c.pelvis_last, lie_eye)), double(L.lift * 100.0f), double(std::abs(in) * 100.0f), in > 0.0f ? "INTO" : "over",
                        double(std::abs(need) * 100.0f), need > 0.0f ? "INTO" : "over");
                    if (log_lie) {
                        // (every part: its middle's height over what people stand on, how far its axis leans out of
                        //  the level, its underside's gap)
                        std::string ps;
                        for (int k = 0; k < kCorpseParts; ++k) {
                            glm::vec3 p = c.p0[k]; glm::quat q = c.q0[k];
                            if (!physics_->ragdoll_part(c.rag, size_t(k), p, q)) continue;
                            const glm::vec3 h = (q * glm::inverse(c.q0[k])) * c.half0[k];
                            const float hl = std::max(glm::length(h), 1e-4f), r = std::min(c.rad[k], 2.0f * hl * 0.49f), st = people_ground(p.x, p.z);
                            char b[96]; std::snprintf(b, sizeof(b), "%s%s %+.0f/%.0f/%+.0f", ps.empty() ? "" : ", ", kParts[k].bone, double((p.y - st) * 100.0f), double(std::abs(h.y) / hl * 90.0f), double((p.y - r - std::abs(h.y) * std::max(hl - r, 0.0f) / hl - st) * 100.0f));
                            ps += b;
                        }
                        log::infof("[ragdoll] lie: parts (middle cm over the ground / lean / underside cm): %s", ps.c_str());
                        // what a height field of the drawn land would do here: over 4 x 4 m round the pelvis, the
                        // drawn land against a field of itself at the body's cell (0.5 m), read between its points
                        const float cell = 0.5f, x0 = std::floor(c.pelvis_last.x / cell) * cell - 2.0f, z0 = std::floor(c.pelvis_last.z / cell) * cell - 2.0f;
                        const auto dr = [&](float x, float z) { return drawn_at(x, z, people_ground(x, z)); };
                        float over = 0.0f, under = 0.0f, lo = 1e9f, hi = -1e9f, sum = 0.0f; int n = 0;
                        for (int j = 0; j < 8; ++j) for (int i = 0; i < 8; ++i) {
                            const float x = x0 + cell * float(i), z = z0 + cell * float(j);
                            const float g00 = dr(x, z), g10 = dr(x + cell, z), g01 = dr(x, z + cell), g11 = dr(x + cell, z + cell);
                            for (int v = 0; v < 8; ++v) for (int u = 0; u < 8; ++u) {
                                const float fu = (float(u) + 0.5f) / 8.0f, fv = (float(v) + 0.5f) / 8.0f, px = x + cell * fu, pz = z + cell * fv;
                                const float d = dr(px, pz), f = glm::mix(glm::mix(g00, g10, fu), glm::mix(g01, g11, fu), fv), rel = d - people_ground(px, pz);
                                over = std::max(over, d - f); under = std::max(under, f - d);
                                lo = std::min(lo, rel); hi = std::max(hi, rel); sum += rel; ++n;
                            }
                        }
                        log::infof("[ragdoll] lie: the land as drawn here lies %+.1f .. %+.1f cm (mean %+.1f) over what people stand on; a 0.5 m height field of it would lie up to %.1f cm UNDER it and %.1f cm over it between its points",
                                   double(lo * 100.0f), double(hi * 100.0f), double(sum / float(n) * 100.0f), double(over * 100.0f), double(under * 100.0f));
                    }
                }
                // THE DRAWN BODY: its mesh (the level-2 body and head kept on the CPU for the ray tracer, skinned here
                // with the body's last palette) - its lowest vertex against the ground drawn under it, and how far
                // the flesh reaches below the capsules there (the flesh the shapes do not hold up)
                // (a measurement for test runs and VIBE_LOG_LIE only, since 2026-12-06: skinning the whole mesh here and
                //  asking the ground under every vertex was a 22 - 62 ms frame three seconds after every death -
                //  "[hitch] +pose-corpses" in the owner's sessions. 2026-12-09: VIBE_LOG_LIE only - in every test run it was a
                //  560 - 620 ms frame three seconds after a death on a MetaHuman body, 130 000 vertices: a hitch that looked like the game's)
                if (log_lie && !c.av.pose_rows.empty() && body_rt_rest_.size() == body_rt_skin_.size()) {
                    const std::vector<glm::vec4>& R = c.av.pose_rows;
                    const size_t nbr = std::min(R.size() / 3, body_bones_.size());
                    const int bld = int(c.av.build);
                    const std::vector<glm::vec3>* bj = bld > 0 && bld < kPeopleBuilds && people_ && people_->build_joints[bld].size() >= nbr ? &people_->build_joints[bld] : nullptr;
                    float m_gap = 1e9f, m_y = 0.0f, m_g = 0.0f; int n_in = 0, m_bone = -1;
                    std::vector<int> in_by_bone(body_bones_.size(), 0);
                    for (size_t i = 0; i < body_rt_rest_.size(); ++i) {
                        const glm::vec3 v = body_rt_rest_[i].position;
                        const Vertex& s = body_rt_skin_[i];
                        const float bi[4] = { s.position.x, s.position.y, s.position.z, s.normal.x }, bw[4] = { s.normal.y, s.normal.z, s.uv.x, s.uv.y };
                        glm::vec3 o(0.0f);
                        for (int k = 0; k < 4; ++k) {
                            const size_t b = size_t(bi[k]);
                            if (bw[k] <= 0.0f || b >= nbr) continue;
                            // (the palette is on the person's build's joints: the soldier's vertex goes with its bone,
                            //  from the bone's own joint - R (v - head) + the build's joint)
                            const glm::vec3 jb = bj ? (*bj)[b] : body_bones_[b].head;
                            const glm::vec4 x(v - body_bones_[b].head + jb, 1.0f);
                            o += bw[k] * glm::vec3(glm::dot(R[b * 3 + 0], x), glm::dot(R[b * 3 + 1], x), glm::dot(R[b * 3 + 2], x));
                        }
                        const glm::vec3 w = glm::vec3(c.av.model * glm::vec4(o, 1.0f));
                        const float g = log_lie ? drawn_at(w.x, w.z, people_ground(w.x, w.z)) : people_ground(w.x, w.z), d = w.y - g;      // (VIBE_LOG_LIE: against the land as the eye sees it)
                        int dom = 0; for (int q = 1; q < 4; ++q) if (bw[q] > bw[dom]) dom = q;
                        const int db = size_t(bi[dom]) < body_bones_.size() ? int(bi[dom]) : 0;
                        if (d < -0.01f) { ++n_in; ++in_by_bone[size_t(db)]; }
                        if (d < m_gap) { m_gap = d; m_y = w.y; m_g = g; m_bone = db; }
                    }
                    (m_gap < -0.02f ? log::warnf : log::infof)("[ragdoll] its drawn body's lowest point is %.1f cm %s the ground drawn there (%.3f vs %.3f); %d of %zu vertices more than 1 cm into it",
                        double(std::abs(m_gap) * 100.0f), m_gap < 0.0f ? "INTO" : "over", double(m_y), double(m_g), n_in, body_rt_rest_.size());
                    std::string who;
                    for (int t = 0; t < 4; ++t) {
                        const auto it = std::max_element(in_by_bone.begin(), in_by_bone.end());
                        if (*it <= 0) break;
                        who += (who.empty() ? "" : ", ") + body_bones_[size_t(it - in_by_bone.begin())].name + " " + std::to_string(*it);
                        *it = 0;
                    }
                    log::infof("[ragdoll]   the lowest on %s; the vertices into it by bone: %s", m_bone >= 0 ? body_bones_[size_t(m_bone)].name.c_str() : "-", who.empty() ? "none" : who.c_str());
                }
            }
            // its joints over the fall: a cone's worst (1 = on its anatomical limit), a hinge's flexion range (deg)
            {
                const RagWatch& w = rag_watch_[size_t(&c - corpses_.data())];
                std::string s;
                char buf[96];
                for (int k = 1; k < kCorpseParts; ++k) {
                    const ragdoll::Joint& j = ragdoll::kJoints[k];
                    if (j.hinge) std::snprintf(buf, sizeof(buf), "%s%s %.0f..%.0f", s.empty() ? "" : ", ", j.name, double(w.flex_lo[k] / ragdoll::kDeg), double(w.flex_hi[k] / ragdoll::kDeg));
                    else std::snprintf(buf, sizeof(buf), "%s%s %.2f (start %.2f)", s.empty() ? "" : ", ", j.name, double(w.worst[k]), double(w.start[k]));
                    s += buf;
                }
                log::infof("[ragdoll] joints over the fall: %s", s.c_str());
            }
        }
        // A BODY IN THE WATER (2026-11-29, after the reference game, whose solver's read-back moves what lies in
        // the water): it sank and lay on the bed like on land. Per part, its share under the surface as drawn
        // (water_surface_live; three points along the capsule) lifts it by 1.06 x its weight x that share - a body
        // floats low, most of it under - and the water drags it toward the current (water_flow_at) and damps its
        // bobbing. A fall into the water splashes. Its pelvis's velocity goes to the solver as a body: a wake.
        // VIBE_LOG_CORPSE_WATER=1: share, velocity, every second.
        {
            float wet_sum = 0.0f, m_sum = 0.0f;
            glm::vec3 pel(0.0f);
            for (int k = 0; k < kCorpseParts; ++k) {
                glm::vec3 p = c.p0[k]; glm::quat q = c.q0[k];
                if (!physics_->ragdoll_part(c.rag, size_t(k), p, q)) continue;
                if (k == 0) pel = p;
                m_sum += c.mass[k];
                if (!rt_.water_enabled || !water_at(p.x, p.z)) continue;
                const float ws = water_surface_live(p.x, p.z);
                const glm::vec3 h = (q * glm::inverse(c.q0[k])) * c.half0[k];
                const float r = std::max(c.rad[k], 0.03f);
                float s = 0.0f;
                for (int j = -1; j <= 1; ++j) s += glm::clamp((ws - (p.y + h.y * float(j) - r)) / (2.0f * r), 0.0f, 1.0f);
                s *= 1.0f / 3.0f;
                if (s <= 0.0f) continue;
                wet_sum += s * c.mass[k];
                const glm::vec2 cur = water_flow_at(p.x, p.z);
                const glm::vec3 dv(cur.x - c.vel.x, -c.vel.y, cur.y - c.vel.z);
                const float kd = std::min(dt * 1.6f, 0.5f), kv = std::min(dt * 2.6f, 0.6f);
                const glm::vec3 I = glm::vec3(0.0f, c.mass[k] * physics_->gravity() * 1.06f * s * dt, 0.0f)      // (the physics' own fall: 25, not 9.81 - at 9.81 it lay on the bed)
                                  + c.mass[k] * s * glm::vec3(dv.x * kd, dv.y * kv, dv.z * kd);
                physics_->ragdoll_impulse(c.rag, size_t(k), I, p);
            }
            const float wet = m_sum > 0.0f ? wet_sum / m_sum : 0.0f;
            if (dt > 1e-4f && c.age > 0.0f) c.vel = glm::mix(c.vel, (pel - c.pelvis_last) / dt, 0.5f);
            if (c.wet < 0.05f && wet > 0.12f && c.vel.y < -1.5f)
                spawn_water_splash(glm::vec3(pel.x, water_surface_live(pel.x, pel.z), pel.z), glm::clamp(-c.vel.y / 4.0f, 0.5f, 1.6f));
            c.wet = wet;
            if (static const bool lw = std::getenv("VIBE_LOG_CORPSE_WATER") != nullptr; lw && wet > 0.0f && frame_number_ % 60 == 0)
                log::infof("[ragdoll] in water %.2f at (%.1f, %.2f, %.1f), velocity (%.2f, %.2f, %.2f)", double(wet), pel.x, pel.y, pel.z, double(c.vel.x), double(c.vel.y), double(c.vel.z));
        }
        // On the land as drawn: how far the drawn body is moved (a body at rest: again only when the eye moved)
        LieState& L = lie_[size_t(&c - corpses_.data())];
        const bool asleep = !physics_->ragdoll_active(c.rag);
        if (no_lie || c.car_pin || c.wet > 0.05f) L.want = 0.0f;
        else if (!asleep || glm::distance(L.eye, lie_eye) > 0.5f) {
            float need = 0.0f, gap = 0.0f;
            lie_measure(c, need, gap);
            L.want = npc::lying_lift(need, gap);
            L.eye = lie_eye;
        }
        const float lift_was = L.lift;
        { const float step = npc::kFootSpeed * std::max(dt, 0.0f); L.lift += std::clamp(L.want - L.lift, -step, step); }
        // Lying still: the final pose is sent again, nothing more to do.
        if (asleep) {
            if (c.av.settle >= 2.0f && !c.av.pose_rows.empty() && L.lift == lift_was) { c.av.palette = body_push_rows(c.av.pose_rows); continue; }
            c.av.settle += 1.0f;
        }
        else c.av.settle = 0.0f;
        CPU_SCOPE("ragdoll");
        if (std::getenv("VIBE_RAGDOLL_DEBUG") && (frame_number_ % 20) == 0) {
            glm::vec3 p; glm::quat q; physics_->ragdoll_part(c.rag, 0, p, q);
            const PhysicsWorld::RayHit h = physics_->raycast(c.origin + glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 20.0f);
            log::infof("[ragdoll] age %.2f pelvis %.2f %.2f %.2f  origin %.2f %.2f %.2f  physics ground y %.2f (hit %d dyn %d)", c.age, p.x, p.y, p.z, c.origin.x, c.origin.y, c.origin.z, h.position.y, int(h.hit), int(h.dynamic));
        }
        glm::quat dq[kCorpseParts];
        glm::vec3 pp[kCorpseParts];
        for (int k = 0; k < kCorpseParts; ++k) {
            glm::vec3 p = c.p0[k];
            glm::quat q = c.q0[k];
            physics_->ragdoll_part(c.rag, size_t(k), p, q);
            dq[k] = q * glm::inverse(c.q0[k]);
            pp[k] = p;
        }
        {
            RagWatch& w = rag_watch_[size_t(&c - corpses_.data())];
            glm::quat qk[kCorpseParts];
            for (int k = 0; k < kCorpseParts; ++k) qk[k] = dq[k] * c.q0[k];
            for (int k = 1; k < kCorpseParts; ++k) {
                const ragdoll::Joint& j = ragdoll::kJoints[k];
                const glm::quat& qp = qk[kParts[k].parent];
                const glm::vec3 child = qk[k] * glm::vec3(0.0f, 1.0f, 0.0f);
                if (j.hinge) {
                    const float f = ragdoll::flexion(qp * glm::vec3(0.0f, 1.0f, 0.0f), child, qp * w.ax_loc[k]);
                    w.flex_lo[k] = std::min(w.flex_lo[k], f); w.flex_hi[k] = std::max(w.flex_hi[k], f);
                } else {
                    const ragdoll::ConeAxes a{ qp * w.c_loc[k], qp * w.pl_loc[k] };
                    w.worst[k] = std::max(w.worst[k], ragdoll::cone_measure(j, a, child));
                }
            }
        }
        // How far it went and how fast: said once, three seconds on. A body shot dead falls where
        // it stood - a few metres at most; one that flew is a fault to be found (WARN).
        c.went = std::max(c.went, glm::distance(pp[0], c.p0[0]));
        if (dt > 1e-4f) c.fastest = std::max(c.fastest, glm::distance(pp[0], c.pelvis_last) / dt);
        c.pelvis_last = pp[0];
        for (int k = 0; k < kCorpseParts; ++k) pp[k].y += L.lift;          // (drawn on the land as seen: LieState)
        std::vector<int> part_of(nb, -1);
        for (int k = 0; k < kCorpseParts; ++k) {
            const int b = body_bone(kParts[k].bone);
            if (b >= 0) part_of[size_t(b)] = k;
        }
        if (nb > 0 && body_bones_[0].parent < 0) part_of[0] = 0;          // the root rides on the pelvis
        for (size_t i = 0; i < nb; ++i) {
            const int k = part_of[i];
            const int par = body_bones_[i].parent;
            if (k >= 0) {
                const glm::mat3 D = glm::mat3_cast(dq[k]);
                body_R_[i] = D * c.R0[i];
                body_P_[i] = (pp[k] - c.origin) + D * (c.P0[i] - (c.p0[k] - c.origin));
            } else if (par >= 0) {
                // carried by its parent, as it was held at the moment of death
                const glm::mat3 rel = body_R_[size_t(par)] * glm::transpose(c.R0[size_t(par)]);
                body_R_[i] = rel * c.R0[i];
                body_P_[i] = body_P_[size_t(par)] + rel * (c.P0[i] - c.P0[size_t(par)]);
            } else {
                body_R_[i] = c.R0[i];
                body_P_[i] = c.P0[i];
            }
        }
        // (SWAY: a fallen body's loose cloth and hair are carried by the body - in the outfit it wears; key 0: not simulated)
        SwayCtx sway_c;
        if (sway_ctx(0, c.av.build, c.av.person, c.av.dress, c.av.model, 0.0f, false, sway_c)) sway_pending_ = &sway_c;
        c.av.palette = body_push_pose(&c.av.pose_rows, c.av.build, c.on_build);
        sway_pending_ = nullptr;
        // the head (drawn as a part of its own, like the other players')
        const glm::mat3 Dh = glm::mat3_cast(dq[2]);
        glm::mat4 e(Dh * glm::mat3(c.eye0));
        e[3] = glm::vec4(pp[2] + Dh * (glm::vec3(c.eye0[3]) - (c.p0[2] - c.origin)), 1.0f);
        c.av.view_inv = e;
        c.av.eye = glm::vec3(e[3]);
        c.av.mesh_lod = body_mesh_lod(c.av.eye, c.av.mesh_lod);
    }
}

void VulkanEngine::draw_corpses(VkCommandBuffer cmd, const glm::mat4& vp) {
    const float sv_recoil = recoil_timer_, sv_muzzle = muzzle_flash_timer_;
    const int sv_weapon = weapon_;
    const bool sv_flash = flashlight_on_;
    for (Corpse& c : corpses_) {
        if (!c.rag || !c.av.drawn) continue;
        recoil_timer_ = 0.0f; muzzle_flash_timer_ = 0.0f; weapon_ = 0; flashlight_on_ = false;
        mp_->draw = &c.av;
        draw_viewmodel(cmd, vp, c.av.view_inv);
        mp_->draw = nullptr;
    }
    recoil_timer_ = sv_recoil; muzzle_flash_timer_ = sv_muzzle; weapon_ = sv_weapon; flashlight_on_ = sv_flash;
}

void VulkanEngine::corpses_destroy() {
    for (Corpse& c : corpses_) {
        if (c.rag && physics_) physics_->remove_ragdoll(c.rag);
        c.rag = 0;
    }
}

}  // namespace vibe
