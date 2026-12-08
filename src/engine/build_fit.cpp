// A build's limbs fitted to what the clip touches (build_fit.h).
#include "engine/build_fit.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::build_fit {

namespace {
glm::mat3 arc(glm::vec3 from, glm::vec3 to) {          // (the smallest turn taking one direction onto the other)
    const float a = glm::length(from), b = glm::length(to);
    if (a < 1e-7f || b < 1e-7f) return glm::mat3(1.0f);
    from /= a; to /= b;
    const float c = glm::dot(from, to);
    if (c > 0.999999f) return glm::mat3(1.0f);
    if (c < -0.999999f) {                               // (a half turn about any line across)
        glm::vec3 ax = glm::cross(from, glm::vec3(1.0f, 0.0f, 0.0f));
        if (glm::dot(ax, ax) < 1e-6f) ax = glm::cross(from, glm::vec3(0.0f, 1.0f, 0.0f));
        return glm::mat3_cast(glm::angleAxis(3.14159265f, glm::normalize(ax)));
    }
    return glm::mat3_cast(glm::angleAxis(std::acos(std::clamp(c, -1.0f, 1.0f)), glm::normalize(glm::cross(from, to))));
}
}  // namespace

float reach(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& l, glm::vec3 target, float w, std::span<const int> below) {
    const int n = int(std::min(R.size(), P.size()));
    if (w <= 0.0f || l.root < 0 || l.mid < 0 || l.end < 0 || l.root >= n || l.mid >= n || l.end >= n) return 0.0f;
    const glm::vec3 a = P[size_t(l.root)], b = P[size_t(l.mid)], c = P[size_t(l.end)];
    const glm::vec3 t = glm::mix(c, target, std::min(w, 1.0f));
    const float l1 = glm::length(b - a), l2 = glm::length(c - b);
    if (l1 < 1e-5f || l2 < 1e-5f || glm::distance(t, c) < 1e-5f) return 0.0f;
    glm::vec3 to = t - a;
    float d = glm::length(to);
    if (d < 1e-5f) return 0.0f;
    const glm::vec3 dir = to / d;
    d = std::clamp(d, std::fabs(l1 - l2) + 1e-4f, (l1 + l2) * 0.9995f);
    // (the bend's side: where the middle joint is now, across the new line; a straight limb keeps the old plane's)
    glm::vec3 side = (b - a) - dir * glm::dot(b - a, dir);
    if (glm::dot(side, side) < 1e-10f) {
        side = glm::cross(glm::cross(c - a, b - a), dir);
        if (glm::dot(side, side) < 1e-10f) return 0.0f;
    }
    side = glm::normalize(side);
    const float ca = std::clamp((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f);
    const glm::vec3 b2 = a + dir * (l1 * ca) + side * (l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca)));
    const glm::vec3 c2 = a + dir * d;
    R[size_t(l.root)] = arc(b - a, b2 - a) * R[size_t(l.root)];
    R[size_t(l.mid)] = arc(c - b, c2 - b2) * R[size_t(l.mid)];
    P[size_t(l.mid)] = b2;
    P[size_t(l.end)] = c2;
    const glm::vec3 moved = c2 - c;
    for (int j : below) if (j >= 0 && j < n) P[size_t(j)] += moved;
    return glm::length(moved);
}

float fit_pose(std::span<glm::mat3> R, std::span<glm::vec3> Pb, std::span<const glm::vec3> P, std::span<const glm::vec3> rest,
               std::span<const glm::vec3> g, const Limbs& L, const float hand_w[2]) {
    const int n = int(std::min({ R.size(), Pb.size(), P.size(), rest.size(), g.size() }));
    float most = 0.0f;
    for (int s = 0; s < 2; ++s) {
        const int a = L.legs[s].end;
        if (a < 0 || a >= n) continue;
        const glm::vec3 t = foot_target(Pb[size_t(a)], g[size_t(a)].y, P[size_t(a)].y, rest[size_t(a)].y);
        most = std::max(most, reach(R, Pb, L.legs[s], t, 1.0f, L.below[s]));
    }
    for (int s = 0; s < 2; ++s) {
        const int h = L.arms[s].end;
        if (h < 0 || h >= n || !hand_w || hand_w[s] <= 0.0f) continue;
        most = std::max(most, reach(R, Pb, L.arms[s], P[size_t(h)], hand_w[s], L.below[2 + s]));
    }
    return most;
}

}  // namespace vibe::build_fit
