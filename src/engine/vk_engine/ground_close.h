#pragma once
// THE LAND AS IT IS DRAWN FROM CLOSE BY, UNDER SOMEBODY'S FEET (2026-12-04; the owner: "people floating 10 or
// 20 cm"; the rule of 2026-12-02: what lies on the ground uses the ground AS DRAWN).
//
// People stood on the land WITHOUT its close relief: the heightmap at home, nine octaves of the formula away.
// The ground shader draws more within 26 m of the eye - rills, clods and stones 5 to 20 cm over that land
// (terrain_rm_heightfield.glsl rm_ground_detail), and away from home every octave the eye's distance asks for.
// So on open soil feet stood that much IN the bumps (or, seen the other way, the bumps' hollows were that far
// under the soles: floating). Here is the height the shader draws at a point, for whoever is near enough to
// be seen in detail:
//   - only on OPEN LAND: where what people stand on (VulkanEngine::people_ground) is the land itself. On a
//     paved pad, a deck, a bus stop's strip the paving is what is seen: kGroundNotLand.
//   - the relief with the shader's own masks: none on a road's asphalt, growing over the verge, half on the
//     shelf's graded dirt, none under the service station's paving (rm_ground_detail - KEEP IN STEP), and its
//     fade with the eye's distance (all of it to 10 m, none from 26 m).
// Pure but for the terrain's and the highway's own functions; the fade and the footprint's mean are in
// npc/foot_height.h (tests/test_foot_height.cpp).
#include "engine/highway.h"
#include "engine/terrain.h"
#include "npc/foot_height.h"

#include <algorithm>
#include <cmath>

namespace vibe {

constexpr float kGroundNotLand = npc::kNoSolid;

// The close relief's share at a point (the shader's `keep`).
inline float ground_relief_keep(float x, float z) {
    const auto ss = [](float a, float b, float v) { const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    float keep = 1.0f;
    const float ad = highway::ready() ? highway::distance(x, z) : 1e9f;
    if (ad < 20.0f) keep = ss(5.4f, 9.0f, ad) * (0.5f + 0.5f * ss(11.0f, 20.0f, ad));
    // (the service station's paving and its way in: terrain.h kStation*)
    const float st = std::min(std::max(std::max(1585.0f - x, x - (std::abs(z - 545.0f) < 17.0f ? 1662.0f : 1643.6f)), std::max(507.5f - z, z - 582.5f)),
                              std::max(std::max(kCastlePark[0] - x, x - kCastlePark[2]), std::max(kCastlePark[1] - z, z - kCastlePark[3])));      // (and the castle car park's slab: terrain.h kCastlePark)
    if (st < 1.0f) keep *= ss(0.0f, 1.0f, st);
    return keep;
}

// stand: people_ground(x, z); home_land: the home tile's height there (used inside the tile only);
// eye_dist: metres from the eye. Returns the drawn ground, or kGroundNotLand where people do not stand on the
// land (or nothing more than `stand` is drawn: beyond the relief's reach at home).
inline float ground_close(float x, float z, float stand, float home_land, float water_level, int octaves, float eye_dist) {
    const bool home = std::abs(x) < 1022.0f && std::abs(z) < 1022.0f;
    const float land = home ? home_land : world_ground_height(x, z, water_level, 9);
    if (stand > land + 0.02f) return kGroundNotLand;
    const float fade = npc::relief_fade(eye_dist);
    if (home && fade <= 0.0f) return kGroundNotLand;
    const float base = home ? land : world_ground_height(x, z, water_level, octaves);
    float relief = 0.0f;
    if (fade > 0.0f) {
        const float keep = ground_relief_keep(x, z);
        if (keep > 0.0f) relief = std::max(0.0f, raymarch_ground_relief(x, z, base, water_level)) * keep * fade;
    }
    return base + relief;
}

// WHERE A BODY LIES (2026-12-04, third round): somebody who has fallen lies on the same land as somebody who
// stands - the land AS DRAWN from close by. A body stays where it fell while the eye comes and goes, so it takes
// the close relief in full (no fade with the eye's distance: from beyond the relief's reach nobody sees the
// hand's width it then lies over the smoother land drawn there). `stand(x, z)`: what people stand on
// (people_ground), `home(x, z)`: the home tile's height. `mean`: the mean under a footprint (what a limb rests
// on) or the one point (a drop of blood).
template <class Stand, class Home>
inline float ground_lying(float x, float z, Stand&& stand, Home&& home, float water_level, int octaves, bool mean) {
    return npc::lying_height(x, z, stand, [&](float px, float pz, float g) { return ground_close(px, pz, g, home(px, pz), water_level, octaves, 0.0f); }, mean);
}

}  // namespace vibe
