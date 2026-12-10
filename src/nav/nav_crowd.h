#pragma once
// CROWD STEERING ON A NAVMESH (docs/ARCHITECTURE.md "Navigation"): Detour's crowd - every agent follows its corridor
// along the mesh and steers round the others by sampled velocities (the RVO-like avoidance of DetourCrowd) and round
// the mesh's edges. For agents the game hands over whole (a helper who follows the player, a squad that moves as one):
// their places are the crowd's. The site people of the NPC world keep their own steering (npc_impl.h walk_toward) and
// take only their PATHS from the navmesh. Single-threaded, on the mesh's thread.
#include <cstdint>
#include <memory>

#include <glm/glm.hpp>

class dtCrowd;

namespace vibe::nav {

class NavMesh;

class NavCrowd {
public:
    explicit NavCrowd(NavMesh& mesh, int max_agents = 64);
    ~NavCrowd();
    NavCrowd(const NavCrowd&) = delete;
    NavCrowd& operator=(const NavCrowd&) = delete;

    // An agent at `pos` (it is put on the mesh): its number, or -1 (no room, or no mesh there).
    int  add(glm::vec3 pos, float radius = 0.35f, float speed = 1.4f);
    void remove(int id);
    bool move_to(int id, glm::vec3 target);
    void update(float dt);
    glm::vec3 pos(int id) const;
    glm::vec3 vel(int id) const;
    int  count() const;

private:
    dtCrowd* crowd_ = nullptr;
    NavMesh& mesh_;
};

}  // namespace vibe::nav
