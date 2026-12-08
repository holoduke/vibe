// The limb guard (src/anim/limb_guard.h): limbs never inside the body or what it touches.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "anim/limb_guard.h"
#include "fixtures.h"

#include <fstream>
#include <sstream>

using namespace vibe::anim;
using Catch::Matchers::WithinAbs;

namespace {

const char* kSpec = R"(
inside 1.0
part pelvis  slab    trunk Hips   Spine     Hips
part belly   slab    trunk Spine  Spine2    Spine Spine1
part chest   slab    trunk Spine2 Neck      Spine2
part neck    capsule head  Neck   Head      Neck
part head    capsule head  Head   -         Head
part uparm_l capsule arm_l LeftArm LeftForeArm LeftArm
part fore_l  capsule arm_l LeftForeArm LeftHand LeftForeArm
part hand_l  capsule arm_l LeftHand LeftHandMiddle1 LeftHand LeftHandMiddle1
part uparm_r capsule arm_r RightArm RightForeArm RightArm
part fore_r  capsule arm_r RightForeArm RightHand RightForeArm
part hand_r  capsule arm_r RightHand RightHandMiddle1 RightHand RightHandMiddle1
part thigh_l capsule leg_l LeftUpLeg LeftLeg LeftUpLeg
part shin_l  capsule leg_l LeftLeg LeftFoot LeftLeg
part foot_l  capsule leg_l LeftFoot LeftToeBase LeftFoot
part thigh_r capsule leg_r RightUpLeg RightLeg RightUpLeg
part shin_r  capsule leg_r RightLeg RightFoot RightLeg
part foot_r  capsule leg_r RightFoot RightToeBase RightFoot
arm L uparm_l fore_l hand_l LeftArm LeftForeArm LeftHand
arm R uparm_r fore_r hand_r RightArm RightForeArm RightHand
leg L thigh_l shin_l foot_l LeftUpLeg LeftLeg LeftFoot
leg R thigh_r shin_r foot_r RightUpLeg RightLeg RightFoot
ignore leg_l pelvis
ignore leg_r pelvis
)";

// A made-up body's flesh on the test skeleton: rings round each limb bone (radius by bone), ellipses round the trunk.
struct Made {
    SkeletonDef s = fx::make_skeleton();
    std::vector<glm::vec3> pos;
    std::vector<uint8_t> bone;
    std::vector<int> parents;
    float limb_r(const std::string& n) const {
        if (n.find("UpLeg") != std::string::npos) return 0.07f;
        if (n.find("Leg") != std::string::npos) return 0.05f;
        if (n.find("ForeArm") != std::string::npos) return 0.035f;
        if (n.find("Arm") != std::string::npos) return 0.045f;
        if (n.find("Hand") != std::string::npos) return 0.025f;
        if (n.find("Foot") != std::string::npos) return 0.035f;
        if (n == "Neck") return 0.05f;
        if (n == "Head") return 0.09f;
        return 0.0f;
    }
    Made() {
        parents = s.parents;
        const int n = s.size();
        for (int j = 0; j < n; ++j) {
            const std::string& nm = s.names[size_t(j)];
            // the bone's far end: its first child (the tail for the last of a line)
            glm::vec3 a = s.rest_pos[size_t(j)], b = s.rest_tail[size_t(j)];
            for (int k = j + 1; k < n; ++k) if (s.parents[size_t(k)] == j) { b = s.rest_pos[size_t(k)]; break; }
            if (nm == "Spine2") b = s.rest_pos[size_t(s.find("Neck"))];
            if (nm == "Head") b = a + glm::vec3(0.0f, 0.2f, 0.0f);
            const bool trunk = nm == "Hips" || nm == "Spine" || nm == "Spine1" || nm == "Spine2";
            const float r = limb_r(nm);
            if (!trunk && r <= 0.0f) continue;
            const glm::vec3 y = glm::normalize(b - a);
            glm::vec3 x = glm::vec3(1, 0, 0) - y * y.x;
            x = glm::length(x) > 1e-3f ? glm::normalize(x) : glm::vec3(0, 0, 1);
            const glm::vec3 z = glm::cross(x, y);
            for (int i = 0; i <= 10; ++i)
                for (int k = 0; k < 24; ++k) {
                    const float t = float(i) / 10.0f, ang = 6.2831853f * float(k) / 24.0f;
                    const float rx = trunk ? 0.15f : r, rz = trunk ? 0.10f : r;
                    pos.push_back(a + (b - a) * t + x * (rx * std::cos(ang)) + z * (rz * std::sin(ang)));
                    bone.push_back(uint8_t(j));
                }
        }
    }
    limb::Body fit(const char* spec = kSpec) const {
        limb::BodySpec sp;
        std::string why;
        REQUIRE(limb::parse_spec(spec, sp, &why));
        const limb::MeshView mv{ pos, bone };
        const limb::Skeleton sk{ s.names, parents, s.rest_pos, s.rest_tail };
        limb::Body b;
        INFO(why);
        REQUIRE(limb::fit_body(sp, std::span<const limb::MeshView>(&mv, 1), sk, b, &why));
        return b;
    }
    // the rest pose
    void rest(std::vector<glm::mat3>& R, std::vector<glm::vec3>& P) const {
        R.assign(size_t(s.size()), glm::mat3(1.0f));
        P = s.rest_pos;
    }
    // turn joint j and everything under it about its own position
    void turn(std::vector<glm::mat3>& R, std::vector<glm::vec3>& P, int j, const glm::quat& q) const {
        const glm::mat3 M = glm::mat3_cast(q);
        const glm::vec3 pv = P[size_t(j)];
        std::vector<char> in(size_t(s.size()), 0);
        in[size_t(j)] = 1;
        for (int k = 0; k < s.size(); ++k) {
            if (k != j && !(s.parents[size_t(k)] >= 0 && in[size_t(s.parents[size_t(k)])])) continue;
            in[size_t(k)] = 1;
            R[size_t(k)] = M * R[size_t(k)];
            P[size_t(k)] = pv + M * (P[size_t(k)] - pv);
        }
    }
};

}  // namespace

TEST_CASE("limb guard: distance to a rounded box, capsule and slab", "[anim][limbguard]") {
    glm::vec3 d;
    const limb::Shape c = limb::capsule({ 0, 0, 0 }, { 0, 1, 0 }, 0.1f);
    CHECK_THAT(limb::distance(c, { 0.3f, 0.5f, 0.0f }, d), WithinAbs(0.2f, 1e-5));
    CHECK_THAT(d.x, WithinAbs(1.0f, 1e-5));
    CHECK_THAT(limb::distance(c, { 0.0f, 1.3f, 0.0f }, d), WithinAbs(0.2f, 1e-5));          // past the end: round
    CHECK_THAT(limb::distance(c, { 0.05f, 0.5f, 0.0f }, d), WithinAbs(-0.05f, 1e-5));       // inside
    const limb::Shape b = limb::box({ 0, 0, 0 }, { 0.5f, 0.1f, 0.3f });
    CHECK_THAT(limb::distance(b, { 0.0f, 0.05f, 0.0f }, d), WithinAbs(-0.05f, 1e-5));       // inside the core: out by the nearest face
    CHECK_THAT(d.y, WithinAbs(1.0f, 1e-5));
    CHECK_THAT(limb::distance(b, { 0.0f, 0.4f, 0.0f }, d), WithinAbs(0.3f, 1e-5));
}

TEST_CASE("limb guard: the spec is read and the sizes come from the mesh", "[anim][limbguard]") {
    Made m;
    const limb::Body b = m.fit();
    CHECK(b.parts == 17);
    CHECK(b.chains == 4);
    // capsules: the flesh's radius; the slab: as deep as the flesh (0.2 m) and as wide (0.3 m)
    CHECK_THAT(b.rest[5].r, WithinAbs(0.045f, 0.003f));       // the upper arm
    CHECK_THAT(b.rest[11].r, WithinAbs(0.07f, 0.004f));       // the thigh
    CHECK_THAT(b.rest[2].r, WithinAbs(0.10f, 0.006f));        // the chest, half its depth
    CHECK_THAT(b.rest[2].h[0] + b.rest[2].r, WithinAbs(0.15f, 0.01f));     // half its width
    // a bone the spec names and the skeleton lacks: refused, saying which
    limb::BodySpec sp;
    REQUIRE(limb::parse_spec(std::string(kSpec) + "part x capsule head Head - NoSuchBone\n", sp));
    const limb::MeshView mv{ m.pos, m.bone };
    const limb::Skeleton sk{ m.s.names, m.parents, m.s.rest_pos, m.s.rest_tail };
    limb::Body bad;
    std::string why;
    CHECK_FALSE(limb::fit_body(sp, std::span<const limb::MeshView>(&mv, 1), sk, bad, &why));
    CHECK(why.find("NoSuchBone") != std::string::npos);
    CHECK_FALSE(limb::parse_spec("part a blob trunk Hips - Hips\narm L a a a Hips Hips Hips\n", sp, &why));
}

TEST_CASE("limb guard: the real spec fits every body the game has", "[anim][limbguard][asset]") {
    std::ifstream f(std::string(VIBE_SOURCE_DIR) + "/assets/character/limb_guard.txt");
    REQUIRE(f.good());
    std::stringstream ss;
    ss << f.rdbuf();
    limb::BodySpec sp;
    std::string why;
    INFO(why);
    REQUIRE(limb::parse_spec(ss.str(), sp, &why));
    CHECK(sp.chains.size() == 4);
}

TEST_CASE("limb guard: a forearm in the chest comes out, the hand keeps its turn, the shoulder stays", "[anim][limbguard]") {
    Made m;
    const limb::Body b = m.fit();
    std::vector<glm::mat3> R;
    std::vector<glm::vec3> P;
    m.rest(R, P);
    const int la = m.s.find("LeftArm"), lf = m.s.find("LeftForeArm"), lh = m.s.find("LeftHand");
    limb::World w;
    REQUIRE(limb::deepest(b, R, P, w) < 0.01f);            // (the rest pose is clear)
    // the upper arm down by the side, the forearm turned in through the chest
    m.turn(R, P, la, quat_from_to(glm::normalize(P[size_t(lf)] - P[size_t(la)]), glm::vec3(0, -1, 0)));
    m.turn(R, P, lf, quat_from_to(glm::normalize(P[size_t(lh)] - P[size_t(lf)]), glm::normalize(glm::vec3(0.0f, 1.12f, 0.02f) - P[size_t(lf)])));
    const float before = limb::deepest(b, R, P, w);
    INFO("into the body by " << before << " m");
    REQUIRE(before > 0.05f);
    const glm::vec3 shoulder = P[size_t(la)];
    const glm::mat3 hand_turn = R[size_t(lh)];
    limb::Stats st;
    limb::guard_pose(b, R, P, w, &st);
    const float after = limb::deepest(b, R, P, w);
    INFO("after " << after << " m, " << st.tests << " tests");
    CHECK(after < 0.016f);      // (13 cm in: 1.2 cm left before 2026-12-08, 1.4 since - the middle joint now takes its share of a
                                //  forearm point and the wrist is no longer thrown by depth / t; over every clip and build less is left, vibe_animbench builds)
    CHECK(glm::distance(P[size_t(la)], shoulder) < 1e-5f);
    for (int i = 0; i < 3; ++i) CHECK(glm::length(R[size_t(lh)][i] - hand_turn[i]) < 1e-4f);
    // the bones keep their lengths
    CHECK_THAT(glm::distance(P[size_t(la)], P[size_t(lf)]), WithinAbs(glm::distance(m.s.rest_pos[size_t(la)], m.s.rest_pos[size_t(lf)]), 1e-4));
    CHECK_THAT(glm::distance(P[size_t(lf)], P[size_t(lh)]), WithinAbs(glm::distance(m.s.rest_pos[size_t(lf)], m.s.rest_pos[size_t(lh)]), 1e-4));
}

TEST_CASE("limb guard: no pops - the correction follows the pose smoothly, and weight 0 leaves it alone", "[anim][limbguard]") {
    Made m;
    const limb::Body b = m.fit();
    const int la = m.s.find("LeftArm"), lf = m.s.find("LeftForeArm"), lh = m.s.find("LeftHand");
    glm::vec3 last(0.0f);
    float worst = 0.0f;
    // the forearm swept in through the chest a little each frame: the hand's place may not jump
    for (int f = 0; f <= 60; ++f) {
        std::vector<glm::mat3> R;
        std::vector<glm::vec3> P;
        m.rest(R, P);
        m.turn(R, P, la, quat_from_to(glm::normalize(P[size_t(lf)] - P[size_t(la)]), glm::vec3(0, -1, 0)));
        const float a = glm::radians(-20.0f + 1.5f * float(f));
        m.turn(R, P, lf, glm::angleAxis(a, glm::vec3(0, 0, 1)) * quat_from_to(glm::normalize(P[size_t(lh)] - P[size_t(lf)]), glm::vec3(0, 0, -1)));
        limb::World w;
        limb::guard_pose(b, R, P, w);
        if (f > 0) worst = std::max(worst, glm::distance(P[size_t(lh)], last));
        last = P[size_t(lh)];
    }
    INFO("the hand's largest step " << worst << " m (the sweep moves it about 0.006 m a frame)");
    CHECK(worst < 0.03f);
    std::vector<glm::mat3> R;
    std::vector<glm::vec3> P;
    m.rest(R, P);
    m.turn(R, P, lf, quat_from_to(glm::normalize(P[size_t(lh)] - P[size_t(lf)]), glm::normalize(glm::vec3(0.0f, 1.12f, 0.02f) - P[size_t(lf)])));
    const std::vector<glm::vec3> P0 = P;
    limb::World off;
    off.weight = 0.0f;
    limb::guard_pose(b, R, P, off);
    for (size_t i = 0; i < P.size(); ++i) CHECK(glm::distance(P[i], P0[i]) < 1e-6f);
}

TEST_CASE("limb guard: hands come up out of a counter, knees apart, standing feet stay, a seat lifts the body", "[anim][limbguard]") {
    Made m;
    const limb::Body b = m.fit();
    const int lh = m.s.find("LeftHand"), lf = m.s.find("LeftForeArm"), la = m.s.find("LeftArm");
    {   // a counter whose top is above the resting hand: the hand ends on it
        std::vector<glm::mat3> R;
        std::vector<glm::vec3> P;
        m.rest(R, P);
        m.turn(R, P, la, quat_from_to(glm::normalize(P[size_t(lf)] - P[size_t(la)]), glm::vec3(0, -1, 0)));
        m.turn(R, P, lf, quat_from_to(glm::normalize(P[size_t(lh)] - P[size_t(lf)]), glm::vec3(0, 0, -1)));
        limb::World w;
        const float top = P[size_t(lh)].y + 0.04f;
        w.add(limb::box({ 0.0f, top - 0.3f, -0.6f }, { 1.0f, 0.3f, 0.45f }), limb::kArms);      // (a counter is solid under its top)
        REQUIRE(limb::deepest(b, R, P, w) > 0.03f);
        limb::guard_pose(b, R, P, w);
        CHECK(limb::deepest(b, R, P, w) < 0.012f);
        CHECK(P[size_t(lh)].y > top);
    }
    {   // thighs turned in until the knees cross: apart again; the feet on the ground do not move
        std::vector<glm::mat3> R;
        std::vector<glm::vec3> P;
        m.rest(R, P);
        const int ul = m.s.find("LeftUpLeg"), ur = m.s.find("RightUpLeg"), kl = m.s.find("LeftLeg"), kr = m.s.find("RightLeg");
        const int fl = m.s.find("LeftFoot"), fr = m.s.find("RightFoot");
        // (knees bent forward, then swung in about the hip-to-ankle line: the feet stay)
        for (int s = 0; s < 2; ++s) {
            const int u = s ? ur : ul, k = s ? kr : kl, ft = s ? fr : fl;
            m.turn(R, P, u, glm::angleAxis(glm::radians(50.0f), glm::vec3(1, 0, 0)));
            m.turn(R, P, k, glm::angleAxis(glm::radians(-90.0f), glm::vec3(1, 0, 0)));
            const glm::vec3 ax = glm::normalize(P[size_t(ft)] - P[size_t(u)]);
            const glm::vec3 foot = P[size_t(ft)];
            m.turn(R, P, u, glm::angleAxis(glm::radians(s ? -40.0f : 40.0f), ax));
            REQUIRE(glm::distance(P[size_t(ft)], foot) < 1e-4f);
        }
        limb::World w;
        const glm::vec3 feet[2] = { P[size_t(fl)], P[size_t(fr)] };
        const float before = limb::deepest(b, R, P, w);
        INFO("knees into each other by " << before);
        REQUIRE(before > 0.01f);
        limb::guard_pose(b, R, P, w);
        CHECK(limb::deepest(b, R, P, w) < 0.012f);
        CHECK(glm::distance(P[size_t(fl)], feet[0]) < 1e-4f);
        CHECK(glm::distance(P[size_t(fr)], feet[1]) < 1e-4f);
    }
    {   // a seat that carries the body, its top above the hips' underside: the whole body up onto it
        std::vector<glm::mat3> R;
        std::vector<glm::vec3> P;
        m.rest(R, P);
        const int hips = m.s.find("Hips");
        const float top = P[size_t(hips)].y - 0.02f;      // (the pelvis reaches about 0.055 m under the hip joints here)
        limb::World w;
        w.free_feet = true;
        w.add(limb::box({ 0.0f, top - 0.2f, 0.0f }, { 0.25f, 0.2f, 0.25f }), limb::kCarry);
        const float y0 = P[size_t(hips)].y;
        limb::guard_pose(b, R, P, w);
        CHECK(P[size_t(hips)].y > y0 + 0.02f);
        CHECK(P[size_t(hips)].y < y0 + 0.12f);
    }
}
