// LaFAN1's retarget (anim/offline/lafan.h, 2026-12-11). The dataset itself is not in the repository (CC BY-NC-ND 4.0):
// these tests build a capture of the same kind by formula - every bone along its parent's x in the zero pose, the knee
// and elbow hinged about a local axis whose sign differs left / right - and check that the calibration makes our
// knees bend back and our elbows forward, and that the standing frame is our rest pose.
#include <catch2/catch_test_macros.hpp>

#include "fixtures.h"
#include "anim/offline/lafan.h"

#include <glm/gtx/euler_angles.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>

using namespace vibe::anim;
using namespace vibe::anim::offline;

namespace {

// A LaFAN-style BVH: frames of a standing performer facing +Z (left = +X, Y up) who bends knees and elbows from
// frame 30 on. Left knee / right elbow: flexion is +angle about the joint's local z; right knee / left elbow: -angle.
std::string lafan_like_bvh(int frames) {
    struct J { const char* name; const char* parent; glm::dvec3 off; };
    const J joints[] = {
        { "Hips", "", { 0, 0, 0 } },
        { "LeftUpLeg", "Hips", { -5, 0, 10 } }, { "LeftLeg", "LeftUpLeg", { 43, 0, 0 } }, { "LeftFoot", "LeftLeg", { 42, 0, 0 } }, { "LeftToe", "LeftFoot", { 17, 0, 0 } },
        { "RightUpLeg", "Hips", { -5, 0, -10 } }, { "RightLeg", "RightUpLeg", { 43, 0, 0 } }, { "RightFoot", "RightLeg", { 42, 0, 0 } }, { "RightToe", "RightFoot", { 17, 0, 0 } },
        { "Spine", "Hips", { 7, 0, 0 } }, { "Spine1", "Spine", { 12, 0, 0 } }, { "Spine2", "Spine1", { 12, 0, 0 } },
        { "Neck", "Spine2", { 25, 0, 0 } }, { "Head", "Neck", { 12, 0, 0 } },
        { "LeftShoulder", "Spine2", { 20, 0, 6 } }, { "LeftArm", "LeftShoulder", { 11, 0, 0 } }, { "LeftForeArm", "LeftArm", { 30, 0, 0 } }, { "LeftHand", "LeftForeArm", { 25, 0, 0 } },
        { "RightShoulder", "Spine2", { 20, 0, -6 } }, { "RightArm", "RightShoulder", { 11, 0, 0 } }, { "RightForeArm", "RightArm", { 30, 0, 0 } }, { "RightHand", "RightForeArm", { 25, 0, 0 } },
    };
    const glm::dvec3 up(0, 1, 0), left(1, 0, 0), fwd(0, 0, 1), down(0, -1, 0);
    auto frame_of = [](glm::dvec3 x, glm::dvec3 z) { const glm::dvec3 y = glm::cross(z, x); return glm::dmat3(x, y, z); };
    // standing globals
    std::map<std::string, glm::dmat3> G0;
    G0["Hips"] = frame_of(up, left);
    for (const char* n : { "Spine", "Spine1", "Spine2", "Neck", "Head" }) G0[n] = frame_of(up, left);
    G0["LeftUpLeg"] = G0["LeftLeg"] = frame_of(down, left);
    G0["RightUpLeg"] = G0["RightLeg"] = frame_of(down, -left);
    G0["LeftFoot"] = G0["LeftToe"] = frame_of(fwd, left);
    G0["RightFoot"] = G0["RightToe"] = frame_of(fwd, left);
    G0["LeftShoulder"] = frame_of(left, up);
    G0["RightShoulder"] = frame_of(-left, up);
    G0["LeftArm"] = G0["LeftForeArm"] = G0["LeftHand"] = frame_of(down, left);       // (left elbow: forward = -angle about z)
    G0["RightArm"] = G0["RightForeArm"] = G0["RightHand"] = frame_of(down, -left);   // (right elbow: forward = +angle)
    std::string s = "HIERARCHY\n";
    std::vector<int> depth;
    auto children_of = [&](const std::string& p) { std::vector<int> v; for (int i = 0; i < int(std::size(joints)); ++i) if (p == joints[i].parent) v.push_back(i); return v; };
    std::vector<int> order;
    std::function<void(int, int)> emit = [&](int i, int d) {
        const std::string pad(size_t(d), ' ');
        char b[200];
        std::snprintf(b, sizeof(b), "%s%s %s\n%s{\n%s OFFSET %.6f %.6f %.6f\n%s CHANNELS %s\n", pad.c_str(), d == 0 ? "ROOT" : "JOINT", joints[i].name, pad.c_str(), pad.c_str(),
                      joints[i].off.x, joints[i].off.y, joints[i].off.z, pad.c_str(), d == 0 ? "6 Xposition Yposition Zposition Zrotation Yrotation Xrotation" : "3 Zrotation Yrotation Xrotation");
        s += b;
        order.push_back(i);
        const auto ch = children_of(joints[i].name);
        if (ch.empty()) s += pad + " End Site\n" + pad + " {\n" + pad + "  OFFSET 0 0 0\n" + pad + " }\n";
        for (int c : ch) emit(c, d + 1);
        s += pad + "}\n";
    };
    emit(0, 0);
    char b[64];
    std::snprintf(b, sizeof(b), "MOTION\nFrames: %d\nFrame Time: 0.033333\n", frames);
    s += b;
    for (int f = 0; f < frames; ++f) {
        const double t = f < 30 ? 0.0 : double(f - 30) / 30.0;
        const double knee = glm::radians(35.0) * 0.5 * (1.0 - std::cos(t * 3.0));
        const double elbow = glm::radians(50.0) * 0.5 * (1.0 - std::cos(t * 2.0));
        std::map<std::string, glm::dmat3> G = G0;
        auto rz = [](double a) { return glm::dmat3(glm::eulerAngleZ(a)); };
        G["LeftLeg"] = G0["LeftUpLeg"] * rz(knee);
        G["RightLeg"] = G0["RightUpLeg"] * rz(-knee);
        G["LeftForeArm"] = G0["LeftArm"] * rz(-elbow);
        G["RightForeArm"] = G0["RightArm"] * rz(elbow);
        G["LeftFoot"] = G["LeftLeg"] * glm::transpose(G0["LeftLeg"]) * G0["LeftFoot"];
        G["RightFoot"] = G["RightLeg"] * glm::transpose(G0["RightLeg"]) * G0["RightFoot"];
        G["LeftToe"] = G["LeftFoot"]; G["RightToe"] = G["RightFoot"];
        G["LeftHand"] = G["LeftForeArm"]; G["RightHand"] = G["RightForeArm"];
        std::snprintf(b, sizeof(b), "0 90 0 ");
        s += b;
        for (int i : order) {
            const std::string p = joints[i].parent;
            const glm::dmat3 L = p.empty() ? G[joints[i].name] : glm::transpose(G[p]) * G[joints[i].name];
            double z = 0, y = 0, x = 0;
            glm::extractEulerAngleZYX(glm::dmat4(L), z, y, x);
            char e[96];
            std::snprintf(e, sizeof(e), "%.6f %.6f %.6f ", glm::degrees(z), glm::degrees(y), glm::degrees(x));
            s += e;
        }
        s += "\n";
    }
    return s;
}

}  // namespace

TEST_CASE("lafan: the calibration makes knees bend back and elbows forward, and the standing frame is our rest", "[anim][import][lafan]") {
    const SkeletonDef s = fx::make_skeleton();
    Bvh b;
    std::string why;
    REQUIRE(parse_bvh(lafan_like_bvh(150), b, &why));
    RetargetParams p = lafan_params();
    LafanCalibration cal;
    REQUIRE(lafan_calibrate(b, s, p, &cal, &why));
    INFO("standing frame " << cal.frame);
    CHECK(cal.frame < 30);
    CHECK(cal.knee_axis_share[0] > 0.95f);
    CHECK(cal.elbow_axis_share[1] > 0.95f);
    RawClip c;
    REQUIRE(retarget_bvh(b, 0, b.frames, s, p, c, &why));
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    auto P = [&](const char* n) { return pos[size_t(s.find(n))]; };
    // standing: the trunk, head and collarbones are our rest pose (positions against the hips); the limbs point where the
    // capture's do (straight down), whatever way ours point at rest
    clip_fk(s, c, 10, rot, pos);
    for (const char* a : { "LeftUpLeg", "LeftLeg", "RightUpLeg", "LeftArm", "RightArm", "RightForeArm" }) {
        const int j = s.find(a);
        int k = -1;
        for (int q = 0; q < s.size(); ++q) if (s.parents[size_t(q)] == j && s.names[size_t(q)].find("Hand") == std::string::npos) { k = q; break; }
        if (std::string(a).find("ForeArm") != std::string::npos) k = s.find(std::string(a).substr(0, std::string(a).find("ForeArm")) + "Hand");
        REQUIRE(k >= 0);
        const glm::vec3 d = glm::normalize(pos[size_t(k)] - pos[size_t(j)]);
        INFO(a << " points " << d.x << " " << d.y << " " << d.z);
        CHECK(d.y < -0.99f);
    }
    for (const char* n : { "Spine2", "Head", "LeftArm", "RightArm" }) {
        const glm::vec3 a = P(n) - P("Hips"), r = s.rest_pos[size_t(s.find(n))] - s.rest_pos[size_t(s.find("Hips"))];
        INFO(n << " off its rest by " << glm::length(a - r) * 100.0f << " cm");
        CHECK(glm::length(a - r) < 0.02f);
    }
    // bent: both shins go back (+z: the character faces -z), both forearms forward
    int bent = 0;
    for (int f = 40; f < c.frames; f += 5) {
        clip_fk(s, c, f, rot, pos);
        const glm::quat inv = glm::inverse(rot[0]);
        auto L = [&](const char* n) { return inv * (P(n) - pos[0]); };
        const glm::vec3 kl = L("LeftLeg"), al = L("LeftFoot"), kr = L("RightLeg"), ar = L("RightFoot");
        const glm::vec3 el = L("LeftForeArm"), wl = L("LeftHand"), er = L("RightForeArm"), wr = L("RightHand");
        if (std::abs(kl.y - al.y) < 0.01f) continue;
        CHECK(al.z - kl.z > -0.005f);                  // the ankle not in front of the knee
        CHECK(ar.z - kr.z > -0.005f);
        CHECK(wl.z - el.z < 0.005f);                   // the wrist not behind the elbow
        CHECK(wr.z - er.z < 0.005f);
        ++bent;
    }
    CHECK(bent > 10);
}

// ---- 2026-12-12, agent "gait" (the owner: "the animations of our player are drunk ... our pose is too crumbled") ----

TEST_CASE("lafan: only clean locomotion takes are cooked - no stylised walks, no other kinds of take", "[anim][import][lafan]") {
    // walk3 / walk4 / walk2 s4: each performer walks in a style of his own (hunched, head bowed: lafan.cpp lafan_takes);
    // obstacles, dance, fight, falls, pushes, ground work, multipleActions: not locomotion at all
    const char* allowed[] = { "walk1_", "walk2_", "run1_", "run2_", "sprint1_", "jumps1_", "aiming1_", "aiming2_" };
    const auto takes = lafan_takes();
    REQUIRE(!takes.empty());
    for (const LafanTake& t : takes) {
        const std::string f = t.file;
        bool ok = false;
        for (const char* a : allowed) ok = ok || f.rfind(a, 0) == 0;
        INFO(f);
        CHECK(ok);
        CHECK(f != "walk2_subject4.bvh");
        CHECK(((t.tags & kTagLocomotion) != 0 || (t.tags & kTagJump) != 0));
        if (f.rfind("aiming", 0) == 0) CHECK((t.tags & kTagArmed) != 0);
    }
}

TEST_CASE("lafan: the upright rule keeps a gait and drops a body bent over or walking hunched", "[anim][import][lafan]") {
    // clean captures (vibe_animgait retarget): standing 2 - 8 degrees, walking 6 - 11, running 13 - 18, sprinting 25 - 30
    CHECK(lafan_upright({ 6.0f, 12.0f }, 0.0f));
    CHECK(lafan_upright({ 10.0f, 20.0f }, 1.5f));
    CHECK(lafan_upright({ 18.0f, 40.0f }, 4.0f));
    CHECK(lafan_upright({ 28.0f, 45.0f }, 6.0f));
    // the breath got back after a sprint, hands on the knees (sprint1 s2 id48: 45 degrees, knee 30), a hunched old man's walk
    // (walk4 s1: 50 at a walk), leaning far back, standing on bent knees
    CHECK_FALSE(lafan_upright({ 45.0f, 30.0f }, 0.0f));
    CHECK_FALSE(lafan_upright({ 20.0f, 12.0f }, 0.1f));
    CHECK_FALSE(lafan_upright({ 50.0f, 35.0f }, 1.2f));
    CHECK_FALSE(lafan_upright({ -15.0f, 10.0f }, 1.0f));
    CHECK_FALSE(lafan_upright({ 5.0f, 32.0f }, 0.0f));
    // the bound rises with the pace and stops at 34
    CHECK(lafan_max_trunk_lean(0.0f) < lafan_max_trunk_lean(1.5f));
    CHECK(lafan_max_trunk_lean(1.5f) < lafan_max_trunk_lean(4.0f));
    CHECK(lafan_max_trunk_lean(20.0f) <= 34.0f);
}

TEST_CASE("lafan: the retarget stands upright on straight legs and takes the capture's knee bias out", "[anim][import][lafan]") {
    const SkeletonDef s = fx::make_skeleton();
    Bvh b;
    std::string why;
    REQUIRE(parse_bvh(lafan_like_bvh(150), b, &why));
    RetargetParams p = lafan_params();
    REQUIRE(p.knee_unbend > 0.0f);
    REQUIRE(lafan_calibrate(b, s, p, nullptr, &why));
    RawClip c;
    REQUIRE(retarget_bvh(b, 0, b.frames, s, p, c, &why));
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    // standing (frame 10): the trunk within a normal human's standing lean, the knees straight (no hunch, no crouch)
    clip_fk(s, c, 10, rot, pos);
    const FramePosture st = frame_posture(s, pos);
    INFO("standing: trunk " << st.trunk << " knee " << st.knee);
    CHECK(st.trunk > -5.0f);
    CHECK(st.trunk < 10.0f);
    CHECK(st.knee < 5.0f);
    CHECK(lafan_upright(st, 0.0f));
    // bending (the capture's knee 0 .. 35 degrees): ours knee_unbend less above twice it, half of it below - never more
    // bent than the capture, never bent backwards
    RetargetParams q = p;
    q.knee_unbend = 0.0f;
    RawClip raw;
    REQUIRE(retarget_bvh(b, 0, b.frames, s, q, raw, &why));
    int checked = 0;
    for (int f = 30; f < c.frames; f += 3) {
        clip_fk(s, raw, f, rot, pos);
        const float k0 = frame_posture(s, pos).knee;
        clip_fk(s, c, f, rot, pos);
        const float k1 = frame_posture(s, pos).knee;
        const float want = k0 >= 2.0f * p.knee_unbend ? k0 - p.knee_unbend : 0.5f * k0;
        INFO("frame " << f << " capture knee " << k0 << " ours " << k1);
        CHECK(std::abs(k1 - want) < 1.0f);
        CHECK(k1 <= k0 + 0.01f);
        ++checked;
    }
    CHECK(checked > 20);
}

TEST_CASE("lafan: with the dataset at hand, every cooked locomotion clip stands and walks upright", "[anim][import][lafan]") {
    // (CI has no LaFAN1 - CC BY-NC-ND, never in the repository; a machine with assets/lafan/lafan1.zip runs this)
    const std::string zip = std::string(VIBE_SOURCE_DIR) + "/assets/lafan/lafan1.zip";
    AnimAsset base;
    std::string why;
    if (!std::ifstream(zip).good() || !base.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("no assets/lafan/lafan1.zip (or soldier.qanim): skipped");
        return;
    }
    std::vector<RawClip> raw;
    std::vector<ClipInfo> infos;
    std::vector<std::vector<uint8_t>> blobs;
    LafanStats st;
    REQUIRE(cook_lafan_clips(zip, base.skeleton, CompressParams{}, raw, infos, blobs, st, {}, {}, &why));
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    double idle_trunk = 0.0, idle_knee = 0.0, walk_knee = 0.0;
    int n_idle = 0, n_walk = 0, bad = 0;
    for (const RawClip& c : raw) {
        if (!(c.info.tags & kTagLocomotion)) continue;
        for (int f = 0; f < c.frames; ++f) {
            clip_fk(base.skeleton, c, f, rot, pos);
            const FramePosture p = frame_posture(base.skeleton, pos);
            // (the rule is applied to the retarget; the joint ranges eased after it move a frame by a degree or two)
            if (p.trunk > 36.0f || p.trunk < -14.0f) { if (bad++ < 5) WARN(c.info.name << " frame " << f << ": trunk " << p.trunk); }
            if (c.info.tags & kTagIdle) { idle_trunk += p.trunk; idle_knee += p.knee; ++n_idle; }
            else if (!(c.info.tags & kTagArmed)) { walk_knee += p.knee; ++n_walk; }
        }
    }
    REQUIRE(n_idle > 0);
    REQUIRE(n_walk > 0);
    INFO("idle trunk " << idle_trunk / n_idle << " knee " << idle_knee / n_idle << ", moving knee " << walk_knee / n_walk);
    CHECK(bad == 0);
    CHECK(idle_trunk / n_idle < 10.0);           // (before: the bent-over pieces put the player's standing at 22 degrees)
    CHECK(idle_knee / n_idle < 18.0);            // (before: 32)
    CHECK(walk_knee / n_walk < 34.0);
}
