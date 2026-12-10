#pragma once
// A PLACE PACKAGE'S FRAME IN THE CHART THE ENGINE IS IN (2026-12-10; docs/ARCHITECTURE.md "Places in any chart").
//
// A package is authored round its `at` (its base) in home coordinates: its model, sidecar and boxes are numbers from
// there, along home's axes as they are AT the base. Home coordinates name every point of the planet (engine/globe.h:
// the map round home), but they are large far out and the engine never draws in them there: beyond 12 km it is in a
// near chart round the player (globe::near_chart). So a package is carried into the current chart as a whole - its
// base over the planet (to_planet / to_chart, in doubles), its axes turned from home's at the base into the chart's at
// the same point - and its model stays small numbers from its base wherever it stands. In home's chart the frame is a
// translation by the base: exactly what a package was before.
//
// Linear: the true mapping bends away from it by the curvature over the place's size (1.4 cm at 300 m) and the home
// map's own stretch (3 cm at 300 m, 150 km out) - tests/test_place_frame.cpp.
// No engine types.

#include "engine/globe.h"

#include <glm/glm.hpp>

namespace vibe::place_frame {

// Model (x east, y up, z south from the base, home's axes at the base) -> the chart. y is height over the sea in both.
inline glm::dmat4 to_chart(const globe::Chart& c, const glm::dvec3& base) {
    glm::dmat4 X(1.0);
    if (c.home) { X[3] = glm::dvec4(base, 1.0); return X; }
    const globe::Chart home{};
    const glm::dvec3 G = globe::to_planet(home, base.x, base.z);
    const glm::dvec2 pc = globe::to_chart(c, G);
    const glm::dmat3 R = glm::transpose(globe::frame_at(c, pc.x, pc.y)) * globe::frame_at(home, base.x, base.z);      // (home's axes there, in the chart's)
    X = glm::dmat4(R);
    X[3] = glm::dvec4(pc.x, base.y, pc.y, 1.0);
    return X;
}

// A RECTANGLE ON THE GROUND OF A PACKAGE (x0, z0, x1, z1 in home coordinates near its base: a roof, a pad, a grass cut)
// IN THE CHART: the box round its four corners, each carried by the package's frame X (model -> chart; the model is
// counted from `base`). The lists such rectangles go into are axis-aligned in the chart they are asked in; a chart's
// axes are turned against home's by under a degree a hundred kilometres out, so the box grows by centimetres.
inline glm::vec4 rect_to_chart(const glm::mat4& X, const glm::vec3& base, const glm::vec4& r) {
    glm::vec2 lo(1e30f), hi(-1e30f);
    for (int k = 0; k < 4; ++k) {
        const glm::vec4 c = X * glm::vec4(((k & 1) ? r.z : r.x) - base.x, 0.0f, ((k & 2) ? r.w : r.y) - base.z, 1.0f);
        lo = glm::min(lo, glm::vec2(c.x, c.z)); hi = glm::max(hi, glm::vec2(c.x, c.z));
    }
    return glm::vec4(lo.x, lo.y, hi.x, hi.y);
}

// THE GROUND SHAPES' WINDOWS IN A CHART (2026-12-10; engine/world_places.h GpuGround, vk_engine/terrain/ground_shapes.cpp).
// The level's ground shapes are home coordinates; the shader asks them from a chart point. Near `at` (a chart point: the
// camera) home coordinates are h0 + J (p - wp0) - J very nearly a rotation, the same mapping globe::Ring takes at the
// chart's anchor, here for any chart at any distance. The windows count everything from an origin `o` of whole coarse
// cells near h0, so a chart point's LOCAL place is (h0 - o) + J (p - wp0): small numbers; row0 / row1 are that as two
// rows (x, z, 1) for the shader's block (GpuGround::set_frame). At home: the identity and o = 0.
struct GroundFrame {
    glm::ivec2 o{0};
    glm::vec4  row0{1.0f, 0.0f, 0.0f, 0.0f}, row1{0.0f, 1.0f, 0.0f, 0.0f};
    glm::dvec2 wp0{0.0}, h0{0.0};
    glm::dmat2 J{1.0};
    glm::dvec2 home(const glm::dvec2& chart) const { return h0 + J * (chart - wp0); }
};
inline GroundFrame ground_frame(const globe::Chart& c, const glm::dvec2& at, double coarse_cell = 512.0) {
    GroundFrame f;
    if (c.home) return f;
    f.wp0 = at;
    f.h0 = globe::home_az(globe::to_planet(c, at.x, at.y));
    const double e = 200.0;
    const glm::dvec2 dx = (globe::home_az(globe::to_planet(c, at.x + e, at.y)) - globe::home_az(globe::to_planet(c, at.x - e, at.y))) / (2.0 * e);
    const glm::dvec2 dz = (globe::home_az(globe::to_planet(c, at.x, at.y + e)) - globe::home_az(globe::to_planet(c, at.x, at.y - e))) / (2.0 * e);
    f.J = glm::dmat2(dx, dz);
    f.o = glm::ivec2(glm::round(f.h0 / coarse_cell));
    const glm::dvec2 b = (f.h0 - glm::dvec2(f.o) * coarse_cell) - f.J * f.wp0;
    f.row0 = glm::vec4(float(dx.x), float(dz.x), float(b.x), 0.0f);
    f.row1 = glm::vec4(float(dx.y), float(dz.y), float(b.y), 0.0f);
    return f;
}

}  // namespace vibe::place_frame
