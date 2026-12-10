#pragma once
// NAVIGATION FOR EVERYBODY ON FOOT (docs/ARCHITECTURE.md "Navigation"): navmesh tiles of the walkable world, moving
// obstacles, cover, paths - on a thread of its own. It is npc::NavQuery (npc/nav_query.h) for whoever asks.
//
// WHAT IT HOLDS
//   the world's mesh     tiles of kTile metres round every player (the centres), built on this thread from the ground
//                        and the colliders the GAME THREAD gathers for it (tile_wanted / give_tile: a few hundred
//                        samples a frame - nav_glue.cpp), freed when every player is far. The current chart's frame:
//                        drop_world() when the chart changes.
//   a mesh per package   a place package's baked tiles (nav_file.h), in the package's own frame; queries are carried
//                        into it by its frame (engine/place_frame.h). There as long as the package is.
//   obstacles            cars that stand or drive, wrecks, doors: TileCache boxes, added, moved and taken away as the
//                        game's list changes (set_obstacles) - at most kMaxObstacles, the nearest to a player first,
//                        a moving one moved at most once a second, at most kObstacleOps changes a round.
//   cover                per tile (nav_build.cpp COVER), and the sides of every obstacle that stands.
//
// THE THREADS. The game thread never waits: requests and inputs go into an inbox (a mutex held for a copy), answers
// come back through an outbox; path_ready is answered one frame or more later. raycast_walkable is answered at once
// under a SHARED lock the nav thread holds exclusively only while it changes a mesh (a tile in, an obstacle's tile
// rebuilt - one tile at a time); when that lock is busy, or no mesh is there, the fallback answers (nav_simple.h).
// Where no tile is (far from every player, before the first tiles are built): the fallback answers paths and cover
// too - the fight never stands still for want of a navmesh.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "nav/nav_build.h"
#include "nav/nav_mesh.h"
#include "npc/nav_query.h"

namespace vibe::nav {

constexpr int kMaxObstacles = 400;
constexpr int kObstacleQueue = 48;             // obstacle requests between two updates (Detour queues 64 a mesh and drops the rest)
constexpr int kObstacleOps = 24;               // obstacle adds / removes a round of the thread (TileCache takes 64)

// Something in the way: an upright box, `pos` its middle (half.y up and down from it), yaw the game's.
struct Obstacle { uint32_t id = 0; glm::vec3 pos{0.0f}; float yaw = 0.0f; glm::vec3 half{1.0f}; bool moving = false; };

struct Stats {
    int world_tiles = 0, package_meshes = 0, package_tiles = 0, obstacles = 0, wanted = 0;
    int tiles_built = 0; float tile_ms_mean = 0.0f, tile_ms_max = 0.0f;
    int paths = 0, paths_unmeshed = 0, paths_partial = 0;
    int cover_mesh = 0, cover_fallback = 0;    // cover_candidates answered from the navmesh's cover / by the fallback (game thread, since the start)
    int crossings = 0, crossings_whole = 0;    // paths from one mesh to another (a package's edge): all, and those one path of the world's mesh answered
    float path_us_mean = 0.0f;
    float busy = 0.0f;                         // the nav thread's share of the last second spent working (0..1)
    size_t bytes = 0;                          // the meshes' tiles and cover
};

struct DebugView {
    std::vector<glm::vec3> border, inner;      // line pairs: the mesh's outline, its polygons' inner edges
    std::vector<npc::CoverPoint> cover;
    std::vector<std::vector<glm::vec3>> paths; // the latest answers
    std::vector<Obstacle> obstacles;
};

class NavWorld final : public npc::NavQuery {
public:
    NavWorld();
    ~NavWorld() override;
    NavWorld(const NavWorld&) = delete;
    NavWorld& operator=(const NavWorld&) = delete;

    void start();                              // the thread (idempotent)
    void stop();                               // joins it

    // Who answers where the navmesh cannot (no tile there yet; the lock busy). Game thread; may be null.
    void set_fallback(npc::NavQuery* f) { fallback_ = f; }

    // ---- streaming the world's tiles (game thread)
    // Where the players are (every frame): tiles within `want` metres are built, beyond `keep` freed.
    void set_centres(const std::vector<glm::vec3>& c, float want = 96.0f, float keep = 160.0f);
    // The nearest tile the thread waits for the ground of (not one handed out already). False: none.
    bool tile_wanted(int& tx, int& tz);
    // The ground and colliders of a tile handed out by tile_wanted (TileInput's frame: the current chart).
    void give_tile(TileInput&& in);
    // The chart changed: every world tile goes (packages stay - their frames are moved by move_package).
    void drop_world();
    // What stands on these tiles changed (a package's colliders came or went, a glass sheet burst): each one that is
    // built is asked for again (tile_wanted) and built anew in its place - the old one serves until then. A tile
    // given before this call and not built yet is thrown away: its colliders are the old ones.
    void invalidate_tiles(const std::vector<std::pair<int, int>>& tiles);

    // ---- place packages (game thread)
    // A package's baked navmesh file, its frame (package -> chart: place_frame::to_chart) and its plot (x0 z0 x1 z1 in
    // its frame; zero: the file's own box). Read on the nav thread.
    void add_package(const std::string& id, const std::string& file, const glm::dmat4& to_chart, glm::vec4 plot = glm::vec4(0.0f));
    void move_package(const std::string& id, const glm::dmat4& to_chart);
    void remove_package(const std::string& id);
    // The packages whose baked navmesh could not be read since the last call (the file not fetched yet, or damaged):
    // the game gives them again later (nav_glue.cpp).
    std::vector<std::string> take_failed_packages();

    // ---- moving obstacles (game thread, every frame or so: the whole list)
    void set_obstacles(const std::vector<Obstacle>& obs);

    // ---- npc::NavQuery
    uint32_t request_path(glm::vec3 from, glm::vec3 to, float agent_radius) override;
    bool path_ready(uint32_t id, std::vector<glm::vec3>& out) override;
    // The same, but where no mesh is the answer is no way (empty) instead of the fallback's: for walkers who have a way of
    // their own to fall back on (the NPC world's site graph).
    uint32_t request_path_strict(glm::vec3 from, glm::vec3 to, float agent_radius);
    bool raycast_walkable(glm::vec3 a, glm::vec3 b) override;
    bool line_clear(glm::vec3 a, glm::vec3 b) override;
    void cover_candidates(glm::vec3 center, float radius, std::vector<npc::CoverPoint>& out) override;
    // (what line_clear asks when there is no fallback: the physics' rays. Game thread.)
    std::function<bool(glm::vec3, glm::vec3)> line_clear_fn;

    // ---- the rest (game thread)
    bool has_mesh_at(glm::vec3 p) const;       // a world tile or a package's mesh there (from the last published state)
    // The nearest point of that package's mesh to a point of the chart (within `reach` across, 2 m up and down), in the chart.
    // False: no such package (yet), the lock busy, or nothing near. The line-up check of a bake (nav_glue.cpp).
    bool nearest_on_package(const std::string& id, glm::vec3 p, glm::vec3& out, float reach = 0.6f);
    Stats stats() const;
    std::vector<std::string> take_log();       // the thread's lines (tile build times ...) for the game's log
    void set_debug(bool on, glm::vec3 eye = glm::vec3(0.0f), float radius = 45.0f);
    bool debug(DebugView& out) const;          // the latest snapshot (false: none)
    // Tests: blocks until the thread has nothing left to do (or the time is up). Never in the game.
    bool wait_idle(int timeout_ms = 5000);

private:
    struct Pkg;
    struct Req { uint32_t id; glm::vec3 a, b; float r; bool strict; };
    struct Answer { std::vector<glm::vec3> pts; bool unmeshed = false, strict = false; glm::vec3 a{0.0f}, b{0.0f}; float r = 0.35f; };
    struct ObsTrack { Obstacle at; uint32_t world_ref = 0; int pkg = -1; uint32_t pkg_ref = 0; double t = -1e9; bool live = false; };

    void run();
    void step_round();
    void do_packages();
    void do_tiles();
    void do_streaming();
    void do_obstacles();
    void do_paths();
    void publish();
    int  pkg_at(glm::vec3 p, float margin = 0.5f) const;      // (thread) the package whose mesh is under p, or -1
    Answer solve(glm::vec3 a, glm::vec3 b);
    void obstacle_apply(ObsTrack& t, bool remove_only);

    // ---- shared with the game thread (inbox_m_)
    mutable std::mutex inbox_m_;
    std::condition_variable wake_;
    std::vector<Req> in_reqs_;
    std::vector<TileInput> in_tiles_;
    std::vector<glm::vec3> in_centres_; float in_want_ = 96.0f, in_keep_ = 160.0f;
    std::vector<Obstacle> in_obs_; bool in_obs_new_ = false;
    struct PkgOp { int kind; std::string id, file; glm::dmat4 frame; glm::vec4 plot; };
    std::vector<PkgOp> in_pkg_;
    bool in_drop_ = false;
    std::vector<int64_t> in_stale_;                           // invalidate_tiles
    bool dbg_on_ = false; glm::vec3 dbg_eye_{0.0f}; float dbg_r_ = 45.0f;

    // ---- the outbox (out_m_)
    mutable std::mutex out_m_;
    std::unordered_map<uint32_t, Answer> answers_;
    std::vector<std::pair<int, int>> wanted_;                 // nearest first
    std::vector<std::string> failed_pkgs_;                    // take_failed_packages
    std::unordered_set<int64_t> world_keys_;                  // tiles in the world's mesh
    struct PkgPub { glm::mat4 inv{1.0f}; glm::vec4 rect{0.0f}; };
    std::vector<PkgPub> pkg_pub_;
    std::shared_ptr<const std::vector<npc::CoverPoint>> cover_;
    std::vector<std::string> log_;
    Stats stats_;
    std::shared_ptr<const DebugView> dbg_;

    // ---- the meshes (mesh_m_: exclusive on the nav thread while it changes one; shared for the game's raycast)
    mutable std::shared_mutex mesh_m_;
    std::unique_ptr<NavMesh> world_;
    std::vector<std::unique_ptr<Pkg>> pkgs_;
    ::dtNavMeshQuery* world_gq_ = nullptr;                      // the game thread's query object on the world's mesh

    // ---- the nav thread's own
    std::thread th_;
    std::atomic<bool> quit_{false}, idle_{true};
    std::unordered_set<int64_t> stale_;                         // nav thread: world tiles to build anew (invalidate_tiles)
    bool cache_behind_ = false;                                 // nav thread: the last round left tile rebuilds waiting
    std::atomic<int> work_seq_{0};
    std::vector<glm::vec3> centres_; float want_ = 96.0f, keep_ = 160.0f;
    std::unordered_set<int64_t> handed_;                      // tiles handed to the game for their ground
    std::unordered_map<uint32_t, ObsTrack> obs_;
    std::vector<Obstacle> obs_list_;
    bool cover_dirty_ = true;
    std::vector<std::vector<glm::vec3>> recent_paths_;
    double busy_s_ = 0.0, busy_window_t_ = 0.0, dbg_t_ = 0.0;
    float tile_ms_sum_ = 0.0f; int tile_n_ = 0; float tile_ms_max_ = 0.0f;
    double path_us_sum_ = 0.0; int path_n_ = 0, path_unmeshed_ = 0, path_partial_ = 0;
    int cross_n_ = 0, cross_whole_n_ = 0;

    // ---- the game thread's own
    npc::NavQuery* fallback_ = nullptr;
    int cover_mesh_n_ = 0, cover_fb_n_ = 0;
    uint32_t next_id_ = 1;
    std::unordered_map<uint32_t, uint32_t> to_fallback_;      // our request -> the fallback's
    std::unordered_set<int64_t> handed_game_;
    std::vector<Obstacle> last_obs_;
};

}  // namespace vibe::nav
