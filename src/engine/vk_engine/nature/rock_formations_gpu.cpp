// Rock formations, the engine's side: the kit's meshes on the GPU, which formations are drawn
// at which level of detail, their colliders (the rule and the kit's file: rock_formations.cpp).
//
// STREAMED. The list of formations is a few numbers each (rockf::instances()). Once a frame
// (rockf_poll, from game_loop.cpp) every formation is given a level by its distance from the
// eye - level 0 within 55 m, 1 within 170 m, 2 within 900 m, none beyond (each a little further
// on the way out, so nothing flickers at a border). A piece's level is put on the GPU (mesh +
// ray-tracing structure) when a formation first wants it, one a frame, and given back when no
// formation has used it for fifteen seconds. What is drawn is a list of mesh parts that share
// the kit's buffers and carry the formation's place (CastleMeshGpu::xf) - the static mesh path
// draws, shadows and traces them like any other part (mesh_parts_now, castle_mesh.cpp), and
// the screen-space displacement pass moves their pixels (LevelMesh::ssdm).
// Home's chart only.
#include "engine/vk_engine/internal.h"
#include "engine/jobs.h"
#include "engine/mesh_lod.h"
#include "engine/world_places.h"
#include "engine/cpu_prof.h"
#include <chrono>
#include <future>
#include "engine/vk_engine/state/rock_formations.h"
#include "engine/vk_engine/rock_sandstone.h"
#include "engine/highway.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/terrain.h"
#include "engine/road.h"
#include "engine/globe.h"
#include "engine/water_course.h"
#include "engine/static_cells.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>

namespace vibe {

namespace {
constexpr float kIn[3]  = { 55.0f, 170.0f, 900.0f };     // a level is taken within this distance ...
constexpr float kOut[3] = { 66.0f, 195.0f, 1000.0f };    // ... and kept to this
constexpr uint32_t kIdleFrames = 900;                    // an unused level is given back after this
constexpr float kBodyReach = 70.0f;                      // formations this near the player stand in the physics world
constexpr float kWalkReach = 14.0f;                      // ... and this near, the walker's triangles
constexpr float kWalkAhead = 48.0f;                      // ... which are made on a worker from this far out

// A LEVEL'S COARSER FORMS ARE MADE BEFORE IT IS (2026-12-01). make_mesh_part hashes the level's
// mesh and reads - the first time ever: makes - its levels of detail: 25 ms for a big rock, up
// to 110 ms new, on the game thread, for every level that came into range: the stalls of a drive
// along the river. A long job (jobs.h) does that part first (mesh_lod.h prepare_mesh_lods); the
// game thread makes the level when the job is done, a frame or a few later. One at a time.
struct LodPrep {
    jobs::Group job;
    bool busy = false;
    int  piece = -1, level = -1;
    int  idle = 0;                 // frames since it was done and nobody took it (then it is let go)
};
LodPrep g_prep;

// (k: the formation's reach - tall pieces hold their levels further out; never past the far plane)
// (far2: how far this formation's coarsest level is drawn - by its size, to the trees' range: rockf_poll)
// (a piece whose far range is under the next levels' borders - the shore kit's cobbles and sticks,
//  far2 = 130 x their size - is not drawn past it at all)
int level_for(float d, const float* lim, float k, float far2) { if (d >= far2) return -1; return d < lim[0] * k ? 0 : (d < lim[1] * k ? 1 : 2); }

// THE STONES AT THE WATERLINE (2026-11-29, the owner at the pool below the fall: "the water / foam is not
// going round those 2 stones"). A formation in the water was ONE obstacle - a circle of 0.75 x half its box
// round its middle - and a formation of two or three stones is a box of 5 - 6 m: the water parted round a
// 2.4 m circle centred between the stones and ran straight through the stones themselves. Here the
// formation's collision surface is cut at the water's surface: the points where its triangles' edges cross
// the plane, linked into islands (points within 20 cm: two stones a hand apart are two), each island its own obstacle - its middle and its
// size at the waterline. False: nothing crosses (the formation lies under the water or stands clear of it).
bool waterline_piers(const rockf::Inst& in, float ss, bool lg) {
    tricol::Mesh m;
    rockf::collision_mesh(in, m);
    std::vector<glm::vec2> pts;
    for (size_t t = 0; t + 2 < m.v.size(); t += 3)
        for (int e = 0; e < 3; ++e) {
            const glm::vec3 a = m.v[t + size_t(e)], b = m.v[t + size_t((e + 1) % 3)];
            if ((a.y - ss) * (b.y - ss) >= 0.0f) continue;
            const glm::vec3 p = glm::mix(a, b, (ss - a.y) / (b.y - a.y));
            pts.emplace_back(p.x, p.z);
        }
    if (pts.size() < 3) return false;
    if (pts.size() > 3000) {      // (a big piece: every k-th point is plenty for its outline)
        std::vector<glm::vec2> s;
        const size_t k = pts.size() / 3000 + 1;
        for (size_t i = 0; i < pts.size(); i += k) s.push_back(pts[i]);
        pts.swap(s);
    }
    // islands: union-find over the pairs nearer than 20 cm
    std::vector<int> par(pts.size());
    for (size_t i = 0; i < par.size(); ++i) par[i] = int(i);
    auto find = [&](int i) { while (par[size_t(i)] != i) { par[size_t(i)] = par[size_t(par[size_t(i)])]; i = par[size_t(i)]; } return i; };
    for (size_t i = 0; i < pts.size(); ++i)
        for (size_t j = i + 1; j < pts.size(); ++j)
            if (glm::dot(pts[i] - pts[j], pts[i] - pts[j]) < 0.2f * 0.2f) {
                const int a = find(int(i)), b = find(int(j));
                if (a != b) par[size_t(a)] = b;
            }
    std::vector<int> root(pts.size());
    for (size_t i = 0; i < pts.size(); ++i) root[i] = find(int(i));
    bool any = false;
    std::vector<char> done(pts.size(), 0);
    for (size_t i = 0; i < pts.size(); ++i) {
        if (done[size_t(root[i])]) continue;
        done[size_t(root[i])] = 1;
        glm::vec2 lo(1e30f), hi(-1e30f);
        int n = 0;
        for (size_t j = 0; j < pts.size(); ++j)
            if (root[j] == root[i]) { lo = glm::min(lo, pts[j]); hi = glm::max(hi, pts[j]); ++n; }
        if (n < 3) continue;
        const glm::vec2 c = 0.5f * (lo + hi);
        float dm = 0.0f, dx = 0.0f;
        for (size_t j = 0; j < pts.size(); ++j)
            if (root[j] == root[i]) { const float d = glm::distance(pts[j], c); dm += d; dx = std::max(dx, d); }
        dm /= float(n);
        const float r = 0.5f * (dm + dx) * 0.95f;      // (between its mean and widest: an outline is seldom round)
        if (r < 0.08f) continue;
        river_pier_add(c, r);
        any = true;
        if (lg) log::infof("[piers]   a stone at the waterline (%.1f, %.1f) radius %.2f", c.x, c.y, r);
    }
    return any;
}
}

void VulkanEngine::rockf_poll() {
    static const bool off = std::getenv("VIBE_NO_ROCK_FORMATIONS") != nullptr;
    if (off) return;
    if (rockf_) {
        for (auto it = rockf_->retired.begin(); it != rockf_->retired.end();) {
            if (--it->first > 0) { ++it; continue; }
            destroy_mesh_parts(it->second);
            it = rockf_->retired.erase(it);
        }
    }
    if (!highway::ready() || !scene_desc_set_ || !launch_site_placed_ || terrain_data_.heights.empty()) return;
    if (!rockf_) rockf_ = new RockfState();
    RockfState& R = *rockf_;
    if (!globe::current().home) {
        if (!R.draw.empty()) { R.draw.clear(); R.tris = 0; std::fill(R.level.begin(), R.level.end(), int8_t(-1)); ++hw_gen_; }
        rockf_drop_colliders();
        // (a cliff cell still being made read the home chart's ground: let it finish and drop it, else
        //  its walls - made on the ground of the chart left behind - were taken in back home)
        rockf::cliff_wait();
        rockf::sand_wait();
        return;
    }
    if (!R.tried) {
        R.tried = true;
        R.ok = rockf::load_kit("assets/rocks/kit.rockf");
        if (!R.ok) { log::warnf("[rocks] assets/rocks/kit.rockf missing or not understood - no rock formations (tools/rocks/make_formations.py makes it)"); return; }
        // the shore kit (cobbles, driftwood, shingle slabs) as a second kit after it (rock_formations.cpp place_shore)
        if (!std::getenv("VIBE_NO_SHORE_KIT") && !rockf::load_kit("assets/shore/shore.rockf", true))
            log::warnf("[rocks] assets/shore/shore.rockf missing or not understood - no shore kit (tools/shore/make_shore_kit.py makes it)");
        // the cliff walls' kit as a third (rock_cliffs.cpp: steep ground round the camera)
        if (!std::getenv("VIBE_NO_CLIFF_WALLS") && !rockf::load_cliff_kit("assets/cliffs/cliffs.rockf"))
            log::warnf("[rocks] assets/cliffs/cliffs.rockf missing or not understood - no cliff walls (tools/rocks/make_formations.py --set cliffs makes it)");
        // the big river rocks as a fourth (rock_formations.cpp place_river_big_rocks; its bake follows the
        // cliffs' in rock_bake.cpp - only after a cliff kit that loaded, so the two orders agree)
        if (!std::getenv("VIBE_NO_RIVER_BIG_ROCKS") && (std::getenv("VIBE_NO_CLIFF_WALLS") || rockf::cliff_base() >= 0)) {
            int rb = -1;
            if (!rockf::load_kit("assets/rocks/river.rockf", true, &rb))
                log::warnf("[rocks] assets/rocks/river.rockf missing or not understood - the river's big rocks fall back to the kit's boulders (tools/rocks/make_formations.py --set river makes it)");
            // the water-worn rocks as a fifth (make_formations.py --set worn; rock_formations.cpp
            // place_river_worn: what stands by the river is smooth and banded). Its bake follows the
            // river rocks' (rock_bake.cpp), so only after them.
            else if (!std::getenv("VIBE_NO_WORN_ROCKS") && !rockf::load_kit("assets/rocks/worn.rockf", true))
                log::warnf("[rocks] assets/rocks/worn.rockf missing or not understood - no water-worn rocks by the river (tools/rocks/make_formations.py --set worn makes it)");
        }
        // the white sandstone as a sixth (rock_sandstone.cpp; make_formations.py --set sand). Its bake
        // follows the water-worn kit's (rock_bake.cpp), so only right after that kit.
        if (!std::getenv("VIBE_NO_SANDSTONE") && !rockf::kit().empty() && rockf::kit().back().name.rfind("worn_", 0) == 0 &&
            !rockf::load_sand_kit("assets/rocks/sand.rockf"))
            log::warnf("[rocks] assets/rocks/sand.rockf missing or not understood - no white sandstone (tools/rocks/make_formations.py --set sand makes it)");
        // the sea's boulders and reef rocks as a seventh (make_formations.py --set sea; rock_formations.cpp
        // place_sea_rocks). Its bake follows the sandstone's (rock_bake.cpp), so only right after that kit.
        if (!std::getenv("VIBE_NO_SEA_ROCKS") && !rockf::kit().empty() && rockf::kit().back().name.rfind("sand_", 0) == 0) {
            int sb = -1;
            if (!rockf::load_kit("assets/rocks/sea.rockf", true, &sb))
                log::warnf("[rocks] assets/rocks/sea.rockf missing or not understood - no rocks in the sea (tools/rocks/make_formations.py --set sea makes it)");
        }
        R.kit.resize(rockf::kit().size());
    }
    if (!R.ok) return;
    // The physics world's rock meshes: one per piece, built once on a worker thread.
    if (!R.phys_requested && physics_) {
        R.phys_requested = true;
        std::vector<std::vector<glm::vec3>> pieces(rockf::kit().size());
        for (size_t p = 0; p < pieces.size(); ++p) rockf::collision_triangles(int(p), pieces[p]);
        physics_->mesh_pieces_build_async(std::move(pieces));
    }
    const rockf::Ground ground = [this](float x, float z) {
        return (std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? sample_terrain_height(x, z) : world_ground_height(x, z, rt_.water_level, 9);
    };
    if (!rockf::placed()) {
        rockf::Env env;
        env.ground = ground;
        env.water = rt_.water_level;
        env.level = [wl = rt_.water_level](float x, float z) { return wl + water_level_off(x, z); };
        // (the old castle road alone: the highways' lines are asked for by the rule itself)
        auto road = std::make_shared<Road>(castle_road_);
        road->with_highways = false;
        // (the keep-out, given the boxes to keep clear of: the world's own for the placement here; a
        //  copy of those round a cell for the cliff walls, made on a worker: rock_cliffs.cpp)
        R.keep_out = [road, ground](float x, float z, float r, const std::vector<collision::AABB>& boxes) {
            // (the hand-made places that keep rocks off: assets/world/home.places, layer "rocks" -
            //  the castle, its car park, the station, the launch site, the airfield, the quarry
            //  were named here one by one; engine/world_places.h)
            static const places::Registry& PL = places::home();
            static const int rocks_layer = PL.layer("rocks");
            if (PL.blocked(rocks_layer, x, z, r)) return true;
            if (!road->empty() && road->distance(x, z) < road->half_width + road->shoulder + 1.0f + r) return true;
            if (world_track_works(x, z, r + 1.0f)) return true;                // (nor on a cut track's earthwork: highway.h in_track_works)
            const float gy = ground(x, z);
            for (const collision::AABB& a : boxes) {                                                           // buildings, bridges, towers
                if (a.max.x - a.min.x > 400.0f || a.max.z - a.min.z > 400.0f || a.max.y < gy - 1.0f) continue;
                const float dx = std::max(std::max(a.min.x - x, x - a.max.x), 0.0f), dz = std::max(std::max(a.min.z - z, z - a.max.z), 0.0f);
                if (dx * dx + dz * dz < (r + 1.5f) * (r + 1.5f)) return true;
            }
            return false;
        };
        env.blocked = [this, ko = R.keep_out](float x, float z, float r) { return ko(x, z, r, world_.aabbs); };
        rockf::place(env);
        R.env = env; R.env_ok = true;
        R.level.assign(rockf::instances().size(), int8_t(-1));
        R.all_dirty = true;
        // The rocks in the water part the current (water_fx.cpp river_piers: the water shader's
        // pillow, wake and eddies round each, and the CPU's flow).
        for (const rockf::Inst& in : rockf::instances()) {
            // (2026-11-28, the owner: "make sure the water streams round the rocks, small ones too":
            //  any formation with its foot in the stream's water - the worn whalebacks by the bank, the
            //  small stones of the scree - not only those placed AS stream rocks)
            const float s_here = (in.why == 5 || in.why == 6) ? -1e9f : wc::stream_surface(glm::vec2(in.pos.x, in.pos.z), rt_.water_level);
            const bool in_stream = s_here > -1e8f && in.lo.y < s_here - 0.05f;
            if (in.why == 8 || (in.why == 9 && in.lo.y < rt_.water_level - 0.05f) || in_stream) {      // (a boulder at the edge with its feet in the river too)
                // (a stone in the stream whose top lies under the water: a round stone the water runs
                //  over - its top goes with it; rock_formations.cpp place_stream_boulders)
                // (2026-11-27: or the river's level - the rapids' ledges lie under it: rock_formations.cpp place_rapid_ledges)
                const float ss = std::max(wc::stream_surface(glm::vec2(in.pos.x, in.pos.z), rt_.water_level),
                                          in.why == 8 ? rt_.water_level + water_level_off(in.pos.x, in.pos.z) : -1e9f);
                const bool under = (in.why == 8 || in_stream) && ss > -1e8f && in.hi.y < ss;
                const bool lg = std::getenv("VIBE_LOG_PIERS") != nullptr;
                if (lg) log::infof("[piers] formation (%.1f, %.1f) why %d: box radius %.2f%s", in.pos.x, in.pos.z, int(in.why), 0.75f * 0.5f * std::max(in.hi.x - in.lo.x, in.hi.z - in.lo.z), under ? ", under the water" : "");
                // (standing out of the water: each of its stones where the surface cuts it - waterline_piers)
                if (!under && ss > -1e8f && waterline_piers(in, ss, lg)) continue;
                river_pier_add(glm::vec2(in.pos.x, in.pos.z), 0.75f * 0.5f * std::max(in.hi.x - in.lo.x, in.hi.z - in.lo.z), under ? in.hi.y : 1e5f);
            }
        }
    }
    // The cliff walls round the camera (rock_cliffs.cpp): their slots follow the fixed formations.
    // (made on a worker: the Env it gets copies the world's boxes round the cell - world_.aabbs
    //  changes on this thread while the vegetation streams)
    if (R.env_ok) {
        const rockf::CliffEnvFor env_for = [this, &R](glm::vec2 lo, glm::vec2 hi) {
            rockf::Env e = R.env;
            auto boxes = std::make_shared<std::vector<collision::AABB>>();
            for (const collision::AABB& a : world_.aabbs)
                if (a.max.x > lo.x && a.min.x < hi.x && a.max.z > lo.y && a.min.z < hi.y) boxes->push_back(a);
            e.blocked = [ko = R.keep_out, boxes](float x, float z, float r) { return ko(x, z, r, *boxes); };
            return e;
        };
        { CPU_SCOPE("+rockf-cliff"); if (rockf::cliff_stream(env_for, player_.eye_position())) R.all_dirty = true; }
        { CPU_SCOPE("+rockf-sand"); if (rockf::sand_stream(env_for, player_.eye_position())) R.all_dirty = true; }      // (the white sandstone: rock_sandstone.cpp)
    }
    if (R.all_dirty) {
        R.all_dirty = false;
        CPU_SCOPE("+rockf-relist");
        const std::vector<rockf::Inst>& F = rockf::instances();
        const std::vector<rockf::Inst>& S = rockf::cliff_slots();
        // (ALL = the fixed list, the sandstone's slots - a fixed block, rock_sandstone.h - then the
        //  cliff walls' slots, which grow; `gen` the slots' generations in that order)
        const std::vector<rockf::Inst>& SS = rockf::sand_slots();
        std::vector<uint32_t> gen(rockf::sand_slot_gen());
        gen.insert(gen.end(), rockf::cliff_slot_gen().begin(), rockf::cliff_slot_gen().end());
        R.all.assign(F.begin(), F.end());
        R.all.insert(R.all.end(), SS.begin(), SS.end());
        R.all.insert(R.all.end(), S.begin(), S.end());
        // VIBE_TEST_ROCK_ROADS=1: every formation as it comes (the fixed list once, each cliff wall
        // when its cell is made) is checked against the road system (rockf::clear_of_roads, no
        // margin) - the log says "[rocks] ON A ROAD" with what and where, and a count per check.
        if (static const bool chk = std::getenv("VIBE_TEST_ROCK_ROADS") != nullptr; chk) {
            static std::vector<uint32_t> seen;          // (per formation: its slot generation + 1 when checked)
            seen.resize(R.all.size(), 0u);
            int checked = 0, bad = 0;
            for (size_t i = 0; i < R.all.size(); ++i) {
                const rockf::Inst& in = R.all[i];
                const uint32_t tag = i < F.size() ? 1u : gen[i - F.size()] + 1u;
                if (in.piece < 0 || seen[i] == tag) continue;
                seen[i] = tag; ++checked;
                glm::vec3 w(0.0f);
                if (!rockf::clear_of_roads(in, 0.0f, &w)) {
                    ++bad;
                    log::warnf("[rocks] ON A ROAD: %s (why %d) at (%.1f, %.1f, %.1f), its point (%.1f, %.1f, %.1f) is on the road", rockf::kit()[size_t(in.piece)].name.c_str(), in.why,
                               double(in.pos.x), double(in.pos.y), double(in.pos.z), double(w.x), double(w.y), double(w.z));
                }
            }
            if (checked) log::infof("[rocks] road check: %d formations checked, %d on a road", checked, bad);
        }
        R.level.resize(R.all.size(), int8_t(-1));
        R.traced.resize(R.all.size(), uint8_t(1));
        R.slot_gen.resize(gen.size(), 0xFFFFFFFFu);
        for (size_t s = 0; s < gen.size(); ++s) {
            if (R.slot_gen[s] == gen[s]) continue;
            R.slot_gen[s] = gen[s];
            const int key = int(F.size() + s);
            R.level[size_t(key)] = -1;
            if (auto b = R.bodies.find(key); b != R.bodies.end()) { if (b->second && physics_) physics_->remove_mesh_instance(b->second); R.bodies.erase(b); }
            R.walk.erase(key);
            ++R.walk_epoch;                                    // (a job under way may hold this slot's old rock: its result is not taken)
            R.cols_at = glm::vec3(1e9f);                       // (the walker's list is made again below, this frame)
            R.force_draw = true;
        }
        // THE PHYSICS' ROCKS (2026-12-01): every placement goes into the static world's cells (physics_world.h
        // static_set_meshes) - a body per 128 m cell where something needs it, not a body per formation.
        if (physics_ && !static_cells::old_way()) {
            std::vector<PhysicsWorld::StaticMesh> sm;
            sm.reserve(R.all.size());
            for (const rockf::Inst& in : R.all)
                if (in.piece >= 0 && !rockf::no_collider(in)) sm.push_back({ in.piece, in.pos, in.yaw, in.scale, in.tilt });
            physics_->static_set_meshes(sm.data(), sm.size());
        }
    }
    const std::vector<rockf::Inst>& I = R.all;
    if (I.empty()) return;
    { CPU_SCOPE("+rockf-tops"); rockf_tops_poll(); }
    const glm::vec3 eye = player_.eye_position();
    const uint32_t now = uint32_t(frame_number_);
    bool changed = R.force_draw, made_one = false;
    if (g_prep.busy && !g_prep.job.busy() && ++g_prep.idle > 30) g_prep.busy = false;      // (asked for and no longer wanted)
    R.force_draw = false;
    for (size_t i = 0; i < I.size(); ++i) {
        const rockf::Inst& in = I[i];
        if (in.piece < 0) continue;                            // (an empty cliff slot)
        const float d = glm::distance(eye, glm::clamp(eye, in.lo, in.hi));
        // The coarsest level (0.8 - 2.5 thousand triangles) stays as the far form, out to where the
        // piece is a couple of pixels high and never past the range objects are drawn to (the
        // trees': object_far_, 3.8 km). VIBE_ROCK_FAR=<m> caps it (900 = as before).
        static const float far_cap = std::getenv("VIBE_ROCK_FAR") ? float(std::atof(std::getenv("VIBE_ROCK_FAR"))) : 1e9f;
        const float size = std::max(in.hi.y - in.lo.y, 0.5f * std::max(in.hi.x - in.lo.x, in.hi.z - in.lo.z));
        // (a cliff wall - hundreds on one face, over rock-coloured ground - is drawn to 40 x its size:
        //  a 7 m one to ~300 m, a 30 m one to ~1.2 km; rock_cliffs.cpp)
        const float far2 = std::min(std::min(std::min(std::max(kIn[2] * in.reach, size * 130.0f), in.why == 11 ? size * 40.0f : 1e9f), object_far_ - 150.0f), far_cap);
        const int cur = R.level[i], a = level_for(d, kIn, in.reach, far2), b = level_for(d, kOut, in.reach, far2 * 1.08f);
        int want = (cur == a || cur == b) ? cur : a;
        if (want >= 0) {
            RockfState::Level& L = R.kit[size_t(in.piece)][size_t(want)];
            if (!L.made) {
                // (not while a level that was given back still waits: its buffers may be the ones in flight)
                if (made_one || !R.retired.empty()) want = cur;
                else if (!(g_prep.busy && !g_prep.job.busy() && g_prep.piece == in.piece && g_prep.level == want)) {
                    if (!g_prep.busy) {         // (its levels of detail first, on a long-job thread: g_prep)
                        g_prep.busy = true; g_prep.piece = in.piece; g_prep.level = want; g_prep.idle = 0;
                        const game::LevelMesh* pm = &rockf::kit()[size_t(in.piece)].lod[want];      // (the kit lives to the end of the program, unchanged)
                        jobs::run_long(g_prep.job, [pm] {
                            static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
                            if (!no_lod && !pm->sway && pm->tex_albedo != -3)
                                prepare_mesh_lods(reinterpret_cast<const Vertex*>(pm->verts.data()), pm->verts.size(), pm->idx.data(), pm->idx.size());
                        });
                    }
                    want = cur;
                } else {
                    g_prep.busy = false;
                    const game::LevelMesh& lm = rockf::kit()[size_t(in.piece)].lod[want];
                    CPU_SCOPE("+rockf-make");
                    std::vector<CastleMeshGpu> one;
                    one.push_back(make_mesh_part(lm));
                    build_mesh_part_blas(one);
                    L.part = one[0]; L.made = true; L.tris = uint32_t(lm.idx.size() / 3);
                    made_one = true;
                }
            }
            if (want >= 0) R.kit[size_t(in.piece)][size_t(want)].last_used = now;
        }
        if (want != cur) { R.level[i] = int8_t(want); changed = true; }
        // (far formations are drawn but not traced: shadows and bounce light only within 1.2 km)
        if (R.traced.size() != I.size()) R.traced.assign(I.size(), 1);
        const uint8_t tr = d < 1200.0f ? 1 : (d > 1320.0f ? 0 : R.traced[i]);
        if (tr != R.traced[i]) { R.traced[i] = tr; changed = true; }
    }
    // Levels nobody has wanted for a while go back.
    for (auto& piece : R.kit)
        for (RockfState::Level& L : piece)
            if (L.made && now - L.last_used > kIdleFrames) {
                R.retired.emplace_back(12, std::vector<CastleMeshGpu>{ L.part });
                L = RockfState::Level{};
                changed = true;
            }
    if (changed) {
        R.draw.clear(); R.tris = 0;
        CPU_SCOPE("+rockf-draw");
        uint64_t traced_sig = 1469598103934665603ull;         // (what the ray-tracing structure holds of them: the traced ones and their levels)
        for (size_t i = 0; i < I.size(); ++i) {
            if (R.level[i] < 0) continue;
            const rockf::Inst& in = I[i];
            const RockfState::Level& L = R.kit[size_t(in.piece)][size_t(R.level[i])];
            if (!L.made) { R.level[i] = -1; continue; }
            CastleMeshGpu g = L.part;                          // (shares the kit's buffers)
            g.xf = rockf::transform(in);
            g.xf_prev = g.xf;
            g.bmin = in.lo; g.bmax = in.hi;
            g.rock_piece = in.piece;
            if (i < R.traced.size() && !R.traced[i]) g.blas_addr = 0;
            else traced_sig = (traced_sig ^ (uint64_t(i) * 8u + uint64_t(R.level[i]) + 1u)) * 1099511628211ull;
            if (in.look == 1) { g.tex_normal = -10; g.ssdm = 0.10f; }       // (chalk: its blocks stand out a hand's width - rock_form.glsl rf_chalk_h)
            if (in.look == 2) { g.tex_normal = -11; g.ssdm = 0.06f; }       // (white sandstone: its colour from the bake's key - rock_form.glsl rf_sand_colour)
            if (in.look == 3) { g.tex_normal = -12; }                       // (a cliff wall / scree in the sandstone country: the same colours from level strata - rock_cliffs.cpp)
            // (each formation a shade of its own: warmer or cooler, lighter or darker by a few percent)
            const uint32_t h = uint32_t(i) * 2654435761u;
            const float t0 = float(h & 255u) / 255.0f, t1 = float((h >> 8) & 255u) / 255.0f;
            g.tint = glm::mix(glm::vec3(1.04f, 1.0f, 0.94f), glm::vec3(0.96f, 0.99f, 1.03f), t0) * glm::mix(0.90f, 1.08f, t1);
            if (in.why >= 6 && in.why != 9 && in.why != 12) g.tint = glm::vec3(1.0f);       // (the pieces of a run are one rock; boulders and the sandstone keep their own shade)
            R.draw.push_back(g);
            R.tris += L.tris;
        }
        // (the ray-tracing structure is rebuilt only when what it holds of them changed - a far
        //  formation changing its level, drawn but not traced, rebuilt the whole TLAS nearly every
        //  frame while flying)
        static uint64_t last_traced_sig = 0;
        if (traced_sig != last_traced_sig) { last_traced_sig = traced_sig; ++hw_gen_; }
        static const bool verbose = std::getenv("VIBE_LOG_ROCKS") != nullptr;
        if (verbose) log::infof("[rocks] drawn: %zu formations, %u triangles", R.draw.size(), R.tris);
    }
    // VIBE_TEST_ROCK_DROP=1: once, the player is dropped 3 m above the middle of the nearest
    // formation (the log's per-second position then shows where they come to rest).
    static bool dropped = std::getenv("VIBE_TEST_ROCK_DROP") == nullptr;
    if (!dropped && !I.empty()) {
        dropped = true;
        size_t best = 0; float bd = 1e30f;
        for (size_t i = 0; i < I.size(); ++i) {
            if (I[i].piece < 0) continue;
            const float d = glm::distance(glm::vec2(0.5f * (I[i].lo.x + I[i].hi.x), 0.5f * (I[i].lo.z + I[i].hi.z)), glm::vec2(player_.position.x, player_.position.z));
            if (d < bd) { bd = d; best = i; }
        }
        const rockf::Inst& in = I[best];
        const glm::vec3 c = 0.5f * (in.lo + in.hi);
        player_.position = glm::vec3(c.x, in.hi.y + 3.0f, c.z);
        player_.velocity = glm::vec3(0.0f);
        R.cols_at = glm::vec3(1e9f);
        log::infof("[rocks] test drop onto %s at (%.1f, %.1f, %.1f): its top %.1f, the ground there %.1f",
                   rockf::kit()[size_t(in.piece)].name.c_str(), double(c.x), double(player_.position.y), double(c.z), double(in.hi.y),
                   double(sample_terrain_height(c.x, c.z)));
    }
    // Colliders: the rock's own surface for what stands near the player, looked at again when
    // the player has moved a few metres (or a piece's physics mesh has come in).
    const glm::vec3 pp = player_.position;
    bool pending = false;
    constexpr uint32_t kNoBody = UINT32_MAX;     // (a piece whose physics shape failed for good: not asked again every frame)
    for (const auto& kv : R.bodies) if (kv.second == 0) { pending = true; break; }
    // (the walker's triangles made ahead on a worker have come in: taken, and the near list made again)
    if (R.walk_job.valid() && R.walk_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        RockfState::WalkBatch wb = R.walk_job.get();
        if (wb.epoch == R.walk_epoch)
            for (auto& km : wb.meshes) if (R.walk.find(km.first) == R.walk.end()) R.walk.emplace(km.first, std::move(km.second));
        pending = true;
    }
    if (pending || glm::distance(glm::vec2(pp.x, pp.z), glm::vec2(R.cols_at.x, R.cols_at.z)) > 4.0f) {
        CPU_SCOPE("+rockf-cols");
        R.cols_at = pp;
        R.walk_near.clear();
        // (2026-12-03: a formation's triangles were made when the player came within kWalkReach of it - every
        //  one of a group in the same frame, 12 ms on the drive. Now those within kWalkAhead are made on a
        //  worker, long before the walker can touch them; one that is within kWalkReach and still not there
        //  - the player was put down among the rocks - is made on the spot as before.)
        static const bool walk_old = std::getenv("VIBE_ROCK_WALK_OLD") != nullptr;
        std::vector<std::pair<int, rockf::Inst>> ahead;
        for (size_t i = 0; i < I.size(); ++i) {
            const rockf::Inst& in = I[i];
            const float dx = std::max(std::max(in.lo.x - pp.x, pp.x - in.hi.x), 0.0f), dz = std::max(std::max(in.lo.z - pp.z, pp.z - in.hi.z), 0.0f);
            float d = std::sqrt(dx * dx + dz * dz);
            if (in.piece < 0 || rockf::no_collider(in)) d = 1e9f;                  // (the shore kit's small cobbles and sticks: walked over, not into)
            const int key = int(i);
            // physics bodies (the car, crates): within kBodyReach, given back beyond 1.5 x
            if (physics_ && static_cells::old_way()) {          // (VIBE_STATIC_BODIES_OLD: a body per formation; else the cells above)
                auto b = R.bodies.find(key);
                if (d < kBodyReach) {
                    if (b == R.bodies.end()) b = R.bodies.emplace(key, 0u).first;
                    if (b->second == 0) {
                        b->second = physics_->add_mesh_instance(in.piece, in.pos, in.yaw, in.scale, in.tilt);
                        if (b->second == 0 && physics_->mesh_piece_failed(in.piece)) b->second = kNoBody;
                    }
                } else if (b != R.bodies.end() && d > 1.5f * kBodyReach) {
                    if (b->second && b->second != kNoBody) physics_->remove_mesh_instance(b->second);
                    R.bodies.erase(b);
                }
            }
            // the walker's triangles: within kWalkReach, freed beyond 2 x
            auto w = R.walk.find(key);
            if (d < kWalkReach) {
                if (w == R.walk.end()) {
                    w = R.walk.emplace(key, std::make_unique<tricol::Mesh>()).first;
                    rockf::collision_mesh(in, *w->second);
                }
                R.walk_near.push_back(w->second.get());
            } else if (w == R.walk.end() && d < kWalkAhead && !walk_old) {
                ahead.push_back({ key, in });
            } else if (w != R.walk.end() && d > (walk_old ? 2.0f * kWalkReach : kWalkAhead + 16.0f)) {
                R.walk.erase(w);
            }
        }
        if (!ahead.empty() && !R.walk_job.valid()) {
            R.walk_job = std::async(std::launch::async, [ahead = std::move(ahead), epoch = R.walk_epoch]() {
                jobs::Background bg;
                RockfState::WalkBatch wb;
                wb.epoch = epoch;
                for (const auto& ki : ahead) {
                    auto m = std::make_unique<tricol::Mesh>();
                    rockf::collision_mesh(ki.second, *m);
                    wb.meshes.push_back({ ki.first, std::move(m) });
                }
                return wb;
            });
        }
    }
}

// THE TOPS FROM ABOVE, for the grass placement (tuft_place.comp binding 10): a picture of
// 96 m round the camera at 0.25 m, per texel the highest rock surface there and whether the
// ground lies on it (it faces up enough for the material's rule: N.y >= 0.82) or it is bare
// rock (then nothing grows through it). Made on the CPU from the formations' middle level -
// a few thousand triangles each, only those standing in the window - when the window moves on
// by 16 m or the set in it changes. Row 0 is the header: texel 0 = the window's corner (x, z),
// texel 1 = (metres a texel, the mark 77). VIBE_NO_ROCK_TOP_GRASS=1: the picture stays empty.
void VulkanEngine::rockf_tops_poll() {
    static const bool off = std::getenv("VIBE_NO_ROCK_TOP_GRASS") != nullptr || std::getenv("VIBE_NO_ROCK_TOPS") != nullptr;
    if (off || !rockf_ || !rockf_->ok || !rockf::placed() || !rock_tops_view()) return;
    RockfState& R = *rockf_;
    const int N = kRockTopsN;
    const float T = kRockTopsTexel, snap = 16.0f;
    // (the picture is drawn on a worker - a few thousand triangles of every formation in the window,
    //  every 16 m, was 10 - 40 ms on the main thread while walking among the rocks - and taken here
    //  when it is done)
    static std::future<std::vector<float>> job;
    if (job.valid()) {
        if (job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        R.tops_px = job.get();
        rock_tops_upload(R.tops_px.data());
        return;
    }
    const glm::vec3 eye = player_.eye_position();
    const glm::ivec2 c(int(std::floor(eye.x / snap + 0.5f)), int(std::floor(eye.z / snap + 0.5f)));
    const glm::vec2 org(float(c.x) * snap - 0.5f * float(N) * T, float(c.y) * snap - 0.5f * float(N) * T);
    const glm::vec2 end = org + glm::vec2(float(N) * T);
    const std::vector<rockf::Inst>& I = R.all;            // (the fixed formations and the cliff walls)
    std::vector<size_t> in_win;
    uint64_t sig = 1469598103934665603ull;
    for (size_t i = 0; i < I.size(); ++i) {
        const rockf::Inst& in = I[i];
        if (in.piece < 0) continue;
        if (in.hi.x < org.x || in.lo.x > end.x || in.hi.z < org.y || in.lo.z > end.y || !globe::current().home) continue;
        in_win.push_back(i);
        sig = (sig ^ uint64_t(i + 1)) * 1099511628211ull;
    }
    // THE HOME TILE'S OWN ROCKS (2026-12-03, round 3): its boulder clusters and limestone pavements are vegetation
    // instances (world_props.cpp, species 3), not formations of the kit - they were not in this picture, so grass
    // and turf grew through a boulder's foot and through the slabs. They are drawn into it as BARE rock (nothing
    // grows on a boulder or on a clint), one texel wider than they are. VIBE_NO_HOME_ROCK_TOPS=1: as before.
    static const bool no_home_rocks = std::getenv("VIBE_NO_HOME_ROCK_TOPS") != nullptr;
    const bool home_rocks = !no_home_rocks && globe::current().home && !veg_arch_.empty();
    if (home_rocks) sig = (sig ^ uint64_t(veg_inst_cpu_.size() + 7u)) * 1099511628211ull;
    if (c == R.tops_c && sig == R.tops_sig) return;
    struct Item { const game::LevelMesh* m; glm::mat4 M; bool washed; bool wide; };
    std::vector<Item> items;
    if (home_rocks)
        for (const VegInstance& V : veg_inst_cpu_) {
            const int a = int(V.rot_arch_phase.y + 0.5f);
            if (a < 0 || size_t(a) >= veg_arch_.size() || veg_arch_[size_t(a)].species != 3 || V.pos_scale.w <= 0.0f) continue;
            const float s = V.pos_scale.w, r = veg_arch_[size_t(a)].radius * s * 1.6f;
            if (V.pos_scale.x + r < org.x || V.pos_scale.x - r > end.x || V.pos_scale.z + r < org.y || V.pos_scale.z - r > end.y) continue;
            const game::LevelMesh& lm = veg_arch_[size_t(a)].lods[1];
            if (lm.idx.empty()) continue;
            const float ysq = V.rot_arch_phase.w > 0.0f ? V.rot_arch_phase.w : 1.0f;
            // (the matrix the ray-tracing instance has: rt.cpp)
            const glm::mat4 M = glm::translate(glm::mat4(1.0f), glm::vec3(V.pos_scale)) * glm::rotate(glm::mat4(1.0f), -V.rot_arch_phase.x, glm::vec3(0, 1, 0)) *
                                (V.rot_arch_phase.z != 0.0f ? glm::rotate(glm::mat4(1.0f), V.rot_arch_phase.z, glm::vec3(1, 0, 0)) : glm::mat4(1.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(s, s * ysq, s));
            items.push_back({ &lm, M, true, true });
        }
    if (static const bool lg = std::getenv("VIBE_LOG_HOME_ROCKS") != nullptr; lg && !items.empty())      // (where they are, for a test shot)
        for (size_t k = 0; k < items.size(); k += std::max<size_t>(1, items.size() / 6)) log::infof("[homerock] %zu of %zu at %.1f %.1f %.1f", k, items.size(), double(items[k].M[3].x), double(items[k].M[3].y), double(items[k].M[3].z));
    const bool nothing = in_win.empty() && items.empty();
    const bool was_empty = R.tops_empty;
    R.tops_c = c; R.tops_sig = sig; R.tops_empty = nothing;
    if (nothing && was_empty && !R.tops_px.empty()) return;        // (nothing there before, nothing now: the picture on the GPU is still empty)
    items.reserve(items.size() + in_win.size());
    for (size_t idx : in_win) items.push_back({ &rockf::kit()[size_t(I[idx].piece)].lod[1], rockf::transform(I[idx]), I[idx].why == 8 || I[idx].look >= 2, false });      // (the sandstone's slickrock and cliff walls: bare, no grass on them)
    job = std::async(std::launch::async, [items = std::move(items), N, T, org, n_in = in_win.size()]() { jobs::Background bg;
    std::vector<float> P(size_t(N) * N * 2, 0.0f);
    for (const Item& it : items) {
        const game::LevelMesh& m = *it.m;
        const glm::mat4& M = it.M;
        // (2026-11-27: the stones in the river (why 8) are washed bare - no turf or grass on their tops)
        const bool washed = it.washed;
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            glm::vec3 p[3];
            for (int k = 0; k < 3; ++k) p[k] = glm::vec3(M * glm::vec4(m.verts[m.idx[t + k]].p, 1.0f));
            glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
            const float nl = glm::length(n);
            if (nl < 1e-9f) continue;
            n /= nl;
            if (n.y < 0.0f) n = -n;
            const glm::vec2 a((p[0].x - org.x) / T, (p[0].z - org.y) / T), b((p[1].x - org.x) / T, (p[1].z - org.y) / T), q((p[2].x - org.x) / T, (p[2].z - org.y) / T);
            const float area = (b.x - a.x) * (q.y - a.y) - (q.x - a.x) * (b.y - a.y);
            if (std::abs(area) < 1e-6f) continue;
            const int x0 = std::max(0, int(std::floor(std::min({ a.x, b.x, q.x })))), x1 = std::min(N - 1, int(std::ceil(std::max({ a.x, b.x, q.x }))));
            const int z0 = std::max(1, int(std::floor(std::min({ a.y, b.y, q.y })))), z1 = std::min(N - 1, int(std::ceil(std::max({ a.y, b.y, q.y }))));
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const float px = float(x) + 0.5f, pz = float(z) + 0.5f;
                    const float w0 = ((b.x - px) * (q.y - pz) - (q.x - px) * (b.y - pz)) / area;
                    const float w1 = ((q.x - px) * (a.y - pz) - (a.x - px) * (q.y - pz)) / area;
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 < -0.02f || w1 < -0.02f || w2 < -0.02f) continue;
                    const float y = p[0].y * w0 + p[1].y * w1 + p[2].y * w2;
                    float* o = &P[(size_t(z) * N + size_t(x)) * 2];
                    if (o[1] > 0.0f && y <= o[0]) continue;
                    o[0] = y; o[1] = it.wide ? 0.45f : (n.y >= 0.82f && !washed) ? 1.0f : 0.5f;
                }
        }
    }
    // (the home tile's rocks, mark 0.45: one texel wider - a clump's blades are wider than its root)
    {
        const std::vector<float> Q = P;
        for (int z = 2; z + 1 < N; ++z)
            for (int x = 1; x + 1 < N; ++x) {
                float* o = &P[(size_t(z) * N + size_t(x)) * 2];
                if (o[1] > 0.0f) continue;
                for (const int d : { -1, 1, -N, N }) {
                    const float* q = &Q[size_t((long(z) * N + x + d)) * 2];
                    if (q[1] > 0.40f && q[1] < 0.48f) { o[0] = q[0]; o[1] = 0.46f; break; }
                }
            }
    }
    P[0] = org.x; P[1] = org.y; P[2] = T; P[3] = 77.0f;
    static const bool verbose = std::getenv("VIBE_LOG_ROCKS") != nullptr;
    if (verbose) {
        size_t top = 0, bare = 0;
        for (size_t k = size_t(N); k < size_t(N) * N; ++k) { if (P[k * 2 + 1] > 0.75f) ++top; else if (P[k * 2 + 1] > 0.25f) ++bare; }
        log::infof("[rocks] tops picture round (%.0f, %.0f): %zu formations, %.0f m2 of top the ground lies on, %.0f m2 bare", double(org.x + 0.5f * N * T), double(org.y + 0.5f * N * T),
                   n_in, double(top) * double(T * T), double(bare) * double(T * T));
    }
    return P;
    });
}

// All the rock colliders given back (left home, or shutting down).
void VulkanEngine::rockf_drop_colliders() {
    if (!rockf_) return;
    RockfState& R = *rockf_;
    if (physics_) for (const auto& kv : R.bodies) if (kv.second) physics_->remove_mesh_instance(kv.second);
    R.bodies.clear();
    R.walk.clear();
    ++R.walk_epoch;
    R.walk_near.clear();
    R.cols_at = glm::vec3(1e9f);
}

// The parts to draw and trace this frame (castle_mesh.cpp mesh_parts_now).
void VulkanEngine::rockf_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!rockf_ || !globe::current().home) return;
    for (const CastleMeshGpu& g : rockf_->draw) out.push_back(&g);
}

// The triangles of the formations near the player, for the walker (game_loop.cpp).
const std::vector<const tricol::Mesh*>& VulkanEngine::rockf_walk_meshes() const {
    static const std::vector<const tricol::Mesh*> none;
    return rockf_ ? rockf_->walk_near : none;
}

void VulkanEngine::rockf_destroy() {
    jobs::wait(g_prep.job);
    rockf::cliff_wait();                                     // (a cell still being made on the worker reads the engine's ground)
    rockf::sand_wait();
    if (!rockf_) return;
    rockf_drop_colliders();
    for (auto& r : rockf_->retired) destroy_mesh_parts(r.second);
    for (auto& piece : rockf_->kit)
        for (RockfState::Level& L : piece)
            if (L.made) { std::vector<CastleMeshGpu> one{ L.part }; destroy_mesh_parts(one); }
    delete rockf_;
    rockf_ = nullptr;
}

}  // namespace vibe
