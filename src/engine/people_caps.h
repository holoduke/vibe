// PEOPLE'S CAPSULES (2026-12-07, the owner: "the lighting on the people is not nice ... lots of patches ...
// missing shadows"). Every person near the camera is, for the light, a set of kCaps capsules round the bones
// of this frame's pose (hips, belly, chest, shoulders, neck, head, the arms, hands, legs and feet). What they
// keep from a point - the shade between an arm and the chest, under the chin, between the legs, a hand on a
// counter, a body on the floor and on the person beside - is worked out in closed form in the lighting pass
// (shaders/people_caps.glsl), the same every frame and smooth: no rays, no noise, no cells, for everybody in
// the list - not only the few in the ray-traced scene.
// (Before: a person's shade came from two fixed rays 35 cm long against the ray-traced copy of the nearest ten
//  bodies - a hit or a miss each, so a body was three tones in patches with hard edges that moved with the
//  pose; everybody further down the list had none.)
//
// The rule is here, in C++, to be tested (tests/test_people_caps.cpp, tag [peoplecaps]); KEEP IN STEP with
// shaders/people_caps.glsl. Filled each frame by vk_engine/people/people_caps.cpp into the scene block
// (scene_ubo.h people_caps, people_cbound).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

#include <glm/glm.hpp>

namespace vibe::people_caps {

constexpr int kCaps = 18;          // capsules a person
constexpr int kPeople = 12;        // people in the scene block, nearest the camera first
constexpr float kRange = 30.0f;    // m from the eye: further off a person has no capsules (the shade is sub-pixel)

// The joints a person's capsules are made from: the posed head of each bone named (HeadTop: the head bone's tail).
enum Joint : int {
    Hips, Spine, Spine2, Neck, Head, HeadTop,
    LArm, LFore, LHand, LFinger, RArm, RFore, RHand, RFinger,
    LUpLeg, LLeg, LFoot, LToe, RUpLeg, RLeg, RFoot, RToe, kJoints
};
inline constexpr std::string_view kJointBone[kJoints] = {
    "Hips", "Spine", "Spine2", "Neck", "Head", "Head",
    "LeftArm", "LeftForeArm", "LeftHand", "LeftHandMiddle1", "RightArm", "RightForeArm", "RightHand", "RightHandMiddle1",
    "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase", "RightUpLeg", "RightLeg", "RightFoot", "RightToeBase"
};

struct Capsule { glm::vec3 a{0.0f}, b{0.0f}; float r = 0.0f; };

// How much stouter than the soldier's a build's trunk and limbs are (state/people.h kPeopleBuilds: 0 the soldier,
// 1 slim, 2 heavy, 3 a woman, 4 slender, 5 curvy, 6 an average man; from 7 the MetaHumans: each its own, measured by the
// cook - engine/mh_people.h Rig::girth, set in g_mh_girth when the cast loads; 0 = not loaded).
constexpr int kMhGirths = 64;      // (mhp::kMaxIds: player_body.cpp holds the two together with a static_assert; 48 until 2026-12-10, agent cast3. It was 32 while the cast grew to 41: init_people wrote past the table)
inline float g_mh_girth[kMhGirths] = {};
inline float girth(int build) {
    static constexpr float k[7] = { 1.0f, 0.90f, 1.22f, 0.93f, 0.87f, 1.0f, 0.97f };
    if (build >= 7 && build < 7 + kMhGirths) return g_mh_girth[build - 7] > 0.0f ? g_mh_girth[build - 7] : 0.95f;
    return build >= 0 && build < 7 ? k[build] : 1.0f;
}

// The capsules of one pose (joints in any one space; radii in metres of that space, x g = girth(build)). Sizes
// of an adult's body measured round: trunk 0.10 - 0.12 m, upper arm 0.042, forearm 0.033, thigh 0.068, shin 0.045.
// Each lies INSIDE the drawn skin (a capsule poking out of its own surface would shade it).
inline std::array<Capsule, kCaps> capsules(const std::array<glm::vec3, kJoints>& j, float g = 1.0f) {
    std::array<Capsule, kCaps> c{};
    auto at = [&](int i, glm::vec3 a, glm::vec3 b, float r) { c[size_t(i)] = { a, b, r * g }; };
    const glm::vec3 up = j[Neck] - j[Spine2];
    at(0, j[LUpLeg], j[RUpLeg], 0.092f);                                                 // the hips
    at(1, j[Spine], j[Spine2], 0.105f);                                                  // the belly
    at(2, j[Spine2], j[Neck] - up * 0.25f, 0.110f);                                      // the chest
    at(3, glm::mix(j[LArm], j[Spine2], 0.25f) - up * 0.15f,
          glm::mix(j[RArm], j[Spine2], 0.25f) - up * 0.15f, 0.072f);                      // the shoulders, across
    at(4, j[Neck], glm::mix(j[Neck], j[Head], 0.8f), 0.048f);                             // the neck
    at(5, glm::mix(j[Head], j[HeadTop], 0.38f), glm::mix(j[Head], j[HeadTop], 0.70f), 0.082f);   // the head
    at(6, j[LArm], j[LFore], 0.042f);  at(7, j[RArm], j[RFore], 0.042f);                 // upper arms
    at(8, j[LFore], j[LHand], 0.033f); at(9, j[RFore], j[RHand], 0.033f);                // forearms
    at(10, j[LHand], j[LHand] + (j[LFinger] - j[LHand]) * 1.6f, 0.026f);                  // hands
    at(11, j[RHand], j[RHand] + (j[RFinger] - j[RHand]) * 1.6f, 0.026f);
    at(12, j[LUpLeg], j[LLeg], 0.066f); at(13, j[RUpLeg], j[RLeg], 0.066f);              // thighs
    at(14, j[LLeg], j[LFoot], 0.045f);  at(15, j[RLeg], j[RFoot], 0.045f);               // shins
    at(16, j[LFoot], j[LToe], 0.034f);  at(17, j[RFoot], j[RToe], 0.034f);               // feet
    return c;
}

// The share of the light from the hemisphere over (p, n) that a capsule keeps off, 0..1 (cosine-weighted: what
// the ambient light loses). The capsule counts as the sphere of its radius at its point nearest p + n r, in
// closed form for a sphere partly under the horizon (the standard result for a sphere seen from a plane). A
// point inside a capsule counts as on its surface.
inline float occlusion(glm::vec3 p, glm::vec3 n, const Capsule& k) {
    const glm::vec3 ba = k.b - k.a;
    const float t = std::clamp(glm::dot(p + n * k.r - k.a, ba) / std::max(glm::dot(ba, ba), 1e-8f), 0.0f, 1.0f);
    const glm::vec3 di = k.a + ba * t - p;
    const float l = std::max(glm::length(di), 1e-5f);
    const float nl = glm::dot(n, di) / l;
    const float h = std::max(l / k.r, 1.002f), h2 = h * h;
    const float k2 = 1.0f - h2 * nl * nl;
    float res = std::max(nl, 0.0f) / h2;
    if (k2 > 0.001f) {
        const float s = std::clamp(-nl * std::sqrt((h2 - 1.0f) / std::max(1.0f - nl * nl, 1e-6f)), -1.0f, 1.0f);
        res = nl * std::acos(s) - std::sqrt(k2 * (h2 - 1.0f));
        res = res / h2 + std::atan(std::sqrt(k2 / (h2 - 1.0f)));
        res /= 3.14159265f;
    }
    return std::clamp(res, 0.0f, 1.0f);
}

// What is left of the ambient light at (p, n) with a set of capsules about: the product of what each lets
// through, the shade's strength `k` (1 = as the closed form says), never under `floor`.
inline float ambient_left(glm::vec3 p, glm::vec3 n, const Capsule* caps, int count, float k = 1.0f, float floor = 0.25f) {
    float v = 1.0f;
    for (int i = 0; i < count; ++i) v *= 1.0f - k * occlusion(p, n, caps[i]);
    return std::max(v, floor);
}

// A LAMP'S SHADOW FROM PEOPLE (2026-12-07, round two: "missing shadows" at the party at night - a lamp's shadow ray
// sees only the ten traced bodies). The share of a light's cone (half-angle `cone`, radians, toward unit `ld`) that one
// capsule covers, seen from p, within `reach` metres along the ray: the capsule counts as the sphere at its point
// nearest the ray; two discs on the sky, the usual overlap ramp, times the sphere's size against the cone's. 0 when p
// is on that capsule (its own limb: N.L does that) or the capsule is behind.
inline float cone_occlusion(glm::vec3 p, glm::vec3 ld, float reach, const Capsule& k, float cone) {
    const glm::vec3 d2 = k.b - k.a, w0 = p - k.a;
    const float e = std::max(glm::dot(d2, d2), 1e-8f), bb = glm::dot(ld, d2), c = glm::dot(ld, w0), f = glm::dot(d2, w0);
    const float den = e - bb * bb;
    float s = den > 1e-8f ? std::clamp((bb * f - c * e) / den, 0.0f, reach) : 0.0f;
    float t = (bb * s + f) / e;
    if (t < 0.0f) { t = 0.0f; s = std::clamp(-c, 0.0f, reach); }
    else if (t > 1.0f) { t = 1.0f; s = std::clamp(bb - c, 0.0f, reach); }
    (void)s;
    const glm::vec3 w = k.a + d2 * t - p;
    const float l = glm::length(w);
    if (l < k.r * 1.15f) return 0.0f;
    const float along = glm::dot(w, ld);
    if (along <= 0.0f) return 0.0f;
    const float ts = std::asin(std::clamp(k.r / l, 0.0f, 1.0f));
    const float al = std::acos(std::clamp(along / l, -1.0f, 1.0f));
    float o = std::clamp((ts + cone - al) / (2.0f * std::min(ts, cone)), 0.0f, 1.0f) * std::min(1.0f, (ts * ts) / (cone * cone));
    const float x = std::clamp((along - reach * 0.6f) / (reach * 0.4f), 0.0f, 1.0f);
    return o * (1.0f - x * x * (3.0f - 2.0f * x));
}

// What is left of a lamp's light at p (toward ld, `dist` metres off) with a set of capsules about (shaders: 0.9 a capsule).
inline float light_left(glm::vec3 p, glm::vec3 ld, float dist, float cone, const Capsule* caps, int count, float k = 0.9f) {
    const float reach = std::min(dist - 0.05f, 3.0f);
    if (reach <= 0.05f) return 1.0f;
    float v = 1.0f;
    for (int i = 0; i < count; ++i) v *= 1.0f - k * cone_occlusion(p, ld, reach, caps[i], cone);
    return v;
}

} // namespace vibe::people_caps
