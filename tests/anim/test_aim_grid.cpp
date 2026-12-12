// The aim pose grid (anim/aim_grid.h, CharacterAnimator::upper_body; docs/animation/aim_grid.md): its blend weights, its
// poses against a human's joint ranges, and on the real asset the rifle on the aim point across the grid, the butt in the
// shoulder, the eye on the line of sight, and no pop when the aim comes up or goes down.
#include <catch2/catch_test_macros.hpp>

#include "anim/aim_grid.h"
#include "anim/character_animator.h"
#include "anim/joint_limits.h"
#include "fixtures.h"
#include "game/player.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

using namespace vibe;
using namespace vibe::anim;

namespace {

constexpr float kDeg = 0.01745329f;

float angle_between(const glm::quat& a, const glm::quat& b) {
    return 2.0f * std::acos(std::clamp(std::abs(glm::dot(glm::normalize(a), glm::normalize(b))), 0.0f, 1.0f));
}

// The grid's pose put on a skeleton's rest pose (rest orientations are the identity): model rotations and positions.
void posed(const SkeletonDef& s, const aimgrid::Pose& p, std::vector<glm::quat>& R, std::vector<glm::vec3>& P) {
    const Rig rig = make_rig(s);
    std::vector<glm::quat> own(size_t(s.size()), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    std::vector<char> set(size_t(s.size()), 0);
    for (int j = 0; j < aimgrid::kJoints; ++j) if (rig[aimgrid::kRole[j]] >= 0) { own[size_t(rig[aimgrid::kRole[j]])] = p.q[j]; set[size_t(rig[aimgrid::kRole[j]])] = 1; }
    R.assign(size_t(s.size()), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    P.assign(size_t(s.size()), glm::vec3(0.0f));
    for (int j = 0; j < s.size(); ++j) {
        const int pa = s.parents[size_t(j)];
        R[size_t(j)] = set[size_t(j)] ? own[size_t(j)] : pa >= 0 ? R[size_t(pa)] : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        P[size_t(j)] = pa < 0 ? s.rest_pos[size_t(j)] : P[size_t(pa)] + R[size_t(pa)] * (s.rest_pos[size_t(j)] - s.rest_pos[size_t(pa)]);
    }
}

struct Aimed { float barrel = 0, butt = 0, eye = 0, grid = 0; };

Aimed aim_at(CharacterAnimator& an, float pitch, float yaw, int frames, bool aiming = true) {
    const float dt = 1.0f / 60.0f;
    Aimed r;
    for (int i = 0; i < frames; ++i) {
        CharacterAnimationInput in;
        in.dt = dt;
        in.eye_local = glm::vec3(0.0f, 0.9f + game::Player{}.eye_offset_y(), -0.11f) / game::Player::kBodyScale;
        in.stand_eye_height = game::Player::kBodyEyeHeight;
        in.first_person = false;
        in.sight_aim = true;
        in.aiming = aiming;
        in.aim_pitch = pitch;
        in.aim_yaw = yaw;
        const glm::vec3 d(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
        in.has_aim_point = true;
        in.aim_point = in.eye_local + d * 30.0f;
        an.update(in);
        const glm::vec3 m = an.muzzle_position();
        r.barrel = std::acos(std::clamp(glm::dot(an.muzzle_direction(), glm::normalize(in.aim_point - m)), -1.0f, 1.0f));
    }
    r.butt = an.butt_to_shoulder();
    r.eye = an.eye_off_sight_line();
    r.grid = an.aim_grid_weight();
    return r;
}

void tps_style(WeaponDef& w) {      // (tps.cpp tps_weapon_style, third person)
    w.ready_shift = glm::vec3(0.0f, -0.20f, -0.08f); w.ready_pitch = -0.52f; w.ready_yaw = 0.22f;
    w.hip_fire_hold = 0.4f; w.recoil_duration = 0.12f; w.eye_relief = 0.09f;
}

}  // namespace

TEST_CASE("aim grid: the blend weights are continuous, never negative and sum to one; the centre is the identity", "[anim][aimgrid]") {
    const float step = 0.25f * kDeg;
    float last[9];
    aimgrid::weights(-1.5f, -1.5f, last);
    for (float p = -1.5f; p <= 1.5f; p += 0.05f) {
        aimgrid::weights(p, -1.5f, last);
        for (float y = -1.5f; y <= 1.5f; y += step) {
            float w[9], sum = 0.0f;
            aimgrid::weights(p, y, w);
            for (int k = 0; k < 9; ++k) {
                CHECK(w[k] >= 0.0f);
                sum += w[k];
                // (bilinear on a 60 degree cell: no weight moves faster than a step over the cell's width, and a little)
                CHECK(std::abs(w[k] - last[k]) <= step / aimgrid::kYawMax + 1e-4f);
                last[k] = w[k];
            }
            CHECK(std::abs(sum - 1.0f) < 1e-5f);
        }
    }
    // the pose itself: continuous across a sweep in both directions, the identity at the centre and at weight 0
    for (int axis = 0; axis < 2; ++axis) {
        aimgrid::Pose prev = aimgrid::sample(axis == 0 ? -1.3f : 0.3f, axis == 1 ? -1.3f : -0.4f);
        for (float a = -1.3f; a <= 1.3f; a += step) {
            const aimgrid::Pose p = aimgrid::sample(axis == 0 ? a : 0.3f, axis == 1 ? a : -0.4f);
            for (int j = 0; j < aimgrid::kJoints; ++j) CHECK(angle_between(p.q[j], prev.q[j]) < 1.5f * step + 1e-3f);
            prev = p;
        }
    }
    const aimgrid::Pose c = aimgrid::sample(0.0f, 0.0f), z = aimgrid::sample(0.9f, -0.7f, 0.0f);
    for (int j = 0; j < aimgrid::kJoints; ++j) {
        CHECK(angle_between(c.q[j], glm::quat(1.0f, 0.0f, 0.0f, 0.0f)) < 1e-3f);
        CHECK(angle_between(z.q[j], glm::quat(1.0f, 0.0f, 0.0f, 0.0f)) < 1e-3f);
    }
    // beyond the grid it holds its edge (the rest is the procedural spine's)
    const aimgrid::Pose e = aimgrid::sample(aimgrid::kPitchMax, aimgrid::kYawMax), b = aimgrid::sample(1.4f, 1.5f);
    for (int j = 0; j < aimgrid::kJoints; ++j) CHECK(angle_between(e.q[j], b.q[j]) < 1e-3f);
}

TEST_CASE("aim grid: the poses aim where they say - the face up, down, right and left - with the trunk taking a share", "[anim][aimgrid]") {
    const glm::vec3 fwd(0.0f, 0.0f, -1.0f);
    const int head = 4, chest = 2;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            const aimgrid::Pose& p = aimgrid::cell(row, col);
            const float pitch = aimgrid::kPitchMax * float(row - 1), yaw = aimgrid::kYawMax * float(col - 1);
            const glm::vec3 hf = p.q[head] * fwd, cf = p.q[chest] * fwd;
            const float hp = std::asin(std::clamp(hf.y, -1.0f, 1.0f)), hy = std::atan2(hf.x, -hf.z);
            const float cp = std::asin(std::clamp(cf.y, -1.0f, 1.0f)), cy = std::atan2(cf.x, -cf.z);
            INFO("pitch " << pitch / kDeg << " yaw " << yaw / kDeg << ": head " << hp / kDeg << " / " << hy / kDeg << ", chest " << cp / kDeg << " / " << cy / kDeg);
            // the face carries most of the aim (the cheek on the stock: the rest is the eye along the sight, fixed up by arms())
            const glm::vec3 d(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
            CHECK(std::acos(std::clamp(glm::dot(hf, d), -1.0f, 1.0f)) < 12.0f * kDeg);
            CHECK(hp * pitch >= 0.0f);
            CHECK(hy * yaw >= 0.0f);
            // the trunk takes a real share of it, but not all
            if (row != 1) { CHECK(cp * pitch > 0.0f); CHECK(std::abs(cp) > 0.25f * std::abs(pitch)); CHECK(std::abs(cp) < 0.6f * std::abs(pitch)); }
            if (col != 1) { CHECK(cy * yaw > 0.0f); CHECK(std::abs(cy) > 0.45f * std::abs(yaw)); CHECK(std::abs(cy) < 0.75f * std::abs(yaw)); }
        }
}

TEST_CASE("aim grid: the head and neck on the chest stay inside a human's range in every pose and blend", "[anim][aimgrid]") {
    // (on the rest pose of the test rig: the trunk against the hips is judged on the real asset below - its stance leans
    //  forward, which the grid's lean back at +60 starts from)
    const SkeletonDef s = fx::make_skeleton();
    const Rig rig = make_rig(s);
    float y_max = 0.0f, up_max = 0.0f, down_max = 0.0f;
    for (float p = -1.3f; p <= 1.31f; p += 0.13f)
        for (float y = -1.3f; y <= 1.31f; y += 0.13f) {
            std::vector<glm::quat> R;
            std::vector<glm::vec3> P;
            posed(s, aimgrid::sample(p, y), R, P);
            float hy, hp, hr;
            limits::to_ypr(glm::inverse(R[size_t(rig[Role::Spine2])]) * R[size_t(rig[Role::Head])], hy, hp, hr);
            y_max = std::max(y_max, std::abs(hy)); up_max = std::max(up_max, hp); down_max = std::max(down_max, -hp);
        }
    const limits::Table T;          // (the cook's ranges: tighter than the run time's)
    INFO("head on the chest at most: yaw " << y_max / kDeg << ", up " << up_max / kDeg << ", down " << down_max / kDeg << " degrees");
    CHECK(y_max < (T.head_yaw - T.width) * kDeg);
    CHECK(up_max < (T.head_up - T.width) * kDeg);
    CHECK(down_max < (T.head_down - T.width) * kDeg);
}

TEST_CASE("real asset: the aimed trunk, neck and head stay inside the run-time joint limits across the grid", "[anim][aimgrid][asset]") {
    AnimationSet set;
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return;
    }
    const Rig& rig = set.runtime->rig();
    limits::Joints J = limits::joints_of(rig);
    for (int s = 0; s < 2; ++s) J.arm[s] = J.fore[s] = J.hand[s] = J.up[s] = J.leg[s] = J.foot[s] = -1;      // (the trunk and the head: the grid's)
    const auto& par = set.runtime->skeleton().parents;
    limits::Scratch sc;
    float worst = 0.0f;
    const char* what = "";
    for (float p = -1.2f; p <= 1.21f; p += 0.3f)
        for (float y = -1.05f; y <= 1.06f; y += 0.35f) {
            CharacterAnimator an(set);
            tps_style(an.weapon);
            aim_at(an, p, y, 45);
            const auto m = an.model();
            std::vector<glm::quat> R(m.size());
            std::vector<glm::vec3> P(m.size());
            for (size_t j = 0; j < m.size(); ++j) { R[j] = glm::normalize(glm::quat_cast(glm::mat3(m[j]))); P[j] = glm::vec3(m[j][3]); }
            limits::Stats st;
            limits::clamp_pose(R, P, std::span<const int>(par.data(), par.size()), J, limits::runtime_table(), sc, &st);
            if (st.worst_deg > worst) { worst = st.worst_deg; what = st.worst; }
        }
    INFO("the largest correction the run-time limits make on the aimed trunk / neck / head: " << worst << " degrees (" << what << ")");
    CHECK(worst < 1.0f);
}

TEST_CASE("real asset: across the aim grid the barrel is on the aim point, the butt in the shoulder, the eye on the sight", "[anim][aimgrid][asset]") {
    AnimationSet set;
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return;
    }
    const float pitches[] = { -1.047f, -0.5f, 0.0f, 0.6f, 1.047f }, yaws[] = { -1.047f, -0.4f, 0.0f, 0.7f, 1.047f };
    float worst_on_eye = 0.0f, worst_off_eye = 0.0f, worst_on_butt = 0.0f, worst_off_butt = 0.0f;
    for (float p : pitches)
        for (float y : yaws) {
            Aimed r[2];
            for (int g = 0; g < 2; ++g) {
                CharacterAnimator an(set);
                tps_style(an.weapon);
                an.tuning.aim_grid = float(g);
                r[g] = aim_at(an, p, y, 75);
            }
            INFO("pitch " << p / kDeg << " yaw " << y / kDeg << ": barrel " << r[1].barrel / kDeg << " deg, butt " << r[1].butt * 100.0f
                          << " cm (without the grid " << r[0].butt * 100.0f << "), eye " << r[1].eye * 100.0f << " cm (" << r[0].eye * 100.0f << ")");
            CHECK(r[1].grid > 0.99f);
            CHECK(r[0].grid == 0.0f);
            CHECK(r[1].barrel < 0.5f * kDeg);           // (the line of sight is through the aim point; the bore 5 cm under it, 30 m out)
            CHECK(r[1].butt < 0.03f);
            CHECK(r[1].eye < 0.045f);          // (the eye 3.3 cm off the line at the centre already, with or without the grid: arms() fix-ups)
            worst_on_eye = std::max(worst_on_eye, r[1].eye); worst_off_eye = std::max(worst_off_eye, r[0].eye);
            worst_on_butt = std::max(worst_on_butt, r[1].butt); worst_off_butt = std::max(worst_off_butt, r[0].butt);
        }
    INFO("worst eye off the line " << worst_on_eye * 100.0f << " cm (without " << worst_off_eye * 100.0f << "), butt " << worst_on_butt * 100.0f << " cm (without " << worst_off_butt * 100.0f << ")");
    CHECK(worst_on_eye <= worst_off_eye + 0.01f);
    CHECK(worst_on_butt <= worst_off_butt + 0.005f);
}

TEST_CASE("real asset: the aim grid comes and goes with the aim, without a pop", "[anim][aimgrid][asset]") {
    AnimationSet set;
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return;
    }
    const Rig& rig = set.runtime->rig();
    const Role watch[] = { Role::Spine1, Role::Spine2, Role::Neck, Role::Head, Role::RightShoulder, Role::LeftShoulder };
    float worst_g[2] = { 0.0f, 0.0f }, worst_w = 0.0f;
    for (int g = 0; g < 2; ++g) {
    CharacterAnimator an(set);
    tps_style(an.weapon);
    an.tuning.aim_grid = float(g);
    std::vector<glm::quat> prev;
    float worst = 0.0f, last_w = -1.0f;
    for (int phase = 0; phase < 4; ++phase) {
        for (int i = 0; i < 40; ++i) {
            aim_at(an, 0.8f, -0.75f, 1, phase % 2 == 1);
            const auto m = an.model();
            std::vector<glm::quat> q;
            for (Role r : watch) q.push_back(glm::quat_cast(glm::mat3(m[size_t(rig[r])])));
            if (!prev.empty() && (phase > 0 || i > 0))
                for (size_t k = 0; k < q.size(); ++k) worst = std::max(worst, angle_between(q[k], prev[k]));
            if (last_w >= 0.0f) worst_w = std::max(worst_w, std::abs(an.aim_grid_weight() - last_w));
            last_w = an.aim_grid_weight();
            prev = q;
        }
        if (g && phase % 2 == 1) CHECK(an.aim_grid_weight() > 0.95f);
        else CHECK(an.aim_grid_weight() < 0.01f);
    }
    worst_g[g] = worst;
    }
    INFO("the largest turn of a trunk, neck or collar joint in one frame: " << worst_g[1] / kDeg << " degrees (without the grid " << worst_g[0] / kDeg << "); the grid's weight " << worst_w << " a frame");
    // (the aim comes up in about 0.2 s and the rifle with it: the grid may add to that turn, never a jump of its own)
    CHECK(worst_g[1] < worst_g[0] + 2.0f * kDeg);
    CHECK(worst_w < 0.35f);
}
