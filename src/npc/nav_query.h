#pragma once
// NAV QUERY (2026-12-10): what the armed NPCs' fight (npc/combat_ai.h) asks of the world's navigation - a path, a walkable
// line, a clear line of sight, cover near a place. The calls are shaped for a navigation system that answers on its own
// thread: a path is REQUESTED now and its answer is picked up in a later frame (path_ready), so a navmesh with async
// queries (tiles, moving obstacles) plugs in behind this without a change to the fight.
//
// Today's implementation (vk_engine/people/nav_simple.cpp): straight lines with one detour round what the colliders
// say is in the way, and cover found by rays against the colliders plus the cars standing near. No engine types here.
#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace vibe::npc {

// A place to take cover at: where to stand (the feet), the way from there to what covers him (unit, level), and how
// high that is: a low thing (a low wall, a car's body) covers him crouched and he stands to fire over it; a high one
// (a building's corner, a wall) covers him standing and he steps out sideways to fire.
struct CoverPoint {
    glm::vec3 pos{0.0f};
    glm::vec3 normal{0.0f, 0.0f, -1.0f};
    bool      low = true;
};

class NavQuery {
public:
    virtual ~NavQuery() = default;
    // A path for somebody `agent_radius` wide from `from` to `to` (feet). Returns a request number (never 0); the path is
    // picked up by path_ready in a later frame.
    virtual uint32_t request_path(glm::vec3 from, glm::vec3 to, float agent_radius) = 0;
    // True once the request is answered: `out` the points from the start to the end (empty: no way there). The request
    // is forgotten after it is answered. False: not yet (or no such request).
    virtual bool path_ready(uint32_t id, std::vector<glm::vec3>& out) = 0;
    // Can somebody walk straight from a to b (feet)?
    virtual bool raycast_walkable(glm::vec3 a, glm::vec3 b) = 0;
    // Nothing solid between two points (eyes, a chest)?
    virtual bool line_clear(glm::vec3 a, glm::vec3 b) = 0;
    // Cover within `radius` of `center` (feet), appended to `out`.
    virtual void cover_candidates(glm::vec3 center, float radius, std::vector<CoverPoint>& out) = 0;
};

}  // namespace vibe::npc
