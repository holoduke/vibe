#pragma once
// THE TONE OF A ROAD'S MESH (2026-12-04, "some exits ... still show artifacts where roads join. it must join
// perfectly"). A road is drawn two ways: by the ground (the highways, the lanes: the terrain shader's asphalt)
// and by meshes (a bridge's deck, a ramp, an access road on a terrace). Where the two meet they must be ONE
// paving: the same texture (kTexAsphalt, 3 m a tile) under the same tint. The bridges had that number
// (bridges.cpp, "the tone the road in the ground has"); the launch site's access road was 0.92 grey and the
// airfield's last stretch another texture - a light road against a dark one, a line where they met.
// Every mesh that carries a ground-drawn road on uses these. (A car park's slab, a forecourt, an apron are
// pavings of their own: they may differ - at a straight edge, away from the junction.)
#include <glm/glm.hpp>

namespace vibe {
inline constexpr glm::vec3 kRoadMeshTint{ 0.60f, 0.62f, 0.66f };       // a deck, an access road, a mouth
inline constexpr glm::vec3 kRoadSheetTint{ 0.52f, 0.54f, 0.58f };      // a thin sheet lying in the open (a ramp's): it reads lighter
inline constexpr float kRoadMeshTile = 3.0f;                            // metres a tile of the texture
}  // namespace vibe
