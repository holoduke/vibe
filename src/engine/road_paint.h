#pragma once
// THE INTERCHANGE'S PAINT (2026-12-11; docs/ARCHITECTURE.md "Painted markings"). The four ramps of the interchange
// (highway.h ramp_line: R1..R4, where the south highway meets the course) are meshes - sheets on the ground, decks on
// the flyovers - and their markings were triangles of those meshes (vk_engine/places/bridges.cpp). They are paint now,
// in the world's paint file assets/world/home.paint (home coordinates; read by vk_engine/render/paint.cpp), written by
// vibe_roadbake from the road records next to home.roadnet, so the paint is always the bake's network:
//   - an EDGE LINE along each side of every ramp, 10 cm wide, 26 cm inside the asphalt's edge (where the mesh had it);
//     on the side toward the road it runs beside, while it lies on that road's own paving, broken (4 m on, 2 m off);
//     at a slip lane's end the outer line runs out from the road's own edge line over the taper (engine/ramp_taper.h);
//   - a HATCHED GORE (chevrons: two mirrored halves, their point toward the traffic) where a ramp parts from or joins the course or the south highway: the wedge between the road's
//     edge and the ramp's inner edge, from where they part to where 3 m of ground lie between them (or 45 m on).
// The rule is the builder's (highway.cpp): kBuilderVersion covers it - a change here is a new bake.
// No engine types; tests: tests/test_road_bake.cpp ("[roadbake]": the text parses, every ramp has its lines and gores).

#include <string>

namespace vibe::highway::roadnet {

constexpr const char* kPaintFile = "asset:world/home.paint";

struct PaintStats { int edge_lines = 0, gores = 0, ramps = 0, tapers = 0, mouths = 0; };      // gores: each two hatched halves (chevrons); tapers: slip lane ends whose outer line runs out from the road's own; mouths: stretches of a ramp's line broken across a side road's mouth

// Today's network (search or bake read in) as a `vibe-paint 1` file; empty without the interchange.
std::string paint_text(PaintStats* stats = nullptr);

}  // namespace vibe::highway::roadnet
