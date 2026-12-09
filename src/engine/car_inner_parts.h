#pragma once
// WHAT IS BEHIND A PIECE THAT CAME OFF (2026-12-09, the owner: "when panels of a car break off, a weird underbody becomes
// visible: square dark panels that often stick out. Not nice. The car should crumble realistically, and the chassis of
// the car is mainly the outside, not some hidden things. Maybe a few of what we also have in real life.").
//
// What was there (jeep.cpp "CAPS", 2026-11-27): one dark box behind each piece - a slab over the whole of a door, a
// plate at the bonnet's lowest height across its whole size (its front lip: the plate came out of the grille), a slab
// down the inside of a wing. Now a few of the real parts, made simply in plain dark metal (one drawn part per piece, as
// before; jeep_load turns these triangles into it):
//   front bumper   the crash beam behind it, the two crash cans / rail ends, the radiator (slats) behind those
//   rear bumper    the crash beam, the rail ends
//   bonnet         the engine block with its cam cover, the air box, the radiator at the front, the two strut towers
//                  over the front wheels, the frame rails low along the bay
//   boot lid       the boot's floor and the spare wheel lying in it
//   wings          the wheel arch's liner over the tyre, the strut and its spring
//   doors          the sill under the door and the two pillars it hung between (the cabin is the cabin: no panel)
// THE RULE (tests/test_car_damage.cpp "inner parts"): nothing outside the piece's own bounds across the car (x) and
// along it (z), nothing above its top; under a lid (bonnet, boot) everything below the lid's lowest point - so no part
// ever pokes out of the car's outline, whatever the piece's shape.
#include "engine/car_damage.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::car_inner {

struct Mesh {
    std::vector<glm::vec3> p, n;           // per vertex
    std::vector<uint32_t>  idx;
    bool empty() const { return idx.empty(); }
};

struct In {
    int       piece = 0;                   // car_damage::Piece
    glm::vec3 lo{0.0f}, hi{0.0f};          // the piece's bounds, the car's frame (x right, y up, forward -z)
    glm::vec3 wheel[4]{};                  // the wheels' middles (0 / 1 front left / right)
    float     wheel_r = 0.35f, wheel_w = 0.22f;
};

// A quad, wound to face `nrm`.
inline void quad(Mesh& m, glm::vec3 q0, glm::vec3 q1, glm::vec3 q2, glm::vec3 q3, glm::vec3 nrm) {
    if (glm::dot(glm::cross(q1 - q0, q2 - q0), nrm) < 0.0f) std::swap(q1, q3);
    const uint32_t o = uint32_t(m.p.size());
    for (const glm::vec3& q : { q0, q1, q2, q3 }) { m.p.push_back(q); m.n.push_back(nrm); }
    m.idx.insert(m.idx.end(), { o, o + 1, o + 2, o, o + 2, o + 3 });
}
// A box between two corners (nothing if it is turned inside out).
inline void box(Mesh& m, glm::vec3 a, glm::vec3 b) {
    const glm::vec3 lo = glm::min(a, b), hi = glm::max(a, b);
    if (hi.x - lo.x < 0.004f || hi.y - lo.y < 0.004f || hi.z - lo.z < 0.004f) return;
    a = lo; b = hi;
    quad(m, { a.x, a.y, a.z }, { b.x, a.y, a.z }, { b.x, b.y, a.z }, { a.x, b.y, a.z }, { 0, 0, -1 });
    quad(m, { a.x, a.y, b.z }, { a.x, b.y, b.z }, { b.x, b.y, b.z }, { b.x, a.y, b.z }, { 0, 0, 1 });
    quad(m, { a.x, a.y, a.z }, { a.x, b.y, a.z }, { a.x, b.y, b.z }, { a.x, a.y, b.z }, { -1, 0, 0 });
    quad(m, { b.x, a.y, a.z }, { b.x, a.y, b.z }, { b.x, b.y, b.z }, { b.x, b.y, a.z }, { 1, 0, 0 });
    quad(m, { a.x, a.y, a.z }, { a.x, a.y, b.z }, { b.x, a.y, b.z }, { b.x, a.y, a.z }, { 0, -1, 0 });
    quad(m, { a.x, b.y, a.z }, { b.x, b.y, a.z }, { b.x, b.y, b.z }, { a.x, b.y, b.z }, { 0, 1, 0 });
}
// An upright cylinder (axis y) - a strut, a spring, a spare wheel lying flat.
inline void cyl_y(Mesh& m, glm::vec3 base, float r, float h, int seg = 10) {
    if (r < 0.004f || h < 0.004f) return;
    const float k = 6.2831853f / float(seg);
    for (int i = 0; i < seg; ++i) {
        const float a0 = k * float(i), a1 = k * float(i + 1);
        const glm::vec3 d0(std::cos(a0), 0.0f, std::sin(a0)), d1(std::cos(a1), 0.0f, std::sin(a1));
        const glm::vec3 p0 = base + d0 * r, p1 = base + d1 * r, up(0.0f, h, 0.0f);
        quad(m, p0, p1, p1 + up, p0 + up, glm::normalize(d0 + d1));
        // (the top: a fan of quads to the middle)
        const glm::vec3 c = base + up;
        quad(m, c, p0 + up, p1 + up, c, { 0, 1, 0 });
    }
}

// A run of thin slats across x between y0 and y1 at z (a radiator's fins seen through the hole), and its frame.
inline void radiator(Mesh& m, float x0, float x1, float y0, float y1, float z0, float z1) {
    if (x1 - x0 < 0.05f || y1 - y0 < 0.05f) return;
    const float t = 0.02f;
    box(m, { x0, y0, z0 }, { x0 + t, y1, z1 }); box(m, { x1 - t, y0, z0 }, { x1, y1, z1 });       // (the side tanks)
    box(m, { x0, y1 - t, z0 }, { x1, y1, z1 }); box(m, { x0, y0, z0 }, { x1, y0 + t, z1 });       // (top and bottom)
    for (float y = y0 + 2.0f * t; y < y1 - 2.0f * t; y += 0.03f) box(m, { x0 + t, y, z0 + 0.2f * (z1 - z0) }, { x1 - t, y + 0.008f, z1 - 0.2f * (z1 - z0) });
}

// The parts behind piece `in.piece`. Empty for a piece that has none (the mirrors).
inline Mesh build(const In& in) {
    namespace cd = car_damage;
    Mesh m;
    const glm::vec3 lo = in.lo, hi = in.hi, d = hi - lo;
    if (d.x <= 0.02f || d.y <= 0.0f || d.z <= 0.02f) return m;
    const float cx = 0.5f * (lo.x + hi.x);
    auto cl = [&](float x, float a, float b) { return std::clamp(x, std::min(a, b), std::max(a, b)); };
    switch (in.piece) {
        case cd::kBumperF: case cd::kBumperR: {
            const bool front = in.piece == cd::kBumperF;
            // (the bumper's face is its outer end - the front's at lo.z, the rear's at hi.z -; the beam sits at its inner edge)
            const float inner = front ? hi.z : lo.z, s = front ? -1.0f : 1.0f;      // (s: from the inner edge out toward the face)
            const float ym = lo.y + 0.5f * d.y, bh = std::min(0.06f, 0.25f * d.y);
            const float z_beam0 = inner + s * 0.03f, z_beam1 = inner + s * std::min(0.12f, 0.6f * d.z);
            box(m, { lo.x + 0.12f, ym - bh, z_beam0 }, { hi.x - 0.12f, ym + bh, z_beam1 });
            // (the crash cans: from the beam back to the frame rails' ends, inside the body)
            const float rx = 0.34f * d.x;
            for (float sx : { -1.0f, 1.0f }) box(m, { cx + sx * rx - 0.04f, ym - 0.045f, inner - s * 0.22f }, { cx + sx * rx + 0.04f, ym + 0.045f, z_beam0 });
            if (front) radiator(m, lo.x + 0.24f * d.x, hi.x - 0.24f * d.x, lo.y + 0.30f * d.y, hi.y - 0.02f, inner + 0.10f, inner + 0.16f);
            break;
        }
        case cd::kBonnet: {
            const float top = lo.y - 0.03f;          // (below the bonnet's lowest point: nothing comes up through it)
            const float w = d.x, L = d.z;
            auto zf = [&](float f) { return lo.z + f * L; };
            // the engine block, its cam cover, the air box beside it
            box(m, { cx - 0.23f * w, top - 0.40f, zf(0.34f) }, { cx + 0.23f * w, top - 0.11f, zf(0.80f) });
            box(m, { cx - 0.15f * w, top - 0.11f, zf(0.38f) }, { cx + 0.15f * w, top - 0.05f, zf(0.76f) });
            box(m, { lo.x + 0.10f * w, top - 0.24f, zf(0.18f) }, { lo.x + 0.27f * w, top - 0.06f, zf(0.42f) });
            // the radiator across the front of the bay
            radiator(m, lo.x + 0.14f * w, hi.x - 0.14f * w, top - 0.38f, top - 0.05f, zf(0.05f), zf(0.09f));
            // the strut towers over the front wheels (where the wheels are, within the bonnet's length)
            const float tz = cl(0.5f * (in.wheel[0].z + in.wheel[1].z), zf(0.15f), zf(0.85f));
            for (float sx : { -1.0f, 1.0f }) cyl_y(m, { cx + sx * 0.38f * w, top - 0.36f, tz }, 0.07f, 0.32f);
            // the frame rails, low along the bay
            for (float sx : { -1.0f, 1.0f }) box(m, { cx + sx * 0.30f * w - 0.04f, top - 0.48f, lo.z + 0.03f }, { cx + sx * 0.30f * w + 0.04f, top - 0.38f, hi.z - 0.03f });
            break;
        }
        case cd::kBoot: {
            const float top = lo.y - 0.03f;
            const float fy = top - 0.34f;            // (the boot's floor)
            box(m, { lo.x + 0.10f, fy - 0.02f, lo.z + 0.08f }, { hi.x - 0.10f, fy, hi.z - 0.08f });
            const float r = std::min({ 0.30f, 0.30f * d.x, 0.40f * d.z });
            cyl_y(m, { cx, fy, 0.5f * (lo.z + hi.z) }, r, 0.15f, 14);
            break;
        }
        case cd::kWingL: case cd::kWingR: {
            // the nearest wheel (a front wing's: a front wheel)
            const glm::vec3 c = 0.5f * (lo + hi);
            int wi = 0; float best = 1e9f;
            for (int k = 0; k < 4; ++k) { const float dd = glm::length(glm::vec2(in.wheel[k].x - c.x, in.wheel[k].z - c.z)); if (dd < best) { best = dd; wi = k; } }
            const glm::vec3 W = in.wheel[wi];
            const float R = std::min(in.wheel_r + 0.07f, hi.y - 0.03f - W.y);
            if (R > in.wheel_r * 0.6f) {
                // the arch's liner: a shell over the tyre (outer and inner faces), across the tyre's width, within the wing
                const float x0 = std::max(lo.x + 0.01f, W.x - 0.5f * in.wheel_w - 0.04f), x1 = std::min(hi.x - 0.01f, W.x + 0.5f * in.wheel_w + 0.04f);
                const int seg = 12;
                for (int i = 0; i < seg && x1 - x0 > 0.03f; ++i) {
                    const float a0 = glm::radians(-10.0f + 200.0f * float(i) / float(seg)), a1 = glm::radians(-10.0f + 200.0f * float(i + 1) / float(seg));
                    // (angle 0: toward the nose, -z; 90: up)
                    const glm::vec2 d0(-std::cos(a0), std::sin(a0)), d1(-std::cos(a1), std::sin(a1));      // (z, y)
                    const float z0 = W.z + d0.x * R, y0 = W.y + d0.y * R, z1 = W.z + d1.x * R, y1 = W.y + d1.y * R;
                    if (std::min(z0, z1) < lo.z + 0.01f || std::max(z0, z1) > hi.z - 0.01f) continue;
                    const glm::vec2 mid = glm::normalize(d0 + d1);
                    const glm::vec3 nin(0.0f, -mid.y, -mid.x);      // (toward the wheel)
                    quad(m, { x0, y0, z0 }, { x1, y0, z0 }, { x1, y1, z1 }, { x0, y1, z1 }, nin);
                    const float o = 0.012f;
                    quad(m, { x0, y0 + d0.y * o, z0 + d0.x * o }, { x1, y0 + d0.y * o, z0 + d0.x * o }, { x1, y1 + d1.y * o, z1 + d1.x * o }, { x0, y1 + d1.y * o, z1 + d1.x * o }, -nin);
                }
                // the strut and its spring, on the wheel's inner side, from the hub up to the arch
                const float sx = W.x < 0.0f ? 1.0f : -1.0f;      // (inward: toward the car's middle, x = 0)
                const float px = cl(W.x + sx * (0.5f * in.wheel_w + 0.07f), lo.x + 0.06f, hi.x - 0.06f);
                const float sz = cl(W.z, lo.z + 0.05f, hi.z - 0.05f);
                const float ytop = W.y + R - 0.03f;
                if (d.x >= 0.14f) cyl_y(m, { px, W.y + 0.05f, sz }, 0.022f, std::max(0.0f, ytop - W.y - 0.05f), 8);
                if (d.x >= 0.14f) cyl_y(m, { px, W.y + 0.25f * R, sz }, 0.055f, std::max(0.0f, 0.45f * R), 10);
            }
            break;
        }
        case cd::kDoorL: case cd::kDoorR: {
            // the sill under the door and the two pillars it hung between - within the door's own thickness
            const float x0 = lo.x + 0.005f, x1 = hi.x - 0.005f;
            box(m, { x0, lo.y, lo.z + 0.02f }, { x1, lo.y + std::min(0.12f, 0.2f * d.y), hi.z - 0.02f });
            box(m, { x0, lo.y, lo.z + 0.01f }, { x1, lo.y + 0.75f * d.y, lo.z + 0.07f });
            box(m, { x0, lo.y, hi.z - 0.07f }, { x1, lo.y + 0.75f * d.y, hi.z - 0.01f });
            break;
        }
        default: break;      // (the mirrors: nothing behind them)
    }
    return m;
}

}  // namespace vibe::car_inner
