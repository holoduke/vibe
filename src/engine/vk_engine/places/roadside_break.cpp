// WHAT BREAKS BESIDE THE ROAD (2026-12-04; docs/ARCHITECTURE.md "What breaks beside the road").
//
// The owner: "make signs destructible. with car or shooting. some for little poles and maybe even light poles and
// other small objects. use proper physics and let them break."
//
// The rules (the numbers of each kind of thing, a car's blow, a shot, the swing, the session's memory) are
// engine/prop_break.h (tested). Here they meet the game:
//   * WHAT: the road signs, the stop signs, the street lamps and the reflector posts (highway_furniture.cpp lists
//     them: roadside_props.h road_*), and the race track's marker posts, corner boards and straw bales (handed
//     over by race_track.cpp at start-up and drawn from here: track_*).
//   * A CAR this machine simulates strikes one (rbreak_tick): its outline, swept a frame or two ahead, against the
//     posts. Too slow to snap it (prop_break::hold_speed): nothing here - the post's box in the car's obstacles
//     (hw_rail_boxes) stops it. Faster: its box is taken out of the car's way as far ahead as the longest next frame
//     can carry the car (prop_break::clear_reach; 2026-12-05), and when the car reaches it the thing breaks - the car loses the
//     energy and the momentum of the blow (vehicle_impulse), is dented by what it absorbed (car_damage's hit,
//     with the "known by the speed it lost" dent held off for that step), and the loose part leaves as a body of
//     the physics (Jolt: PhysicsWorld::add_debris_compound - its post and plate as boxes, its mass, the
//     velocity and spin of the blow) that tumbles and comes to rest; beyond the home tile, where the physics has
//     no ground, it gets a patch of the ground as drawn under it (add_ground_patch: a layer the driven car does not
//     meet - 2026-12-05). Its stump stays (drawn only: no box).
//   * A BOLT (rbreak_bolt, from combat.cpp's test against the road's boxes): in a post it weakens it (a light
//     one falls after a few); in a plate it leaves a hole (geometry: the piece's mesh) and kicks the plate - a
//     sign that was shot stands LOOSE, a piece of its own that swings on its post and turns about it, and
//     leans a little for good; in a lamp's head it puts the lamp out. A blast (rbreak_blast) throws down what
//     stands near it.
//   * STREAMING: a piece is drawn while the eye is within kKeep; beyond it its parts are freed, and the
//     session (prop_break::session) keeps that it was broken, where it came to lie and its holes - it is
//     brought back when the eye comes near again. What stands whole is drawn in the roadside's chunks, which
//     are made again when something in them breaks (hw_chunk_remake).
//   * NETWORK: a fall is told to the others (Event PropBreak: the id, the velocity and spin it left with, why);
//     each machine lets its own copy fall from there. Shots are replayed as bolts on every machine (as glass), so
//     holes and swings are each machine's own. A late joiner is not told what fell before (open).
//
// Hooks: VIBE_LOG_BREAK=1 (every break, the car's loss, the piece's way to rest); VIBE_NO_BREAK=1 (nothing breaks:
// as before); VIBE_TEST_BREAK=<frame>[,<km/h>[,<kind>]] (the car is put 14 m before the nearest breakable thing in front of
// the eye and driven into it at that speed, 60 by default; with a kind - "lamp", "sign", "marker", ... - the nearest of
// that kind within 2.5 km, driven at from the road). VIBE_TEST_KNOCK=<frame>[,<km/h>] (a still
// test: the nearest lamp and sign within 60 m of the eye knocked over as by a car at that speed, without a car).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/roadside_break.h"
#include "engine/tyre_wall.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/gpu_particles.h"
#include "engine/impact_sparks.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/net/net_state.h"
#include "engine/net/join_state.h"
#include "engine/physics_world.h"
#include "engine/highway.h"
#include "engine/region_tile.h"
#include "engine/jobs.h"
#include "engine/cpu_prof.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <chrono>
#include <thread>
#include <future>
#include <tuple>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace vibe {

namespace {

using prop_break::Kind;
using prop_break::Phase;
using prop_break::Source;

constexpr float kKeep = 900.0f, kBring = 700.0f;      // a piece is freed beyond kKeep from the eye, brought back within kBring
constexpr size_t kMaxPieces = 256;      // (2026-12-06: 96 before the race track was dressed - a car through a bale wall and a row of cones is thirty pieces)

bool log_on() { static const bool l = std::getenv("VIBE_LOG_BREAK") != nullptr; return l; }      // VIBE_LOG_BREAK=1: every break, the car's loss, the piece's way to rest
bool off() { static const bool o = std::getenv("VIBE_NO_BREAK") != nullptr; return o; }           // VIBE_NO_BREAK=1: nothing breaks (as before)

glm::mat4 frame_of(const roadside::Item& it) {
    glm::mat4 F(1.0f);
    F[0] = glm::vec4(it.ax, 0.0f); F[1] = glm::vec4(0.0f, 1.0f, 0.0f, 0.0f); F[2] = glm::vec4(it.az, 0.0f); F[3] = glm::vec4(it.o, 1.0f);
    return F;
}

// The thing laid down at its foot: turned a quarter about its own x, backwards (its own z goes up: a sign face up, a lamp's
// arm up off the ground), lifted by what of it would be under the ground. For a fallen piece nobody saw come to rest.
glm::mat4 lying_at_foot(const roadside::Item& it) {
    const glm::vec3 foot(it.posts == 1 ? it.post_x[0] : 0.0f, it.post_y0, 0.0f);
    float lift = std::max(it.post_r, 0.05f);
    if (it.plate_h.y > 0.0f) lift = std::max(lift, it.plate_h.z - it.plate_c.z);
    if (it.head_h.y > 0.0f) lift = std::max(lift, it.head_h.z - it.head_c.z);
    glm::mat4 L = glm::translate(glm::mat4(1.0f), foot + glm::vec3(0.0f, lift, 0.0f));
    L = glm::rotate(L, -1.5707963f, glm::vec3(1.0f, 0.0f, 0.0f));
    L = glm::translate(L, -foot);
    return frame_of(it) * L;
}

// a segment (from a, along d, 0..1) against a box (half h about c) in that box's frame: the entry fraction, or 2
float seg_box(glm::vec3 a, glm::vec3 d, glm::vec3 c, glm::vec3 h) {
    float t0 = 0.0f, t1 = 1.0f;
    for (int ax = 0; ax < 3; ++ax) {
        const float lo = c[ax] - h[ax], hi = c[ax] + h[ax];
        if (std::abs(d[ax]) < 1e-7f) { if (a[ax] < lo || a[ax] > hi) return 2.0f; continue; }
        float u0 = (lo - a[ax]) / d[ax], u1 = (hi - a[ax]) / d[ax];
        if (u0 > u1) std::swap(u0, u1);
        t0 = std::max(t0, u0); t1 = std::min(t1, u1);
        if (t0 > t1) return 2.0f;
    }
    return t0;
}

// The holes a piece took, as geometry in its own frame: a dark hole and a ring of bare, pushed-in metal round it on
// the face it went in by, a torn ring on the other.
void hole_meshes(const roadside::Item& it, const prop_break::State* st, std::vector<game::LevelMesh>& out) {
    if (!st || st->holes.empty() || it.plate_h.x <= 0.0f) return;
    game::LevelMesh dark, bare;
    const float zf = it.plate_c.z + it.plate_h.z + 0.004f, zb = it.plate_c.z - it.plate_h.z - 0.004f;
    auto disc = [](game::LevelMesh& m, glm::vec3 c, float r0, float r1, float n_z, float seed) {
        const uint32_t base = uint32_t(m.verts.size());
        const int N = 7;
        const glm::vec3 n(0.0f, 0.0f, n_z);
        for (int k = 0; k < N; ++k) {
            const float a = 6.2831853f * (float(k) + 0.5f * std::sin(seed + float(k))) / float(N);
            const float wob = 1.0f + 0.25f * std::sin(seed * 3.1f + float(k) * 1.7f);
            const glm::vec3 dir(std::cos(a), std::sin(a), 0.0f);
            for (float r : { r0 * wob, r1 * wob }) {
                const glm::vec3 p = c + dir * r;
                m.verts.push_back({ p, n, 0.0f, 0.0f });
                m.bmin = glm::min(m.bmin, p); m.bmax = glm::max(m.bmax, p);
            }
        }
        for (int k = 0; k < N; ++k) {
            const uint32_t i0 = base + uint32_t(2 * k), o0 = i0 + 1, i1 = base + uint32_t(2 * ((k + 1) % N)), o1 = i1 + 1;
            if (n_z > 0.0f) m.idx.insert(m.idx.end(), { i0, o0, o1, i0, o1, i1 });
            else            m.idx.insert(m.idx.end(), { i0, o1, o0, i0, i1, o1 });
        }
        if (r0 <= 0.0f) return;
    };
    auto fill = [](game::LevelMesh& m, glm::vec3 c, float r, float n_z) {
        const uint32_t base = uint32_t(m.verts.size());
        const glm::vec3 n(0.0f, 0.0f, n_z);
        m.verts.push_back({ c, n, 0.0f, 0.0f });
        for (int k = 0; k < 7; ++k) { const float a = 6.2831853f * float(k) / 7.0f; const glm::vec3 p = c + glm::vec3(std::cos(a), std::sin(a), 0.0f) * r; m.verts.push_back({ p, n, 0.0f, 0.0f }); m.bmin = glm::min(m.bmin, p); m.bmax = glm::max(m.bmax, p); }
        for (int k = 0; k < 7; ++k) {
            const uint32_t a = base + 1 + uint32_t(k), b = base + 1 + uint32_t((k + 1) % 7);
            if (n_z > 0.0f) m.idx.insert(m.idx.end(), { base, a, b }); else m.idx.insert(m.idx.end(), { base, b, a });
        }
    };
    float seed = 0.37f;
    for (const prop_break::Hole& h : st->holes) {
        seed += 1.618f;
        const bool front = h.n.z >= 0.0f;
        const glm::vec3 pf(h.p.x, h.p.y, zf), pb(h.p.x, h.p.y, zb);
        // (5.6 mm: a rifle bullet's hole, a little torn; the ring of paint knocked off round it 2 - 3 times that)
        fill(dark, front ? pf : pb, 0.0045f, front ? 1.0f : -1.0f);
        disc(bare, front ? pf : pb, 0.0045f, 0.0115f, front ? 1.0f : -1.0f, seed);
        fill(dark, front ? pb : pf, 0.0055f, front ? -1.0f : 1.0f);
        disc(bare, front ? pb : pf, 0.0055f, 0.0090f, front ? -1.0f : 1.0f, seed + 0.5f);
    }
    dark.tex_albedo = dark.tex_normal = -1; dark.tint = dark.fallback = glm::vec3(0.012f); dark.relief = 0.0f;
    bare.tex_albedo = bare.tex_normal = -5; bare.tint = bare.fallback = glm::vec3(0.62f, 0.63f, 0.64f); bare.relief = 0.0f;
    out.push_back(std::move(dark)); out.push_back(std::move(bare));
}

// ---------------------------------------------------------------- THE RACE TRACK'S PIECES
struct TrackThing { uint32_t id; Kind kind; int kit; glm::vec3 base, ax, az; int cell; int col; float lift; };      // (col: its walkers' box in Level::aabbs, -1 none; lift: what of base.y is over the ground)
struct TrackCell { int cx, cz; std::vector<int> things; };
std::vector<TrackThing> g_tt;
std::vector<TrackCell> g_tcells;
std::map<std::string, int> g_tkit_by_name;
std::vector<std::vector<game::LevelMesh>> g_tkit;
std::vector<glm::vec3> g_tkit_lo, g_tkit_hi;
uint32_t g_tcount[3] = {};
constexpr float kTrackCell = 128.0f;
// (the track's things put on the ground as drawn: RoadBreakState::track_seat)
struct TrackSeat { std::vector<float> y; };
std::future<TrackSeat> g_tseat_job;
bool g_tseated = false; const void* g_tseat_regions = nullptr;

}  // namespace

namespace roadside {

void track_add(Source src, Kind kind, const std::string& name, const std::vector<game::LevelMesh>& meshes, glm::vec3 base, glm::vec3 ax, glm::vec3 az, int walk_col, float lift) {
    if (std::getenv("VIBE_NO_BREAK")) return;
    int k;
    if (auto f = g_tkit_by_name.find(name); f != g_tkit_by_name.end()) k = f->second;
    else {
        k = int(g_tkit.size()); g_tkit_by_name[name] = k; g_tkit.push_back(meshes);
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const game::LevelMesh& m : meshes) for (const auto& v : m.verts) { lo = glm::min(lo, v.p); hi = glm::max(hi, v.p); }
        g_tkit_lo.push_back(lo); g_tkit_hi.push_back(hi);
    }
    const int si = std::clamp(int(src) - int(Source::TrackPost), 0, 2);
    TrackThing t{ prop_break::make_id(src, g_tcount[si]++), kind, k, base, ax, az, -1, walk_col, lift };
    const int cx = int(std::floor(base.x / kTrackCell)), cz = int(std::floor(base.z / kTrackCell));
    for (size_t c = 0; c < g_tcells.size(); ++c) if (g_tcells[c].cx == cx && g_tcells[c].cz == cz) { t.cell = int(c); break; }
    if (t.cell < 0) { t.cell = int(g_tcells.size()); g_tcells.push_back({ cx, cz, {} }); }
    g_tcells[size_t(t.cell)].things.push_back(int(g_tt.size()));
    g_tt.push_back(t);
}

static const TrackThing* track_thing(uint32_t id) {
    for (const TrackThing& t : g_tt) if (t.id == id) return &t;
    return nullptr;
}

static Item track_item_of(const TrackThing& t) {
    Item it; it.id = t.id; it.kind = t.kind; it.o = t.base; it.ax = t.ax; it.az = t.az;
    const glm::vec3 lo = g_tkit_lo[size_t(t.kit)], hi = g_tkit_hi[size_t(t.kit)];
    if (prop_break::is_post(t.kind)) {
        // (a flag pole's pennant and a light pole's arm are not its post: those two by their kit's numbers)
        it.posts = 1; it.post_x[0] = t.kind == Kind::MarkerPost ? 0.5f * (lo.x + hi.x) : 0.0f;
        it.post_r = t.kind == Kind::FlagPole ? 0.03f : t.kind == Kind::LightPole ? 0.09f : std::max(0.03f, 0.5f * std::min(hi.x - lo.x, hi.z - lo.z));
        it.post_y0 = 0.0f; it.post_y1 = hi.y;
    } else {
        it.posts = 0;
        it.plate_c = 0.5f * (lo + hi); it.plate_h = glm::max(0.5f * (hi - lo), glm::vec3(0.02f));
        it.post_y0 = 0.0f; it.post_y1 = hi.y;
    }
    it.com_h = 0.5f * hi.y; it.len = std::max(hi.y, 0.2f);
    return it;
}

int track_walk_col(uint32_t id) { const TrackThing* t = track_thing(id); return t ? t->col : -1; }

void track_items_near(glm::vec3 at, float reach, std::vector<Item>& out) {
    if (!globe::current().home) return;
    for (const TrackThing& t : g_tt)
        if (std::abs(t.base.x - at.x) < reach && std::abs(t.base.z - at.z) < reach) out.push_back(track_item_of(t));
}
bool track_item(uint32_t id, Item& out) {
    const TrackThing* t = track_thing(id);
    if (!t || !globe::current().home) return false;
    out = track_item_of(*t);
    return true;
}
void track_piece(uint32_t id, bool, std::vector<game::LevelMesh>& meshes, std::vector<PhysicsWorld::StaticBox>& boxes) {
    const TrackThing* t = track_thing(id);
    if (!t) return;
    for (const game::LevelMesh& m : g_tkit[size_t(t->kit)]) meshes.push_back(m);
    const Item it = track_item_of(*t);
    if (it.posts > 0) boxes.push_back({ glm::vec3(it.post_x[0], 0.5f * it.post_y1, 0.0f), glm::vec3(it.post_r, 0.5f * it.post_y1, it.post_r) });
    else boxes.push_back({ it.plate_c, it.plate_h });
}
int track_cell_of(uint32_t id) { const TrackThing* t = track_thing(id); return t ? t->cell : -1; }
int track_cells() { return int(g_tcells.size()); }
glm::vec3 track_cell_middle(int c) {
    const TrackCell& C = g_tcells[size_t(c)];
    return glm::vec3((float(C.cx) + 0.5f) * kTrackCell, C.things.empty() ? 0.0f : g_tt[size_t(C.things[0])].base.y, (float(C.cz) + 0.5f) * kTrackCell);
}
// the pieces of cell c that stand whole, in the world, a mesh a material of the kit (as race_track.cpp's put did)
void track_cell_meshes(int c, std::vector<game::LevelMesh>& out) {
    // (2026-12-06: one mesh a MATERIAL, not a mesh a kit piece's material - with the dressing a cell holds twenty pieces
    //  that share a dozen paints: a third of the draws)
    using MatKey = std::tuple<int, int, int, int, int, int, int>;
    std::map<MatKey, size_t> slot;
    for (int ti : g_tcells[size_t(c)].things) {
        const TrackThing& t = g_tt[size_t(ti)];
        if (!prop_break::session_read().standing_whole(t.id)) continue;
        const std::vector<game::LevelMesh>& K = g_tkit[size_t(t.kit)];
        for (size_t mi = 0; mi < K.size(); ++mi) {
            const game::LevelMesh& src = K[mi];
            const MatKey key{ src.tex_albedo, src.tex_normal, int(src.tint.x * 1000.0f), int(src.tint.y * 1000.0f), int(src.tint.z * 1000.0f), int(src.emissive.x * 100.0f) + (src.full_emissive ? 100000 : 0) + (src.lit_by_day ? 200000 : 0), int(src.relief * 100.0f) };
            auto [it, made] = slot.try_emplace(key, out.size());
            if (made) {
                game::LevelMesh dst;
                dst.tex_albedo = src.tex_albedo; dst.tex_normal = src.tex_normal; dst.tint = src.tint; dst.fallback = src.fallback;
                dst.emissive = src.emissive; dst.full_emissive = src.full_emissive; dst.lit_by_day = src.lit_by_day; dst.relief = src.relief;
                out.push_back(std::move(dst));
            }
            game::LevelMesh& dst = out[it->second];
            const uint32_t o = uint32_t(dst.verts.size());
            for (const game::LevelVertex& v : src.verts) {
                game::LevelVertex w = v;
                w.p = t.base + t.ax * v.p.x + glm::vec3(0.0f, v.p.y, 0.0f) + t.az * v.p.z;
                w.n = t.ax * v.n.x + glm::vec3(0.0f, v.n.y, 0.0f) + t.az * v.n.z;
                dst.verts.push_back(w);
                dst.bmin = glm::min(dst.bmin, w.p); dst.bmax = glm::max(dst.bmax, w.p);
            }
            for (uint32_t i : src.idx) dst.idx.push_back(o + i);
        }
    }
}
void track_boxes(glm::vec3 at, float reach, std::vector<PhysicsWorld::OrientedBox>& out) {
    if (!globe::current().home) return;
    for (const TrackThing& t : g_tt) {
        if (t.kind == Kind::MarkerPost || t.kind == Kind::FlagPole || std::abs(t.base.x - at.x) > reach || std::abs(t.base.z - at.z) > reach) continue;
        if (!prop_break::session().solid_for_cars(t.id)) continue;      // (fallen, or a car is about to snap it: rbreak_tick)
        const Item it = track_item_of(t);
        if (it.posts > 0) {      // (a light pole: as the road's lamps - a square thicker than it is)
            out.push_back({ t.base + glm::vec3(0.0f, 0.5f * it.post_y1, 0.0f), glm::vec3(kCarLampHalf, 0.5f * it.post_y1, kCarLampHalf), 0.0f });
            continue;
        }
        const glm::vec3 c = t.base + t.ax * it.plate_c.x + glm::vec3(0.0f, it.plate_c.y, 0.0f) + t.az * it.plate_c.z;
        out.push_back({ c, it.plate_h, std::atan2(t.az.x, t.az.z) });
    }
}

}  // namespace roadside

// ---------------------------------------------------------------- THE ENGINE'S SIDE

namespace {
// The kinds that swing when shot (a plate on a post): the others are only holed or weakened.
bool swings(Kind k) { return k == Kind::SignPlate || k == Kind::SignBoard || k == Kind::CornerBoard; }
}  // namespace

// (the piece's parts made again from its meshes: on its first frame, after a hole, after it fell)
void VulkanEngine::RoadBreakState::piece_mesh(Piece& P, std::vector<game::LevelMesh>& lms) {
    const prop_break::State* st = prop_break::session().find(P.id);
    std::vector<PhysicsWorld::StaticBox> boxes;
    roadside::piece(P.id, !P.fallen, lms, boxes);
    hole_meshes(P.it, st, lms);
    if (!boxes.empty()) P.boxes = std::move(boxes);
    P.lo = glm::vec3(1e9f); P.hi = glm::vec3(-1e9f);
    for (const game::LevelMesh& m : lms) for (const auto& v : m.verts) { P.lo = glm::min(P.lo, v.p); P.hi = glm::max(P.hi, v.p); }
    P.rev = st ? st->rev : 0u;
}

void VulkanEngine::rbreak_destroy() {
    RoadBreakState::tyres_destroy(*this);          // (the race track's tyre walls: tyre_walls.cpp)
    if (g_tseat_job.valid()) g_tseat_job.wait();   // (its result is let go)
    g_tseat_job = {};
    if (!rbreak_) return;
    for (auto& P : rbreak_->pieces) {
        if (physics_ && P.body) physics_->remove_body(P.body);
        if (physics_ && P.ground) physics_->remove_body(P.ground);
        destroy_mesh_parts(P.parts);
    }
    for (auto& r : rbreak_->retired) destroy_mesh_parts(r.second);
    delete rbreak_;
    rbreak_ = nullptr;
}

void VulkanEngine::rbreak_parts(std::vector<const CastleMeshGpu*>& out) const {
    RoadBreakState::tyres_parts(out);              // (the race track's tyre walls: tyre_walls.cpp)
    if (!rbreak_ || !globe::current().home) return;
    for (const auto& P : rbreak_->pieces) for (const CastleMeshGpu& g : P.parts) out.push_back(&g);
}

// THE PIECE of thing `id` (made now if there is none); null when it is not a thing of this world
VulkanEngine::RoadBreakState::Piece* VulkanEngine::RoadBreakState::piece_of(RoadBreakState& R, uint32_t id, bool make) {
    for (auto& P : R.pieces) if (P.id == id) return &P;
    if (!make) return nullptr;
    roadside::Item it;
    if (!roadside::item(id, it)) return nullptr;
    if (R.pieces.size() >= kMaxPieces) return nullptr;
    Piece P;
    P.id = id; P.it = it;
    P.xf = P.xf_prev = frame_of(it);
    const prop_break::State* st = prop_break::session().find(id);
    P.fallen = st && st->phase == Phase::Fallen;
    if (P.fallen && st->rest_known) P.xf = P.xf_prev = glm::translate(glm::mat4(1.0f), st->rest_p) * glm::mat4_cast(st->rest_q);
    else if (P.fallen) {
        // FALLEN, NOT SEEN COME TO REST (another machine's word while it was far, the piece cap, no body made): it lies at
        // its foot, face down across its own z - it was drawn upright on its stump (whole to the eye, yet out of the cars'
        // obstacles: driven through). Kept so, for the session. (2026-12-05 review)
        P.xf = P.xf_prev = lying_at_foot(it);
        prop_break::session().rest(id, glm::vec3(P.xf[3]), glm::normalize(glm::quat_cast(glm::mat3(P.xf))));
    }
    R.pieces.push_back(std::move(P));
    return &R.pieces.back();
}

// A track piece's walkers' box is taken out of the level when it falls (as glass.cpp does with a burst sheet's) - and
// out of the physics' static world, which world.cpp filled from the level's boxes at load: left there, a fallen
// bale's or corner board's box still met the car's body as a wall where nothing stood (2026-12-05; tyre_walls.cpp
// does the same for its stacks).
template <class Boxes> static void walk_box_off(Boxes& aabbs, uint32_t id, PhysicsWorld* phys) {
    const int c = roadside::is_track(id) ? roadside::track_walk_col(id) : -1;
    if (c >= 0 && size_t(c) < aabbs.size() && aabbs[size_t(c)].min.y > -1000.0f) {
        if (phys) phys->remove_static_box(0.5f * (aabbs[size_t(c)].min + aabbs[size_t(c)].max), 0.5f * (aabbs[size_t(c)].max - aabbs[size_t(c)].min));
        aabbs[size_t(c)].min = aabbs[size_t(c)].max = glm::vec3(0.0f, -9000.0f, 0.0f);
    }
}

// IT FALLS: the session is told (once), the piece becomes a body of the physics leaving with `v` and `spin`, its
// stump stays in its chunk, a lamp goes dark; the others are told when `tell`.
void VulkanEngine::RoadBreakState::fall(VulkanEngine& E, uint32_t id, glm::vec3 v, glm::vec3 spin, uint8_t why, bool tell, const char* what) {
    RoadBreakState& R = *E.rbreak_;
    PhysicsWorld* phys = E.physics_.get();
    net::Session* net = E.net_;
    auto ground = [&E](float x, float z) { return E.sample_terrain_height(x, z); };
    if (!prop_break::session().fall(id)) return;
    walk_box_off(E.world_.aabbs, id, phys);
    if (roadside::is_track(id)) for (JeepState* c : E.jeep_all_) if (c) c->obst_sig = ~size_t(0);      // (the cars' obstacles gathered again: that box is gone)
    Piece* P = piece_of(R, id, true);
    const int ch = roadside::road_chunk_of(id);
    if (ch >= 0) R.remake.push_back(ch);
    if (tell && net && net->role() != net::Role::Off && net->role() != net::Role::Solo) {
        prop_break::Told t; t.id = id; t.v = v; t.spin = spin; t.why = why;
        net::Event e{}; e.kind = net::Event::PropBreak; e.from = net->id();
        prop_break::pack(t, e.to, e.a, e.b, e.v);
        net->send_event(e);
    }
    if (log_on()) log::infof("[break] %s %u fell (%s): leaves at %.1f m/s, spin %.1f rad/s", P ? prop_break::spec(P->it.kind).name : "thing", id, what, double(glm::length(v)), double(glm::length(spin)));
    // WHAT LAY ON IT comes down with it (2026-12-06: a straw bale wall's upper rows, a crate on a stack of pallets): each
    // machine works this out for itself from the one fall it was told
    if (roadside::is_track(id)) {
        std::vector<uint32_t> above;
        for (const TrackThing& t : g_tt) if (t.id == id) {
            for (const TrackThing& u : g_tt)
                if (u.lift > t.lift + 0.05f && u.lift < t.lift + 0.8f && std::abs(u.base.x - t.base.x) < 0.75f && std::abs(u.base.z - t.base.z) < 0.75f && prop_break::session().phase(u.id) != Phase::Fallen) above.push_back(u.id);
            break;
        }
        for (uint32_t a : above) fall(E, a, v * 0.6f + glm::vec3(0.0f, 0.3f, 0.0f), spin * 0.5f, why, false, "what it lay on fell");
        if (!above.empty()) P = piece_of(R, id, false);      // (the list of pieces grew: its place in it may have moved)
    }
    if (!P || !phys) return;
    P->fallen = true;
    P->rev = ~0u;           // (its mesh: from the break up)
    launch(E, *P, v, spin);
}

// The piece becomes a body of the physics where it is drawn now (a sign that swung: as it leans; one that lay at rest:
// where it lay - a car knocked it on, 2026-12-06), leaving with `v` and `spin`; the ground under it where the physics
// has none.
void VulkanEngine::RoadBreakState::launch(VulkanEngine& E, Piece& Pc, glm::vec3 v, glm::vec3 spin) {
    Piece* P = &Pc;
    PhysicsWorld* phys = E.physics_.get();
    if (!phys) return;
    auto ground = [&E](float x, float z) { return E.sample_terrain_height(x, z); };
    P->t = 0.0f;
    if (P->body) { phys->remove_body(P->body); P->body = 0; }
    if (P->ground) { phys->remove_body(P->ground); P->ground = 0; }
    std::vector<game::LevelMesh> lms;
    std::vector<PhysicsWorld::StaticBox> boxes;
    roadside::piece(P->id, false, lms, boxes);
    if (boxes.empty()) return;
    const glm::vec3 pos(P->xf[3]);
    const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(P->xf)));
    P->body = phys->add_debris_compound(boxes.data(), boxes.size(), pos, q, prop_break::spec(P->it.kind).mass, v, spin);
    // the ground where the physics has none (beyond the home tile): a patch as drawn, 31 m across, where it will go
    if (std::abs(pos.x) > 1000.0f || std::abs(pos.z) > 1000.0f) {
        constexpr int n = 32; constexpr float cell = 1.0f;
        const glm::vec2 mid = glm::vec2(pos.x, pos.z) + glm::vec2(v.x, v.z) * 0.5f;
        const glm::vec2 org = mid - glm::vec2(0.5f * cell * float(n - 1));
        std::vector<float> h(size_t(n * n));
        for (int iz = 0; iz < n; ++iz) for (int ix = 0; ix < n; ++ix) h[size_t(iz * n + ix)] = ground(org.x + float(ix) * cell, org.y + float(iz) * cell);
        P->ground = phys->add_ground_patch(h.data(), n, org, cell);
    }
}

// THE TRACK'S THINGS ON THE GROUND AS DRAWN (2026-12-06; as the tyre walls' feet, tyre_walls.cpp). race_track.cpp put
// each on its own idea of the ground at load (the shelf + the track's carving) - not quite what is drawn once the
// region tiles are in (banks, berms, ramps). Each thing's foot is put on the lowest drawn ground under its footprint
// (sample_terrain_height: what the eye sees), once and again whenever the region tiles change - worked out on a
// worker; a thing that moved has its walkers' box moved with it and its cell's mesh made again.
void VulkanEngine::RoadBreakState::track_seat(VulkanEngine& E) {
    if (g_tt.empty() || !E.rbreak_) return;
    if (const void* reg = region::active().get(); (!g_tseated || reg != g_tseat_regions) && !g_tseat_job.valid()) {
        g_tseated = true; g_tseat_regions = reg;
        struct Ask { glm::vec2 q[6]; };
        std::vector<Ask> ask(g_tt.size());
        for (size_t i = 0; i < g_tt.size(); ++i) {
            const TrackThing& t = g_tt[i];
            const glm::vec3 lo = g_tkit_lo[size_t(t.kit)], hi = g_tkit_hi[size_t(t.kit)];
            int k = 0;
            for (float gx : { lo.x, 0.5f * (lo.x + hi.x), hi.x }) for (float gz : { lo.z, hi.z }) ask[i].q[k++] = glm::vec2(t.base.x + t.ax.x * gx + t.az.x * gz, t.base.z + t.ax.z * gx + t.az.z * gz);
        }
        g_tseat_job = std::async(std::launch::async, [&E, ask = std::move(ask)]() {
            jobs::Background bg;
            TrackSeat r; r.y.resize(ask.size());
            for (size_t i = 0; i < ask.size(); ++i) { float y = 1e9f; for (const glm::vec2& q : ask[i].q) y = std::min(y, E.sample_terrain_height(q.x, q.y)); r.y[i] = y; }
            return r;
        });
    }
    if (!g_tseat_job.valid() || g_tseat_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    CPU_SCOPE("+track-seat");
    const TrackSeat r = g_tseat_job.get();
    if (r.y.size() != g_tt.size()) return;
    PhysicsWorld* phys = E.physics_.get();
    std::vector<PhysicsWorld::StaticBox> add;
    int moved = 0; float worst = 0.0f;
    for (size_t i = 0; i < g_tt.size(); ++i) {
        TrackThing& t = g_tt[i];
        const float y = r.y[i] - 0.05f + t.lift, dy = y - t.base.y;
        if (std::abs(dy) < 0.01f) continue;
        t.base.y = y;
        ++moved; worst = std::max(worst, std::abs(dy));
        if (t.col >= 0 && size_t(t.col) < E.world_.aabbs.size() && E.world_.aabbs[size_t(t.col)].min.y > -1000.0f) {
            auto& b = E.world_.aabbs[size_t(t.col)];
            const bool had = phys && phys->remove_static_box(0.5f * (b.min + b.max), 0.5f * (b.max - b.min));
            b.min.y += dy; b.max.y += dy;
            if (had) add.push_back({ 0.5f * (b.min + b.max), 0.5f * (b.max - b.min) });
        }
        if (prop_break::session().standing_whole(t.id)) { const int ch = roadside::road_chunk_of(t.id); if (ch >= 0 && std::find(E.rbreak_->remake_slow.begin(), E.rbreak_->remake_slow.end(), ch) == E.rbreak_->remake_slow.end()) E.rbreak_->remake_slow.push_back(ch); }
    }
    if (phys && !add.empty()) phys->add_static_boxes(add.data(), add.size());
    if (moved) for (JeepState* c : E.jeep_all_) if (c) c->obst_sig = ~size_t(0);
    if (log_on() || moved) log::infof("[break] the race track's things put on the ground as drawn: %d of %zu moved, by up to %.2f m", moved, g_tt.size(), double(worst));
}

void VulkanEngine::rbreak_tick(float dt) {
    if (off()) return;
    if (!rbreak_) rbreak_ = new RoadBreakState();
    RoadBreakState& R = *rbreak_;
    RoadBreakState::tyres_tick(*this, dt);         // (the race track's tyre walls: tyre_walls.cpp)
    if (globe::current().home) RoadBreakState::track_seat(*this);
    dt = std::clamp(dt, 0.0f, 0.1f);
    for (auto it = R.retired.begin(); it != R.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = R.retired.erase(it);
    }
    const bool home = globe::current().home;
    auto ground = [this](float x, float z) { return sample_terrain_height(x, z); };
    if (!home) {
        // (another chart: no piece is drawn - each is a body or a memory; bodies stop where they are)
        for (auto& P : R.pieces) {
            if (physics_ && P.body) {      // (a moving one stops where it is - remembered there, as the far free below does)
                prop_break::session().rest(P.id, glm::vec3(P.xf[3]), glm::normalize(glm::quat_cast(glm::mat3(P.xf))));
                physics_->remove_body(P.body); P.body = 0;
            }
            if (physics_ && P.ground) { physics_->remove_body(P.ground); P.ground = 0; }
            if (!P.parts.empty()) { R.retired.emplace_back(12, std::move(P.parts)); P.parts.clear(); }
        }
        R.pieces.clear();
        return;
    }
    const glm::vec3 eye = player_.eye_position();
    bool changed = false;

    // VIBE_TEST_KNOCK=<frame>[,<km/h>]: a still test (the camera stays where the cfg puts it): the nearest lamp and the
    // nearest sign within 60 m of the eye are knocked over as by a 1450 kg car at that speed (60 by default) coming
    // from the road - the same blow, speed and spin as a car's, without a car
    if (static const char* tk = std::getenv("VIBE_TEST_KNOCK"); tk) {      // VIBE_TEST_KNOCK=<frame>[,<km/h>]: the nearest lamp and sign knocked over as by a car (a still test)
        static bool done = false;
        if (!done && int(frame_number_) >= std::atoi(tk)) {
            done = true;
            const char* c = std::strchr(tk, ',');
            const float kmh = c ? float(std::atof(c + 1)) : 60.0f, M = 1450.0f;
            R.scratch.clear();
            roadside::items_near(eye, 60.0f, R.scratch);
            const roadside::Item* pick[2] = { nullptr, nullptr }; float pd[2] = { 1e9f, 1e9f };
            for (const roadside::Item& it : R.scratch) {
                if (prop_break::session().phase(it.id) == Phase::Fallen) continue;
                const int w = it.kind == Kind::LampPost ? 0 : (it.kind == Kind::SignPlate || it.kind == Kind::SignBoard) ? 1 : -1;
                if (w < 0) continue;
                const float d = glm::distance(glm::vec2(it.o.x, it.o.z), glm::vec2(eye.x, eye.z));
                if (d < pd[w]) { pd[w] = d; pick[w] = &it; }
            }
            for (const roadside::Item* p : pick) {
                if (!p) continue;
                const roadside::Item& it = *p;
                const glm::vec3 nb = -it.az;
                const prop_break::Strike s = prop_break::car_strike(it.kind, M, kmh / 3.6f);
                const glm::vec3 v = nb * s.piece_v + glm::vec3(0.0f, 0.4f + 0.05f * s.piece_v, 0.0f);
                const glm::vec3 spin = glm::cross(nb, glm::vec3(0.0f, 1.0f, 0.0f)) * prop_break::strike_spin(it.kind, s.piece_v, it.com_h, 0.6f, it.len);
                log::infof("[break] test: %s %u knocked as by a %.0f kg car at %.0f km/h: %s, the car would keep %.0f km/h, the piece leaves at %.1f m/s",
                           prop_break::spec(it.kind).name, it.id, double(M), double(kmh), s.breaks ? "it snaps" : "it holds", double(s.car_v * 3.6f), double(s.piece_v));
                if (s.breaks) { ++R.n_car; RoadBreakState::fall(*this, it.id, v, spin, 0, false, "knocked (test)"); changed = true; }
            }
            if (!pick[0] && !pick[1]) log::infof("[break] test: no lamp or sign within 60 m of the eye");
        }
    }

    // ---- A CAR this machine simulates, against what stands
    R.keep_clear.clear();          // (what stays out of the car's way after this frame: below)
    if (jeep_ && jeep_->posed && jeep_->spawned && physics_ && physics_->vehicle_exists() && (jeep_->driving || jeep_->net_mine)) {
        JeepState& J = *jeep_;
        // VIBE_TEST_BREAK=<frame>[,<km/h>[,<kind>]]: the car put 14 m before the nearest breakable thing ahead of the eye (or of that kind, within 2.5 km) and driven into it
        // (several drives: ";<km/h>,<kind>" more, each after the last; a kind ending in "!" puts a 60 ms stall in the frame
        //  before the car reaches it. Each ends with a "[break] test result" line - the speed before the blow, just after it,
        //  0.3 s after it and the lowest between, beside what prop_break::car_strike says - and the car stopped where it began.
        //  "<kind>@<degrees><c|w|s|x>": a glancing drive along the road, below.)
        if (static const char* tb = std::getenv("VIBE_TEST_BREAK"); tb) {
            static int stage = 0; static uint32_t target = 0; static glm::vec3 run_from(0.0f), run_dir(0.0f); static float kmh = 60.0f; static std::string want;
            static const char* next = tb; static int start = std::atoi(tb); static Kind tkind = Kind::SignPlate; static float v_last = 0.0f, v_before = -1.0f, v_low = 0.0f, after_t = -1.0f, run_t = 0.0f, t_coast = -1.0f, v_coast = 0.0f, v_soon = -1.0f;
            static bool stall = false, stalled = false; static glm::vec3 target_at(0.0f);
            static int clip = 0; static float clip_deg = 0.0f, clip_run = 14.0f, clip_cl = 0.0f, v_held = -1.0f, t_held = 0.0f, a_coast = 0.0f; static glm::vec3 clip_head(0.0f); static float after_t_soon = 0.05f;
            static bool rail = false; static glm::vec3 rail_p(0.0f), rail_n(0.0f), rail_ax(0.0f);      // ("rail@<degrees>": the guard rail, below)
            if (stage == 0 && int(frame_number_) >= start) {
                const char* c = std::strchr(next, ','), * semi = std::strchr(next, ';');
                if (next != tb) c = next - 1;                       // (a later drive: "<km/h>,<kind>")
                if (c && (!semi || c < semi)) {
                    kmh = float(std::atof(c + 1));
                    const char* k = std::strchr(c + 1, ',');
                    want = (k && (!semi || k < semi)) ? std::string(k + 1, semi ? size_t(semi - k - 1) : std::strlen(k + 1)) : std::string();
                }
                next = semi ? semi + 1 : nullptr;
                v_before = -1.0f; after_t = -1.0f; run_t = 0.0f; t_coast = -1.0f; v_coast = 0.0f; v_soon = -1.0f;
                // (a glancing drive: "<kind>@<degrees><part>" - along the road at that angle, met with the front corner
                //  (c), the wing (w) or the middle of the side (s), or sliding sideways into it (x); the car held on that
                //  line until just before)
                clip = 0;
                if (const size_t at_ = want.find('@'); at_ != std::string::npos) {
                    clip_deg = float(std::atof(want.c_str() + at_ + 1));
                    const char pc = want.empty() ? 'c' : want.back();
                    clip = pc == 'w' ? 2 : pc == 's' ? 3 : pc == 'x' ? 4 : 1;
                    want.resize(at_);
                }
                stall = stalled = !want.empty() && want.back() == '!';
                if (stall) want.pop_back();
                const glm::vec3 fw(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw));
                // ("rail@<degrees>": the guard rail - the nearest straight run of it (its boxes in line 14 m round) - met with
                //  the car's front corner at that angle, as a rail's crash test; the speed 0.3 s and 0.6 s after the first touch)
                rail = want == "rail";
                if (rail) {
                    std::vector<PhysicsWorld::OrientedBox> rb; hw_rail_boxes(eye, 150.0f, rb);
                    auto is_rail = [](const PhysicsWorld::OrientedBox& b) { return std::abs(b.half_extents.x - 0.20f) < 0.01f && std::abs(b.half_extents.y - 0.46f) < 0.01f && b.half_extents.z > 1.0f; };
                    float bd = 1e9f; int bi = -1;
                    for (size_t i = 0; i < rb.size(); ++i) {
                        if (!is_rail(rb[i])) continue;
                        const glm::vec3 ax(std::sin(rb[i].yaw), 0.0f, std::cos(rb[i].yaw)), pp(ax.z, 0.0f, -ax.x);
                        int inline_n = 0;
                        for (const auto& o : rb)
                            if (is_rail(o) && glm::length(glm::vec2(o.center.x - rb[i].center.x, o.center.z - rb[i].center.z)) < 14.0f && std::abs(std::sin(o.yaw - rb[i].yaw)) < 0.035f && std::abs(glm::dot(o.center - rb[i].center, pp)) < 0.15f) ++inline_n;
                        const float dd = glm::length(glm::vec2(rb[i].center.x - eye.x, rb[i].center.z - eye.z));
                        if (inline_n >= 5 && dd < bd) { bd = dd; bi = int(i); }
                    }
                    stage = 1;
                    if (bi >= 0) {
                        const PhysicsWorld::OrientedBox& b = rb[size_t(bi)];
                        rail_ax = glm::vec3(std::sin(b.yaw), 0.0f, std::cos(b.yaw)); if (glm::dot(rail_ax, fw) < 0.0f) rail_ax = -rail_ax;
                        rail_n = glm::vec3(rail_ax.z, 0.0f, -rail_ax.x);      // (its face toward the road: the side nearer the centre line)
                        if (highway::distance(b.center.x + rail_n.x * 2.0f, b.center.z + rail_n.z * 2.0f) > highway::distance(b.center.x - rail_n.x * 2.0f, b.center.z - rail_n.z * 2.0f)) rail_n = -rail_n;
                        rail_p = b.center + rail_n * b.half_extents.x;
                        const float a = glm::radians(clip_deg);
                        run_dir = glm::normalize(rail_ax * std::cos(a) - rail_n * std::sin(a));
                        glm::vec3 sv(-run_dir.z, 0.0f, run_dir.x); if (glm::dot(sv, -rail_n) < 0.0f) sv = -sv;
                        float hx, z0, z1; J.body_box(hx, z0, z1);
                        clip_run = 16.0f; clip_head = run_dir; target = 0;
                        run_from = rail_p - (run_dir * -z0 + sv * hx) - run_dir * clip_run;
                        car_damage_reset(J);
                        if (cdmg_) if (auto* C = cdmg_->car(J, false); C && C->model) {
                            std::vector<float> rest; for (const auto& bm : C->model->cage.beams) rest.push_back(bm.rest);
                            physics_->vehicle_set_cage_shape(rest, C->model->cage.rest);
                        }
                        for (int w = 0; w < 4; ++w) physics_->vehicle_wheel_off(w, false);
                        physics_->vehicle_teleport(glm::vec3(run_from.x, ground(run_from.x, run_from.z) + 0.6f, run_from.z), std::atan2(-run_dir.x, -run_dir.z));
                        physics_->vehicle_state(J.st);
                        J.body_prev = J.st.body; J.patch_valid = false; J.patch_centre = glm::vec2(1e9f); J.obst_centre = glm::vec2(1e9f);
                        if (cdmg_) cdmg_->blow_skip = 3;
                        stage = 2;
                        log::infof("[break] test: the car (%s, %.0f kg) put %.0f m before the guard rail at (%.1f, %.1f, %.1f), face normal (%.2f, %.2f), driven at it at %.0f km/h, %.0f deg (%d rail boxes in line)", J.dir.c_str(), double(J.tune.mass),
                                   double(clip_run), double(rail_p.x), double(rail_p.y), double(rail_p.z), double(rail_n.x), double(rail_n.z), double(kmh), double(clip_deg), int(rb.size()));
                    } else { log::infof("[break] test: no straight guard rail within 150 m of the eye"); stage = next ? 0 : 3; start = int(frame_number_) + 30; }
                }
                if (!rail) {
                R.scratch.clear();
                roadside::items_near(eye, want.empty() ? 80.0f : 2500.0f, R.scratch);
                float bd = 1e9f; roadside::Item best;
                for (const roadside::Item& it : R.scratch) {
                    if (prop_break::session().phase(it.id) != Phase::Intact) continue;
                    if (!want.empty()) {        // (a kind asked for: the nearest of it, anywhere around)
                        if (std::strncmp(prop_break::spec(it.kind).name, want.c_str(), want.size()) != 0) continue;
                        const float dd = glm::length(glm::vec2(it.o.x - eye.x, it.o.z - eye.z));
                        if (dd < bd) { bd = dd; best = it; }
                        continue;
                    }
                    const glm::vec3 d = it.o - eye;
                    const float ahead = glm::dot(glm::vec3(d.x, 0.0f, d.z), fw);
                    const float side = glm::length(glm::vec3(d.x, 0.0f, d.z) - fw * ahead);
                    if (ahead < 3.0f || side > 12.0f) continue;
                    if (ahead + side * 2.0f < bd) { bd = ahead + side * 2.0f; best = it; }
                }
                stage = 1;
                if (bd < 1e8f) {
                    target = best.id; tkind = best.kind;
                    const glm::vec3 post = best.o + best.ax * best.post_x[0];
                    target_at = post;
                    // (the car comes at it square across its post, from the road's side - along the eye's look)
                    run_dir = want.empty() ? glm::normalize(glm::vec3(fw.x, 0.0f, fw.z)) : -best.az;      // (a kind asked for: from the road's side)
                    run_from = post - run_dir * 14.0f;
                    glm::vec3 head = run_dir;
                    clip_run = 14.0f; v_held = -1.0f; a_coast = 0.0f;
                    if (clip) {
                        // along the road (its own x, the way that takes it in front of the face) turned in by clip_deg; the
                        // car's nose turned back to the road by its yaw (wing, side: 12 degrees; sliding: 70) so that part leads
                        const glm::vec3 along = glm::dot(best.ax, fw) >= 0.0f ? best.ax : -best.ax;
                        const float a = glm::radians(clip_deg), b = glm::radians(clip == 4 ? 70.0f : clip >= 2 ? 12.0f : 0.0f);
                        run_dir = glm::normalize(along * std::cos(a) - best.az * std::sin(a));
                        auto turn = [](glm::vec3 v, glm::vec3 to, float ang) { return glm::normalize(v * std::cos(ang) + to * std::sin(ang)); };
                        const glm::vec3 to_road = glm::normalize(best.az - run_dir * glm::dot(best.az, run_dir));
                        head = turn(run_dir, to_road, b);
                        glm::vec3 sv(-head.z, 0.0f, head.x); if (glm::dot(sv, -best.az) < 0.0f) sv = -sv;       // (the car's side towards the post)
                        float hx, z0, z1; J.body_box(hx, z0, z1);
                        const float front = -z0, mid = -0.5f * (z0 + z1);          // (along the heading from the car's origin)
                        const glm::vec3 part = clip == 1 ? head * front + sv * (hx - 0.15f) : clip == 2 ? head * (front - 0.6f) + sv * hx : head * mid + sv * hx;
                        clip_cl = clip == 1 ? 1.0f : std::max(0.0f, glm::dot(run_dir, sv));       // (the share of the speed that closes on it)
                        clip_run = 16.0f;
                        run_from = post - part - run_dir * clip_run;
                    }
                    clip_head = head;
                    // (each drive in a car as new: the blows of the drives before - a wheel torn off, a bent cage - held later
                    //  drives up where nothing stood; the cage's shape and the wheels put back as the kicker test does)
                    car_damage_reset(J);
                    if (cdmg_) if (auto* C = cdmg_->car(J, false); C && C->model) {
                        std::vector<float> rest; for (const auto& bm : C->model->cage.beams) rest.push_back(bm.rest);
                        physics_->vehicle_set_cage_shape(rest, C->model->cage.rest);
                    }
                    for (int w = 0; w < 4; ++w) physics_->vehicle_wheel_off(w, false);
                    // (the simulated car is moved in the physics - car_settle is for a parked one and would park it)
                    physics_->vehicle_teleport(glm::vec3(run_from.x, ground(run_from.x, run_from.z) + 0.6f, run_from.z), std::atan2(-head.x, -head.z));
                    physics_->vehicle_state(J.st);
                    J.body_prev = J.st.body; J.patch_valid = false; J.patch_centre = glm::vec2(1e9f); J.obst_centre = glm::vec2(1e9f);      // (its ground and obstacles where it now is)
                    if (cdmg_) cdmg_->blow_skip = 3;
                    stage = 2;
                    log::infof("[break] test: the car (%s, %.0f kg) put %.0f m before %s %u at (%.1f, %.1f, %.1f), driven at it at %.0f km/h%s", J.dir.c_str(), double(J.tune.mass), double(clip_run), prop_break::spec(best.kind).name, best.id, double(post.x), double(post.y), double(post.z), double(kmh), clip ? " (glancing)" : "");
                } else { log::infof("[break] test: nothing breakable (%s) ahead of the eye within 80 m (2.5 km for a kind)", want.c_str()); stage = next ? 0 : 3; start = int(frame_number_) + 30; }
                }      // (!rail)
            }
            if (stage == 2 && rail) {
                // (the guard rail: held on its line until just before, then let go; the first touch is the car's body box
                //  reaching the rail's face. Logged: the speed, along the rail and away from it, and the side contacts, for
                //  0.15 s; the result 0.3 s and 0.6 s after the touch)
                const glm::vec3 vh(J.st.velocity.x, 0.0f, J.st.velocity.z);
                const float gone = glm::dot(glm::vec3(J.st.body[3]) - run_from, run_dir), v = glm::length(vh);
                run_t += dt;
                float hx, z0, z1; J.body_box(hx, z0, z1);
                float gap = 1e9f;
                for (float cx : { -hx, hx }) for (float cz : { z0, z1 }) gap = std::min(gap, glm::dot(glm::vec3(J.st.body * glm::vec4(cx, 0.0f, cz, 1.0f)) - rail_p, rail_n));
                if (after_t < 0.0f && gap < 0.02f) { after_t = 0.0f; v_before = v_last; v_low = v; v_soon = -1.0f; }
                std::vector<std::string> walls; physics_->vehicle_debug_walls(walls);
                bool done = false;
                if (after_t >= 0.0f) {
                    after_t += dt; v_low = std::min(v_low, v);
                    if (after_t < 0.15f) {
                        log::infof("[break] test: rail +%.3f s: %.1f km/h (along it %.1f, away from it %.1f), the body %.2f m off its face", double(after_t), double(v * 3.6f), double(glm::dot(vh, rail_ax) * 3.6f), double(glm::dot(vh, rail_n) * 3.6f), double(gap));
                        for (size_t k = 0; k < walls.size() && k < 8; ++k) log::infof("[break] test:   %s", walls[k].c_str());
                    }
                    if (v_soon < 0.0f && after_t >= 0.3f) v_soon = v;
                    if (after_t >= 0.6f) {
                        log::infof("[break] test result: guard rail at %.0f km/h, %.0f deg: before %.1f km/h, 0.3 s after %.1f km/h, 0.6 s after %.1f km/h (lost %.0f %%), lowest %.1f km/h; along it %.1f km/h, away from it %.1f km/h, the body %.2f m off its face",
                                   double(kmh), double(clip_deg), double(v_before * 3.6f), double(v_soon * 3.6f), double(v * 3.6f), double(100.0f * (1.0f - v / std::max(v_before, 0.1f))), double(v_low * 3.6f),
                                   double(glm::dot(vh, rail_ax) * 3.6f), double(glm::dot(vh, rail_n) * 3.6f), double(gap));
                        done = true;
                    }
                } else if (gone > clip_run + 10.0f || run_t > 6.0f) { log::infof("[break] test result: guard rail at %.0f km/h, %.0f deg: MISSED (%.2f m off it)", double(kmh), double(clip_deg), double(gap)); done = true; }
                if (done) {
                    stage = next ? 0 : 3; start = int(frame_number_) + 30;
                    physics_->vehicle_teleport(glm::vec3(run_from.x, ground(run_from.x, run_from.z) + 0.6f, run_from.z), std::atan2(-run_dir.x, -run_dir.z));
                    physics_->vehicle_state(J.st);
                    J.body_prev = J.st.body; J.patch_valid = false; J.patch_centre = glm::vec2(1e9f); J.obst_centre = glm::vec2(1e9f);
                    if (cdmg_) cdmg_->blow_skip = 3;
                }
                if (!done && after_t < 0.0f && gone < clip_run - std::max(1.0f, v * 0.08f)) physics_->vehicle_push((run_dir * (kmh / 3.6f) - vh) * J.tune.mass);
                v_last = v;
            }
            if (stage == 2 && !rail) {
                const glm::vec3 p(J.st.body[3]);
                const float gone = glm::dot(p - run_from, run_dir), v = clip ? glm::length(glm::vec2(J.st.velocity.x, J.st.velocity.z)) : glm::dot(J.st.velocity, run_dir);
                run_t += dt;
                if (gone >= 7.0f && t_coast < 0.0f) { t_coast = run_t; v_coast = v; }      // (the push ends: from here it coasts)
                const bool fell = prop_break::session().phase(target) == Phase::Fallen;
                if (fell && v_before < 0.0f) { v_before = v_last; v_low = v; after_t = 0.0f; if (v_held > 0.0f && run_t - dt > t_held + 0.01f) a_coast = (v_held - v_last) / (run_t - dt - t_held); }     // (v_last: this car's speed the frame before the blow)
                if (after_t >= 0.0f) { v_low = std::min(v_low, v); after_t += dt; if (v_soon < 0.0f && after_t >= 0.05f) { v_soon = v; after_t_soon = after_t; } }
                std::vector<std::string> walls; physics_->vehicle_debug_walls(walls);      // (the cage's side contacts of this frame's steps)
                auto tell_walls = [&]() { for (size_t k = 0; k < walls.size() && k < 6; ++k) log::infof("[break] test:   %s", walls[k].c_str()); };
                // (what the car's body met that was solid, and the boxes the car is given there - a drive that held is told why)
                if (static int told = 0; cdmg_ && run_t > 0.2f) {
                    if (run_t <= dt + 0.2f) told = 0;
                    for (const auto& ct : cdmg_->contacts) {
                        if (!ct.fresh || ct.closing < 1.0f || ct.other_car || told >= 4) continue;
                        ++told;
                        log::infof("[break] test: the car met something at (%.2f, %.2f, %.2f), normal (%.2f, %.2f, %.2f), closing %.1f m/s, %.2f m from the post; the post %s", double(ct.point.x), double(ct.point.y), double(ct.point.z),
                                   double(ct.normal.x), double(ct.normal.y), double(ct.normal.z), double(ct.closing), double(glm::length(glm::vec2(ct.point.x - target_at.x, ct.point.z - target_at.z))),
                                   fell ? "fallen" : prop_break::session().car_clear(target) ? "cleared" : "standing (its box in the car's way)");
                        log::infof("[break] test:   the ground there %.2f m drawn, %.2f m the cars' (car_ground) (the contact %.2f m above the drawn)", double(ground(ct.point.x, ct.point.z)), double(car_ground(ct.point.x, ct.point.z)), double(ct.point.y - ground(ct.point.x, ct.point.z)));
                        {      // (the bodies of the physics there: which one it was - PhysicsWorld::debug_bodies_near)
                            std::vector<std::string> bl; physics_->debug_bodies_near(ct.point, 0.7f, bl);
                            for (const std::string& s : bl) log::infof("[break] test:   %s", s.c_str());
                            tell_walls();
                        }
                        std::vector<PhysicsWorld::OrientedBox> near_b; hw_rail_boxes(ct.point, 12.0f, near_b);      // (12: a rail is found by its road's centre line, 6.35 m from it)
                        const size_t n_road = near_b.size();
                        std::vector<std::pair<const char*, const std::vector<collision::AABB>*>> lists = { { "level", &world_.aabbs }, { "objects", &obj_cols_ }, { "trees", &wv_cols_ },
                            { "airfield", &airfield_colliders() }, { "residential", &resi_colliders() }, { "quarry", &quarry_colliders() }, { "works", &works_colliders() } };
                        std::vector<const char*> from(n_road, "road (rails, posts, lamps, track)");
                        for (const auto& L : lists) for (const auto& a : *L.second) { near_b.push_back({ 0.5f * (a.min + a.max), 0.5f * (a.max - a.min), 0.0f }); from.push_back(L.first); }
                        for (size_t bi = 0; bi < near_b.size(); ++bi) {
                            const auto& b = near_b[bi];
                            const glm::vec3 q = glm::clamp(ct.point, b.center - b.half_extents, b.center + b.half_extents);
                            if (glm::length(q - ct.point) < 0.5f) log::infof("[break] test:   a box there (%s): centre (%.2f, %.2f, %.2f) half (%.2f, %.2f, %.2f), %.2f m off", from[bi], double(b.center.x), double(b.center.y), double(b.center.z), double(b.half_extents.x), double(b.half_extents.y), double(b.half_extents.z), double(glm::length(q - ct.point)));
                        }
                    }
                }
                // (a slow loss while it coasts - more than 0.3 m/s in a frame, no blow: speed, height, wheels on the ground,
                //  their springs and slip - so a car that is held by no contact is told why; at most 30 lines a drive)
                static int slow_told = 0, lost_told = 0;
                if (run_t <= dt + 1e-4f) slow_told = lost_told = 0;          // (a new drive)
                if (!clip && gone > 7.0f && after_t < 0.0f && v_last - v > 0.3f) {
                    if (slow_told++ < 30)
                        log::infof("[break] test: coasting %.1f m on: %.1f -> %.1f km/h, at (%.2f, %.2f, %.2f) over the drawn %.2f; wheels %d%d%d%d, springs %.2f %.2f %.2f %.2f, slip %.2f %.2f %.2f %.2f, gear %d",
                                   double(gone), double(v_last * 3.6f), double(v * 3.6f), double(J.st.body[3].x), double(J.st.body[3].y), double(J.st.body[3].z), double(ground(J.st.body[3].x, J.st.body[3].z)),
                                   int(J.st.wheel_contact[0]), int(J.st.wheel_contact[1]), int(J.st.wheel_contact[2]), int(J.st.wheel_contact[3]),
                                   double(J.st.suspension[0]), double(J.st.suspension[1]), double(J.st.suspension[2]), double(J.st.suspension[3]),
                                   double(J.st.wheel_slip[0]), double(J.st.wheel_slip[1]), double(J.st.wheel_slip[2]), double(J.st.wheel_slip[3]), J.st.gear);
                }
                // (a sudden loss that no blow of the breaking dealt - more than 1.5 m/s in a frame: the car's pose, the ground
                //  under and ahead of its nose as drawn and as the cars' physics has it, and the bodies there - once a drive)
                if (run_t > 0.15f && v_last - v > 1.5f && !(after_t >= 0.0f && after_t < 0.05f)) {
                    if (lost_told++ < 2) {
                        float hx, z0, z1; J.body_box(hx, z0, z1);
                        const glm::vec3 org(J.st.body[3]), f = -glm::normalize(glm::vec3(J.st.body[2])), up = glm::normalize(glm::vec3(J.st.body[1]));
                        const glm::vec3 nose(J.st.body * glm::vec4(0.0f, 0.0f, z0, 1.0f));
                        log::infof("[break] test: SUDDEN LOSS %.1f -> %.1f km/h in a frame, %.1f m on: the car at (%.2f, %.2f, %.2f), forward (%.2f, %.2f, %.2f), up (%.2f, %.2f, %.2f); its nose at (%.2f, %.2f, %.2f), %.2f m over the drawn ground",
                                   double(v_last * 3.6f), double(v * 3.6f), double(gone), double(org.x), double(org.y), double(org.z), double(f.x), double(f.y), double(f.z), double(up.x), double(up.y), double(up.z),
                                   double(nose.x), double(nose.y), double(nose.z), double(nose.y - ground(nose.x, nose.z)));
                        for (float a = -1.0f; a <= 2.01f; a += 0.5f) {
                            const glm::vec3 q = nose + glm::normalize(glm::vec3(J.st.velocity.x, 0.0f, J.st.velocity.z) + glm::vec3(1e-6f, 0.0f, 0.0f)) * a;
                            log::infof("[break] test:   %+.1f m along its way: the ground %.2f drawn, %.2f the cars'", double(a), double(ground(q.x, q.z)), double(car_ground(q.x, q.z)));
                        }
                        std::vector<std::string> bl; physics_->debug_bodies_near(nose, 0.9f, bl);
                        for (const std::string& s : bl) log::infof("[break] test:   %s", s.c_str());
                        tell_walls();
                    }
                }
                // (a stall of 60 ms in the frame before the car reaches it - a hitch, as streaming makes them: "<kind>!")
                if (stall && !fell && v > 1.0f) {
                    float hx, z0, z1; J.body_box(hx, z0, z1);
                    const glm::vec3 c(J.st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
                    const float nose = glm::dot(target_at - c, run_dir) - 0.5f * (z1 - z0);
                    if (nose > 0.0f && nose < v * 0.05f + 0.2f) { stall = false; std::this_thread::sleep_for(std::chrono::milliseconds(60)); log::infof("[break] test: a 60 ms stall with the car's nose %.2f m from it", double(nose)); }
                }
                bool done = false;
                if (after_t >= 0.3f) {
                    // (just after: the blow's own loss; 0.3 s after and the lowest: what came of it - the ground beyond, off the road, costs some too)
                    if (clip) {      // (glancing: the speed it lost beyond what it lost coasting, sliding just before the blow; the rule on the share that closes)
                        const float M = std::max(J.tune.mass, 300.0f), cl = v_before * clip_cl, tg = std::sqrt(std::max(0.0f, v_before * v_before - cl * cl));
                        const prop_break::Strike s = prop_break::car_strike(tkind, M, cl);
                        log::infof("[break] test result: %s %u at %.0f km/h, %.0f deg, %s: before %.1f km/h, just after %.1f km/h (lost %.1f, %.1f beyond coasting at %.1f m/s2), 0.3 s after %.1f km/h, lowest %.1f km/h; the rule says %.1f km/h after it%s",
                                   prop_break::spec(tkind).name, target, double(kmh), double(clip_deg), clip == 1 ? "front corner" : clip == 2 ? "wing" : clip == 3 ? "side" : "sliding sideways",
                                   double(v_before * 3.6f), double(v_soon * 3.6f), double((v_before - v_soon) * 3.6f), double((v_before - a_coast * after_t_soon - v_soon) * 3.6f), double(a_coast),
                                   double(v * 3.6f), double(v_low * 3.6f), double(std::sqrt(tg * tg + s.car_v * s.car_v) * 3.6f), s.breaks ? "" : " (too slow across it to snap it by the rule)");
                    } else
                    log::infof("[break] test result: %s %u at %.0f km/h%s: before %.1f km/h, just after %.1f km/h (lost %.1f), 0.3 s after %.1f km/h, lowest %.1f km/h; the rule says %.1f km/h after it",
                               prop_break::spec(tkind).name, target, double(kmh), stalled ? " with a 60 ms stall" : "", double(v_before * 3.6f), double(v_soon * 3.6f), double((v_before - v_soon) * 3.6f), double(v * 3.6f), double(v_low * 3.6f),
                               double(prop_break::car_strike(tkind, std::max(J.tune.mass, 300.0f), v_before).car_v * 3.6f));
                    done = true;
                } else if (clip && !fell && gone > clip_run + 6.0f) {
                    log::infof("[break] test result: %s %u at %.0f km/h, %.0f deg: MISSED - it stands; the car went by at %.1f km/h", prop_break::spec(tkind).name, target, double(kmh), double(clip_deg), double(v * 3.6f));
                    done = true;
                } else if (!fell && (run_t > 6.0f || (gone > 8.0f && v < 0.5f * kmh / 3.6f))) {
                    log::infof("[break] test result: %s %u at %.0f km/h%s: IT HELD - the car stopped %.1f m on at %.1f km/h (it came in at %.1f km/h)", prop_break::spec(tkind).name, target, double(kmh), stalled ? " with a 60 ms stall" : "",
                               double(gone), double(v * 3.6f), double(v_coast * 3.6f));
                    done = true;
                }
                if (done) {
                    stage = next ? 0 : 3; start = int(frame_number_) + 30;
                    // (stopped where it started: what stands behind the thing is no part of the test)
                    physics_->vehicle_teleport(glm::vec3(run_from.x, ground(run_from.x, run_from.z) + 0.6f, run_from.z), std::atan2(-clip_head.x, -clip_head.z));
                    physics_->vehicle_state(J.st);
                    J.body_prev = J.st.body; J.patch_valid = false; J.patch_centre = glm::vec2(1e9f); J.obst_centre = glm::vec2(1e9f);
                    if (cdmg_) cdmg_->blow_skip = 3;
                }
                // (glancing: held on its line at its speed until just before - the tyres of a car turned to its way pull it off)
                if (!done && clip && !fell && gone < clip_run - std::max(1.0f, v * 0.08f)) {
                    const glm::vec3 vh(J.st.velocity.x, 0.0f, J.st.velocity.z);
                    physics_->vehicle_push((run_dir * (kmh / 3.6f) - vh) * J.tune.mass);
                    v_held = kmh / 3.6f; t_held = run_t;
                }
                // (pushed to its speed for the first 7 m only: from there it coasts in - what it loses at the blow is the blow's)
                if (!done && !clip && gone < 7.0f && v < kmh / 3.6f) physics_->vehicle_push(run_dir * (J.tune.mass * std::min(kmh / 3.6f - v, 3.0f)));
                v_last = v;
                if (static float lt = 0.0f; (lt += dt) > 0.25f) { lt = 0.0f; log::infof("[break] test: the car %.1f m on, %.1f m/s (%.0f km/h)", double(gone), double(v), double(v * 3.6f)); }
            }
        }
        const glm::vec3 cv = J.st.velocity;
        const float sp = glm::length(glm::vec2(cv.x, cv.z));
        if (sp > 0.3f && std::isfinite(sp)) {
            float hx, z0, z1; J.body_box(hx, z0, z1);
            const float hl = 0.5f * (z1 - z0);
            const glm::vec3 c(J.st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
            auto flat = [](glm::vec3 v, glm::vec3 fb) { v.y = 0.0f; const float l = glm::length(v); return l > 1e-4f ? v / l : fb; };
            const glm::vec3 right = flat(glm::vec3(J.st.body[0]), glm::vec3(1.0f, 0.0f, 0.0f)), fwd = flat(-glm::vec3(J.st.body[2]), glm::vec3(0.0f, 0.0f, -1.0f));
            // (2026-12-05) TWO DISTANCES. Within `reach` - as far as the car can go in the longest next frame, and what the
            // cage's contact query sees ahead (prop_break::clear_reach) - a thing the car is fast enough to snap is taken
            // out of the car's obstacles at once (session car_clear: hw_rail_boxes and track_boxes leave its box out), so
            // the car never meets its box as a wall; within `touch` - what the car goes in this frame's time: it is
            // reached in the next physics - the blow is dealt (the car pays what the thing takes, the piece flies). One
            // the car no longer goes at (turned away, or braked below what snaps it while still short of it) gets its box back.
            const float reach = prop_break::clear_reach(sp);
            const float touch = sp * std::clamp(dt, 1.0f / 120.0f, 0.1f) + 0.05f;
            const float M = std::max(J.tune.mass, 300.0f);
            R.scratch.clear();
            roadside::items_near(c, hl + 6.0f + reach, R.scratch);
            for (const roadside::Item& it : R.scratch) {
                if (prop_break::session().phase(it.id) == Phase::Fallen) continue;
                if (std::abs(it.o.y - c.y) > 3.5f) continue;
                // what of it a car meets: its posts - the round that holds the box the car is given (roadside::car_round) -
                // or a low box (a board, a bale: the round that holds it)
                glm::vec3 pts[8]; float rad[8]; int np = 0;
                for (int k = 0; k < it.posts; ++k) { pts[np] = it.o + it.ax * it.post_x[k]; rad[np++] = roadside::car_round(it); }
                if (it.posts == 0 && it.plate_h.x > 0.0f && it.plate_c.y - it.plate_h.y < 1.2f) {
                    // (2026-12-06: a long thin one - a hoarding 3 m long, a fence panel - is a ROW of rounds along it: its one
                    //  round, 1.5 m about its middle, broke it for a car that passed a metre in front of its face)
                    const float hx = it.plate_h.x, hz = std::max(it.plate_h.z, 0.12f);
                    const int n = hx > 1.6f * hz ? std::min(8, int(std::ceil(hx / (1.2f * hz)))) : 1;
                    const float half = hx / float(n);
                    for (int q = 0; q < n; ++q) {
                        pts[np] = it.o + it.ax * (it.plate_c.x - hx + half * float(2 * q + 1)) + it.az * it.plate_c.z;
                        rad[np++] = n == 1 ? glm::length(glm::vec2(it.plate_h.x, it.plate_h.z)) : glm::length(glm::vec2(half, hz));
                    }
                }
                const bool cleared = prop_break::session().car_clear(it.id);
                for (int k = 0; k < np; ++k) {
                    const glm::vec3 d = pts[k] - c;
                    const float lx = glm::dot(d, right), lz = glm::dot(d, fwd);
                    const float qx = glm::clamp(lx, -hx, hx), qz = glm::clamp(lz, -hl, hl);
                    const float gap = glm::length(glm::vec2(lx - qx, lz - qz)) - rad[k];
                    if (gap > reach) continue;
                    const glm::vec3 n = gap > -0.2f ? flat(right * (lx - qx) + fwd * (lz - qz), flat(cv, fwd)) : flat(cv, fwd);
                    const float closing = glm::dot(glm::vec3(cv.x, 0.0f, cv.z), n);
                    prop_break::Strike s = prop_break::car_strike(it.kind, M, closing);
                    // (the track's boards and bales also stand in the level's boxes for walkers, which the car is given too:
                    //  for them the blow is dealt as soon as they are within reach - both boxes go at once)
                    if (gap > touch && !(roadside::is_track(it.id) && roadside::track_walk_col(it.id) >= 0)) {
                        // not reached yet: out of the car's way while the car can snap it
                        if (closing >= 0.3f && s.breaks) {
                            R.keep_clear.push_back(it.id);
                            if (!cleared) { prop_break::session().set_car_clear(it.id, true); J.obst_sig = ~size_t(0); }
                        }
                        continue;
                    }
                    if (closing < 0.3f) { if (cleared) R.keep_clear.push_back(it.id); continue; }
                    if (!s.breaks) {
                        if (!cleared) continue;                 // (too slow: the post stands - its box stops the car)
                        s = prop_break::car_push_over(it.kind, M, closing);      // (it had the speed and braked since: it stops against it, pushing it over)
                    }
                    const glm::vec3 at = c + right * qx + fwd * qz + glm::vec3(0.0f, 0.5f, 0.0f);
                    // the car: the blow's momentum and the post's energy, then the dent of what it absorbed
                    physics_->vehicle_impulse(-n * (M * (closing - s.car_v)), at);
                    if (cdmg_) {
                        cdmg_->struck_t = 0.3f;                                 // (not dented again by the speed it lost: below)
                        if (cdmg_->bangs.size() < 32) cdmg_->bangs.push_back({ at, std::min(s.dent_speed + 0.15f * closing, 9.0f), 0.0f });
                        if (s.dent_speed > 1.5f) cdmg_->hit(J, at, n, s.dent_speed, 0.0f, prop_break::spec(it.kind).name);
                    }
                    // the loose part: along the blow at its speed, some of the car's slide, a little up; the spin that
                    // turns its top back over the car (struck under its middle)
                    const glm::vec3 tang = glm::vec3(cv.x, 0.0f, cv.z) - n * closing;
                    const glm::vec3 v = n * s.piece_v + tang * 0.3f + glm::vec3(0.0f, 0.4f + 0.05f * s.piece_v, 0.0f);
                    const float hit_h = (c.y + 0.5f) - (it.o.y + it.post_y0);
                    const glm::vec3 spin = glm::cross(n, glm::vec3(0.0f, 1.0f, 0.0f)) * prop_break::strike_spin(it.kind, s.piece_v, it.com_h, hit_h, it.len);
                    // what flies off its foot: earth and splinters
                    if (gpup::on()) {
                        gpup::Burst b; b.kind = gpup::Debris; b.count = it.kind == Kind::LampPost ? 26u : it.kind == Kind::StrawBale ? 36u : 12u;      // (a straw bale bursts a cloud of straw)
                        b.pos = pts[k] + glm::vec3(0.0f, 0.15f, 0.0f); b.pos_jit = glm::vec3(0.12f, 0.08f, 0.12f);
                        b.vel = n * (0.6f * closing) + glm::vec3(0.0f, 2.0f, 0.0f); b.cone = 0.7f; b.speed_jit = 0.6f;
                        b.size = 0.02f; b.size_jit = 0.6f; b.life = 2.0f; b.life_jit = 0.4f;
                        b.color = (it.kind == Kind::Bale || it.kind == Kind::StrawBale) ? glm::vec3(0.62f, 0.52f, 0.28f) : glm::vec3(0.30f, 0.26f, 0.20f);
                        b.floor_y = ground(pts[k].x, pts[k].z) - 0.02f;
                        gpup::emit(b);
                    }
                    ++R.n_car;
                    if (log_on()) log::infof("[break] the car (%.0f kg) struck a %s at %.1f m/s (%.0f km/h): it snapped; the car keeps %.1f m/s (%.0f km/h), lost %.1f kJ, dented as at %.1f m/s; the piece leaves at %.1f m/s",
                                             double(M), prop_break::spec(it.kind).name, double(closing), double(closing * 3.6f), double(s.car_v), double(s.car_v * 3.6f), double(s.absorbed / 1000.0f), double(s.dent_speed), double(s.piece_v));
                    // (born clear of the car's own boxes: one born inside it is thrown out hard and kicks the car)
                    if (auto* Pp = RoadBreakState::piece_of(R, it.id, true)) Pp->xf[3] += glm::vec4(n * std::max(0.0f, 0.3f - gap), 0.0f);
                    RoadBreakState::fall(*this, it.id, v, spin, 0, true, "struck by a car");
                    J.obst_sig = ~size_t(0);           // (the car's obstacles are gathered again: that box is gone - jeep.cpp jeep_feed_world)
                    changed = true;
                    break;
                }
            }
            // WHAT LIES LOOSE (2026-12-06): a piece that fell - at rest where it came to lie, or still rolling - was drawn
            // only: the car drove through a bale, a drum, a lamp post lying on the track. The physics' loose bodies are
            // not the cage's (a moving layer it does not meet), so the blow is dealt here as two bodies' (prop_break::
            // car_knock): the piece is knocked on from where it lies, the car pays its momentum - nothing for a cone, a
            // km/h for a drum, a real shove for a quarter-tonne bale.
            for (auto& P : R.pieces) {
                if (!P.fallen || P.knock_t > 0.0f || P.parts.empty()) continue;
                const glm::vec3 wc(P.xf * glm::vec4(0.5f * (P.lo + P.hi), 1.0f));
                if (std::abs(wc.y - (c.y + 0.3f)) > 1.6f) continue;
                const float rr = std::min(0.5f * glm::length(P.hi - P.lo), 0.8f);
                const glm::vec3 d = wc - c;
                const float lx = glm::dot(d, right), lz = glm::dot(d, fwd);
                const float qx = glm::clamp(lx, -hx, hx), qz = glm::clamp(lz, -hl, hl);
                const float gap = glm::length(glm::vec2(lx - qx, lz - qz)) - rr;
                if (gap > touch) continue;
                const glm::vec3 n = gap > -0.2f ? flat(right * (lx - qx) + fwd * (lz - qz), flat(cv, fwd)) : flat(cv, fwd);
                const glm::vec3 pv = (glm::vec3(P.xf[3]) - glm::vec3(P.xf_prev[3])) / std::clamp(dt, 1.0f / 240.0f, 0.1f);
                const float closing = glm::dot(glm::vec3(cv.x, 0.0f, cv.z) - glm::vec3(pv.x, 0.0f, pv.z), n);
                if (closing < 0.8f) continue;
                const prop_break::Strike s = prop_break::car_knock(P.it.kind, M, closing);
                const glm::vec3 at = c + right * qx + fwd * qz + glm::vec3(0.0f, 0.4f, 0.0f);
                physics_->vehicle_impulse(-n * (M * (closing - s.car_v)), at);
                if (cdmg_) {
                    cdmg_->struck_t = 0.3f;
                    if (cdmg_->bangs.size() < 32) cdmg_->bangs.push_back({ at, std::min(s.dent_speed + 0.1f * closing, 9.0f), 0.0f });
                    if (s.dent_speed > 1.5f) cdmg_->hit(J, at, n, s.dent_speed, 0.0f, prop_break::spec(P.it.kind).name);
                }
                const glm::vec3 tang = glm::vec3(cv.x, 0.0f, cv.z) - n * glm::dot(glm::vec3(cv.x, 0.0f, cv.z), n);
                const glm::vec3 v = glm::vec3(pv.x, 0.0f, pv.z) + n * s.piece_v + tang * 0.25f + glm::vec3(0.0f, 0.3f + 0.04f * s.piece_v, 0.0f);
                const float m_ = prop_break::spec(P.it.kind).mass;
                const glm::vec3 spin = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), n) * std::min(0.6f * s.piece_v / std::max(rr, 0.2f), 14.0f) * (m_ < 30.0f ? 1.0f : 0.4f);
                P.xf[3] += glm::vec4(n * std::max(0.0f, 0.15f - gap) + glm::vec3(0.0f, 0.03f, 0.0f), 0.0f);      // (clear of the car's own boxes, off the ground)
                RoadBreakState::launch(*this, P, v, spin);
                P.knock_t = 0.3f; P.moved = true;
                ++R.n_car;
                if (log_on()) log::infof("[break] the car (%.0f kg) knocked a lying %s on at %.1f m/s (%.0f km/h): the car keeps %.2f m/s less, the piece leaves at %.1f m/s",
                                         double(M), prop_break::spec(P.it.kind).name, double(closing), double(closing * 3.6f), double(closing - s.car_v), double(s.piece_v));
                changed = true;
            }
        }
    }
    // (what was out of the car's way and is not any more - it fell, the car went another way, nobody drives: its box back)
    for (size_t q = prop_break::session().car_cleared().size(); q-- > 0;) {
        const uint32_t id = prop_break::session().car_cleared()[q];
        if (std::find(R.keep_clear.begin(), R.keep_clear.end(), id) != R.keep_clear.end()) continue;
        prop_break::session().set_car_clear(id, false);
        if (jeep_ && prop_break::session().phase(id) != Phase::Fallen) jeep_->obst_sig = ~size_t(0);
    }

    // ---- the pieces
    R.hole_t -= dt;
    for (size_t i = 0; i < R.pieces.size();) {
        RoadBreakState::Piece& P = R.pieces[i];
        P.xf_prev = P.xf;
        P.moved = false;
        P.knock_t = std::max(0.0f, P.knock_t - dt);
        prop_break::State& st = prop_break::session().at(P.id);
        if (P.body && physics_) {
            glm::mat4 m;
            if (physics_->get_body_world_matrix(P.body, m) && std::isfinite(m[3].x + m[3].y + m[3].z)) { P.xf = m; P.moved = true; }
            P.t += dt;
            const glm::vec3 p(P.xf[3]);
            const float g = ground(p.x, p.z);
            const bool below = p.y < g - 2.0f;
            if ((!physics_->is_body_active(P.body) && P.t > 0.5f) || P.t > 20.0f || below) {
                // come to rest (or through the ground: laid on it where it went through)
                if (below) P.xf[3].y = g + 0.1f;
                physics_->remove_body(P.body); P.body = 0;
                if (P.ground) { physics_->remove_body(P.ground); P.ground = 0; }
                prop_break::session().rest(P.id, glm::vec3(P.xf[3]), glm::normalize(glm::quat_cast(glm::mat3(P.xf))));
                if (log_on()) log::infof("[break] %s %u came to rest after %.1f s, %.1f m from where it stood", prop_break::spec(P.it.kind).name, P.id, double(P.t), double(glm::distance(glm::vec3(P.xf[3]), P.it.o)));
            }
        } else if (!P.fallen && st.phase == Phase::Loose) {
            // standing loose: the swing on the post (bend about its own x and z at the foot, the plate's turn about it)
            prop_break::swing_step(st.swing, P.it.kind, dt);
            const glm::vec2 a = st.swing.a + st.lean;
            const glm::vec3 foot(P.it.posts == 1 ? P.it.post_x[0] : 0.0f, P.it.post_y0, 0.0f);
            glm::mat4 L = glm::translate(glm::mat4(1.0f), foot);
            L = glm::rotate(L, a.x, glm::vec3(1.0f, 0.0f, 0.0f));
            L = glm::rotate(L, a.y, glm::vec3(0.0f, 0.0f, 1.0f));
            L = glm::rotate(L, st.swing.t, glm::vec3(0.0f, 1.0f, 0.0f));
            L = glm::translate(L, -foot);
            const glm::mat4 nx = frame_of(P.it) * L;
            if (nx != P.xf) { P.xf = nx; P.moved = true; }
        }
        // far: freed (the session keeps it); a moving one stops where it is
        const glm::vec3 p(P.xf[3]);
        if (glm::distance(glm::vec2(p.x, p.z), glm::vec2(eye.x, eye.z)) > kKeep) {
            if (P.body && physics_) { prop_break::session().rest(P.id, p, glm::normalize(glm::quat_cast(glm::mat3(P.xf)))); physics_->remove_body(P.body); }
            if (P.ground && physics_) physics_->remove_body(P.ground);
            if (!P.parts.empty()) R.retired.emplace_back(12, std::move(P.parts));
            R.pieces.erase(R.pieces.begin() + std::ptrdiff_t(i));
            changed = true;
            continue;
        }
        // its parts: made when it has none or its mesh changed (a hole: at most ten times a second)
        if (P.parts.empty() || (P.rev != st.rev && (R.hole_t <= 0.0f || P.rev == ~0u))) {
            std::vector<game::LevelMesh> lms;
            RoadBreakState::piece_mesh(P, lms);
            std::vector<CastleMeshGpu> parts;
            for (game::LevelMesh& lm : lms) {
                if (lm.idx.empty()) continue;
                CastleMeshGpu g = make_mesh_part(lm);
                g.lod_levels = 0;          // (a sign's lettering is geometry: no coarser levels - highway_furniture.cpp)
                parts.push_back(std::move(g));
            }
            build_mesh_part_blas(parts);
            if (!P.parts.empty()) R.retired.emplace_back(12, std::move(P.parts));
            P.parts = std::move(parts);
            R.hole_t = 0.1f;
            changed = true;
            P.moved = true;
            P.xf_prev = P.xf;
        }
        if (P.moved || changed) {
            // the parts' transform and their box in the world
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 q((k & 1) ? P.hi.x : P.lo.x, (k & 2) ? P.hi.y : P.lo.y, (k & 4) ? P.hi.z : P.lo.z);
                const glm::vec3 w(P.xf * glm::vec4(q, 1.0f));
                lo = glm::min(lo, w); hi = glm::max(hi, w);
            }
            for (CastleMeshGpu& g : P.parts) { g.xf = P.xf; g.xf_prev = P.xf_prev; g.bmin = lo; g.bmax = hi; }
            if (P.moved) changed = true;
        } else for (CastleMeshGpu& g : P.parts) g.xf_prev = g.xf;
        ++i;
    }
    // ---- what the session has that is not here: brought back when the eye comes near (twice a second)
    if ((R.scan_t -= dt) <= 0.0f) {
        R.scan_t = 0.5f;
        prop_break::session().each([&](uint32_t id, const prop_break::State& st) {
            if (st.phase == Phase::Intact) return;
            for (const auto& P : R.pieces) if (P.id == id) return;
            roadside::Item it;
            if (!roadside::item(id, it)) return;
            const glm::vec3 at = st.rest_known ? st.rest_p : it.o;
            if (glm::distance(glm::vec2(at.x, at.z), glm::vec2(eye.x, eye.z)) > kBring) return;
            if (RoadBreakState::piece_of(R, id, true)) changed = true;
        });
    }
    // (a chunk whose things were put on the ground again - the region tiles came in: one a frame, no hitch)
    if (!R.remake_slow.empty()) { R.remake.push_back(R.remake_slow.back()); R.remake_slow.pop_back(); }
    // ---- the roadside's chunks that lost or got back something
    if (!R.remake.empty()) {
        std::sort(R.remake.begin(), R.remake.end());
        R.remake.erase(std::unique(R.remake.begin(), R.remake.end()), R.remake.end());
        for (int ch : R.remake) {
            bool loaded = false;
            for (const auto& c : hw_chunks_) loaded = loaded || c.first == ch;
            if (loaded) hw_chunk_remake(ch);          // (not loaded: it is made without it when it is)
        }
        R.remake.clear();
    }
    if (changed) ++hw_gen_;          // (the ray-tracing structure takes the pieces where they are now: rt.cpp)
    if (log_on() && frame_number_ % 600 == 0 && !R.pieces.empty())
        log::infof("[break] %zu pieces drawn (%zu things touched this session, %zu fallen); breaks: %d by cars, %d by shots, %d by blasts, %d told by others",
                   R.pieces.size(), prop_break::session().size(), prop_break::session().fallen(), R.n_car, R.n_shot, R.n_blast, R.n_told);
}

// What a bolt meets, for its sparks (impact_sparks.h): the plastic posts chip, the bales are straw, a lamp's head is
// glass; signs, boards and lamp poles are steel.
static impact_sparks::Mat struck_material(Kind k, int part) {
    if (k == Kind::MarkerPost || k == Kind::ReflectorPost) return impact_sparks::Mat::Wood;
    if (k == Kind::Bale || k == Kind::StrawBale) return impact_sparks::Mat::Earth;
    if (k == Kind::Cone || k == Kind::Crate || k == Kind::Pallet || k == Kind::Hoarding || k == Kind::FencePanel || k == Kind::FlagPole) return impact_sparks::Mat::Wood;
    if (k == Kind::LightPole) return part == 0 ? impact_sparks::Mat::Wood : impact_sparks::Mat::Metal;
    if (k == Kind::LampPost && part == 2) return impact_sparks::Mat::Glass;
    return impact_sparks::Mat::Metal;
}

// A bolt's way since the last physics step (from a, along seg): the nearest breakable thing it meets before
// t_best (0..1 of seg) - a post, a plate, a lamp's head, a loose piece. What it does to it; t_best is moved there.
bool VulkanEngine::rbreak_bolt(glm::vec3 a, glm::vec3 seg, float& t_best, uint8_t* mat) {
    if (off() || !globe::current().home) return false;
    if (!rbreak_) rbreak_ = new RoadBreakState();
    RoadBreakState& R = *rbreak_;
    const float len = glm::length(seg);
    if (len < 1e-5f) return false;
    if (RoadBreakState::tyres_bolt(*this, a, seg, t_best, mat)) return true;      // (a tyre of the race track's walls: tyre_walls.cpp)
    // what is hit: thing, which part (0 post, 1 plate, 2 head, 3 a loose piece's box), where in its own frame
    // (the road's boxes the bolt was tested against first are thicker than the posts - a car's corner must not pass
    //  them between two steps: what is within 30 cm behind that is still this one's)
    float tb = std::min(t_best + 0.3f / len, 2.0f); uint32_t hid = 0; int part = -1; glm::vec3 lp(0.0f), ld(0.0f); roadside::Item hit_it;
    auto test = [&](const roadside::Item& it, const glm::mat4& xf, bool piece_boxes, const std::vector<PhysicsWorld::StaticBox>* boxes) {
        const glm::mat4 inv = glm::inverse(xf);
        const glm::vec3 la(inv * glm::vec4(a, 1.0f)), lsg(inv * glm::vec4(seg, 0.0f));
        auto one = [&](glm::vec3 c, glm::vec3 h, int what) {
            const float t = seg_box(la, lsg, c, h);
            if (t < tb) { tb = t; hid = it.id; part = what; lp = la + lsg * t; ld = lsg / len; hit_it = it; }
        };
        if (piece_boxes && boxes) {
            for (const auto& b : *boxes) one(b.center, b.half_extents, b.half_extents.x > 0.1f || b.half_extents.z > 0.1f ? 1 : 0);
            return;
        }
        for (int k = 0; k < it.posts; ++k) one(glm::vec3(it.post_x[k], 0.5f * (it.post_y0 + it.post_y1), 0.0f), glm::vec3(it.post_r, 0.5f * (it.post_y1 - it.post_y0), it.post_r), 0);
        if (it.plate_h.x > 0.0f) one(it.plate_c, it.plate_h, 1);
        if (it.head_h.x > 0.0f) one(it.head_c, it.head_h, 2);
        if (it.kind == Kind::LampPost) one(glm::vec3(0.0f, it.post_y1, 1.2f), glm::vec3(0.05f, 0.04f, 1.2f), 0);
    };
    R.scratch.clear();
    roadside::items_near(a + 0.5f * seg, 0.5f * len + 4.0f, R.scratch);
    for (const roadside::Item& it : R.scratch)
        if (prop_break::session().phase(it.id) == Phase::Intact) test(it, frame_of(it), false, nullptr);
    for (const auto& P : R.pieces) {
        const glm::vec3 p(P.xf[3]);
        if (glm::distance(p, a + 0.5f * seg) > 0.5f * len + 10.0f) continue;
        test(P.it, P.xf, !P.boxes.empty(), &P.boxes);
    }
    if (!hid) return false;
    t_best = tb;
    ++R.n_shot;
    const Kind k = hit_it.kind;
    if (mat) *mat = uint8_t(struck_material(k, part));      // (its sparks: steel throws them, plastic and straw do not)
    prop_break::State& st = prop_break::session().at(hid);
    const prop_break::ShotOut o = prop_break::shot(st, k, part == 0, part == 2);
    RoadBreakState::Piece* P = nullptr;
    for (auto& q : R.pieces) if (q.id == hid) P = &q;
    const glm::vec3 wdir = glm::normalize(seg);
    if (o.dark) {
        const int ch = roadside::road_chunk_of(hid);
        if (ch >= 0) R.remake.push_back(ch);
        if (net_ && net_->role() != net::Role::Off && net_->role() != net::Role::Solo) {
            prop_break::Told t; t.id = hid; t.why = 3;
            net::Event e{}; e.kind = net::Event::PropBreak; e.from = net_->id(); prop_break::pack(t, e.to, e.a, e.b, e.v); net_->send_event(e);
        }
        if (gpup::on()) {      // (its glass and the lamp's last light)
            gpup::Burst b; b.kind = gpup::Debris; b.count = 14; b.pos = a + seg * tb; b.pos_jit = glm::vec3(0.1f);
            b.vel = glm::vec3(0.0f, -1.0f, 0.0f) + wdir * 1.5f; b.cone = 0.9f; b.speed_jit = 0.6f; b.size = 0.012f; b.size_jit = 0.5f;
            b.life = 2.0f; b.color = glm::vec3(0.75f, 0.78f, 0.80f); b.floor_y = sample_terrain_height(b.pos.x, b.pos.z);
            gpup::emit(b);
        }
        if (log_on()) log::infof("[break] lamp %u shot dark", hid);
        return true;
    }
    if (o.hole && part == 1) {
        prop_break::Hole h; h.p = lp; h.n = glm::vec3(0.0f, 0.0f, ld.z < 0.0f ? 1.0f : -1.0f);       // (came in by the face it is moving against)
        prop_break::session().add_hole(hid, h);
    }
    if (st.phase == Phase::Fallen) {
        if (P && P->body && physics_) physics_->apply_impulse(P->body, wdir * prop_break::kBullet);
        return true;
    }
    if (o.falls) {
        // weakened through: it goes over the way it was shot, slowly
        const float m = prop_break::spec(k).mass;
        const glm::vec3 v = wdir * (prop_break::kBullet / m);
        const glm::vec3 flat = glm::normalize(glm::vec3(wdir.x, 0.0f, wdir.z) + glm::vec3(1e-4f));
        RoadBreakState::fall(*this, hid, v, glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), flat) * 0.6f, 1, true, "shot through its post");
        return true;
    }
    // a plate that swings: the sign stands loose from now on, kicked by the bullet about its foot and its post
    if (swings(k)) {
        if (prop_break::session().loosen(hid)) {
            const int ch = roadside::road_chunk_of(hid);
            if (ch >= 0) R.remake.push_back(ch);
            P = RoadBreakState::piece_of(R, hid, true);
        }
        const glm::vec3 J = ld * prop_break::kBullet;                          // own frame
        const glm::vec3 foot(hit_it.posts == 1 ? hit_it.post_x[0] : 0.0f, hit_it.post_y0, 0.0f);
        const glm::vec3 L = glm::cross(lp - foot, J);                          // angular impulse about the foot
        const float twist = hit_it.posts == 1 ? glm::cross(glm::vec3(lp.x - foot.x, 0.0f, lp.z), J).y : 0.0f;
        prop_break::swing_kick(st.swing, k, glm::vec2(L.x, L.z), twist);
        st.lean += glm::vec2(L.x, L.z) * 0.0004f;                              // (bent a little for good by each)
        st.lean = glm::clamp(st.lean, glm::vec2(-0.12f), glm::vec2(0.12f));
    }
    return true;
}

// A blast at `pos` of reach `radius`: what stands within it goes over, away from it - a lamp only close by.
void VulkanEngine::rbreak_blast(glm::vec3 pos, float radius) {
    if (off() || !globe::current().home || radius <= 0.0f) return;
    RoadBreakState::tyres_blast(*this, pos, radius);      // (the race track's tyre walls: tyre_walls.cpp)
    if (!rbreak_) rbreak_ = new RoadBreakState();
    RoadBreakState& R = *rbreak_;
    R.scratch.clear();
    roadside::items_near(pos, radius * 1.2f, R.scratch);
    for (const roadside::Item& it : R.scratch) {
        if (prop_break::session().phase(it.id) == Phase::Fallen) continue;
        const glm::vec3 mid = it.o + glm::vec3(0.0f, it.com_h, 0.0f);
        const float d = glm::distance(mid, pos);
        const float reach = radius * (it.kind == Kind::LampPost || it.kind == Kind::SignBoard ? 0.45f : 0.9f);
        if (d > reach) continue;
        const float s = 1.0f - d / reach;
        glm::vec3 away = mid - pos; away.y = std::max(away.y, 0.0f);
        away = glm::length(away) > 1e-3f ? glm::normalize(away + glm::vec3(0.0f, 0.35f, 0.0f)) : glm::vec3(0.0f, 1.0f, 0.0f);
        // (a blast's push grows with the face it meets and falls with the mass: up to 9 m/s for a light post)
        const float v = std::min(9.0f, 9.0f * s * std::sqrt(10.0f / std::max(prop_break::spec(it.kind).mass, 1.0f)) + 1.0f);
        ++R.n_blast;
        RoadBreakState::fall(*this, it.id, away * v, glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), glm::normalize(glm::vec3(away.x, 0.0f, away.z) + glm::vec3(1e-4f))) * (2.0f * s), 2, true, "a blast");
    }
}

// Another machine says something fell (or a lamp went dark): the same here, from how it left there.
void VulkanEngine::rbreak_told(uint32_t to, const float* a, const float* b, float v, uint32_t from) {
    if (off()) return;
    if (net_ && from == net_->id()) return;
    if (tyre_wall::is_tyre(to)) { RoadBreakState::tyres_told(*this, to, a, b, v, from); return; }      // (the tyre walls' word: tyre_walls.cpp)
    prop_break::Told t;
    if (!prop_break::unpack(to, a, b, v, t)) return;
    if (!rbreak_) rbreak_ = new RoadBreakState();
    RoadBreakState& R = *rbreak_;
    ++R.n_told;
    if (t.why == 3) {
        prop_break::State& st = prop_break::session().at(t.id);
        if (!st.dark) { st.dark = true; const int ch = roadside::road_chunk_of(t.id); if (ch >= 0) R.remake.push_back(ch); }
        return;
    }
    // (on another chart, or far away, it is only noted: it falls here, unseen, and is brought back lying at its foot)
    roadside::Item it;
    if (!globe::current().home || !roadside::item(t.id, it) || glm::distance(glm::vec2(it.o.x, it.o.z), glm::vec2(player_.eye_position().x, player_.eye_position().z)) > kKeep) {
        if (prop_break::session().fall(t.id) && roadside::road_chunk_of(t.id) >= 0) R.remake.push_back(roadside::road_chunk_of(t.id));
        walk_box_off(world_.aabbs, t.id, physics_.get());
        if (roadside::is_track(t.id)) for (JeepState* c : jeep_all_) if (c) c->obst_sig = ~size_t(0);
        return;
    }
    RoadBreakState::fall(*this, t.id, t.v, t.spin, t.why, false, "told by another machine");
}

// A LATE JOINER (2026-12-05 review; engine/net/join_state.h, protocol 39): every Event PropBreak of the session was
// before he came, so the host tells him what fell (and where it lies) and which lamps went dark.
void VulkanEngine::rbreak_join_collect(join_state::Extra& x) const {
    prop_break::session().each([&](uint32_t id, const prop_break::State& st) {
        const uint8_t s = uint8_t(prop_break::source_of(id));
        if (s < 1 || s > 7 || (st.phase != prop_break::Phase::Fallen && !st.dark)) return;      // (the tyre walls are the host's: tyre_walls.cpp)
        join_state::Prop p; p.id = id; p.fallen = st.phase == prop_break::Phase::Fallen; p.dark = st.dark;
        p.rest_known = p.fallen && st.rest_known; p.p = st.rest_p; p.q = st.rest_q;
        x.props.push_back(p);
    });
}
void VulkanEngine::rbreak_join_apply(const join_state::Extra& x) {
    if (off() || x.props.empty()) return;
    if (!rbreak_) rbreak_ = new RoadBreakState();
    RoadBreakState& R = *rbreak_;
    size_t fell = 0, dark = 0;
    for (const join_state::Prop& p : x.props) {
        const uint8_t s = uint8_t(prop_break::source_of(p.id));
        if (s < 1 || s > 7) continue;
        const int ch = roadside::road_chunk_of(p.id);
        if (p.fallen) {
            // (as one told far away: noted, its box out of the way, brought back lying where the host has it)
            if (p.rest_known && std::isfinite(p.p.x + p.p.y + p.p.z)) prop_break::session().rest(p.id, p.p, p.q);
            if (prop_break::session().fall(p.id)) { ++fell; if (ch >= 0) R.remake.push_back(ch); }
            walk_box_off(world_.aabbs, p.id, physics_.get());
            if (roadside::is_track(p.id)) for (JeepState* c : jeep_all_) if (c) c->obst_sig = ~size_t(0);
        } else if (p.dark) {
            prop_break::State& st = prop_break::session().at(p.id);
            if (!st.dark) { st.dark = true; ++dark; if (ch >= 0) R.remake.push_back(ch); }
        }
    }
    log::infof("[roadside] joined late: %zu things fallen and %zu lamps dark in this session, as the host has them", fell, dark);
}

}  // namespace vibe
