// THE AI RACERS' PHYSICS (2026-12-06; game/race.h has the drivers): each one is a cage car (engine/cage_car.h -
// the driven car's own physics, not a rail) in a small world of its own:
//
//   HeightGrid    the ground as a lattice of heights read between its samples (the driven car's patch is the same
//                 thing: jeep.cpp patch_rows, 2 m cells) - filled once for the track's box from whatever the game
//                 calls the ground;
//   Solid         another car as a box that moves: the cage's points that are in it are pushed out of it, to where
//                 the box will be at the END of the step (a car ahead that drives on is no wall);
//   CarWorld      the two together, as the cage car's World.
//
// No renderer, no Jolt. tests/test_minigame.cpp ([minigame][race]) races four cars with it.
#pragma once

#include "engine/cage_car.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::game::race {

struct HeightGrid {
    glm::vec2 org{0.0f};
    float cell = 2.0f;
    int   nx = 0, nz = 0;
    std::vector<float> h;
    bool ok() const { return nx > 1 && nz > 1 && h.size() == size_t(nx) * size_t(nz); }
    template <class F> void fill(glm::vec2 lo, glm::vec2 hi, float c, F&& height) {
        org = lo; cell = c;
        nx = int(std::ceil((hi.x - lo.x) / c)) + 1; nz = int(std::ceil((hi.y - lo.y) / c)) + 1;
        h.resize(size_t(nx) * size_t(nz));
        for (int j = 0; j < nz; ++j) for (int i = 0; i < nx; ++i) h[size_t(j) * size_t(nx) + size_t(i)] = height(lo.x + float(i) * c, lo.y + float(j) * c);
    }
    bool inside(float x, float z) const { return x >= org.x && z >= org.y && x <= org.x + float(nx - 1) * cell && z <= org.y + float(nz - 1) * cell; }
    float at(float x, float z) const {
        const float fx = std::clamp((x - org.x) / cell, 0.0f, float(nx - 1) - 1e-3f), fz = std::clamp((z - org.y) / cell, 0.0f, float(nz - 1) - 1e-3f);
        const int i = int(fx), j = int(fz);
        const float u = fx - float(i), v = fz - float(j);
        const float* r0 = &h[size_t(j) * size_t(nx) + size_t(i)];
        const float* r1 = r0 + nx;
        return (r0[0] * (1.0f - u) + r0[1] * u) * (1.0f - v) + (r1[0] * (1.0f - u) + r1[1] * u) * v;
    }
    glm::vec3 normal(float x, float z) const {
        const float e = 0.5f * cell;
        return glm::normalize(glm::vec3(at(x - e, z) - at(x + e, z), 2.0f * e, at(x, z - e) - at(x, z + e)));
    }
};

// Another car: its frame, its box in that frame (from the sill up to the roof), how it moves, its number.
struct Solid {
    glm::mat4 body{1.0f};
    glm::vec3 lo{-0.9f, 0.2f, -2.2f}, hi{0.9f, 1.5f, 2.2f};
    glm::vec3 vel{0.0f};
    uint32_t  key = 0;
};

// The cage's points that are inside another car's box: each is a contact with the box's nearest side face (or its
// roof), the face moved on by where that car goes in `dt`.
inline void car_contacts(const cage_car::Car& car, const Solid* solids, size_t n, float dt, std::vector<cage_car::Contact>& out) {
    if (!n) return;
    const glm::vec3 c = car.com();
    std::vector<glm::vec3> pts;
    for (size_t k = 0; k < n; ++k) {
        const Solid& S = solids[k];
        const glm::vec3 mid = glm::vec3(S.body * glm::vec4(0.5f * (S.lo + S.hi), 1.0f));
        if (glm::distance(mid, c) > 7.5f) continue;
        if (pts.empty()) pts = car.contact_points_world();
        const glm::mat3 R(S.body);
        const glm::mat3 Rt = glm::transpose(R);
        const glm::vec3 o(S.body[3]);
        const float skin = 0.22f;      // (found a hand ahead: the plane is there before the point is in it)
        for (const glm::vec3& p : pts) {
            const glm::vec3 l = Rt * (p - o);
            if (l.x < S.lo.x - skin || l.x > S.hi.x + skin || l.z < S.lo.z - skin || l.z > S.hi.z + skin || l.y < S.lo.y - 0.25f || l.y > S.hi.y + skin) continue;
            // the nearest way out: a side, an end, or up through the roof
            float best = l.x - S.lo.x; glm::vec3 nl(-1.0f, 0.0f, 0.0f); glm::vec3 ql(S.lo.x, l.y, l.z);
            if (S.hi.x - l.x < best) { best = S.hi.x - l.x; nl = glm::vec3(1.0f, 0.0f, 0.0f); ql = glm::vec3(S.hi.x, l.y, l.z); }
            if (l.z - S.lo.z < best) { best = l.z - S.lo.z; nl = glm::vec3(0.0f, 0.0f, -1.0f); ql = glm::vec3(l.x, l.y, S.lo.z); }
            if (S.hi.z - l.z < best) { best = S.hi.z - l.z; nl = glm::vec3(0.0f, 0.0f, 1.0f); ql = glm::vec3(l.x, l.y, S.hi.z); }
            if (l.y > S.hi.y - 0.25f && S.hi.y - l.y < best * 0.5f) { best = S.hi.y - l.y; nl = glm::vec3(0.0f, 1.0f, 0.0f); ql = glm::vec3(l.x, S.hi.y, l.z); }
            cage_car::Contact ct;
            ct.p = p; ct.q = o + R * ql + S.vel * dt; ct.n = R * nl;
            ct.friction = 0.2f; ct.other = S.key + 1u; ct.ground = false; ct.depth = best;
            out.push_back(ct);
        }
    }
}

// The cage car's world: the grid's ground and the other cars.
struct CarWorld : cage_car::World {
    const HeightGrid* G = nullptr;
    const Solid* solids = nullptr;
    size_t n_solids = 0;
    float dt = 1.0f / 120.0f;
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.nodes_world()) {
            const float g = G->at(x.x, x.z);
            if (x.y < g + 0.03f) { cage_car::Contact c; c.p = x; c.q = glm::vec3(x.x, g, x.z); c.n = G->normal(x.x, x.z); c.friction = 0.6f; c.depth = g - x.y; out.push_back(c); }
        }
        car_contacts(car, solids, n_solids, dt, out);
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) override {
        if (from.y < G->at(from.x, from.z)) return false;
        float prev = 0.0f;
        for (float u = 0.08f; u <= len + 0.08f; u += 0.08f) {
            const float uu = std::min(u, len);
            const glm::vec3 p = from + dir * uu;
            if (p.y <= G->at(p.x, p.z)) {
                float a = prev, b = uu;
                for (int k = 0; k < 10; ++k) { const float m = 0.5f * (a + b); const glm::vec3 q = from + dir * m; (q.y <= G->at(q.x, q.z) ? b : a) = m; }
                t = b; const glm::vec3 q = from + dir * t; n = G->normal(q.x, q.z);
                return true;
            }
            prev = uu;
            if (uu >= len) break;
        }
        return false;
    }
};

// Two cars' outlines on the ground plan (a car's frame, half its width, the box's two ends along it): how far apart
// (under 0: in each other).
inline float plan_gap(const glm::mat4& a, glm::vec3 alo, glm::vec3 ahi, const glm::mat4& b, glm::vec3 blo, glm::vec3 bhi) {
    struct B2 { glm::vec2 c, ax, az; float hx, hz; };
    auto mk = [](const glm::mat4& m, glm::vec3 lo, glm::vec3 hi) {
        B2 o;
        const glm::vec3 c(m * glm::vec4(0.5f * (lo.x + hi.x), 0.0f, 0.5f * (lo.z + hi.z), 1.0f));
        o.c = glm::vec2(c.x, c.z);
        o.ax = glm::vec2(m[0].x, m[0].z); o.az = glm::vec2(m[2].x, m[2].z);
        o.ax = glm::dot(o.ax, o.ax) > 1e-6f ? glm::normalize(o.ax) : glm::vec2(1.0f, 0.0f);
        o.az = glm::dot(o.az, o.az) > 1e-6f ? glm::normalize(o.az) : glm::vec2(0.0f, 1.0f);
        o.hx = 0.5f * (hi.x - lo.x); o.hz = 0.5f * (hi.z - lo.z);
        return o;
    };
    const B2 A = mk(a, alo, ahi), B = mk(b, blo, bhi);
    float best = -1e9f;
    const glm::vec2 d = B.c - A.c;
    for (const glm::vec2& axis : { A.ax, A.az, B.ax, B.az }) {
        const float ra = A.hx * std::abs(glm::dot(A.ax, axis)) + A.hz * std::abs(glm::dot(A.az, axis));
        const float rb = B.hx * std::abs(glm::dot(B.ax, axis)) + B.hz * std::abs(glm::dot(B.az, axis));
        best = std::max(best, std::abs(glm::dot(d, axis)) - ra - rb);
    }
    return best;
}

}  // namespace vibe::game::race
