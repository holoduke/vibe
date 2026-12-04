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

// The feet's height: `sim` the simulation's, `ground` what people stand on there, `solid` the top of a
// solid thing under them (kNoSolid: none found).
inline float foot_height(float sim, float ground, float solid) {
    const bool g_ok = std::abs(ground - sim) <= kFootReach, s_ok = solid > kNoSolid * 0.5f && std::abs(solid - sim) <= kFootReach;
    if (g_ok && s_ok) return std::max(ground, solid);
    if (s_ok) return solid;
    // (nothing solid found: UP onto the ground, never down to it - a deck that is drawn but has no solid, as part
    //  of the launch pavilion's terrace, 0.45 m over the land, is stood on at the file's height)
    if (g_ok) return std::max(sim, ground);
    return sim;
}

// ... followed over time: `shown` is where the feet were drawn a frame ago (kNoSolid: not drawn yet).
inline float foot_follow(float shown, float want, float dt) {
    if (shown <= kNoSolid * 0.5f || std::abs(want - shown) > kFootReach) return want;      // (new here, or a jump of a level: at once)
    const float step = kFootSpeed * std::max(dt, 0.0f);
    return shown + std::clamp(want - shown, -step, step);
}

}  // namespace vibe::npc
