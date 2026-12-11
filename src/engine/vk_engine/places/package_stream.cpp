// THE STREAMED PLACE PACKAGES in the game (2026-12-09; engine/place_package.h format 2 says the manifest,
// engine/package_levels.h the rules of what is drawn when; docs/ARCHITECTURE.md "Places as data").
//
// A place in several detail levels is DATA: its manifest names model files (`stream`), what of them is drawn at
// which distance (`level`, `detail`), its parked cars, its lamps and what the night does to its materials. This
// file is the one loader of all of them - it names no place. (It was the shopping centre's own loader, mall.cpp;
// the centre is assets/places/mall now.)
//
//   pkg_stream_init    at start-up (from place_packages), per package from its sidecar - a few kilobytes: colliders
//                      (into the level's own list: a walker, a car and the server find the place solid at any
//                      distance - COLLISION BEFORE THE PICTURE), lamps, roofs, pads, planting, no-grass boxes, and
//                      which bays have a car
//   pkg_stream_poll    every frame. NOTHING OF THE MODELS IS MADE AT START-UP: each `stream` file is read on a
//                      worker when the eye comes within its `read` distance and given back beyond its `free`.
//                      WHAT IS DRAWN goes by the distance to the plot (pkg_levels::pick_level, slack both ways);
//                      a level whose files are not in yet is stood in for by the nearest coarser one that is. What
//                      is not drawn is not in the ray-tracing structure either.
//   pkg_stream_parts / pkg_stream_lamps_near / pkg_stream_room_lights
//                      drawn and traced; the `light` lamps at night; the `lightin` lamps (day and night, fading)
//   THE PARKED CARS    (`parked`) the game's own car models on the sidecar's bays: copies of a kind's parts
//                      (residential.cpp reads a kind), solid, and standing in the one space of all vehicles
//                      (npc/vehicle_space.h) as parked while their level's file is in; `carboxes`: two boxes each
//                      merged by paint for a coarser level
//
// A group of a model is "<set>.<material>[@<metres>]": the material is the manifest's (`<set>.<material>` first),
// the suffix is LevelMesh::show_m (fine detail, drawn only that near).
// Hooks (each takes ids with commas, or `all`): VIBE_NO_PLACE (engine/place_package.cpp: the package is not there at
// all), VIBE_LOG_PLACE, VIBE_PLACE_LOD=<id>:<n>, VIBE_PLACE_NO_DETAIL, VIBE_PLACE_NO_CARS.
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/jobs.h"
#include "engine/frame_budget.h"
#include "engine/blast_solids.h"
#include "engine/ground_cover.h"
#include "engine/garden.h"
#include "engine/mesh_lod.h"
#include "engine/world_places.h"
#include "engine/place_package.h"
#include "engine/package_levels.h"
#include "engine/place_index.h"
#include "engine/place_frame.h"
#include "engine/place_fetch.h"
#include "engine/place_plots.h"
#include "engine/vk_engine/road_join_fit.h"
#include "engine/log.h"
#include "engine/globe.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/lights.h"      // (light_static_from_mesh: a lit window's, a sign's light at night)
#include "game/level.h"
#include "game/collision.h"
#include "npc/vehicle_space.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

npc::VehicleSpace* vspace_ptr();        // (vehicle_space_world.cpp)
// (residential.cpp: a car kind whole in its own frame - body and wheels, one dressed mesh a material)
int   resi_car_kinds();
float resi_car_half_length(int kind);
void  resi_read_car_parts(int kind, std::vector<std::pair<std::string, game::LevelMesh>>& out);
// (places/residential.cpp, behaviour by a place's id: a bay that is kept free of the package's own parked cars)
bool  place_bay_reserved(const std::string& id, glm::vec3 base, glm::vec3 bay);

namespace {
using place_package::Material;
using place_package::Package;

bool p_log(const Package& p) { return place_package::hook_names(std::getenv("VIBE_LOG_PLACE"), p.id); }               // VIBE_LOG_PLACE=<id>[,<id>..]: those streamed place packages' streaming and every change of what is drawn of them, with part and triangle counts (`all`: every one)
bool p_no_detail(const Package& p) { return place_package::hook_names(std::getenv("VIBE_PLACE_NO_DETAIL"), p.id); }   // VIBE_PLACE_NO_DETAIL=<id>[,<id>..]: those packages' `detail` files (a building's dressing) are never read
bool p_no_cars(const Package& p) { return place_package::hook_names(std::getenv("VIBE_PLACE_NO_CARS"), p.id); }       // VIBE_PLACE_NO_CARS=<id>[,<id>..]: no parked cars in those packages' bays
int  p_plot_force(const Package& p) { return place_package::hook_value(std::getenv("VIBE_PLACE_PLOT_LOD"), p.id, -1); }  // VIBE_PLACE_PLOT_LOD=<id>:<n>[,..]: every plot of that package's designs at level n whatever the distance (0 shell + props, 1 plain, 2 box)
int  p_force(const Package& p) { return place_package::hook_value(std::getenv("VIBE_PLACE_LOD"), p.id, -1); }         // VIBE_PLACE_LOD=<id>:<n>[,..]: that package at its level n whatever the distance (0 = the nearest)

// The parked cars' paints (every package's: a car park is the same mix of colours anywhere).
const glm::vec3 kPaints[] = { { 0.30f, 0.32f, 0.34f }, { 0.62f, 0.63f, 0.64f }, { 0.035f, 0.035f, 0.04f }, { 0.05f, 0.10f, 0.24f }, { 0.36f, 0.04f, 0.035f },
                              { 0.74f, 0.74f, 0.70f }, { 0.07f, 0.16f, 0.12f }, { 0.44f, 0.36f, 0.26f } };

struct PItem {
    game::LevelMesh mesh;
    std::string set, mat;
    int car = -1;
    bool carbox = false;
    const Material* mt = nullptr;
    vibe::MeshLods lods;
    bool has_lods = false;
    // DESIGNS ON PLOTS: a design's part in the design's own frame (design >= 0; role: kShell ..), or a part of the
    // plots' one far model (merged) with what the night does to it (night >= 0: not the material's)
    int design = -1, mirror = 0, role = -1;
    bool merged = false;
    int night = -1;
    glm::vec3 night_v{0.0f};
    std::shared_ptr<void> glass;            // (glass, material -3, of a file of the nearest level: its sheets and panes, found on the reading worker - render/glass.cpp)
};
enum PlotRole : int { kShell = 0, kProps = 1, kPlain = 2, kBox = 3, kRooms = 4, kRoles = 5 };

// A group "<set>.<material>[@<metres>]": its set, its material, its place in the world.
void p_dress(const Package& pk, PItem& it, const std::string& name, glm::vec3 base) {
    const size_t dot = name.find('.');
    it.set = dot == std::string::npos ? std::string() : name.substr(0, dot);
    std::string mat = dot == std::string::npos ? name : name.substr(dot + 1);
    float show = 0.0f;
    const size_t at = mat.find('@'); if (at != std::string::npos) { show = float(std::atof(mat.c_str() + at + 1)); mat.resize(at); }
    else if (it.set.size() > 2 && it.set[0] == 'd' && it.set[1] >= '0' && it.set[1] <= '9') show = float(std::atof(it.set.c_str() + 1));      // (the older spelling: a zone `d<metres>_<name>` is fine detail)
    // A material `sway_<material>` is cloth that moves in the wind (a parasol's hanging edge, a flag): cube.vert sways it
    // by the weight in its uv, so it has no texture - the cloth's colour as paint (a textured material's tint is its
    // texture's multiplier: toned down) - and its uv is left as the model has it.
    const bool sway = mat.rfind("sway_", 0) == 0;
    if (sway) mat = mat.substr(5);
    it.mat = mat;
    static const Material kDefault{ "", -1, glm::vec3(0.5f), glm::vec3(0.0f), 1.0f };
    const Material* mt = pk.material(it.set, mat);
    it.mt = mt;
    if (!mt) mt = &kDefault;
    game::LevelMesh& m = it.mesh;
    m.tex_albedo = m.tex_normal = mt->tex;
    m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
    m.emissive = mt->glow; m.full_emissive = mt->full; m.lit_by_day = mt->by_day;
    // A FAR STAND-IN'S LIGHTS ARE LAMPS (2026-12-10, agent "terr2"; the tour: the service station's canopy panels,
    // far.g_light, glowed white by day from a kilometre). Close by a `glow .. day` panel is lit in the shade of its
    // canopy; from far the canopy's shade is not there and the panel reads as a lamp left on in the sun. In the far
    // set such a material is a lamp: dark by day, lit at night (the manifest's `night lamp 0 1`).
    if (it.set == "far" && mt->full && mt->by_day && mt->night == Material::kNone) {
        m.lit_by_day = false;
        it.night = Material::kLamp; it.night_v = glm::vec3(0.0f, 1.0f, 0.0f);
    }
    if (sway) {
        m.sway = true; m.tex_albedo = m.tex_normal = -1;
        m.tint = m.fallback = mt->tex >= 0 ? glm::min(mt->tint * 0.46f, glm::vec3(0.86f)) : mt->tint;
        if (mt->tex == -33) m.tex_albedo = m.tex_normal = -32;      // (thatch on a course -> its hanging stalks: the pair of finishes of shaders/thatch_finish.glsl)
    }
    if (show <= 0.0f && mt->near_m > 0.0f) show = mt->near_m;      // (the material's `near`: fine detail)
    if (mt->point > 0.0f) m.point_lamp = mt->point;
    m.relief = mt->relief; m.ssdm = mt->ssdm; m.show_m = show;      // (`relief` / `ssdm`: a stone wall's depth - place_package.h Material)
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    const float tile = sway ? 1.0f : mt->tile;
    for (auto& v : m.verts) { v.p += base; v.u /= tile; v.v /= tile; m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}
// FINE DETAIL OVER A WIDE AREA (a material's `near`, a group's `@<m>`; the airfield's fence, the furniture of all its
// rooms): a group wider than 256 m is cut into 128 m tiles, so that a tile far off is left out by its own distance and
// one off screen is culled - a material's one group spans the whole place.
void p_cut_tiles(PItem&& it, std::vector<PItem>& out) {
    const glm::vec3 ext = it.mesh.bmax - it.mesh.bmin;
    if (it.mesh.show_m <= 0.0f || it.mesh.sway || (ext.x <= 256.0f && ext.z <= 256.0f)) { out.push_back(std::move(it)); return; }
    const std::vector<game::LevelVertex> verts = std::move(it.mesh.verts);
    const std::vector<uint32_t> idx = std::move(it.mesh.idx);
    it.mesh.verts.clear(); it.mesh.idx.clear();
    std::map<std::pair<int, int>, PItem> tiles;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const glm::vec3 c = (verts[idx[t]].p + verts[idx[t + 1]].p + verts[idx[t + 2]].p) / 3.0f;
        auto ins = tiles.try_emplace({ int(std::floor(c.x / 128.0f)), int(std::floor(c.z / 128.0f)) }, it);
        game::LevelMesh& m = ins.first->second.mesh;
        for (size_t k = 0; k < 3; ++k) { m.idx.push_back(uint32_t(m.verts.size())); m.verts.push_back(verts[idx[t + k]]); }
    }
    for (auto& kv : tiles) {
        game::LevelMesh& m = kv.second.mesh;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        out.push_back(std::move(kv.second));
    }
}
// The levels of detail on the reading worker (as residential.cpp r_make_lods: not on the frame thread).
void p_make_lods(std::vector<PItem>& items) {
    static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    if (no_lod) return;
    for (PItem& it : items) {
        if (it.mesh.idx.size() < 600 || it.mesh.sway || it.mesh.tex_albedo == -3 || it.mesh.full_emissive) continue;
        if (it.mt && it.mt->nolod) { it.has_lods = true; continue; }      // (no levels handed on: 10 cm strips - a simplifier folds them away at the first level; their own distance cuts them)
        it.lods = vibe::build_mesh_lods_cached(reinterpret_cast<const vibe::Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size());
        it.has_lods = true;
    }
}
// THE PARKED CARS OF A COARSER LEVEL (`carboxes`): every car as two boxes (body, cabin) where it stands, merged by
// paint - nine parts for a whole car park. A car park seen from 300 m is a field of coloured dots, not empty asphalt.
struct CarBox { glm::vec3 pos; float yaw, half_l; int paint; glm::vec3 colour; };
void p_obox(game::LevelMesh& m, glm::vec3 c, glm::vec3 f, glm::vec3 s, float hl, float hw, float y0, float y1) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    auto face = [&](glm::vec3 a, glm::vec3 b, glm::vec3 cc, glm::vec3 d, glm::vec3 n) {
        const uint32_t i0 = uint32_t(m.verts.size());
        for (glm::vec3 p : { a, b, cc, d }) m.verts.push_back({ p, n, 0.0f, 0.0f });
        if (glm::dot(glm::cross(b - a, cc - a), n) < 0.0f) for (uint32_t k : { 0u, 2u, 1u, 0u, 3u, 2u }) m.idx.push_back(i0 + k);
        else for (uint32_t k : { 0u, 1u, 2u, 0u, 2u, 3u }) m.idx.push_back(i0 + k);
    };
    auto P = [&](float a, float b, float y) { return c + f * (a * hl) + s * (b * hw) + up * y; };
    face(P(-1, -1, y1), P(1, -1, y1), P(1, 1, y1), P(-1, 1, y1), up);
    face(P(1, -1, y0), P(1, 1, y0), P(1, 1, y1), P(1, -1, y1), f); face(P(-1, -1, y0), P(-1, 1, y0), P(-1, 1, y1), P(-1, -1, y1), -f);
    face(P(-1, 1, y0), P(1, 1, y0), P(1, 1, y1), P(-1, 1, y1), s); face(P(-1, -1, y0), P(1, -1, y0), P(1, -1, y1), P(-1, -1, y1), -s);
}
void p_car_boxes(const std::vector<CarBox>& cars, std::vector<PItem>& out) {
    if (cars.empty()) return;
    std::vector<PItem> by(9);
    for (const CarBox& c : cars) {
        const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw)), s(-f.z, 0.0f, f.x);
        PItem& B = by[size_t(std::clamp(c.paint, 0, 7))];
        B.mesh.tint = B.mesh.fallback = c.colour;
        p_obox(B.mesh, c.pos, f, s, c.half_l, 0.9f, 0.28f, 0.92f);
        p_obox(by[8].mesh, c.pos - f * (0.12f * c.half_l), f, s, 0.52f * c.half_l, 0.78f, 0.92f, 1.42f);
    }
    by[8].mesh.tint = by[8].mesh.fallback = glm::vec3(0.045f, 0.06f, 0.07f);
    for (PItem& B : by) {
        if (B.mesh.idx.empty()) continue;
        B.carbox = true; B.mat = "carbox";
        B.mesh.tex_albedo = B.mesh.tex_normal = -1; B.mesh.relief = 0.0f;
        for (const auto& v : B.mesh.verts) { B.mesh.bmin = glm::min(B.mesh.bmin, v.p); B.mesh.bmax = glm::max(B.mesh.bmax, v.p); }
        B.has_lods = true;                              // (boxes: no coarser levels)
        out.push_back(std::move(B));
    }
}
// DESIGNS ON PLOTS, read and dressed (a worker): every design in use - and its mirror image where a plot wants it
// (made here: x turned over, and the triangles' winding with it) - as parts in the design's own frame; with the
// models (not the rooms) the ONE FAR MODEL of all plots: each design's box where each of its plots stands, in the
// plot's colours, merged by material, colour and lit window tone.
std::vector<PItem> p_read_designs(const Package* pk, bool rooms, glm::vec3 base) {
    std::vector<PItem> out;
    const place_package::PlotRules& R = pk->plot_rules;
    std::map<std::string, PItem> far_model;
    for (size_t di = 0; di < pk->designs.size(); ++di) {
        const place_package::Design& D = pk->designs[di];
        const std::string& file = rooms ? D.rooms : D.model;
        bool use[2] = { false, false };
        for (const auto& q : pk->plots) if (q.design == int(di)) use[q.mirror ? 1 : 0] = true;
        if ((!use[0] && !use[1]) || file.empty()) continue;
        if (std::string err; pk->sealed() && !place_package::verify_file(*pk, file, &err)) { log::warnf("[packages] %s: refused - %s", pk->id.c_str(), err.c_str()); continue; }
        const std::vector<game::MeshGroup> groups = game::load_mesh_groups(res::resolve(pk->uri(file)).c_str());
        for (int mi = 0; mi < 2; ++mi) {
            if (!use[mi]) continue;
            for (const auto& g : groups) {
                if (g.mesh.idx.empty()) continue;
                PItem it; it.mesh = g.mesh;
                if (mi) {
                    for (auto& v : it.mesh.verts) { v.p.x = -v.p.x; v.n.x = -v.n.x; }
                    for (size_t t = 0; t + 2 < it.mesh.idx.size(); t += 3) std::swap(it.mesh.idx[t + 1], it.mesh.idx[t + 2]);
                }
                p_dress(*pk, it, g.name, glm::vec3(0.0f));
                it.design = int(di); it.mirror = mi;
                it.role = rooms ? kRooms : it.set == R.props ? kProps : it.set == R.plain ? kPlain : it.set == R.box ? kBox : kShell;
                if (it.role == kBox)
                    for (size_t pi = 0; pi < pk->plots.size(); ++pi) {
                        const place_package::Plot& q = pk->plots[pi];
                        if (q.design != int(di) || (q.mirror ? 1 : 0) != mi) continue;
                        const bool win = it.mt && it.mt->night == Material::kPlotWindow;
                        const int group = win ? int(it.mt->night_v.x) : 0;
                        const bool lit = win && plots::window_lit(int(pi), group);
                        const int tone = lit ? plots::window_tone(int(pi), group) : 0;
                        const place_package::Colour* c = pk->colour(q.colours, it.mat);
                        const std::string key = it.mat + (c ? std::string(1, char('0' + c->set)) : std::string()) + (lit ? std::string("*") + char('a' + tone) : std::string());
                        PItem& F = far_model[key];
                        if (F.mat.empty()) {
                            F.mat = it.mat; F.merged = true; F.night = lit ? int(Material::kWindow) : int(Material::kNone);
                            if (lit) F.night_v = plots::window_colour(tone) * it.mt->night_v.y;
                            game::LevelMesh& d = F.mesh; const game::LevelMesh& s = it.mesh;
                            d.tex_albedo = s.tex_albedo; d.tex_normal = s.tex_normal; d.tint = s.tint; d.fallback = s.fallback;
                            d.emissive = s.emissive; d.full_emissive = s.full_emissive; d.lit_by_day = s.lit_by_day; d.relief = s.relief;
                            if (c) { d.tint = c->tint; d.tex_albedo = d.tex_normal = c->tex; d.fallback = c->tex >= 0 ? c->tint * 0.5f : c->tint; }
                        }
                        const uint32_t i0 = uint32_t(F.mesh.verts.size());
                        for (auto v : it.mesh.verts) { v.p = base + q.at + plots::turned(v.p, q.turns); v.n = plots::turned(v.n, q.turns); F.mesh.verts.push_back(v); }
                        for (uint32_t ix : it.mesh.idx) F.mesh.idx.push_back(i0 + ix);
                    }
                out.push_back(std::move(it));
            }
        }
    }
    for (auto& kv : far_model) {
        game::LevelMesh& m = kv.second.mesh;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        out.push_back(std::move(kv.second));
    }
    p_make_lods(out);
    return out;
}
// One file, read and dressed (a worker); `car_kinds`: the car kinds read with it (bits), `boxes`: the parked cars
// for a `carboxes` level; `joins`: its paving fitted at the road joins it reaches (the ground as drawn: sea level, octaves).
std::vector<PItem> p_read(const Package* pk, std::string file, std::string path, glm::vec3 base, unsigned car_kinds, std::vector<CarBox> boxes, bool joins, float water_level, int octaves, bool glass) {
    std::vector<PItem> out;
    // (a sealed package's model is checked here, by the worker that reads it - not at start-up: place_package.h verify_file)
    if (std::string err; pk->sealed() && !place_package::verify_file(*pk, file, &err)) { log::warnf("[packages] %s: refused - %s", pk->id.c_str(), err.c_str()); return out; }
    for (auto& g : game::load_mesh_groups(path.c_str())) {
        if (g.mesh.idx.empty()) continue;
        PItem it; it.mesh = std::move(g.mesh);
        // KEPT FROM THE PACKAGE'S OWN BASE, from the file to the GPU (2026-12-10): the model is never moved to where it
        // stands - a float 200 km out holds 1.6 cm, and a corner moved there and back had lost that. Only the road joins
        // are fitted where the model stands (home coordinates: roads are near home), and taken back.
        p_dress(*pk, it, g.name, glm::vec3(0.0f));
        if (joins) {
            for (auto& v : it.mesh.verts) v.p += base;
            road_joins::fit_mesh(it.mesh, water_level, octaves);
            it.mesh.bmin = glm::vec3(1e9f); it.mesh.bmax = glm::vec3(-1e9f);
            for (auto& v : it.mesh.verts) { v.p -= base; it.mesh.bmin = glm::min(it.mesh.bmin, v.p); it.mesh.bmax = glm::max(it.mesh.bmax, v.p); }
        }
        p_cut_tiles(std::move(it), out);
    }
    if (out.empty()) return out;
    for (int k = 0; k < resi_car_kinds(); ++k) {
        if (!(car_kinds & (1u << k))) continue;
        std::vector<std::pair<std::string, game::LevelMesh>> parts;
        resi_read_car_parts(k, parts);
        for (auto& p : parts) { PItem it; it.car = k; it.mat = p.first; it.mesh = std::move(p.second); out.push_back(std::move(it)); }
    }
    // BREAKABLE GLASS (render/glass.cpp): a glass group of a file the nearest level draws - its sheets, the bars the
    // file's other triangles lay over them, its panes - found here, on the worker, as glass_adopt finds a level part's
    if (glass)
        for (PItem& g : out) {
            if (g.mesh.tex_albedo != -3 || g.mesh.idx.empty() || g.car >= 0) continue;
            const glm::vec3 lo = g.mesh.bmin - glm::vec3(0.3f), hi = g.mesh.bmax + glm::vec3(0.3f);
            std::vector<glm::vec3> near_tris;
            for (const PItem& o : out) {
                if (&o == &g || o.mesh.tex_albedo == -3 || o.car >= 0 || o.mesh.idx.empty()) continue;
                if (o.mesh.bmax.x < lo.x || o.mesh.bmin.x > hi.x || o.mesh.bmax.y < lo.y || o.mesh.bmin.y > hi.y || o.mesh.bmax.z < lo.z || o.mesh.bmin.z > hi.z) continue;
                for (size_t t = 0; t + 2 < o.mesh.idx.size(); t += 3) {
                    const glm::vec3 a = o.mesh.verts[o.mesh.idx[t]].p, b = o.mesh.verts[o.mesh.idx[t + 1]].p, c = o.mesh.verts[o.mesh.idx[t + 2]].p;
                    if (std::max({ a.x, b.x, c.x }) < lo.x || std::min({ a.x, b.x, c.x }) > hi.x || std::max({ a.z, b.z, c.z }) < lo.z || std::min({ a.z, b.z, c.z }) > hi.z ||
                        std::max({ a.y, b.y, c.y }) < lo.y || std::min({ a.y, b.y, c.y }) > hi.y) continue;
                    near_tris.insert(near_tris.end(), { a, b, c });
                }
            }
            g.glass = VulkanEngine::glass_prep_package(g.mesh, std::move(near_tris));
        }
    // (what is drawn is placed by its part's transform - the package's frame in the chart the engine is in: "Places in any chart")
    p_make_lods(out);
    p_car_boxes(boxes, out);
    return out;
}
}  // namespace

namespace {
// A package's sidecars as numbers in the world (p_side_read makes it on a worker; pkg_side_apply hands it to the engine).
struct SideData {
    const Package* pk = nullptr;
    bool col_ok = false;
    // (a package of a remote - engine/place_fetch.h: whether its fetch failed and why; what of it is here; which of its
    //  streams' files are here)
    bool fetch_failed = false;
    int  fetch_why = 0, have = 2;
    std::vector<uint8_t> here;
    size_t boxes = 0;
    std::vector<collision::AABB> cols;
    std::vector<uint32_t> see;                          // (which of cols are see-through: the sidecar's `box .. see` - a fence's mesh; sight passes, nothing else)
    std::vector<glm::vec3> lamps;
    std::vector<glm::vec4> room_lights;
    std::vector<int> room_light_plot;
    std::vector<glm::vec4> room_spots, room_cones;
    struct Zone { std::string set; glm::vec3 lo, hi; float show; };
    std::vector<Zone> zones;
    struct Roof { glm::vec2 lo, hi; float top, clear; };
    std::vector<Roof> roofs;
    struct Pad { float x0, z0, x1, z1, h0, h1; };
    std::vector<Pad> pads;
    std::vector<glm::vec4> cuts, mown;
    struct Bed { glm::vec3 a, b; float w; };
    std::vector<Bed> beds;
    std::vector<std::string> garden;        // planter / pot / plant lines, in the package's frame
    std::vector<cover::Strip> decks;
    struct Bay { glm::vec3 pos; float yaw, toward; };
    std::vector<Bay> bays;                  // the sidecar's, then each plot's `park`
    struct Plot { plots::Placement pl; glm::vec3 lo{0.0f}, hi{0.0f}, rlo{0.0f}, rhi{0.0f}; };
    std::vector<Plot> plots;
};
}  // namespace

struct VulkanEngine::PackageStreamState {
    enum Stage { Out, Reading, Building, In };
    // mask: bit i = drawn at level i; bit 8 + j = drawn with detail j; bit 16 = the plots' one far model (a level's `merged`)
    struct Part { CastleMeshGpu g; uint32_t mask; int car; bool paint; int glow; glm::vec3 own, night_v; int design = -1, mirror = 0, role = -1; std::string mat; int zone = -1; glm::vec3 lmin{0.0f}, lmax{0.0f}; };
    // A ZONE of the sidecar: the groups of that set are drawn only within `show` of its box (out 15 % beyond).
    struct Zone { std::string set; glm::vec3 lo{0.0f}, hi{0.0f}; float show = 60.0f; bool on = false; };
    // DESIGNS ON PLOTS. A plot's copy of a part of its design: the design's buffers, its own matrix, colours and
    // night. The records are KEPT while the designs are in (made when they arrive, not each frame: a record made
    // again would start its cross-fade again), and only what is drawn of a plot is handed to the frame.
    struct Inst { CastleMeshGpu g; int night = 0; glm::vec3 own{0.0f}, night_v{0.0f}; glm::mat4 lx{1.0f}; glm::vec3 lmin{0.0f}, lmax{0.0f}; };      // (lx, lmin / lmax: in the package's own frame)
    struct PlotSt {
        plots::Placement pl;
        glm::vec3 lo{0.0f}, hi{0.0f}, rlo{0.0f}, rhi{0.0f};      // its box in the world (its level goes by the distance to it), and its building's under its roofs (its rooms)
        int level = -1; bool props = false, rooms = false;
        uint32_t first[kRoles] = {}, count[kRoles] = {};          // per role: its run in insts (kRooms: in room_insts)
    };
    struct Stream {
        std::string path;
        Stage stage = Out;
        std::future<std::vector<PItem>> job;
        std::vector<PItem> items;
        size_t next = 0;
        std::vector<Part> parts, building;
        size_t tris = 0;
        bool warned = false, blast = false;         // (blast: it put triangles into the bombs' solids - taken out with it)
        bool here = true;                           // (its file is on this machine; a remote package's near files come when they are wanted: place_fetch.h step 2)
        std::vector<std::pair<size_t, std::shared_ptr<void>>> glass_wait;      // (building: its glass parts, taken when the file is in)
        std::vector<const CastleMeshGpu*> glass;    // (in: its parts that are breakable glass - render/glass.cpp)
        double t_asked = 0.0;
    };
    struct Car { glm::vec3 pos; float yaw; int kind; glm::vec3 paint; glm::vec3 lo, hi; bool on; uint32_t first, count; int paint_i; };
    enum Side : int { kSideOut = 0, kSideReading = 1, kSideIn = 2, kSideFailed = 3 };
    struct Pkg {
        const Package* p = nullptr;                     // its manifest: there once its sidecar is in (side == kSideIn)
        std::string id;
        // ITS SIDECAR: read when the eye first comes within the package's reach (a worker), or at start-up for the ones
        // within reach of where the game begins. Until it is in, nothing of the package is stepped.
        int side = kSideOut;
        std::future<SideData> side_job;
        glm::vec4 plot_box{0.0f};                       // its plot in the world (the record's `box plot`, else the place's outline)
        glm::vec3 base{0.0f};
        bool col_ok = false, log = false, no_detail = false;
        int force = -1;
        bool arrived = false;                           // (it came while the game runs: pkg_arrive_poll - its doors are hung when its sidecar is in)
        std::vector<glm::vec4> boxes;                   // the manifest's boxes in the world: x0, z0, x1, z1 ([0] the plot)
        std::vector<glm::vec3> lamps;                   // `light`: night
        std::vector<glm::vec4> room_lights;             // `lightin` (position, strength)
        std::vector<int> room_light_plot;               // ... and whose it is (-1: the package's own)
        std::vector<glm::vec4> room_spots;              // ... its spot's axis (xyz) and cos of its outer cone (w; < -1: all round) - place_package.h RoomLamp
        std::vector<float> room_cone_in;                // ... and cos of its inner cone
        std::vector<Zone> zones;                        // the sidecar's `zone` lines
        std::vector<collision::AABB> cols;              // its colliders (a copy of what it put into the level's list: place_colliders)
        // WHAT ELSE ITS SIDECAR HOLDS, in its own terms (home coordinates near its base): carried into the chart the engine
        // is in by pkg_lists_sync - the engine's lists of roofs, pads, grass cuts, lawns, beds and walks are the CHART's.
        std::vector<SideData::Roof> roofs;
        std::vector<SideData::Pad> pads;
        std::vector<glm::vec4> cuts, mown;
        std::vector<SideData::Bed> beds;
        std::vector<cover::Strip> decks;
        bool far_garden = false;                        // (its planting stands in the streamed woods' cells: wv_plants_set)
        int slot = 0;
        std::vector<PlotSt> plots;
        std::vector<Inst> insts, room_insts;
        int plots_stream = -1, rooms_stream = -1, plot_force = -1;
        std::vector<Car> cars;
        std::vector<CastleMeshGpu> car_insts;           // the parked cars' copies of their kind's parts (own nothing)
        bool cars_in_space = false;
        uint32_t car_key = 0;
        size_t bays = 0;
        std::vector<Stream> streams;
        int  level = -1, drawn = -1;                    // the level the distance asks for; the one drawn (-1: nothing is in)
        uint32_t details_on = 0;
        float night = -1.0f;
        std::vector<const CastleMeshGpu*> now;          // what is drawn of it (made again when something changed)
        // ITS FRAME IN THE CHART THE ENGINE IS IN (2026-12-10): X takes a point of its model - kept from `base` - into the
        // chart; Xi the chart back into the package's frame. In home's chart X is a translation by `base` (as before);
        // elsewhere the package's base is carried over the planet (globe::to_planet / to_chart) and its axes turned into
        // the chart's. Made again when the chart changes (`serial`).
        glm::mat4 X{1.0f}, Xi{1.0f};
        std::string root;                               // its folder (a remote's: in the cache, filled in on demand)
        bool remote = false, fetching = false;
        int  version = 0, have = 2;                     // (the record's version; what of its folder is here: place_fetch::Have)
        std::vector<std::string> far_files;             // (the index's: its stand-in's files)
        place_fetch::Retry retry;                       // (a fetch that failed is tried again, with a back-off)
        std::future<int> rest_job;                      // (step 2: the rest of its files - 0, or why it failed)
        bool want_rest = false;
        uint32_t serial = ~0u;
        glm::vec3 to_home(glm::vec3 c) const { return base + glm::vec3(Xi * glm::vec4(c, 1.0f)); }      // a chart point, in home coordinates near the package
        glm::vec3 to_chart(glm::vec3 h) const { return glm::vec3(X * glm::vec4(h - base, 1.0f)); }      // ... and back
    };
    std::vector<Pkg> pkgs;
    // THE PACKAGES' COLLIDERS, of those whose sidecars are in: one list for everything that asks what is solid
    // (pkg_colliders); `cols_gen` counts its changes, `phys_gen` the one the physics' static cells were made from.
    std::vector<collision::AABB> cols;
    std::vector<uint8_t> cols_glass;
    std::vector<uint32_t> cols_see;                     // (the see-through ones among cols: pkg_see_through - sight passes them, armed.h line_seen)
    std::vector<uint32_t> cols_owner;                   // (each collider's slot: the chart's copy is carried by its package's frame)
    std::vector<collision::AABB> cols_chart;            // (the colliders in a chart that is not home's: made when the chart or the set changed)
    uint64_t chart_gen = 0;                    // (1: a glass sheet's box - not in the physics' group: bolts fly through glass)
    uint64_t cols_gen = 1, phys_gen = 0;
    // THE SIDECARS' LISTS IN THE CHART (pkg_lists_sync): which packages' sidecars are in, where this loader's block lies in
    // each of the engine's lists (roofs, pads, grass cuts, lawns), home's own entries set aside while the engine is in
    // another chart, and a count of every change (pkg_lists_gen: who keeps something made from the lists asks it).
    std::vector<uint32_t> side_in;
    size_t blk_at[4] = {}, blk_n[4] = {};
    std::vector<Shelter> keep_roofs;
    std::vector<DrivePad> keep_pads;
    std::vector<glm::vec4> keep_cuts, keep_mown;
    bool away = false, lists_dirty = true, far_decks = false;
    uint32_t lists_serial = ~0u;
    uint64_t lists_gen = 1;
    bool started = false;                               // (start-up is over: a sidecar applied from now on came late)
    bool first_set = false;                             // (the first active set at the player's own place has been read at once)
    // WHICH OF THEM ARE POLLED: the ones the index (engine/place_index.h: by sector) says are within reach of the
    // eye - asked again when the eye has moved kStride. Everything a frame costs goes over `active`, never `pkgs`.
    place_index::Index index;
    std::vector<uint32_t> active, was_active;           // slots of pkgs
    glm::vec3 asked_at{1e9f};
    uint32_t asked_serial = ~0u;
    int fetching = 0;                                   // (remote packages being fetched now: place_fetch.h)
    struct Arrival;                                     // (a package that arrives while the game runs: pkg_arrive_poll)
    std::vector<std::string> arriving;
    std::future<std::unique_ptr<Arrival>> arrival;
    Package ghost;                                      // (VIBE_BENCH_PLACES: the made-up packages' one manifest)
    bool cost_log = false;
    double cost_ns = 0.0; int cost_frames = 0; size_t cost_active = 0;
    uint32_t next_car_key = 0x810000u;                  // (Shoreside's are from 0x800000)
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;

    // A part placed: its transform and its bounds in the chart (lmin / lmax: its box in the package's own frame, carried by `box_xf`).
    static void place_part(CastleMeshGpu& g, const glm::mat4& xf, const glm::mat4& box_xf, glm::vec3 lmin, glm::vec3 lmax) {
        g.xf = xf; g.xf_prev = xf;
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 p = glm::vec3(box_xf * glm::vec4((k & 1) ? lmax.x : lmin.x, (k & 2) ? lmax.y : lmin.y, (k & 4) ? lmax.z : lmin.z, 1.0f));
            lo = glm::min(lo, p); hi = glm::max(hi, p);
        }
        g.bmin = lo; g.bmax = hi;
    }
    static void place_car(CastleMeshGpu& g, const Pkg& P, const Car& c) {
        place_part(g, P.X * glm::rotate(glm::translate(glm::mat4(1.0f), c.pos - P.base), -c.yaw, glm::vec3(0.0f, 1.0f, 0.0f)), P.X, c.lo - P.base, c.hi - P.base);
    }
    // ITS FRAME IN THE CHART (2026-12-10): made when the chart changed, and every part, plot copy and parked car placed
    // again by it - a matrix each, no file read, no buffer touched.
    static void frame(Pkg& P) {
        const globe::Chart& c = globe::current();
        P.serial = globe::chart_serial();
        P.X = c.home ? glm::translate(glm::mat4(1.0f), P.base) : glm::mat4(place_frame::to_chart(c, glm::dvec3(P.base)));      // (engine/place_frame.h)
        P.Xi = glm::inverse(P.X);
        for (auto& T : P.streams)
            for (auto* v : { &T.parts, &T.building }) for (auto& p : *v) if (p.design < 0 && p.car < 0) place_part(p.g, P.X, P.X, p.lmin, p.lmax);
        for (auto* v : { &P.insts, &P.room_insts }) for (auto& I : *v) place_part(I.g, P.X * I.lx, P.X, I.lmin, I.lmax);
        for (const auto& c2 : P.cars) for (uint32_t i = 0; i < c2.count && c2.first + i < P.car_insts.size(); ++i) place_car(P.car_insts[c2.first + i], P, c2);
    }
    static float box_distance(const Pkg& P, int box, glm::vec3 eye) {
        const glm::vec4 b = P.boxes[size_t(box)];
        const float d = pkg_levels::rect_distance(eye.x, eye.z, b.x, b.y, b.z, b.w);
        const place_package::Box& B = P.p->boxes[size_t(box)];
        return B.has_top ? glm::length(glm::vec2(d, std::max(eye.y - (P.base.y + B.top), 0.0f))) : d;
    }
};

// A PACKAGE'S SIDECARS, READ AND PARSED (a worker, or start-up for the packages within reach of where the game begins):
// its manifest opened if it was not (place_package::open), every line of its sidecars - and of its designs', carried to
// each plot - as numbers in the world. Nothing of the engine is touched here; pkg_side_apply hands it over.
namespace {
SideData p_side_read(const std::string& id, glm::vec3 b, bool remote = false) {
    SideData D;
    const Package* pkp = place_package::open(id);
    if (!pkp || !pkp->streamed()) return D;
    const Package& pk = *pkp;
    D.pk = pkp;
    if (remote) {      // (which of its model files are here: the stand-in only, until the rest is wanted)
        std::error_code ec;
        const auto there = [&](const std::string& f) { return f.empty() || std::filesystem::is_regular_file(std::filesystem::u8path(pk.root + "/" + f), ec); };
        for (const place_package::Stream& s : pk.streams) {
            bool h = true;
            if (s.kind == place_package::Stream::kFile) h = there(s.file);
            else for (const place_package::Design& d : pk.designs) h = h && there(s.kind == place_package::Stream::kDesigns ? d.model : d.rooms);
            D.here.push_back(h ? 1 : 0);
        }
    }
    for (const std::string& c : pk.cols) {
        const res::Blob blob = res::read(pk.uri(c));
        if (!blob.ok) { log::warnf("[packages] %s: %s", pk.id.c_str(), blob.error.c_str()); continue; }
        D.col_ok = true;
        const std::string_view t = blob.text();
        size_t a = 0;
        while (a < t.size()) {
            size_t e = t.find('\n', a);
            if (e == std::string_view::npos) e = t.size();
            const std::string ln(t.substr(a, e - a));
            a = e + 1;
            const char* line = ln.c_str();
            glm::vec3 p, q; float h0 = 0.0f, h1 = 0.0f, yaw = 0.0f, toward = 0.0f, clear = 0.0f; char zn[48] = {};
            if (std::sscanf(line, "zone %47s %f %f %f %f %f %f %f", zn, &p.x, &p.y, &p.z, &q.x, &q.y, &q.z, &h0) == 8) D.zones.push_back({ zn, b + glm::min(p, q), b + glm::max(p, q), h0 });
            else if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) { if (std::strstr(line, " see")) D.see.push_back(uint32_t(D.cols.size())); D.cols.push_back({ b + glm::min(p, q), b + glm::max(p, q) }); ++D.boxes; }
            else if (place_package::RoomLamp rl; !std::strncmp(line, "lightin ", 8) && place_package::parse_lightin(line, rl)) { D.room_lights.push_back(glm::vec4(b + rl.pos, rl.strength)); D.room_light_plot.push_back(-1); D.room_spots.push_back(glm::vec4(rl.dir, rl.cos_outer)); D.room_cones.push_back(glm::vec4(rl.cos_inner)); }
            else if (std::sscanf(line, "mown %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) D.mown.push_back(glm::vec4(b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z));      // (short grass: a lawn, a green - veg_stream.cpp)
            else if (std::sscanf(line, "bed %f %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z, &h0) == 7) D.beds.push_back({ b + p, b + q, h0 });      // (where a player lies down: player/sleep.cpp)
            else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) { if (!pk.lamps_code) D.lamps.push_back(b + p); }      // (`lamps code`: the place's own code lights them - the beach's lamps are small lights of their kinds)
            else if (std::sscanf(line, "shelter %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &clear) >= 5) { D.roofs.push_back({ glm::vec2(b.x + p.x, b.z + p.z), glm::vec2(b.x + q.x, b.z + q.z), b.y + h0, clear }); }
            else if (std::sscanf(line, "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) {
                D.pads.push_back({ b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z, b.y + h0, b.y + h1 });
                paved_colliders(D.cols, b, p.x, p.z, q.x, q.z, h0, h1, -0.7f);      // (the paving is solid: rocket.cpp paved_colliders)
            }
            else if (std::sscanf(line, "nograss %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) { D.cuts.push_back(glm::vec4(b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z)); }
            else if (std::sscanf(line, "bay %f %f %f %f %f", &p.x, &p.y, &p.z, &yaw, &toward) == 5) D.bays.push_back({ b + p, yaw, toward });
            else if (!std::strncmp(line, "planter ", 8) || !std::strncmp(line, "pot ", 4) || !std::strncmp(line, "plant ", 6)) D.garden.push_back(ln);        // (trees in islands, planters: handed to garden_world.cpp when it is applied)
            else if (cover::Strip st; cover::parse_line(line, b, st)) D.decks.push_back(st);
        }
    }
    // DESIGNS ON PLOTS: every plot, and carried to it by its quarter turns everything of its design's sidecar -
    // colliders, lamps, roofs, pads, grass cuts, lawns, planting, beds, the bay on its drive (engine/place_plots.h).
    std::vector<std::string> design_cols(pk.designs.size());
    for (size_t di = 0; di < pk.designs.size() && !pk.plots.empty(); ++di) {
        if (pk.designs[di].col.empty()) continue;
        const res::Blob blob = res::read(pk.uri(pk.designs[di].col));
        if (!blob.ok) { log::warnf("[packages] %s: %s", pk.id.c_str(), blob.error.c_str()); continue; }
        design_cols[di] = std::string(blob.text());
    }
    for (size_t pi = 0; pi < pk.plots.size(); ++pi) {
        const place_package::Plot& pp = pk.plots[pi];
        SideData::Plot Q;
        Q.pl = { pp.at, pp.turns, pp.mirror };
        const plots::Placement& L = Q.pl;
        glm::vec3 lo(1e9f), hi(-1e9f), rlo(1e9f), rhi(-1e9f);
        const std::string& t = design_cols[size_t(pp.design)];
        size_t a = 0;
        while (a < t.size()) {
            size_t e = t.find('\n', a);
            if (e == std::string::npos) e = t.size();
            const std::string ln = t.substr(a, e - a);
            a = e + 1;
            const char* line = ln.c_str();
            glm::vec3 p, q, s0, s1; float h0 = 0.0f, h1 = 0.0f, k = 0.0f, clear = 0.0f; char kind[24] = {}, where[8] = {}, what[16] = {};
            if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) {
                plots::box_to_site(L, p, q, s0, s1);
                D.cols.push_back({ b + s0, b + s1 }); ++D.boxes;
                lo = glm::min(lo, b + s0); hi = glm::max(hi, b + s1);
            }
            else if (place_package::RoomLamp rl; !std::strncmp(line, "lightin ", 8) && place_package::parse_lightin(line, rl)) {
                D.room_lights.push_back(glm::vec4(b + plots::to_site(L, rl.pos), rl.strength)); D.room_light_plot.push_back(int(pi));
                const glm::vec3 sd = plots::to_site(L, rl.pos + rl.dir) - plots::to_site(L, rl.pos);      // (the axis turned with the plot)
                D.room_spots.push_back(glm::vec4(rl.spot() ? glm::normalize(sd) : rl.dir, rl.cos_outer)); D.room_cones.push_back(glm::vec4(rl.cos_inner));
            }
            else if (std::sscanf(line, "bed %f %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z, &k) == 7) D.beds.push_back({ b + plots::to_site(L, p), b + plots::to_site(L, q), k });
            else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) { if (!pk.lamps_code) D.lamps.push_back(b + plots::to_site(L, p)); }
            else if (std::sscanf(line, "shelter %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &clear) >= 5) {
                p.y = q.y = 0.0f; plots::box_to_site(L, p, q, s0, s1);
                D.roofs.push_back({ glm::vec2(b.x + s0.x, b.z + s0.z), glm::vec2(b.x + s1.x, b.z + s1.z), b.y + h0, clear });
                rlo = glm::min(rlo, b + glm::vec3(s0.x, 0.0f, s0.z)); rhi = glm::max(rhi, b + glm::vec3(s1.x, h0, s1.z));
            }
            else if (std::sscanf(line, "nograss %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) {
                p.y = q.y = 0.0f; plots::box_to_site(L, p, q, s0, s1);
                D.cuts.push_back(glm::vec4(b.x + s0.x, b.z + s0.z, b.x + s1.x, b.z + s1.z));
            }
            else if (std::sscanf(line, "mown %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) {
                p.y = q.y = 0.0f; plots::box_to_site(L, p, q, s0, s1);
                D.mown.push_back(glm::vec4(b.x + s0.x, b.z + s0.z, b.x + s1.x, b.z + s1.z));
            }
            else if (std::sscanf(line, "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) {
                p.y = q.y = 0.0f; plots::box_to_site(L, p, q, s0, s1);
                const float h = std::max(h0, h1) + pp.at.y;           // (a design's pads are level: a quarter turn keeps them so)
                D.pads.push_back({ b.x + s0.x, b.z + s0.z, b.x + s1.x, b.z + s1.z, b.y + h, b.y + h });
                paved_colliders(D.cols, b, s0.x, s0.z, s1.x, s1.z, h, h, -0.7f);
            }
            else if (std::sscanf(line, "park %f %f %f", &p.x, &p.y, &p.z) == 3) {
                const glm::vec3 f = -plots::front(L);                 // (a car on the drive stands nose to the building: away from the street)
                D.bays.push_back({ b + plots::to_site(L, p), std::atan2(f.x, -f.z), 1.0f });
            }
            // the garden: its lines carried to the package's frame, then read as any sidecar's (garden_world.cpp)
            else if (std::sscanf(line, "planter %f %f %f %f %f %7s %15s", &p.x, &p.z, &q.x, &q.z, &k, where, what) >= 6) {
                p.y = q.y = 0.0f; plots::box_to_site(L, p, q, s0, s1);
                char buf[200]; std::snprintf(buf, sizeof(buf), "planter %.3f %.3f %.3f %.3f %.3f %s %s", double(s0.x), double(s0.z), double(s1.x), double(s1.z), double(k), where, what);
                D.garden.push_back(buf);
            }
            else if (std::sscanf(line, "pot %23s %f %f %f %f %7s", kind, &p.x, &p.y, &p.z, &k, where) == 6 || std::sscanf(line, "plant %23s %f %f %f %f %7s", kind, &p.x, &p.y, &p.z, &k, where) == 6) {
                s0 = plots::to_site(L, p);
                char buf[200]; std::snprintf(buf, sizeof(buf), "%s %s %.3f %.3f %.3f %.3f %s", line[1] == 'o' ? "pot" : "plant", kind, double(s0.x), double(s0.y), double(s0.z), double(k), where);
                D.garden.push_back(buf);
            }
        }
        if (lo.x > hi.x) { lo = b + pp.at - glm::vec3(9.0f); hi = b + pp.at + glm::vec3(9.0f); }
        if (rlo.x > rhi.x) { rlo = lo; rhi = hi; }
        Q.lo = lo; Q.hi = hi; Q.rlo = rlo; Q.rhi = rhi;
        D.plots.push_back(Q);
    }
    return D;
}
}  // namespace

// A slot for a package of this run (its record: place_package.h): where it stands and its plot, from the level's
// registry - nothing of its folder is read. False: it has no place to stand on.
bool VulkanEngine::pkg_slot_add(const void* record) {
    PackageStreamState& S = *pkgs_;
    const place_package::Record& r = *static_cast<const place_package::Record*>(record);
    const places::Place* pl = places::home().find(r.id);
    if (!pl || !pl->has_at || (!r.has_box && pl->shape != places::Shape::Rect && pl->shape != places::Shape::Disc)) {
        log::warnf("[packages] %s: no place `%s` with an `at` and a rect or disc outline (or a `box plot` in the manifest) - not placed", r.id.c_str(), r.id.c_str());
        return false;
    }
    PackageStreamState::Pkg P;
    P.id = r.id; P.base = pl->at; P.slot = int(S.pkgs.size());
    if (pl->at_stored) P.base.y = sample_terrain_height(P.base.x, P.base.z);      // (`at <x> stored <z>`: it stands on the level's stored heights - the home tile's; world_places.h)
    PackageStreamState::frame(P);
    P.root = r.root; P.remote = place_fetch::remote_package(r.root);
    P.version = r.version; if (P.remote) P.far_files = r.far_files;
    P.force = place_package::hook_value(std::getenv("VIBE_PLACE_LOD"), r.id, -1);
    const glm::vec3 b = P.base;
    P.plot_box = r.has_box ? glm::vec4(b.x + r.box.x, b.z + r.box.y, b.x + r.box.z, b.z + r.box.w)
               : pl->shape == places::Shape::Rect ? pl->a : glm::vec4(pl->a.x - pl->a.z, pl->a.y - pl->a.z, pl->a.x + pl->a.z, pl->a.y + pl->a.z);
    P.boxes.push_back(P.plot_box);
    S.index.add({ r.id, P.plot_box, r.reach, P.slot });
    S.pkgs.push_back(std::move(P));
    return true;
}

// What p_side_read made, handed to the engine (the frame thread): the package's colliders into the packages' own set,
// its roofs, pads, grass cuts, lawns, beds, planting and walks into the lists every package's go into, which bays have a
// car. `side`: a SideData. A package whose sidecars arrive after start-up asks for a replant when it has planting.
void VulkanEngine::pkg_side_apply(uint32_t slot, void* side) {
    PackageStreamState& S = *pkgs_;
    PackageStreamState::Pkg& P = S.pkgs[slot];
    SideData& D = *static_cast<SideData*>(side);
    if (!D.pk) { P.side = PackageStreamState::kSideFailed; return; }
    const Package& pk = *D.pk;
    P.p = D.pk;
    P.log = p_log(pk); P.no_detail = p_no_detail(pk);
    if (P.force >= int(pk.levels.size())) P.force = int(pk.levels.size()) - 1;
    const glm::vec3 b = P.base;
    P.boxes.clear();
    for (const place_package::Box& B : pk.boxes) P.boxes.push_back(glm::vec4(b.x + B.x0, b.z + B.z0, b.x + B.x1, b.z + B.z1));
    P.boxes[0] = P.plot_box;
    P.streams.clear();
    P.streams.resize(pk.streams.size());
    for (size_t i = 0; i < pk.streams.size(); ++i) {
        const int kind = pk.streams[i].kind;
        P.streams[i].path = kind == place_package::Stream::kFile ? res::resolve(pk.uri(pk.streams[i].file)) : std::string("(the designs)");
        if (kind == place_package::Stream::kDesigns) P.plots_stream = int(i);
        if (kind == place_package::Stream::kDesignRooms) P.rooms_stream = int(i);
    }
    P.have = D.have;
    for (size_t i = 0; i < P.streams.size() && i < D.here.size(); ++i) P.streams[i].here = D.here[i] != 0;      // (a remote's package: its stand-in is here, the rest comes when wanted)
    P.plot_force = p_plot_force(pk);
    P.col_ok = D.col_ok;
    P.lamps = std::move(D.lamps); P.room_lights = std::move(D.room_lights); P.room_light_plot = std::move(D.room_light_plot);
    P.room_spots = std::move(D.room_spots); for (const glm::vec4& c : D.room_cones) P.room_cone_in.push_back(c.x);
    for (const SideData::Zone& z : D.zones) P.zones.push_back({ z.set, z.lo, z.hi, z.show, false });
    for (const SideData::Plot& q : D.plots) { PackageStreamState::PlotSt Q; Q.pl = q.pl; Q.lo = q.lo; Q.hi = q.hi; Q.rlo = q.rlo; Q.rhi = q.rhi; P.plots.push_back(Q); }
    // ITS ROOFS, PADS, GRASS CUTS, LAWNS, BEDS AND WALKS are kept here in its own terms and go into the engine's lists
    // through pkg_lists_sync - carried into the chart the engine is in (2026-12-10: a package far out has them too).
    P.roofs = D.roofs; P.pads = D.pads; P.cuts = D.cuts; P.mown = D.mown; P.beds = D.beds; P.decks = D.decks;
    S.side_in.push_back(slot);
    S.lists_dirty = true;
    // ITS PLANTING. Near home (where home's chart is the ground's: globe::kHomeNear) it is home's vegetation, planted with
    // it (garden_world.cpp). FURTHER OUT it stands in the streamed woods' cells, which are pieces of the planet and are
    // drawn from every chart (veg_stream.cpp wv_plants_set) - home's planting is drawn in home's chart only.
    int plants = 0;
    P.far_garden = glm::length(glm::dvec2(b.x, b.z)) > globe::kHomeNear;
    if (P.far_garden) {
        std::vector<garden::Spot> spots;
        for (const std::string& g : D.garden) if (g[0] == 'p' && garden::parse_line(g.c_str(), b, spots)) ++plants;
        if (!spots.empty()) wv_plants_set(pk.id, spots);
    } else {
        for (const std::string& g : D.garden) if (garden_line(g.c_str(), b)) ++plants;     // (trees in islands, planters: garden_world.cpp)
        if (plants > 0 && S.started) veg_replant_request_ = true;      // (planting that arrives late stands after the next replant: veg_zones.cpp)
    }
    if (!D.decks.empty()) cover::home().set(pk.id, D.decks);          // (in home coordinates: what home's chart asks; another chart's copy is pkg_lists_sync's)
    // A bay (the sidecar's `bay`, a design's `park` on each of its plots): has it a car, and which.
    const bool no_cars = !pk.parked.on || p_no_cars(pk);
    for (const SideData::Bay& bay : D.bays) {
        const int i = int(P.bays++);
        if (no_cars || !pkg_levels::bay_taken(i, bay.toward, pk.parked.take_far, pk.parked.take_near)) continue;
        if (place_bay_reserved(pk.id, b, bay.pos)) continue;      // (behaviour by the place's id: bays somebody else parks in)
        const pkg_levels::BayCar bc = pkg_levels::bay_car(i, resi_car_kinds(), int(std::size(kPaints)));
        PackageStreamState::Car c{};
        c.pos = bay.pos; c.yaw = bay.yaw + (bc.backed ? 3.14159265f : 0.0f);
        c.kind = bc.kind; c.paint_i = bc.paint; c.paint = kPaints[bc.paint];
        const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
        const glm::vec3 half = glm::abs(f) * resi_car_half_length(c.kind) + glm::abs(glm::vec3(f.z, 0.0f, -f.x)) * 0.92f;
        c.lo = c.pos - half; c.hi = c.pos + half + glm::vec3(0.0f, 1.5f, 0.0f);
        D.cols.push_back({ c.lo + glm::vec3(0.0f, 0.15f, 0.0f), c.hi });
        P.cars.push_back(c);
    }
    P.car_key = S.next_car_key; S.next_car_key += uint32_t(P.cars.size());
    // THE COLLIDERS: the packages' own set (pkg_colliders) - not the level's list, whose tail is the vegetation's and is
    // written again at every replant: a set of its own can take a package's boxes whenever its sidecar comes.
    for (const uint32_t k : D.see) S.cols_see.push_back(uint32_t(S.cols.size()) + k);
    P.cols = std::move(D.cols);
    S.cols.insert(S.cols.end(), P.cols.begin(), P.cols.end());
    S.cols_owner.insert(S.cols_owner.end(), P.cols.size(), slot);
    ++S.cols_gen;
    if (P.arrived) {      // (a package that arrived while the game runs: the doors of its designs, hung now - places/doors.cpp)
        bool doors = false;
        for (const place_package::Plot& q : pk.plots) doors = doors || !pk.designs[size_t(q.design)].doors.empty();
        if (doors) wdoor_package_arrived(pk.id);
    }
    P.side = PackageStreamState::kSideIn;
    if (!P.plots.empty()) log::infof("[packages] %s: %zu plots of %zu designs, each with its design's sidecar", pk.id.c_str(), P.plots.size(), pk.designs.size());
    log::infof("[packages] %s at (%.0f, %.1f, %.0f), streamed in %zu levels from %zu files%s: %zu colliders, %zu lamps outside, %zu inside, %zu roofs, %zu pads, %d garden lines, %zu walks, %zu no-grass boxes, %zu bays with %zu parked cars",
               pk.id.c_str(), double(b.x), double(b.y), double(b.z), pk.levels.size(), pk.streams.size(), S.started ? " (its sidecar read when it came within reach)" : "", D.boxes, P.lamps.size(), P.room_lights.size(), D.roofs.size(), D.pads.size(), plants, D.decks.size(), D.cuts.size(), P.bays, P.cars.size());
    if (pk.implicit) log::infof("[packages] %s: no far stand-in - beyond %.0f m it is not drawn (vibe_placepack %s writes one)", pk.id.c_str(), double(place_package::kModelFree), pk.root.c_str());
}

// THE SIDECARS' LISTS IN THE CHART THE ENGINE IS IN (2026-12-10, "a far package carries the rest of its sidecar").
// The engine's lists of roofs (shelters_), paved pads (drive_pads_), grass cuts and lawns (home_grass_cuts_ / _mown_),
// beds (player/sleep.cpp) and walks (engine/ground_cover.h) are asked in the coordinates of the chart the engine is in.
// They were home coordinates only: a package 100 km out had none of them, and home's own entries stood - as numbers -
// in every other chart too. Now, whenever the chart changes or a sidecar comes:
//   * this loader's block is taken out of each list and written again - every package whose sidecar is in, each box
//     carried by its package's frame (PackageStreamState::frame: engine/place_frame.h). In home's chart that is the
//     numbers as the sidecar has them (as before); in another chart only the packages within kCarry of the eye;
//   * home's own entries (what code laid: the launch pad, the airfield's aprons) are set aside while the engine is in
//     another chart and put back in home's.
// A turned box is carried as the box round it (a chart's axes are turned against home's by under a degree a hundred
// kilometres out); a sloping pad keeps its slope along x. pkg_lists_gen() counts the changes: what is made FROM the
// lists (the physics' ramp triangles, the car's ground patch, the soil's paving) asks it.
void VulkanEngine::pkg_lists_sync() {
    if (!pkgs_) return;
    PackageStreamState& S = *pkgs_;
    constexpr double kCarry = 24000.0;      // (beyond a near chart's reach: globe::kFarReach)
    const globe::Chart& C = globe::current();
    const bool home = C.home;
    const uint32_t serial = globe::chart_serial();
    S.lists_serial = serial; S.lists_dirty = false;
    auto cut = [](auto& v, size_t at, size_t n) { if (n && at + n <= v.size()) v.erase(v.begin() + ptrdiff_t(at), v.begin() + ptrdiff_t(at + n)); };
    cut(shelters_, S.blk_at[0], S.blk_n[0]); cut(drive_pads_, S.blk_at[1], S.blk_n[1]);
    cut(home_grass_cuts_, S.blk_at[2], S.blk_n[2]); cut(home_grass_mown_, S.blk_at[3], S.blk_n[3]);
    auto aside = [](auto& list, auto& keep) { keep.insert(keep.end(), list.begin(), list.end()); list.clear(); };
    auto back = [](auto& list, auto& keep) { list.insert(list.begin(), keep.begin(), keep.end()); keep.clear(); };
    if (!home) { aside(shelters_, S.keep_roofs); aside(drive_pads_, S.keep_pads); aside(home_grass_cuts_, S.keep_cuts); aside(home_grass_mown_, S.keep_mown); S.away = true; }
    else if (S.away) { back(shelters_, S.keep_roofs); back(drive_pads_, S.keep_pads); back(home_grass_cuts_, S.keep_cuts); back(home_grass_mown_, S.keep_mown); S.away = false; }
    S.blk_at[0] = shelters_.size(); S.blk_at[1] = drive_pads_.size(); S.blk_at[2] = home_grass_cuts_.size(); S.blk_at[3] = home_grass_mown_.size();
    const glm::vec3 eye = player_.eye_position();
    const glm::dvec2 eh = home ? glm::dvec2(eye.x, eye.z) : globe::to_chart(globe::Chart{}, globe::to_planet(C, double(eye.x), double(eye.z)));
    const bool beds_free = sleep_beds_clear();      // (false: somebody lies in one - they stay as they are)
    if (S.far_decks) { cover::carried().clear(); S.far_decks = false; }
    for (const uint32_t slot : S.side_in) {
        PackageStreamState::Pkg& P = S.pkgs[slot];
        if (!home) {
            if (glm::distance(glm::dvec2(P.base.x, P.base.z), eh) > kCarry) continue;
            if (P.serial != serial) PackageStreamState::frame(P);
        }
        // (a rectangle on the ground of the package, in the chart: itself at home, else the box round its four corners)
        auto rect = [&](float x0, float z0, float x1, float z1) {
            return home ? glm::vec4(x0, z0, x1, z1) : place_frame::rect_to_chart(P.X, P.base, glm::vec4(x0, z0, x1, z1)); };
        for (const SideData::Roof& r : P.roofs) { const glm::vec4 b = rect(r.lo.x, r.lo.y, r.hi.x, r.hi.y); shelters_.push_back({ glm::vec2(b.x, b.y), glm::vec2(b.z, b.w), r.top, r.clear }); }
        for (const SideData::Pad& p : P.pads) { const glm::vec4 b = rect(p.x0, p.z0, p.x1, p.z1); drive_pads_.push_back({ b.x, b.y, b.z, b.w, p.h0, p.h1 }); }
        for (const glm::vec4& c : P.cuts) home_grass_cuts_.push_back(rect(c.x, c.y, c.z, c.w));
        for (const glm::vec4& c : P.mown) home_grass_mown_.push_back(rect(c.x, c.y, c.z, c.w));
        if (beds_free) for (const SideData::Bed& e : P.beds) { if (home) sleep_bed_add(e.a, e.b, e.w); else sleep_bed_add(P.to_chart(e.a), P.to_chart(e.b), e.w); }
        // (its walks: home's registry has them in home coordinates - pkg_side_apply; another chart asks cover::carried())
        if (!home && !P.decks.empty()) {
            std::vector<cover::Strip> st = P.decks;
            for (cover::Strip& s : st) {
                const glm::vec3 a = P.to_chart(glm::vec3(s.a.x, P.base.y, s.a.y)), b2 = P.to_chart(glm::vec3(s.b.x, P.base.y, s.b.y));
                s.a = glm::vec2(a.x, a.z); s.b = glm::vec2(b2.x, b2.z);
            }
            cover::carried().set(P.id, st);
            S.far_decks = true;
        }
    }
    S.blk_n[0] = shelters_.size() - S.blk_at[0]; S.blk_n[1] = drive_pads_.size() - S.blk_at[1];
    S.blk_n[2] = home_grass_cuts_.size() - S.blk_at[2]; S.blk_n[3] = home_grass_mown_.size() - S.blk_at[3];
    ++S.lists_gen;
    if (S.started) wv_nf_invalidate();      // (the grass round the eye is baked again with the cuts and lawns as they are now)
}
uint64_t VulkanEngine::pkg_lists_gen() const { return pkgs_ ? pkgs_->lists_gen : 0u; }
// A package's frame for what is kept in its model's terms elsewhere (its lit windows: render/lights.cpp; its glass):
// model -> chart. False: it is not within reach now.
bool VulkanEngine::pkg_frame(int slot, glm::mat4& X) const {
    if (!pkgs_ || slot < 0 || size_t(slot) >= pkgs_->pkgs.size()) return false;
    const auto& P = pkgs_->pkgs[size_t(slot)];
    if (P.serial != globe::chart_serial() || !std::binary_search(pkgs_->active.begin(), pkgs_->active.end(), uint32_t(slot))) return false;
    X = P.X;
    return true;
}

void VulkanEngine::pkg_stream_init() {
    if (pkgs_) return;
    pkgs_ = new PackageStreamState();
    PackageStreamState& S = *pkgs_;
    // A SLOT A PACKAGE, FROM ITS RECORD (no manifest, no sidecar: with a packed index no folder is opened here) ...
    const auto t_slots = std::chrono::steady_clock::now();
    const std::vector<place_package::Record>& recs = place_package::records();
    S.pkgs.reserve(recs.size() + size_t(std::max(place_index::bench_count(), 0)));
    for (const place_package::Record& r : recs) pkg_slot_add(&r);
    // ... AND THE SIDECARS OF THE ONES WITHIN REACH OF WHERE THE GAME BEGINS, now: they are solid before the first frame
    // (COLLISION BEFORE THE PICTURE) and their planting is there for the first planting. Every other package's sidecar
    // is read on a worker when the eye first comes within its reach (pkg_stream_poll).
    {
        const glm::vec3 eye = player_.eye_position();
        std::vector<uint32_t> hits;
        S.index.within(globe::current(), double(eye.x), double(eye.z), hits);
        std::vector<uint32_t> first;
        for (const uint32_t k : hits) first.push_back(uint32_t(S.index.at(k).ref));
        for (size_t i = 0; i < S.pkgs.size(); ++i) if (S.pkgs[i].force >= 0 && std::find(first.begin(), first.end(), uint32_t(i)) == first.end()) first.push_back(uint32_t(i));
        std::sort(first.begin(), first.end());
        for (const uint32_t k : first) {
            if (S.pkgs[k].remote) continue;      // (a remote's: looked at - and fetched if it is not here - on a worker when wanted; the frame thread asks nothing of its folder)
            SideData D = p_side_read(S.pkgs[k].id, S.pkgs[k].base); pkg_side_apply(k, &D);
        }
        log::infof("[packages] %zu slots from their records, the sidecars of the %zu within reach of (%.0f, %.0f) read: %.1f ms", S.pkgs.size(), first.size(), double(eye.x), double(eye.z),
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_slots).count());
    }
    pkg_lists_sync();          // (their roofs, pads, grass cuts, beds into the engine's lists)
    S.started = true;
    // VIBE_BENCH_PLACES=<n>[,<km>]: n made-up packages scattered over a square of that many km (60) round home - each
    // a record in the index and a slot here with one file that is not there; world_places.cpp gives each a ground
    // shape. What the places cost with a level of thousands: start-up and a frame (the log's [packages] cost line).
    const auto t_bench = std::chrono::steady_clock::now();
    if (const int n = place_index::bench_count(); n > 0) {
        Package& G = S.ghost;
        G.format = 2; G.id = "bench";
        G.streams.push_back({ "far", "none.mesh", 2500.0f, 3000.0f, 0, -1 });
        place_package::Level L; L.name = "far"; L.draw.push_back({ 0, "*" });
        G.levels.push_back(L);
        S.pkgs.reserve(S.pkgs.size() + size_t(n));
        for (int i = 0; i < n; ++i) {
            const glm::vec2 c = place_index::bench_spot(i);
            PackageStreamState::Pkg P;
            P.p = &G; P.id = "bench"; P.side = PackageStreamState::kSideIn; P.base = glm::vec3(c.x, 0.0f, c.y);
            P.boxes.push_back(glm::vec4(c.x - 30.0f, c.y - 30.0f, c.x + 30.0f, c.y + 30.0f));
            P.streams.resize(1);
            P.streams[0].warned = true;                 // (nothing to read: it is polled, and that is all)
            S.index.add({ "bench", P.boxes[0], 3000.0f, int(S.pkgs.size()) });
            S.pkgs.push_back(std::move(P));
        }
    }
    S.cost_log = place_index::bench_count() > 0 || std::getenv("VIBE_LOG_PLACE_COST") != nullptr;      // VIBE_LOG_PLACE_COST=1: every 600 frames what the streamed place packages cost the frame thread (microseconds a frame), how many are within reach, how many the level holds
    log::infof("[packages] the index: %zu packages in %zu sectors of level %d, at most %zu listed in one (made in %.1f ms%s)", S.index.size(), S.index.cells(), place_index::kLevel, S.index.largest_cell(),
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_bench).count(), place_index::bench_count() > 0 ? ", the made-up ones of VIBE_BENCH_PLACES" : "");
}

void VulkanEngine::pkg_stream_poll() {
    if (!pkgs_) return;
    PackageStreamState& S = *pkgs_;
    for (auto it = S.retired.begin(); it != S.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = S.retired.erase(it);
    }
    if (!scene_desc_set_) return;
    {   // (the test of give-back and re-read: jumps as the travel menu makes them)
        static const char* trips = std::getenv("VIBE_TEST_TRAVEL");      // VIBE_TEST_TRAVEL=<frame>:<spot>[,<frame>:<spot>..]: at each frame the player travels to that travel spot (its number in assets/world/home.travel, from 0) as the menu does - what streams by distance is given back and read again
        for (const char* c = trips; c && *c;) {
            int f = 0, sp = 0;
            if (std::sscanf(c, "%d:%d", &f, &sp) == 2 && uint64_t(f) == frame_number_) { const bool ok = menu_travel_to(sp); log::infof("[test] frame %d: travel to spot %d%s", f, sp, ok ? "" : " REFUSED"); }
            c = std::strchr(c, ','); if (c) ++c;
        }
    }
    {   // (the test of a package that arrives while the game runs)
        static const char* arrive = std::getenv("VIBE_TEST_PLACE_ARRIVE");      // VIBE_TEST_PLACE_ARRIVE=<frame>:<folder>: at that frame the place package in that folder arrives as a server's would - its ground into the level's registry, the bake, woods and grass of its box told, its slot and its index record made
        int f = 0; char folder[400] = {};
        if (arrive && std::sscanf(arrive, "%d:%399[^\n]", &f, folder) == 2 && uint64_t(f) == frame_number_) pkg_stream_arrive(folder);
    }
    pkg_arrive_poll();
    // the physics' static cells of the packages' boxes: made again when the set changed (a sidecar came)
    // (and when the chart changed: they are the chart's copy then - pkg_colliders)
    if (S.phys_gen != pkg_colliders_gen() && physics_) {
        const std::vector<collision::AABB>& cl = pkg_colliders();
        std::vector<PhysicsWorld::StaticBox> wb;
        wb.reserve(cl.size());
        for (size_t i = 0; i < cl.size(); ++i) {
            if (i < S.cols_glass.size() && S.cols_glass[i]) continue;      // (a glass sheet: bolts fly through - render/glass.cpp)
            const collision::AABB& a = cl[i];
            wb.push_back({ (a.min + a.max) * 0.5f, (a.max - a.min) * 0.5f });
        }
        physics_->static_set_group(PhysicsWorld::kStaticPlaces, wb.data(), wb.size());
        S.phys_gen = pkg_colliders_gen();
    }
    const auto t_poll = std::chrono::steady_clock::now();
    const uint32_t serial = globe::chart_serial();
    const glm::vec3 eye = player_.eye_position();
    const float night = glm::clamp(env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg), 0.0f, 1.0f);
    auto now_s = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    using Stage = PackageStreamState::Stage;
    // THE ACTIVE SET: asked of the index when the eye has moved (or the chart changed). The slots that left it are
    // polled once more as "out of reach", so that whatever they still hold is given back (a jump by the travel menu).
    // IN ANY CHART (2026-12-10): the index is by sector, and each package is carried into the chart by its own frame
    // (PackageStreamState::frame) - a place 150 km out is drawn there as at home.
    if (serial != S.asked_serial || glm::distance(glm::vec2(eye.x, eye.z), glm::vec2(S.asked_at.x, S.asked_at.z)) > place_index::kStride) {
        S.asked_serial = serial; S.asked_at = eye;
        std::vector<uint32_t> old;
        old.swap(S.active);
        std::vector<uint32_t> hits;
        S.index.within(globe::current(), double(eye.x), double(eye.z), hits);
        for (const uint32_t k : hits) S.active.push_back(uint32_t(S.index.at(k).ref));
        // (forced levels are active wherever the eye is: VIBE_PLACE_LOD)
        for (size_t i = 0; i < S.pkgs.size() && i < 64; ++i) if (S.pkgs[i].force >= 0 && std::find(S.active.begin(), S.active.end(), uint32_t(i)) == S.active.end()) S.active.push_back(uint32_t(i));
        std::sort(S.active.begin(), S.active.end());
        // (what left, and what was still leaving and has not come back)
        old.insert(old.end(), S.was_active.begin(), S.was_active.end());
        std::sort(old.begin(), old.end());
        old.erase(std::unique(old.begin(), old.end()), old.end());
        S.was_active.clear();
        std::set_difference(old.begin(), old.end(), S.active.begin(), S.active.end(), std::back_inserter(S.was_active));
        // THE FIRST SET, AT THE PLAYER'S OWN PLACE (start-up read the sidecars within reach of the level's origin: the
        // saved position is not known that early): what is within reach now and not in yet is read here, at once -
        // solid before the first picture. Every later one comes on a worker.
        if (!S.first_set) {
            S.first_set = true;
            size_t n = 0;
            for (const uint32_t k : S.active)
                if (S.pkgs[k].side == PackageStreamState::kSideOut && !S.pkgs[k].remote) { SideData D = p_side_read(S.pkgs[k].id, S.pkgs[k].base); pkg_side_apply(k, &D); ++n; }
            if (n) log::infof("[packages] %zu more sidecars read at the player's place (%.0f, %.0f), before the first picture", n, double(eye.x), double(eye.z));
        }
    }
    // (a slot that left stays on the list until all it held is given back - a file may still be on its worker)
    S.was_active.erase(std::remove_if(S.was_active.begin(), S.was_active.end(), [&](uint32_t k) {
        const auto& P = S.pkgs[k];
        if (P.drawn >= 0 || P.cars_in_space || P.side == PackageStreamState::kSideReading || P.rest_job.valid()) return false;
        for (const auto& T : P.streams) if (T.stage != Stage::Out) return false;
        return true; }), S.was_active.end());
    const size_t n_active = S.active.size();
    std::vector<std::pair<float, uint32_t>> want_fetch;      // (remote packages within reach whose folder is not here: by distance)
    for (size_t ai = 0; ai < n_active + S.was_active.size(); ++ai) {
        const bool home = ai < n_active;      // (a slot that left the set: as far as can be)
        const uint32_t slot = ai < n_active ? S.active[ai] : S.was_active[ai - n_active];
        PackageStreamState::Pkg& P = S.pkgs[slot];
        if (P.serial != serial) PackageStreamState::frame(P);       // (the chart changed: placed again)
        const glm::vec3 pe = P.to_home(eye);                        // (the eye in the package's own terms: home coordinates near it)
        if (P.side != PackageStreamState::kSideIn) {
            // ITS SIDECAR FIRST: asked for when the package is first within reach, applied when the worker is done
            // (a package of a remote whose folder is not complete here: FETCHED first - two at a time, the nearest first, below)
            if (P.side == PackageStreamState::kSideOut && ai < n_active && P.remote) {
                const glm::vec4 b = P.plot_box;
                if (P.retry.due(now_s())) want_fetch.push_back({ pkg_levels::rect_distance(pe.x, pe.z, b.x, b.y, b.z, b.w), slot });      // (a failed fetch: again when its back-off is over)
            } else if (P.side == PackageStreamState::kSideOut && ai < n_active) {
                P.side_job = std::async(std::launch::async, [id = P.id, base = P.base]() { jobs::Background bg; return p_side_read(id, base); });
                P.side = PackageStreamState::kSideReading;
            } else if (P.side == PackageStreamState::kSideReading && P.side_job.valid() && P.side_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                if (P.fetching) { P.fetching = false; --S.fetching; }
                SideData D = P.side_job.get();
                if (D.fetch_failed) {      // (not fetched: out again, and tried again after a wait that grows - place_fetch::Retry)
                    P.side = PackageStreamState::kSideOut;
                    P.retry.failed(now_s(), place_fetch::permanent(D.fetch_why));
                    log::warnf("[fetch] %s: try %d failed - again in %.0f s", P.id.c_str(), P.retry.tries, P.retry.next_s - now_s());
                    continue;
                }
                P.retry.ok();
                pkg_side_apply(slot, &D);
            }
            continue;
        }
        const Package& pk = *P.p;
        const float d = !home ? 1e9f : P.force == 0 ? 0.0f : PackageStreamState::box_distance(P, 0, pe);
        // STEP 2 OF A REMOTE'S PACKAGE (engine/place_fetch.h): the rest of its files, fetched on a worker when a file that
        // is not here came within its read distance (step(), below, says so); a failure is tried again after its back-off.
        if (P.rest_job.valid() && P.rest_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const int why = P.rest_job.get();
            --S.fetching;
            if (why == 0) {
                P.retry.ok(); P.have = 2;
                for (size_t i = 0; i < P.streams.size(); ++i) {
                    P.streams[i].here = true;
                    if (pk.streams[i].kind == place_package::Stream::kFile) P.streams[i].path = res::resolve(pk.uri(pk.streams[i].file));
                }
            } else {
                P.retry.failed(now_s(), place_fetch::permanent(why));
                log::warnf("[fetch] %s: the rest of it, try %d failed - again in %.0f s", P.id.c_str(), P.retry.tries, P.retry.next_s - now_s());
            }
        }
        if (P.want_rest && !P.rest_job.valid() && S.fetching < 2 && P.retry.due(now_s())) {
            ++S.fetching;
            P.rest_job = std::async(std::launch::async, [id = P.id, root = P.root, version = P.version]() {
                jobs::Background bg;
                const auto t0 = std::chrono::steady_clock::now();
                std::string err; uint64_t bytes = 0; int why = 0;
                if (!place_fetch::ensure_package(std::filesystem::u8path(root).filename().string(), root, &err, &bytes, version, &why)) {
                    log::warnf("[fetch] %s: the rest of it not fetched - %s", id.c_str(), err.c_str());
                    return why ? why : int(place_fetch::kNoAnswer);
                }
                log::infof("[fetch] %s: the rest of it, %.1f KB, fetched in %.1f ms on a worker", id.c_str(), double(bytes) / 1024.0,
                           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                uint64_t freed = 0;
                if (const size_t n = place_fetch::evict(&freed)) log::infof("[fetch] the cache is over its bound: %zu folders used longest ago deleted (%.1f MB)", n, double(freed) / 1048576.0);
                return 0;
            });
        }
        P.want_rest = false;
        // (a file of the nearest level or of a detail on it: its glass breaks, its lit windows and signs light round them)
        auto near_file = [&](size_t si) {
            if (pk.levels.empty()) return false;
            for (const auto& r : pk.levels[0].draw) if (r.stream == int(si)) return true;
            for (const auto& D : pk.details) for (const auto& r : D.draw) if (r.stream == int(si)) return true;
            return false; };
        // One file's life: asked for within `read`, made into GPU parts a few a frame, given back beyond `free`.
        // Returns true on the frame it came in or went.
        auto step = [&](size_t si, float dist) {
            PackageStreamState::Stream& T = P.streams[si];
            const place_package::Stream& M = pk.streams[si];
            switch (T.stage) {
            case Stage::Out:
                if (dist < M.read && !T.warned && !T.here) { P.want_rest = true; return false; }      // (a remote's file that is not here yet: fetched now - step 2, below - and read when it is)
                if (dist < M.read && !T.warned) {
                    unsigned kinds = 0;
                    std::vector<CarBox> boxes;
                    if (pk.parked.on && pk.parked.stream == int(si)) {
                        bool want_boxes = false;
                        for (const auto& L : pk.levels) want_boxes = want_boxes || L.carboxes;
                        for (const auto& c : P.cars) { kinds |= 1u << c.kind; if (want_boxes) boxes.push_back({ c.pos - P.base, c.yaw, resi_car_half_length(c.kind), c.paint_i, c.paint }); }
                    }
                    if (T.path.empty()) { log::warnf("[packages] %s: %s not there", pk.id.c_str(), M.file.c_str()); T.warned = true; return false; }
                    T.t_asked = now_s();
                    if (M.kind != place_package::Stream::kFile)
                        T.job = std::async(std::launch::async, [p = &pk, rooms = M.kind == place_package::Stream::kDesignRooms, base = P.base]() { jobs::Background bg; return p_read_designs(p, rooms, glm::vec3(0.0f)); });      // (the plots' far model: from the package's base, as everything it draws)
                    else
                    T.job = std::async(std::launch::async, [p = &pk, file = M.file, path = T.path, base = P.base, kinds, boxes = std::move(boxes), joins = M.joins, wl = rt_.water_level, oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24), glass = near_file(si)]() { jobs::Background bg; return p_read(p, file, path, base, kinds, boxes, joins, wl, oct, glass); });
                    T.stage = Stage::Reading;
                    if (P.log) log::infof("[place %s] reading %s (%.0f m)", pk.id.c_str(), M.name.c_str(), double(dist));
                }
                return false;
            case Stage::Reading:
                if (T.job.valid() && T.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                    T.items = T.job.get();
                    if (T.items.empty()) { log::warnf("[packages] %s: %s holds no model", pk.id.c_str(), M.file.c_str()); T.warned = true; T.stage = Stage::Out; return false; }
                    T.next = 0; T.building.clear(); T.tris = 0;
                    T.stage = Stage::Building;
                }
                return false;
            case Stage::Building: {
                if (dist > M.free_m) {
                    std::vector<CastleMeshGpu> g; for (auto& p : T.building) g.push_back(p.g);
                    destroy_mesh_parts(g); T.building.clear(); T.items.clear(); T.glass_wait.clear(); T.stage = Stage::Out;
                    if (T.blast) { blast_solids::remove(0x100 + P.slot * 16 + int(si)); T.blast = false; }
                    return false;
                }
                const FrameBudget fb(2.0);                 // (6 parts a frame, and no more than 2 ms of them - the first always: engine/frame_budget.h)
                // (this frame's parts - each an upload and a ray-tracing build - in ONE submit, as the home places' and the roadside's: mesh.h GpuAsyncBatch)
                static const bool no_batch = std::getenv("VIBE_PKG_NO_BATCH") != nullptr;      // VIBE_PKG_NO_BATCH=1: a streamed place package's parts one submit per upload and per build, as before 2026-12-10 (to compare)
                std::optional<GpuAsyncBatch> upload_batch;
                if (!no_batch) upload_batch.emplace(device_, graphics_queue_, graphics_queue_family_);
                for (int k = 0; k < 6 && T.next < T.items.size() && (k == 0 || !fb.spent()); ++k, ++T.next) {
                    PItem& it = T.items[T.next];
                    if (it.mesh.idx.empty()) continue;
                    if (it.mt && it.mt->blast) {              // (a building's shell: what stops a falling bomb - engine/blast_solids.h)
                        std::vector<glm::vec3> c; c.reserve(it.mesh.idx.size());
                        for (uint32_t i : it.mesh.idx) c.push_back(it.mesh.verts[i].p + P.base);      // (home coordinates: the bombs fall in home's chart)
                        blast_solids::add(0x100 + P.slot * 16 + int(si), c.data(), c.size()); T.blast = true;
                    }
                    if (it.has_lods) stash_mesh_lods(reinterpret_cast<const Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size(), std::move(it.lods));
                    std::vector<CastleMeshGpu> one;
                    one.push_back(make_mesh_part(it.mesh));
                    if (it.design < 0 && it.car < 0) PackageStreamState::place_part(one[0], P.X, P.X, it.mesh.bmin, it.mesh.bmax);      // (a design's and a car kind's parts are templates: their copies are placed)
                    build_mesh_part_blas(one);
                    uint32_t mask = 0;
                    if (it.merged) mask = 1u << 16;
                    else if (it.design >= 0) mask = 0;                // (a design's part is drawn through its plots' copies only)
                    else if (it.carbox) { for (size_t l = 0; l < pk.levels.size(); ++l) if (pk.levels[l].carboxes) mask |= 1u << l; }
                    else if (it.car < 0) {
                        auto drawn_by = [&](const std::vector<place_package::DrawRef>& dr) { for (const auto& r : dr) if (r.stream == int(si) && (r.set == "*" || r.set == it.set)) return true; return false; };
                        for (size_t l = 0; l < pk.levels.size(); ++l) if (drawn_by(pk.levels[l].draw)) mask |= 1u << l;
                        for (size_t l = 0; l < pk.details.size(); ++l) if (drawn_by(pk.details[l].draw)) mask |= 1u << (8 + l);
                        // (said, not silent: a group no level draws is in memory and never seen; one with no material line is grey)
                        static int told = 0;
                        if (mask == 0 && told < 24) { ++told; log::warnf("[packages] %s: the group %s.%s of %s is drawn by no level or detail line - never shown", pk.id.c_str(), it.set.c_str(), it.mat.c_str(), M.file.c_str()); }
                        if (!it.mt && told < 24) { ++told; log::warnf("[packages] %s: the group %s.%s of %s has no material line - drawn grey", pk.id.c_str(), it.set.c_str(), it.mat.c_str(), M.file.c_str()); }
                    }
                    if (it.glass) T.glass_wait.push_back({ T.building.size(), std::move(it.glass) });
                    if (it.car < 0 && near_file(si)) light_static_from_mesh(it.mesh, it.mat, glm::vec3(0.0f), P.slot);      // (a lit window's, a sign's, a glazing's light at night, kept in the model's own terms and carried by the package's frame: render/lights.cpp)
                    T.building.push_back({ one[0], mask, it.car, it.mat == "s_paint", it.night >= 0 ? it.night : it.mt ? it.mt->night : 0, glm::vec3(one[0].emissive), it.night >= 0 ? it.night_v : it.mt ? it.mt->night_v : glm::vec3(0.0f) });
                    if (it.design >= 0) { auto& B = T.building.back(); B.design = it.design; B.mirror = it.mirror; B.role = it.role; B.mat = it.mat; }
                    for (size_t z = 0; z < P.zones.size(); ++z) if (P.zones[z].set == it.set) T.building.back().zone = int(z);
                    T.building.back().lmin = it.mesh.bmin; T.building.back().lmax = it.mesh.bmax;
                    if (it.car < 0) T.tris += it.mesh.idx.size() / 3;
                }
                if (T.next < T.items.size()) return false;
                T.parts = std::move(T.building); T.building.clear(); T.items.clear(); T.items.shrink_to_fit();
                for (auto& gw : T.glass_wait) if (gw.first < T.parts.size() && glass_adopt_package(&T.parts[gw.first].g, gw.second.get(), P.base) >= 0) T.glass.push_back(&T.parts[gw.first].g);
                T.glass_wait.clear();
                T.stage = Stage::In;
                log::infof("[place %s] %s is in: %zu parts, %zu triangles, %.2f s after it was asked for (%.0f m)", pk.id.c_str(), M.name.c_str(), T.parts.size(), T.tris, now_s() - T.t_asked, double(dist));
                return true; }
            case Stage::In:
                if (dist > M.free_m) {
                    for (const CastleMeshGpu* gp : T.glass) glass_forget_package(gp);      // (its breakable glass goes with it: render/glass.cpp)
                    T.glass.clear();
                    std::vector<CastleMeshGpu> g; for (auto& p : T.parts) g.push_back(p.g);
                    T.parts.clear();
                    if (!g.empty()) S.retired.emplace_back(12, std::move(g));
                    T.stage = Stage::Out;
                    if (T.blast) { blast_solids::remove(0x100 + P.slot * 16 + int(si)); T.blast = false; }
                    log::infof("[place %s] %s given back (%.0f m)", pk.id.c_str(), M.name.c_str(), double(dist));
                    return true;
                }
                return false;
            }
            return false;
        };
        bool changed = false;
        for (size_t si = 0; si < pk.streams.size(); ++si) {
            const place_package::Stream& M = pk.streams[si];
            float dist = M.box == 0 ? d : (home ? PackageStreamState::box_distance(P, M.box, pe) : 1e9f);
            if (M.below > 0.0f && home) dist = pkg_levels::read_distance(dist, pe.y - (P.base.y + pk.boxes[size_t(M.box)].top), M.below, M.read);      // (not read from the air: `below`)
            if (M.after >= 0 && (P.streams[size_t(M.after)].stage != Stage::In || P.no_detail || P.force > 0)) dist = 1e9f;
            const bool ch = step(si, dist);
            changed |= ch;
            if (ch && M.kind != place_package::Stream::kFile) {
                // THE PLOTS' COPIES of their design's parts, made when the designs (or their rooms) came in or went:
                // per plot a run per role, each copy with the plot's matrix, its colour set, its lit windows.
                const bool rooms = M.kind == place_package::Stream::kDesignRooms, in = P.streams[si].stage == Stage::In;
                std::vector<PackageStreamState::Inst>& to = rooms ? P.room_insts : P.insts;
                to.clear();
                for (size_t pi = 0; pi < P.plots.size(); ++pi) {
                    PackageStreamState::PlotSt& Q = P.plots[pi];
                    const place_package::Plot& q = pk.plots[pi];
                    const glm::mat4 LX = plots::matrix(Q.pl, glm::vec3(0.0f));
                    if (!rooms) { Q.level = -1; Q.props = false; }
                    for (int role = rooms ? kRooms : kShell; role <= (rooms ? kRooms : kBox); ++role) {
                        Q.first[role] = uint32_t(to.size());
                        if (in) for (const auto& pr : P.streams[si].parts) {
                            if (pr.role != role || pr.design != q.design || pr.mirror != (q.mirror ? 1 : 0)) continue;
                            PackageStreamState::Inst I;
                            I.g = pr.g;
                            const glm::vec3 c0 = q.at + plots::turned(pr.g.bmin, q.turns), c1 = q.at + plots::turned(pr.g.bmax, q.turns);
                            I.lx = LX; I.lmin = glm::min(c0, c1); I.lmax = glm::max(c0, c1);
                            PackageStreamState::place_part(I.g, P.X * I.lx, P.X, I.lmin, I.lmax);
                            if (const place_package::Colour* c = pk.colour(q.colours, pr.mat)) { I.g.tint = c->tint; I.g.tex_albedo = I.g.tex_normal = c->tex; I.g.fallback = c->tex >= 0 ? c->tint * 0.5f : c->tint; }
                            if (pr.glow == Material::kPlotWindow) {
                                const int group = int(pr.night_v.x);
                                if (plots::window_lit(int(pi), group)) { I.night = Material::kWindow; I.night_v = plots::window_colour(plots::window_tone(int(pi), group)) * pr.night_v.y; }
                            }
                            else if (pr.glow == Material::kRoom) { I.night = Material::kRoom; I.own = pr.own; I.night_v = pr.night_v * (plots::home(int(pi)) ? 1.0f : plots::kAwayRoomLight); }
                            to.push_back(I);
                        }
                        Q.count[role] = uint32_t(to.size()) - Q.first[role];
                    }
                }
            }
            if (ch && pk.parked.on && pk.parked.stream == int(si)) {
                // the parked cars: each a copy of its kind's parts with its own matrix and paint
                const bool in = P.streams[si].stage == Stage::In;
                P.car_insts.clear();
                for (auto& c : P.cars) {
                    c.first = uint32_t(P.car_insts.size()); c.on = false; c.count = 0;
                    if (!in) continue;
                    for (const auto& pr : P.streams[si].parts) {
                        if (pr.car != c.kind) continue;
                        CastleMeshGpu g = pr.g;
                        PackageStreamState::place_car(g, P, c);
                        if (pr.paint) g.tint = g.fallback = c.paint;
                        P.car_insts.push_back(g);
                    }
                    c.count = uint32_t(P.car_insts.size()) - c.first;
                }
            }
        }
        // the parked cars stand in the one space of all vehicles while their models are in (nothing is put into them)
        if (pk.parked.on) {
            const bool in = P.streams[size_t(pk.parked.stream)].stage == Stage::In;
            if (npc::VehicleSpace* V = vspace_ptr(); V && in != P.cars_in_space) {
                P.cars_in_space = in;
                for (size_t i = 0; i < P.cars.size(); ++i) {
                    const uint32_t key = npc::vs_key(npc::VSys::Hazard, P.car_key + uint32_t(i));
                    if (in) V->put(npc::vs_box(key, P.cars[i].pos, P.cars[i].yaw, resi_car_half_length(P.cars[i].kind), 0.95f, 0.0f, npc::kVsParked));
                    else V->drop(key);
                }
            }
        }
        // ------------------------------------------------------------------ what is drawn now
        float lin[8], lout[8];
        const int nl = int(pk.levels.size());
        for (int l = 0; l < nl; ++l) { lin[l] = pk.levels[size_t(l)].in; lout[l] = pk.levels[size_t(l)].out; }
        P.level = P.force >= 0 ? P.force : pkg_levels::pick_level(P.level, d, lin, lout, nl);
        auto level_in = [&](int l) {
            const auto& L = pk.levels[size_t(l)];
            if (L.draw.empty()) return false;
            for (const auto& r : L.draw) if (P.streams[size_t(r.stream)].stage != Stage::In) return false;
            return true;
        };
        int drawn = -1;      // (the level asked for, else the nearest coarser one that is in, else a finer one)
        for (int l = P.level; l < nl && drawn < 0; ++l) if (level_in(l)) drawn = l;
        for (int l = P.level - 1; l >= 0 && drawn < 0; --l) if (level_in(l)) drawn = l;
        uint32_t det = 0;
        for (size_t k = 0; k < pk.details.size(); ++k) {
            const place_package::Detail& D = pk.details[k];
            bool in = drawn == D.with && !D.draw.empty();
            for (const auto& r : D.draw) in = in && P.streams[size_t(r.stream)].stage == Stage::In;
            if (in && pkg_levels::shown((P.details_on >> k) & 1u, home ? PackageStreamState::box_distance(P, D.box, pe) : 1e9f, D.in, D.out)) det |= 1u << k;
        }
        if (drawn != P.drawn || det != P.details_on) { P.drawn = drawn; P.details_on = det; changed = true; }
        // DESIGNS ON PLOTS: what is drawn of each plot, by the distance to its own box (slack both ways)
        const bool plots_on = drawn >= 0 && pk.levels[size_t(drawn)].plots && P.plots_stream >= 0 && P.streams[size_t(P.plots_stream)].stage == Stage::In;
        if (!P.plots.empty()) {
            const place_package::PlotRules& R = pk.plot_rules;
            const float pin[2] = { R.shell_in, R.plain_in }, pout[2] = { R.shell_out, R.plain_out };
            for (auto& Q : P.plots) {
                int lv = -1; bool pr = false, rm = false;
                if (plots_on) {
                    const float pd = home ? plots::box_distance(pe, Q.lo, Q.hi) : 1e9f;
                    lv = P.plot_force >= 0 ? std::min(P.plot_force, 2) : pkg_levels::pick_level(Q.level, pd, pin, pout, 3);
                    pr = P.plot_force >= 0 ? P.plot_force == 0 : R.props_in > 0.0f && pkg_levels::shown(Q.props, pd, R.props_in, R.props_out);
                    rm = lv == 0 && R.rooms_in > 0.0f && home && pkg_levels::shown(Q.rooms, plots::box_distance(pe, Q.rlo, Q.rhi), R.rooms_in, R.rooms_out);
                }
                if (lv != Q.level || pr != Q.props || rm != Q.rooms) { Q.level = lv; Q.props = pr; Q.rooms = rm; changed = true; }
            }
        }
        // the sidecar's zones: each by the distance to its own box (in at `show`, out 15 % beyond)
        for (auto& Z : P.zones) {
            const float zd = home ? glm::distance(pe, glm::clamp(pe, Z.lo, Z.hi)) : 1e9f;
            const bool on = drawn >= 0 && (P.force == 0 || zd < (Z.on ? Z.show * 1.15f : Z.show));
            if (on != Z.on) { Z.on = on; changed = true; }
        }
        const bool cars_on = drawn >= 0 && pk.levels[size_t(drawn)].cars;
        for (auto& c : P.cars) {
            // (`within`: each car by its own distance)
            const bool near_enough = pk.parked.out <= 0.0f || (P.force >= 0 ? P.force == 0 : home && pkg_levels::shown(c.on, plots::box_distance(pe, c.lo, c.hi), pk.parked.in, pk.parked.out));
            const bool on = cars_on && c.count > 0 && near_enough;       // (every car while its level is drawn: measured at the shopping centre, the 31 beyond 60 m cost 0.07 ms - their index levels and the batcher see to it)
            if (on != c.on) { c.on = on; changed = true; }
        }
        if (changed) {
            ++hw_gen_;
            P.night = -1.0f;
            P.now.clear();
            if (drawn >= 0) {
                const uint32_t want = (1u << drawn) | (det << 8) | (pk.levels[size_t(drawn)].merged ? 1u << 16 : 0u);
                for (const auto& T : P.streams)
                    if (T.stage == Stage::In) for (const auto& p : T.parts) if ((p.mask & want) && (p.zone < 0 || P.zones[size_t(p.zone)].on)) P.now.push_back(&p.g);
                for (const auto& c : P.cars)
                    if (c.on) for (uint32_t i = 0; i < c.count && c.first + i < P.car_insts.size(); ++i) P.now.push_back(&P.car_insts[c.first + i]);
                if (plots_on) {
                    const bool rooms_in = P.rooms_stream >= 0 && P.streams[size_t(P.rooms_stream)].stage == Stage::In;
                    for (const auto& Q : P.plots) {
                        auto run = [&](const std::vector<PackageStreamState::Inst>& v, int role) { for (uint32_t i = 0; i < Q.count[role] && Q.first[role] + i < v.size(); ++i) P.now.push_back(&v[Q.first[role] + i].g); };
                        run(P.insts, Q.level == 0 ? kShell : Q.level == 1 ? kPlain : kBox);
                        if (Q.props) run(P.insts, kProps);
                        if (Q.rooms && rooms_in) run(P.room_insts, kRooms);
                    }
                }
            }
            if (P.log) {
                size_t tr = 0; int cars = 0;
                for (const CastleMeshGpu* g : P.now) tr += g->mesh.index_count / 3;
                for (const auto& c : P.cars) cars += c.on ? 1 : 0;
                std::string dn;
                for (size_t k = 0; k < pk.details.size(); ++k) if ((det >> k) & 1u) dn += " + " + pk.details[k].name;
                for (const auto& Z : P.zones) if (Z.on) dn += " + " + Z.set;
                if (plots_on) {
                    int n[3] = {}, np = 0, nr = 0;
                    for (const auto& Q : P.plots) { ++n[std::clamp(Q.level, 0, 2)]; np += Q.props; nr += Q.rooms; }
                    dn += " - plots whole " + std::to_string(n[0]) + ", plain " + std::to_string(n[1]) + ", boxes " + std::to_string(n[2]) + "; props of " + std::to_string(np) + ", rooms of " + std::to_string(nr);
                }
                log::infof("[place %s] drawn at %.0f m from the plot: level %s%s, %d parked cars: %zu parts, %zu triangles before their own levels and distances",
                           pk.id.c_str(), double(d), drawn >= 0 ? pk.levels[size_t(drawn)].name.c_str() : "(nothing in yet)", dn.c_str(), cars, P.now.size(), tr);
            }
        }
        // the night: lit glass on the coarse models, the walls inside, the lamps' heads (the manifest's `night`)
        if (std::abs(night - P.night) > 0.01f || (night != P.night && (night == 0.0f || night == 1.0f))) {
            P.night = night;
            for (auto& T : P.streams)
                for (auto& p : T.parts) {
                    if (p.glow == Material::kWindow) p.g.emissive = night > 0.01f ? glm::vec4(p.night_v * night, 2.0f) : glm::vec4(0.0f);
                    else if (p.glow == Material::kRoom) p.g.emissive = glm::vec4(p.own + p.night_v * night, 0.0f);
                    else if (p.glow == Material::kLamp) p.g.emissive = glm::vec4(p.own * glm::mix(p.night_v.x, p.night_v.y, night), 1.25f);      // (a lamp that is off is a pale lens)
                }
            // (the plots: the lit windows of the plain and box models; the shell's walls and ceilings through its glass)
            for (auto* v : { &P.insts, &P.room_insts })
                for (auto& i : *v) {
                    if (i.night == Material::kWindow) i.g.emissive = night > 0.01f ? glm::vec4(i.night_v * night, 2.0f) : glm::vec4(0.0f);
                    else if (i.night == Material::kRoom) i.g.emissive = glm::vec4(i.own + i.night_v * night, 0.0f);
                }
        }
    }
    if (S.lists_dirty || S.lists_serial != serial) pkg_lists_sync();      // (a sidecar came, or the chart changed outside globe_enter)
    // ON-DEMAND DOWNLOAD (engine/place_fetch.h, 2026-12-10): the nearest packages of a remote that are within reach and not
    // here, two at a time, on workers - the manifest and every file it names, checked; then the sidecar as any package's
    if (!want_fetch.empty() && S.fetching < 2) {
        std::sort(want_fetch.begin(), want_fetch.end());
        for (const auto& wf : want_fetch) {
            if (S.fetching >= 2) break;
            PackageStreamState::Pkg& P = S.pkgs[wf.second];
            P.fetching = true; ++S.fetching;
            P.side = PackageStreamState::kSideReading;
            // STEP 1 (place_fetch.h): its manifest, its small files and its far stand-in - the files the index names -, unless
            // the cache has them in this version already; then its sidecar, as any package's. All on the worker: the frame
            // thread asks nothing of the folder.
            P.side_job = std::async(std::launch::async, [id = P.id, base = P.base, root = P.root, dist = wf.first, version = P.version, far_files = P.far_files]() {
                jobs::Background bg;
                const auto t0 = std::chrono::steady_clock::now();
                std::string err; uint64_t bytes = 0; int why = 0;
                if (!place_fetch::ensure_standin(std::filesystem::u8path(root).filename().string(), root, version, far_files, &err, &bytes, &why)) {
                    log::warnf("[fetch] %s: not fetched - %s", id.c_str(), err.c_str());
                    SideData F; F.fetch_failed = true; F.fetch_why = why;
                    return F;
                }
                if (bytes) {
                    log::infof("[fetch] %s: its stand-in and small files, %.1f KB, fetched in %.1f ms on a worker (%.0f m from its plot)", id.c_str(), double(bytes) / 1024.0,
                               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), double(dist));
                    uint64_t freed = 0;
                    if (const size_t n = place_fetch::evict(&freed)) log::infof("[fetch] the cache is over its bound: %zu folders used longest ago deleted (%.1f MB)", n, double(freed) / 1048576.0);
                }
                SideData D = p_side_read(id, base, true);
                D.have = place_fetch::have(root, version);
                return D;
            });
        }
    }
    if (S.cost_log) {
        S.cost_ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t_poll).count();
        S.cost_active += n_active;
        if (++S.cost_frames >= 600) {
            log::infof("[packages] cost: %.1f microseconds a frame on the frame thread, %.1f packages within reach of %zu in the level (the last %d frames)",
                       S.cost_ns / 1000.0 / S.cost_frames, double(S.cost_active) / S.cost_frames, S.pkgs.size(), S.cost_frames);
            S.cost_ns = 0.0; S.cost_frames = 0; S.cost_active = 0;
        }
    }
}

void VulkanEngine::pkg_stream_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!pkgs_) return;
    for (const uint32_t k : pkgs_->active) { const auto& P = pkgs_->pkgs[k]; out.insert(out.end(), P.now.begin(), P.now.end()); }
}

// A package's colliders by its id (they are in the level's own list too; this is the place's set alone - for the
// aircraft's crash test over the airfield, say). Empty when there is no such package. (Home coordinates: its code's.)
const std::vector<collision::AABB>& VulkanEngine::place_colliders(const char* id) const {
    static const std::vector<collision::AABB> none;
    if (!pkgs_ || !globe::current().home) return none;
    for (const auto& P : pkgs_->pkgs) if (P.id == id) return P.cols;
    return none;
}
// THE PACKAGES' COLLIDERS IN THE CHART THE ENGINE IS IN. In home's chart the set itself; in another (2026-12-10: places
// in any chart) a copy, each box carried by its package's frame (the box round the turned box: a chart's axes are turned
// against home's by under a degree a hundred kilometres out), made when the chart or the set changed - the same numbering
// as the set (glass.cpp names a sheet's box by it).
const std::vector<collision::AABB>& VulkanEngine::pkg_colliders() const {
    static const std::vector<collision::AABB> none;
    if (!pkgs_) return none;
    PackageStreamState& S = *pkgs_;
    if (globe::current().home) return S.cols;
    const uint64_t gen = pkg_colliders_gen();
    if (S.chart_gen != gen) {
        S.chart_gen = gen;
        S.cols_chart.resize(S.cols.size());
        for (size_t i = 0; i < S.cols.size(); ++i) {
            PackageStreamState::Pkg& P = S.pkgs[i < S.cols_owner.size() ? S.cols_owner[i] : 0];
            if (P.serial != globe::chart_serial()) PackageStreamState::frame(P);
            CastleMeshGpu g;
            PackageStreamState::place_part(g, P.X, P.X, S.cols[i].min - P.base, S.cols[i].max - P.base);
            S.cols_chart[i] = { g.bmin, g.bmax };
        }
    }
    return S.cols_chart;
}
const std::vector<collision::AABB>& VulkanEngine::pkg_colliders_own() const {
    static const std::vector<collision::AABB> none;
    return pkgs_ ? pkgs_->cols : none;
}
// A glass sheet's box among the packages' colliders (render/glass.cpp): moved (a burst sheet's goes away; a part given
// back puts it back) and kept out of the physics' group while it is glass that was looked at.
void VulkanEngine::pkg_glass_collider(size_t i, const collision::AABB& box, bool glass) {
    if (!pkgs_ || i >= pkgs_->cols.size()) return;
    PackageStreamState& S = *pkgs_;
    S.cols[i] = box;
    if (S.cols_glass.size() < S.cols.size()) S.cols_glass.resize(S.cols.size(), 0);
    S.cols_glass[i] = glass ? 1 : 0;
    ++S.cols_gen;
}
// SEE-THROUGH COLLIDERS (2026-12-10): a box of a sidecar's `box .. see` line - a chain-link fence's mesh, a railing - is
// solid for walkers and cars (it is in the physics' group as any box) but not for sight (VulkanEngine::sight_clear, the
// armed people's eyes). Is p (a ray's hit) on one? Then how far along dir to its far side.
bool VulkanEngine::pkg_see_through(glm::vec3 p, glm::vec3 dir, float& through) const {
    if (!pkgs_ || pkgs_->cols_see.empty()) return false;
    const std::vector<collision::AABB>& cl = pkg_colliders();
    constexpr float kOn = 0.03f;      // (a hit lies on the box's face: within this of it)
    for (const uint32_t i : pkgs_->cols_see) {
        if (i >= cl.size()) continue;
        const collision::AABB& b = cl[i];
        if (p.x < b.min.x - kOn || p.y < b.min.y - kOn || p.z < b.min.z - kOn || p.x > b.max.x + kOn || p.y > b.max.y + kOn || p.z > b.max.z + kOn) continue;
        float t = 1e9f;      // (the ray's exit from the box)
        for (int a = 0; a < 3; ++a) {
            if (std::abs(dir[a]) < 1e-6f) continue;
            t = std::min(t, ((dir[a] > 0.0f ? b.max[a] : b.min[a]) - p[a]) / dir[a]);
        }
        through = std::max(t, 0.0f);
        return true;
    }
    return false;
}
bool VulkanEngine::pkg_collider_see(size_t i) const {      // (the navmesh: no cover behind it - nav_glue.cpp)
    if (!pkgs_) return false;
    for (const uint32_t k : pkgs_->cols_see) if (k == i) return true;
    return false;
}
// (what asks the set again when this changes: a sidecar came, glass changed, or the chart did)
uint64_t VulkanEngine::pkg_colliders_gen() const { return pkgs_ ? pkgs_->cols_gen + (uint64_t(globe::chart_serial()) << 32) : 0u; }
// Whether the package's nearest level is what is drawn of it now (its own code asks: its lamps, its sounds).
bool VulkanEngine::place_drawn_near(const char* id) const {
    if (!pkgs_) return false;
    for (const uint32_t k : pkgs_->active) if (pkgs_->pkgs[k].id == id) return pkgs_->pkgs[k].drawn == 0;
    return false;
}

// (eye and what is returned: the chart's; each package's lists are in its own terms, carried by its frame)
void VulkanEngine::pkg_stream_lamps_near(glm::vec3 eye_c, float reach, std::vector<glm::vec3>& out, std::vector<glm::vec3>* in_rooms) const {
    if (!pkgs_) return;
    for (const uint32_t k : pkgs_->active) {
        const auto& P = pkgs_->pkgs[k];
        if (P.side != PackageStreamState::kSideIn) continue;
        const glm::vec3 eye = P.to_home(eye_c);
        if (PackageStreamState::box_distance(P, 0, eye) > reach) continue;
        for (const glm::vec3& p : P.lamps) if (glm::distance(p, eye) < reach) out.push_back(P.to_chart(p));
        // (`roomlights .. night`: the lamps inside as lanterns, only at night, while the nearest level is drawn - a yard's cabins)
        if (P.p->roomlights && P.p->room_night && P.drawn == 0)
            for (const glm::vec4& p : P.room_lights) if (glm::distance(glm::vec3(p), eye) < std::min(reach, P.p->room_fade1)) out.push_back(P.to_chart(glm::vec3(p)));
        // (`roomlights .. day`: by night the room lamps are lamps in rooms - the caller gives them a lantern's light, kept low)
        if (in_rooms && P.p->roomlights && P.p->room_day && P.drawn == 0)
            for (const glm::vec4& p : P.room_lights) if (glm::distance(glm::vec3(p), eye) < std::min(reach, P.p->room_fade1)) in_rooms->push_back(P.to_chart(glm::vec3(p)));
    }
}

// The lamps inside (`roomlights`), day and night, while the nearest level is drawn: each fades out between the
// manifest's two distances. Returns whether it added any to `out` (a spot goes into the lamp list itself).
bool VulkanEngine::pkg_stream_room_lights(glm::vec3 eye_c, std::vector<glm::vec4>& out) const {
    if (!pkgs_) return false;
    bool any = false;
    const bool spots = light_port_pick_on(rt_.lp_lamp_pick);
    for (const uint32_t k : pkgs_->active) {
        const auto& P = pkgs_->pkgs[k];
        if (P.side != PackageStreamState::kSideIn) continue;
        const Package& pk = *P.p;
        if (!pk.roomlights || P.drawn != 0 || P.room_lights.empty() || pk.room_night) continue;      // (`night`: they are lanterns - pkg_stream_lamps_near)
        if (pk.room_day && P.night > 0.01f) continue;      // (`day`: by night they are lamps in rooms - pkg_stream_lamps_near)
        const glm::vec3 eye = P.to_home(eye_c);
        const glm::vec4 b = P.boxes[size_t(pk.room_box)];
        if (pkg_levels::rect_distance(eye.x, eye.z, b.x, b.y, b.z, b.w) > pk.room_fade1) continue;
        for (size_t li = 0; li < P.room_lights.size(); ++li) {
            const glm::vec4& l = P.room_lights[li];
            const float dd = glm::distance(eye, glm::vec3(l));
            // (a plot nobody is home in - place_plots.h home - is dark at night, until somebody walks into it)
            if (const int pi = P.room_light_plot[li]; pi >= 0 && P.night > 0.5f && !plots::home(pi) && plots::box_distance(eye, P.plots[size_t(pi)].rlo, P.plots[size_t(pi)].rhi) > 2.0f) continue;
            if (dd >= pk.room_fade1) continue;
            const float w = l.w * (1.0f - glm::smoothstep(pk.room_fade0, pk.room_fade1, dd));
            // (a SPOT - `lightin .. spot`, place_package.h RoomLamp: straight into the lamp list with its axis and cone,
            //  state/lights.h light_list_add_room_spot; without the list's pick - VIBE_OLD_LIGHTS, lp_lamp_pick off - it
            //  goes with the others as an all-round lamp, as before 2026-12-10)
            if (li < P.room_spots.size() && P.room_spots[li].w >= -1.0f && spots) {
                const glm::vec3 ax = glm::normalize(glm::mat3(P.X) * glm::vec3(P.room_spots[li]));
                light_list_add_room_spot(P.to_chart(glm::vec3(l)), w * kRoomLampPower, ax, P.room_cone_in[li], P.room_spots[li].w);
                continue;
            }
            out.push_back(glm::vec4(P.to_chart(glm::vec3(l)), w)); any = true;
        }
    }
    return any;
}

// A PACKAGE THAT ARRIVES WHILE THE GAME RUNS (a server's, fetched into `folder`): its record made and mounted, its
// level-file blocks taken into the level's registry (the whole level parsed again with them), what stands on the ground
// of its shapes' boxes told - the baked ground and the patch terrain's bounds, the grass, the woods' cells -, a slot and
// an index record made. Its sidecar and models then come as any package's: when the eye is within reach.
// 2026-12-10: THE SLOW HALF ON A WORKER - the folder's files read and the level parsed again (0.1 s in a level of 5 000
// places) by places::home_prepare; the frame thread only swaps the registry in (home_commit), tells the ground and makes
// the slot (pkg_arrive_poll). Arrivals queue: one is prepared at a time (each is parsed on top of the one before).
// NOT taken late: its roads (the network is built at start-up), its people (`nav`: the NPC world is populated once, and
// its agents are numbered for the network), the doors of its designs (hung at start-up, named on the wire).
struct VulkanEngine::PackageStreamState::Arrival {
    std::string folder;
    const place_package::Record* rec = nullptr;
    places::Prepared prep;
    bool parsed = false;
    std::string err;
    double worker_ms = 0.0;
};
bool VulkanEngine::pkg_stream_arrive(const std::string& folder) {
    if (!pkgs_) return false;
    pkgs_->arriving.push_back(folder);
    return true;
}
void VulkanEngine::pkg_arrive_poll() {
    PackageStreamState& S = *pkgs_;
    if (S.arrival.valid() && S.arrival.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto t0 = std::chrono::steady_clock::now();
        std::unique_ptr<PackageStreamState::Arrival> A = S.arrival.get();
        if (!A->rec) { log::warnf("[packages] %s: did not arrive - %s", A->folder.c_str(), A->err.c_str()); return; }
        const place_package::Record* r = A->rec;
        if (A->parsed && !places::home_commit(A->prep)) {      // (cannot happen while arrivals are one at a time; then on the spot)
            std::string e;
            places::home_add(r->places_text, &A->prep.changed, &e);
        }
        if (!A->parsed && !r->places_text.empty()) log::warnf("[packages] %s: its places do not parse (%s) - it stands on the ground as it is", r->id.c_str(), A->prep.error.c_str());
        for (const glm::vec4& bx : A->prep.changed) {
            regions_box_changed(bx.x, bx.y, bx.z, bx.w);
            wv_ground_changed(glm::vec2(0.5f * (bx.x + bx.z), 0.5f * (bx.y + bx.w)), 0.5f * glm::length(glm::vec2(bx.z - bx.x, bx.w - bx.y)) + 2.0f);
        }
        if (!A->prep.changed.empty()) wv_nf_invalidate();
        const bool placed = pkg_slot_add(r);
        if (placed) S.pkgs.back().arrived = true;      // (its doors are hung when its sidecar is in: pkg_side_apply)
        if (!r->roads_text.empty()) log::warnf("[packages] %s arrived with roads (%s): NOT built - the road network is made at start-up (docs/ARCHITECTURE.md \"Late arrival: what the roads must provide\")", r->id.c_str(), r->roads_file.c_str());
        S.asked_at = glm::vec3(1e9f);      // (the active set is asked for again)
        log::infof("[packages] %s arrived from %s: %zu ground shapes' boxes told, %s - %.1f ms on a worker (its files, the level of %zu places parsed again), %.2f ms on the frame thread",
                   r->id.c_str(), A->folder.c_str(), A->prep.changed.size(), placed ? "a slot and an index record made" : "NOT placed", A->worker_ms,
                   places::home().all().size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    if (!S.arrival.valid() && !S.arriving.empty()) {
        std::string folder = std::move(S.arriving.front());
        S.arriving.erase(S.arriving.begin());
        S.arrival = std::async(std::launch::async, [folder]() {
            jobs::Background bg;
            const auto t0 = std::chrono::steady_clock::now();
            auto A = std::make_unique<PackageStreamState::Arrival>();
            A->folder = folder;
            A->rec = place_package::add_folder(folder, &A->err);
            if (A->rec && !A->rec->places_text.empty()) A->parsed = places::home_prepare(A->rec->places_text, A->prep);
            A->worker_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            return A;
        });
    }
}

void VulkanEngine::pkg_stream_destroy() {

    if (!pkgs_) return;
    PackageStreamState& S = *pkgs_;
    place_fetch::cancel();      // (a fetch under way stops between two files; a request ends by its timeouts)
    if (S.arrival.valid()) S.arrival.wait();
    for (auto& P : S.pkgs) { if (P.side_job.valid()) P.side_job.wait(); if (P.rest_job.valid()) P.rest_job.wait(); }
    for (auto& P : S.pkgs)
        for (size_t si = 0; si < P.streams.size(); ++si) {
            auto& T = P.streams[si];
            if (T.blast) blast_solids::remove(0x100 + P.slot * 16 + int(si));
            if (T.job.valid()) T.job.wait();
            for (auto* v : { &T.parts, &T.building }) {
                std::vector<CastleMeshGpu> g;
                for (auto& p : *v) g.push_back(p.g);
                destroy_mesh_parts(g);
            }
        }
    for (auto& r : S.retired) destroy_mesh_parts(r.second);
    delete pkgs_;
    pkgs_ = nullptr;
}

// THE PACKAGES AS THE NAVMESH SEES THEM (2026-12-10; people/nav_glue.cpp, src/nav): every package whose sidecar is in and
// whose manifest names a baked navmesh (`navmesh <file>`) - its folder, its frame in the chart, its plot (its own frame),
// and its parked cars (the bake has no cars: they are put on its mesh as obstacles), in the package's frame.
void VulkanEngine::pkg_nav_list(std::vector<PkgNav>& out, bool probes) const {
    out.clear();
    if (!pkgs_) return;
    for (const auto& P : pkgs_->pkgs) {
        if (P.side != PackageStreamState::kSideIn || !P.p) continue;
        const std::string f = P.p->file_of("navmesh");
        if (f.empty()) continue;
        PkgNav n;
        n.id = P.id; n.root = P.root; n.navmesh = f; n.X = P.X;
        n.plot = glm::vec4(P.plot_box.x - P.base.x, P.plot_box.y - P.base.z, P.plot_box.z - P.base.x, P.plot_box.w - P.base.z);
        for (const auto& c : P.cars) n.cars.push_back(glm::vec4(c.pos - P.base, c.yaw));
        // (the line-up check: the tops of its widest colliders one can stand on - 1.5 m or more each way - in the chart)
        std::vector<std::pair<float, glm::vec3>> tops;
        if (probes) for (const collision::AABB& b : P.cols) {
            const glm::vec3 s = b.max - b.min;
            if (s.x >= 1.5f && s.z >= 1.5f) tops.push_back({ -s.x * s.z, P.to_chart(glm::vec3(0.5f * (b.min.x + b.max.x), b.max.y, 0.5f * (b.min.z + b.max.z))) });
        }
        std::sort(tops.begin(), tops.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        for (size_t i = 0; i < tops.size() && i < 40; ++i) n.probes.push_back(tops[i].second);
        out.push_back(std::move(n));
    }
}

// THE PACKAGES AS THE PAINT SEES THEM (2026-12-11; render/paint.cpp, engine/paint.h): every package whose sidecar is in
// and whose manifest names its painted markings (`paint <file>`) - its folder, the file, its frame in the chart.
void VulkanEngine::pkg_paint_list(std::vector<PkgPaint>& out) const {
    out.clear();
    if (!pkgs_) return;
    for (const auto& P : pkgs_->pkgs) {
        if (P.side != PackageStreamState::kSideIn || !P.p) continue;
        const std::string f = P.p->file_of("paint");
        if (f.empty()) continue;
        PkgPaint n;
        n.id = P.id; n.root = P.root; n.file = f; n.X = P.X;
        out.push_back(std::move(n));
    }
}

// THE PACKAGES' TRIANGLES IN A BOX (2026-12-10; people/talk.cpp "A CLEAR VIEW OF THE FACE"): a streamed place keeps no
// triangles in memory once they are on the GPU, and its colliders are boxes for walking (the blender on the bar's
// counter has none). Whoever needs the real surfaces near a point - the talk camera's sight rays - gets them from the
// model files again: the files of the streams that are IN, read on a worker, the triangles that touch lo .. hi kept
// (corners in the chart the engine is in, three a triangle). 40 MB of model is ~0.2 s there; the caller polls the future.
std::future<std::vector<glm::vec3>> VulkanEngine::pkg_triangles_near(glm::vec3 lo, glm::vec3 hi) const {
    struct Job { std::string path; glm::vec3 lo, hi; glm::mat4 X; };      // (lo / hi: in the file's own frame - from the package's base)
    std::vector<Job> jobs;
    if (pkgs_) for (const uint32_t k : pkgs_->active) {
        const auto& P = pkgs_->pkgs[k];
        if (P.side != PackageStreamState::kSideIn || !P.p) continue;
        // (the box in the package's frame: its eight corners taken there)
        glm::vec3 a(1e30f), b(-1e30f);
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 q = glm::vec3(P.Xi * glm::vec4((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z, 1.0f));
            a = glm::min(a, q); b = glm::max(b, q);
        }
        for (size_t si = 0; si < P.streams.size() && si < P.p->streams.size(); ++si)
            if (P.p->streams[si].kind == place_package::Stream::kFile && P.streams[si].stage == PackageStreamState::In) jobs.push_back({ P.streams[si].path, a, b, P.X });
    }
    return std::async(std::launch::async, [jobs = std::move(jobs)]() {
        jobs::Background bg;
        std::vector<glm::vec3> out;
        for (const Job& j : jobs)
            for (const auto& g : game::load_mesh_groups(j.path.c_str())) {
                const game::LevelMesh& m = g.mesh;
                for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
                    const glm::vec3 p0 = m.verts[m.idx[i]].p, p1 = m.verts[m.idx[i + 1]].p, p2 = m.verts[m.idx[i + 2]].p;
                    if (glm::any(glm::greaterThan(glm::min(p0, glm::min(p1, p2)), j.hi)) || glm::any(glm::lessThan(glm::max(p0, glm::max(p1, p2)), j.lo))) continue;
                    for (glm::vec3 p : { p0, p1, p2 }) out.push_back(glm::vec3(j.X * glm::vec4(p, 1.0f)));
                }
            }
        return out;
    });
}

}  // namespace vibe
