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
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/cpu_prof.h"
#include "engine/log.h"
#include "engine/ragdoll_joints.h"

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
                                const MpAvatar* from) {
    if (!physics_ || body_bones_.empty()) return;
    // WHO FELL. The body keeps the look it had alive (people_look: outfit, face, skin, hair,
    // headgear, height and breadth): the person and dress go over to the body drawn. A player's
    // own soldier is person 0. The build (taller / broader) is put into the pose here, so the
    // capsules fit the body that is drawn; the body is then drawn without it (draw_player_body).
    const uint32_t person = from ? from->person : 0u;
    const uint8_t dress = from ? from->dress : uint8_t(0);
    const PersonLook look = person ? people_look(person, dress) : people_soldier_look();
    const glm::mat4 build = glm::scale(glm::mat4(1.0f), glm::vec3(look.width, look.height, look.width));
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
    for (size_t i = 0; i < nb; ++i) {
        c->R0[i] = Mr * body_R_[i];
        c->P0[i] = Mr * body_P_[i];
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
    PhysicsWorld::RagdollPart parts[kCorpseParts];
    for (int k = 0; k < kCorpseParts; ++k) {
        const PartDef& d = kParts[k];
        const int bf = body_bone(d.from), bt = d.to[0] ? body_bone(d.to) : -1;
        if (bf < 0) return;
        PhysicsWorld::RagdollPart& p = parts[k];
        p.a = c->origin + c->P0[bf];
        p.b = bt >= 0 ? c->origin + c->P0[bt]
                      : p.a + c->R0[bf] * (body_bones_[bf].tail - body_bones_[bf].head) * 2.2f;      // (the head: neck to crown)
        p.radius = fit.radius[k] * look.width;
        if (fit.box[k] && fit.box_bone[k] >= 0) {
            const int fb = fit.box_bone[k];
            const glm::mat3& R = c->R0[size_t(fb)];
            p.box = true;
            p.box_center = c->origin + c->P0[size_t(fb)] + R * (fit.box_c[k] - body_bones_[size_t(fb)].head);
            p.box_half = fit.box_he[k] * glm::vec3(look.width, look.height, look.width);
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
        const ragdoll::Frame Fr = ragdoll::frame_from(body_bones_[size_t(lh)].head, body_bones_[size_t(rh)].head, glm::vec3(0.0f, 1.0f, 0.0f));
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
            const glm::vec3 v = bt >= 0 ? body_bones_[size_t(bt)].head - body_bones_[size_t(bf)].head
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
    for (int k = 0; k < kCorpseParts; ++k) {
        c->q0[k] = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        c->p0[k] = (parts[k].a + parts[k].b) * 0.5f;
        physics_->ragdoll_part(c->rag, size_t(k), c->p0[k], c->q0[k]);
        c->half0[k] = (parts[k].b - parts[k].a) * 0.5f; c->rad[k] = parts[k].radius; c->mass[k] = parts[k].mass;
        // (it was in the middle of a movement: each part goes on as it went)
        if (part_velocity) physics_->ragdoll_set_velocity(c->rag, size_t(k), part_velocity[k]);
    }
    {
        RagWatch& w = rag_watch_[size_t(c - corpses_.data())];
        for (int k = 1; k < kCorpseParts; ++k) {
            const glm::quat qi = glm::inverse(c->q0[kParts[k].parent]);
            w.c_loc[k] = qi * parts[k].twist1; w.pl_loc[k] = qi * parts[k].plane1; w.ax_loc[k] = qi * parts[k].axis;
            w.worst[k] = w.start[k]; w.flex_lo[k] = w.flex_hi[k] = w.start[k];
        }
    }
    // The shot: a hard knock on the part it hit, a shove for the whole body.
    if (power > 0.0f && glm::dot(hit_dir, hit_dir) > 0.25f) {
        const glm::vec3 dir = glm::normalize(glm::normalize(hit_dir) + glm::vec3(0.0f, 0.18f, 0.0f));
        int near_k = 1;
        float near_d = 1e9f;
        for (int k = 0; k < kCorpseParts; ++k) {
            const float dd = seg_dist(hit_pos, parts[k].a, parts[k].b) - parts[k].radius;
            if (dd < near_d) { near_d = dd; near_k = k; }
        }
        // WHERE IT STRUCK (2026-11-28, the owner: "more realistic animation when you shoot them at
        // various places of the body"): how the body goes down depends on what was hit -
        //   head:  the body goes limp and drops where it stands - hardly a shove, the head snaps back;
        //   chest: knocked back, the trunk taking most of it;
        //   pelvis or legs: the legs are knocked out from under it (forward along the shot) and the
        //          trunk pitches the other way - it folds and falls toward the shooter;
        //   arm:   the arm is flung, the trunk twisted round by a push on the shoulder's side.
        enum Region { Head, Chest, Legs, Arm } region =
            near_k == 2 ? Head : (near_k >= 3 && near_k <= 6) ? Arm : (near_k == 0 || near_k >= 7) ? Legs : Chest;
        const float shove = region == Head ? 0.2f : region == Chest ? 0.9f : region == Arm ? 0.45f : 0.35f;
        for (int k = 0; k < kCorpseParts; ++k)
            physics_->ragdoll_impulse(c->rag, size_t(k), dir * (parts[k].mass * shove * power), c->p0[k]);
        // (a jolt, not a throw: 3.5 m/s for a limb, 2 m/s for the trunk - it was 7 and 5, and a body slid off)
        const float knock = std::min(parts[near_k].mass * (region == Head ? 2.5f : region == Arm ? 5.0f : 3.5f), 60.0f) * power;
        // (at the point the shot struck, brought onto the part: off its centre it spins it)
        const glm::vec3 ab = parts[near_k].b - parts[near_k].a;
        const float tt = glm::clamp(glm::dot(hit_pos - parts[near_k].a, ab) / std::max(glm::dot(ab, ab), 1e-8f), 0.0f, 1.0f);
        physics_->ragdoll_impulse(c->rag, size_t(near_k), dir * knock, parts[near_k].a + ab * tt);
        // (the wound bleeds: npc_hits.cpp blood_wound - on the capsule's surface where the shot went in)
        {
            const glm::vec3 on = parts[near_k].a + ab * tt;
            glm::vec3 out = hit_pos - on;
            out = glm::dot(out, out) > 1e-6f ? glm::normalize(out) : -dir;
            blood_wound(int(c - corpses_.data()), near_k, glm::inverse(c->q0[near_k]) * (on + out * parts[near_k].radius - c->p0[near_k]));
        }
        const glm::vec3 flat = glm::length(glm::vec3(dir.x, 0.0f, dir.z)) > 1e-3f ? glm::normalize(glm::vec3(dir.x, 0.0f, dir.z)) : glm::vec3(0.0f, 0.0f, 1.0f);
        if (region == Legs) {
            // the feet go on the way the shot went, the trunk tips back toward the shooter and down
            for (int k : { 7, 8, 9, 10 }) physics_->ragdoll_impulse(c->rag, size_t(k), flat * (parts[k].mass * 1.6f * power), c->p0[k]);
            physics_->ragdoll_impulse(c->rag, 1, (-flat * 0.9f - glm::vec3(0.0f, 0.6f, 0.0f)) * (parts[1].mass * power), c->p0[1] + glm::vec3(0.0f, 0.25f, 0.0f));
        } else if (region == Arm) {
            // the shoulder on the side that was hit goes with the shot: the trunk turns
            const glm::vec3 side = (parts[near_k].a - (parts[1].a + parts[1].b) * 0.5f);
            physics_->ragdoll_impulse(c->rag, 1, flat * (parts[1].mass * 0.9f * power), c->p0[1] + glm::vec3(side.x, 0.2f, side.z));
        } else if (region == Head) {
            // the knees give: a little downward on the trunk, so it sinks rather than topples
            physics_->ragdoll_impulse(c->rag, 1, glm::vec3(0.0f, -0.8f, 0.0f) * (parts[1].mass * power), c->p0[1]);
        }
        log::infof("[ragdoll] hit on %s (%s), power %.2f", kParts[near_k].bone, region == Head ? "head" : region == Chest ? "chest" : region == Legs ? "legs" : "arm", power);
    }
    c->age = 0.0f;
    c->went = c->fastest = 0.0f; c->told = false; c->pelvis_last = c->p0[0];
    c->car_pin = 0; c->pin_tried = false;
    c->av.id = 1;
    c->av.corpse = true;
    c->av.drawn = true;
    c->av.model = c->av.prev_model = glm::translate(glm::mat4(1.0f), c->origin);
    c->av.person = person;
    c->av.wounds = {}; c->av.wound_next = 0;
    if (from) { c->av.wounds = from->wounds; c->av.wound_next = from->wound_next; }      // (the bullet holes go with the body)
    c->av.dress = dress;
    c->av.build = from ? from->build : uint8_t(0);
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
    physics_->ragdoll_impulse(best_c->rag, size_t(best_k), dir * std::min(best_c->mass[best_k] * 2.5f, 22.0f), hit);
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
        if (!c.told && c.age >= 3.0f) {
            c.told = true;
            if (c.car_pin) log::infof("[ragdoll] a body in a car went %.1f m with it from (%.1f, %.1f, %.1f), top speed %.1f m/s", double(c.went), c.p0[0].x, c.p0[0].y, c.p0[0].z, double(c.fastest));
            else if (c.went > 8.0f) log::warnf("[ragdoll] a body flew %.1f m from (%.1f, %.1f, %.1f), top speed %.1f m/s", double(c.went), c.p0[0].x, c.p0[0].y, c.p0[0].z, double(c.fastest));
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
                // THE DRAWN BODY: its mesh (the level-2 body and head kept on the CPU for the ray tracer, skinned here
                // with the body's last palette) - its lowest vertex against the ground drawn under it, and how far
                // the flesh reaches below the capsules there (the flesh the shapes do not hold up)
                if (!c.av.pose_rows.empty() && body_rt_rest_.size() == body_rt_skin_.size()) {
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
                        const float g = people_ground(w.x, w.z), d = w.y - g;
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
        // Lying still: the final pose is sent again, nothing more to do.
        if (!physics_->ragdoll_active(c.rag)) {
            if (c.av.settle >= 2.0f && !c.av.pose_rows.empty()) { c.av.palette = body_push_rows(c.av.pose_rows); continue; }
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
        c.av.palette = body_push_pose(&c.av.pose_rows, c.av.build);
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
