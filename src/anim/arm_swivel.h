#pragma once
// THE SUPPORT ARM IN LINE WITH ITS HAND (2026-12-10, agent "grip5"; the owner, on the hero's own view after grip4: "The hand
// is good, but the wrist is bent way too much. Lower arm is too high"; docs/ARCHITECTURE.md "The support wrist straight").
// A two-bone arm whose wrist is placed has one free choice left: where its elbow goes round the line from the shoulder to
// the wrist (the swivel). A fixed pole ("the elbow down and out") made the support forearm rise steeply into the hand while
// the hand, on the fore-end, points across and a little down: the wrist bent 63 degrees. Here the elbow is turned round
// that line toward the side that puts the forearm in line with the hand (the elbow opposite the way the hand leans off the
// shoulder-wrist line), but never higher than `elbow_top` (model y): the forearm comes in flatter and from the side, not
// from above. Continuous in everything (no samples): the swivel is found by halving between the given pole and the aligned
// one. No engine, no skeleton: tests/anim/test_animator.cpp "[wrist]".
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::anim::swivel {

// The bend of a wrist (degrees): the angle between the forearm (elbow -> wrist) and the hand (wrist -> middle knuckle),
// less `rest` (the skeleton's own at rest, so a straight wrist reads 0).
inline float wrist_bend_deg(glm::vec3 elbow, glm::vec3 wrist, glm::vec3 knuckle, float rest = 0.0f) {
    const glm::vec3 f = wrist - elbow, h = knuckle - wrist;
    if (glm::dot(f, f) < 1e-12f || glm::dot(h, h) < 1e-12f) return 0.0f;
    const float c = std::clamp(glm::dot(glm::normalize(f), glm::normalize(h)), -1.0f, 1.0f);
    return std::max(0.0f, glm::degrees(std::acos(c)) - rest);
}

// The pole (model space, for a two-bone fit that bends its middle joint toward the pole across the shoulder-wrist line)
// that puts the elbow where the forearm is most nearly along `hand` (the hand's long axis, wrist -> knuckles), going round
// from `pole` (the usual elbow side) no further than keeps the elbow at or under `elbow_top`. l1, l2: upper arm, forearm.
inline glm::vec3 inline_pole(glm::vec3 shoulder, glm::vec3 wrist, float l1, float l2, glm::vec3 hand, glm::vec3 pole, float elbow_top) {
    glm::vec3 d = wrist - shoulder;
    float dist = glm::length(d);
    if (dist < 1e-4f || l1 < 1e-5f || l2 < 1e-5f) return pole;
    const glm::vec3 u = d / dist;
    dist = std::clamp(dist, std::abs(l1 - l2) + 0.01f, (l1 + l2) * 0.998f);
    const float ca = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
    const glm::vec3 C = shoulder + u * (l1 * ca);
    const float r = l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca));
    glm::vec3 e1 = pole - u * glm::dot(pole, u);
    if (glm::dot(e1, e1) < 1e-8f) return pole;
    e1 = glm::normalize(e1);
    const glm::vec3 e2 = glm::cross(u, e1);
    // the aligned side: the elbow away from where the hand leans off the line (then the forearm leans as the hand does)
    const glm::vec3 lean = hand - u * glm::dot(hand, u);
    const float ll = glm::length(lean);
    if (ll < 1e-4f) return pole;
    const glm::vec3 t = -lean / ll;
    float target = std::atan2(glm::dot(t, e2), glm::dot(t, e1));
    target *= std::clamp((ll - 0.05f) / 0.15f, 0.0f, 1.0f);                  // (a hand nearly on the line: hardly any turn - no flip)
    auto height = [&](float a) { return C.y + r * (std::cos(a) * e1.y + std::sin(a) * e2.y); };
    float a = target;
    if (height(target) > elbow_top) {
        if (height(0.0f) > elbow_top) return e1;                              // (the usual side is already too high: kept)
        float lo = 0.0f, hi = target;                                        // (the furthest turn toward `target` under the top)
        for (int i = 0; i < 16; ++i) {
            const float m = 0.5f * (lo + hi);
            (height(m) > elbow_top ? hi : lo) = m;
        }
        a = lo;
    }
    return std::cos(a) * e1 + std::sin(a) * e2;
}

}  // namespace vibe::anim::swivel
