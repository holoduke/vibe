// A build's limbs fitted to what the clip touches (engine/build_fit.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/build_fit.h"
#include "engine/fp_body.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <vector>

using namespace vibe;
using Catch::Matchers::WithinAbs;

namespace {
// A leg bent at the knee: 0 hip, 1 knee (forward), 2 ankle, 3 toe.
struct Leg {
    std::vector<glm::mat3> R = std::vector<glm::mat3>(4, glm::mat3(1.0f));
    std::vector<glm::vec3> P{ { 0.0f, 0.9f, 0.0f }, { 0.0f, 0.5f, -0.15f }, { 0.0f, 0.08f, 0.0f }, { 0.0f, 0.02f, -0.14f } };
    build_fit::Limb l{ 0, 1, 2 };
    std::vector<int> below{ 3 };
};
}  // namespace

TEST_CASE("build fit: the ankle reaches the target, the bones keep their lengths", "[buildfit]") {
    Leg g;
    const float l1 = glm::distance(g.P[0], g.P[1]), l2 = glm::distance(g.P[1], g.P[2]);
    const glm::vec3 toe_off = g.P[3] - g.P[2];
    const glm::vec3 t(0.0f, 0.12f, 0.02f);
    build_fit::reach(g.R, g.P, g.l, t, 1.0f, g.below);
    CHECK_THAT(glm::distance(g.P[2], t), WithinAbs(0.0, 1e-4));
    CHECK_THAT(glm::distance(g.P[0], g.P[1]), WithinAbs(l1, 1e-4));
    CHECK_THAT(glm::distance(g.P[1], g.P[2]), WithinAbs(l2, 1e-4));
    CHECK(g.P[1].z < -0.05f);                                            // (the knee stays forward)
    CHECK_THAT(glm::distance(g.P[3] - g.P[2], toe_off), WithinAbs(0.0, 1e-5));      // (the toe goes with the ankle)
    // the rotations carry the rest bones onto the new ones (rest: straight down from the hip, as the joints were turned from)
}

TEST_CASE("build fit: the turns follow the bones", "[buildfit]") {
    Leg g;
    const glm::vec3 up0 = g.P[1] - g.P[0], lo0 = g.P[2] - g.P[1];
    build_fit::reach(g.R, g.P, g.l, glm::vec3(0.0f, 0.15f, 0.0f), 1.0f, g.below);
    // (R was identity: the old bone turned by the new R lies along the new bone)
    CHECK_THAT(glm::distance(glm::normalize(g.R[0] * up0), glm::normalize(g.P[1] - g.P[0])), WithinAbs(0.0, 1e-4));
    CHECK_THAT(glm::distance(glm::normalize(g.R[1] * lo0), glm::normalize(g.P[2] - g.P[1])), WithinAbs(0.0, 1e-4));
    CHECK(g.R[2] == glm::mat3(1.0f));                                    // (the foot keeps its turn)
}

TEST_CASE("build fit: weight, reach and nothing to do", "[buildfit]") {
    Leg g;
    const glm::vec3 c0 = g.P[2];
    CHECK(build_fit::reach(g.R, g.P, g.l, glm::vec3(0.0f, 0.2f, 0.0f), 0.0f, g.below) == 0.0f);
    CHECK(g.P[2] == c0);
    build_fit::reach(g.R, g.P, g.l, glm::vec3(0.0f, 0.18f, 0.0f), 0.5f, g.below);
    CHECK_THAT(g.P[2].y, WithinAbs(0.13, 1e-3));                         // (half way)
    Leg f;
    build_fit::reach(f.R, f.P, f.l, glm::vec3(0.0f, -2.0f, 0.0f), 1.0f, f.below);      // (out of reach: as far as the leg goes)
    CHECK(f.P[2].y > -0.1f);
    CHECK_THAT(glm::distance(f.P[0], f.P[1]) + glm::distance(f.P[1], f.P[2]), WithinAbs(glm::distance(f.P[0], f.P[2]), 2e-3));
}

TEST_CASE("build fit: the foot's target", "[buildfit]") {
    // the clip's ankle 2 cm over the soldier's rest; the build's rest ankle is 10 cm up, its posed ankle at 9 cm
    const glm::vec3 t = build_fit::foot_target(glm::vec3(0.1f, 0.09f, 0.3f), 0.10f, 0.098f, 0.078f);
    CHECK_THAT(t.y, WithinAbs(0.12, 1e-5));
    CHECK(t.x == 0.1f);
    CHECK(t.z == 0.3f);
    CHECK_THAT(build_fit::foot_target(glm::vec3(0.0f), 0.5f, 0.0f, 0.0f).y, WithinAbs(0.08, 1e-6));      // (at most 8 cm)
}

TEST_CASE("build fit: seated - the drawn hips on the seat, the drawn ankle on the floor", "[buildfit]") {
    // the clip's hips on a seat 0.55 m up (model space, the floor at 0); the build's own hips came out 8 cm lower, and the
    // body is drawn at 0.9 of its size about the origin
    const glm::vec3 clip_hips(0.02f, 0.55f, 0.08f), build_hips(0.02f, 0.47f, 0.08f);
    const float drawn = 0.9f;
    const glm::vec3 d = build_fit::seat_shift(clip_hips, build_hips, drawn, 1.0f);
    CHECK_THAT(glm::distance((build_hips + d) * drawn, clip_hips), WithinAbs(0.0, 1e-5));
    CHECK(build_fit::seat_shift(clip_hips, build_hips, drawn, 0.0f) == glm::vec3(0.0f));      // (standing: nothing)
    CHECK_THAT(build_fit::seat_shift(clip_hips, build_hips, 1.0f, 1.0f).y, WithinAbs(0.08, 1e-6));      // (drawn as made: the hip height difference only)
    // the clip's ankle on a ring 0.25 m over the soldier's rest ankle; the build's rest ankle 0.10 m up: drawn, its ankle
    // is on the ring at its own (drawn) height
    const glm::vec3 t = build_fit::foot_target(glm::vec3(0.0f, 0.50f, 0.0f), 0.10f, 0.33f, 0.08f, 0.08f, drawn, 1.0f);
    CHECK_THAT(t.y * drawn, WithinAbs(0.25 + 0.10 * 0.9, 1e-5));
    // (seated the leg may move by up to 25 cm; standing by 8)
    CHECK_THAT(build_fit::foot_target(glm::vec3(0.0f, 1.0f, 0.0f), 0.0f, 0.0f, 0.0f, 0.08f, 1.0f, 1.0f).y, WithinAbs(0.75, 1e-6));
}

// (2026-12-09: a hand on a weapon's grip was turned and moved off it by the joint ranges, the pose's last step)
TEST_CASE("build fit: a held hand goes back to its grip after a later step moved it - wrist, turn, fingers", "[buildfit]") {
    // an arm: 0 shoulder, 1 elbow, 2 wrist, 3 a knuckle, 4 a finger tip
    std::vector<glm::mat3> R(5, glm::mat3(1.0f));
    std::vector<glm::vec3> P{ { 0.2f, 1.4f, 0.0f }, { 0.25f, 1.15f, -0.05f }, { 0.2f, 1.2f, -0.3f }, { 0.2f, 1.2f, -0.39f }, { 0.2f, 1.2f, -0.46f } };
    const build_fit::Limb arm{ 0, 1, 2 };
    const std::vector<int> below{ 3, 4 };
    const std::vector<glm::mat3> R0 = R;
    const std::vector<glm::vec3> P0 = P;
    // a later step: the wrist carried 4 cm off, the hand (and its fingers, rigidly) turned 35 degrees about a slanted line
    const glm::mat3 T = glm::mat3_cast(glm::angleAxis(glm::radians(35.0f), glm::normalize(glm::vec3(0.3f, 1.0f, -0.2f))));
    const glm::vec3 off(0.03f, -0.02f, 0.015f);
    for (int j = 2; j < 5; ++j) { R[size_t(j)] = T * R[size_t(j)]; P[size_t(j)] = P0[2] + off + T * (P0[size_t(j)] - P0[2]); }
    const float fore = glm::distance(P[2], P[1]);
    const float moved = build_fit::hold(R, P, arm, P0[2], R0[2], 1.0f, below);
    CHECK_THAT(moved, WithinAbs(glm::length(off), 1e-3));
    for (int j = 2; j < 5; ++j) {
        INFO("joint " << j);
        CHECK(glm::distance(P[size_t(j)], P0[size_t(j)]) < 1e-4f);                      // (the wrist on its grip, the fingers where they closed)
        for (int c = 0; c < 3; ++c) CHECK(glm::distance(R[size_t(j)][c], R0[size_t(j)][c]) < 1e-4f);
    }
    CHECK_THAT(glm::distance(P[1], P[0]), WithinAbs(glm::distance(P0[1], P0[0]), 1e-4));   // (the bones keep their lengths)
    CHECK_THAT(glm::distance(P[2], P[1]), WithinAbs(fore, 1e-4));
    // not held: nothing; half held: half way back
    std::vector<glm::mat3> R2 = R0; std::vector<glm::vec3> P2 = P0;
    for (int j = 2; j < 5; ++j) { R2[size_t(j)] = T * R2[size_t(j)]; P2[size_t(j)] = P0[2] + off + T * (P0[size_t(j)] - P0[2]); }
    const std::vector<glm::vec3> Pm = P2;
    CHECK(build_fit::hold(R2, P2, arm, P0[2], R0[2], 0.0f, below) == 0.0f);
    CHECK(P2[4] == Pm[4]);
    build_fit::hold(R2, P2, arm, P0[2], R0[2], 0.5f, below);
    CHECK_THAT(glm::distance(P2[2], P0[2]), WithinAbs(0.5 * glm::length(off), 1e-3));
}

TEST_CASE("build fit: a held hand beyond a shorter arm is reached with the collarbone's help", "[buildfit]") {
    // 0 collarbone root, 1 shoulder, 2 elbow, 3 wrist, 4 a finger; the arm 0.54 m, the grip 0.60 m from the shoulder
    std::vector<glm::mat3> R(5, glm::mat3(1.0f));
    std::vector<glm::vec3> P{ { 0.02f, 1.42f, 0.0f }, { 0.18f, 1.40f, 0.0f }, { 0.20f, 1.12f, 0.0f }, { 0.22f, 0.86f, -0.02f }, { 0.22f, 0.78f, -0.03f } };
    const glm::vec3 grip(-0.02f, 1.10f, -0.48f);
    build_fit::Limbs L;
    L.arms[0] = { 1, 2, 3 };
    const std::vector<int> below{ 4 }, below_clav{ 1, 2, 3, 4 };
    L.below[2] = below;
    L.clav[0] = 0; L.below_clav[0] = below_clav;
    const float arm = glm::distance(P[1], P[2]) + glm::distance(P[2], P[3]);
    REQUIRE(glm::distance(P[1], grip) > arm + 0.05f);
    std::vector<glm::mat3> R1 = R; std::vector<glm::vec3> P1 = P;
    build_fit::reach(R1, P1, L.arms[0], grip, 1.0f, below);
    const float short_alone = glm::distance(P1[3], grip);
    CHECK(build_fit::clav_reach(R, P, L, 0, grip) > 0.02f);
    build_fit::reach(R, P, L.arms[0], grip, 1.0f, below);
    INFO("the arm alone stops " << short_alone << " m short, with the collarbone " << glm::distance(P[3], grip) << " m");
    CHECK(short_alone > 0.05f);
    CHECK(glm::distance(P[3], grip) < 0.015f);
    CHECK_THAT(glm::distance(P[1], P[0]), WithinAbs(0.16f, 2e-3));              // (the collarbone keeps its length)
    // within reach: the collarbone is left alone
    std::vector<glm::mat3> R2(5, glm::mat3(1.0f)); std::vector<glm::vec3> P2{ { 0.02f, 1.42f, 0.0f }, { 0.18f, 1.40f, 0.0f }, { 0.20f, 1.12f, 0.0f }, { 0.22f, 0.86f, -0.02f }, { 0.22f, 0.78f, -0.03f } };
    CHECK(build_fit::clav_reach(R2, P2, L, 0, glm::vec3(0.1f, 1.1f, -0.35f)) == 0.0f);
}

// THE SHOULDER NOT DOWN TO A LOW GRIP (2026-12-10, agent "shoulder"; the owner: "The shoulders of that soldier are way too
// low ... there is floating"): at the low ready the grip is under the shoulder - the collarbone goes forward toward it, its
// elevation kept over Limbs::clav_floor (anim/shoulder_girdle.h); without the floor it swung the shoulder joint down.
TEST_CASE("build fit: the collarbone reaches a low grip forward, never down past its floor", "[buildfit][girdle]") {
    // 0 collarbone root, 1 shoulder, 2 elbow, 3 wrist, 4 a finger; the grip low and ahead, 0.62 m from the shoulder (arm 0.54)
    const std::vector<glm::vec3> P0{ { 0.02f, 1.42f, 0.0f }, { 0.18f, 1.42f, 0.0f }, { 0.20f, 1.14f, 0.0f }, { 0.22f, 0.88f, -0.02f }, { 0.22f, 0.80f, -0.03f } };
    const glm::vec3 grip(0.02f, 0.95f, -0.40f);
    build_fit::Limbs L;
    L.arms[0] = { 1, 2, 3 };
    const std::vector<int> below{ 4 }, below_clav{ 1, 2, 3, 4 };
    L.below[2] = below;
    L.clav[0] = 0; L.below_clav[0] = below_clav;
    REQUIRE(glm::distance(P0[1], grip) > 0.56f);
    const float e0 = anim::girdle::elevation(P0[1] - P0[0]);
    auto drop_deg = [&](const std::vector<glm::vec3>& P) { return glm::degrees(e0 - anim::girdle::elevation(P[1] - P[0])); };
    // before (no floor): straight toward the grip - down
    std::vector<glm::mat3> R1(5, glm::mat3(1.0f)); std::vector<glm::vec3> P1 = P0;
    CHECK(build_fit::clav_reach(R1, P1, L, 0, grip) > 0.02f);
    const float before = drop_deg(P1);
    // with the floor: forward, at most kMaxDrop down
    L.clav_floor[0] = e0 - anim::girdle::kMaxDrop;
    std::vector<glm::mat3> R2(5, glm::mat3(1.0f)); std::vector<glm::vec3> P2 = P0;
    CHECK(build_fit::clav_reach(R2, P2, L, 0, grip) > 0.01f);
    const float after = drop_deg(P2);
    INFO("collarbone drop: straight " << before << " deg, with the floor " << after << " deg; shoulder joint forward " << (P0[1].z - P2[1].z) << " m");
    CHECK(before > 10.0f);
    CHECK(after < glm::degrees(anim::girdle::kMaxDrop) + 0.05f);
    CHECK(P2[1].z < P0[1].z - 0.01f);
    CHECK_THAT(glm::distance(P2[1], P2[0]), WithinAbs(0.16f, 2e-3));
}

// THE SUPPORT FINGERS AS DRAWN (2026-12-10, agent "grip4"): a build's own finger closed on the fore-end by the animator's
// rule - one curl until the tip or a joint touches; one pushed into the gun opened until it is on it.
TEST_CASE("build fit: a finger is closed onto a cylinder, and opened out of it", "[buildfit][grip]") {
    // 0 hand, 1 knuckle, 2 middle, 3 last joint; straight along +x; bends about -z (toward -y, the palm's side)
    std::vector<glm::mat3> R(4, glm::mat3(1.0f));
    std::vector<glm::vec3> g{ { -0.01f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.04f, 0.0f, 0.0f }, { 0.065f, 0.0f, 0.0f } };
    std::vector<glm::vec3> P = g;
    const std::vector<int> parent{ -1, 0, 1, 2 };
    const int fingers[4][3] = { { 1, 2, 3 }, { -1, -1, -1 }, { -1, -1, -1 }, { -1, -1, -1 } };
    const glm::vec3 tip[4] = { { 0.02f, 0.0f, 0.0f }, {}, {}, {} };
    build_fit::Wrap wr;
    wr.cyl.p = glm::vec3(0.05f, -0.045f, 0.0f); wr.cyl.d = glm::vec3(0.0f, 0.0f, 1.0f); wr.cyl.touch = 0.025f;
    wr.share = glm::vec3(1.1f, 1.0f, 0.5f); wr.w = 1.0f;
    auto points = [&] {
        std::vector<glm::vec3> q{ P[2], P[3], P[3] + R[3] * tip[0], 0.5f * (P[1] + P[2]), 0.5f * (P[2] + P[3]) };
        return q;
    };
    auto nearest = [&] { float m = 1e9f; for (const glm::vec3& q : points()) m = std::min(m, wr.cyl.off(q)); return m; };
    REQUIRE(nearest() > wr.cyl.touch + 0.01f);                  // (straight, it stands off)
    const float t1 = build_fit::wrap_fingers(R, P, g, parent, fingers, tip, glm::vec3(0.0f, 0.0f, -1.0f), wr);
    CHECK(t1 > 0.1f);
    CHECK(nearest() > wr.cyl.touch - 0.0055f);                  // closed onto it ... (a bone's middle may dip in by its sag: anim/finger_wrap.h close, 5 mm)
    CHECK(nearest() < wr.cyl.touch + 0.004f);                   // ... touching
    CHECK_THAT(glm::distance(P[2], P[1]), WithinAbs(0.04f, 1e-4f));      // (the bones keep their lengths)
    // pushed in: every joint bent another 0.4 rad (as a longer finger carried by the canonical turns would be)
    for (int j = 1; j <= 3; ++j) {
        const glm::mat3 U = glm::mat3_cast(glm::angleAxis(0.4f, glm::normalize(R[size_t(j)] * glm::vec3(0.0f, 0.0f, -1.0f))));
        for (int k = j; k <= 3; ++k) { R[size_t(k)] = U * R[size_t(k)]; if (k > j) P[size_t(k)] = P[size_t(j)] + U * (P[size_t(k)] - P[size_t(j)]); }
    }
    REQUIRE(nearest() < wr.cyl.touch - 0.004f);
    build_fit::wrap_fingers(R, P, g, parent, fingers, tip, glm::vec3(0.0f, 0.0f, -1.0f), wr);
    CHECK(nearest() > wr.cyl.touch - 0.004f);                   // opened out of it, onto it
    CHECK(nearest() < wr.cyl.touch + 0.006f);
}

// THE SLEEVE IN THE OWN VIEW (2026-12-10, agent "grip4"): the cuff measured on the mesh, the forearm's rows thinned about its line.
TEST_CASE("build fit: a forearm's cuff is measured near the wrist and thinned about the forearm's line", "[buildfit]") {
    std::vector<glm::vec3> pos;
    std::vector<uint8_t> bone;
    const glm::vec3 elbow(0.0f), wrist(0.0f, 0.0f, -0.25f);
    for (int i = 0; i < 64; ++i) {
        const float a = 6.2831853f * float(i) / 64.0f;
        pos.emplace_back(0.045f * std::cos(a), 0.045f * std::sin(a), -0.25f * 0.8f); bone.push_back(7);      // (the cuff: near the wrist)
        pos.emplace_back(0.070f * std::cos(a), 0.070f * std::sin(a), -0.25f * 0.3f); bone.push_back(7);      // (near the elbow: not counted)
        pos.emplace_back(0.090f * std::cos(a), 0.090f * std::sin(a), -0.25f * 0.8f); bone.push_back(8);      // (another bone: not counted)
    }
    CHECK_THAT(build_fit::cuff_radius(pos, bone, 7, elbow, wrist), WithinAbs(0.045f, 0.001f));
    CHECK(build_fit::cuff_radius(pos, bone, 3, elbow, wrist) == 0.0f);
    // a row (rest -> model: here a shift) thinned by half about the line through (0, 1, 0) along z
    glm::vec4 row[3] = { { 1, 0, 0, 0.5f }, { 0, 1, 0, 1.0f }, { 0, 0, 1, 0.0f } };
    build_fit::thin_row(row, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), 0.5f);
    auto apply = [&](glm::vec3 v) { return glm::vec3(glm::dot(glm::vec3(row[0]), v) + row[0].w, glm::dot(glm::vec3(row[1]), v) + row[1].w, glm::dot(glm::vec3(row[2]), v) + row[2].w); };
    const glm::vec3 on = apply(glm::vec3(-0.5f, 0.0f, 0.3f)), out = apply(glm::vec3(-0.5f + 0.04f, 0.02f, -0.1f));
    CHECK_THAT(glm::distance(on, glm::vec3(0.0f, 1.0f, 0.3f)), WithinAbs(0.0f, 1e-5f));      // (on the line: stays)
    CHECK_THAT(glm::distance(out, glm::vec3(0.02f, 1.01f, -0.1f)), WithinAbs(0.0f, 1e-5f));  // (off it: half as far, along it unchanged)
}

// THE ELBOW WHERE THE FOREARM LINES UP WITH THE HELD HAND (2026-12-10, agent "guns2"; the owner: "The wrist for the machine gun
// is still wrong. Too much bent"): the arm is turned about its shoulder-wrist line - the wrist stays, the bones keep their
// lengths, the hand is not touched - until the forearm is as nearly along the hand as the elbow's circle allows, no higher
// than its top.
TEST_CASE("build fit: the elbow goes round to put the forearm in line with a held hand", "[buildfit][grip]") {
    // 0 shoulder, 1 elbow (down and out), 2 wrist in front; the hand points forward and up - the forearm should come from below
    std::vector<glm::mat3> R(3, glm::mat3(1.0f));
    std::vector<glm::vec3> P{ { 0.0f, 1.40f, 0.0f }, { 0.22f, 1.22f, -0.10f }, { 0.05f, 1.25f, -0.36f } };
    const build_fit::Limb arm{ 0, 1, 2 };
    const glm::vec3 hand = glm::normalize(glm::vec3(0.0f, 0.5f, -1.0f));
    auto bend = [&] { return glm::degrees(std::acos(glm::clamp(glm::dot(glm::normalize(P[2] - P[1]), hand), -1.0f, 1.0f))); };
    const float before = bend(), l1 = glm::distance(P[0], P[1]), l2 = glm::distance(P[1], P[2]);
    const glm::vec3 wrist = P[2];
    // (the palm faces in and up: a right arm with the elbow down and out holds that within its forearm's range)
    const build_fit::ArmFrame fr{ hand, glm::normalize(glm::vec3(-1.0f, 0.3f, 0.0f)), 1.0f, glm::mat3(1.0f), glm::vec3(0.0f, -1.0f, 0.0f) };
    const float turned = build_fit::inline_elbow(R, P, arm, fr, 0.0f, 1.0f);
    INFO("the wrist's bend " << before << " -> " << bend() << " degrees, the arm turned " << glm::degrees(turned));
    CHECK(std::abs(turned) > 0.1f);
    CHECK(bend() < before - 5.0f);
    CHECK(glm::distance(P[2], wrist) < 1e-5f);
    CHECK_THAT(glm::distance(P[0], P[1]), WithinAbs(l1, 1e-4));
    CHECK_THAT(glm::distance(P[1], P[2]), WithinAbs(l2, 1e-4));
    CHECK(P[1].y <= P[0].y + 1e-3f);                                     // (never over the shoulder)
    // the turn is the bones': the upper arm's turn takes the old elbow direction onto the new one
    CHECK(glm::distance(R[0] * (glm::vec3(0.22f, 1.22f, -0.10f) - P[0]), P[1] - P[0]) < 1e-4f);
    // no weight, no turn
    std::vector<glm::vec3> P2 = P;
    CHECK(build_fit::inline_elbow(R, P2, arm, fr, 0.0f, 0.0f) == 0.0f);
    // the arm it chose is one a person has, and the bones are turned about themselves as that arm has them: the elbow a hinge
    // (the forearm bone, half the hand's turn taken off, has no turn about itself against the upper arm's)
    const anim::swivel::ArmTwist t = anim::swivel::arm_twist(P[0], P[1], P[2], fr.hand_n, 1.0f, glm::mat3(1.0f), fr.a0);
    INFO("pronation " << t.pron << ", upper arm twist " << t.upper << " degrees");
    CHECK(t.pron > anim::swivel::kPronMin); CHECK(t.pron < anim::swivel::kPronMax);
    CHECK(std::abs(t.upper) < anim::swivel::kUpperTwistMax);
    const glm::vec3 a0 = fr.a0, f0 = glm::normalize(glm::vec3(0.0f, -1.0f, 0.0f));
    CHECK(build_fit::settle_arm(R, P, arm, a0, f0, 1.0f) >= 0.0f);
    CHECK(glm::distance(R[0] * a0, glm::normalize(P[1] - P[0])) < 1e-3f);          // (each bone still points down its own line)
    CHECK(glm::distance(R[1] * f0, glm::normalize(P[2] - P[1])) < 1e-3f);
    // (the upper arm's hinge plane holds the forearm: its flex direction, rest -z, turned with it, lies in the arm's plane)
    const glm::vec3 hinge = glm::normalize(glm::cross(P[1] - P[0], P[2] - P[1]));
    CHECK(std::abs(glm::dot(R[0] * glm::vec3(0.0f, 0.0f, -1.0f), hinge)) < 1e-3f);
}

// The two angles themselves: palm up with the elbow bent forward is a forearm turned right over (supination, about -90);
// palm down the other way; palm in, thumb up, is the neutral.
TEST_CASE("arm twist: pronation is 0 thumb up, negative palm up, positive palm down", "[buildfit][grip]") {
    using anim::swivel::arm_twist;
    const glm::vec3 s(0.2f, 1.4f, 0.0f), e(0.2f, 1.1f, 0.0f), w(0.2f, 1.1f, -0.27f);      // (a right arm, the elbow bent 90 degrees forward)
    const glm::vec3 a0(0.0f, -1.0f, 0.0f);
    CHECK_THAT(arm_twist(s, e, w, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0f, glm::mat3(1.0f), a0).pron, WithinAbs(0.0f, 1.0));
    CHECK_THAT(arm_twist(s, e, w, glm::vec3(0.0f, 1.0f, 0.0f), 1.0f, glm::mat3(1.0f), a0).pron, WithinAbs(-90.0f, 1.0));
    CHECK_THAT(arm_twist(s, e, w, glm::vec3(0.0f, -1.0f, 0.0f), 1.0f, glm::mat3(1.0f), a0).pron, WithinAbs(90.0f, 1.0));
    // (the left arm mirrored: the same)
    const glm::vec3 sl(-0.2f, 1.4f, 0.0f), el(-0.2f, 1.1f, 0.0f), wl(-0.2f, 1.1f, -0.27f);
    CHECK_THAT(arm_twist(sl, el, wl, glm::vec3(1.0f, 0.0f, 0.0f), -1.0f, glm::mat3(1.0f), a0).pron, WithinAbs(0.0f, 1.0));
    CHECK_THAT(arm_twist(sl, el, wl, glm::vec3(0.0f, 1.0f, 0.0f), -1.0f, glm::mat3(1.0f), a0).pron, WithinAbs(-90.0f, 1.0));
    // (the elbow bent straight forward from a hanging upper arm: no twist of the upper arm; bent across the body: turned in)
    CHECK_THAT(arm_twist(s, e, w, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0f, glm::mat3(1.0f), a0).upper, WithinAbs(0.0f, 1.0));
    CHECK(std::abs(arm_twist(s, e, e + glm::vec3(-0.27f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), 1.0f, glm::mat3(1.0f), a0).upper) > 80.0f);

}

// WHICH BODY OF THE PLAYER IS DRAWN (engine/fp_body.h; 2026-12-10, agent "guns2"): the body made for his own eyes (sleeves
// ending short of the wrists) only when the camera is his eyes and nothing draws him as an avatar - third person, a talk's
// film camera while the game is in first person, another player, an NPC all get the full body.
TEST_CASE("the player's own-eyes body is drawn for his own eyes only", "[buildfit][fpbody]") {
    using vibe::fpbody::use_own_eyes_body;
    CHECK(use_own_eyes_body(true, false, true, false, false));
    CHECK_FALSE(use_own_eyes_body(true, true, true, false, false));       // drawn as an avatar (third person, a talk's camera)
    CHECK_FALSE(use_own_eyes_body(false, false, true, false, false));     // not his own eyes
    CHECK_FALSE(use_own_eyes_body(false, true, true, false, false));
    CHECK_FALSE(use_own_eyes_body(true, false, false, false, false));     // no such mesh
    CHECK_FALSE(use_own_eyes_body(true, false, true, true, false));       // another outfit than the one it was made of
    CHECK_FALSE(use_own_eyes_body(true, false, true, false, true));       // VIBE_NO_FP_BODY
    using vibe::fpbody::body_hidden_by_camera;
    CHECK(body_hidden_by_camera(0.30f, false));                            // play: a wall pulled the camera in to the head
    CHECK_FALSE(body_hidden_by_camera(0.30f, true));                       // a talk: close behind the shoulder, the body is there
    CHECK(body_hidden_by_camera(0.15f, true));                             // in his head
    CHECK_FALSE(body_hidden_by_camera(0.60f, false));
}
