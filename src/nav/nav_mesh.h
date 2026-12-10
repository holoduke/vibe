#pragma once
// ONE NAVMESH: Detour's tiled mesh with a TileCache over it (moving obstacles) and the queries on it. Single-threaded:
// nav_world.h owns these on the nav thread (one for the open world in the current chart, one per place package in its
// own frame). The game thread never touches one except through NavWorld's locked read (`reader()`).
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "nav/nav_build.h"

class dtNavMesh;
class dtNavMeshQuery;
class dtTileCache;
class dtQueryFilter;

namespace vibe::nav {

enum class PathStatus : uint8_t { Ok = 0, Partial = 1, NoStart = 2, NoEnd = 3, Failed = 4 };

class NavMesh {
public:
    NavMesh();
    ~NavMesh();
    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;

    // max_layers: tile layers held at once (a tile is one layer per floor); max_obstacles: TileCache obstacles.
    bool init(int max_layers = 2048, int max_obstacles = 512);

    // A tile's layers in (any it had before are dropped first) and its navmesh built - without the obstacles that
    // stand on it: NavWorld adds those again (TileCache applies an obstacle only to the tiles there when it came).
    bool add_tile(const TileLayers& t);
    void remove_tile(int tx, int tz);
    bool has_tile(int tx, int tz) const { return tiles_.count(tile_key(tx, tz)) != 0; }
    int  tile_count() const { return int(tiles_.size()); }
    const std::vector<npc::CoverPoint>* cover(int tx, int tz) const;
    template <class F> void each_tile(F f) const { for (const auto& kv : tiles_) f(key_tx(kv.first), key_tz(kv.first)); }

    // Moving obstacles: an upright box turned by yaw (radians, the game's: 0 faces -z) or a cylinder. 0 when the
    // TileCache's queue is full this step (try again next one).
    uint32_t add_box(glm::vec3 centre, glm::vec3 half, float yaw);
    uint32_t add_cylinder(glm::vec3 foot, float radius, float height);
    bool     remove_obstacle(uint32_t ref);
    int      obstacle_count() const;
    // The TileCache's work: obstacle requests, then the tiles they touched rebuilt - one tile a call; for at most
    // `budget_ms`. True when nothing is left to do.
    bool update(float budget_ms);

    // ---- queries (the same thread as the changes, or under NavWorld's read lock)
    // Points from a to b along the mesh (string-pulled), at most `max_pts`. Partial: the nearest point it could reach.
    // `q`: the calling thread's own query object (new_query); null: the mesh's own (its thread only).
    PathStatus find_path(glm::vec3 a, glm::vec3 b, std::vector<glm::vec3>& out, int max_pts = 256, dtNavMeshQuery* q = nullptr) const;
    // Walkable straight from a to b on the mesh (no wall, no edge, no obstacle in between)? False also when a is off it.
    bool raycast(glm::vec3 a, glm::vec3 b, dtNavMeshQuery* q = nullptr) const;
    // The nearest point of the mesh within `reach` (x and z) and 2 m (y). False: none.
    bool nearest(glm::vec3 p, glm::vec3& out, float reach = 2.0f, dtNavMeshQuery* q = nullptr) const;
    bool on_mesh(glm::vec3 p, float reach = 1.0f, dtNavMeshQuery* q = nullptr) const { glm::vec3 o; return nearest(p, o, reach, q); }
    dtNavMeshQuery* new_query() const;              // (another thread's query object on this mesh; free_query when done)
    static void free_query(dtNavMeshQuery* q);
    // The edges of its polygons near a point (pairs of points): the debug view.
    void edges(glm::vec3 centre, float radius, std::vector<glm::vec3>& border, std::vector<glm::vec3>& inner, int max_lines = 20000) const;

    size_t memory_bytes() const;
    dtNavMesh* detour() const { return mesh_; }

private:
    struct TileInfo { std::vector<npc::CoverPoint> cover; size_t bytes = 0; };
    dtNavMesh* mesh_ = nullptr;
    dtTileCache* cache_ = nullptr;
    dtNavMeshQuery* query_ = nullptr;
    std::unique_ptr<dtQueryFilter> filter_;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::unordered_map<int64_t, TileInfo> tiles_;
};

}  // namespace vibe::nav
