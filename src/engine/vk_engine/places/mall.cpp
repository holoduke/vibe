// KESTREL COURT in the game (2026-12-09): the shopping centre by the interchange - a mall of 120 m x 64 m with a
// glass entrance, a concourse, twelve shop fronts, a food court and a loading dock, a car park of 300 bays, a
// pylon sign. Where it is and the rules of what is drawn at which distance: engine/mall.h; its ground:
// assets/world/home.places `mall`, `mall_paving`; its road from the coast road: engine/highway.cpp
// build_mall_road; the models: tools/mall/make_mall.py -> assets/mall.
//
//   mall_init          at start-up, from mall.col (a few kilobytes): colliders (into the level's own list - a
//                      walker, a car and the server find the place solid at any distance), lamps, roofs, pads,
//                      planting, and which bays have a car
//   mall_poll          every frame. NOTHING OF THE MODELS IS MADE AT START-UP - three files, each read on a
//                      worker when the eye comes near and given back beyond (mall.h kFarRead .. kInsideFree):
//                        mall_far.mesh   the far model (a few boxes, the glass as lit bands), within 7 km
//                        mall.mesh       the near model (the shell `s.`, the car park's furniture `p.` - each
//                                        group with its own distance, `@<metres>`) and the mid model (`l1.`:
//                                        plain walls, lit quads, the big signs), within 900 m
//                        mall_in.mesh    the shops' dressing and the concourse's furniture (`i.`), within
//                                        180 m of the building
//                      WHAT IS DRAWN goes by the distance to the plot (mall.h pick_level, slack both ways):
//                      the near model within 170 m, the mid model to 650 m, the far model beyond; the dressing
//                      within 75 m of the building; the parked cars with the near model. What is not drawn is
//                      not in the ray-tracing structure either.
//   mall_parts / mall_lamps_near / mall_room_lights    drawn and traced; the car park's masts at night; the
//                      lamps inside (day and night, each fading out between 60 and 90 m)
//   THE PARKED CARS    the game's own car models in about two bays in five (more of them near the doors):
//                      copies of a kind's parts (residential.cpp reads a kind), solid, and standing in the one
//                      space of all vehicles (npc/vehicle_space.h) as parked while the model is in
//
// A group of the models is "<set>.<material>[@<metres>]": the material is looked up in kMMats, the suffix is
// LevelMesh::show_m (fine detail, drawn only that near).
// AT NIGHT: the signs are self-lit (dimmed by day by the renderer); the lit quads of the mid and far models
// and the walls and ceilings inside glow; the lamp heads grow to their night strength.
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/jobs.h"
#include "engine/frame_budget.h"
#include "engine/mesh_lod.h"
#include "engine/world_places.h"
#include "engine/mall.h"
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
enum Set : int { kShell = 0, kProps = 1, kMidSet = 2, kFarSet = 3, kInside = 4, kCars = 5 };
enum Glow : int { kNone = 0, kWindow = 1, kRoom = 2, kLamp = 3 };

bool m_off() { static const bool off = std::getenv("VIBE_NO_MALL") != nullptr; return off; }       // VIBE_NO_MALL=1: no shopping centre and no road to it (the terrace stays)
bool m_log() { static const bool on = std::getenv("VIBE_LOG_MALL") != nullptr; return on; }        // VIBE_LOG_MALL=1: the shopping centre's streaming and every change of what is drawn of it, with part and triangle counts
bool m_no_inside() { static const bool on = std::getenv("VIBE_MALL_NO_INSIDE") != nullptr; return on; }      // VIBE_MALL_NO_INSIDE=1: the shops' dressing is never read
int  m_force() { static const int v = [] { const char* e = std::getenv("VIBE_MALL_LOD"); return e ? std::clamp(std::atoi(e), 0, 2) : -1; }(); return v; }      // VIBE_MALL_LOD=0|1|2: the shopping centre at that level whatever the distance (near, mid, far)

struct MMat { const char* name; int tex; glm::vec3 tint; float tile; glm::vec3 emissive; bool full_emissive, by_day; };
// Slots: 24 concrete, 26 oak, 29 fabric, 37 brick, 38 asphalt, 39 checker tile, 40 ribbed cladding, 41 pavers,
// 42 subway tile, 48 plaster, 49 ceiling tile, 50 leather, 51 painted metal, 52 veneer; -1 painted, -2 bare
// steel, -3 glass, -4 chrome. No texture of its own: every surface is one the game already has.
const MMat kMMats[] = {
    // the car park
    { "asph",      38, { 0.78f, 0.78f, 0.80f }, 3.0f, {}, false, false },
    { "paver",     41, { 0.96f, 0.94f, 0.90f }, 1.8f, {}, false, false },
    { "kerb",      24, { 0.92f, 0.92f, 0.90f }, 2.0f, {}, false, false },
    { "conc",      24, { 0.88f, 0.88f, 0.86f }, 2.5f, {}, false, false },
    { "conc_p",    24, { 1.05f, 1.03f, 0.98f }, 1.5f, {}, false, false },
    { "line",      -1, { 0.80f, 0.80f, 0.76f }, 1.0f, {}, false, false },
    { "line_y",    -1, { 0.84f, 0.62f, 0.06f }, 1.0f, {}, false, false },
    { "line_b",    -1, { 0.06f, 0.20f, 0.52f }, 1.0f, {}, false, false },
    { "green",     -1, { 0.070f, 0.052f, 0.036f }, 1.0f, {}, false, false },       // (an island's mulch)
    { "soil",      -1, { 0.050f, 0.038f, 0.028f }, 1.0f, {}, false, false },
    { "pot",       -1, { 0.36f, 0.36f, 0.35f }, 1.0f, {}, false, false },
    // the shell
    { "brick",     37, { 0.92f, 0.86f, 0.80f }, 1.6f, {}, false, false },
    { "clad",      40, { 0.86f, 0.87f, 0.86f }, 2.0f, {}, false, false },
    { "clad_d",    40, { 0.20f, 0.22f, 0.25f }, 2.0f, {}, false, false },
    { "roof",      -1, { 0.17f, 0.17f, 0.18f }, 1.0f, {}, false, false },
    { "coping",    -2, { 0.66f, 0.67f, 0.68f }, 1.0f, {}, false, false },
    { "steel",     -2, { 0.60f, 0.61f, 0.63f }, 1.0f, {}, false, false },
    { "metal_d",   51, { 0.13f, 0.135f, 0.14f }, 1.0f, {}, false, false },
    { "frame",     -1, { 0.075f, 0.08f, 0.085f }, 1.0f, {}, false, false },
    { "door_g",    40, { 0.50f, 0.52f, 0.54f }, 0.9f, {}, false, false },
    { "plant_g",   40, { 0.62f, 0.64f, 0.64f }, 1.2f, {}, false, false },
    { "plant_d",   -1, { 0.16f, 0.17f, 0.18f }, 1.0f, {}, false, false },
    { "glass",     -3, { 0.055f, 0.085f, 0.095f }, 1.0f, {}, false, false },
    { "glass_r",   -3, { 0.075f, 0.105f, 0.115f }, 1.0f, {}, false, false },
    { "glass_i",   -3, { 0.085f, 0.105f, 0.11f }, 1.0f, {}, false, false },
    { "win_lit",   -1, { 0.050f, 0.070f, 0.090f }, 1.0f, {}, false, false },       // (the coarse models' glass: dark by day, glows at night - mall_poll)
    { "win_in",    -1, { 0.30f, 0.29f, 0.26f }, 1.0f, {}, false, false },          // (the hall seen through the porch at the mid level)
    { "black",     -1, { 0.022f, 0.022f, 0.024f }, 1.0f, {}, false, false },
    { "chrome",    -4, { 0.70f, 0.71f, 0.73f }, 1.0f, {}, false, false },
    { "lamp",      -1, { 1.0f, 0.95f, 0.84f }, 1.0f, { 3.4f, 3.2f, 2.7f }, true, false },
    { "lamp_in",   -1, { 1.0f, 0.96f, 0.88f }, 1.0f, { 2.6f, 2.5f, 2.2f }, true, true },
    // signs: self-lit (the renderer dims a lit part to a coloured panel by day); `_d`: indoors, as bright by day
    { "sign_w",    -1, { 1.00f, 0.98f, 0.92f }, 1.0f, { 2.6f, 2.5f, 2.3f }, true, false },
    { "sign_y",    -1, { 1.00f, 0.78f, 0.16f }, 1.0f, { 2.8f, 2.0f, 0.4f }, true, false },
    { "sign_o",    -1, { 1.00f, 0.42f, 0.08f }, 1.0f, { 2.8f, 1.1f, 0.2f }, true, false },
    { "sign_w_d",  -1, { 1.00f, 0.98f, 0.92f }, 1.0f, { 1.5f, 1.45f, 1.35f }, true, true },
    { "sign_y_d",  -1, { 1.00f, 0.78f, 0.16f }, 1.0f, { 1.6f, 1.2f, 0.25f }, true, true },
    { "sign_o_d",  -1, { 1.00f, 0.42f, 0.08f }, 1.0f, { 1.6f, 0.65f, 0.12f }, true, true },
    { "screen_lit", -1, { 0.60f, 0.72f, 0.80f }, 1.0f, { 0.9f, 1.05f, 1.2f }, true, true },
    { "screen",    -1, { 0.012f, 0.012f, 0.014f }, 1.0f, {}, false, false },
    // the shops' fascia colours (invented liveries)
    { "panel_a",   -1, { 0.52f, 0.05f, 0.06f }, 1.0f, {}, false, false },
    { "panel_b",   -1, { 0.05f, 0.16f, 0.40f }, 1.0f, {}, false, false },
    { "panel_c",   -1, { 0.04f, 0.26f, 0.22f }, 1.0f, {}, false, false },
    { "panel_d",   -1, { 0.60f, 0.26f, 0.03f }, 1.0f, {}, false, false },
    { "panel_e",   -1, { 0.22f, 0.10f, 0.30f }, 1.0f, {}, false, false },
    { "panel_f",   -1, { 0.10f, 0.34f, 0.52f }, 1.0f, {}, false, false },
    { "panel_k",   -1, { 0.035f, 0.037f, 0.042f }, 1.0f, {}, false, false },
    // inside (walls, ceilings and floors carry a little light of their own, more at night: the lamps are on)
    { "floor",     39, { 0.92f, 0.91f, 0.88f }, 2.4f, { 0.07f, 0.07f, 0.065f }, false, false },
    { "floor_b",   24, { 0.40f, 0.40f, 0.40f }, 2.0f, { 0.02f, 0.02f, 0.02f }, false, false },
    { "floor_s",   26, { 0.98f, 0.90f, 0.78f }, 1.8f, { 0.06f, 0.05f, 0.035f }, false, false },
    { "floor_w",   42, { 0.96f, 0.96f, 0.94f }, 1.6f, { 0.07f, 0.07f, 0.07f }, false, false },
    { "wall_in",   48, { 0.84f, 0.82f, 0.77f }, 2.0f, { 0.15f, 0.145f, 0.13f }, false, false },
    { "ceil",      49, { 0.88f, 0.88f, 0.86f }, 1.2f, { 0.20f, 0.195f, 0.18f }, false, false },
    { "tile_w",    42, { 1.02f, 1.02f, 1.02f }, 1.2f, { 0.10f, 0.10f, 0.10f }, false, false },
    { "shelf",     -1, { 0.82f, 0.82f, 0.80f }, 1.0f, { 0.05f, 0.05f, 0.05f }, false, false },
    { "veneer",    52, { 0.95f, 0.90f, 0.82f }, 0.8f, { 0.03f, 0.027f, 0.022f }, false, false },
    { "wood",      26, { 0.92f, 0.82f, 0.66f }, 1.2f, { 0.02f, 0.018f, 0.014f }, false, false },
    { "worktop",   -1, { 0.10f, 0.10f, 0.105f }, 1.0f, {}, false, false },
    { "leather",   50, { 0.50f, 0.34f, 0.22f }, 0.6f, { 0.015f, 0.01f, 0.007f }, false, false },
    { "fab_a",     29, { 0.26f, 0.36f, 0.46f }, 0.45f, { 0.012f, 0.016f, 0.02f }, false, false },
    { "fab_b",     29, { 0.50f, 0.20f, 0.14f }, 0.45f, { 0.02f, 0.01f, 0.007f }, false, false },
    { "fab_c",     29, { 0.50f, 0.47f, 0.38f }, 0.45f, { 0.02f, 0.019f, 0.015f }, false, false },
    { "manq",      -1, { 0.80f, 0.79f, 0.76f }, 1.0f, { 0.04f, 0.04f, 0.038f }, false, false },
    { "goods_r",   -1, { 0.58f, 0.07f, 0.06f }, 1.0f, { 0.03f, 0.004f, 0.003f }, false, false },
    { "goods_b",   -1, { 0.07f, 0.18f, 0.50f }, 1.0f, { 0.004f, 0.01f, 0.03f }, false, false },
    { "goods_g",   -1, { 0.10f, 0.38f, 0.16f }, 1.0f, { 0.005f, 0.02f, 0.008f }, false, false },
    { "goods_y",   -1, { 0.80f, 0.60f, 0.08f }, 1.0f, { 0.04f, 0.03f, 0.004f }, false, false },
    { "goods_k",   -1, { 0.045f, 0.045f, 0.05f }, 1.0f, {}, false, false },
    { "goods_w",   -1, { 0.84f, 0.83f, 0.80f }, 1.0f, { 0.04f, 0.04f, 0.04f }, false, false },
};
const glm::vec3 kWindowGlow(2.2f, 1.75f, 1.05f);      // (the coarse models' glass at night: a lit shop seen from far)
const glm::vec3 kRoomGlow(0.70f, 0.62f, 0.46f);       // (the walls and ceilings inside at night, on top of their own)

struct MItem {
    game::LevelMesh mesh;
    int set = kShell, car = -1;
    std::string mat;
    vibe::MeshLods lods;
    bool has_lods = false;
};

// A group "<set>.<material>[@<metres>]": its set, its material, its place in the world.
void m_dress(MItem& it, const std::string& name, glm::vec3 base) {
    const size_t dot = name.find('.');
    const std::string pre = dot == std::string::npos ? std::string("s") : name.substr(0, dot);
    std::string mat = dot == std::string::npos ? name : name.substr(dot + 1);
    it.set = pre == "p" ? kProps : pre == "l1" ? kMidSet : pre == "l2" ? kFarSet : pre == "i" ? kInside : kShell;
    float show = 0.0f;
    const size_t at = mat.find('@'); if (at != std::string::npos) { show = float(std::atof(mat.c_str() + at + 1)); mat.resize(at); }
    it.mat = mat;
    static const MMat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false, false };
    const MMat* mt = &kDefault;
    for (const MMat& k : kMMats) if (mat == k.name) { mt = &k; break; }
    game::LevelMesh& m = it.mesh;
    m.tex_albedo = m.tex_normal = mt->tex;
    m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
    m.emissive = mt->emissive; m.full_emissive = mt->full_emissive; m.lit_by_day = mt->by_day;
    m.relief = 0.0f; m.show_m = show;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (auto& v : m.verts) { v.p += base; v.u /= mt->tile; v.v /= mt->tile; m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}
// The levels of detail on the reading worker (as residential.cpp r_make_lods: not on the frame thread).
void m_make_lods(std::vector<MItem>& items) {
    static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    if (no_lod) return;
    for (MItem& it : items) {
        if (it.mesh.idx.size() < 600 || it.mesh.sway || it.mesh.tex_albedo == -3 || it.mesh.full_emissive) continue;
        if (it.mat.rfind("line", 0) == 0) { it.has_lods = true; continue; }      // (no levels handed on: the bays' lines: 10 cm strips - a simplifier folds them away at the first level; their own distance cuts them)
        it.lods = vibe::build_mesh_lods_cached(reinterpret_cast<const vibe::Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size());
        it.has_lods = true;
    }
}
// THE PARKED CARS OF THE MID MODEL: every car as two boxes (body, cabin) where it stands, merged by paint - nine
// parts for the whole car park. A car park seen from 300 m is a field of coloured dots, not empty asphalt.
struct CarBox { glm::vec3 pos; float yaw, half_l; int paint; glm::vec3 colour; };
void m_obox(game::LevelMesh& m, glm::vec3 c, glm::vec3 f, glm::vec3 s, float hl, float hw, float y0, float y1) {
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
void m_car_boxes(const std::vector<CarBox>& cars, std::vector<MItem>& out) {
    if (cars.empty()) return;
    std::vector<MItem> by(9);
    for (const CarBox& c : cars) {
        const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw)), s(-f.z, 0.0f, f.x);
        MItem& B = by[size_t(std::clamp(c.paint, 0, 7))];
        B.mesh.tint = B.mesh.fallback = c.colour;
        m_obox(B.mesh, c.pos, f, s, c.half_l, 0.9f, 0.28f, 0.92f);
        m_obox(by[8].mesh, c.pos - f * (0.12f * c.half_l), f, s, 0.52f * c.half_l, 0.78f, 0.92f, 1.42f);
    }
    by[8].mesh.tint = by[8].mesh.fallback = glm::vec3(0.045f, 0.06f, 0.07f);
    for (MItem& B : by) {
        if (B.mesh.idx.empty()) continue;
        B.set = kMidSet; B.mat = "carbox";
        B.mesh.tex_albedo = B.mesh.tex_normal = -1; B.mesh.relief = 0.0f;
        for (const auto& v : B.mesh.verts) { B.mesh.bmin = glm::min(B.mesh.bmin, v.p); B.mesh.bmax = glm::max(B.mesh.bmax, v.p); }
        B.has_lods = true;                              // (boxes: no coarser levels)
        out.push_back(std::move(B));
    }
}
// One of the three files, read and dressed (a worker); `car_kinds`: the car kinds read with it (bits), `boxes`:
// the parked cars for the mid model.
std::vector<MItem> m_read(const char* asset, glm::vec3 base, unsigned car_kinds, std::vector<CarBox> boxes) {
    std::vector<MItem> out;
    for (auto& g : game::load_mesh_groups(res::where(asset).c_str())) {
        if (g.mesh.idx.empty()) continue;
        MItem it; it.mesh = std::move(g.mesh);
        m_dress(it, g.name, base);
        out.push_back(std::move(it));
    }
    for (int k = 0; k < resi_car_kinds(); ++k) {
        if (!(car_kinds & (1u << k))) continue;
        std::vector<std::pair<std::string, game::LevelMesh>> parts;
        resi_read_car_parts(k, parts);
        for (auto& p : parts) { MItem it; it.set = kCars; it.car = k; it.mat = p.first; it.mesh = std::move(p.second); out.push_back(std::move(it)); }
    }
    m_make_lods(out);
    m_car_boxes(boxes, out);
    return out;
}
}  // namespace

struct VulkanEngine::MallState {
    glm::vec3 base{0.0f};
    bool col_ok = false;
    std::vector<glm::vec3> lamps;                   // the car park's masts, the wall lamps: night
    std::vector<glm::vec4> room_lights;             // the lamps inside (position, strength)
    struct Car { glm::vec3 pos; float yaw; int kind; glm::vec3 paint; glm::vec3 lo, hi; bool on; uint32_t first, count; int paint_i; };
    std::vector<Car> cars;
    std::vector<CastleMeshGpu> car_insts;           // the parked cars' copies of their kind's parts (own nothing)
    bool cars_in_space = false;
    size_t bays = 0;

    enum Stage { Out, Reading, Building, In };
    struct Part { CastleMeshGpu g; int set, car; std::string mat; int glow; glm::vec3 own; };
    struct Stream {
        const char* asset = ""; const char* what = "";
        Stage stage = Out;
        std::future<std::vector<MItem>> job;
        std::vector<MItem> items;
        size_t next = 0;
        std::vector<Part> parts, building;
        size_t tris = 0;
        bool warned = false;
        double t_asked = 0.0;
    };
    Stream far_s, main_s, in_s;
    int  level = -1;                                // mall.h Level, of what is drawn now
    bool inside_on = false;
    float night = -1.0f;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
};

void VulkanEngine::mall_init() {
    if (m_off() || mall_) return;
    mall_ = new MallState();
    MallState& M = *mall_;
    M.far_s.asset = "asset:mall/mall_far.mesh"; M.far_s.what = "far model";
    M.main_s.asset = "asset:mall/mall.mesh"; M.main_s.what = "near and mid models";
    M.in_s.asset = "asset:mall/mall_in.mesh"; M.in_s.what = "shops' dressing";
    M.base = places::home().origin("mall", glm::vec3(mall::kOriginX, mall::kOriginY, mall::kOriginZ));      // (assets/world/home.places)
    const glm::vec3 b = M.base;
    FILE* fp = std::fopen(res::where("asset:mall/mall.col").c_str(), "r");
    if (!fp) { log::warnf("[mall] assets/mall/mall.col missing - no shopping centre (blender -b --python tools/mall/make_mall.py)"); return; }
    int shelters = 0, pads = 0, plants = 0; size_t boxes = 0;
    static const glm::vec3 paints[] = { { 0.30f, 0.32f, 0.34f }, { 0.62f, 0.63f, 0.64f }, { 0.035f, 0.035f, 0.04f }, { 0.05f, 0.10f, 0.24f }, { 0.36f, 0.04f, 0.035f },
                                        { 0.74f, 0.74f, 0.70f }, { 0.07f, 0.16f, 0.12f }, { 0.44f, 0.36f, 0.26f } };
    const bool no_cars = std::getenv("VIBE_MALL_NO_CARS") != nullptr;      // VIBE_MALL_NO_CARS=1: no parked cars in the shopping centre's car park
    char line[240];
    while (std::fgets(line, sizeof(line), fp)) {
        glm::vec3 p, q; float h0 = 0.0f, h1 = 0.0f, yaw = 0.0f, toward = 0.0f;
        if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) { world_.aabbs.push_back({ b + glm::min(p, q), b + glm::max(p, q) }); ++boxes; }
        else if (std::sscanf(line, "lightin %f %f %f %f", &p.x, &p.y, &p.z, &h0) >= 3) M.room_lights.push_back(glm::vec4(b + p, h0 > 0.0f ? h0 : 0.8f));
        else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) M.lamps.push_back(b + p);
        else if (std::sscanf(line, "shelter %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0) == 5) { shelters_.push_back({ glm::vec2(b.x + p.x, b.z + p.z), glm::vec2(b.x + q.x, b.z + q.z), b.y + h0, 1.5f }); ++shelters; }
        else if (std::sscanf(line, "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6) {
            drive_pads_.push_back({ b.x + p.x, b.z + p.z, b.x + q.x, b.z + q.z, b.y + h0, b.y + h1 }); ++pads;
            paved_colliders(world_.aabbs, b, p.x, p.z, q.x, q.z, h0, h1, -0.7f);      // (the paving is solid: rocket.cpp paved_colliders)
        }
        else if (std::sscanf(line, "bay %f %f %f %f %f", &p.x, &p.y, &p.z, &yaw, &toward) == 5) {
            const int i = int(M.bays++);
            if (no_cars || !mall::bay_taken(i, toward)) continue;
            const unsigned hsh = mall::bay_hash(i * 3 + 1);
            MallState::Car c{};
            c.pos = b + p; c.yaw = yaw + ((hsh >> 3) & 7u ? 0.0f : 3.14159265f);      // (one in eight backed in)
            c.kind = ((hsh >> 5) & 7u) == 3u ? 5 : int((hsh >> 17) % 5u);
            c.kind = std::min(c.kind, resi_car_kinds() - 1);
            c.paint_i = int((hsh >> 22) % unsigned(std::size(paints)));
            c.paint = paints[c.paint_i];
            const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            const glm::vec3 half = glm::abs(f) * resi_car_half_length(c.kind) + glm::abs(glm::vec3(f.z, 0.0f, -f.x)) * 0.92f;
            c.lo = c.pos - half; c.hi = c.pos + half + glm::vec3(0.0f, 1.5f, 0.0f);
            world_.aabbs.push_back({ c.lo + glm::vec3(0.0f, 0.15f, 0.0f), c.hi });
            M.cars.push_back(c);
        }
        else if (garden_line(line, b)) ++plants;        // (the islands' trees, the planters: garden_world.cpp)
    }
    std::fclose(fp);
    // no grass through the paving (the ground under it is sunk too: home.places mall_paving)
    home_grass_cuts_.push_back(glm::vec4(b.x - mall::kHalfX - 0.4f, b.z - mall::kHalfZ - 0.4f, b.x + mall::kHalfX + 0.4f, b.z + mall::kHalfZ + 0.4f));
    M.col_ok = true;
    log::infof("[mall] the shopping centre at (%.0f, %.1f, %.0f): %zu colliders, %zu lamps outside, %zu inside, %d roofs, %d pads, %d garden lines, %zu bays with %zu parked cars - the models are streamed (far %.0f m, near and mid %.0f m, the dressing %.0f m)",
               double(b.x), double(b.y), double(b.z), boxes, M.lamps.size(), M.room_lights.size(), shelters, pads, plants, M.bays, M.cars.size(), double(mall::kFarRead), double(mall::kRead), double(mall::kInsideRead));
}

void VulkanEngine::mall_poll() {
    if (!mall_) return;
    MallState& M = *mall_;
    for (auto it = M.retired.begin(); it != M.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = M.retired.erase(it);
    }
    if (!scene_desc_set_ || !M.col_ok) return;
    const bool home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const int force = m_force();
    const float d = !home ? 1e9f : force == 0 ? 0.0f : mall::plot_distance(eye.x, eye.z);
    const float d_in = !home ? 1e9f : glm::length(glm::vec2(mall::building_distance(eye.x, eye.z), std::max(eye.y - (M.base.y + mall::kRoofTop), 0.0f)));
    auto now_s = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    // One file's life: asked for within `in`, made into GPU parts a few a frame, given back beyond `out`.
    // Returns true on the frame it came in or went.
    auto step = [&](MallState::Stream& S, float dist, float in, float out, unsigned car_kinds) {
        std::vector<CarBox> boxes;
        if (car_kinds && S.stage == MallState::Out && dist < in)
            for (const auto& c : M.cars) boxes.push_back({ c.pos, c.yaw, resi_car_half_length(c.kind), c.paint_i, c.paint });
        switch (S.stage) {
        case MallState::Out:
            if (dist < in && !S.warned) {
                S.t_asked = now_s();
                S.job = std::async(std::launch::async, [asset = S.asset, base = M.base, car_kinds, boxes = std::move(boxes)]() { jobs::Background bg; return m_read(asset, base, car_kinds, boxes); });
                S.stage = MallState::Reading;
                if (m_log()) log::infof("[mall] reading the %s (%.0f m)", S.what, double(dist));
            }
            return false;
        case MallState::Reading:
            if (S.job.valid() && S.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                S.items = S.job.get();
                if (S.items.empty()) { log::warnf("[mall] %s missing (blender -b --python tools/mall/make_mall.py)", S.asset); S.warned = true; S.stage = MallState::Out; return false; }
                S.next = 0; S.building.clear(); S.tris = 0;
                S.stage = MallState::Building;
            }
            return false;
        case MallState::Building: {
            if (dist > out) {
                std::vector<CastleMeshGpu> g; for (auto& p : S.building) g.push_back(p.g);
                destroy_mesh_parts(g); S.building.clear(); S.items.clear(); S.stage = MallState::Out; return false;
            }
            const FrameBudget fb(2.0);                 // (6 parts a frame, and no more than 2 ms of them - the first always: engine/frame_budget.h)
            for (int k = 0; k < 6 && S.next < S.items.size() && (k == 0 || !fb.spent()); ++k, ++S.next) {
                MItem& it = S.items[S.next];
                if (it.mesh.idx.empty()) continue;
                if (it.has_lods) stash_mesh_lods(reinterpret_cast<const Vertex*>(it.mesh.verts.data()), it.mesh.verts.size(), it.mesh.idx.data(), it.mesh.idx.size(), std::move(it.lods));
                std::vector<CastleMeshGpu> one;
                one.push_back(make_mesh_part(it.mesh));
                build_mesh_part_blas(one);
                const int glow = (it.mat == "win_lit" || it.mat == "win_in") ? kWindow : it.mat == "lamp" ? kLamp
                               : (it.set == kShell && (it.mat == "wall_in" || it.mat == "ceil" || it.mat.rfind("floor", 0) == 0 || it.mat == "tile_w")) ? kRoom : kNone;
                S.building.push_back({ one[0], it.set, it.car, it.mat, glow, glm::vec3(one[0].emissive) });
                if (it.set != kCars) S.tris += it.mesh.idx.size() / 3;
            }
            if (S.next < S.items.size()) return false;
            S.parts = std::move(S.building); S.building.clear(); S.items.clear(); S.items.shrink_to_fit();
            S.stage = MallState::In;
            log::infof("[mall] the %s is in: %zu parts, %zu triangles, %.2f s after it was asked for (%.0f m)", S.what, S.parts.size(), S.tris, now_s() - S.t_asked, double(dist));
            return true; }
        case MallState::In:
            if (dist > out) {
                std::vector<CastleMeshGpu> g; for (auto& p : S.parts) g.push_back(p.g);
                S.parts.clear();
                if (!g.empty()) M.retired.emplace_back(12, std::move(g));
                S.stage = MallState::Out;
                log::infof("[mall] the %s given back (%.0f m)", S.what, double(dist));
                return true;
            }
            return false;
        }
        return false;
    };
    bool changed = false;
    changed |= step(M.far_s, home ? mall::plot_distance(eye.x, eye.z) : 1e9f, mall::kFarRead, mall::kFarFree, 0u);
    unsigned kinds = 0;
    for (const auto& c : M.cars) kinds |= 1u << c.kind;
    const bool main_changed = step(M.main_s, d, mall::kRead, mall::kFree, kinds);
    changed |= main_changed;
    const bool main_in = M.main_s.stage == MallState::In;
    if (main_changed) {
        // the parked cars: each a copy of its kind's parts with its own matrix and paint
        M.car_insts.clear();
        for (auto& c : M.cars) {
            c.first = uint32_t(M.car_insts.size()); c.on = false; c.count = 0;
            if (!main_in) continue;
            const glm::mat4 X = glm::rotate(glm::translate(glm::mat4(1.0f), c.pos), -c.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
            for (const auto& pr : M.main_s.parts) {
                if (pr.set != kCars || pr.car != c.kind) continue;
                CastleMeshGpu g = pr.g;
                g.xf = X; g.xf_prev = X; g.bmin = c.lo; g.bmax = c.hi;
                if (pr.mat == "s_paint") g.tint = g.fallback = c.paint;
                M.car_insts.push_back(g);
            }
            c.count = uint32_t(M.car_insts.size()) - c.first;
        }
        M.night = -1.0f;
    }
    // the parked cars stand in the one space of all vehicles while the model is in (nothing is put into them)
    if (npc::VehicleSpace* V = vspace_ptr(); V && main_in != M.cars_in_space) {
        M.cars_in_space = main_in;
        for (size_t i = 0; i < M.cars.size(); ++i) {
            const uint32_t key = npc::vs_key(npc::VSys::Hazard, 0x810000u + uint32_t(i));      // (Shoreside's are from 0x800000)
            if (main_in) V->put(npc::vs_box(key, M.cars[i].pos, M.cars[i].yaw, resi_car_half_length(M.cars[i].kind), 0.95f, 0.0f, npc::kVsParked));
            else V->drop(key);
        }
    }
    const bool in_changed = step(M.in_s, (main_in && !m_no_inside() && force <= 0) ? d_in : 1e9f, mall::kInsideRead, mall::kInsideFree, 0u);
    changed |= in_changed;
    if (in_changed || changed) M.night = -1.0f;

    // ------------------------------------------------------------------ what is drawn now
    const int lv = !main_in ? int(mall::kFar) : force >= 0 ? force : mall::pick_level(M.level, d);
    const bool ins = lv == mall::kNear && M.in_s.stage == MallState::In && mall::shown(M.inside_on, d_in, mall::kInsideIn, mall::kInsideOut);
    if (lv != M.level || ins != M.inside_on) { M.level = lv; M.inside_on = ins; changed = true; }
    for (auto& c : M.cars) {
        const bool on = lv == mall::kNear && c.count > 0;       // (every car while the near model is drawn: measured, the 31 beyond 60 m cost 0.07 ms - their index levels and the batcher see to it; the mid model has them as boxes)
        if (on != c.on) { c.on = on; changed = true; }
    }
    if (changed) {
        ++hw_gen_;
        if (m_log()) {
            std::vector<const CastleMeshGpu*> now;
            mall_parts(now);
            size_t tr = 0; int cars = 0;
            for (const CastleMeshGpu* g : now) tr += g->mesh.index_count / 3;
            for (const auto& c : M.cars) cars += c.on ? 1 : 0;
            log::infof("[mall] drawn at %.0f m from the plot: the %s model%s, %d parked cars: %zu parts, %zu triangles before their own levels and distances",
                       double(d), M.level == mall::kNear ? "NEAR" : M.level == mall::kMid ? "MID" : "FAR", M.inside_on ? " and the shops' dressing" : "", cars, now.size(), tr);
        }
    }
    // the night: lit glass on the coarse models, the walls inside, the lamps' heads
    const float night = glm::clamp(env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg), 0.0f, 1.0f);
    if (std::abs(night - M.night) > 0.01f || (night != M.night && (night == 0.0f || night == 1.0f))) {
        M.night = night;
        for (MallState::Stream* S : { &M.far_s, &M.main_s, &M.in_s })
            for (auto& p : S->parts) {
                if (p.glow == kWindow) p.g.emissive = night > 0.01f ? glm::vec4(kWindowGlow * (night * (p.mat == "win_in" ? 0.5f : 1.0f)), 2.0f) : glm::vec4(0.0f);
                else if (p.glow == kRoom) p.g.emissive = glm::vec4(p.own + kRoomGlow * night, 0.0f);
                else if (p.glow == kLamp) p.g.emissive = glm::vec4(p.own * glm::mix(0.5f, 4.0f, night), 1.25f);      // (a lamp that is off is a pale lens: residential.cpp)
            }
    }
}

void VulkanEngine::mall_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!mall_ || !globe::current().home) return;
    const MallState& M = *mall_;
    const bool main_in = M.main_s.stage == MallState::In && !M.main_s.parts.empty();
    if (!main_in || M.level == mall::kFar) {
        if (M.far_s.stage == MallState::In) { for (const auto& p : M.far_s.parts) out.push_back(&p.g); return; }
        if (!main_in) return;
    }
    const bool near_lv = M.level == mall::kNear;
    for (const auto& p : M.main_s.parts)
        if (near_lv ? (p.set == kShell || p.set == kProps) : p.set == kMidSet) out.push_back(&p.g);
    if (!near_lv) return;
    if (M.inside_on) for (const auto& p : M.in_s.parts) out.push_back(&p.g);
    for (const auto& c : M.cars)
        if (c.on) for (uint32_t i = 0; i < c.count && c.first + i < M.car_insts.size(); ++i) out.push_back(&M.car_insts[c.first + i]);
}

void VulkanEngine::mall_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!mall_ || !mall_->col_ok || !globe::current().home) return;
    if (mall::plot_distance(eye.x, eye.z) > reach) return;
    for (const glm::vec3& p : mall_->lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
}

// The lamps inside, day and night: each fades out between 60 and 90 m. Returns whether it added any.
bool VulkanEngine::mall_room_lights(glm::vec3 eye, std::vector<glm::vec4>& out) const {
    if (!mall_ || !mall_->col_ok || mall_->level != mall::kNear || !globe::current().home) return false;
    if (mall::building_distance(eye.x, eye.z) > 90.0f) return false;
    bool any = false;
    for (const glm::vec4& l : mall_->room_lights) {
        const float dd = glm::distance(eye, glm::vec3(l));
        if (dd < 90.0f) { out.push_back(glm::vec4(glm::vec3(l), l.w * (1.0f - glm::smoothstep(60.0f, 90.0f, dd)))); any = true; }
    }
    return any;
}

void VulkanEngine::mall_destroy() {
    if (!mall_) return;
    MallState& M = *mall_;
    for (MallState::Stream* S : { &M.far_s, &M.main_s, &M.in_s }) {
        if (S->job.valid()) S->job.wait();
        for (auto* v : { &S->parts, &S->building }) {
            std::vector<CastleMeshGpu> g;
            for (auto& p : *v) g.push_back(p.g);
            destroy_mesh_parts(g);
        }
    }
    for (auto& r : M.retired) destroy_mesh_parts(r.second);
    delete mall_;
    mall_ = nullptr;
}

}  // namespace vibe
