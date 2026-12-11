// NAVIGATION IN THE GAME (2026-12-10; src/nav, docs/ARCHITECTURE.md "Navigation"): the navmesh thread (nav/nav_world.h)
// fed from the game thread, and given to whoever walks.
//
// EVERY FRAME (nav_tick, the host's or a game alone's - a client steps no NPC and needs no mesh):
//   centres    where the players are: tiles within 96 m are built, beyond 160 m freed;
//   ground     the tile the thread waits for: its ground sampled here, a few hundred samples a frame (kGatherMs) -
//              people_ground (the land and the pads as people see them), water (nobody walks there), the highways'
//              asphalt (a road area, dearer to walk on) - and the colliders over it (the level's and the packages');
//              then handed over (give_tile). The game thread never voxelises: that is the nav thread's;
//   obstacles  ten times a second: the NPC world's cars, the players' cars, the ambulances, the lorries, the road works'
//              vehicles, the packages' parked cars (nav_world.h: capped, throttled);
//   packages   once a second: every package whose sidecar is in and that has a baked navmesh (pkg_nav_list) - its mesh
//              read on the thread, its frame given again when the chart changes;
//   the people the shopping centre's walkers ask their paths of it (npc::World::set_nav / nav_site: the mall's site);
//   the fight  nav_query() is what people/wanted_world.cpp asks (nav_simple.h answers where no tile is).
// VIBE_NO_NAV=1: none of it (the fight on nav_simple, the people on their graphs). VIBE_NAV_DEBUG=1: the mesh round the
// player drawn (its outline yellow, its polygons' edges dim, cover points - low green, high blue - the latest paths
// magenta, the obstacles' footprints red) and every tile's build time in the log. VIBE_LOG_NAV=1: the log alone.
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/server_world.h"
#include "nav/nav_doors.h"
#include "engine/vk_engine/people/nav_simple.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/resource.h"
#include "engine/terrain.h"
#include "game/level.h"
#include "nav/nav_world.h"
#include "npc/npc.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace vibe {
bool crossing_at(float x, float z);      // places/crossings.cpp

namespace {

constexpr double kGatherMs = 0.04;              // the game thread's time a frame for a tile's ground
constexpr size_t kScanSlice = 12000;            // colliders looked at a frame for the tile being gathered (0.01 ms a thousand)

// The NPC world's walkers: where no mesh is, no way (they have their site's graph) - not the fight's fallback.
struct StrictNav final : public npc::NavQuery {
    nav::NavWorld* w = nullptr;
    uint32_t request_path(glm::vec3 a, glm::vec3 b, float r) override { return w->request_path_strict(a, b, r); }
    bool path_ready(uint32_t id, std::vector<glm::vec3>& out) override { return w->path_ready(id, out); }
    bool raycast_walkable(glm::vec3 a, glm::vec3 b) override { return w->raycast_walkable(a, b); }
    bool line_clear(glm::vec3 a, glm::vec3 b) override { return w->line_clear(a, b); }
    void cover_candidates(glm::vec3 c, float r, std::vector<npc::CoverPoint>& out) override { w->cover_candidates(c, r, out); }
};

struct NavGlue {
    std::unique_ptr<nav::NavWorld> w;
    NavSimple fb;                                // (the fight's answer where no tile is)
    StrictNav strict;
    // the tile being gathered
    bool on = false;
    nav::TileInput in;
    std::vector<uint8_t> wet, road;
    int next = 0;
    size_t scan = 0;                             // (how far through the colliders' lists)
    uint32_t chart = 0xFFFFFFFFu;
    std::unordered_map<std::string, glm::mat4> pkgs;      // the packages given, and the frame they were given with
    float pkg_t = 0.0f, obs_t = 0.0f, stat_t = 0.0f;
    std::unordered_map<std::string, int> lined;           // (the bakes' line-up check: tries so far; -1 done)
    std::unordered_map<int64_t, uint8_t> seen;            // (the debug view's depth test: a point's ray from the eye - 1 clear, 2 hidden)
    glm::vec3 seen_eye{1e9f};
    bool npc_wired = false;
    npc::World* npc_was = nullptr;
    // what it costs the game thread
    double us_sum = 0.0, us_max = 0.0; int frames = 0;
    size_t aabbs_seen = 0;
    // the colliders a tile was gathered from: the packages' set as it was (its changes are looked for box by box), the
    // level's count
    uint64_t col_gen = ~0ull; size_t lvl_n = 0;
    std::vector<collision::AABB> cols_prev;
    struct Retry { int tries = 0; float wait = 0.0f; };
    std::unordered_map<std::string, Retry> pkg_retry;     // (packages whose baked navmesh could not be read: given again later)
};
NavGlue& ng() { static NavGlue g; return g; }
bool off() { static const bool o = std::getenv("VIBE_NO_NAV") != nullptr; return o; }          // VIBE_NO_NAV=1: no navmesh (the fight on nav_simple, the people on their graphs)
bool dbg() { static const bool d = std::getenv("VIBE_NAV_DEBUG") != nullptr; return d; }       // VIBE_NAV_DEBUG=1: the navmesh round the player drawn, its paths, cover, obstacles; tile build times in the log
bool lg() { static const bool l = dbg() || std::getenv("VIBE_LOG_NAV") != nullptr; return l; }  // VIBE_LOG_NAV=1: every tile's build time and a line of the nav's costs every 10 s
double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace

// At shutdown (VulkanEngine::shutdown, before anything it asks is taken down): the nav thread is joined. It was joined
// only when this file's statics went, after main - and nav_build.cpp's compressor, made later, went before it while
// the thread could still be packing a tile. The glue stays (the NPC world and the fight hold its pointers).
void nav_shutdown() {
    NavGlue& G = ng();
    if (G.w) G.w->stop();
}

npc::NavQuery* VulkanEngine::nav_query() {
    NavGlue& G = ng();
    return G.w ? static_cast<npc::NavQuery*>(G.w.get()) : nullptr;
}

void VulkanEngine::nav_tick(float dt) {
    if (off()) return;
    if (net_ && net_->role() == net::Role::Client) return;          // (the host's: a client has no NPC to walk)
    NavGlue& G = ng();
    const double t0 = now_ms();
    if (!G.w) {
        G.w = std::make_unique<nav::NavWorld>();
        G.w->set_fallback(&G.fb);
        G.strict.w = G.w.get();
        G.w->start();
        log::infof("[nav] the navmesh thread is running (tiles %.0f m, voxels %.2f x %.2f m, walker %.2f m round)", double(nav::kTile), double(nav::kCs), double(nav::kCh), double(nav::kAgentRadius));
    }
    nav::NavWorld& W = *G.w;
    // VIBE_NAV_TOUR=<frame>,<x>,<z>,<yaw>;... (a test run: the player put at each place at its frame - one run that looks at
    // several places: the beach bar's crowd, the station, a fight) - the camera's hold (VIBE_TEST_HOLD) is off with it: it pinned
    // the player where he began (game_loop_test.cpp)
    if (static const char* tour = std::getenv("VIBE_NAV_TOUR"); tour) {
        for (const char* q = tour; q && *q; q = std::strchr(q, ';'), q = q ? q + 1 : q) {
            int at = 0; float x = 0.0f, z = 0.0f, yaw = 0.0f;
            if (std::sscanf(q, "%d,%f,%f,%f", &at, &x, &z, &yaw) < 3 || int(frame_number_) != at) continue;
            if (jeep_driving() || jeep_ride_ >= 0) jeep_use(true);
            player_.position = glm::vec3(x, car_ground(x, z) + game::Player::kHalfExtents.y + 0.15f, z);
            player_.velocity = glm::vec3(0.0f); prev_player_position_ = player_.position; player_.yaw = yaw; player_.pitch = -0.12f;
            log::infof("[nav] tour: the player put at (%.0f, %.1f, %.0f) at frame %d", double(x), double(player_.position.y), double(z), at);
        }
    }
    // the fallback: the physics' rays and the standing cars (what the fight had before)
    G.fb.phys = physics_.get(); G.fb.views = &npc_views_;
    if (!G.fb.ground) G.fb.ground = [this](float x, float z) { return car_ground(x, z); };
    G.fb.tick();

    // ---- the chart: the world's tiles are in it
    if (globe::chart_serial() != G.chart) {
        if (G.chart != 0xFFFFFFFFu) { W.drop_world(); G.pkgs.clear(); }       // (packages: given again with their new frames)
        G.chart = globe::chart_serial(); G.on = false;
        G.cols_prev.clear(); G.col_gen = ~0ull;      // (every box is another one in the new chart; no tile is built yet)
    }

    // ---- THE COLLIDERS CHANGED (the 2026-12-10 review). A world tile is built once, from the boxes that stood on it
    //      that frame: one built before a package's sidecar came kept no trace of its walls - paths ran through them
    //      until the player went 160 m away and came back. And the gather of one tile runs over many frames, by its
    //      place in the two lists: a sidecar that came (or a replant of the level's list) in between made it skip
    //      boxes or take them twice. Now: when the packages' set changes, the tiles under every box that is new, gone
    //      or moved (a burst glass sheet) are built anew (NavWorld::invalidate_tiles), and the gather under way
    //      starts its boxes again. Looked at box by box: the set is a few ten thousand, the change is rare.
    {
        const uint64_t gen = pkg_colliders_gen();
        const size_t lvl = world_.aabbs.size();
        if (gen != G.col_gen || lvl != G.lvl_n) {
            if (G.on) { G.scan = 0; G.in.boxes.clear(); }
            if (gen != G.col_gen) {
                const std::vector<collision::AABB>& now = pkg_colliders();
                std::unordered_set<int64_t> keys;
                const auto mark = [&](const collision::AABB& b) {
                    if (!(b.max.x - b.min.x < 800.0f) || !(b.max.z - b.min.z < 800.0f)) return;      // (no real box; and not a NaN)
                    for (int z = nav::tile_of(b.min.z - 1.0f); z <= nav::tile_of(b.max.z + 1.0f); ++z)
                        for (int x = nav::tile_of(b.min.x - 1.0f); x <= nav::tile_of(b.max.x + 1.0f); ++x) keys.insert(nav::tile_key(x, z));
                };
                if (W.stats().world_tiles > 0) {      // (none built: nothing to build anew - the start, a new chart)
                    const size_t both = std::min(now.size(), G.cols_prev.size());
                    for (size_t i = 0; i < both; ++i)
                        if (now[i].min != G.cols_prev[i].min || now[i].max != G.cols_prev[i].max) { mark(now[i]); mark(G.cols_prev[i]); }
                    for (size_t i = both; i < now.size(); ++i) mark(now[i]);
                    for (size_t i = both; i < G.cols_prev.size(); ++i) mark(G.cols_prev[i]);
                }
                std::vector<std::pair<int, int>> tiles;
                for (int64_t k : keys) tiles.push_back({ nav::key_tx(k), nav::key_tz(k) });
                W.invalidate_tiles(tiles);
                if (lg() && !tiles.empty()) log::infof("[nav] the packages' colliders changed (%zu boxes, %zu before): %zu tiles to build anew where they are built", now.size(), G.cols_prev.size(), tiles.size());
                G.cols_prev = now;
            }
            G.col_gen = gen; G.lvl_n = lvl;
        }
    }

    // ---- the centres: every player
    {
        std::vector<glm::vec3> c;
        const float half = game::Player::kHalfExtents.y;
        c.push_back(player_.position - glm::vec3(0.0f, half, 0.0f));
        if (mp_) for (const MpAvatar& a : mp_->avatars) if (a.id && a.present) c.push_back(glm::vec3(a.st.px, a.st.py - half, a.st.pz));
        W.set_centres(c);
    }

    // ---- a tile's ground, a slice a frame
    if (!G.on) {
        int tx = 0, tz = 0;
        if (W.tile_wanted(tx, tz)) {
            G.on = true; G.next = 0;
            G.in = nav::TileInput{}; G.in.tx = tx; G.in.tz = tz;
            const glm::vec4 r = nav::tile_input_rect(tx, tz);
            nav::Ground& g = G.in.ground;
            g.step = 1.0f; g.x0 = std::floor(r.x); g.z0 = std::floor(r.y);
            g.nx = int(std::ceil(r.z - g.x0)) + 1; g.nz = int(std::ceil(r.w - g.z0)) + 1;
            g.h.assign(size_t(g.nx) * size_t(g.nz), 0.0f);
            G.wet.assign(g.h.size(), 0); G.road.assign(g.h.size(), 0);
            G.scan = 0;
            G.aabbs_seen = world_.aabbs.size() + pkg_colliders().size();
        }
    }
    if (G.on) {
        nav::Ground& g = G.in.ground;
        const int n = g.nx * g.nz;
        const double tg = now_ms();
        // the colliders over it - the level's, then the packages' - kScanSlice a frame (there are tens of thousands)
        const std::vector<collision::AABB>* lists[2] = { &world_.aabbs, &pkg_colliders() };
        const size_t total = lists[0]->size() + lists[1]->size();
        if (G.scan < total) {
            const glm::vec4 r = nav::tile_input_rect(G.in.tx, G.in.tz);
            const size_t end = std::min(total, G.scan + kScanSlice);
            for (; G.scan < end; ++G.scan) {
                const bool first = G.scan < lists[0]->size();
                const collision::AABB& b = first ? (*lists[0])[G.scan] : (*lists[1])[G.scan - lists[0]->size()];
                if (b.max.x >= r.x && b.min.x <= r.z && b.max.z >= r.y && b.min.z <= r.w) G.in.boxes.push_back({ b.min, b.max, nav::kAreaPaved, !first && pkg_collider_see(G.scan - lists[0]->size()) });
            }
        }
        while (G.scan >= total && G.next < n) {
            for (int k = 0; k < 8 && G.next < n; ++k, ++G.next) {
                const int i = G.next % g.nx, j = G.next / g.nx;
                const float x = g.x0 + float(i) * g.step, z = g.z0 + float(j) * g.step;
                const float h = people_ground(x, z);
                g.h[size_t(G.next)] = h;
                G.wet[size_t(G.next)] = h < rt_.water_level + 0.3f;
                G.road[size_t(G.next)] = world_highway_distance(x, z) < 5.0f && !crossing_at(x, z);      // (a zebra is no road to a walker: places/crossings.cpp - paths route over them)
            }
            if (now_ms() - tg > kGatherMs) break;
        }
        if (G.scan >= total && G.next >= n) {
            g.area.assign(size_t(g.nx - 1) * size_t(g.nz - 1), nav::kAreaGround);
            for (int j = 0; j + 1 < g.nz; ++j)
                for (int i = 0; i + 1 < g.nx; ++i) {
                    const size_t s[4] = { size_t(j) * size_t(g.nx) + size_t(i), size_t(j) * size_t(g.nx) + size_t(i + 1), size_t(j + 1) * size_t(g.nx) + size_t(i), size_t(j + 1) * size_t(g.nx) + size_t(i + 1) };
                    uint8_t& a = g.area[size_t(j) * size_t(g.nx - 1) + size_t(i)];
                    if (G.wet[s[0]] || G.wet[s[1]] || G.wet[s[2]] || G.wet[s[3]]) a = nav::kAreaNull;
                    else if (G.road[s[0]] || G.road[s[1]] || G.road[s[2]] || G.road[s[3]]) a = nav::kAreaRoad;
                }
            W.give_tile(std::move(G.in));
            G.on = false;
        }
    }

    // ---- obstacles, ten times a second
    if ((G.obs_t -= dt) <= 0.0f) {
        G.obs_t = 0.1f;
        std::vector<nav::Obstacle> obs;
        for (const npc::View& v : npc_views_) {
            if (v.kind != npc::Kind::Car || v.hidden) continue;
            const float hl = (v.style & npc::kCarBus) ? 6.0f : 2.35f;
            obs.push_back({ 1000u + uint32_t(v.id), v.pos + glm::vec3(0.0f, 0.7f, 0.0f), v.yaw, glm::vec3(1.02f, 1.0f, hl), std::abs(v.speed) > 0.5f });
        }
        std::vector<npc::Obstacle> o2;
        for (size_t i = 0; i < jeep_all_.size(); ++i) {
            const JeepState& J = *jeep_all_[i];
            if (!J.loaded || !J.posed) continue;
            float hx, z0, z1; J.body_box(hx, z0, z1);
            npc::Obstacle o;
            o.id = uint32_t(i);
            o.pos = glm::vec3(J.st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
            const glm::vec3 f = -glm::vec3(J.st.body[2]);
            o.yaw = std::atan2(f.x, -f.z);
            if (std::isfinite(J.st.velocity.x + J.st.velocity.z)) o.vel = J.st.velocity;
            o.half_w = hx; o.half_l = 0.5f * (z1 - z0);
            o2.push_back(o);
        }
        const size_t own = o2.size();
        medic_obstacles(o2); quarry_obstacles(o2); works_obstacles(o2);
        for (size_t i = 0; i < o2.size(); ++i) {
            const npc::Obstacle& o = o2[i];
            if (o.hole) continue;
            obs.push_back({ (i < own ? 100000u : 200000u) + o.id + uint32_t(i) * 7919u, o.pos + glm::vec3(0.0f, 0.3f, 0.0f), o.yaw, glm::vec3(o.half_w, 1.0f, o.half_l), glm::length(o.vel) > 0.5f });
        }
        // DOORS (round 2): a building's door that stands shut blocks - unless people open it as they come (automatic, or the
        // NPC world's: npc/door.h) and it is not locked; an open one does not. A car's front door that stands open blocks
        // beside the car (its leaf, a metre long). Within 150 m of the player; the thread keeps the nearest.
        {
            const server::World& SW = srv_world();
            for (size_t k = 0; k < SW.doors.size(); ++k) {
                if (!nav::door_blocks(SW.doors[k].def, SW.doors[k].st) || glm::distance(SW.doors[k].mid, player_.position) > 150.0f) continue;
                obs.push_back(nav::door_obstacle(SW.doors[k].def, 0x50000000u + uint32_t(k)));
            }
            for (size_t i = 0; i < jeep_all_.size(); ++i) {
                const JeepState& J = *jeep_all_[i];
                if (!J.loaded || !J.posed) continue;
                for (int k = 0; k < 2; ++k) {
                    if (J.door[k] < 0.3f || J.n_door[k] == 0) continue;
                    const float a = J.door[k] * J.door_open_rad, sx = J.door_hinge[k].x < 0.0f ? -1.0f : 1.0f;
                    const glm::vec3 leaf(sx * std::sin(a), 0.0f, std::cos(a));                 // (the car's frame: shut, the leaf runs back, +z)
                    const glm::vec3 mid = glm::vec3(J.st.body * glm::vec4(J.door_hinge[k] + leaf * 0.5f, 1.0f));
                    const glm::vec3 w = glm::vec3(J.st.body * glm::vec4(leaf, 0.0f));
                    obs.push_back({ 0x60000000u + uint32_t(i * 2 + size_t(k)), mid, std::atan2(w.x, -w.z), glm::vec3(0.15f, 0.8f, 0.5f), false });
                }
            }
        }
        // the packages' parked cars (their bakes have none)
        uint32_t k = 0;
        std::vector<PkgNav> pn;
        pkg_nav_list(pn);
        for (const PkgNav& p : pn) {
            const float fy = std::atan2(p.X[0][0], -p.X[0][2]) - 1.5707963f;      // (the frame's turn)
            for (const glm::vec4& c : p.cars)
                obs.push_back({ 0x40000000u + (k++), glm::vec3(p.X * glm::vec4(glm::vec3(c), 1.0f)) + glm::vec3(0.0f, 0.7f, 0.0f), c.w + fy, glm::vec3(0.92f, 1.0f, 2.35f), false });
        }
        W.set_obstacles(obs);
    }

    // ---- packages, once a second
    if ((G.pkg_t -= dt) <= 0.0f) {
        G.pkg_t = 1.0f;
        std::vector<PkgNav> pn;
        pkg_nav_list(pn);
        // (a baked navmesh that could not be read - the file not fetched yet - was listed as given and never given again:
        //  the package had no mesh for the session. Given again 5, 10, 15, 20 s later; after five tries it is left.)
        for (const std::string& id : W.take_failed_packages()) {
            NavGlue::Retry& r = G.pkg_retry[id];
            if (++r.tries >= 5) { log::warnf("[nav] the package %s's navmesh could not be read in %d tries: it has none this session", id.c_str(), r.tries); continue; }
            r.wait = 5.0f * float(r.tries);
            G.pkgs.erase(id);
        }
        std::unordered_map<std::string, glm::mat4> now;
        for (const PkgNav& p : pn) {
            const auto it = G.pkgs.find(p.id);
            if (it == G.pkgs.end()) {
                if (const auto rt = G.pkg_retry.find(p.id); rt != G.pkg_retry.end() && (rt->second.wait -= 1.0f) > 0.0f) continue;      // (not yet: and not listed, so it is given when its time comes)
            }
            now[p.id] = p.X;
            if (it == G.pkgs.end()) W.add_package(p.id, p.root + "/" + p.navmesh, glm::dmat4(p.X), p.plot);
            else if (it->second != p.X) W.move_package(p.id, glm::dmat4(p.X));
        }
        for (const auto& kv : G.pkgs) if (!now.count(kv.first)) W.remove_package(kv.first);
        G.pkgs.swap(now);
        // THE BAKES' LINE-UP CHECK (round 2): once a package's mesh is in, the tops of its widest colliders (where the game put
        // them in the chart) are looked for on its mesh (carried by its frame): a bake that lines up has most of them.
        bool want = false;
        for (const auto& kv : G.pkgs) want = want || G.lined[kv.first] >= 0;
        if (want) {
            std::vector<PkgNav> pp;
            pkg_nav_list(pp, true);
            for (const PkgNav& p : pp) {
                int& tries = G.lined[p.id];
                if (tries < 0) continue;
                int on = 0, asked = 0; double dy = 0.0;
                for (const glm::vec3& q : p.probes) {
                    glm::vec3 m;
                    ++asked;
                    if (W.nearest_on_package(p.id, q + glm::vec3(0.0f, 0.1f, 0.0f), m, 0.8f) && std::abs(m.y - q.y) < 0.5f) { ++on; dy += double(m.y - q.y); }
                }
                if (on == 0 && ++tries < 15) continue;              // (its mesh not in yet: again in a second)
                tries = -1;
                log::infof("[nav] the package %s's bake lines up: %d of %d floors on its mesh (%.2f m above them on the mean)%s", p.id.c_str(), on, asked, on ? dy / on : 0.0,
                           asked && on * 2 < asked ? " - FEW: is its frame right, or its bake old?" : "");
            }
        }
    }

    // ---- the NPC world's walkers: the people of every site walk by the navmesh where it is (round 2: not only the mall's)
    if (npc_.get() != G.npc_was) { G.npc_was = npc_.get(); G.npc_wired = false; }
    if (npc_ && !G.npc_wired && !npc_->replica()) {
        G.npc_wired = true;
        npc_->set_nav(&G.strict);
        // (the site files as npc_world.cpp gave them to add_site / load_site)
        static const char* kSiteNavs[] = { "assets/gasstation/gasstation.nav", "assets/places/beach/beach.nav", "assets/office/office.nav", "assets/rocket/site.nav",
            "assets/rocket/gate.nav", "assets/places/airfield/airfield.nav", "assets/places/quarry/quarry.nav", "assets/places/works_depot/depot.nav",
            "assets/places/shoreside/shoreside.nav", "assets/places/power_station/station.nav", "pkg:spotting/spotting.nav", "pkg:mall/mall.nav" };
        std::string on;
        for (const char* s : kSiteNavs) {
            const std::string f = std::strncmp(s, "pkg:", 4) == 0 ? res::resolve(s) : std::string(s);
            if (!f.empty() && npc_->nav_site(f)) on += std::string(on.empty() ? "" : ", ") + s;
        }
        log::infof("[nav] the people of these sites walk by the navmesh: %s", on.empty() ? "none (no site in the NPC world)" : on.c_str());
    }

    // ---- the debug view, the log, the costs
    if (dbg()) {
        W.set_debug(true, player_.position, 45.0f);
        if (!pending_screenshot_path_.empty()) pending_shot_ui_ = true;      // (a test view's picture keeps the overlay: what it is for)
    }
    for (const std::string& l : W.take_log()) if (lg() || l.find("package") != std::string::npos || l.find("not") != std::string::npos) log::infof("%s", l.c_str());
    const double us = (now_ms() - t0) * 1000.0;
    G.us_sum += us; G.us_max = std::max(G.us_max, us); ++G.frames;
    if ((G.stat_t -= dt) <= 0.0f) {
        G.stat_t = 10.0f;
        if (lg() && G.frames > 0) {
            const nav::Stats s = W.stats();
            npc::World::NavCount nc;
            if (npc_) nc = npc_->nav_count();
            log::infof("[nav] game thread %.3f ms a frame (worst %.3f); nav thread busy %.1f %%; world tiles %d (built %d, %.1f ms mean, %.1f worst), packages %d (%d tiles), "
                       "obstacles %d, paths %d (%.0f us mean, %d without a mesh, %d partial), %.1f MB; colliders looked at %zu; NPC walks by the mesh %d (no way %d, late %d, walking now %d); crowd %d walkers, %.1f us a step of the NPC world (%d velocities picked); ways as curves %d planned, %.1f us a step of the NPC world (plan, follow, walk ahead); cover asked %d times of the mesh, %d of the fallback; package edges crossed %d (%d on one world path)",
                       G.us_sum / 1000.0 / G.frames, G.us_max / 1000.0, double(s.busy) * 100.0, s.world_tiles, s.tiles_built, double(s.tile_ms_mean), double(s.tile_ms_max),
                       s.package_meshes, s.package_tiles, s.obstacles, s.paths, double(s.path_us_mean), s.paths_unmeshed, s.paths_partial, double(s.bytes) / 1048576.0,
                       G.aabbs_seen, nc.paths, nc.no_way, nc.late, nc.walking, nc.crowd, double(nc.crowd_us), nc.crowd_calls, nc.walk_plans, double(nc.walk_us), s.cover_mesh, s.cover_fallback, s.crossings, s.crossings_whole);
        }
        G.us_sum = 0.0; G.us_max = 0.0; G.frames = 0;
    }
}

void VulkanEngine::nav_debug_draw() {
    if (!dbg()) return;
    if (!pending_screenshot_path_.empty()) pending_shot_ui_ = true;      // (a test view's picture keeps the overlay: what it is for)
    NavGlue& G = ng();
    if (!G.w) return;
    nav::DebugView v;
    if (!G.w->debug(v)) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const auto scr = [&](glm::vec3 p, ImVec2& out) {
        const glm::vec4 c = last_view_proj_ * glm::vec4(p, 1.0f);
        if (c.w < 0.3f) return false;
        out = ImVec2((c.x / c.w * 0.5f + 0.5f) * ds.x, (c.y / c.w * 0.5f + 0.5f) * ds.y);
        return std::abs(c.x / c.w) < 1.5f && std::abs(c.y / c.w) < 1.5f;
    };
    // DEPTH-TESTED (round 2): a line is drawn when both its ends can be seen from the eye - a ray of the physics' solids from the
    // eye to each end (cached by the end's place, 25 cm; forgotten when the eye moves half a metre; at most kDbgRays new rays a
    // frame - an end not asked yet is not drawn). VIBE_NAV_DEBUG=xray: drawn through everything, as before.
    constexpr int kDbgRays = 2500;
    static const bool xray = [] { const char* e = std::getenv("VIBE_NAV_DEBUG"); return e && std::strcmp(e, "xray") == 0; }();
    const glm::vec3 eye = current_frame_view_.eye_pos;
    if (glm::distance(eye, G.seen_eye) > 0.5f) { G.seen.clear(); G.seen_eye = eye; }
    int rays = 0;
    const auto vis = [&](glm::vec3 p) {
        if (xray || !physics_) return true;
        const int64_t k = (int64_t(std::lround(p.x * 4.0f)) & 0x1FFFFF) | ((int64_t(std::lround(p.y * 4.0f)) & 0x1FFFFF) << 21) | ((int64_t(std::lround(p.z * 4.0f)) & 0x1FFFFF) << 42);
        if (const auto it = G.seen.find(k); it != G.seen.end()) return it->second == 1;
        if (rays >= kDbgRays) return false;
        ++rays;
        const glm::vec3 q = p + glm::vec3(0.0f, 0.3f, 0.0f), d = q - eye;
        const float l = glm::length(d);
        const bool clear = l < 0.5f || !physics_->raycast_static(eye, d / l, l - 0.35f).hit;
        G.seen[k] = clear ? 1 : 2;
        return clear;
    };
    const glm::vec3 up(0.0f, 0.08f, 0.0f);
    const auto lines = [&](const std::vector<glm::vec3>& L, ImU32 col, float w) {
        for (size_t i = 0; i + 1 < L.size(); i += 2) { ImVec2 a, b; if (vis(L[i]) && vis(L[i + 1]) && scr(L[i] + up, a) && scr(L[i + 1] + up, b)) dl->AddLine(a, b, col, w); }
    };
    lines(v.inner, IM_COL32(60, 200, 255, 70), 1.0f);
    lines(v.border, IM_COL32(255, 220, 40, 220), 2.0f);
    for (const npc::CoverPoint& c : v.cover) {
        ImVec2 a, b;
        if (!vis(c.pos) || !scr(c.pos + glm::vec3(0.0f, 0.15f, 0.0f), a) || !scr(c.pos + glm::vec3(0.0f, 0.15f, 0.0f) + c.normal * 0.5f, b)) continue;
        const ImU32 col = c.low ? IM_COL32(60, 255, 90, 230) : IM_COL32(70, 120, 255, 230);
        dl->AddCircleFilled(a, 3.5f, col); dl->AddLine(a, b, col, 1.5f);
    }
    for (const auto& p : v.paths)
        for (size_t i = 0; i + 1 < p.size(); ++i) { ImVec2 a, b; if (vis(p[i]) && vis(p[i + 1]) && scr(p[i] + glm::vec3(0.0f, 0.25f, 0.0f), a) && scr(p[i + 1] + glm::vec3(0.0f, 0.25f, 0.0f), b)) dl->AddLine(a, b, IM_COL32(255, 60, 230, 230), 2.5f); }
    for (const nav::Obstacle& o : v.obstacles) {
        const glm::vec3 f(std::sin(o.yaw), 0.0f, -std::cos(o.yaw)), r(std::cos(o.yaw), 0.0f, std::sin(o.yaw));
        const glm::vec3 base(o.pos.x, o.pos.y - o.half.y + 0.1f, o.pos.z);
        const glm::vec3 c4[4] = { base + f * o.half.z + r * o.half.x, base + f * o.half.z - r * o.half.x, base - f * o.half.z - r * o.half.x, base - f * o.half.z + r * o.half.x };
        for (int k = 0; k < 4; ++k) { ImVec2 a, b; if (scr(c4[k], a) && scr(c4[(k + 1) % 4], b)) dl->AddLine(a, b, IM_COL32(255, 50, 40, 230), 2.0f); }
    }
    const nav::Stats s = G.w->stats();
    char t[260];
    std::snprintf(t, sizeof(t), "NAV  tiles %d + %d (packages %d)  obstacles %d  paths %d (%.0f us)  busy %.0f%%  %.1f MB", s.world_tiles, s.package_tiles, s.package_meshes, s.obstacles, s.paths, double(s.path_us_mean), double(s.busy) * 100.0, double(s.bytes) / 1048576.0);
    dl->AddText(ImVec2(12.0f, ds.y - 26.0f), IM_COL32(255, 230, 120, 255), t);
}

}  // namespace vibe
