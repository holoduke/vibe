#pragma once
// PAVEMENTS ALONG A ROAD (2026-12-11, agent "junctions"; the owner at the tower: "add pavements at both sides of the
// road"). A road whose rule in the level's road file says `walk <m>` (assets/world/home.signs, engine/road_signs.h
// RoadRule::walk) gets a raised footway each side: a kerb kKerbH high standing kKerbIn inside the asphalt's edge, the
// footway `walk` metres wide behind it. At the road's MOUTH on its main road (a kSideMouth record: engine/highway.h)
// the kerb follows the mouth's rounded corner (the record's radius) and runs on along the main road's edge for
// kRunOn metres; across the side road, kCrossU metres past the corner, a pedestrian crossing: the kerb DROPPED to
// kDropH over kDropLen metres each side, with kDropRamp of slope either way. Where the road ends (a gate) the footway
// ends kEndTrim short of it.
// This is the plan (no engine types: tests/test_road_decks.cpp [walk]); vk_engine/places/bridges.cpp road_walks lays
// it as kerb and paving at the ground's heights.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::road_walk {

constexpr float kKerbH = 0.12f, kKerbIn = 0.20f;
constexpr float kRunOn = 6.0f;          // along the main road past the corner
constexpr float kCrossU = 2.5f;         // the crossing's middle: this far up the side road from where the corner ends
constexpr float kDropLen = 3.0f, kDropRamp = 1.0f, kDropH = 0.02f;
constexpr float kEndTrim = 1.0f;
constexpr float kStep = 1.0f;

// One kerb line on the plan, in order; per point how far its kerb is dropped (0 full height .. 1 dropped).
struct Kerb { std::vector<glm::vec2> p; std::vector<float> drop; };

// The mouth the road leaves its main road by (a kSideMouth record): J on the main road's centre line, the way out w
// (unit), the side road's and the main road's asphalt half widths, the corners' radius. on = false: no mouth.
struct Mouth { bool on = false; glm::vec2 j{0.0f}, w{1.0f, 0.0f}; float half = 3.0f, main_half = 5.5f, r = 4.0f; };

// The two kerb lines of a road: `road` its centre line on the plan from its mouth end to its far end, `half` its
// asphalt's half width. Side +1 is the left of the road's way (from the mouth on), -1 the right.
inline std::vector<Kerb> kerbs(const std::vector<glm::vec2>& road, float half, const Mouth& M) {
    std::vector<Kerb> out;
    if (road.size() < 2) return out;
    std::vector<float> run(road.size(), 0.0f);
    for (size_t i = 1; i < road.size(); ++i) run[i] = run[i - 1] + glm::distance(road[i], road[i - 1]);
    const float total = run.back();
    auto at = [&](float s, glm::vec2& p, glm::vec2& t) {
        const size_t i = size_t(std::clamp<long>(long(std::upper_bound(run.begin(), run.end(), s) - run.begin()) - 1, 0, long(road.size()) - 2));
        const float f = run[i + 1] > run[i] ? std::clamp((s - run[i]) / (run[i + 1] - run[i]), 0.0f, 1.0f) : 0.0f;
        p = glm::mix(road[i], road[i + 1], f);
        t = glm::normalize(road[i + 1] - road[i]);
    };
    const float off = half - kKerbIn;
    const glm::vec2 n(-M.w.y, M.w.x);
    auto frame = [&](float u, float v) { return M.j + M.w * u + n * v; };
    const float u_corner = M.main_half + M.r;                 // where the corner ends on the side road (u)
    const float u_cross = u_corner + kCrossU;
    auto drop_at = [&](float u) {
        const float d = std::abs(u - u_cross) - 0.5f * kDropLen;
        return d <= 0.0f ? 1.0f : (std::max)(0.0f, 1.0f - d / kDropRamp);
    };
    for (float sd : { 1.0f, -1.0f }) {
        Kerb K;
        float s0 = 0.0f;
        if (M.on) {
            // along the main road's edge, toward the corner
            const float vc = sd * (M.half + M.r);
            for (float e = kRunOn; e > 0.0f; e -= kStep) { K.p.push_back(frame(M.main_half - kKerbIn, vc + sd * e)); K.drop.push_back(0.0f); }
            // the corner: a quarter circle about (u_corner, vc), radius r + kerb in
            const float R = M.r + kKerbIn;
            constexpr int kN = 8;
            for (int k = 0; k <= kN; ++k) {
                const float a = 1.5707963f * float(k) / float(kN);
                K.p.push_back(frame(u_corner - R * std::cos(a), vc - sd * R * std::sin(a)));
                K.drop.push_back(0.0f);
            }
            // the side road from the corner on: its own metres from its first point (which lies 7 m - J's u - before)
            s0 = (std::max)(0.0f, u_corner - glm::dot(road[0] - M.j, M.w)) + kStep;
        }
        for (float s = s0; s <= total - kEndTrim; s += kStep) {
            glm::vec2 p, t;
            at(s, p, t);
            const glm::vec2 nl(-t.y, t.x);
            K.p.push_back(p + nl * (sd * off));
            K.drop.push_back(M.on ? drop_at(glm::dot(p - M.j, M.w)) : 0.0f);
        }
        if (K.p.size() >= 2) out.push_back(std::move(K));
    }
    return out;
}

}  // namespace vibe::road_walk
