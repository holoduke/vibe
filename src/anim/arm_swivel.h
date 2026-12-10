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

// AN ARM A PERSON HAS (2026-12-10, agent "guns2"; the owner, on the support arm: "weirdly twisted, like an impossible rotation of
// the arm"). Putting the elbow where the forearm lines up with the hand looked at the wrist's bend alone: with the palm up
// under a fore-end and the elbow out at the side the forearm had to be turned past what a forearm turns. Two more angles,
// from the joints' places and the palm's normal alone (no bone rolls: the bones are then SET from them, build_fit.h
// settle_arm):
//   pronation   the palm's turn about the forearm from the neutral (palm toward the body's middle with the arm hanging,
//               thumb up with the elbow bent forward): + pronated (palm down / back), - supinated (palm up). A forearm
//               does about -85 .. +80.
//   upper twist the upper arm's turn about itself that puts the elbow's hinge in the arm's plane, against where the chest
//               would carry it (`chest`: the chest's model rotation from rest; a0: the upper arm's direction at rest). A
//               shoulder does about +-75 of it.
// A straight arm has no plane: both go to 0 as it straightens (`bent`: 0 straight .. 1).
struct ArmTwist { float pron = 0.0f, upper = 0.0f, bent = 0.0f; };
inline ArmTwist arm_twist(glm::vec3 s, glm::vec3 e, glm::vec3 w, glm::vec3 palm_n, float side, const glm::mat3& chest, glm::vec3 a0) {
    ArmTwist t;
    glm::vec3 a = e - s, f = w - e;
    if (glm::dot(a, a) < 1e-10f || glm::dot(f, f) < 1e-10f) return t;
    a = glm::normalize(a); f = glm::normalize(f);
    const glm::vec3 c = glm::cross(a, f);
    const float cl = glm::length(c);
    t.bent = std::clamp((cl - 0.08f) / 0.22f, 0.0f, 1.0f);
    if (cl < 1e-4f) return t;
    const glm::vec3 h = c / cl, nf = glm::cross(h, f), m = -side * h;
    glm::vec3 p = palm_n - f * glm::dot(palm_n, f);
    if (glm::dot(p, p) > 1e-8f) t.pron = glm::degrees(std::atan2(glm::dot(p, -nf), glm::dot(p, m))) * t.bent;
    if (glm::dot(a0, a0) > 1e-10f) {
        a0 = glm::normalize(a0);
        glm::vec3 r0 = glm::vec3(0.0f, 0.0f, -1.0f) - a0 * (-a0.z);
        if (glm::dot(r0, r0) > 1e-8f) {
            r0 = glm::normalize(r0);
            // (the chest carries the arm to its direction by the smallest turn: where the hinge would then bend)
            const glm::vec3 ac = glm::normalize(chest * a0), rc = chest * r0;
            const glm::vec3 ax = glm::cross(ac, a);
            const float sl = glm::length(ax), cs = glm::dot(ac, a);
            glm::vec3 n0 = rc;
            if (sl > 1e-6f) {
                const glm::vec3 k = ax / sl;
                n0 = rc * cs + glm::cross(k, rc) * sl + k * (glm::dot(k, rc) * (1.0f - cs));
            }
            const glm::vec3 n = glm::cross(h, a);
            t.upper = glm::degrees(std::atan2(glm::dot(glm::cross(n0, n), a), glm::dot(n0, n))) * t.bent;
        }
    }
    return t;
}
constexpr float kPronMin = -85.0f, kPronMax = 80.0f, kUpperTwistMax = 75.0f;
constexpr float kTwistEase = 10.0f;      // (degrees inside those ranges where a choice begins to be pushed back: nobody holds a thing at the end of a joint's range)

// The elbow's place round the shoulder-wrist line (a unit pole, as inline_pole) for a held hand: the forearm as nearly
// along the hand's long axis `hand_a` as an arm allows - its pronation (the palm's normal `hand_n`) and the upper arm's
// twist inside a person's ranges, the elbow at or under `elbow_top`, and of equals the one nearest `pole`. The whole
// circle is tried (48 places, then refined): a cost that is smooth in everything, so the choice moves smoothly.
inline glm::vec3 arm_pole(glm::vec3 shoulder, glm::vec3 wrist, float l1, float l2, glm::vec3 hand_a, glm::vec3 hand_n, float side,
                          const glm::mat3& chest, glm::vec3 a0, glm::vec3 pole, float elbow_top, int N = 48, bool refine = true) {
    glm::vec3 d = wrist - shoulder;
    float dist = glm::length(d);
    if (dist < 1e-4f || l1 < 1e-5f || l2 < 1e-5f) return pole;
    const glm::vec3 u = d / dist;
    dist = std::clamp(dist, std::abs(l1 - l2) + 0.01f, (l1 + l2) * 0.998f);
    const float ca = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
    const glm::vec3 C = shoulder + u * (l1 * ca);
    const float r = l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca));
    glm::vec3 e1 = pole - u * glm::dot(pole, u);
    if (glm::dot(e1, e1) < 1e-8f || glm::dot(hand_a, hand_a) < 1e-8f) return pole;
    e1 = glm::normalize(e1);
    const glm::vec3 e2 = glm::cross(u, e1);
    const glm::vec3 w_at = shoulder + u * dist;
    hand_a = glm::normalize(hand_a);
    auto cost = [&](float ang) {
        const glm::vec3 e = C + (e1 * std::cos(ang) + e2 * std::sin(ang)) * r;
        const float bend = glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(w_at - e), hand_a), -1.0f, 1.0f)));
        const ArmTwist t = arm_twist(shoulder, e, w_at, hand_n, side, chest, a0);
        const float pe = std::max({ 0.0f, t.pron - (kPronMax - kTwistEase), (kPronMin + kTwistEase) - t.pron }), ue = std::max(0.0f, std::abs(t.upper) - (kUpperTwistMax - kTwistEase));
        const float over = std::max(0.0f, e.y - elbow_top) * 100.0f;      // (cm over the top)
        return bend * bend + 6.0f * pe * pe + 6.0f * ue * ue + 30.0f * over * over + 0.004f * glm::degrees(ang) * glm::degrees(ang);
    };
    const float step = 6.2831853f / float(N);
    float best = 0.0f, bc = cost(0.0f);
    for (int i = 1; i < N; ++i) {
        const float ang = -3.14159265f + step * float(i);
        const float c = cost(ang);
        if (c < bc) { bc = c; best = ang; }
    }
    float lo = best - step, hi = best + step;
    for (int i = 0; refine && i < 14; ++i) {
        const float m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
        if (cost(m1) < cost(m2)) hi = m2; else lo = m1;
    }
    const float ang = refine ? 0.5f * (lo + hi) : best;
    return e1 * std::cos(ang) + e2 * std::sin(ang);
}

}  // namespace vibe::anim::swivel
