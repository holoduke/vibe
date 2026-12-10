#pragma once
// WHERE SOMEBODY'S FEET ARE (2026-12-04; no engine types; tests/test_foot_height.cpp)
//
// The owner: "i still see sometimes people floating a bit above the ground. like 10 or 20 cm."
// Measured (VIBE_LOG_NPC_FLOAT): everybody who stands on a built floor is within 4 cm of it. Who floats are
// people of a SITE (a .nav file: the launch site's gate, the pad, a square) at a point that lies NOT on the
// site's floor but beside it: the file gives every point a height, written by the script that made the
// model - "the ground beside the road is 0.10 m under the road" - and the world gives another (0.22 to 0.27 m
// under it there: the guards at the gate stood 12 to 17 cm in the air). A height that is written down twice
// is wrong in one of the two places.
//
// The rule: the simulation's height says WHICH LEVEL somebody is on (the ground, a floor, a storey above);
// the height of the feet is the top of what lies under them on that level - the higher of the ground people
// stand on (the land, the paved places, a bus stop's strip: VulkanEngine::people_ground) and the top of a
// solid thing under the feet (a slab, a floor, a step: a ray down through the physics world) - whenever that
// is within kFootReach of the simulation's height. Further off (an upper floor that has no solid of its own,
// a seat, a ladder) the simulation's height stands; and with nothing solid under the feet somebody is only ever
// LIFTED onto the ground, not lowered to it (a drawn deck without a solid is not known here).
#include <algorithm>
#include <cmath>

namespace vibe::npc {

constexpr float kFootReach = 0.5f;       // m: as far as the simulation's height may be from what is under the feet
constexpr float kFootProbeUp = 0.45f;    // m over the simulation's height: where the ray down starts (a thing higher than this is not stepped on)
constexpr float kFootSpeed = 1.6f;       // m/s: how fast the feet follow a change (a kerb is stepped on, not jumped)
constexpr float kNoSolid = -1e9f;
// 2026-12-10, measured at the beach (VIBE_LOG_NPC_FLOAT=walk; "NPCs sometimes walk inside the ground ... like 30 cm,
// then suddenly it's correct"), two more causes beside the navmesh path's height (path_height below):
//  - A SOLID IS STEPPED ON ONLY WHEN IT IS A STEP (kStepUp). Who walked past the end of a sunbed (its box 0.43 m
//    over the sand) with his middle 8 cm inside it was taken up onto it and let down again a stride later.
//  - NO SOLID, A LITTLE OVER THE GROUND: DOWN ONTO IT (kLowerMax). A site file's height for a point on the sand lay
//    3 to 25 cm over the sand that is there; "never lowered" left him floating that much - and, being "not on the
//    land", without the land's close relief (foot_height_close): to the ankles IN the sand as drawn, until his
//    height came within 3 cm of the ground and he was put on the relief at once. A drawn deck without a solid
//    (the pavilion's terrace, 0.45 m) is higher than kLowerMax and stands.
constexpr float kStepUp = 0.32f;         // m: a solid top higher than this over the simulation's height is not a step (furniture, a low wall)
constexpr float kLowerMax = 0.40f;       // m: with no solid under him, somebody this little over the ground stands on the ground
inline bool solid_is_floor(float sim, float solid) { return solid > kNoSolid * 0.5f && solid - sim <= kStepUp && sim - solid <= kFootReach; }

// The feet's height: `sim` the simulation's, `ground` what people stand on there, `solid` the top of a
// solid thing under them (kNoSolid: none found).
inline float foot_height(float sim, float ground, float solid) {
    const bool g_ok = std::abs(ground - sim) <= kFootReach, s_ok = solid_is_floor(sim, solid);
    if (g_ok && s_ok) return std::max(ground, solid);
    if (s_ok) return solid;
    // (nothing solid found: UP onto the ground, never down to it - a deck that is drawn but has no solid, as part
    //  of the launch pavilion's terrace, 0.45 m over the land, is stood on at the file's height)
    if (g_ok) return sim - ground <= kLowerMax ? ground : sim;      // (2026-12-10: a little over it, down onto it - kLowerMax)
    return sim;
}

// A WALK BY THE NAVMESH (2026-12-10: "NPCs sometimes walk inside the ground ... like 30 cm, then suddenly it's
// correct"). A navmesh path's height is not the floor's: its corners lie on polygons that are flat over metres of
// sloped or stepped floor (voxels 0.15 m high, no detail mesh), and they are tens of metres apart - a walker whose
// height went from corner to corner in a straight line lay under a rise and over a hollow by more than kFootReach,
// where foot_height above keeps the simulation's height: in the ground, until the next seat or node put it right.
// The rule: the path's height only says WHICH LEVEL (within kFootReach); every step the walker's own height is
// put on what lies under him there - the higher of the ground and a solid top in reach, the ground also when it
// is LOWER (a navmesh is built from the ground and the solids only: there is no deck without a solid on it).
// Nothing in reach (a storey with no solid of its own): the path's height stands.
// `was`: his height before this step's pull toward the corner - a solid is a step as seen from where he stood (a corner's
// height on a sunbed's top, which the navmesh takes for walkable, does not make the bed a step).
inline float path_height(float sim, float ground, float solid, float was = 1e9f) {
    const bool g_ok = std::abs(ground - sim) <= kFootReach, s_ok = solid_is_floor(std::min(sim, was), solid) && solid_is_floor(sim, solid);
    if (g_ok && s_ok) return std::max(ground, solid);
    return s_ok ? solid : g_ok ? ground : sim;
}

// ... followed over time: `shown` is where the feet were drawn a frame ago (kNoSolid: not drawn yet).
inline float foot_follow(float shown, float want, float dt) {
    if (shown <= kNoSolid * 0.5f || std::abs(want - shown) > kFootReach) return want;      // (new here, or a jump of a level: at once)
    const float step = kFootSpeed * std::max(dt, 0.0f);
    return shown + std::clamp(want - shown, -step, step);
}

// ---- THE LAND CLOSE UP (2026-12-04, second round: "people floating 10 or 20 cm" on open soil) ----
// The ground shader draws rills, clods and stones 5 to 20 cm over the land within 26 m of the eye; people
// stood on the land without them. Who stands ON THE LAND and is near enough to be seen in detail stands on
// the land as it is drawn there (engine: vk_engine/ground_close.h gives that height).
constexpr float kReliefFull = 10.0f, kReliefNone = 26.0f;      // m from the eye: the shader's fade of the close relief
constexpr float kFootprint = 0.13f;                            // m: the half-size of what a standing body rests on
constexpr float kOnLand = 0.03f;                               // m: within this of the ground people stand on = "on the land"
constexpr float kCloseMax = 0.35f;                             // m: the drawn land is never further than this from the land

inline float relief_fade(float eye_dist) {
    const float t = std::clamp((eye_dist - kReliefFull) / (kReliefNone - kReliefFull), 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}
// The height a body rests at on bumpy ground: not the one point under its middle (a stone 5 cm across would
// lift it, a crack drop it - and a walker would bob over every clod) but the mean under its footprint: the
// middle and four points kFootprint from it.
inline float footprint_mean(float mid, float a, float b, float c, float d) { return (2.0f * mid + a + b + c + d) / 6.0f; }

// The feet's height with the close ground known: `close` is the land as drawn from close by under the feet
// (kNoSolid: not on open land, or too far to matter). Only who stands on the land itself - not on a solid
// above it, not on a level of the simulation's own - is moved, up or down, onto what is drawn.
inline float foot_height_close(float sim, float ground, float solid, float close) {
    const float base = foot_height(sim, ground, solid);
    if (close <= kNoSolid * 0.5f || std::abs(base - ground) > kOnLand) return base;
    return std::clamp(close, ground - kCloseMax, ground + kCloseMax);
}

// WHERE A BODY LIES (third round): the same land for somebody who has fallen. `stand(x, z)`: what people stand
// on there; `close(x, z, stand)`: the land as drawn from close by, or kNoSolid where people do not stand on the
// land (a paved place, a deck: its own height stands, and its edge stays an edge - no mean across it). `mean`:
// the mean under a footprint (what a limb rests on) or the one point (a drop).
template <class Stand, class Close>
inline float lying_height(float x, float z, Stand&& stand, Close&& close, bool mean) {
    const auto at = [&](float px, float pz, bool& land) {
        const float g = stand(px, pz), c = close(px, pz, g);
        land = c > kNoSolid * 0.5f;
        return land ? std::clamp(c, g - kCloseMax, g + kCloseMax) : g;
    };
    bool land = false, l = false;
    const float h = at(x, z, land);
    if (!mean || !land) return h;
    const float r = kFootprint;
    return footprint_mean(h, at(x + r, z, l), at(x - r, z, l), at(x, z + r, l), at(x, z - r, l));
}

// A BODY THAT LIES IS DRAWN ON THE LAND AS SEEN (fourth round, 2026-12-04). The physics lets a body fall on the
// ground people stand on, a height every half metre. That cannot carry what is drawn over it from close by:
// rills and clods under a metre across (measured on the field at (1500, 900), the beach and a lawn: the drawn
// land 0 to 20 cm over the land, a height field of it at half a metre 8 to 10 cm under it and 11 to 17 cm over
// it between its points). So the fall stays on the smooth ground, and the DRAWN body is moved up or down by
// one amount for the whole body: as far as its part that lies deepest in the drawn land needs (it rests on
// the highest of what is under it, as a stiff thing does on rough ground - never in it).
//   need: the most any part's underside lies under the land as drawn there (negative: all of it is over the
//         drawn land by at least that much; kNoSolid: no part of it is near the ground)
//   gap:  the least any part's underside is over the ground the physics has (about 0 when it lies)
// A body in the air (a fall, a blast) is not pulled down to a land that is drawn lower than the physics' own.
// (The "27 cm in the ground" of the third round was not this rule: the pose came to the physics with its shins
//  under the ground - ragdoll.cpp "THE CAUSE OF BODIES SINK".)
constexpr float kLieRest = 0.05f;        // m over the physics' ground: nearer than this a body lies
inline float lying_lift(float need, float gap) {
    if (need <= kNoSolid * 0.5f) return 0.0f;
    if (need < 0.0f && gap > kLieRest) return 0.0f;
    return std::clamp(need, -kCloseMax, kCloseMax);
}
// The most a height field of cell `cell` can lose of a ground whose bumps are `amp` high and `wave` long
// (peak to trough, crest to crest): all of a bump no longer than the cell, the cell's share of a longer one.
// Why the body's own height field is not made of the close land (tests).
inline float field_miss(float amp, float wave, float cell) { return wave <= 0.0f ? 0.0f : amp * std::clamp(cell / wave, 0.0f, 1.0f); }

}  // namespace vibe::npc
