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

}  // namespace vibe::place_frame
