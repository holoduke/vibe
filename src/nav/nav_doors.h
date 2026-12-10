#pragma once
// DOORS ON THE NAVMESH (2026-12-10, navigation round 2; docs/ARCHITECTURE.md "Navigation"): which of the world's doors
// (npc/door.h) stand in a walker's way, and the obstacle that closes the doorway (people/nav_glue.cpp hands them to the
// nav thread with the cars). A locked door always blocks; one that people open as they come to it (automatic, or one the
// NPC world's people open) never does; any other blocks while it stands shut (open less than a third).
#include "nav/nav_world.h"
#include "npc/door.h"

namespace vibe::nav {

inline bool door_blocks(const door::Def& d, const door::State& s) {
    if (d.flags & door::kLocked) return true;
    if (d.flags & (door::kAuto | door::kNpcOpens)) return false;
    return s.open <= 0.3f;
}

// The doorway closed: an upright box over the shut leaf's line (its width and height), 0.4 m thick - two voxels at least,
// so the TileCache closes it whatever the leaf's own thickness.
inline Obstacle door_obstacle(const door::Def& d, uint32_t id) {
    Obstacle o;
    o.id = id;
    o.pos = door::doorway(d) + glm::vec3(0.0f, 0.5f * d.height, 0.0f);
    o.yaw = -d.yaw;                      // (the box's x runs along (cos yaw, 0, sin yaw): the leaf's line is (cos d.yaw, 0, -sin d.yaw))
    o.half = glm::vec3(0.5f * d.width, 0.5f * d.height, 0.2f);
    o.moving = false;
    return o;
}

}  // namespace vibe::nav
