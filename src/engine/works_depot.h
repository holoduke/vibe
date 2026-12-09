#pragma once
// THE ROAD WORKS DEPOT (2026-12-04; the owner: "a construction yard with an office near the big highway
// intersection from which the repair teams are dispatched"). Where it stands - numbers only, for the road
// that leads to it (highway.cpp build_south_highway), the place's record (assets/world/home.places
// `works_depot`: keep in step) and the model's loader (vk_engine/works_world.cpp). The model itself:
// tools/works/make_depot.py -> assets/places/works_depot/ (the place package), its origin at the plot's middle, the
// gate in the middle of its west edge. The teams: npc/works.h.
//
// The plot lies east of the south highway, 300 m south of where the interchange's ramps have come together,
// in the hollow there, on a terrace at kOriginY. Home coordinates (x east, z south), metres.
namespace vibe::works_depot {

constexpr float kOriginX = 1581.0f, kOriginY = 53.0f, kOriginZ = 2025.0f;
constexpr float kHalfX = 36.0f, kHalfZ = 26.0f;                     // the plot: 72 m x 52 m
constexpr float kSlabTop = 0.06f;                                   // the yard's paving over the origin's height
constexpr float kGateX = kOriginX - kHalfX, kGateZ = kOriginZ;      // the gate: the middle of the west edge, entered heading east
constexpr float kRoadFrom[2] = { 1491.0f, 2025.0f };                // the highway's point nearest this is where its road leaves

}  // namespace vibe::works_depot
