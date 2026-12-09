// A fallen body's joint ranges (src/engine/ragdoll_joints.h): knees and elbows bend one way only,
// in human ranges; the cones of the hips, shoulders, spine and neck hold what a body can do and
// refuse what it cannot.
#include "engine/ragdoll_joints.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace vibe::ragdoll;

namespace {
// a body standing, facing -z: right +x, up +y
const Frame kF = frame_from(glm::vec3(-0.1f, 1.0f, 0.0f), glm::vec3(0.1f, 1.0f, 0.0f), glm::vec3(0, 1, 0));
glm::vec3 body(float out, float up, float fwd, int side) { return dir_in({ out, up, fwd }, side, kF); }
glm::vec3 tilt(float deg_fwd, float deg_out, int side) {     // straight down, then deg_fwd toward the front, deg_out outward
    const float a = deg_fwd * kDeg, b = deg_out * kDeg;
    return glm::normalize(body(std::sin(b), -std::cos(a) * std::cos(b), std::sin(a) * std::cos(b), side));
}
bool in_cone(int part, glm::vec3 d) { return cone_measure(kJoints[part], cone_axes(kJoints[part], kF), d) <= 1.0f; }
}  // namespace

TEST_CASE("ragdoll joints: the frame is right-handed and faces forward", "[ragdoll]") {
    REQUIRE(kF.r.x == Catch::Approx(1.0f));
    REQUIRE(kF.f.z == Catch::Approx(-1.0f));
}

TEST_CASE("ragdoll joints: knees and elbows are one-way hinges in human ranges", "[ragdoll]") {
    for (int k : { 5, 6, 9, 10 }) {
        const Joint& j = kJoints[k];
        REQUIRE(j.hinge);
        REQUIRE(j.flex_min <= 0.0f);
        REQUIRE(j.flex_min >= -5.0f * kDeg);             // (hardly any hyperextension)
    }
    REQUIRE(kJoints[5].flex_max == Catch::Approx(145.0f * kDeg));
    REQUIRE(kJoints[6].flex_max == Catch::Approx(145.0f * kDeg));
    REQUIRE(kJoints[9].flex_max == Catch::Approx(150.0f * kDeg));
    REQUIRE(kJoints[10].flex_max == Catch::Approx(150.0f * kDeg));
    for (int k = 0; k < kParts; ++k) if (k != 5 && k != 6 && k != 9 && k != 10) REQUIRE(!kJoints[k].hinge);
}

TEST_CASE("ragdoll joints: a knee flexes backward, an elbow forward - whatever the pose", "[ragdoll]") {
    const glm::vec3 down(0, -1, 0);
    const glm::vec3 back = kF.f * -1.0f;
    const glm::vec3 knee = rest_hinge_axis(down, back);              // (the thigh hangs at rest)
    REQUIRE(knee.x == Catch::Approx(-1.0f));
    // straight leg: the rest axis
    glm::vec3 ax = hinge_axis(down, down, knee);
    REQUIRE(flexion(down, glm::normalize(down + back), ax) == Catch::Approx(45.0f * kDeg).margin(1e-3));
    REQUIRE(flexion(down, glm::normalize(down - back), ax) < 0.0f);           // a shin forward: out of range
    // bent knee (the pose's): the same sign
    const glm::vec3 shin = glm::normalize(down + back * 1.2f);
    ax = hinge_axis(down, shin, knee);
    REQUIRE(flexion(down, shin, ax) > 30.0f * kDeg);
    // a leg raised forward, straight (the thigh turned 90 about r: the axis -r stays): flexing drops the shin
    ax = hinge_axis(kF.f, kF.f, knee);
    REQUIRE(flexion(kF.f, down, ax) == Catch::Approx(90.0f * kDeg).margin(1e-3));
    // the same, the knee already bent (sitting)
    ax = hinge_axis(kF.f, down, knee);
    REQUIRE(flexion(kF.f, down, ax) == Catch::Approx(90.0f * kDeg).margin(1e-3));
    // elbow, T-pose at rest (the right arm out along +r): its axis is up; from a hanging arm the forearm comes forward
    const glm::vec3 elbow_rest = rest_hinge_axis(kF.r, kF.f);
    REQUIRE(elbow_rest.y == Catch::Approx(1.0f));
    // (the arm lowered to hang: turned -90 about f... the rest axis up becomes +r)
    ax = hinge_axis(down, down, kF.r);
    REQUIRE(flexion(down, kF.f, ax) == Catch::Approx(90.0f * kDeg).margin(1e-3));
    REQUIRE(flexion(down, -kF.f, ax) < 0.0f);
    // a pose a little hyperextended (8 deg the wrong way) keeps the anatomical axis
    const glm::vec3 hyper = glm::normalize(down + kF.f * 0.14f);
    ax = hinge_axis(down, hyper, knee);
    REQUIRE(flexion(down, hyper, ax) < 0.0f);
}

TEST_CASE("ragdoll joints: hips allow what legs do and refuse what they cannot", "[ragdoll]") {
    for (int k : { 7, 8 }) {
        const int s = kJoints[k].side;
        REQUIRE(in_cone(k, tilt(0, 0, s)));          // standing
        REQUIRE(in_cone(k, tilt(90, 0, s)));         // sitting
        REQUIRE(in_cone(k, tilt(-15, 0, s)));        // a stride's back leg
        REQUIRE(in_cone(k, tilt(0, 40, s)));         // out to the side
        REQUIRE(!in_cone(k, tilt(-40, 0, s)));       // far behind the body
        REQUIRE(!in_cone(k, tilt(130, 0, s)));       // knee to the shoulder
        REQUIRE(!in_cone(k, tilt(0, -45, s)));       // across the other leg
        REQUIRE(!in_cone(k, tilt(0, 75, s)));        // the splits
    }
}

TEST_CASE("ragdoll joints: shoulders, spine and neck", "[ragdoll]") {
    for (int k : { 3, 4 }) {
        const int s = kJoints[k].side;
        REQUIRE(in_cone(k, body(0, -1, 0, s)));          // hanging
        REQUIRE(in_cone(k, body(1, 0, 0, s)));           // out to the side
        REQUIRE(in_cone(k, body(0, 0, 1, s)));           // reaching forward
        REQUIRE(in_cone(k, body(-0.4f, -0.2f, 0.9f, s)));    // across the chest
        REQUIRE(!in_cone(k, body(0, -0.2f, -1, s)));     // straight back
        REQUIRE(!in_cone(k, body(-0.7f, -0.3f, -0.6f, s)));  // through the back, to the other side
    }
    REQUIRE(in_cone(1, glm::vec3(0, 1, 0)));
    REQUIRE(in_cone(1, glm::normalize(glm::vec3(0, 1, 0) + kF.f * 0.9f)));      // bent forward 42
    REQUIRE(!in_cone(1, glm::normalize(glm::vec3(0, 1, 0) - kF.f * 1.2f)));     // bent back 50
    REQUIRE(!in_cone(1, glm::normalize(glm::vec3(0, 1, 0) + kF.r * 0.8f)));     // 39 to a side
    REQUIRE(in_cone(2, glm::vec3(0, 1, 0)));
    REQUIRE(!in_cone(2, glm::normalize(glm::vec3(0, 1, 0) - kF.f * 1.5f)));     // the head 56 back
    REQUIRE(!in_cone(2, glm::normalize(glm::vec3(0, 1, 0) + kF.r * 1.0f)));     // 45 to a side
    // twist ranges: small for the spine and neck, more for the limbs, all within 50
    for (int k : { 1, 2, 3, 4, 7, 8 }) {
        REQUIRE(kJoints[k].twist_min < 0.0f);
        REQUIRE(kJoints[k].twist_max > 0.0f);
        REQUIRE(kJoints[k].twist_max - kJoints[k].twist_min <= 100.0f * kDeg);
    }
}

TEST_CASE("ragdoll joints: twist is measured after the swing", "[ragdoll]") {
    const ConeAxes c = cone_axes(kJoints[7], kF);
    // the child carried along the swing exactly: no twist
    const glm::vec3 axis = tilt(70, 5, -1);
    const glm::vec3 ref = arc_apply(c.twist, axis, c.plane);
    REQUIRE(twist_of(c, axis, ref) == Catch::Approx(0.0f).margin(1e-4));
    // turned 20 degrees about itself
    const glm::vec3 b = glm::cross(axis, ref);
    const glm::vec3 r20 = ref * std::cos(20.0f * kDeg) + b * std::sin(20.0f * kDeg);
    REQUIRE(twist_of(c, axis, r20) == Catch::Approx(20.0f * kDeg).margin(1e-3));
}

TEST_CASE("ragdoll parts: a slimmer build gets thinner parts, a missing measurement keeps the soldier's", "[ragdoll]") {
    GuardSizes s, b;
    for (int i = 0; i < kGuardParts; ++i) { s.r[i] = 0.05f; s.half_w[i] = 0.10f; b.r[i] = 0.04f; b.half_w[i] = 0.09f; }
    const PartScale p = part_scale(b, s);
    for (int k = 0; k < kParts; ++k) REQUIRE(p.radius[k] == Catch::Approx(0.8f));
    REQUIRE(p.box[1].x == Catch::Approx(0.9f));           // (the torso's width by the slabs' widths)
    REQUIRE(p.box[1].y == Catch::Approx(1.0f));           // (its height as the soldier's)
    REQUIRE(p.box[1].z == Catch::Approx(0.8f));
    REQUIRE(p.box[9].x == Catch::Approx(0.8f));           // (the foot by its radius)
    const PartScale same = part_scale({}, s);              // (no measurement of the build)
    for (int k = 0; k < kParts; ++k) REQUIRE(same.radius[k] == Catch::Approx(1.0f));
    b.r[11] = 0.5f;                                        // (a thigh ten times the soldier's: held at 1.4)
    REQUIRE(part_scale(b, s).radius[7] == Catch::Approx(1.4f));
}

TEST_CASE("ragdoll: a box follows its body's flesh against its own joint", "[ragdoll]") {
    GuardCentres b, s;
    for (int i : { 0, 1, 2, 13 }) b.have[i] = s.have[i] = true;
    s.c[1] = glm::vec3(0.0f, 0.10f, 0.03f); s.c[2] = glm::vec3(0.0f, 0.30f, 0.02f);       // the soldier: the trunk's middle in front of the spine
    b.c[1] = glm::vec3(0.0f, 0.10f, -0.03f); b.c[2] = glm::vec3(0.0f, 0.30f, -0.02f);     // a spine through the middle of the trunk: 5 cm
    b.c[13] = glm::vec3(0.0f, -0.5f, 0.0f);                                               // (an odd measurement: held to 12 cm)
    const BoxShift o = box_shift(b, s);
    CHECK(std::abs(o.d[1].z + 0.05f) < 1e-6f);
    CHECK(std::abs(o.d[1].y) < 1e-6f);
    CHECK(o.d[0] == glm::vec3(0.0f));
    CHECK(o.d[3] == glm::vec3(0.0f));                                                     // (no box: an upper arm)
    CHECK(std::abs(glm::length(o.d[9]) - 0.12f) < 1e-6f);
    CHECK(o.d[10] == glm::vec3(0.0f));                                                    // (not measured)
}

TEST_CASE("ragdoll: a limp trunk that stands is leant sideways, one that lies or still falls is left alone", "[ragdoll]") {
    using namespace vibe::ragdoll;
    const glm::vec3 right(1, 0, 0);
    // upright on folded legs, at rest: sideways, level, the way it already leans - or the side given
    const glm::vec3 a = limp_topple(glm::vec3(0.1f, 0.9f, -0.3f), right, 0.2f, 0.1f, 1.0f, false);
    CHECK(a.x > 0.5f);
    CHECK(a.y == 0.0f);
    CHECK(std::abs(a.z) < 1e-4f);
    CHECK(limp_topple(glm::vec3(-0.1f, 0.9f, -0.3f), right, 0.2f, 0.1f, 1.0f, true).x < 0.0f);
    CHECK(limp_topple(glm::vec3(0.0f, 1.0f, 0.0f), right, 0.2f, 0.1f, 1.0f, true).x > 0.0f);
    CHECK(limp_topple(glm::vec3(0.0f, 1.0f, 0.0f), right, 0.2f, 0.1f, 1.0f, false).x < 0.0f);
    // lying (the trunk under 25 degrees, the hips low), still falling, or just handed over: nothing
    CHECK(glm::length(limp_topple(glm::vec3(0.0f, 0.4f, -0.9f), right, 0.2f, 0.1f, 1.0f, true)) == 0.0f);
    CHECK(glm::length(limp_topple(glm::vec3(0.0f, 1.0f, 0.0f), right, 0.2f, 5.0f, 1.0f, true)) == 0.0f);
    CHECK(glm::length(limp_topple(glm::vec3(0.0f, 1.0f, 0.0f), right, 0.2f, 0.1f, 0.1f, true)) == 0.0f);
    // no step where it begins: next to nothing just over the angle
    CHECK(glm::length(limp_topple(glm::vec3(0.0f, 0.43f, -0.9028f), right, 0.2f, 0.1f, 1.0f, true)) < 0.1f);
    // kneeling, bent far forward: the trunk nearly level, the hips half a metre up - pulled as well
    CHECK(glm::length(limp_topple(glm::vec3(0.0f, 0.3f, -0.95f), right, 0.55f, 0.1f, 1.0f, true)) > 0.9f);
    // the pelvis on its side under an upright trunk: still a level push across the trunk
    const glm::vec3 b = limp_topple(glm::vec3(0.0f, 0.9f, -0.3f), glm::vec3(0.0f, 1.0f, 0.0f), 0.2f, 0.1f, 1.0f, true);
    CHECK(glm::length(b) > 0.5f);
    CHECK(b.y == 0.0f);
}

TEST_CASE("ragdoll: the pull on a trunk that stands grows with the time it has stood", "[ragdoll]") {
    using namespace vibe::ragdoll;
    CHECK(limp_pull(0.0f) == kLimpWeight);
    CHECK(limp_pull(0.5f) > limp_pull(0.1f));
    CHECK(limp_pull(5.0f) == limp_pull(1.0f));
    CHECK(limp_pull(1.0f) <= 3.0f * kLimpWeight);
}
