// THE TYRE WALLS ALONG THE RACE TRACK (2026-12-05; docs/ARCHITECTURE.md "The tyre walls").
//
// The owner: "on the dirt road we have white and red tires as barricade. make them in blender high quality and also
// when we touch them they should behave like tires bouncing around."
//
// The rules (the tyre's numbers, a stack's break and split, rolling, scrubbing, rest, what the car pays, when a wall
// is put back, the network's messages) are engine/tyre_wall.h (tested: tests/test_tyre_wall.cpp [tyres]). The model:
// tools/track/make_tyre_barrier.py -> assets/track/tyres.mesh. Here they meet the game:
//   * WHAT: race_track.cpp hands over each 2.4 m piece of wall (tyre_walls::add): three stacks of 2 - 4 strapped
//     tyres, red and white in turn, now and then an unpainted one; a walkers' box per stack in the level.
//   * DRAWN as copies of a few prototypes that share one mesh and one ray-tracing structure each (a stack of each
//     look, a single tyre of each look): ~7 parts a stack, placed by a matrix, the engine's levels of detail by
//     each one's own distance. Within kDrawReach of the eye.
//   * ASLEEP until touched: a wall has no bodies while nothing comes near. A car whose way ahead (tyre_wall::
//     wake_reach) reaches it, a player who walks into it, a shot, a blast, a tyre that flies into it: the wall
//     WAKES - its walkers' boxes leave the level (the cars gather their obstacles again: they meet the bodies, not
//     a wall of boxes), each whole stack becomes one body of the physics (asleep where it stands; the touch wakes
//     it), and beyond the home tile the physics gets the ground as drawn under it (patches of 40 x 40 m, their
//     heights worked out on a worker while the eye comes near).
//   * LOOSE: a stack's change of speed in a frame over kBreakDv snaps its straps - it becomes its tyres, each a
//     body (tyre_wall::split). Each frame the awake ones roll with rolling resistance, scrub their spin when flat,
//     and a car that pushed them pays what they gained (car_push_back): soft obstacles, not walls.
//   * PUT BACK (tyre_wall::should_reset): a wall nobody is near is built again as it was: bodies and patches
//     gone, the boxes back.
//   * NETWORK (host-authoritative; Event PropBreak with source tyre_wall::kSource, protocol 38): every machine
//     simulates the walls it sees; the host tells where each tyre came to rest (and again every 15 s - a late
//     joiner gets them), when a stack broke and when a wall was put back; a client tells the host how its own
//     car left a tyre (its velocity after) and the host applies it. Shots and blasts are each machine's own
//     (they are replayed everywhere).
//
// Hooks: VIBE_TYRES_OLD=1 (the old solid walls), VIBE_LOG_TYRES=1 (wakes, breaks, rests, resets, the car's loss),
// VIBE_TEST_TYRES=<frame>[,<km/h>[,<cam>]] (the car put 18 m before the tyre wall nearest the eye and driven square into
// it at that speed, 40 by default; cam 1: the eye put 7 m beside the wall looking at it - a still camera for pictures).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/roadside_break.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/tyre_walls.h"
#include "engine/tyre_wall.h"
#include "engine/gpu_particles.h"
#include "engine/mesh_lod.h"
#include "engine/impact_sparks.h"
#include "engine/jobs.h"
#include "engine/cpu_prof.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/net/net_state.h"
#include "engine/physics_world.h"
#include "engine/terrain.h"
#include "engine/region_tile.h"
#include "npc/npc.h"
#include "game/level.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <future>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace vibe {

void quarry_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base);      // (quarry.cpp: the yards' materials - the buckles' steel)

namespace {

namespace tw = tyre_wall;

bool log_on() { static const bool l = std::getenv("VIBE_LOG_TYRES") != nullptr; return l; }      // VIBE_LOG_TYRES=1: the tyre walls' wakes, breaks, rests, resets and what a car lost to them

constexpr float kDrawReach = 260.0f;      // a stack is drawn within this of the eye (0.63 m: under 2 px beyond)
constexpr float kPrefetch = 160.0f;       // the ground's patches are worked out for walls within this of the eye
constexpr int   kMaxBodies = 260;         // bodies the walls may have at once (Jolt has 2048 for everything)
constexpr float kCell = 32.0f;            // the ground patches' grid
constexpr int   kPatchN = 40;             // heights a side, 1 m apart: a 32 m cell and 4 m round it
constexpr float kHomeHalf = 1000.0f;      // inside the home tile the physics has its own ground

// ---- the materials
struct TMat { const char* name; glm::vec3 tint; };
const TMat kMats[] = {
    { "t_rubber",   { 0.030f, 0.029f, 0.029f } },
    { "t_rubber_w", { 0.085f, 0.080f, 0.075f } },
    { "t_paint_r",  { 0.62f, 0.07f, 0.05f } },
    { "t_paint_w",  { 0.80f, 0.80f, 0.77f } },
    { "t_grime_r",  { 0.47f, 0.12f, 0.08f } },
    { "t_grime_w",  { 0.64f, 0.61f, 0.54f } },
    { "t_mud",      { 0.25f, 0.19f, 0.13f } },
    { "t_strap",    { 0.86f, 0.55f, 0.06f } },
};
void dress(game::LevelMesh& m, const std::string& mat) {
    for (const TMat& k : kMats)
        if (mat == k.name) {
            m.tex_albedo = m.tex_normal = -1; m.tint = m.fallback = k.tint;
            m.emissive = glm::vec3(0.0f); m.full_emissive = false; m.lit_by_day = false; m.relief = 0.0f;
            return;
        }
    quarry_dress(m, mat, glm::vec3(0.0f));
}

// ---- the source meshes (assets/track/tyres.mesh): per piece, its groups by material, welded
struct Src { std::vector<std::pair<std::string, game::LevelMesh>> mats; };
std::map<std::string, Src> g_src;

void weld(game::LevelMesh& m) {
    struct Key { float f[8]; bool operator==(const Key& o) const { return std::memcmp(f, o.f, sizeof(f)) == 0; } };
    struct H { size_t operator()(const Key& k) const { size_t h = 1469598103934665603ull; const unsigned char* p = reinterpret_cast<const unsigned char*>(k.f); for (size_t i = 0; i < sizeof(k.f); ++i) { h ^= p[i]; h *= 1099511628211ull; } return h; } };
    std::unordered_map<Key, uint32_t, H> seen;
    std::vector<game::LevelVertex> out; out.reserve(m.verts.size() / 3);
    std::vector<uint32_t> remap(m.verts.size());
    for (size_t i = 0; i < m.verts.size(); ++i) {
        const game::LevelVertex& v = m.verts[i];
        Key k{ { v.p.x, v.p.y, v.p.z, v.n.x, v.n.y, v.n.z, v.u, v.v } };
        auto [it, made] = seen.try_emplace(k, uint32_t(out.size()));
        if (made) out.push_back(v);
        remap[i] = it->second;
    }
    for (uint32_t& i : m.idx) i = remap[i];
    m.verts = std::move(out);
}

bool load_src() {
    if (!g_src.empty()) return true;
    auto groups = game::load_mesh_groups("assets/track/tyres.mesh");
    if (groups.empty()) { log::warnf("[tyres] assets/track/tyres.mesh missing (blender -b --python tools/track/make_tyre_barrier.py)"); return false; }
    for (auto& g : groups) {
        const size_t bar = g.name.find('|');
        if (bar == std::string::npos) continue;
        weld(g.mesh);
        dress(g.mesh, g.name.substr(bar + 1));
        g_src[g.name.substr(0, bar)].mats.push_back({ g.name.substr(bar + 1), std::move(g.mesh) });
    }
    return !g_src.empty();
}

// add `src` into `dst` (by material) moved by `m`
void append(std::map<std::string, game::LevelMesh>& dst, const Src& src, const glm::mat4& m) {
    const glm::mat3 r(m);
    for (const auto& [mat, s] : src.mats) {
        game::LevelMesh& d = dst[mat];
        if (d.verts.empty()) {
            d.tex_albedo = s.tex_albedo; d.tex_normal = s.tex_normal; d.tint = s.tint; d.fallback = s.fallback;
            d.emissive = s.emissive; d.full_emissive = s.full_emissive; d.lit_by_day = s.lit_by_day; d.relief = s.relief;
        }
        const uint32_t o = uint32_t(d.verts.size());
        for (const game::LevelVertex& v : s.verts) {
            game::LevelVertex w = v;
            w.p = glm::vec3(m * glm::vec4(v.p, 1.0f)); w.n = glm::normalize(r * v.n);
            d.verts.push_back(w);
            d.bmin = glm::min(d.bmin, w.p); d.bmax = glm::max(d.bmax, w.p);
        }
        for (uint32_t i : s.idx) d.idx.push_back(o + i);
    }
}

int tyre_proto(char colour, bool dirty) { return (colour == 'k' ? 0 : colour == 'r' ? 2 : 4) + (dirty ? 1 : 0); }
uint32_t look_key(const tw::StackLook& L) { return uint32_t(L.n) | (uint32_t(L.colour == 'r' ? 0 : 1) << 3) | (uint32_t(L.black + 1) << 4) | ((L.seed >> 20) % 2u) << 8; }
// a tyre's frame in its stack (its own turn and a few millimetres off the line - nobody stacks them exactly)
glm::mat4 tyre_in_stack(uint32_t key, int k) {
    const uint32_t h = tw::hash32(key * 977u + uint32_t(k) * 131u + 7u);
    const float yaw = float(h % 6283u) * 0.001f;
    const glm::vec2 off((float((h >> 13) % 13u) - 6.0f) * 0.0012f, (float((h >> 19) % 13u) - 6.0f) * 0.0012f);
    return glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(off.x, float(k) * tw::kStep, off.y)), yaw, glm::vec3(0.0f, 1.0f, 0.0f));
}

// ---- the walls
struct Body {
    uint32_t id = 0;
    PhysicsWorld::BodyHandle h = 0;
    glm::mat4 xf{1.0f}, xf_prev{1.0f};
    glm::vec3 v{0.0f}, w{0.0f}, v_prev{0.0f};
    tw::Rest rest;
    bool rest_told = false, active = false, rest_seen = false, moved_once = false;
    float kick_t = 0.0f, push_t = 0.0f;           // (a client's word of it to the host; the player's last push)
    glm::vec3 kick_v{0.0f};
};
struct Stack {
    glm::vec3 foot{0.0f}; float yaw = 0.0f;       // as built
    tw::StackLook look;
    uint32_t key = 0; int proto = -1;
    bool split = false;
    Body body;                                    // while whole and loose
    Body tyres[4];                                // when split
    int gi = -1;                                  // its number among all stacks (its parts: Tyres::sparts / tparts)
    int col = -1; collision::AABB col_box{};
};
struct Wall {
    glm::vec2 at{0.0f}, fwd{1.0f, 0.0f}, out{0.0f, 1.0f};
    std::vector<Stack> stacks;
    glm::vec3 lo{1e9f}, hi{-1e9f};
    bool awake = false;
    float awake_t = 0.0f, since_move = 0.0f, resend_t = 0.0f;
    uint64_t woke_frame = 0;
};
std::vector<Wall> g_walls;
uint32_t g_stack_count = 0;
bool g_built = false, g_failed = false;
glm::vec3 g_eye(0.0f);
glm::vec3 g_split_car_v(0.0f);         // (this frame: the car whose blow splits a stack - its speed caps the tyres')
struct Other {
    glm::vec3 cc{0.0f}, right{1, 0, 0}, fwd{0, 0, -1}, v{0.0f}, J{0.0f};
    float hx = 1.0f, z0 = -2.0f, z1 = 2.0f, hl = 2.0f, ground = 0.0f, mass = 1400.0f;
    int agent = -1; bool in_jolt = false;
    // the gap from its box (on the ground plan) to a round of radius r at p, and the way out of the box toward p
    float gap(glm::vec3 p, float r, glm::vec3& n) const {
        const glm::vec3 d = p - cc;
        const float lx = glm::dot(d, right), lz = glm::dot(d, fwd);
        const float qx = glm::clamp(lx, -hx, hx), qz = glm::clamp(lz, -hl, hl);
        glm::vec2 o(lx - qx, lz - qz);
        const float ol = glm::length(o);
        o = ol > 1e-4f ? o / ol : glm::vec2(0.0f, 1.0f);
        n = glm::normalize(right * o.x + fwd * o.y + glm::vec3(0.0f, 1e-6f, 0.0f)); n.y = 0.0f;
        return ol - r;
    }
};
bool g_seated = false; const void* g_regions_seen = nullptr;      // (the feet put on the drawn ground, with these region tiles)
// (2026-12-05, "slowdowns when loading": putting the feet on the ground again was 7 ground samples a stack - 3 600 of
//  the full formula for 516 stacks - and a body taken out and put back one by one for each stack that moved, on the
//  frame thread, whenever the region tiles changed: 10 - 12 ms frames while driving into new country. The samples are
//  a streaming job now (what it asks: a copy of the feet), the moves applied when it is done, the new boxes in one batch.)
struct SeatAsk { uint32_t wall, stack; glm::vec2 at; };
struct SeatResult { std::vector<SeatAsk> ask; std::vector<float> y; float worst_car = 0.0f; };
std::future<SeatResult> g_seat_job;

// ---- ground patches
// (2026-12-05 review, docs/ARCHITECTURE.md "Threads": the heights are a streaming job - jobs::Background - worked out for
//  every wall's cells at load and again when the region tiles change (wall: kept while the walls stand), and for the eye's
//  and a rolling tyre's on the way. The main thread never waits for one: a patch asked for before its heights are
//  there is wanted, and made the frame they are - the old .get() on the main thread waited for the whole job, and
//  with a Background slot for it, could wait for other loaders too.)
struct Cell { std::shared_future<std::vector<float>> h; uint32_t body = 0; float idle = 0.0f; bool want = false, wall = false; };
bool cell_ready(const Cell& C) { return C.h.valid() && C.h.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
std::map<std::pair<int, int>, Cell> g_cells;
glm::vec2 cell_origin(int cx, int cz) { return glm::vec2(float(cx) * kCell - 4.0f, float(cz) * kCell - 4.0f); }
float g_water = 0.0f;
int   g_oct = 9;                         // the drawn ground's octaves (the terrain's own setting: the tyres lie on what is drawn)
void cell_prefetch(int cx, int cz) {
    Cell& C = g_cells[{ cx, cz }];
    if (C.h.valid()) return;
    const glm::vec2 o = cell_origin(cx, cz);
    const float wl = g_water; const int oct = g_oct;
    C.h = std::async(std::launch::async, [o, wl, oct]() {
        jobs::Background bg;
        std::vector<float> h(size_t(kPatchN * kPatchN));
        for (int j = 0; j < kPatchN; ++j) for (int i = 0; i < kPatchN; ++i) h[size_t(j * kPatchN + i)] = world_ground_height(o.x + float(i), o.y + float(j), wl, oct);
        return h;
    }).share();
}
bool in_home(float x, float z) { return std::abs(x) < kHomeHalf && std::abs(z) < kHomeHalf; }

}  // namespace

// ---------------------------------------------------------------- the track hands its walls over
namespace tyre_walls {

bool off() { static const bool o = std::getenv("VIBE_TYRES_OLD") != nullptr; return o; }      // VIBE_TYRES_OLD=1: the race track's tyre walls as the old solid pieces (no loose tyres)
int count() { return int(g_walls.size()); }
bool near_one(glm::vec2 at, float r) { for (const Wall& W : g_walls) if (glm::distance(W.at, at) < r) return true; return false; }

void add(glm::vec2 at, glm::vec2 fwd, float side, GroundFn ground, const void* ctx, std::vector<collision::AABB>& walk) {
    Wall W;
    W.at = at; W.fwd = glm::normalize(fwd); W.out = glm::vec2(-W.fwd.y, W.fwd.x) * (side < 0.0f ? -1.0f : 1.0f);      // (away from the track)
    for (int s = 0; s < 3; ++s) {
        Stack S;
        const glm::vec2 c = at + W.fwd * (-0.8f + 0.8f * float(s));
        // (its foot: the lowest ground under its round, a centimetre in)
        float y = ground(c.x, c.y, ctx);
        for (int k = 0; k < 6; ++k) { const float a = 1.047f * float(k); y = std::min(y, ground(c.x + tw::kR * std::cos(a), c.y + tw::kR * std::sin(a), ctx)); }
        S.foot = glm::vec3(c.x, y - 0.01f, c.y);
        S.gi = int(g_stack_count);
        S.look = tw::stack_look(g_stack_count++, s, 3);
        S.key = look_key(S.look);
        S.yaw = float(S.look.seed % 6283u) * 0.001f;
        const float top = float(S.look.n) * tw::kStep;
        S.col = int(walk.size());
        S.col_box = { glm::vec3(c.x - tw::kR, y - 0.3f, c.y - tw::kR), glm::vec3(c.x + tw::kR, y + top, c.y + tw::kR) };
        walk.push_back(S.col_box);
        W.lo = glm::min(W.lo, S.col_box.min); W.hi = glm::max(W.hi, S.col_box.max);
        W.stacks.push_back(std::move(S));
    }
    g_walls.push_back(std::move(W));
}

}  // namespace tyre_walls

// ---------------------------------------------------------------- the engine's side
namespace {

glm::mat4 stack_frame(const Stack& S) {
    return glm::rotate(glm::translate(glm::mat4(1.0f), S.foot), S.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
}
float ground_at(float x, float z);

int bodies_now() {
    int n = 0;
    for (const Wall& W : g_walls) if (W.awake) for (const Stack& S : W.stacks) n += S.split ? S.look.n : 1;
    return n;
}

}  // namespace

// The ground as the physics will have it (a patch's heights where there is one, else the drawn ground).
namespace {
float ground_at(float x, float z) {
    const int cx = int(std::floor(x / kCell)), cz = int(std::floor(z / kCell));
    auto it = g_cells.find({ cx, cz });
    if (it != g_cells.end() && it->second.h.valid() && it->second.h.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::vector<float>& h = it->second.h.get();
        const glm::vec2 o = cell_origin(cx, cz);
        const float fx = std::clamp(x - o.x, 0.0f, float(kPatchN - 1) - 1e-3f), fz = std::clamp(z - o.y, 0.0f, float(kPatchN - 1) - 1e-3f);
        const int ix = int(fx), iz = int(fz); const float tx = fx - float(ix), tz = fz - float(iz);
        auto H = [&](int i, int j) { return h[size_t(j * kPatchN + i)]; };
        return glm::mix(glm::mix(H(ix, iz), H(ix + 1, iz), tx), glm::mix(H(ix, iz + 1), H(ix + 1, iz + 1), tx), tz);
    }
    return world_ground_height(x, z, g_water, g_oct);
}
}  // namespace

// THE GPU'S SIDE: the prototypes and every stack's and tyre's copies of their parts (the engine's part type is its own:
// this struct is a member's, RoadBreakState::Tyres).
struct VulkanEngine::RoadBreakState::Tyres {
    using Gpu = CastleMeshGpu;
    // a look's parts on the GPU (one mesh and one ray-tracing structure each, shared by every copy)
    struct Proto { std::vector<Gpu> parts; glm::vec3 lo{1e9f}, hi{-1e9f}; };
    std::vector<Proto> protos;                      // [0..5] single tyres k0 k1 r0 r1 w0 w1; then the stacks' looks
    std::map<uint32_t, int> stack_proto;            // look key -> proto
    std::vector<std::vector<Gpu>> sparts;           // by stack: copies of its look's (while whole)
    std::vector<std::array<std::vector<Gpu>, 4>> tparts;     // by stack: copies of each tyre's look (split)
    static Tyres& get() { static Tyres t; return t; }
    static void place(std::vector<Gpu>& parts, const Proto& P, const glm::mat4& xf, const glm::mat4& xf_prev) {
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 q((k & 1) ? P.hi.x : P.lo.x, (k & 2) ? P.hi.y : P.lo.y, (k & 4) ? P.hi.z : P.lo.z);
            const glm::vec3 w(xf * glm::vec4(q, 1.0f));
            lo = glm::min(lo, w); hi = glm::max(hi, w);
        }
        for (Gpu& g : parts) { g.xf = xf; g.xf_prev = xf_prev; g.bmin = lo; g.bmax = hi; }
    }
    bool build(VulkanEngine& E);
    struct Ops;
};

// Build the prototypes (once): every look the walls use, on the GPU, with their levels of detail.
bool VulkanEngine::RoadBreakState::Tyres::build(VulkanEngine& E) {
    if (!load_src()) return false;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::map<std::string, game::LevelMesh>> sets;
    // the single tyres (their frame: origin at the middle of the lowest face)
    for (const char* nm : { "tyre_k0", "tyre_k1", "tyre_r0", "tyre_r1", "tyre_w0", "tyre_w1" }) {
        std::map<std::string, game::LevelMesh> m;
        auto it = g_src.find(nm);
        if (it != g_src.end()) append(m, it->second, glm::mat4(1.0f));
        sets.push_back(std::move(m));
    }
    // the stacks' looks in use
    for (Wall& W : g_walls)
        for (Stack& S : W.stacks) {
            auto f = stack_proto.find(S.key);
            if (f != stack_proto.end()) { S.proto = f->second; continue; }
            std::map<std::string, game::LevelMesh> m;
            for (int k = 0; k < S.look.n; ++k) {
                const char c = k == S.look.black ? 'k' : S.look.colour;
                const char* nm[6] = { "tyre_k0", "tyre_k1", "tyre_r0", "tyre_r1", "tyre_w0", "tyre_w1" };
                auto it = g_src.find(nm[tyre_proto(c, k == 0)]);
                if (it != g_src.end()) append(m, it->second, tyre_in_stack(S.key, k));
            }
            auto st = g_src.find("strap" + std::to_string(S.look.n));
            if (st != g_src.end()) append(m, st->second, glm::rotate(glm::mat4(1.0f), float(S.key % 7u) * 0.3f, glm::vec3(0.0f, 1.0f, 0.0f)));
            S.proto = int(sets.size());
            stack_proto[S.key] = S.proto;
            sets.push_back(std::move(m));
        }
    // their levels of detail on all cores, then the parts
    std::vector<game::LevelMesh*> all;
    for (auto& s : sets) for (auto& [mat, lm] : s) if (!lm.idx.empty()) all.push_back(&lm);
    std::vector<MeshLodAsk> asks;
    for (game::LevelMesh* lm : all) asks.push_back({ reinterpret_cast<const Vertex*>(lm->verts.data()), lm->verts.size(), lm->idx.data(), lm->idx.size() });
    prepare_mesh_lods_many(asks);
    protos.clear();
    size_t tris = 0, verts = 0;
    for (auto& s : sets) {
        Proto P;
        for (auto& [mat, lm] : s) {
            if (lm.idx.empty()) continue;
            P.lo = glm::min(P.lo, lm.bmin); P.hi = glm::max(P.hi, lm.bmax);
            P.parts.push_back(E.make_mesh_part(lm));
            tris += lm.idx.size() / 3; verts += lm.verts.size();
        }
        E.build_mesh_part_blas(P.parts);
        protos.push_back(std::move(P));
    }
    drop_prepared_mesh_lods();
    // every stack's parts: copies, placed where it stands
    sparts.assign(g_stack_count, {}); tparts.assign(g_stack_count, {});
    for (Wall& W : g_walls)
        for (Stack& S : W.stacks) {
            sparts[size_t(S.gi)] = protos[size_t(S.proto)].parts;
            const glm::mat4 F = stack_frame(S);
            place(sparts[size_t(S.gi)], protos[size_t(S.proto)], F, F);
        }
    int lv = 0; uint32_t c0 = 0, cl[8] = {};
    if (!protos.empty() && !protos[2].parts.empty()) {
        const Gpu& g = protos[2].parts[0];
        lv = g.lod_levels; c0 = g.mesh.index_count / 3;
        for (int k = 0; k < lv && k < 8; ++k) cl[k] = g.lod_count[k] / 3;
    }
    log::infof("[tyres] %zu wall pieces, %u stacks, %zu looks (6 tyres + %zu stacks), %zu triangles / %zu vertices in the looks; a red tyre's paint: %u triangles, levels %u %u %u %u; %.0f ms",
               g_walls.size(), g_stack_count, protos.size(), protos.size() - 6, tris, verts, c0, cl[0], cl[1], cl[2], cl[3],
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

namespace {

// ---- network
bool net_on(net::Session* n) { return n && n->role() != net::Role::Off && n->role() != net::Role::Solo; }
void send(net::Session* n, const tw::Msg& m) {
    if (!n || n->role() == net::Role::Off || n->role() == net::Role::Solo || n->role() == net::Role::Connecting) return;
    net::Event e{}; e.kind = net::Event::PropBreak; e.from = n->id();
    tw::pack(m, e.to, e.a, e.b, e.v);
    n->send_event(e);
}
bool authority(net::Session* n) { return !n || n->role() == net::Role::Off || n->role() == net::Role::Solo || n->role() == net::Role::Host; }
float g_send_budget = 0.0f;              // messages this machine may still send this second (the host lets a client have 120)

}  // namespace

// ---- waking, splitting, putting back (a member's: it uses the engine's own)
struct VulkanEngine::RoadBreakState::Tyres::Ops {
    VulkanEngine& E;
    PhysicsWorld* phys;
    net::Session* net;

    // (true: the ground under x, z is in the physics now; false: its heights are still being worked out - the patch
    //  comes the frame they are there, tyres_tick's "wanted" - nothing here waits)
    bool patch_for(float x, float z) {
        if (in_home(x, z) || !phys) return true;
        bool all = true;
        const int cx = int(std::floor(x / kCell)), cz = int(std::floor(z / kCell));
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                // (the cell it is in, and a neighbour when it is within 6 m of that side)
                const glm::vec2 lo(float(cx) * kCell, float(cz) * kCell);
                if (dx < 0 && x - lo.x > 6.0f) continue;
                if (dx > 0 && lo.x + kCell - x > 6.0f) continue;
                if (dz < 0 && z - lo.y > 6.0f) continue;
                if (dz > 0 && lo.y + kCell - z > 6.0f) continue;
                cell_prefetch(cx + dx, cz + dz);
                Cell& C = g_cells[{ cx + dx, cz + dz }];
                C.idle = 0.0f;
                if (C.body) continue;
                if (!cell_ready(C)) { C.want = true; all = false; continue; }      // (worked out ahead: at load for the walls' own cells)
                C.body = phys->add_ground_patch(C.h.get().data(), kPatchN, cell_origin(cx + dx, cz + dz), 1.0f);
                C.want = false;
            }
        return all;
    }
    void make_stack_body(Stack& S, const glm::mat4& xf, glm::vec3 v, glm::vec3 w, bool awake) {
        const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(xf)));
        S.body.id = phys->add_tyre_stack(S.look.n, tw::kR, tw::kHalfW, glm::vec3(xf[3]), q, tw::kMass, tw::inertia(), tw::kRestitution, tw::kFriction, v, w, awake);
        S.body.h = phys->handle_of(S.body.id);
        S.body.xf = S.body.xf_prev = xf; S.body.v = S.body.v_prev = v; S.body.w = w; S.body.rest = {}; S.body.rest_told = false;
    }
    void wake(Wall& W, bool awake_now, bool tell, const char* why) {
        if (W.awake || !phys) return;
        // (room: the oldest still wall that nobody stands by is put back first)
        while (bodies_now() + 12 > kMaxBodies) {
            Wall* old = nullptr;
            for (Wall& o : g_walls) if (o.awake && o.since_move > 2.0f && (!old || o.woke_frame < old->woke_frame)) old = &o;
            if (!old) break;
            reset(*old, authority(net));
        }
        W.awake = true; W.awake_t = 0.0f; W.since_move = 0.0f; W.resend_t = 15.0f; W.woke_frame = E.frame_number_;
        // (the ground not there yet - only in the first second after load or a change of the tiles: the stacks wake
        //  asleep, so they do not fall before their ground is in; a car's touch wakes them by then)
        if (!patch_for(0.5f * (W.lo.x + W.hi.x), 0.5f * (W.lo.z + W.hi.z))) awake_now = false;
        for (Stack& S : W.stacks) {
            // (its walkers' box out of the level - and out of the physics' static world, which the level's boxes went
            //  into at load (world.cpp): there the car's cage met it as a wall and the stack's own body was born in it)
            if (S.col >= 0 && size_t(S.col) < E.world_.aabbs.size() && E.world_.aabbs[size_t(S.col)].min.y > -1000.0f) {
                E.world_.aabbs[size_t(S.col)].min = E.world_.aabbs[size_t(S.col)].max = glm::vec3(0.0f, -9000.0f, 0.0f);
                phys->remove_static_box(0.5f * (S.col_box.min + S.col_box.max), 0.5f * (S.col_box.max - S.col_box.min));
            }
            S.split = false;
            make_stack_body(S, stack_frame(S), glm::vec3(0.0f), glm::vec3(0.0f), awake_now);
        }
        for (JeepState* c : E.jeep_all_) if (c) c->obst_sig = ~size_t(0);      // (the cars' obstacles gathered again: the boxes are gone)
        if (tell) { tw::Msg m; m.op = tw::Op::Wake; m.wall = uint32_t(&W - g_walls.data()); send(net, m); }
        if (log_on()) log::infof("[tyres] wall %d at (%.1f, %.1f) woke (%s): %d bodies now", int(&W - g_walls.data()), double(W.at.x), double(W.at.y), why, bodies_now());
    }
    void free_body(Body& b) { if (b.id && phys) phys->remove_body(b.id); b = Body(); }
    void split(Wall& W, Stack& S, glm::vec3 dv, float hit_h, bool tell) {
        if (S.split || !S.body.id) return;
        const glm::mat4 F = S.body.xf;
        const glm::vec3 up = glm::normalize(glm::vec3(F[1])), foot(F[3]);
        const glm::vec3 com = foot + up * (0.5f * float(S.look.n) * tw::kStep);
        glm::vec3 vs[8], ws[8];
        tw::split(S.look.n, foot, up, com, S.body.v, S.body.w, dv, hit_h, vs, ws);
        // (round 2: struck by a car - the tyres the bumper met leave at most 0.85 of its speed, those above 0.6)
        if (glm::length(g_split_car_v) > 1.0f)
            for (int k = 0; k < S.look.n; ++k) vs[k] = tw::launch_cap(vs[k], g_split_car_v, std::abs((float(k) + 0.5f) * tw::kStep - hit_h) < tw::kStep);
        free_body(S.body);
        S.split = true;
        Tyres& TY = Tyres::get();
        for (int k = 0; k < S.look.n; ++k) {
            const glm::mat4 xf = F * tyre_in_stack(S.key, k);
            Body& b = S.tyres[k];
            const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(xf)));
            b.id = phys->add_tyre_stack(1, tw::kR, tw::kHalfW, glm::vec3(xf[3]), q, tw::kMass, tw::inertia(), tw::kRestitution, tw::kFriction, vs[k], ws[k], true);
            b.h = phys->handle_of(b.id);
            b.xf = b.xf_prev = xf; b.v = b.v_prev = vs[k]; b.w = ws[k];
            const char c = k == S.look.black ? 'k' : S.look.colour;
            const Proto& P = TY.protos[size_t(tyre_proto(c, k == 0))];
            TY.tparts[size_t(S.gi)][size_t(k)] = P.parts;
            place(TY.tparts[size_t(S.gi)][size_t(k)], P, xf, xf);
        }
        TY.sparts[size_t(S.gi)].clear();
        if (tell) { tw::Msg m; m.op = tw::Op::Split; m.wall = uint32_t(&W - g_walls.data()); m.slot = tw::kSlotStack + int(&S - W.stacks.data()); m.b = dv; m.a.x = hit_h; send(net, m); }
        if (log_on()) log::infof("[tyres] wall %d stack %d (%d tyres) broke: its speed changed by %.1f m/s at once (struck %.2f m up) - %.1f %.1f %.1f m/s", int(&W - g_walls.data()), int(&S - W.stacks.data()), S.look.n,
                                 double(glm::length(dv)), double(hit_h), double(glm::length(vs[0])), double(glm::length(vs[std::min(1, S.look.n - 1)])), double(glm::length(vs[S.look.n - 1])));
    }
    void reset(Wall& W, bool tell) {
        if (!W.awake) return;
        for (Stack& S : W.stacks) {
            free_body(S.body);
            for (Body& b : S.tyres) free_body(b);
            Tyres& TY = Tyres::get();
            for (auto& tp : TY.tparts[size_t(S.gi)]) tp.clear();
            S.split = false;
            if (S.proto >= 0 && size_t(S.proto) < TY.protos.size()) { TY.sparts[size_t(S.gi)] = TY.protos[size_t(S.proto)].parts; const glm::mat4 F = stack_frame(S); place(TY.sparts[size_t(S.gi)], TY.protos[size_t(S.proto)], F, F); }
            if (S.col >= 0 && size_t(S.col) < E.world_.aabbs.size() && E.world_.aabbs[size_t(S.col)].min.y < -1000.0f) {
                E.world_.aabbs[size_t(S.col)] = S.col_box;
                if (phys) phys->add_static_box(0.5f * (S.col_box.min + S.col_box.max), 0.5f * (S.col_box.max - S.col_box.min));
            }
        }
        W.awake = false;
        for (JeepState* c : E.jeep_all_) if (c) c->obst_sig = ~size_t(0);
        if (tell) { tw::Msg m; m.op = tw::Op::Reset; m.wall = uint32_t(&W - g_walls.data()); send(net, m); }
        if (log_on()) log::infof("[tyres] wall %d built again as it was", int(&W - g_walls.data()));
        ++E.hw_gen_;
    }
    Body* body_of(Wall& W, int slot, Stack** st = nullptr) {
        if (slot >= tw::kSlotStack) {
            const int s = slot - tw::kSlotStack;
            if (s < 0 || s >= int(W.stacks.size())) return nullptr;
            if (st) *st = &W.stacks[size_t(s)];
            return W.stacks[size_t(s)].split ? nullptr : &W.stacks[size_t(s)].body;
        }
        int k = slot;
        for (Stack& S : W.stacks) {
            if (k < S.look.n) { if (st) *st = &S; return S.split ? &S.tyres[k] : nullptr; }
            k -= S.look.n;
        }
        return nullptr;
    }
    int slot_of(const Wall& W, const Stack& S, int k) {
        if (k < 0) return tw::kSlotStack + int(&S - W.stacks.data());
        int n = 0;
        for (const Stack& o : W.stacks) { if (&o == &S) return n + k; n += o.look.n; }
        return 0;
    }
};

namespace {

// the VIBE_TEST_TYRES drive
struct TestRun { int stage = 0; int wall = -1; glm::vec3 from{0.0f}, dir{0.0f}, aim{0.0f}; float kmh = 40.0f; int cam = 0; float t = 0.0f, v_before = 0.0f, v_min = 1e9f, t_hit = 0.0f; bool hit = false; };
TestRun g_test;

}  // namespace

// ---------------------------------------------------------------- each frame
void VulkanEngine::RoadBreakState::tyres_tick(VulkanEngine& E, float dt) {
    if (g_walls.empty() || g_failed) return;
    dt = std::clamp(dt, 0.0f, 0.1f);
    PhysicsWorld* phys = E.physics_.get();
    g_water = E.rt_.water_level;
    g_oct = std::clamp(E.rt_.terrain_raymarch_octaves, 4, 24);      // (as sample_terrain_height: the ground as drawn)
    Tyres::Ops ops{ E, phys, E.net_ };
    Tyres& TY = Tyres::get();
    if (!g_built) {
        g_built = true;
        if (!TY.build(E)) { g_failed = true; return; }
    }
    if (!globe::current().home) {
        // (another chart: no wall is drawn; loose ones are put back)
        for (Wall& W : g_walls) ops.reset(W, false);
        return;
    }
    const float g = phys ? phys->gravity() : 25.0f;
    g_send_budget = std::min(60.0f, g_send_budget + 60.0f * dt);
    bool changed = false;

    // ---- THE FEET ON THE GROUND AS DRAWN (2026-12-05, round 2). The track handed its walls over at load, their feet
    // on its own idea of the ground (the shelf + the track's carving, worked out exactly) - not quite what is drawn
    // (the formula at the terrain's octaves + the region tiles' carving, which stream in later). Each stack's foot is
    // put on the lowest drawn ground under its round (sample_terrain_height, what the eye sees), once and again whenever
    // the region tiles change; the ground's patches (the bodies' ground) are the same formula at the same octaves.
    if (const void* reg = region::active().get(); (!g_seated || reg != g_regions_seen) && !g_seat_job.valid()) {
        g_seated = true; g_regions_seen = reg;
        std::vector<SeatAsk> ask;
        for (size_t wi = 0; wi < g_walls.size(); ++wi) {
            if (g_walls[wi].awake) continue;
            for (size_t si = 0; si < g_walls[wi].stacks.size(); ++si) { const Stack& S = g_walls[wi].stacks[si]; ask.push_back({ uint32_t(wi), uint32_t(si), glm::vec2(S.foot.x, S.foot.z) }); }
        }
        const float wl = g_water;
        g_seat_job = std::async(std::launch::async, [&E, ask = std::move(ask), wl]() mutable {
            jobs::Background bg;
            SeatResult r;
            r.ask = std::move(ask);
            r.y.resize(r.ask.size());
            for (size_t k = 0; k < r.ask.size(); ++k) {
                const glm::vec2 c = r.ask[k].at;
                float y = E.sample_terrain_height(c.x, c.y);
                for (int j = 0; j < 6; ++j) { const float a = 1.047f * float(j); y = std::min(y, E.sample_terrain_height(c.x + tw::kR * std::cos(a), c.y + tw::kR * std::sin(a))); }
                r.y[k] = y - 0.01f;
                r.worst_car = std::max(r.worst_car, std::abs(E.sample_terrain_height(c.x, c.y) - world_ground_height(c.x, c.y, wl, 9)));      // (the drawn ground against the car's: 9 octaves)
            }
            return r;
        });
    }
    if (g_seat_job.valid() && g_seat_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        CPU_SCOPE("+tyre-seat");
        const SeatResult r = g_seat_job.get();
        int moved = 0; float worst = 0.0f;
        const float worst_car = r.worst_car;
        std::vector<PhysicsWorld::StaticBox> add;
        for (size_t k = 0; k < r.ask.size(); ++k) {
            const SeatAsk& a = r.ask[k];
            if (a.wall >= g_walls.size() || g_walls[a.wall].awake || a.stack >= g_walls[a.wall].stacks.size()) continue;
            Stack& S = g_walls[a.wall].stacks[a.stack];
            const float y = r.y[k];
            if (std::abs(y - S.foot.y) > 0.005f) {
                ++moved; worst = std::max(worst, std::abs(y - S.foot.y));
                collision::AABB nb = S.col_box; nb.min.y = y - 0.3f; nb.max.y = y + float(S.look.n) * tw::kStep;
                if (S.col >= 0 && size_t(S.col) < E.world_.aabbs.size() && E.world_.aabbs[size_t(S.col)].min.y > -1000.0f) {
                    E.world_.aabbs[size_t(S.col)] = nb;
                    if (phys && phys->remove_static_box(0.5f * (S.col_box.min + S.col_box.max), 0.5f * (S.col_box.max - S.col_box.min)))
                        add.push_back({ 0.5f * (nb.min + nb.max), 0.5f * (nb.max - nb.min) });
                }
                S.col_box = nb; S.foot.y = y;
                if (S.proto >= 0 && size_t(S.gi) < TY.sparts.size() && !S.split) { const glm::mat4 F = stack_frame(S); Tyres::place(TY.sparts[size_t(S.gi)], TY.protos[size_t(S.proto)], F, F); }
                changed = true;
            }
        }
        if (phys && !add.empty()) phys->add_static_boxes(add.data(), add.size());
        for (Wall& W : g_walls) {
            if (W.awake) continue;
            W.lo = glm::vec3(1e9f); W.hi = glm::vec3(-1e9f);
            for (const Stack& S : W.stacks) { W.lo = glm::min(W.lo, S.col_box.min); W.hi = glm::max(W.hi, S.col_box.max); }
        }
        if (moved) for (JeepState* c : E.jeep_all_) if (c) c->obst_sig = ~size_t(0);
        // (the patches worked out before the tiles came: again)
        for (auto it = g_cells.begin(); it != g_cells.end();) {
            if (!it->second.body && (!it->second.h.valid() || it->second.h.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) it = g_cells.erase(it); else ++it;
        }
        // (every wall's cells worked out now, off the main thread: a wall that wakes finds its ground made - outside
        //  the home tile, where the physics has none of its own)
        for (const Wall& W : g_walls) {
            const glm::vec3 c = 0.5f * (W.lo + W.hi);
            if (in_home(c.x, c.z)) continue;
            const int cx = int(std::floor(c.x / kCell)), cz = int(std::floor(c.z / kCell));
            for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) { cell_prefetch(cx + dx, cz + dz); g_cells[{ cx + dx, cz + dz }].wall = true; }
        }
        if (log_on()) log::infof("[tyres] feet put on the ground as drawn: %d stacks moved, by up to %.2f m; the drawn ground and the car's differ by up to %.2f m under them", moved, double(worst), double(worst_car));
    }

    const glm::vec3 eye = E.player_.eye_position();
    g_eye = eye;

    // ---- the ground's patches: those wanted before their heights were there, made now that they are
    if (phys) for (auto& kv : g_cells) {
        Cell& C = kv.second;
        if (!C.want || C.body || !cell_ready(C)) continue;
        C.body = phys->add_ground_patch(C.h.get().data(), kPatchN, cell_origin(kv.first.first, kv.first.second), 1.0f);
        C.want = false;
    }
    // ---- worked out ahead for the walls near the eye; let go when unused for 20 s (a wall's own cells are kept)
    if (static float pf = 0.0f; (pf -= dt) <= 0.0f) {
        pf = 1.0f;
        for (const Wall& W : g_walls) {
            const glm::vec3 c = 0.5f * (W.lo + W.hi);
            if (in_home(c.x, c.z) || glm::distance(glm::vec2(c.x, c.z), glm::vec2(eye.x, eye.z)) > kPrefetch) continue;
            cell_prefetch(int(std::floor(c.x / kCell)), int(std::floor(c.z / kCell)));
        }
        for (auto it = g_cells.begin(); it != g_cells.end();) {
            Cell& C = it->second;
            C.idle += 1.0f;
            const glm::vec2 m = cell_origin(it->first.first, it->first.second) + glm::vec2(0.5f * float(kPatchN));
            const bool close_by = glm::distance(m, glm::vec2(eye.x, eye.z)) < kPrefetch + 60.0f;
            if (C.body && C.idle > 20.0f && phys) { phys->remove_body(C.body); C.body = 0; }
            if (!C.body && !C.wall && !C.want && !close_by && cell_ready(C)) { it = g_cells.erase(it); continue; }
            ++it;
        }
    }

    // ---- the cars near the walls: the simulated one (it pays what it pushes) and the others (they wake walls)
    JeepState* me = (E.jeep_ && E.jeep_->posed && E.jeep_->spawned && phys && phys->vehicle_exists()) ? E.jeep_ : nullptr;

    // VIBE_TEST_TYRES=<frame>[,<km/h>[,<cam>]]: the car put 18 m before the tyre wall nearest the eye, driven square into it
    if (static const char* tt = std::getenv("VIBE_TEST_TYRES"); tt && me) {      // VIBE_TEST_TYRES=<frame>[,<km/h>[,<cam>]]: the car driven square into the tyre wall nearest the eye (cam 1: the eye put beside it)
        TestRun& T = g_test;
        if (T.stage == 0 && int(E.frame_number_) >= std::atoi(tt)) {
            if (const char* c = std::strchr(tt, ',')) { T.kmh = float(std::atof(c + 1)); if (const char* k = std::strchr(c + 1, ',')) T.cam = std::atoi(k + 1); }
            float bd = 1e9f;
            for (size_t i = 0; i < g_walls.size(); ++i) {
                const float d = glm::distance(g_walls[i].at, glm::vec2(eye.x, eye.z));
                if (d < bd) { bd = d; T.wall = int(i); }
            }
            T.stage = 1;
            if (T.wall >= 0) {
                const Wall& W = g_walls[size_t(T.wall)];
                const Stack& mid = W.stacks[1];
                T.aim = mid.foot;
                T.dir = glm::normalize(glm::vec3(W.out.x, 0.0f, W.out.y));        // (from the track's side, square into it)
                T.from = T.aim - T.dir * 18.0f;
                const float gy = ground_at(T.from.x, T.from.z);
                phys->vehicle_teleport(glm::vec3(T.from.x, gy + 0.6f, T.from.z), std::atan2(-T.dir.x, -T.dir.z));
                phys->vehicle_state(me->st);
                me->body_prev = me->st.body; me->patch_valid = false; me->patch_centre = glm::vec2(1e9f); me->obst_centre = glm::vec2(1e9f);
                if (E.cdmg_) E.cdmg_->blow_skip = 3;
                if (T.cam == 1) {
                    // (the eye 7 m along the wall from its middle and 3 m toward the track, looking at it)
                    const glm::vec3 f(W.fwd.x, 0.0f, W.fwd.y);
                    glm::vec3 p = T.aim + f * 6.0f - T.dir * 3.5f;
                    p.y = ground_at(p.x, p.z) + 0.95f;
                    E.player_.position = p; E.player_.velocity = glm::vec3(0.0f);
                    const glm::vec3 to = T.aim + glm::vec3(0.0f, 0.45f, 0.0f) - E.player_.eye_position();
                    E.player_.yaw = std::atan2(to.x, -to.z);
                    E.player_.pitch = std::atan2(to.y, glm::length(glm::vec2(to.x, to.z)));
                }
                T.stage = 2;
                log::infof("[tyres] test: the car (%s, %.0f kg) put 18 m before tyre wall %d at (%.1f, %.1f, %.1f), driven into it at %.0f km/h",
                           me->dir.c_str(), double(me->tune.mass), T.wall, double(T.aim.x), double(T.aim.y), double(T.aim.z), double(T.kmh));
            } else log::infof("[tyres] test: no tyre wall");
        }
        if (T.stage == 2) {
            const glm::vec3 p(me->st.body[3]);
            const float gone = glm::dot(p - T.from, T.dir), v = glm::dot(me->st.velocity, T.dir);
            T.t += dt;
            if (gone < 16.0f && v < T.kmh / 3.6f) phys->vehicle_push(T.dir * (me->tune.mass * std::min(T.kmh / 3.6f - v, 3.0f)));
            if (gone > 15.0f && !T.hit) { T.hit = true; T.v_before = v; }
            if (T.hit) T.v_min = std::min(T.v_min, v);
            if (T.hit && T.t_hit >= 0.0f && (T.t_hit += dt) > 0.4f) {      // (how fast its tyres left: against the car's speed before the blow)
                T.t_hit = -1.0f;
                float vmax = 0.0f, vsum = 0.0f; int nb = 0;
                for (const Stack& S : g_walls[size_t(T.wall)].stacks) for (int k = 0; k < (S.split ? S.look.n : 1); ++k) { const Body& b = S.split ? S.tyres[k] : S.body; const float sp = glm::length(b.v); vmax = std::max(vmax, sp); vsum += sp; ++nb; }
                log::infof("[tyres] test: 0.4 s after the blow its tyres move at up to %.1f m/s, %.1f on average (the car came at %.1f m/s: x %.2f, x %.2f)", double(vmax), double(vsum / std::max(nb, 1)), double(T.v_before), double(vmax / std::max(T.v_before, 0.1f)), double(vsum / std::max(nb, 1) / std::max(T.v_before, 0.1f)));
            }
            if (static float lt = 0.0f; (lt += dt) > 0.25f || (gone > 13.0f && gone < 19.0f)) {
                lt = 0.0f;
                int live = 0; for (const collision::AABB& a : E.world_.aabbs) { const glm::vec3 c = 0.5f * (a.min + a.max); if (a.min.y > -100.0f && glm::distance(glm::vec2(c.x, c.z), glm::vec2(T.aim.x, T.aim.z)) < 3.0f) ++live; }
                log::infof("[tyres] test: frame %d, the car %.1f m on, %.1f m/s (%.0f km/h), %.2f m over the ground, %d boxes by the aim", int(E.frame_number_), double(gone), double(v), double(v * 3.6f), double(p.y - ground_at(p.x, p.z)), live);
            }
            if (static bool once = false; !once) {
                once = true;      // (what else stands in the car's way: boxes of the level within 2 m of its line)
                for (size_t i = 0; i < E.world_.aabbs.size(); ++i) {
                    const collision::AABB& a = E.world_.aabbs[i];
                    const glm::vec3 c = 0.5f * (a.min + a.max);
                    const float along = glm::dot(c - T.from, T.dir), off = glm::length(glm::vec2(c.x - (T.from.x + T.dir.x * along), c.z - (T.from.z + T.dir.z * along)));
                    if (along > 0.0f && along < 26.0f && off < 2.5f + 0.5f * glm::length(glm::vec2(a.max.x - a.min.x, a.max.z - a.min.z)))
                        log::infof("[tyres] test: in the way, box %zu at %.1f m (%.1f off), %.1f x %.1f x %.1f m", i, double(along), double(off), double(a.max.x - a.min.x), double(a.max.y - a.min.y), double(a.max.z - a.min.z));
                }
            }
            if (T.t > 12.0f || gone > 40.0f) {
                T.stage = 3;
                log::infof("[tyres] test: done - the car came at %.1f km/h, its slowest after %.1f km/h", double(T.v_before * 3.6f), double(T.v_min * 3.6f));
            }
        }
        if (T.cam == 1 && T.stage >= 2) E.player_.velocity = glm::vec3(0.0f);
    }

    // ---- THE OTHER CARS (2026-12-05, round 2): the traffic's cars (npc_cars_: the models lent to the NPC cars near
    // the eye) and the other players' cars. They wake walls as the simulated car does, and a tyre they push makes
    // them pay: an NPC car's speed changes by what the tyres took (npc::World::push_car - the authority's). One that
    // is not a body of the physics (only the cars within 70 m of the simulated car are: jeep.cpp vehicle_set_cars)
    // pushes the tyres itself, as a moved body would: the tyre takes its speed along the contact.
    std::vector<Other> others;
    {
        const glm::vec3 mp = me ? glm::vec3(me->st.body[3]) : glm::vec3(1e9f);
        auto add_other = [&](JeepState* c, glm::vec3 v, int agent) {
            Other o; o.agent = agent; o.v = v; o.mass = std::max(c->tune.mass, 300.0f);
            c->body_box(o.hx, o.z0, o.z1); o.hl = 0.5f * (o.z1 - o.z0);
            o.cc = glm::vec3(c->st.body * glm::vec4(0.0f, 0.0f, 0.5f * (o.z0 + o.z1), 1.0f));
            o.right = glm::vec3(c->st.body[0]); o.right.y = 0.0f; o.right = glm::length(o.right) > 1e-4f ? glm::normalize(o.right) : glm::vec3(1, 0, 0);
            o.fwd = -glm::vec3(c->st.body[2]); o.fwd.y = 0.0f; o.fwd = glm::length(o.fwd) > 1e-4f ? glm::normalize(o.fwd) : glm::vec3(0, 0, -1);
            o.ground = c->st.body[3].y;
            const glm::vec3 p(c->st.body[3]);
            o.in_jolt = me && std::abs(p.x - mp.x) < 70.0f && std::abs(p.z - mp.z) < 70.0f && std::abs(p.y - mp.y) < 30.0f;
            // (near a wall at all?)
            for (const Wall& W : g_walls) if (std::abs(W.at.x - p.x) < 40.0f && std::abs(W.at.y - p.z) < 40.0f) { others.push_back(o); return; }
        };
        for (JeepState* c : E.jeep_all_) if (c && c != me && c->posed) add_other(c, c->st.velocity, -1);
        for (const NpcCar& nc : E.npc_cars_) {
            if (nc.agent < 0 || !nc.car || !nc.car->posed || size_t(nc.agent) >= E.npc_views_.size()) continue;
            const npc::View& v = E.npc_views_[size_t(nc.agent)];
            add_other(nc.car, glm::vec3(std::sin(v.yaw), 0.0f, -std::cos(v.yaw)) * v.speed, nc.agent);
        }
    }

    // ---- WAKE: walls a car is about to reach, that the player walks into
    {
        std::vector<JeepState*> cars;
        for (JeepState* c : E.jeep_all_) if (c && c->posed) cars.push_back(c);
        if (me && std::find(cars.begin(), cars.end(), me) == cars.end()) cars.push_back(me);
        for (JeepState* c : cars) {
            const glm::vec3 cv = c->st.velocity;
            const float sp = glm::length(glm::vec2(cv.x, cv.z));
            if (!(sp > 0.2f) || !std::isfinite(sp)) continue;
            float hx, z0, z1; c->body_box(hx, z0, z1);
            const float hl = 0.5f * (z1 - z0);
            const glm::vec3 cc(c->st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
            glm::vec3 right(c->st.body[0]); right.y = 0.0f; right = glm::length(right) > 1e-4f ? glm::normalize(right) : glm::vec3(1, 0, 0);
            glm::vec3 fwd = -glm::vec3(c->st.body[2]); fwd.y = 0.0f; fwd = glm::length(fwd) > 1e-4f ? glm::normalize(fwd) : glm::vec3(0, 0, -1);
            const float vf = glm::dot(cv, fwd);
            const float reach = tw::wake_reach(sp);
            for (Wall& W : g_walls) {
                if (W.awake) continue;
                const glm::vec3 wc = 0.5f * (W.lo + W.hi);
                const glm::vec3 d = wc - cc;
                if (std::abs(d.y) > 4.0f || std::abs(d.x) + std::abs(d.z) > reach + hl + 8.0f) continue;
                const float lx = glm::dot(d, right), lz = glm::dot(d, fwd);
                const float ahead = vf >= 0.0f ? reach : 1.5f, behind = vf < 0.0f ? reach : 1.5f;
                if (std::abs(lx) < hx + 1.6f + 1.2f && lz > -hl - behind - 1.6f && lz < hl + ahead + 1.6f)
                    ops.wake(W, true, c == me, c == me ? "the car" : "another car");
            }
        }
        for (const Other& o : others) {
            if (o.agent < 0) continue;                    // (the players' cars: above)
            const float sp = glm::length(glm::vec2(o.v.x, o.v.z));
            if (!(sp > 0.2f)) continue;
            const float vf = glm::dot(o.v, o.fwd), reach = tw::wake_reach(sp);
            for (Wall& W : g_walls) {
                if (W.awake) continue;
                const glm::vec3 d = 0.5f * (W.lo + W.hi) - o.cc;
                if (std::abs(d.y) > 4.0f || std::abs(d.x) + std::abs(d.z) > reach + o.hl + 8.0f) continue;
                const float lx = glm::dot(d, o.right), lz = glm::dot(d, o.fwd);
                const float ahead = vf >= 0.0f ? reach : 1.5f, behind = vf < 0.0f ? reach : 1.5f;
                if (std::abs(lx) < o.hx + 2.8f && lz > -o.hl - behind - 1.6f && lz < o.hl + ahead + 1.6f) ops.wake(W, true, false, "a car of the traffic");
            }
        }
        // the player on foot, walking into a stack
        if (!(me && me->driving)) {
            const glm::vec3 pp = E.player_.position, pv = E.player_.velocity;
            const float ps = glm::length(glm::vec2(pv.x, pv.z));
            for (Wall& W : g_walls) {
                if (W.awake || std::abs(W.at.x - pp.x) > 4.0f || std::abs(W.at.y - pp.z) > 4.0f) continue;
                for (const Stack& S : W.stacks) {
                    const glm::vec2 d(S.foot.x - pp.x, S.foot.z - pp.z);
                    const float dl = glm::length(d);
                    if (dl < tw::kR + 0.3f + 0.25f && ps > 0.5f && glm::dot(glm::vec2(pv.x, pv.z), d) > 0.0f && pp.y - 0.9f < S.foot.y + float(S.look.n) * tw::kStep) { ops.wake(W, true, true, "the player"); break; }
                }
            }
        }
    }

    // ---- THE LOOSE WALLS
    glm::vec3 car_J(0.0f), car_at(0.0f); float car_Jn = 0.0f;
    float hx = 0.0f, z0 = 0.0f, z1 = 0.0f, hl = 0.0f; glm::vec3 cc(0.0f), cright(1, 0, 0), cfwd(0, 0, -1), cv(0.0f); float cground = 0.0f;
    if (me) {
        me->body_box(hx, z0, z1); hl = 0.5f * (z1 - z0);
        cc = glm::vec3(me->st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
        cright = glm::vec3(me->st.body[0]); cright.y = 0.0f; cright = glm::length(cright) > 1e-4f ? glm::normalize(cright) : glm::vec3(1, 0, 0);
        cfwd = -glm::vec3(me->st.body[2]); cfwd.y = 0.0f; cfwd = glm::length(cfwd) > 1e-4f ? glm::normalize(cfwd) : glm::vec3(0, 0, -1);
        cv = me->st.velocity;
        cground = glm::vec3(me->st.body[3]).y;
    }
    auto car_gap = [&](glm::vec3 p, float r) {
        if (!me) return 1e9f;
        const glm::vec3 d = p - cc;
        const float lx = glm::dot(d, cright), lz = glm::dot(d, cfwd);
        const float qx = glm::clamp(lx, -hx, hx), qz = glm::clamp(lz, -hl, hl);
        return glm::length(glm::vec2(lx - qx, lz - qz)) - r;
    };
    const bool auth = authority(E.net_);
    const bool client = E.net_ && E.net_->role() == net::Role::Client;
    const glm::vec3 ppos = E.player_.position, pvel = E.player_.velocity;
    const bool on_foot = !(me && me->driving);
    int n_moving = 0;
    for (Wall& W : g_walls) {
        if (!W.awake) continue;
        W.awake_t += dt;
        bool moving = false;
        const int wi = int(&W - g_walls.data());
        auto do_body = [&](Stack& S, Body& b, int tyre_k) {
            if (!b.id || !phys) return;
            g_split_car_v = glm::vec3(0.0f);
            glm::mat4 m;
            b.xf_prev = b.xf;
            if (phys->get_body_world_matrix_h(b.h, m) && std::isfinite(m[3].x + m[3].y + m[3].z)) b.xf = m;
            b.v_prev = b.v;
            phys->body_motion_h(b.h, b.v, b.w);
            b.active = phys->is_body_active_h(b.h);
            const int n = tyre_k < 0 ? S.look.n : 1;
            const glm::vec3 up = glm::normalize(glm::vec3(b.xf[1]));
            const glm::vec3 com = glm::vec3(b.xf[3]) + up * (0.5f * float(n) * tw::kStep);
            const glm::vec3 dv = b.v - b.v_prev + glm::vec3(0.0f, g * dt, 0.0f);
            // through the ground (a fast one past a patch's edge): laid on it, still
            const float gy = ground_at(com.x, com.z);
            if (com.y < gy - 1.0f) {
                glm::mat4 put = glm::translate(glm::mat4(1.0f), glm::vec3(com.x, gy + 0.005f, com.z));
                phys->set_body_pose_h(b.h, glm::vec3(put[3]), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), false);
                phys->set_body_motion_h(b.h, glm::vec3(0.0f), glm::vec3(0.0f));
                b.xf = put; b.v = glm::vec3(0.0f); b.w = glm::vec3(0.0f);
            }
            // the other cars: one that is no body of the physics pushes it as a moved body would; each is held to a
            // believable launch speed and pays what the tyre took
            for (Other& o : others) {
                glm::vec3 nrm; const float og = o.gap(com, tw::kR, nrm);
                if (og > 0.6f) continue;
                g_split_car_v = o.v;
                const glm::vec3 v0 = b.v;
                if (!o.in_jolt && og < 0.02f) {
                    const float closing = glm::dot(o.v - b.v, nrm);
                    if (closing > 0.0f) { b.v += nrm * closing; b.active = true; }
                }
                b.v = tw::launch_cap(b.v, o.v, com.y - o.ground < 0.9f);
                if (glm::length(b.v - v0) > 1e-4f) phys->set_body_motion_h(b.h, b.v, b.w);
                const glm::vec3 got = dv + (b.v - v0);
                if (glm::length(glm::vec2(got.x, got.z)) > 0.05f) o.J += tw::car_push_back(tw::kMass * float(n), got, o.v, o.mass * 2.0f);
            }
            if (b.active) {
                moving = true; ++n_moving;
                ops.patch_for(com.x, com.z);
                // rolling and scrubbing on the ground
                const float lowest = com.y - (tw::kR * std::sqrt(std::max(0.0f, 1.0f - up.y * up.y)) + 0.5f * float(n) * tw::kStep * std::abs(up.y));
                if (lowest - gy < 0.06f) {
                    glm::vec3 v2 = b.v, w2 = b.w;
                    if (n == 1) tw::roll_drag(v2, w2, up, glm::vec3(0.0f, 1.0f, 0.0f), g, dt);
                    tw::scrub_spin(w2, up, glm::vec3(0.0f, 1.0f, 0.0f), g, dt);
                    if (glm::length(v2 - b.v) + glm::length(w2 - b.w) > 1e-5f) { phys->set_body_motion_h(b.h, v2, w2); b.v = v2; b.w = w2; }
                }
                // the car that pushed it pays for what it gained (and a client tells the host how it left)
                const float gap = car_gap(com, tw::kR);
                glm::vec3 got = dv;
                if (gap < 0.6f && me) {
                    const glm::vec3 v0 = b.v;
                    b.v = tw::launch_cap(b.v, cv, com.y - cground < 0.9f);      // (round 2: 0.85 of the car's speed for the struck, 0.6 the rest)
                    if (glm::length(b.v - v0) > 1e-4f) { phys->set_body_motion_h(b.h, b.v, b.w); got += b.v - v0; }
                    g_split_car_v = cv;
                }
                if (gap < 0.5f && glm::length(glm::vec2(got.x, got.z)) > 0.05f) {
                    const glm::vec3 J = tw::car_push_back(tw::kMass * float(n), got, cv, me ? me->tune.mass * 2.0f : 0.0f);
                    if (glm::length(J) > 0.0f) {
                        car_J += J; car_Jn += glm::length(J); car_at += com * glm::length(J);
                        if (client) { b.kick_t = 0.12f; b.kick_v = b.v; }
                    }
                }
                // a stack whose speed jumped: its straps snap
                if (tyre_k < 0 && !S.split && tw::stack_breaks(dv)) {
                    float hit_h = 0.5f * float(n) * tw::kStep;
                    if (gap < 0.6f) hit_h = std::clamp(cground + 0.45f - glm::vec3(b.xf[3]).y, 0.0f, float(n) * tw::kStep);
                    if (auth || !net_on(E.net_)) { ops.split(W, S, dv, hit_h, auth && net_on(E.net_)); return; }
                }
                // a player on foot walking or running into it
                if (on_foot) {
                    const glm::vec2 d(com.x - ppos.x, com.z - ppos.z);
                    const float dl = glm::length(d);
                    if (dl < tw::kR + 0.35f && dl > 1e-3f && ppos.y - 0.9f < com.y + 0.4f && ppos.y + 0.9f > com.y - 0.4f && b.push_t <= 0.0f) {
                        const glm::vec2 dn = d / dl;
                        const float closing = glm::dot(glm::vec2(pvel.x, pvel.z), dn) - glm::dot(glm::vec2(b.v.x, b.v.z), dn);
                        const float J = tw::player_push(closing);
                        if (J > 0.0f) { phys->apply_impulse_at_h(b.h, glm::vec3(dn.x, 0.15f, dn.y) * J, glm::vec3(com.x, ppos.y - 0.45f, com.z)); b.push_t = 0.3f; }
                    }
                }
                b.rest.t = 0.0f;
            } else {
                // asleep: the player may still push it
                if (on_foot) {
                    const glm::vec2 d(com.x - ppos.x, com.z - ppos.z);
                    const float dl = glm::length(d);
                    if (b.push_t <= 0.0f && dl < tw::kR + 0.33f && dl > 1e-3f && ppos.y - 0.9f < com.y + 0.4f && ppos.y + 0.9f > com.y - 0.4f) {
                        const glm::vec2 dn = d / dl;
                        const float J = tw::player_push(glm::dot(glm::vec2(pvel.x, pvel.z), dn));
                        if (J > 0.0f) { phys->apply_impulse_at_h(b.h, glm::vec3(dn.x, 0.15f, dn.y) * J, glm::vec3(com.x, ppos.y - 0.45f, com.z)); b.push_t = 0.3f; }
                    }
                }
            }
            b.push_t -= dt;
            const bool still = !b.active || tw::rest_step(b.rest, b.v, b.w, dt);
            // (the log: where it came to lie against the ground as drawn - its lowest point on it, within a few cm)
            if (b.active) b.moved_once = true;
            if (still && b.moved_once && !b.rest_seen && log_on()) {
                static int told = 0;
                if (told++ < 16) {
                    const float low = com.y - (tw::kR * std::sqrt(std::max(0.0f, 1.0f - up.y * up.y)) + 0.5f * float(n) * tw::kStep * std::abs(up.y));
                    log::infof("[tyres] at rest at (%.1f, %.1f): its lowest point %+.3f m from the ground as drawn (%+.3f from the car's), %s", double(com.x), double(com.z), double(low - E.sample_terrain_height(com.x, com.z)), double(low - world_ground_height(com.x, com.z, g_water, 9)), up.y > 0.8f || up.y < -0.8f ? "lying flat" : "on its edge");
                }
            }
            b.rest_seen = still && b.moved_once;
            // the host tells where it came to rest (once; again every 15 s for all)
            if (still && !b.rest_told && auth && net_on(E.net_) && g_send_budget >= 1.0f) {
                tw::Msg msg; msg.op = tw::Op::Rest; msg.wall = uint32_t(wi); msg.slot = ops.slot_of(W, S, tyre_k);
                msg.a = glm::vec3(b.xf[3]); msg.b = tw::rotvec(glm::quat_cast(glm::mat3(b.xf)));
                send(E.net_, msg); g_send_budget -= 1.0f; b.rest_told = true;
            }
            if (!still) b.rest_told = false;
            // a client tells the host how its car left it
            if (b.kick_t > 0.0f) {
                b.kick_t -= dt;
                if (b.kick_t <= 0.0f && g_send_budget >= 1.0f) {
                    tw::Msg msg; msg.op = tw::Op::Kick; msg.wall = uint32_t(wi); msg.slot = ops.slot_of(W, S, tyre_k);
                    msg.a = glm::vec3(b.xf[3]); msg.b = b.kick_v;
                    send(E.net_, msg); g_send_budget -= 1.0f;
                }
            }
        };
        for (Stack& S : W.stacks) {
            if (!S.split) do_body(S, S.body, -1);
            if (S.split) for (int k = 0; k < S.look.n; ++k) do_body(S, S.tyres[k], k);
            // its parts where its bodies are
            std::vector<CastleMeshGpu>& sp = TY.sparts[size_t(S.gi)];
            if (!S.split && S.body.id) { if (S.body.xf != S.body.xf_prev || sp.empty() || sp[0].xf != S.body.xf) { Tyres::place(sp, TY.protos[size_t(S.proto)], S.body.xf, S.body.xf_prev); changed = true; } else for (CastleMeshGpu& gp : sp) gp.xf_prev = gp.xf; }
            if (S.split)
                for (int k = 0; k < S.look.n; ++k) {
                    Body& b = S.tyres[k];
                    const char c = k == S.look.black ? 'k' : S.look.colour;
                    std::vector<CastleMeshGpu>& tp = TY.tparts[size_t(S.gi)][size_t(k)];
                    if (b.xf != b.xf_prev) { Tyres::place(tp, TY.protos[size_t(tyre_proto(c, k == 0))], b.xf, b.xf_prev); changed = true; }
                    else for (CastleMeshGpu& gp : tp) gp.xf_prev = gp.xf;
                }
        }
        // awake tyres that fly into a still wall wake it
        if (moving)
            for (Stack& S : W.stacks)
                for (int k = 0; k < (S.split ? S.look.n : 1); ++k) {
                    const Body& b = S.split ? S.tyres[k] : S.body;
                    if (!b.id || glm::length(b.v) < 1.0f) continue;
                    const glm::vec3 p(b.xf[3]);
                    for (Wall& O : g_walls) {
                        if (O.awake || std::abs(O.at.x - p.x) > 3.0f || std::abs(O.at.y - p.z) > 3.0f) continue;
                        if (p.x > O.lo.x - 0.4f && p.x < O.hi.x + 0.4f && p.z > O.lo.z - 0.4f && p.z < O.hi.z + 0.4f && p.y < O.hi.y + 0.4f) ops.wake(O, false, false, "a tyre flew into it");
                    }
                }
        if (moving) W.since_move = 0.0f; else W.since_move += dt;
        // the host re-tells every 15 s where a still wall's tyres lie (a late joiner, a client that went away)
        if (auth && net_on(E.net_) && !moving && (W.resend_t -= dt) <= 0.0f) {
            W.resend_t = 15.0f;
            for (Stack& S : W.stacks) for (int k = 0; k < (S.split ? S.look.n : 1); ++k) { Body& b = S.split ? S.tyres[k] : S.body; b.rest_told = false; }
            if (g_send_budget >= 1.0f) { tw::Msg m; m.op = tw::Op::Wake; m.wall = uint32_t(wi); send(E.net_, m); g_send_budget -= 1.0f; }
            for (Stack& S : W.stacks) if (S.split && g_send_budget >= 1.0f) { tw::Msg m; m.op = tw::Op::Split; m.wall = uint32_t(wi); m.slot = tw::kSlotStack + int(&S - W.stacks.data()); send(E.net_, m); g_send_budget -= 1.0f; }
        }
        // PUT BACK when nobody is near (the authority decides; a client far away lets go of its own copy)
        float nearest = glm::distance(glm::vec2(eye.x, eye.z), W.at);
        if (me) nearest = std::min(nearest, glm::distance(glm::vec2(cc.x, cc.z), W.at));
        if (E.mp_) for (const auto& a : E.mp_->avatars) if (a.id) nearest = std::min(nearest, glm::distance(glm::vec2(a.eye.x, a.eye.z), W.at));
        const bool all_rest = W.since_move > 0.5f;
        if ((auth && tw::should_reset(all_rest, W.since_move, nearest)) || (!auth && glm::distance(glm::vec2(eye.x, eye.z), W.at) > tw::kResetFar + 80.0f)) {
            ops.reset(W, auth && net_on(E.net_));
            changed = true;
        }
    }
    // ---- the car pays for what it pushed (soft obstacles: momentum, not a wall)
    if (me && car_Jn > 0.0f && phys) {
        const glm::vec3 at = car_at / car_Jn;
        phys->vehicle_impulse(car_J, glm::vec3(at.x, cground + 0.5f, at.z));
        if (log_on() && glm::length(car_J) > 50.0f) log::infof("[tyres] frame %d: the car pays %.0f kg m/s (%.2f m/s)", int(E.frame_number_), double(glm::length(car_J)), double(glm::length(car_J) / std::max(me->tune.mass, 1.0f)));
        if (log_on()) {
            static float acc = 0.0f, lt = 0.0f; acc += glm::length(car_J); lt += dt;
            if (lt > 0.3f) { log::infof("[tyres] the car (%.0f kg) paid %.0f kg m/s to the tyres it pushed in %.2f s (%.2f m/s of its speed); now %.1f m/s", double(me->tune.mass), double(acc), double(lt), double(acc / std::max(me->tune.mass, 1.0f)), double(glm::length(cv))); acc = 0.0f; lt = 0.0f; }
        }
        // (a puff of the track's dust where they were struck)
        if (gpup::on() && glm::length(car_J) > 40.0f) {
            gpup::Burst bu; bu.kind = gpup::Debris; bu.count = 8u;
            bu.pos = glm::vec3(at.x, cground + 0.1f, at.z); bu.pos_jit = glm::vec3(0.3f, 0.05f, 0.3f);
            bu.vel = glm::vec3(0.0f, 1.5f, 0.0f) + glm::normalize(cv + glm::vec3(1e-4f)) * 1.5f; bu.cone = 0.9f; bu.speed_jit = 0.6f;
            bu.size = 0.015f; bu.size_jit = 0.6f; bu.life = 1.2f; bu.life_jit = 0.4f; bu.color = glm::vec3(0.36f, 0.30f, 0.22f);
            bu.floor_y = cground - 0.02f;
            gpup::emit(bu);
        }
    }
    // ---- the traffic's cars pay for what they pushed (the authority's: its NPC world)
    for (const Other& o : others) {
        if (o.agent < 0 || glm::length(o.J) <= 0.0f || !E.npc_ || E.npc_->replica()) continue;
        E.npc_->push_car(o.agent, o.J / o.mass, 0.0f);
        if (log_on() && glm::length(o.J) > 20.0f) log::infof("[tyres] frame %d: NPC car %d (%.0f kg) pays %.0f kg m/s (%.2f m/s) to the tyres it pushed%s", int(E.frame_number_), o.agent, double(o.mass), double(glm::length(o.J)), double(glm::length(o.J) / o.mass), o.in_jolt ? "" : " (pushed by hand: no body of the physics)");
    }
    if (n_moving > 0) changed = true;
    if (changed) ++E.hw_gen_;
    if (log_on() && E.frame_number_ % 600 == 0) {
        int awake = 0; for (const Wall& W : g_walls) awake += W.awake;
        if (awake) log::infof("[tyres] %d walls loose, %d bodies, %d moving", awake, bodies_now(), n_moving);
    }
}

// ---------------------------------------------------------------- drawn
void VulkanEngine::RoadBreakState::tyres_parts(std::vector<const CastleMeshGpu*>& out) {
    if (!g_built || g_failed || !globe::current().home) return;
    const Tyres& TY = Tyres::get();
    const glm::vec2 e(g_eye.x, g_eye.z);
    for (const Wall& W : g_walls) {
        if (std::abs(W.at.x - e.x) > kDrawReach + 30.0f || std::abs(W.at.y - e.y) > kDrawReach + 30.0f) continue;
        const bool far_off = glm::distance(W.at, e) > kDrawReach;
        for (const Stack& S : W.stacks) {
            if (!S.split) { if (!far_off || W.awake) for (const CastleMeshGpu& g : TY.sparts[size_t(S.gi)]) out.push_back(&g); }
            else for (int k = 0; k < S.look.n; ++k) for (const CastleMeshGpu& g : TY.tparts[size_t(S.gi)][size_t(k)]) out.push_back(&g);
        }
    }
}

// ---------------------------------------------------------------- a bolt
bool VulkanEngine::RoadBreakState::tyres_bolt(VulkanEngine& E, glm::vec3 a, glm::vec3 seg, float& t_best, uint8_t* mat) {
    if (!g_built || g_failed || !globe::current().home) return false;
    const float len = glm::length(seg);
    if (len < 1e-5f) return false;
    const glm::vec3 mid = a + 0.5f * seg;
    float tb = std::min(t_best + 0.3f / len, 2.0f);
    Wall* hw = nullptr; Stack* hs = nullptr; int hk = -1;
    for (Wall& W : g_walls) {
        if (std::abs(W.at.x - mid.x) > 0.5f * len + 3.0f || std::abs(W.at.y - mid.z) > 0.5f * len + 3.0f) continue;
        for (Stack& S : W.stacks)
            for (int k = 0; k < S.look.n; ++k) {
                glm::mat4 F;
                if (S.split) F = S.tyres[k].xf;
                else F = (W.awake ? S.body.xf : stack_frame(S)) * tyre_in_stack(S.key, k);
                F = F * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, tw::kHalfW, 0.0f));
                const glm::mat4 inv = glm::inverse(F);
                const float t = tw::bolt_hit(glm::vec3(inv * glm::vec4(a, 1.0f)), glm::vec3(inv * glm::vec4(seg, 0.0f)));
                if (t < tb) { tb = t; hw = &W; hs = &S; hk = k; }
            }
    }
    if (!hw) return false;
    t_best = tb;
    if (mat) *mat = uint8_t(impact_sparks::Mat::Earth);       // (rubber: no sparks, a puff of its dust)
    Tyres::Ops ops{ E, E.physics_.get(), E.net_ };
    if (!hw->awake) ops.wake(*hw, true, false, "a shot");
    Body& b = hs->split ? hs->tyres[hk] : hs->body;
    if (b.id && E.physics_) E.physics_->apply_impulse_at_h(b.h, glm::normalize(seg) * prop_break::kBullet, a + seg * tb);
    return true;
}

// ---------------------------------------------------------------- a blast
void VulkanEngine::RoadBreakState::tyres_blast(VulkanEngine& E, glm::vec3 pos, float radius) {
    if (!g_built || g_failed || !globe::current().home || radius <= 0.0f || !E.physics_) return;
    Tyres::Ops ops{ E, E.physics_.get(), E.net_ };
    for (Wall& W : g_walls) {
        const glm::vec3 c = 0.5f * (W.lo + W.hi);
        if (glm::distance(c, pos) > radius + 2.0f) continue;
        if (!W.awake) ops.wake(W, true, false, "a blast");
        for (Stack& S : W.stacks)
            for (int k = 0; k < (S.split ? S.look.n : 1); ++k) {
                Body& b = S.split ? S.tyres[k] : S.body;
                if (!b.id) continue;
                const glm::vec3 p = glm::vec3(b.xf[3]) + glm::vec3(0.0f, 0.3f, 0.0f);
                const float d = glm::distance(p, pos);
                if (d > radius) continue;
                const float s = 1.0f - d / radius;
                glm::vec3 away = p - pos; away.y = std::max(away.y, 0.0f);
                away = glm::length(away) > 1e-3f ? glm::normalize(away + glm::vec3(0.0f, 0.5f, 0.0f)) : glm::vec3(0.0f, 1.0f, 0.0f);
                const float m = tw::kMass * float(S.split ? 1 : S.look.n);
                E.physics_->apply_impulse_at_h(b.h, away * (m * std::min(14.0f, 14.0f * s + 1.0f)), p + glm::vec3(0.0f, 0.2f, 0.0f));
            }
    }
}

// ---------------------------------------------------------------- another machine's word
void VulkanEngine::RoadBreakState::tyres_told(VulkanEngine& E, uint32_t to, const float* a, const float* b, float v, uint32_t from) {
    if (E.net_ && from == E.net_->id()) return;
    tw::Msg m;
    if (!tw::unpack(to, a, b, v, m) || m.wall >= g_walls.size() || !g_built || g_failed || !E.physics_) return;
    Wall& W = g_walls[m.wall];
    Tyres::Ops ops{ E, E.physics_.get(), E.net_ };
    const bool host = E.net_ && E.net_->role() == net::Role::Host;
    const bool near_eye = glm::distance(W.at, glm::vec2(E.player_.eye_position().x, E.player_.eye_position().z)) < tw::kResetFar + 60.0f;
    switch (m.op) {
    case tw::Op::Wake:
        if (near_eye || host) ops.wake(W, false, false, "told by another machine");
        break;
    case tw::Op::Reset:
        if (!host) ops.reset(W, false);
        break;
    case tw::Op::Split: {
        if (!near_eye && !host) break;
        if (!W.awake) ops.wake(W, false, false, "told by another machine");
        const int s = m.slot - tw::kSlotStack;
        if (s >= 0 && s < int(W.stacks.size()) && !W.stacks[size_t(s)].split) ops.split(W, W.stacks[size_t(s)], m.b, m.a.x, false);
        break;
    }
    case tw::Op::Rest: case tw::Op::Pose: {
        if (host || !near_eye) break;                      // (the host's word is the truth; the host takes no one's)
        if (!W.awake) ops.wake(W, false, false, "told by another machine");
        Stack* st = nullptr;
        Body* bd = ops.body_of(W, m.slot, &st);
        if (!st) break;
        if (!bd) {
            // (the host has it whole and this machine split it, or the other way round: as the host has it)
            if (m.slot >= tw::kSlotStack && st->split) {
                for (Body& t : st->tyres) ops.free_body(t);
                for (auto& tp : Tyres::get().tparts[size_t(st->gi)]) tp.clear();
                st->split = false;
                ops.make_stack_body(*st, stack_frame(*st), glm::vec3(0.0f), glm::vec3(0.0f), false);
                Tyres& TY = Tyres::get();
                TY.sparts[size_t(st->gi)] = TY.protos[size_t(st->proto)].parts;
                { const glm::mat4 F = stack_frame(*st); Tyres::place(TY.sparts[size_t(st->gi)], TY.protos[size_t(st->proto)], F, F); }
            } else if (m.slot < tw::kSlotStack && !st->split) ops.split(W, *st, glm::vec3(0.0f), 0.3f, false);
            bd = ops.body_of(W, m.slot, &st);
            if (!bd) break;
        }
        const glm::quat q = tw::from_rotvec(m.b);
        const bool rest = m.op == tw::Op::Rest;
        if (rest || glm::distance(glm::vec3(bd->xf[3]), m.a) > 0.6f) {
            E.physics_->set_body_pose_h(bd->h, m.a, q, !rest);
            if (rest) E.physics_->set_body_motion_h(bd->h, glm::vec3(0.0f), glm::vec3(0.0f));
            bd->xf = glm::translate(glm::mat4(1.0f), m.a) * glm::mat4_cast(q);
        }
        break;
    }
    case tw::Op::Kick: {
        if (!host) break;                                  // (a client's word to the host)
        if (!W.awake) ops.wake(W, true, false, "a client's car");
        Stack* st = nullptr;
        Body* bd = ops.body_of(W, m.slot, &st);
        if (!bd && st && st->split && m.slot >= tw::kSlotStack) {
            for (int k = 0; k < st->look.n; ++k) if (glm::distance(glm::vec3(st->tyres[k].xf[3]), m.a) < 1.2f) E.physics_->set_body_motion_h(st->tyres[k].h, m.b, st->tyres[k].w);
            break;
        }
        if (!bd) break;
        if (glm::distance(bd->v, m.b) > 1.0f) {
            if (glm::distance(glm::vec3(bd->xf[3]), m.a) > 0.5f) E.physics_->set_body_pose_h(bd->h, m.a, glm::quat_cast(glm::mat3(bd->xf)), true);
            E.physics_->set_body_motion_h(bd->h, m.b, bd->w);
        }
        break;
    }
    }
}

// ---------------------------------------------------------------- shut down
void VulkanEngine::RoadBreakState::tyres_destroy(VulkanEngine& E) {
    if (g_seat_job.valid()) g_seat_job.wait();      // (its result is let go)
    g_seat_job = {};
    Tyres& TY = Tyres::get();
    for (Wall& W : g_walls) for (Stack& S : W.stacks) {
        if (E.physics_) { if (S.body.id) E.physics_->remove_body(S.body.id); for (Body& b : S.tyres) if (b.id) E.physics_->remove_body(b.id); }
        S.body = Body(); for (Body& b : S.tyres) b = Body();
        W.awake = false;
    }
    for (auto& kv : g_cells) if (kv.second.body && E.physics_) E.physics_->remove_body(kv.second.body);
    g_cells.clear();
    TY.sparts.clear(); TY.tparts.clear();
    for (Tyres::Proto& P : TY.protos) E.destroy_mesh_parts(P.parts);
    TY.protos.clear(); TY.stack_proto.clear();
    g_built = false;
}

}  // namespace vibe
