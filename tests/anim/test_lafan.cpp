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
