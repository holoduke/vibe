#include "anim/mbricks_table.h"
#include "anim/skeleton_def.h"

#include <cmath>
#include <cstring>

namespace vibe::anim::mbricks {

const char* const kSomaNames[kJoints] = {
    "Hips", "Spine1", "Spine2", "Chest", "Neck1", "Neck2", "Head", "Jaw", "LeftEye", "RightEye",
    "LeftShoulder", "LeftArm", "LeftForeArm", "LeftHand", "LeftHandThumbEnd", "LeftHandMiddleEnd",
    "RightShoulder", "RightArm", "RightForeArm", "RightHand", "RightHandThumbEnd", "RightHandMiddleEnd",
    "LeftLeg", "LeftShin", "LeftFoot", "LeftToeBase", "RightLeg", "RightShin", "RightFoot", "RightToeBase" };
const int kParents[kJoints] = { -1, 0, 1, 2, 3, 4, 5, 6, 6, 6,  3, 10, 11, 12, 13, 13,  3, 16, 17, 18, 19, 19,
                                0, 22, 23, 24,  0, 26, 27, 28 };

namespace {
// The canonical twin of each model joint ("" = made here) and the turn C (w, x, y, z), measured by
// tools/anim/mbricks_table.py (see the header); the hand markers' offsets in the hand's SOMA frame (metres).
struct Row { const char* canon; glm::quat turn; glm::vec3 off; };
#include "anim/mbricks_table_data.inc"

glm::quat nq(glm::quat q) { return glm::normalize(q); }
glm::mat3 rot_of(const glm::mat4& m) {
    glm::mat3 r(m);
    for (int k = 0; k < 3; ++k) r[k] = glm::normalize(r[k]);
    return r;
}
glm::quat slerp_short(glm::quat a, glm::quat b, float t) {
    if (glm::dot(a, b) < 0.0f) b = -b;
    return nq(glm::slerp(a, b, t));
}
}  // namespace

bool make_table(const SkeletonDef& sk, std::span<const glm::mat4> rest_model, Table& out, std::string* why) {
    out = Table{};
    for (int i = 0; i < kJoints; ++i) {
        const Row& r = kRows[i];
        out.turn[size_t(i)] = nq(r.turn);
        out.end_off[size_t(i)] = r.off;
        if (r.canon[0] == '\0') { out.canon[size_t(i)] = -1; continue; }
        out.canon[size_t(i)] = sk.find(r.canon);
        if (out.canon[size_t(i)] < 0) { if (why) *why = std::string("canonical skeleton has no ") + r.canon; return false; }
    }
    out.canon_hips = out.canon[0];
    out.canon_root = sk.parents[size_t(out.canon_hips)] >= 0 ? sk.parents[size_t(out.canon_hips)] : out.canon_hips;
    if (rest_model.size() < size_t(sk.size())) { if (why) *why = "rest pose too short"; return false; }
    to_request(out, rest_model, glm::mat4(1.0f), out.reference);
    out.ok = true;
    return true;
}

void to_request(const Table& t, std::span<const glm::mat4> model, const glm::mat4& world_from_model, std::span<Transform> out30) {
    const glm::mat3 RA = rot_of(world_from_model);
    const glm::quat qA = nq(glm::quat_cast(RA));
    std::array<glm::quat, kJoints> W;
    std::array<glm::vec3, kJoints> P;
    for (int i = 0; i < kJoints; ++i) {
        const int c = t.canon[size_t(i)];
        if (c < 0) continue;
        W[size_t(i)] = nq(qA * nq(glm::quat_cast(rot_of(model[size_t(c)]))) * t.turn[size_t(i)]);
        P[size_t(i)] = glm::vec3(world_from_model * model[size_t(c)][3]);
    }
    for (int i = 0; i < kJoints; ++i) {          // the joints made here, in hierarchy order (parents first)
        if (t.canon[size_t(i)] >= 0) continue;
        const int p = kParents[i];
        if (i == 5) {                                                     // Neck2: half way from Neck1 to Head
            W[5] = slerp_short(W[4], W[6], 0.5f);
            P[5] = 0.5f * (P[4] + P[6]);
        } else {                                                          // a hand marker: rigid with the hand
            W[size_t(i)] = nq(W[size_t(p)] * t.turn[size_t(i)]);
            P[size_t(i)] = P[size_t(p)] + W[size_t(p)] * t.end_off[size_t(i)];
        }
    }
    for (int i = 0; i < kJoints; ++i) {
        const int p = kParents[i];
        if (p < 0) { out30[size_t(i)] = Transform{ P[size_t(i)], W[size_t(i)] }; continue; }
        const glm::quat ip = glm::inverse(W[size_t(p)]);
        out30[size_t(i)] = Transform{ ip * (P[size_t(i)] - P[size_t(p)]), nq(ip * W[size_t(i)]) };
    }
}

void request_fk(std::span<const Transform> local30, std::span<Transform> world30) {
    for (int i = 0; i < kJoints; ++i) {
        const int p = kParents[i];
        if (p < 0) { world30[size_t(i)] = local30[size_t(i)]; continue; }
        const Transform& w = world30[size_t(p)];
        world30[size_t(i)] = Transform{ w.t + w.r * local30[size_t(i)].t, nq(w.r * local30[size_t(i)].r) };
    }
}

float request_yaw(std::span<const Transform> world30) {
    const glm::vec3 a = world30[size_t(kLeftLeg)].t - world30[size_t(kRightLeg)].t;
    const glm::vec3 f = glm::cross(a, glm::vec3(0.0f, 1.0f, 0.0f));
    return std::atan2(f.x, -f.z);
}

void to_canonical(const Table& t, std::span<const Transform> req30, const glm::mat4& model_from_world,
                  std::span<const int> canon_parents, std::span<Transform> local_canon, std::span<uint8_t> mapped) {
    std::array<Transform, kJoints> w;
    request_fk(req30, w);
    const glm::mat3 RB = rot_of(model_from_world);
    const glm::quat qB = nq(glm::quat_cast(RB));
    // model-space turn of every canonical joint with a twin
    std::array<glm::quat, kJoints> M;
    for (int i = 0; i < kJoints; ++i) M[size_t(i)] = nq(qB * w[size_t(i)].r * glm::inverse(t.turn[size_t(i)]));
    auto model_of = [&](int canon) -> glm::quat {
        for (int i = 0; i < kJoints; ++i) if (t.canon[size_t(i)] == canon) return M[size_t(i)];
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);     // (the canonical root: identity, as the matcher's pose has it)
    };
    for (int i = 0; i < kJoints; ++i) {
        const int c = t.canon[size_t(i)];
        if (c < 0) continue;
        const int cp = canon_parents[size_t(c)];
        const glm::quat parent = cp >= 0 ? model_of(cp) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        local_canon[size_t(c)].r = nq(glm::inverse(parent) * M[size_t(i)]);
        if (c == t.canon_hips) local_canon[size_t(c)].t = glm::vec3(model_from_world * glm::vec4(w[0].t, 1.0f));
        mapped[size_t(c)] = 1;
    }
}

}  // namespace vibe::anim::mbricks
