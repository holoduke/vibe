// THE DIRT RACE TRACK in the game (2026-12-04; docs/ARCHITECTURE.md "The dirt race track"). The track is data:
// assets/world/home.track, read and worked out by engine/race_track.h. Its ground is the road system's (its lines:
// highway.cpp build_tracks - a shelf at the file's heights, drawn as dirt) plus the delta made here, at start-up,
// into height tiles of the region system for the session only (banks, berms, the kicker, the tabletop, the
// spectators' earth banks). What stands along it is made here too, from the kit tools/track/make_track_kit.py ->
// assets/track/kit.mesh, and handed to the level's meshes: the PLACES STREAM (state/place_stream.h) shows each
// set's far version from start-up and the whole of it within its reach of the place `race_track` / `track_paddock`
// (assets/world/home.places). Colliders and floodlights are the level's own lists (never streamed: collision is
// there before the picture).
//
//   along the track   tyre walls on the outside of every tight bend, corner boards before them, marker posts,
//                     straw bales round the jumps, the start / finish gantry
//   the paddock       the file's props: sheds, trailers, race control, floodlight masts, a flag
//   THE DRESSING      (2026-12-06; engine/track_dress.h, tools/track/make_track_dress.py -> assets/track/dress.mesh)
//                     cones, oil drums, straw bale walls, hoardings, fences, distance boards, flag poles, light
//                     poles, marshals' posts along the lap; a stand, tents, toilets, a bowser, a tractor, wrecks and
//                     stacks of pallets and crates from the file's props. The loose ones break (roadside_break.cpp).
//
// Hooks: VIBE_NO_TRACK=1 (no track at all: engine/race_track.cpp home), VIBE_LOG_TRACK=1 (every piece placed,
// the tiles made).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/roadside_props.h"
#include "engine/vk_engine/tyre_walls.h"
#include "engine/prop_break.h"
#include "engine/vk_engine/state/regions.h"
#include "engine/race_track.h"
#include "engine/paint.h"
#include "engine/track_dress.h"
#include "engine/region_tile.h"
#include "engine/sector.h"
#include "engine/globe.h"
#include "engine/highway.h"
#include "engine/terrain.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include "game/level.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace vibe {

void quarry_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base);      // (quarry.cpp: the yards' shared materials, q_*)

namespace {
bool t_log() { static const bool on = std::getenv("VIBE_LOG_TRACK") != nullptr; return on; }      // VIBE_LOG_TRACK=1: the race track's pieces and tiles in the log

// The track's own materials (the rest are the yards': quarry.cpp kQMats).
struct TMat { const char* name; glm::vec3 tint; };
const TMat kTMats[] = {
    { "t_hay",   { 0.80f, 0.64f, 0.30f } },
    { "t_twine", { 0.10f, 0.25f, 0.60f } },
    { "t_orange", { 0.90f, 0.27f, 0.03f } },      // (cones, a marshal's board)
    { "t_loo",    { 0.05f, 0.30f, 0.40f } },
    { "t_canvas", { 0.84f, 0.82f, 0.74f } },
    { "t_rust",   { 0.15f, 0.07f, 0.04f } },
};
void t_dress(game::LevelMesh& m, const std::string& mat) {
    for (const TMat& k : kTMats) {
        if (mat != k.name) continue;
        m.tex_albedo = m.tex_normal = -1;
        m.tint = k.tint; m.fallback = k.tint;
        m.emissive = glm::vec3(0.0f); m.full_emissive = false; m.lit_by_day = false; m.relief = 0.0f;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        return;
    }
    quarry_dress(m, mat, glm::vec3(0.0f));
}

// A piece of the kit: its groups by material.
struct Piece { std::vector<std::pair<std::string, const game::LevelMesh*>> mats; glm::vec3 lo{1e9f}, hi{-1e9f}; };

// THE TILES. Every height tile (region level 14) the track's box reaches gets the track's delta added to what it
// holds (a file's tile, or nothing), is joined to its neighbours and kept in the store's session: the streamer
// finds it as it finds a file's. On a worker; a second or so.
std::future<void> g_tiles_job;
void make_tiles(region::Store store, const race_track::Track* T) {
    jobs::Background bg;
    const auto t0 = std::chrono::steady_clock::now();
    const glm::vec4 b = T->box;
    const glm::dvec2 c(0.5 * double(b.x + b.z), 0.5 * double(b.y + b.w));
    const double radius = 0.5 * std::sqrt(double(b.z - b.x) * double(b.z - b.x) + double(b.w - b.y) * double(b.w - b.y)) + 20.0;
    std::vector<sector::Id> cells;
    sector::cover(globe::to_planet(globe::Chart{}, c.x, c.y), radius, region::kTileLevel, cells);
    std::vector<region::Tile> tiles;
    size_t touched_samples = 0;
    for (sector::Id id : cells) {
        region::Tile t;
        if (!store.load_tile(id, t)) t = region::Tile(id);
        bool touched = false;
        constexpr int S = region::kTileN - 1;
        for (int ib = 0; ib < region::kTileN; ++ib)
            for (int ia = 0; ia < region::kTileN; ++ia) {
                const glm::dvec2 p = sector::to_chart(globe::Chart{}, id, double(ia) / S, double(ib) / S);
                if (p.x < b.x || p.x > b.z || p.y < b.y || p.y > b.w) continue;
                const float d = race_track::delta(*T, float(p.x), float(p.y));
                if (d == 0.0f) continue;
                t.at(ia, ib) = region::to_sample(float(t.at(ia, ib)) * t.unit_m + d, t.unit_m);
                touched = true; ++touched_samples;
            }
        if (touched) tiles.push_back(std::move(t));
    }
    for (size_t i = 0; i < tiles.size(); ++i)
        for (size_t j = i + 1; j < tiles.size(); ++j) region::join_tiles(tiles[i], tiles[j]);
    const auto has = [&](sector::Id id) { for (const region::Tile& t : tiles) if (t.id == id) return true; return store.has_tile(id); };
    int saved = 0;
    for (region::Tile& t : tiles) { region::join_corners(t, has); if (store.save_tile(t, false, true)) ++saved; }
    log::infof("[track] the ground's finer shape (banks, berms, jumps, spectators' banks): %d height tiles for this session, %zu samples, %.0f ms",
               saved, touched_samples, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}
}  // namespace

void VulkanEngine::place_race_track() {
    const race_track::Track* T = race_track::home();
    if (!T) return;
    // (the ground's finer shape: on a worker, into the session's tiles - the region streamer loads them)
    if (rg_ && !g_tiles_job.valid()) {
        region::Store store = rg_->store;
        g_tiles_job = std::async(std::launch::async, [store, T]() { make_tiles(store, T); });
    }
    auto groups = game::load_mesh_groups("assets/track/kit.mesh");
    if (groups.empty()) { log::warnf("[track] assets/track/kit.mesh missing - a bare track: no walls, boards, gantry or paddock (blender -b --python tools/track/make_track_kit.py)"); return; }
    // (the dressing's pieces, 2026-12-06: a second file of the same form)
    auto groups2 = game::load_mesh_groups("assets/track/dress.mesh");
    if (groups2.empty()) log::warnf("[track] assets/track/dress.mesh missing - the track without its dressing (blender -b --python tools/track/make_track_dress.py)");
    std::map<std::string, Piece> kit;
    std::set<std::string> dress_names;
    for (auto& g : groups2) dress_names.insert(g.name.substr(0, g.name.find('|')));
    for (auto* gs : { &groups, &groups2 }) for (auto& g : *gs) {
        const size_t bar = g.name.find('|');
        if (bar == std::string::npos) continue;
        const std::string piece = g.name.substr(0, bar), mat = g.name.substr(bar + 1);
        t_dress(g.mesh, mat);
        Piece& P = kit[piece];
        P.mats.push_back({ mat, &g.mesh });
        P.lo = glm::min(P.lo, g.mesh.bmin); P.hi = glm::max(P.hi, g.mesh.bmax);
    }
    // Two sets, each a mesh a material: what stands along the track, and the paddock's (the places stream takes each
    // by the place its box's middle lies in).
    struct Set { std::map<std::string, game::LevelMesh> by_mat; size_t n = 0; };
    Set along, paddock;
    const float wl = rt_.water_level;
    // The ground a piece stands on: the land as the game has it now (the shelf; the tiles are not loaded yet) and the
    // track's own delta - the same sum the tiles give once they are in.
    auto ground = [&](float x, float z) { return world_ground_height(x, z, wl, 9) - region::ground_delta(x, z) + race_track::delta(*T, x, z); };
    size_t cols0 = world_.aabbs.size(), lamps0 = lamp_lights_.size();
    // put one piece: at (x, z), its +X along `fwd` (a unit vector on the ground plan), its foot at the lowest ground
    // under its footprint; `solid`: its box is a collider
    auto put = [&](Set& S, const std::string& name, glm::vec2 at, glm::vec2 fwd, bool solid, float sink = 0.05f, float lift = 0.0f) {
        auto it = kit.find(name);
        if (it == kit.end()) return glm::vec3(0.0f);
        const Piece& P = it->second;
        const glm::vec2 right(-fwd.y, fwd.x);        // (the game's: + x of a forward of -z)
        // local game (gx, gy, gz) -> world: fwd * gx + up * gy + right * gz   (gz = -Y: the piece's right)
        auto plan = [&](float gx, float gz) { return at + fwd * gx + right * gz; };
        float y = 1e9f;
        for (float gx : { P.lo.x, 0.5f * (P.lo.x + P.hi.x), P.hi.x }) for (float gz : { P.lo.z, P.hi.z }) { const glm::vec2 q = plan(gx, gz); y = std::min(y, ground(q.x, q.y)); }
        y -= sink - lift;
        const glm::vec3 base(at.x, y, at.y);
        for (const auto& [mat, src] : P.mats) {
            game::LevelMesh& dst = S.by_mat[mat];
            if (dst.verts.empty()) {
                dst.tex_albedo = src->tex_albedo; dst.tex_normal = src->tex_normal; dst.tint = src->tint; dst.fallback = src->fallback;
                dst.emissive = src->emissive; dst.full_emissive = src->full_emissive; dst.lit_by_day = src->lit_by_day; dst.relief = src->relief;
            }
            const uint32_t o = uint32_t(dst.verts.size());
            for (const game::LevelVertex& v : src->verts) {
                game::LevelVertex w = v;
                const glm::vec2 q = plan(v.p.x, v.p.z), n = fwd * v.n.x + right * v.n.z;
                w.p = glm::vec3(q.x, y + v.p.y, q.y);
                w.n = glm::vec3(n.x, v.n.y, n.y);
                dst.verts.push_back(w);
                dst.bmin = glm::min(dst.bmin, w.p); dst.bmax = glm::max(dst.bmax, w.p);
            }
            for (uint32_t i : src->idx) dst.idx.push_back(o + i);
        }
        if (solid) {
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (float gx : { P.lo.x, P.hi.x }) for (float gz : { P.lo.z, P.hi.z }) { const glm::vec2 q = plan(gx, gz); lo = glm::min(lo, q); hi = glm::max(hi, q); }
            world_.aabbs.push_back({ glm::vec3(lo.x, y - 0.3f, lo.y), glm::vec3(hi.x, y + P.hi.y, hi.y) });
        }
        ++S.n;
        return base;
    };
    // (2026-12-04: the marker posts, corner boards and bales BREAK - they are not merged here but handed to
    //  roadside_break.cpp, which draws what stands whole by cell and lets a car or a blast knock them over;
    //  VIBE_NO_BREAK=1: merged and solid as before)
    static const bool no_break = std::getenv("VIBE_NO_BREAK") != nullptr;      // VIBE_NO_BREAK=1: the track's boards, bales and posts merged and solid as before
    auto put_loose = [&](const std::string& name, glm::vec2 at, glm::vec2 fwd, bool solid, prop_break::Source src, prop_break::Kind kind, float lift = 0.0f) {
        auto it = kit.find(name);
        if (it == kit.end()) return;
        const Piece& P = it->second;
        const glm::vec2 right(-fwd.y, fwd.x);
        float y = 1e9f;
        for (float gx : { P.lo.x, 0.5f * (P.lo.x + P.hi.x), P.hi.x }) for (float gz : { P.lo.z, P.hi.z }) { const glm::vec2 q = at + fwd * gx + right * gz; y = std::min(y, ground(q.x, q.y)); }
        std::vector<game::LevelMesh> ms;
        for (const auto& [mat, src_m] : P.mats) ms.push_back(*src_m);
        // (solid for walkers while it stands, as put's: its box in the level, taken out when it falls - roadside_break.cpp)
        int col = -1;
        if (solid) {
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (float gx : { P.lo.x, P.hi.x }) for (float gz : { P.lo.z, P.hi.z }) { const glm::vec2 q = at + fwd * gx + right * gz; lo = glm::min(lo, q); hi = glm::max(hi, q); }
            // (no wider than the round a car breaks it on - roadside_break.cpp: else a car meets the box before it breaks)
            const float r = 0.25f * ((P.hi.x - P.lo.x) + (P.hi.z - P.lo.z));
            const glm::vec2 mid = 0.5f * (lo + hi);
            lo = glm::max(lo, mid - glm::vec2(r)); hi = glm::min(hi, mid + glm::vec2(r));
            col = int(world_.aabbs.size());
            world_.aabbs.push_back({ glm::vec3(lo.x, y - 0.3f, lo.y), glm::vec3(hi.x, y + lift + P.hi.y, hi.y) });
        }
        roadside::track_add(src, kind, name, ms, glm::vec3(at.x, y - 0.05f + lift, at.y), glm::vec3(fwd.x, 0.0f, fwd.y), glm::vec3(right.x, 0.0f, right.y), col, lift);
    };
    auto put_any = [&](Set& S, const std::string& name, glm::vec2 at, glm::vec2 fwd, bool solid, prop_break::Source src, prop_break::Kind kind) {
        if (no_break) put(S, name, at, fwd, solid); else put_loose(name, at, fwd, solid, src, kind);
    };
    const float hw = race_track::half_width(T[0]), verge = highway::kVerge * T->width;
    constexpr float kTyreOff = 1.1f;      // (a tyre wall's stacks' middles: this far past the firm dirt's edge - tyre_walls.cpp)
    auto along_at = [&](float s, float d, glm::vec2& fwd) { const glm::vec3 c = race_track::at(*T, s, &fwd); return glm::vec2(c.x, c.z) + glm::vec2(-fwd.y, fwd.x) * d; };
    // (stretches already walled: no posts there)
    std::vector<glm::vec2> walled;      // s0, s1
    auto in_walled = [&](float s) { for (const glm::vec2& w : walled) { float x = std::fmod(s - w.x + 2.0f * T->length, T->length); if (x <= w.y - w.x) return true; } return false; };
    // THE TIGHT BENDS: a tyre wall along the outside (behind the berm, where there is one), boards before them
    int walls = 0, boards = 0;
    for (const race_track::Corner& c : race_track::corners(*T, 80.0f)) {
        const float out = c.dir > 0 ? -1.0f : 1.0f;            // (a right-hand bend's outside is its left)
        if (c.r < 30.0f) {                                      // (the hairpins and the tightest bends)
            const float s0 = c.s0 - 10.0f, s1 = c.s1 + 12.0f;
            walled.push_back(glm::vec2(s0, s1));
            // (2026-12-05: loose stacks of real tyres that a car scatters - places/tyre_walls.cpp; VIBE_TYRES_OLD=1 or
            //  VIBE_NO_BREAK=1: the kit's solid piece, merged, at the verge as before. Round 2: AT THE TRACK'S EDGE, as
            //  a real track has them - the stacks' middles kTyreOff past the firm dirt (their faces 0.8 m past it), the
            //  pieces 2.4 m apart along the wall itself, not along the line: the outside of a bend is longer)
            if (tyre_walls::off() || no_break) {
                for (float s = s0; s <= s1; s += 2.4f) { glm::vec2 f; const glm::vec2 p = along_at(s, out * (verge + 2.2f), f); put(along, "tyres", p, f, true); ++walls; }
            } else {
                glm::vec2 last(1e9f);
                for (float s = s0; s <= s1; s += 0.1f) {
                    glm::vec2 f; const glm::vec2 p = along_at(s, out * (hw + kTyreOff), f);
                    if (glm::distance(p, last) < 2.4f) continue;
                    last = p;
                    if (tyre_walls::near_one(p, 2.3f)) continue;      // (where two bends' walls meet: no stack in another)
                    tyre_walls::add(p, f, out, [](float x, float z, const void* c) { return (*static_cast<const decltype(ground)*>(c))(x, z); }, &ground, world_.aabbs);
                    ++walls;
                }
            }
        }
        if (c.r < 60.0f) {
            for (float back : { 45.0f, 80.0f }) {
                glm::vec2 f; const glm::vec2 p = along_at(c.s0 - back, out * (verge + 1.5f), f);
                put_any(along, c.dir > 0 ? "board_r" : "board_l", p, f, true, prop_break::Source::TrackBoard, prop_break::Kind::CornerBoard); ++boards;
            }
        }
    }
    // THE JUMPS: straw bales either side of the run-up and of the landing
    int bales = 0;
    for (const race_track::Lip& l : race_track::lips(*T))
        for (float ds : { -10.0f, -2.0f, 18.0f, 26.0f })
            for (float side : { -1.0f, 1.0f }) { glm::vec2 f; const glm::vec2 p = along_at(l.s + ds, side * (hw + 4.2f), f); put_any(along, "bale", p, f, true, prop_break::Source::TrackBale, prop_break::Kind::Bale); ++bales; }
    // THE GANTRY over the start / finish line; MARKER POSTS every 25 m either side
    const float s_start = race_track::start_s(*T);
    { glm::vec2 f; const glm::vec2 p = along_at(s_start, 0.0f, f); put(along, "gantry", p, f, false);
      const glm::vec2 r(-f.y, f.x);
      for (float side : { -9.0f, 9.0f }) { const glm::vec2 q = p + r * side; const float y = ground(q.x, q.y); world_.aabbs.push_back({ glm::vec3(q.x - 0.7f, y - 0.3f, q.y - 0.7f), glm::vec3(q.x + 0.7f, y + 7.0f, q.y + 0.7f) }); } }
    // THE START / FINISH LINE AND THE GRID, PAINTED (2026-12-11; engine/paint.h, render/paint.cpp - projected onto the dirt
    // as it is drawn): a white band 0.6 m deep across the track under the gantry, and at every grid slot (grid_slots:
    // pole first) a bar across the slot ahead of the car's nose with its number before it, read by its driver.
    // The track had no markings on the ground before; VIBE_NO_PAINT=1 leaves them out with all paint.
    {
        std::vector<paint::Item> marks;
        auto item = [&](paint::Kind k) { paint::Item it; it.kind = k; paint::colour_named("white", it.colour); it.wear = 0.35f; return it; };
        glm::vec2 f; const glm::vec2 p = along_at(s_start, 0.0f, f);
        const glm::vec2 r(-f.y, f.x);
        const float half = hw + 0.3f;
        paint::Item line = item(paint::Kind::kPolyline);
        for (int k = -6; k <= 6; ++k) { const glm::vec2 q = p + r * (half * float(k) / 6.0f); line.pts.push_back(glm::vec3(q.x, ground(q.x, q.y), q.y)); }
        line.width = 0.6f;
        marks.push_back(line);
        int n = 0;
        for (const race_track::Slot& sl : race_track::grid_slots(*T)) {
            const glm::vec2 fw(std::sin(sl.yaw), -std::cos(sl.yaw)), rt(-fw.y, fw.x);
            const glm::vec2 c = glm::vec2(sl.p.x, sl.p.z) + fw * 2.9f;           // (a hand ahead of the nose of a car on it)
            paint::Item bar = item(paint::Kind::kLine);
            for (float sd : { -1.2f, 1.2f }) { const glm::vec2 q = c + rt * sd; bar.pts.push_back(glm::vec3(q.x, ground(q.x, q.y), q.y)); }
            bar.width = 0.25f;
            marks.push_back(bar);
            paint::Item num = item(paint::Kind::kText);
            const glm::vec2 m = c + fw * 1.3f;
            num.pts = { glm::vec3(m.x, ground(m.x, m.y), m.y) };
            num.yaw = sl.yaw; num.height = 1.4f; num.text = std::to_string(++n);
            marks.push_back(num);
        }
        paint_code_set("race_grid", marks);
        if (t_log()) log::infof("[track] the start line and %d grid slots painted", n);
    }
    int posts = 0;
    for (float s = 0.0f; s < T->length; s += 25.0f) {
        if (in_walled(s) || std::abs(s - s_start) < 8.0f) continue;
        for (float side : { -1.0f, 1.0f }) { glm::vec2 f; const glm::vec2 p = along_at(s, side * (verge + 0.6f), f); if (race_track::pit_distance(*T, p.x, p.y) < race_track::pit_half_width() + 0.6f) continue; put_any(along, "post", p, f, false, prop_break::Source::TrackPost, prop_break::Kind::MarkerPost); ++posts; }
    }
    // THE DRESSING (2026-12-06; engine/track_dress.h): where the rules put each thing. One that stands goes into the
    // track's mesh with a box; a loose one is handed to what breaks (its kind's numbers: prop_break.h).
    std::vector<glm::vec2> guard_pts;      // (what gets tyres between it and the track, below)
    int dress_n[int(track_dress::What::kCount)] = {};
    auto place = [&](const track_dress::Thing& th, Set& S) {
        using W = track_dress::What; using K = prop_break::Kind; using Sr = prop_break::Source;
        ++dress_n[int(th.what)];
        if (th.what == W::Stand) { put(S, th.piece, th.p, th.fwd, th.walk, 0.10f); guard_pts.push_back(th.p); return; }
        if (no_break) { put(S, th.piece, th.p, th.fwd, th.walk, 0.05f, th.lift); return; }
        Sr src = Sr::TrackBale; K kind = K::StrawBale;
        switch (th.what) {
        case W::Cone:      kind = K::Cone; break;
        case W::Barrel:    kind = K::Barrel; break;
        case W::StrawBale: kind = K::StrawBale; break;
        case W::Crate:     kind = K::Crate; break;
        case W::Pallet:    kind = K::Pallet; break;
        case W::Hoarding:  src = Sr::TrackBoard; kind = K::Hoarding; break;
        case W::Fence:     src = Sr::TrackBoard; kind = K::FencePanel; break;
        case W::DistBoard: src = Sr::TrackBoard; kind = K::CornerBoard; break;
        case W::FlagPole:  src = Sr::TrackPost; kind = K::FlagPole; break;
        case W::LightPole: src = Sr::TrackPost; kind = K::LightPole; break;
        default: break;
        }
        put_loose(th.piece, th.p, th.fwd, th.walk, src, kind, th.lift);
    };
    static const bool no_dress = std::getenv("VIBE_NO_TRACK_DRESS") != nullptr;      // VIBE_NO_TRACK_DRESS=1: the race track as before 2026-12-06 - the first kit only, no cones, drums, bale walls, hoardings, fences, stands (its ramps stay: they are ground)
    if (!no_dress) for (const track_dress::Thing& th : track_dress::make(*T)) place(th, along);
    // THE PADDOCK and the file's other props
    int props = 0;
    for (const race_track::Prop& pr : T->props) {
        const glm::vec2 f(std::sin(pr.yaw), -std::cos(pr.yaw));
        // (2026-12-06: a cluster of loose things - pallets, crates, drums, cones, bales - or a piece of the dressing)
        if (std::vector<track_dress::Thing> cl; track_dress::cluster(pr, cl)) { if (!no_dress) for (const auto& th : cl) place(th, along); ++props; continue; }
        if (kit.find(pr.kind) == kit.end() || (no_dress && dress_names.count(pr.kind))) continue;
        if (pr.kind == "tent") {        // (an awning: open under its canvas - its four legs are what is solid)
            const glm::vec3 b = put(along, pr.kind, pr.p, f, false, 0.10f);
            const glm::vec2 r(-f.y, f.x);
            for (float gx : { -3.0f, 3.0f }) for (float gz : { -2.0f, 2.0f }) { const glm::vec2 q = pr.p + f * gx + r * gz; world_.aabbs.push_back({ glm::vec3(q.x - 0.08f, b.y - 0.3f, q.y - 0.08f), glm::vec3(q.x + 0.08f, b.y + 2.3f, q.y + 0.08f) }); }
            ++props; continue;
        }
        if (pr.kind != "flag" && pr.kind != "catchf") guard_pts.push_back(pr.p);
        const bool in_paddock = pr.p.x >= T->paddock.x && pr.p.x <= T->paddock.z && pr.p.y >= T->paddock.y && pr.p.y <= T->paddock.w;
        const glm::vec3 b = put(in_paddock ? paddock : along, pr.kind, pr.p, f, pr.kind != "flag", pr.kind == "light" ? 0.25f : 0.10f);
        if (pr.kind == "light") lamp_lights_.push_back(b + glm::vec3(0.0f, 11.4f, 0.0f));
        ++props;
    }
    // (2026-12-05) TYRES IN FRONT OF WHAT A CAR MUST NOT HIT: a floodlight's mast, a shed, the gantry's legs within 9 m of
    // the firm dirt get a wall of two pieces between them and the track, at the edge (or just before the thing, when it
    // stands closer than that)
    if (!(tyre_walls::off() || no_break)) {
        int guarded = 0;
        auto guard = [&](glm::vec2 at) {
            race_track::Near n;
            if (!race_track::nearest(*T, at.x, at.y, hw + 10.0f, n)) return;
            const float e = std::abs(n.d) - hw;
            if (e < 0.3f || e > 9.0f) return;
            const float side = n.d > 0.0f ? 1.0f : -1.0f;
            const float d = side * std::max(hw + 0.4f, std::min(hw + kTyreOff, std::abs(n.d) - 0.9f));
            for (float ds : { -1.2f, 1.2f }) {
                glm::vec2 f; const glm::vec2 p = along_at(n.s + ds, d, f);
                if (tyre_walls::near_one(p, 2.3f)) continue;
                tyre_walls::add(p, f, side, [](float x, float z, const void* c) { return (*static_cast<const decltype(ground)*>(c))(x, z); }, &ground, world_.aabbs);
                ++walls;
            }
            ++guarded;
        };
        for (const glm::vec2& gp : guard_pts) guard(gp);
        { glm::vec2 f; const glm::vec2 p = along_at(s_start, 0.0f, f); const glm::vec2 r(-f.y, f.x); guard(p + r * 9.0f); guard(p - r * 9.0f); }
        if (t_log()) log::infof("[track] tyre walls before %d things beside the track", guarded);
    }
    minigame_place();      // (the race's start circle and its pit: places/race_game.cpp)
    size_t tris = 0;
    for (Set* S : { &along, &paddock })
        for (auto& [mat, m] : S->by_mat) { tris += m.idx.size() / 3; world_.meshes.push_back(std::move(m)); }
    log::infof("[track] '%s': %.0f m a lap; along it %d tyre wall pieces, %d corner boards, %d bales, %d marker posts, the gantry; %d props; %zu triangles, %zu colliders, %zu floodlights",
               T->name.c_str(), double(T->length), walls, boards, bales, posts, props, tris, world_.aabbs.size() - cols0, lamp_lights_.size() - lamps0);
    { using W = track_dress::What; auto n = [&](W w) { return dress_n[int(w)]; };
      log::infof("[track] its dressing: %d cones, %d oil drums, %d straw bales, %d hoardings, %d fence panels, %d distance boards, %d flag poles, %d light poles, %d crates, %d pallets (all loose: they break), %d things that stand; %zu half-width ramps",
                 n(W::Cone), n(W::Barrel), n(W::StrawBale), n(W::Hoarding), n(W::Fence), n(W::DistBoard), n(W::FlagPole), n(W::LightPole), n(W::Crate), n(W::Pallet), n(W::Stand), race_track::ramps(*T).size()); }
    if (t_log())
        for (const race_track::Lip& l : race_track::lips(*T)) {
            glm::vec2 f; const glm::vec3 c = race_track::at(*T, l.s, &f);
            log::infof("[track] %s lip at s %.0f: (%.1f, %.2f + %.2f, %.1f), heading (%.2f, %.2f)", l.kind == race_track::Feature::Table ? "tabletop" : "kicker", double(l.s),
                       double(c.x), double(c.y), double(race_track::delta(*T, c.x, c.z)), double(c.z), double(f.x), double(f.y));
        }
    if (t_log())
        for (const race_track::Slot& sl : race_track::grid_slots(*T))
            log::infof("[track] grid slot at (%.1f, %.2f, %.1f), yaw %.3f rad", double(sl.p.x), double(sl.p.y), double(sl.p.z), double(sl.yaw));
}

}  // namespace vibe
