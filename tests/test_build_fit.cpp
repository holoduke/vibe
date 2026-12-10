// A build's limbs fitted to what the clip touches (engine/build_fit.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/build_fit.h"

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
    CHECK(nearest() > wr.cyl.touch - 0.004f);                   // closed onto it ...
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
