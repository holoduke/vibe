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
#include "engine/ground_cover.h"
#include "engine/mesh_lod.h"
#include "engine/world_places.h"
#include "engine/place_package.h"
#include "engine/package_levels.h"
#include "engine/place_index.h"
#include "engine/log.h"
#include "engine/globe.h"
#include "engine/vk_engine/state/environment.h"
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
#include <future>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

npc::VehicleSpace* vspace_ptr();        // (vehicle_space_world.cpp)
// (residential.cpp: a car kind whole in its own frame - body and wheels, one dressed mesh a material)
int   resi_car_kinds();
float resi_car_half_length(int kind);
void  resi_read_car_parts(int kind, std::vector<std::pair<std::string, game::LevelMesh>>& out);

namespace {
using place_package::Material;
using place_package::Package;

bool p_log(const Package& p) { return place_package::hook_names(std::getenv("VIBE_LOG_PLACE"), p.id); }               // VIBE_LOG_PLACE=<id>[,<id>..]: those streamed place packages' streaming and every change of what is drawn of them, with part and triangle counts (`all`: every one)
bool p_no_detail(const Package& p) { return place_package::hook_names(std::getenv("VIBE_PLACE_NO_DETAIL"), p.id); }   // VIBE_PLACE_NO_DETAIL=<id>[,<id>..]: those packages' `detail` files (a building's dressing) are never read
bool p_no_cars(const Package& p) { return place_package::hook_names(std::getenv("VIBE_PLACE_NO_CARS"), p.id); }       // VIBE_PLACE_NO_CARS=<id>[,<id>..]: no parked cars in those packages' bays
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
};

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
    if (sway) {
        m.sway = true; m.tex_albedo = m.tex_normal = -1;
        m.tint = m.fallback = mt->tex >= 0 ? glm::min(mt->tint * 0.46f, glm::vec3(0.86f)) : mt->tint;
        if (mt->tex == -33) m.tex_albedo = m.tex_normal = -32;      // (thatch on a course -> its hanging stalks: the pair of finishes of shaders/thatch_finish.glsl)
    }
    m.relief = 0.0f; m.show_m = show;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    const float tile = sway ? 1.0f : mt->tile;
    for (auto& v : m.verts) { v.p += base; v.u /= tile; v.v /= tile; m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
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
// One file, read and dressed (a worker); `car_kinds`: the car kinds read with it (bits), `boxes`: the parked cars
// for a `carboxes` level.
std::vector<PItem> p_read(const Package* pk, std::string file, std::string path, glm::vec3 base, unsigned car_kinds, std::vector<CarBox> boxes) {
    std::vector<PItem> out;
    // (a sealed package's model is checked here, by the worker that reads it - not at start-up: place_package.h verify_file)
    if (std::string err; pk->sealed() && !place_package::verify_file(*pk, file, &err)) { log::warnf("[packages] %s: refused - %s", pk->id.c_str(), err.c_str()); return out; }
    for (auto& g : game::load_mesh_groups(path.c_str())) {
        if (g.mesh.idx.empty()) continue;
        PItem it; it.mesh = std::move(g.mesh);
        p_dress(*pk, it, g.name, base);
        out.push_back(std::move(it));
    }
    if (out.empty()) return out;
    for (int k = 0; k < resi_car_kinds(); ++k) {
        if (!(car_kinds & (1u << k))) continue;
        std::vector<std::pair<std::string, game::LevelMesh>> parts;
        resi_read_car_parts(k, parts);
        for (auto& p : parts) { PItem it; it.car = k; it.mat = p.first; it.mesh = std::move(p.second); out.push_back(std::move(it)); }
    }
    p_make_lods(out);
    p_car_boxes(boxes, out);
    return out;
}
}  // namespace

struct VulkanEngine::PackageStreamState {
    enum Stage { Out, Reading, Building, In };
    // mask: bit i = drawn at level i; bit 8 + j = drawn with detail j
    struct Part { CastleMeshGpu g; uint32_t mask; int car; bool paint; int glow; glm::vec3 own, night_v; };
    struct Stream {
        std::string path;
        Stage stage = Out;
        std::future<std::vector<PItem>> job;
        std::vector<PItem> items;
        size_t next = 0;
        std::vector<Part> parts, building;
        size_t tris = 0;
        bool warned = false;
        double t_asked = 0.0;
    };
    struct Car { glm::vec3 pos; float yaw; int kind; glm::vec3 paint; glm::vec3 lo, hi; bool on; uint32_t first, count; int paint_i; };
    struct Pkg {
        const Package* p = nullptr;
        glm::vec3 base{0.0f};
        bool col_ok = false, log = false, no_detail = false;
        int force = -1;
        std::vector<glm::vec4> boxes;                   // the manifest's boxes in the world: x0, z0, x1, z1 ([0] the plot)
        std::vector<glm::vec3> lamps;                   // `light`: night
        std::vector<glm::vec4> room_lights;             // `lightin` (position, strength)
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
    };
    std::vector<Pkg> pkgs;
    // WHICH OF THEM ARE POLLED: the ones the index (engine/place_index.h: by sector) says are within reach of the
    // eye - asked again when the eye has moved kStride. Everything a frame costs goes over `active`, never `pkgs`.
    place_index::Index index;
    std::vector<uint32_t> active, was_active;           // slots of pkgs
    glm::vec3 asked_at{1e9f};
    bool asked_home = false;
    Package ghost;                                      // (VIBE_BENCH_PLACES: the made-up packages' one manifest)
    bool cost_log = false;
    double cost_ns = 0.0; int cost_frames = 0; size_t cost_active = 0;
    uint32_t next_car_key = 0x810000u;                  // (Shoreside's are from 0x800000)
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;

    static float box_distance(const Pkg& P, int box, glm::vec3 eye) {
        const glm::vec4 b = P.boxes[size_t(box)];
        const float d = pkg_levels::rect_distance(eye.x, eye.z, b.x, b.y, b.z, b.w);
        const place_package::Box& B = P.p->boxes[size_t(box)];
        return B.has_top ? glm::length(glm::vec2(d, std::max(eye.y - (P.base.y + B.top), 0.0f))) : d;
    }
};

void VulkanEngine::pkg_stream_init() {
    if (pkgs_) return;
    pkgs_ = new PackageStreamState();
    PackageStreamState& S = *pkgs_;
    for (const Package& pk : place_package::active()) {
        if (!pk.streamed()) continue;
        const places::Place* pl = places::home().find(pk.id);
        if (!pl || !pl->has_at || (!pk.plot_given && pl->shape != places::Shape::Rect && pl->shape != places::Shape::Disc)) {
            log::warnf("[packages] %s: no place `%s` with an `at` and a rect or disc outline (or a `box plot` in the manifest) - not placed", pk.id.c_str(), pk.id.c_str());
            continue;
        }
        PackageStreamState::Pkg P;
        P.p = &pk; P.base = pl->at;
        P.log = p_log(pk); P.no_detail = p_no_detail(pk); P.force = p_force(pk);
        if (P.force >= int(pk.levels.size())) P.force = int(pk.levels.size()) - 1;
        const glm::vec3 b = P.base;
        for (const place_package::Box& B : pk.boxes) P.boxes.push_back(glm::vec4(b.x + B.x0, b.z + B.z0, b.x + B.x1, b.z + B.z1));
        if (!pk.plot_given) P.boxes[0] = pl->shape == places::Shape::Rect ? pl->a : glm::vec4(pl->a.x - pl->a.z, pl->a.y - pl->a.z, pl->a.x + pl->a.z, pl->a.y + pl->a.z);
        P.streams.resize(pk.streams.size());
        for (size_t i = 0; i < pk.streams.size(); ++i) P.streams[i].path = res::resolve(pk.uri(pk.streams[i].file));
        int shelters = 0, pads = 0, plants = 0, cuts = 0; size_t boxes = 0;
        const bool no_cars = !pk.parked.on || p_no_cars(pk);
        std::vector<cover::Strip> decks;
        for (const std::string& c : pk.cols) {
            const res::Blob blob = res::read(pk.uri(c));
            if (!blob.ok) { log::warnf("[packages] %s: %s", pk.id.c_str(), blob.error.c_str()); continue; }
            P.col_ok = true;
            const std::string_view t = blob.text();
            size_t a = 0;
            while (a < t.size()) {
                size_t e = t.find('\n', a);
                if (e == std::string_view::npos) e = t.size();
                const std::string ln(t.substr(a, e - a));
                a = e + 1;
                const char* line = ln.c_str();
                glm::vec3 p, q; float h0 = 0.0f, h1 = 0.0f, yaw = 0.0f, toward = 0.0f, clear = 0.0f;
                if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) { world_.aabbs.push_back({ b + glm::min(p, q), b + glm::max(p, q) }); ++boxes; }
                else if (std::sscanf(line, "lightin %f %f %f %f", &p.x, &p.y, &p.z, &h0) >= 3) P.room_lights.push_back(glm::vec4(b + p, h0 > 0.0f ? h0 : 0.8f));
                else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) { if (!pk.lamps_code) P.lamps.push_back(b + p); }      // (`lamps code`: the place's own code lights them - the beach's lamps are small lights of their kinds)
                else if (std::sscanf(line, "shelter %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &clear) >= 5) { shelters_.push_back({ glm::vec2(b.x + p.x, b.z + p.z), glm::vec2(b.x + q.x, b.z + q.z), b.y + h0, clear }); ++shelters; }
                else if (std::sscanf(line, "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) {
                    drive_pads_.push_back({ b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z, b.y + h0, b.y + h1 }); ++pads;
                    paved_colliders(world_.aabbs, b, p.x, p.z, q.x, q.z, h0, h1, -0.7f);      // (the paving is solid: rocket.cpp paved_colliders)
                }
                else if (std::sscanf(line, "nograss %f %f %f %f", &p.x, &p.z, &q.x, &q.z) == 4) { home_grass_cuts_.push_back(glm::vec4(b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z)); ++cuts; }
                else if (std::sscanf(line, "bay %f %f %f %f %f", &p.x, &p.y, &p.z, &yaw, &toward) == 5) {
                    const int i = int(P.bays++);
                    if (no_cars || !pkg_levels::bay_taken(i, toward, pk.parked.take_far, pk.parked.take_near)) continue;
                    const pkg_levels::BayCar bc = pkg_levels::bay_car(i, resi_car_kinds(), int(std::size(kPaints)));
                    PackageStreamState::Car c{};
                    c.pos = b + p; c.yaw = yaw + (bc.backed ? 3.14159265f : 0.0f);
                    c.kind = bc.kind; c.paint_i = bc.paint; c.paint = kPaints[bc.paint];
                    const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
                    const glm::vec3 half = glm::abs(f) * resi_car_half_length(c.kind) + glm::abs(glm::vec3(f.z, 0.0f, -f.x)) * 0.92f;
                    c.lo = c.pos - half; c.hi = c.pos + half + glm::vec3(0.0f, 1.5f, 0.0f);
                    world_.aabbs.push_back({ c.lo + glm::vec3(0.0f, 0.15f, 0.0f), c.hi });
                    P.cars.push_back(c);
                }
                else if (garden_line(line, b)) ++plants;        // (trees in islands, planters: garden_world.cpp)
                else if (cover::Strip st; cover::parse_line(line, b, st)) decks.push_back(st);
            }
        }
        if (!decks.empty()) cover::home().set(pk.id, decks);
        P.car_key = S.next_car_key; S.next_car_key += uint32_t(P.cars.size());
        log::infof("[packages] %s at (%.0f, %.1f, %.0f), streamed in %zu levels from %zu files: %zu colliders, %zu lamps outside, %zu inside, %d roofs, %d pads, %d garden lines, %zu walks, %d no-grass boxes, %zu bays with %zu parked cars",
                   pk.id.c_str(), double(b.x), double(b.y), double(b.z), pk.levels.size(), pk.streams.size(), boxes, P.lamps.size(), P.room_lights.size(), shelters, pads, plants, decks.size(), cuts, P.bays, P.cars.size());
        if (pk.implicit) log::infof("[packages] %s: no far stand-in - beyond %.0f m it is not drawn (vibe_placepack %s writes one)", pk.id.c_str(), double(place_package::kModelFree), pk.root.c_str());
        float reach = 0.0f;
        for (const place_package::Stream& M : pk.streams) reach = std::max(reach, M.free_m);
        S.index.add({ pk.id, P.boxes[0], reach, int(S.pkgs.size()) });
        S.pkgs.push_back(std::move(P));
    }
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
            P.p = &G; P.base = glm::vec3(c.x, 0.0f, c.y);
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
    const auto t_poll = std::chrono::steady_clock::now();
    const bool in_home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const float night = glm::clamp(env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg), 0.0f, 1.0f);
    auto now_s = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    using Stage = PackageStreamState::Stage;
    // THE ACTIVE SET: asked of the index when the eye has moved (or the chart changed). The slots that left it are
    // polled once more as "out of reach", so that whatever they still hold is given back (a jump by the travel menu).
    // In another chart than home's nothing is active: the places' coordinates are home's (as the level's own places).
    if (in_home != S.asked_home || glm::distance(glm::vec2(eye.x, eye.z), glm::vec2(S.asked_at.x, S.asked_at.z)) > place_index::kStride) {
        S.asked_home = in_home; S.asked_at = eye;
        std::vector<uint32_t> old;
        old.swap(S.active);
        std::vector<uint32_t> hits;
        if (in_home) S.index.within(globe::current(), double(eye.x), double(eye.z), hits);
        for (const uint32_t k : hits) S.active.push_back(uint32_t(S.index.at(k).ref));
        // (forced levels are active wherever the eye is: VIBE_PLACE_LOD)
        for (size_t i = 0; i < S.pkgs.size() && i < 64; ++i) if (S.pkgs[i].force >= 0 && in_home && std::find(S.active.begin(), S.active.end(), uint32_t(i)) == S.active.end()) S.active.push_back(uint32_t(i));
        std::sort(S.active.begin(), S.active.end());
        // (what left, and what was still leaving and has not come back)
        old.insert(old.end(), S.was_active.begin(), S.was_active.end());
        std::sort(old.begin(), old.end());
        old.erase(std::unique(old.begin(), old.end()), old.end());
        S.was_active.clear();
        std::set_difference(old.begin(), old.end(), S.active.begin(), S.active.end(), std::back_inserter(S.was_active));
    }
    // (a slot that left stays on the list until all it held is given back - a file may still be on its worker)
    S.was_active.erase(std::remove_if(S.was_active.begin(), S.was_active.end(), [&](uint32_t k) {
        const auto& P = S.pkgs[k];
        if (P.drawn >= 0 || P.cars_in_space) return false;
        for (const auto& T : P.streams) if (T.stage != Stage::Out) return false;
        return true; }), S.was_active.end());
    const size_t n_active = S.active.size();
    for (size_t ai = 0; ai < n_active + S.was_active.size(); ++ai) {
        const bool home = in_home && ai < n_active;      // (a slot that left the set: as far as can be)
        PackageStreamState::Pkg& P = S.pkgs[ai < n_active ? S.active[ai] : S.was_active[ai - n_active]];
        const Package& pk = *P.p;
        const float d = !home ? 1e9f : P.force == 0 ? 0.0f : PackageStreamState::box_distance(P, 0, eye);
        // One file's life: asked for within `read`, made into GPU parts a few a frame, given back beyond `free`.
        // Returns true on the frame it came in or went.
        auto step = [&](size_t si, float dist) {
            PackageStreamState::Stream& T = P.streams[si];
            const place_package::Stream& M = pk.streams[si];
            switch (T.stage) {
            case Stage::Out:
                if (dist < M.read && !T.warned) {
                    unsigned kinds = 0;
                    std::vector<CarBox> boxes;
                    if (pk.parked.on && pk.parked.stream == int(si)) {
                        bool want_boxes = false;
                        for (const auto& L : pk.levels) want_boxes = want_boxes || L.carboxes;
                        for (const auto& c : P.cars) { kinds |= 1u << c.kind; if (want_boxes) boxes.push_back({ c.pos, c.yaw, resi_car_half_length(c.kind), c.paint_i, c.paint }); }
                    }
                    if (T.path.empty()) { log::warnf("[packages] %s: %s not there", pk.id.c_str(), M.file.c_str()); T.warned = true; return false; }
                    T.t_asked = now_s();
                    T.job = std::async(std::launch::async, [p = &pk, file = M.file, path = T.path, base = P.base, kinds, boxes = std::move(boxes)]() { jobs::Background bg; return p_read(p, file, path, base, kinds, boxes); });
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
                    destroy_mesh_parts(g); T.building.clear(); T.items.clear(); T.stage = Stage::Out; return false;
                }
                const FrameBudget fb(2.0);                 // (6 parts a frame, and no more than 2 ms of them - the first always: engine/frame_budget.h)
                for (int k = 0; k < 6 && T.next < T.items.size() && (k == 0 || !fb.spent()); ++k, ++T.next) {
                    PItem& it = T.items[T.next];
                    if (it.mesh.idx.empty()) continue;
                    if (it.has_lods) stash_mesh_lods(reinterpret_cast<const Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size(), std::move(it.lods));
                    std::vector<CastleMeshGpu> one;
                    one.push_back(make_mesh_part(it.mesh));
                    build_mesh_part_blas(one);
                    uint32_t mask = 0;
                    if (it.carbox) { for (size_t l = 0; l < pk.levels.size(); ++l) if (pk.levels[l].carboxes) mask |= 1u << l; }
                    else if (it.car < 0) {
                        auto drawn_by = [&](const std::vector<place_package::DrawRef>& dr) { for (const auto& r : dr) if (r.stream == int(si) && (r.set == "*" || r.set == it.set)) return true; return false; };
                        for (size_t l = 0; l < pk.levels.size(); ++l) if (drawn_by(pk.levels[l].draw)) mask |= 1u << l;
                        for (size_t l = 0; l < pk.details.size(); ++l) if (drawn_by(pk.details[l].draw)) mask |= 1u << (8 + l);
                    }
                    T.building.push_back({ one[0], mask, it.car, it.mat == "s_paint", it.mt ? it.mt->night : 0, glm::vec3(one[0].emissive), it.mt ? it.mt->night_v : glm::vec3(0.0f) });
                    if (it.car < 0) T.tris += it.mesh.idx.size() / 3;
                }
                if (T.next < T.items.size()) return false;
                T.parts = std::move(T.building); T.building.clear(); T.items.clear(); T.items.shrink_to_fit();
                T.stage = Stage::In;
                log::infof("[place %s] %s is in: %zu parts, %zu triangles, %.2f s after it was asked for (%.0f m)", pk.id.c_str(), M.name.c_str(), T.parts.size(), T.tris, now_s() - T.t_asked, double(dist));
                return true; }
            case Stage::In:
                if (dist > M.free_m) {
                    std::vector<CastleMeshGpu> g; for (auto& p : T.parts) g.push_back(p.g);
                    T.parts.clear();
                    if (!g.empty()) S.retired.emplace_back(12, std::move(g));
                    T.stage = Stage::Out;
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
            float dist = M.box == 0 ? d : (home ? PackageStreamState::box_distance(P, M.box, eye) : 1e9f);
            if (M.after >= 0 && (P.streams[size_t(M.after)].stage != Stage::In || P.no_detail || P.force > 0)) dist = 1e9f;
            const bool ch = step(si, dist);
            changed |= ch;
            if (ch && pk.parked.on && pk.parked.stream == int(si)) {
                // the parked cars: each a copy of its kind's parts with its own matrix and paint
                const bool in = P.streams[si].stage == Stage::In;
                P.car_insts.clear();
                for (auto& c : P.cars) {
                    c.first = uint32_t(P.car_insts.size()); c.on = false; c.count = 0;
                    if (!in) continue;
                    const glm::mat4 X = glm::rotate(glm::translate(glm::mat4(1.0f), c.pos), -c.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
                    for (const auto& pr : P.streams[si].parts) {
                        if (pr.car != c.kind) continue;
                        CastleMeshGpu g = pr.g;
                        g.xf = X; g.xf_prev = X; g.bmin = c.lo; g.bmax = c.hi;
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
            if (in && pkg_levels::shown((P.details_on >> k) & 1u, home ? PackageStreamState::box_distance(P, D.box, eye) : 1e9f, D.in, D.out)) det |= 1u << k;
        }
        if (drawn != P.drawn || det != P.details_on) { P.drawn = drawn; P.details_on = det; changed = true; }
        const bool cars_on = drawn >= 0 && pk.levels[size_t(drawn)].cars;
        for (auto& c : P.cars) {
            const bool on = cars_on && c.count > 0;       // (every car while its level is drawn: measured at the shopping centre, the 31 beyond 60 m cost 0.07 ms - their index levels and the batcher see to it)
            if (on != c.on) { c.on = on; changed = true; }
        }
        if (changed) {
            ++hw_gen_;
            P.night = -1.0f;
            P.now.clear();
            if (drawn >= 0) {
                const uint32_t want = (1u << drawn) | (det << 8);
                for (const auto& T : P.streams)
                    if (T.stage == Stage::In) for (const auto& p : T.parts) if (p.mask & want) P.now.push_back(&p.g);
                for (const auto& c : P.cars)
                    if (c.on) for (uint32_t i = 0; i < c.count && c.first + i < P.car_insts.size(); ++i) P.now.push_back(&P.car_insts[c.first + i]);
            }
            if (P.log) {
                size_t tr = 0; int cars = 0;
                for (const CastleMeshGpu* g : P.now) tr += g->mesh.index_count / 3;
                for (const auto& c : P.cars) cars += c.on ? 1 : 0;
                std::string dn;
                for (size_t k = 0; k < pk.details.size(); ++k) if ((det >> k) & 1u) dn += " + " + pk.details[k].name;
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
                    else if (p.glow == Material::kLamp) p.g.emissive = glm::vec4(p.own * glm::mix(p.night_v.x, p.night_v.y, night), 1.25f);      // (a lamp that is off is a pale lens: residential.cpp)
                }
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
    if (!pkgs_ || !globe::current().home) return;
    for (const uint32_t k : pkgs_->active) { const auto& P = pkgs_->pkgs[k]; out.insert(out.end(), P.now.begin(), P.now.end()); }
}

void VulkanEngine::pkg_stream_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!pkgs_ || !globe::current().home) return;
    for (const uint32_t k : pkgs_->active) {
        const auto& P = pkgs_->pkgs[k];
        if (PackageStreamState::box_distance(P, 0, eye) > reach) continue;
        for (const glm::vec3& p : P.lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
        // (`roomlights .. night`: the lamps inside as lanterns, only at night, while the nearest level is drawn - a yard's cabins)
        if (P.p->roomlights && P.p->room_night && P.drawn == 0)
            for (const glm::vec4& p : P.room_lights) if (glm::distance(glm::vec3(p), eye) < std::min(reach, P.p->room_fade1)) out.push_back(glm::vec3(p));
    }
}

// The lamps inside (`roomlights`), day and night, while the nearest level is drawn: each fades out between the
// manifest's two distances. Returns whether it added any.
bool VulkanEngine::pkg_stream_room_lights(glm::vec3 eye, std::vector<glm::vec4>& out) const {
    if (!pkgs_ || !globe::current().home) return false;
    bool any = false;
    for (const uint32_t k : pkgs_->active) {
        const auto& P = pkgs_->pkgs[k];
        const Package& pk = *P.p;
        if (!pk.roomlights || P.drawn != 0 || P.room_lights.empty() || pk.room_night) continue;      // (`night`: they are lanterns - pkg_stream_lamps_near)
        const glm::vec4 b = P.boxes[size_t(pk.room_box)];
        if (pkg_levels::rect_distance(eye.x, eye.z, b.x, b.y, b.z, b.w) > pk.room_fade1) continue;
        for (const glm::vec4& l : P.room_lights) {
            const float dd = glm::distance(eye, glm::vec3(l));
            if (dd < pk.room_fade1) { out.push_back(glm::vec4(glm::vec3(l), l.w * (1.0f - glm::smoothstep(pk.room_fade0, pk.room_fade1, dd)))); any = true; }
        }
    }
    return any;
}

void VulkanEngine::pkg_stream_destroy() {
    if (!pkgs_) return;
    PackageStreamState& S = *pkgs_;
    for (auto& P : S.pkgs)
        for (auto& T : P.streams) {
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

}  // namespace vibe
