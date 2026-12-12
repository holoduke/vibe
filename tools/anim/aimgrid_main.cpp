// vibe_animaimgrid: the aim pose grid without the game (2026-12-12, agent "aimgrid"; docs/animation/aim_grid.md).
//
//   vibe_animaimgrid skeleton <asset.qanim> <out.json>
//       the player's skeleton (names, parents, rest positions, roles) for tools/anim/aim_grid.py - the Blender script that
//       authors the nine poses on it and writes src/anim/aim_grid_data.inc
//   vibe_animaimgrid sweep <asset.qanim>
//       the animation lab's aim_sweep without the game: the largest change of a joint's velocity per frame, with and without the grid
//   vibe_animaimgrid check <asset.qanim> <out_prefix>
//       the real controller (CharacterAnimator) standing, a rifle shouldered and aimed at each of the nine cells and a few
//       angles between and beyond, with the grid (aim_grid 1) and without it (0): numbers (the barrel off the aim point,
//       the butt from the shoulder, the eye off the line of sight, what the joint limits would still take away, the trunk's
//       and the head's share of the aim) and stick figures - <prefix>_{side,front,over}.png with the grid,
//       <prefix>_before_{side,front,over}.png without, <prefix>_between.png (angles between the cells, three views each).
//       With the grid, the same aim without it is drawn in light grey under the figure.
//       In each 3 x 3 sheet the rows are pitch +60 (top), 0, -60 and the columns yaw -60 (left), 0, +60 (right).
#define _CRT_SECURE_NO_WARNINGS        // (fopen)
#include "anim/aim_grid.h"
#include "anim/asset.h"
#include "anim/character_animator.h"
#include "anim/joint_limits.h"
#include "game/player.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

using namespace vibe;
using namespace vibe::anim;

namespace {

constexpr float kDeg = 57.29578f;

int skeleton_main(int, char** argv) {
    AnimAsset a;
    std::string why;
    if (!a.load(argv[2], &why)) { std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str()); return 1; }
    const SkeletonDef& s = a.skeleton;
    const Rig rig = make_rig(s);
    FILE* f = std::fopen(argv[3], "wb");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", argv[3]); return 1; }
    std::fprintf(f, "{\n  \"joints\": [\n");
    for (int j = 0; j < s.size(); ++j) {
        const glm::vec3 p = s.rest_pos[size_t(j)], t = size_t(j) < s.rest_tail.size() ? s.rest_tail[size_t(j)] : p;
        std::fprintf(f, "    {\"name\": \"%s\", \"parent\": %d, \"pos\": [%.6f, %.6f, %.6f], \"tail\": [%.6f, %.6f, %.6f]}%s\n", s.names[size_t(j)].c_str(),
                     s.parents[size_t(j)], double(p.x), double(p.y), double(p.z), double(t.x), double(t.y), double(t.z), j + 1 < s.size() ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"roles\": {");
    for (int r = 0; r < int(Role::Count); ++r) std::fprintf(f, "%s\"%s\": %d", r ? ", " : "", role_name(Role(r)), rig[Role(r)]);
    std::fprintf(f, "}\n}\n");
    std::fclose(f);
    std::printf("%d joints -> %s\n", s.size(), argv[3]);
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
struct Shot {
    std::vector<glm::vec3> P;          // joints, model space
    glm::vec3 butt{}, muzzle{}, dir{}, aim{}, eye{};
    float barrel_deg = 0, butt_cm = 0, eye_cm = 0, limit_deg = 0; const char* limit_what = "";
    float trunk_pitch = 0, trunk_yaw = 0, head_pitch = 0, head_yaw = 0;   // degrees: the chest against the hips, the head against the chest
    float grid_w = 0, eye_side = 0, eye_up = 0;
    float clav_up[2] = { 0, 0 }, clav_fwd[2] = { 0, 0 };   // degrees each collarbone is lifted / brought forward from rest, in the chest's frame
    float eye_over_shoulder = 0;                          // cm the right eye is over the right shoulder joint, along the chest's up
};

Shot aim_at(const AnimationSet& set, float pitch, float yaw, float grid) {
    CharacterAnimator an(set);
    an.tuning.aim_grid = grid;
    {   // the third-person weapon style (tps.cpp tps_weapon_style)
        WeaponDef& w = an.weapon;
        w.ready_shift = glm::vec3(0.0f, -0.20f, -0.08f); w.ready_pitch = -0.52f; w.ready_yaw = 0.22f;
        w.hip_fire_hold = 0.4f; w.recoil_duration = 0.12f; w.eye_relief = 0.09f;
    }
    const float dt = 1.0f / 60.0f;
    CharacterAnimationInput in;
    for (int i = 0; i < 90; ++i) {
        in = CharacterAnimationInput{};
        in.dt = dt;
        in.eye_local = glm::vec3(0.0f, 0.9f + game::Player{}.eye_offset_y(), -0.11f) / game::Player::kBodyScale;
        in.stand_eye_height = game::Player::kBodyEyeHeight;
        in.first_person = false;
        in.sight_aim = true;
        in.aiming = true;
        in.aim_pitch = pitch;
        in.aim_yaw = yaw;
        const glm::vec3 d(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
        in.has_aim_point = true;
        in.aim_point = in.eye_local + d * 30.0f;
        an.update(in);
    }
    Shot s;
    const auto m = an.model();
    s.P.resize(m.size());
    for (size_t j = 0; j < m.size(); ++j) s.P[j] = glm::vec3(m[j][3]);
    const glm::mat4& W = an.weapon_frame();
    s.butt = glm::vec3(W * glm::vec4(an.weapon.butt, 1.0f));
    s.muzzle = an.muzzle_position();
    s.dir = an.muzzle_direction();
    s.aim = in.aim_point;
    const Rig& rig = set.runtime->rig();
    s.eye = set.face.eye[1] >= 0 ? s.P[size_t(set.face.eye[1])] : s.P[size_t(rig[Role::Head])];
    s.barrel_deg = std::acos(std::clamp(glm::dot(s.dir, glm::normalize(s.aim - s.muzzle)), -1.0f, 1.0f)) * kDeg;
    s.butt_cm = an.butt_to_shoulder() * 100.0f;
    s.eye_cm = an.eye_off_sight_line() * 100.0f; s.eye_side = an.eye_off_side() * 100.0f; s.eye_up = an.eye_off_up() * 100.0f;
    s.grid_w = an.aim_grid_weight();
    // what the run-time joint limits would still take away (player_body.cpp does this last on the drawn pose)
    {
        std::vector<glm::quat> R(m.size());
        std::vector<glm::vec3> P = s.P;
        for (size_t j = 0; j < m.size(); ++j) R[j] = glm::normalize(glm::quat_cast(glm::mat3(m[j])));
        limits::Scratch sc;
        limits::Stats st;
        const auto& par = set.runtime->skeleton().parents;
        limits::clamp_pose(R, P, std::span<const int>(par.data(), par.size()), limits::joints_of(rig), limits::runtime_table(), sc, &st);
        s.limit_deg = st.worst_deg; s.limit_what = st.worst;
    }
    auto rot = [&](Role r) { return glm::normalize(glm::quat_cast(glm::mat3(m[size_t(rig[r])]))); };
    float y, p, r;
    limits::to_ypr(glm::inverse(rot(Role::Hips)) * rot(Role::Spine2), y, p, r);
    s.trunk_yaw = y * kDeg; s.trunk_pitch = p * kDeg;
    limits::to_ypr(glm::inverse(rot(Role::Spine2)) * rot(Role::Head), y, p, r);
    s.head_yaw = y * kDeg; s.head_pitch = p * kDeg;
    {
        const glm::quat C = glm::inverse(rot(Role::Spine2));
        const SkeletonDef& sk = set.runtime->skeleton();
        for (int side = 0; side < 2; ++side) {
            const int c = rig[side ? Role::RightShoulder : Role::LeftShoulder], u = rig[side ? Role::RightArm : Role::LeftArm];
            const glm::vec3 v = C * (s.P[size_t(u)] - s.P[size_t(c)]), v0 = sk.rest_pos[size_t(u)] - sk.rest_pos[size_t(c)];
            auto el = [](glm::vec3 a) { return std::atan2(a.y, std::sqrt(a.x * a.x + a.z * a.z)) * kDeg; };
            auto fw = [](glm::vec3 a) { return std::atan2(-a.z, std::abs(a.x)) * kDeg; };
            s.clav_up[side] = el(v) - el(v0); s.clav_fwd[side] = fw(v) - fw(v0);
        }
        s.eye_over_shoulder = glm::dot(s.eye - s.P[size_t(rig[Role::RightArm])], glm::normalize(rot(Role::Spine2) * glm::vec3(0, 1, 0))) * 100.0f;
    }
    return s;
}

// ---------------------------------------------------------------------------------------------------------------------
struct Canvas {
    int W, H; std::vector<uint8_t> px;
    Canvas(int w, int h) : W(w), H(h), px(size_t(w) * size_t(h) * 3, 0) { for (size_t i = 0; i < px.size(); i += 3) { px[i] = 246; px[i + 1] = 244; px[i + 2] = 238; } }
    void put(int x, int y, const uint8_t* c) { if (x < 0 || y < 0 || x >= W || y >= H) return; uint8_t* p = &px[(size_t(y) * size_t(W) + size_t(x)) * 3]; p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; }
    void line(float x0, float y0, float x1, float y1, const uint8_t* c, int th, int x_lo, int x_hi, int y_lo, int y_hi) {
        const int n = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
        if (n > 4000) return;
        for (int i = 0; i <= n; ++i) {
            const float t = float(i) / float(n);
            const int x = int(x0 + (x1 - x0) * t), y = int(y0 + (y1 - y0) * t);
            for (int a = -th; a <= th; ++a) for (int b = -th; b <= th; ++b)
                if (x + a >= x_lo && x + a < x_hi && y + b >= y_lo && y + b < y_hi) put(x + a, y + b, c);
        }
    }
};
const uint8_t kL[3] = { 40, 90, 200 }, kR[3] = { 200, 50, 40 }, kC[3] = { 40, 40, 40 }, kGun[3] = { 20, 20, 20 }, kAim[3] = { 40, 160, 60 },
              kTo[3] = { 230, 140, 20 }, kFloor[3] = { 160, 150, 130 }, kFrame[3] = { 210, 205, 195 };

// One panel: view 0 side (from the right), 1 front, 2 over the right shoulder along the aim.
void panel(Canvas& cv, int x0, int y0, int pw, int ph, const Shot& s, const SkeletonDef& sk, const std::vector<char>& skip, int view, float pitch, float yaw, const Shot* ghost = nullptr) {
    const glm::vec3 d(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
    glm::vec3 r = glm::cross(d, glm::vec3(0, 1, 0));
    r = glm::length(r) > 1e-4f ? glm::normalize(r) : glm::vec3(1, 0, 0);
    const glm::vec3 u = glm::cross(r, d);
    const glm::vec3 cam = s.eye - d * 1.3f + r * 0.45f + u * 0.12f;
    const glm::mat4 Vw = glm::lookAt(cam, s.eye + d * 0.6f - u * 0.25f, glm::vec3(0, 1, 0));
    auto proj = [&](glm::vec3 p, float& X, float& Y) {
        if (view == 2) {
            const glm::vec3 v(Vw * glm::vec4(p, 1.0f));
            const float z = std::max(-v.z, 0.05f), f = float(pw) * 0.75f;
            X = float(x0) + 0.5f * float(pw) + f * v.x / z;
            Y = float(y0) + 0.5f * float(ph) - f * v.y / z;
            return;
        }
        const float sc = float(ph) / 2.3f;
        const float h = view == 0 ? p.z : -p.x;
        X = float(x0) + 0.5f * float(pw) + h * sc;
        Y = float(y0 + ph) - 12.0f - p.y * sc;
    };
    auto seg = [&](glm::vec3 a, glm::vec3 b, const uint8_t* c, int th) {
        float ax, ay, bx, by;
        proj(a, ax, ay); proj(b, bx, by);
        cv.line(ax, ay, bx, by, c, th, x0, x0 + pw, y0, y0 + ph);
    };
    if (view < 2) seg(glm::vec3(-0.5f, 0, -0.5f), glm::vec3(0.5f, 0, 0.5f), kFloor, 0);
    else for (int i = -3; i <= 3; ++i) { seg(glm::vec3(float(i) * 0.5f, 0, -3), glm::vec3(float(i) * 0.5f, 0, 2), kFloor, 0); seg(glm::vec3(-1.5f, 0, float(i) * 0.5f - 0.5f), glm::vec3(1.5f, 0, float(i) * 0.5f - 0.5f), kFloor, 0); }
    if (ghost) {           // (the same aim without the grid, light grey under it)
        static const uint8_t kGhost[3] = { 190, 186, 178 };
        for (int j = 0; j < sk.size(); ++j) {
            const int pa = sk.parents[size_t(j)];
            if (pa <= 0 || skip[size_t(j)] || skip[size_t(pa)]) continue;
            seg(ghost->P[size_t(pa)], ghost->P[size_t(j)], kGhost, 1);
        }
        seg(ghost->butt, ghost->muzzle, kGhost, 2);
    }
    // the line to the aim point (orange) under the bore's own line (green): one covers the other when the barrel is on it
    seg(s.muzzle, s.muzzle + glm::normalize(s.aim - s.muzzle) * 1.2f, kTo, 1);
    seg(s.muzzle, s.muzzle + s.dir * 1.2f, kAim, 0);
    for (int j = 0; j < sk.size(); ++j) {
        const int pa = sk.parents[size_t(j)];
        if (pa <= 0 || skip[size_t(j)] || skip[size_t(pa)]) continue;
        const std::string& n = sk.names[size_t(j)];
        const uint8_t* c = n.rfind("Left", 0) == 0 ? kL : n.rfind("Right", 0) == 0 ? kR : kC;
        seg(s.P[size_t(pa)], s.P[size_t(j)], c, 1);
    }
    seg(s.butt, s.muzzle, kGun, 2);
    // the eye: a small cross
    float ex, ey; proj(s.eye, ex, ey);
    cv.line(ex - 4, ey, ex + 4, ey, kAim, 0, x0, x0 + pw, y0, y0 + ph);
    cv.line(ex, ey - 4, ex, ey + 4, kAim, 0, x0, x0 + pw, y0, y0 + ph);
    cv.line(float(x0), float(y0), float(x0 + pw - 1), float(y0), kFrame, 0, 0, cv.W, 0, cv.H);
    cv.line(float(x0), float(y0), float(x0), float(y0 + ph - 1), kFrame, 0, 0, cv.W, 0, cv.H);
}

void row_out(const char* what, float pitch, float yaw, const Shot& s) {
    std::printf("| %s | %+.0f | %+.0f | %.2f | %.1f | %.1f (%+.1f, %+.1f) | %.1f %s | %+.0f / %+.0f | %+.0f / %+.0f | %+.0f, %+.0f / %+.0f, %+.0f | %.1f |\n", what, double(pitch * kDeg),
                double(yaw * kDeg), double(s.barrel_deg), double(s.butt_cm), double(s.eye_cm), double(s.eye_side), double(s.eye_up), double(s.limit_deg), s.limit_what, double(s.trunk_pitch),
                double(s.trunk_yaw), double(s.head_pitch), double(s.head_yaw), double(s.clav_up[0]), double(s.clav_fwd[0]), double(s.clav_up[1]),
                double(s.clav_fwd[1]), double(s.eye_over_shoulder));
}

int check_main(int, char** argv) {
    AnimationSet set;
    std::string why;
    if (!set.load(argv[2], &why)) { std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str()); return 1; }
    const std::string prefix = argv[3];
    const SkeletonDef& sk = set.runtime->skeleton();
    std::vector<char> skip(size_t(sk.size()), 0);
    for (int j = 0; j < sk.size(); ++j)
        for (const char* s : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw", "Tongue", "Teeth" })
            if (sk.names[size_t(j)].find(s) != std::string::npos) skip[size_t(j)] = 1;
    const float g60 = aimgrid::kPitchMax;
    std::printf("| grid | pitch | yaw | barrel off aim (deg) | butt to pocket (cm) | eye off sight line (cm: right, up) | joint limits would take (deg) | trunk pitch / yaw (deg) | head on chest pitch / yaw (deg) | collarbones L / R up, fwd (deg) | eye over R shoulder (cm) |\n|---|---:|---:|---:|---:|---:|---|---|---|---|---:|\n");
    const int pw = 320, ph = 320;
    std::vector<Shot> before(9);
    for (int g = 0; g < 2; ++g) {
        Canvas cv[3] = { Canvas(pw * 3, ph * 3), Canvas(pw * 3, ph * 3), Canvas(pw * 3, ph * 3) };
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) {
                const float pitch = g60 * float(1 - row), yaw = g60 * float(col - 1);
                const Shot s = aim_at(set, pitch, yaw, float(g));
                row_out(g ? "on" : "off", pitch, yaw, s);
                if (!g) before[size_t(row * 3 + col)] = s;
                for (int v = 0; v < 3; ++v) panel(cv[v], col * pw, row * ph, pw, ph, s, sk, skip, v, pitch, yaw, g ? &before[size_t(row * 3 + col)] : nullptr);
            }
        const char* names[3] = { "side", "front", "over" };
        for (int v = 0; v < 3; ++v) {
            const std::string out = prefix + (g ? "_" : "_before_") + names[v] + ".png";
            if (!stbi_write_png(out.c_str(), cv[v].W, cv[v].H, 3, cv[v].px.data(), cv[v].W * 3)) std::fprintf(stderr, "could not write %s\n", out.c_str());
        }
    }
    // between the cells and beyond them (the procedural spine's part), with the grid: one row each, side / front / over
    const float between[][2] = { { 30, 30 }, { -30, -45 }, { 45, -20 }, { -45, 50 }, { 75, 0 }, { -68, 20 } };
    const int nb = int(sizeof between / sizeof between[0]);
    Canvas cb(pw * 3, ph * nb);
    for (int i = 0; i < nb; ++i) {
        const float pitch = between[i][0] / kDeg, yaw = between[i][1] / kDeg;
        const Shot s = aim_at(set, pitch, yaw, 1.0f);
        row_out("on (between)", pitch, yaw, s);
        const Shot s0 = aim_at(set, pitch, yaw, 0.0f);
        for (int v = 0; v < 3; ++v) panel(cb, v * pw, i * ph, pw, ph, s, sk, skip, v, pitch, yaw, &s0);
    }
    const std::string out = prefix + "_between.png";
    if (!stbi_write_png(out.c_str(), cb.W, cb.H, 3, cb.px.data(), cb.W * 3)) std::fprintf(stderr, "could not write %s\n", out.c_str());
    return 0;
}

// The animation lab's aim_sweep offline (src/game/animlab_script.h): standing, aimed, pitch -60 .. +60 in 3 s, back in 1.5,
// then yaw 0 .. -90 .. +90 .. 0 (the hips take what is past 63 degrees, as tps.cpp turns them in place). Per frame the
// largest change of a joint's velocity (gait_metrics.h pop: the second difference in model space, cm at 60 Hz); every
// frame over 4 cm is printed with the joint and the aim.
int sweep_main(int, char** argv) {
    AnimationSet set;
    std::string why;
    if (!set.load(argv[2], &why)) { std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str()); return 1; }
    const Rig& rig = set.runtime->rig();
    const Role watch[] = { Role::Spine1, Role::Spine2, Role::Neck, Role::Head, Role::LeftShoulder, Role::RightShoulder, Role::LeftArm, Role::RightArm,
                           Role::LeftForeArm, Role::RightForeArm, Role::LeftHand, Role::RightHand };
    for (int g = 0; g < 2; ++g) {
        CharacterAnimator an(set);
        an.tuning.aim_grid = float(g);
        WeaponDef& w = an.weapon;
        w.ready_shift = glm::vec3(0.0f, -0.20f, -0.08f); w.ready_pitch = -0.52f; w.ready_yaw = 0.22f;
        w.hip_fire_hold = 0.4f; w.recoil_duration = 0.12f; w.eye_relief = 0.09f;
        const float dt = 1.0f / 60.0f;
        std::vector<glm::vec3> p0, p1;
        float worst = 0.0f; const char* wj = ""; float wt = 0.0f;
        int n = 0;
        float sp = 0.0f, spv = 0.0f, sy = 0.0f, syv = 0.0f;      // (the aim through tps.cpp's springs, 0.035 s: the lab's script snaps the view to -60 at the sweep's start)
        for (float t = 0.0f; t < 14.0f; t += dt) {
            float pitch = 0.0f, yaw = 0.0f;
            const float k = 0.01745329f;
            if (t < 1.0f) {}
            else if (t < 4.0f) pitch = (-60.0f + 120.0f * (t - 1.0f) / 3.0f) * k;
            else if (t < 5.5f) pitch = (60.0f - 60.0f * (t - 4.0f) / 1.5f) * k;
            else if (t < 7.5f) yaw = (-90.0f * (t - 5.5f) / 2.0f) * k;
            else if (t < 11.5f) yaw = (-90.0f + 180.0f * (t - 7.5f) / 4.0f) * k;
            else if (t < 13.5f) yaw = (90.0f - 90.0f * (t - 11.5f) / 2.0f) * k;
            spring_to(sp, spv, pitch, 0.035f, dt); spring_to(sy, syv, yaw, 0.035f, dt);
            pitch = sp; yaw = sy;
            CharacterAnimationInput in;
            in.dt = dt;
            in.eye_local = glm::vec3(0.0f, 0.9f + game::Player{}.eye_offset_y(), -0.11f) / game::Player::kBodyScale;
            in.stand_eye_height = game::Player::kBodyEyeHeight;
            in.first_person = false; in.sight_aim = true; in.aiming = true;
            in.aim_pitch = pitch;
            in.aim_yaw = std::clamp(yaw, -1.1f, 1.1f);
            in.facing_yaw = 0.0f;
            const glm::vec3 d(std::sin(in.aim_yaw) * std::cos(pitch), std::sin(pitch), -std::cos(in.aim_yaw) * std::cos(pitch));
            in.has_aim_point = true;
            in.aim_point = in.eye_local + d * 30.0f;
            an.update(in);
            const auto m = an.model();
            std::vector<glm::vec3> p;
            for (Role r : watch) p.push_back(glm::vec3(m[size_t(rig[r])][3]));
            if (n >= 2 && t > 0.6f)
                for (size_t i = 0; i < p.size(); ++i) {
                    const float pop = glm::length(p[i] - 2.0f * p1[i] + p0[i]) * 100.0f;
                    if (pop > 4.0f) std::printf("  grid %d  t %.2f  pitch %+.0f yaw %+.0f  %s %.1f cm\n", g, double(t), double(pitch / k), double(yaw / k), role_name(watch[i]), double(pop));
                    if (pop > worst) { worst = pop; wj = role_name(watch[i]); wt = t; }
                }
            p0 = p1; p1 = p; ++n;
        }
        std::printf("grid %d: worst pop %.1f cm (%s at %.2f s)\n", g, double(worst), wj, double(wt));
    }

    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 2 && !std::strcmp(argv[1], "sweep")) return sweep_main(argc, argv);
    if (argc > 3 && !std::strcmp(argv[1], "skeleton")) return skeleton_main(argc, argv);
    if (argc > 3 && !std::strcmp(argv[1], "check")) return check_main(argc, argv);
    std::fprintf(stderr, "usage: vibe_animaimgrid skeleton <asset.qanim> <out.json>\n       vibe_animaimgrid check <asset.qanim> <out_prefix>\n       vibe_animaimgrid sweep <asset.qanim>\n");
    return 2;
}
