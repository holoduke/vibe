#pragma once
// WHAT STOPS A FALLING BOMB besides the physics (2026-12-04, the owner: "a missile can go through the roof in
// the hangar"). Header only, no engine types; tests/test_blast_solids.cpp, tag [blast].
//
// The cause: a bomb (the airstrike's, a patrol aircraft's: fx.cpp tick_fx) explodes where the physics' ray
// meets something or where it reaches the ground. The streamed places (the airfield; the same holds for the
// quarry, Shoreside and the works depot) are no bodies of the physics - their colliders are boxes for a walker
// and a car only - so the ray went through the hangar's arched roof (8 m at the eaves, 19 m at the crown, no
// box at all) and the bomb burst on the hangar's floor. Here a place hands over the triangles of its building
// shells (roofs, cladding, walls) while its model is in; the bomb's step is tested against them.
//
// Kept small: per owner its triangles and their bounding box, triangles in 16 m columns of the ground plan
// (a bomb's step is a few metres: one or two columns).
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vibe::blast_solids {

constexpr float kCol = 16.0f;

struct Owner {
    std::vector<glm::vec3> tri;                                        // three corners a triangle (world)
    std::unordered_map<uint64_t, std::vector<uint32_t>> cols;          // column -> triangles that reach into it
    glm::vec3 lo{1e30f}, hi{-1e30f};
};

inline std::unordered_map<int, Owner>& owners() { static std::unordered_map<int, Owner> o; return o; }
inline uint64_t col_key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }

// Adds triangles (three corners each) to owner `who`.
inline void add(int who, const glm::vec3* corners, size_t n_corners) {
    Owner& O = owners()[who];
    for (size_t i = 0; i + 2 < n_corners; i += 3) {
        const glm::vec3 a = corners[i], b = corners[i + 1], c = corners[i + 2];
        const glm::vec3 lo = glm::min(a, glm::min(b, c)), hi = glm::max(a, glm::max(b, c));
        if (!std::isfinite(lo.x + lo.y + lo.z + hi.x + hi.y + hi.z)) continue;
        const uint32_t t = uint32_t(O.tri.size() / 3);
        O.tri.push_back(a); O.tri.push_back(b); O.tri.push_back(c);
        O.lo = glm::min(O.lo, lo); O.hi = glm::max(O.hi, hi);
        for (int cx = int(std::floor(lo.x / kCol)); cx <= int(std::floor(hi.x / kCol)); ++cx)
            for (int cz = int(std::floor(lo.z / kCol)); cz <= int(std::floor(hi.z / kCol)); ++cz) O.cols[col_key(cx, cz)].push_back(t);
    }
}
inline void remove(int who) { owners().erase(who); }
inline size_t triangles(int who) { auto it = owners().find(who); return it == owners().end() ? 0 : it->second.tri.size() / 3; }

// Segment a -> b against one triangle, both sides: the share of the way (0..1) or a negative number.
inline float seg_tri(glm::vec3 a, glm::vec3 d, glm::vec3 p0, glm::vec3 p1, glm::vec3 p2) {
    const glm::vec3 e1 = p1 - p0, e2 = p2 - p0, h = glm::cross(d, e2);
    const float det = glm::dot(e1, h);
    if (std::abs(det) < 1e-12f) return -1.0f;
    const float inv = 1.0f / det;
    const glm::vec3 s = a - p0;
    const float u = glm::dot(s, h) * inv;
    if (u < 0.0f || u > 1.0f) return -1.0f;
    const glm::vec3 q = glm::cross(s, e1);
    const float v = glm::dot(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return -1.0f;
    const float t = glm::dot(e2, q) * inv;
    return (t >= 0.0f && t <= 1.0f) ? t : -1.0f;
}

// The first shell the way a -> b meets: true, `at` where and `n` its face (toward a).
inline bool hit(glm::vec3 a, glm::vec3 b, glm::vec3& at, glm::vec3* n = nullptr) {
    const glm::vec3 d = b - a;
    const glm::vec3 lo = glm::min(a, b), hi = glm::max(a, b);
    float best = 2.0f; glm::vec3 bn(0.0f, 1.0f, 0.0f);
    for (auto& kv : owners()) {
        const Owner& O = kv.second;
        if (O.tri.empty() || hi.x < O.lo.x || lo.x > O.hi.x || hi.y < O.lo.y || lo.y > O.hi.y || hi.z < O.lo.z || lo.z > O.hi.z) continue;
        const int cx0 = int(std::floor(lo.x / kCol)), cx1 = int(std::floor(hi.x / kCol));
        const int cz0 = int(std::floor(lo.z / kCol)), cz1 = int(std::floor(hi.z / kCol));
        if ((cx1 - cx0 + 1) * (cz1 - cz0 + 1) > 64) {      // (a long way: every triangle once)
            for (size_t t = 0; t + 2 < O.tri.size(); t += 3) {
                const float s = seg_tri(a, d, O.tri[t], O.tri[t + 1], O.tri[t + 2]);
                if (s >= 0.0f && s < best) { best = s; bn = glm::cross(O.tri[t + 1] - O.tri[t], O.tri[t + 2] - O.tri[t]); }
            }
            continue;
        }
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int cz = cz0; cz <= cz1; ++cz) {
                const auto it = O.cols.find(col_key(cx, cz));
                if (it == O.cols.end()) continue;
                for (uint32_t t : it->second) {
                    const glm::vec3& p0 = O.tri[size_t(t) * 3];
                    const float s = seg_tri(a, d, p0, O.tri[size_t(t) * 3 + 1], O.tri[size_t(t) * 3 + 2]);
                    if (s >= 0.0f && s < best) { best = s; bn = glm::cross(O.tri[size_t(t) * 3 + 1] - p0, O.tri[size_t(t) * 3 + 2] - p0); }
                }
            }
    }
    if (best > 1.0f) return false;
    at = a + d * best;
    if (n) {
        const float l = glm::length(bn);
        glm::vec3 nn = l > 1e-12f ? bn / l : glm::vec3(0.0f, 1.0f, 0.0f);
        if (glm::dot(nn, d) > 0.0f) nn = -nn;
        *n = nn;
    }
    return true;
}

// Owners.
constexpr int kAirfield = 1;

}  // namespace vibe::blast_solids
