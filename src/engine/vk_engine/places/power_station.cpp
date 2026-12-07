// THE NUCLEAR POWER STATION in the game (2026-12-06). Where it stands: engine/power_station.h and the place
// `power_station` in assets/world/home.places (its terrace); its road: engine/highway.cpp build_power_road; its
// gate's booms: gates.cpp; the model: tools/power/make_station.py -> assets/power/station.mesh, station_far.mesh,
// .col, .nav; the lines that leave it: power_lines.cpp.
//
//   power_init         at start-up, from station.col (a few kilobytes): colliders (into the level's own list -
//                      a walker, a car, an aircraft and the server find the place solid at any distance),
//                      floodlights, aviation lights, roofs, the paving as a pad, the cooling towers' mouths
//   power_poll         every frame: THE MODEL IS STREAMED - read on a worker when the eye comes within kIn of
//                      the plot, made into GPU parts a few a frame, swapped in; given back beyond kOut. Its
//                      FAR VERSION (station_far.mesh, 2 000 triangles, made on the first frame) is drawn
//                      whenever the model is not in: the towers stand on the horizon from the airfield.
//   power_parts / power_lamps_near   drawn and traced; the floodlights at night
//   power_fx           (fx.cpp render_fx) the steam over the cooling towers - a few slow volumes of the fx
//                      pass, rising and widening, a closed form of the time -, the aviation lights' glow
//                      from far, and the lines' wires (power_lines.cpp)
// Its people are the NPC world's: assets/power/station.nav is an added site (npc_world.cpp); its "guard" spots
// are soldiers with rifles, as at the airfield's gate.
//
// A group of the model is "<zone>.<material>[@<metres>]": the material is looked up in kPMats, the suffix is
// LevelMesh::show_m (fine detail, drawn only that near).
//
// Hooks: VIBE_NO_POWER=1 (no station, road, lines; the terrace stays), VIBE_LOG_POWER=1 (streaming, the lines'
// towers, what the wires cost), VIBE_POWER_FAR_ONLY=1 (the far version from close by), VIBE_NO_POWER_STEAM=1.
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/jobs.h"
#include "engine/world_places.h"
#include "engine/vk_engine/state/power.h"
#include "engine/power_station.h"
#include "engine/log.h"
#include "engine/globe.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {

namespace {
constexpr float kIn = 1500.0f, kOut = 1900.0f;
bool p_off() { static const bool off = std::getenv("VIBE_NO_POWER") != nullptr; return off; }      // VIBE_NO_POWER=1: no power station, no road to it, no power lines (the terrace stays)
bool p_log() { static const bool on = std::getenv("VIBE_LOG_POWER") != nullptr; return on; }       // VIBE_LOG_POWER=1: the station's streaming, the lines' towers and spans, what the wires cost a frame
bool p_far_only() { static const bool on = std::getenv("VIBE_POWER_FAR_ONLY") != nullptr; return on; }      // VIBE_POWER_FAR_ONLY=1: the power station's far version also from close by (to look at it)

// Materials. Slots: 24 concrete, 40 profiled cladding; -1 painted, -2 bare steel, -4 a mirror (still water).
struct PMat { const char* name; int tex; glm::vec3 tint; float tile; glm::vec3 emissive; bool full_emissive, by_day; };
const PMat kPMats[] = {
    { "p_conc",     24, { 0.98f, 0.97f, 0.93f }, 4.0f, {}, false, false },
    { "p_conc_b",   24, { 0.90f, 0.89f, 0.85f }, 4.0f, {}, false, false },      // (every other lift of the towers' shells)
    { "p_conc_d",   24, { 0.62f, 0.62f, 0.59f }, 4.0f, {}, false, false },
    { "p_conc_in",  24, { 0.34f, 0.34f, 0.33f }, 5.0f, {}, false, false },
    { "p_conc_w",   24, { 1.18f, 1.16f, 1.10f }, 5.0f, {}, false, false },
    { "p_conc_w2",  24, { 1.10f, 1.08f, 1.03f }, 5.0f, {}, false, false },
    { "p_form",     24, { 0.66f, 0.65f, 0.62f }, 2.0f, {}, false, false },      // (a pour's line in the concrete)
    { "p_streak",   24, { 0.46f, 0.44f, 0.40f }, 2.0f, {}, false, false },      // (rain and soot down the concrete)
    { "p_lime",     24, { 1.30f, 1.30f, 1.24f }, 2.0f, {}, false, false },
    { "p_fill",     -1, { 0.035f, 0.035f, 0.035f }, 1.0f, {}, false, false },
    { "p_gravel",   24, { 0.86f, 0.83f, 0.78f }, 0.8f, {}, false, false },
    { "p_gravel_d", 24, { 0.70f, 0.68f, 0.65f }, 0.6f, {}, false, false },
    { "p_sand",     24, { 1.30f, 1.16f, 0.88f }, 1.2f, {}, false, false },
    { "p_asphalt",  24, { 0.30f, 0.30f, 0.31f }, 3.0f, {}, false, false },
    { "p_line_w",   -1, { 0.85f, 0.85f, 0.80f }, 1.0f, {}, false, false },
    { "p_line_y",   -1, { 0.86f, 0.66f, 0.08f }, 1.0f, {}, false, false },
    { "p_clad",     40, { 0.74f, 0.77f, 0.79f }, 2.0f, {}, false, false },
    { "p_clad_b",   40, { 0.10f, 0.27f, 0.50f }, 2.0f, {}, false, false },
    { "p_clad_d",   40, { 0.38f, 0.41f, 0.44f }, 2.0f, {}, false, false },
    { "p_render",   24, { 1.25f, 1.20f, 1.08f }, 3.0f, {}, false, false },
    { "p_cabin",    40, { 0.86f, 0.86f, 0.82f }, 2.0f, {}, false, false },
    { "p_roof",     -1, { 0.19f, 0.20f, 0.22f }, 1.0f, {}, false, false },
    { "p_steel",    -2, { 0.38f, 0.39f, 0.41f }, 1.0f, {}, false, false },
    { "p_galv",     -2, { 0.60f, 0.61f, 0.62f }, 1.0f, {}, false, false },
    { "p_sil",      -1, { 0.36f, 0.37f, 0.38f }, 1.0f, {}, false, false },      // (a lattice tower's far shape: flat grey - a solid stands for a net of bars)
    { "p_wire",     -2, { 0.50f, 0.51f, 0.52f }, 1.0f, {}, false, false },
    { "p_grate",    -2, { 0.34f, 0.35f, 0.36f }, 1.0f, {}, false, false },
    { "p_alu",      -2, { 0.78f, 0.79f, 0.80f }, 1.0f, {}, false, false },
    { "p_pipe",     -2, { 0.66f, 0.68f, 0.69f }, 1.0f, {}, false, false },
    { "p_pipe_y",   -1, { 0.84f, 0.62f, 0.06f }, 1.0f, {}, false, false },
    { "p_paint_r",  -1, { 0.62f, 0.05f, 0.04f }, 1.0f, {}, false, false },
    { "p_paint_w",  -1, { 0.84f, 0.84f, 0.82f }, 1.0f, {}, false, false },
    { "p_paint_y",  -1, { 0.86f, 0.64f, 0.05f }, 1.0f, {}, false, false },
    { "p_paint_k",  -1, { 0.03f, 0.03f, 0.03f }, 1.0f, {}, false, false },
    { "p_paint_g",  -1, { 0.34f, 0.40f, 0.38f }, 1.0f, {}, false, false },
    { "p_paint_b",  -1, { 0.05f, 0.14f, 0.34f }, 1.0f, {}, false, false },
    { "p_ball_r",   -1, { 0.90f, 0.16f, 0.04f }, 1.0f, {}, false, false },
    { "p_ball_w",   -1, { 0.92f, 0.92f, 0.90f }, 1.0f, {}, false, false },
    { "p_insul",    -1, { 0.30f, 0.15f, 0.10f }, 1.0f, {}, false, false },
    { "p_insul_g",  -1, { 0.42f, 0.52f, 0.52f }, 1.0f, {}, false, false },
    { "p_win",      -1, { 0.07f, 0.11f, 0.15f }, 1.0f, {}, false, false },
    // (a lit window: glows at night. By day a self-lit part shows 0.45 of its tint and 0.12 of its light, unshaded -
    //  castle_mesh.cpp: these numbers make that a dark neutral pane, as the unlit windows beside it)
    { "p_win_lit",  -1, { 0.05f, 0.10f, 0.17f }, 1.0f, { 0.90f, 0.76f, 0.50f }, true, false },
    { "p_water",    -4, { 0.05f, 0.10f, 0.10f }, 1.0f, {}, false, false },
    { "p_foam",     -1, { 0.62f, 0.72f, 0.72f }, 1.0f, {}, false, false },
    { "p_lamp_w",   -1, { 1.0f, 0.97f, 0.90f }, 1.0f, { 3.4f, 3.3f, 3.0f }, true, false },
    { "p_lamp_r",   -1, { 1.0f, 0.10f, 0.06f }, 1.0f, { 3.4f, 0.30f, 0.20f }, true, true },
    { "p_lamp_a",   -1, { 1.0f, 0.55f, 0.05f }, 1.0f, { 3.0f, 1.6f, 0.15f }, true, true },
};
}  // namespace

// Where the station's model stands (the level's file; gates.cpp, npc_world.cpp).
glm::vec3 places_origin_power() { return places::home().origin("power_station", glm::vec3(power_station::kOriginX, power_station::kOriginY, power_station::kOriginZ)); }

// A group "<zone>.<material>[@<metres>]" of the power models: its material, its place in the world.
// (power_lines.cpp dresses the towers with it too, at base 0.)
void power_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base) {
    std::string mat = name;
    const size_t dot = mat.find('.'); if (dot != std::string::npos) mat = mat.substr(dot + 1);
    float show = 0.0f;
    const size_t at = mat.find('@'); if (at != std::string::npos) { show = float(std::atof(mat.c_str() + at + 1)); mat.resize(at); }
    const PMat* mt = nullptr;
    for (const PMat& k : kPMats) if (mat == k.name) { mt = &k; break; }
    static const PMat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false, false };
    if (!mt) mt = &kDefault;
    m.tex_albedo = m.tex_normal = mt->tex;
    m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
    m.emissive = mt->emissive; m.full_emissive = mt->full_emissive; m.lit_by_day = mt->by_day;
    m.relief = 0.0f; m.show_m = show;
    if (mat == "p_lamp_r") m.point_lamp = 0.6f;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (auto& v : m.verts) { v.p += base; v.u /= mt->tile; v.v /= mt->tile; m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}

void VulkanEngine::power_init() {
    if (p_off() || power_) return;
    power_ = new PowerState();
    PowerState& P = *power_;
    P.base = places::home().origin("power_station", glm::vec3(power_station::kOriginX, power_station::kOriginY, power_station::kOriginZ));      // (assets/world/home.places)
    const glm::vec3 b = P.base;
    FILE* fp = std::fopen(res::where("asset:power/station.col").c_str(), "r");
    if (!fp) log::warnf("[power] assets/power/station.col missing - no power station (blender -b --python tools/power/make_station.py)");
    int shelters = 0; size_t boxes = 0;
    char line[200];
    while (fp && std::fgets(line, sizeof(line), fp)) {
        glm::vec3 p, q; float t = 0.0f, u = 0.0f;
        if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) { world_.aabbs.push_back({ b + glm::min(p, q), b + glm::max(p, q) }); ++boxes; }
        else if (std::sscanf(line, "lightin %f %f %f %f", &p.x, &p.y, &p.z, &t) >= 3) P.room_lights.push_back(glm::vec4(b + p, t > 0.0f ? t : 1.0f));
        else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) P.lamps.push_back(b + p);
        else if (std::sscanf(line, "beacon %f %f %f", &p.x, &p.y, &p.z) == 3) P.beacons.push_back(b + p);
        else if (std::sscanf(line, "shelter %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &t) == 5) { shelters_.push_back({ glm::vec2(b.x + p.x, b.z + p.z), glm::vec2(b.x + q.x, b.z + q.z), b.y + t, 6.0f }); ++shelters; }
        else if (std::sscanf(line, "tower %f %f %f %f %f", &p.x, &p.y, &p.z, &t, &u) == 5) P.towers.push_back({ b + p, t, u });
        else if (std::sscanf(line, "gate %f %f %f", &p.x, &p.y, &p.z) == 3) P.gate = b + p;
        else if (std::sscanf(line, "line %f %f %f", &p.x, &p.y, &p.z) == 3) P.line_at = b + p;
    }
    if (fp) {
        std::fclose(fp);
        // THE PLOT'S PAVING IS WHAT STANDS ON IT: the ground under it is sunk 0.4 m (home.places
        // power_station_paving: no land, no grass through the paving) - cars and people stand on the slab.
        const float x0 = -power_station::kHalfX, z0 = -power_station::kHalfZ, x1 = power_station::kHalfX, z1 = power_station::kHalfZ, h = power_station::kSlabTop;
        drive_pads_.push_back({ b.x + x0, b.z + z0, b.x + x1, b.z + z1, b.y + h, b.y + h });
        paved_colliders(world_.aabbs, b, x0, z0, x1, z1, h, h, -0.7f);
        home_grass_cuts_.push_back(glm::vec4(b.x + x0 - 0.4f, b.z + z0 - 0.4f, b.x + x1 + 0.4f, b.z + z1 + 0.4f));
        P.col_ok = true;
        log::infof("[power] the station at (%.0f, %.0f, %.0f): %zu colliders, %zu floodlights, %zu lamps under roofs, %zu aviation lights, %d roofs, %zu cooling towers, the gate at (%.0f, %.0f) (the model is streamed in within %.0f m; its far version is always there)",
                   b.x, b.y, b.z, boxes, P.lamps.size(), P.room_lights.size(), P.beacons.size(), shelters, P.towers.size(), double(P.gate.x), double(P.gate.z), double(kIn));
    }
    power_lines_init();      // (the lines' towers and spans from the level's file: numbers, colliders - power_lines.cpp)
}

void VulkanEngine::power_poll() {
    if (!power_) return;
    PowerState& P = *power_;
    for (auto it = P.retired.begin(); it != P.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = P.retired.erase(it);
    }
    if (!scene_desc_set_) return;
    power_lines_poll();
    if (!P.col_ok) return;
    // the far version: once, on the first frame (2 000 triangles)
    if (!P.far_tried) {
        P.far_tried = true;
        for (auto& g : game::load_mesh_groups(res::where("asset:power/station_far.mesh").c_str())) {
            power_dress(g.mesh, g.name, P.base);
            if (g.mesh.idx.empty()) continue;
            P.far_parts.push_back(make_mesh_part(g.mesh));
            P.far_tris += g.mesh.idx.size() / 3;
        }
        if (P.far_parts.empty()) log::warnf("[power] assets/power/station_far.mesh missing - nothing of the station is seen from far");
        else { build_mesh_part_blas(P.far_parts); ++hw_gen_; }
    }
    const bool home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const float dx = std::max(std::abs(eye.x - P.base.x) - power_station::kHalfX, 0.0f), dz = std::max(std::abs(eye.z - P.base.z) - power_station::kHalfZ, 0.0f);
    const float d = (home && !p_far_only()) ? std::sqrt(dx * dx + dz * dz) : 1e9f;
    switch (P.stage) {
    case PowerState::Out:
        if (d < kIn) {
            const glm::vec3 base = P.base;
            P.t_asked = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            P.job = std::async(std::launch::async, [base]() { jobs::Background bg;
                std::vector<game::MeshGroup> g = game::load_mesh_groups(res::where("asset:power/station.mesh").c_str());
                for (auto& m : g) power_dress(m.mesh, m.name, base);
                return g;
            });
            P.stage = PowerState::Reading;
            if (p_log()) log::infof("[power] reading the station's model (%.0f m from the plot)", double(d));
        }
        break;
    case PowerState::Reading:
        if (P.job.valid() && P.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            P.groups = P.job.get();
            if (P.groups.empty()) {
                if (!P.warned) log::warnf("[power] assets/power/station.mesh missing - the station is its far version only (blender -b --python tools/power/make_station.py)");
                P.warned = true;
                P.stage = PowerState::In;
                break;
            }
            P.next = 0; P.building.clear(); P.tris = 0;
            P.stage = PowerState::Building;
        }
        break;
    case PowerState::Building: {
        if (d > kOut) { destroy_mesh_parts(P.building); P.groups.clear(); P.stage = PowerState::Out; break; }
        // (a frame's share: up to 6 parts or 24 000 triangles - uploads and ray-tracing builds are not waited for)
        size_t tri_now = 0;
        for (int k = 0; k < 6 && P.next < P.groups.size() && tri_now < 24000; ++k, ++P.next) {
            const game::LevelMesh& lm = P.groups[P.next].mesh;
            if (lm.idx.empty()) continue;
            std::vector<CastleMeshGpu> one;
            one.push_back(make_mesh_part(lm));
            if (lm.emissive.x > 3.0f && !lm.lit_by_day) one[0].emissive = glm::vec4(glm::vec3(one[0].emissive) * 4.0f, 1.25f);      // (the floodlights' faces: as the quarry's)
            build_mesh_part_blas(one);
            P.building.push_back(one[0]);
            P.tris += lm.idx.size() / 3; tri_now += lm.idx.size() / 3;
        }
        if (P.next < P.groups.size()) break;
        P.parts = std::move(P.building); P.building.clear(); P.groups.clear(); P.groups.shrink_to_fit();
        P.stage = PowerState::In;
        ++hw_gen_;
        log::infof("[power] the station's model is in: %zu parts, %zu triangles, %.2f s after it was asked for (%.0f m from the plot)", P.parts.size(), P.tris, std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - P.t_asked, double(d));
        break; }
    case PowerState::In:
        if (d > kOut) {
            if (!P.parts.empty()) { P.retired.emplace_back(12, std::move(P.parts)); P.parts.clear(); ++hw_gen_; }
            P.stage = PowerState::Out;
            log::infof("[power] the station's model given back (%.0f m from the plot)", double(d));
        }
        break;
    }
}

void VulkanEngine::power_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!power_ || !globe::current().home) return;
    const PowerState& P = *power_;
    for (const PowerState::Near& n : P.near_spans) for (const CastleMeshGpu& p : n.part) out.push_back(&p);      // (the nearest spans' wires as tubes: power_lines.cpp)
    if (P.stage == PowerState::In && !P.parts.empty()) { for (const CastleMeshGpu& p : P.parts) out.push_back(&p); return; }
    for (const CastleMeshGpu& p : P.far_parts) out.push_back(&p);
}

void VulkanEngine::power_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!power_ || !globe::current().home) return;
    const PowerState& P = *power_;
    for (const glm::vec3& p : P.line_lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
    if (!P.col_ok || glm::distance(eye, P.base) > reach + 400.0f) return;
    for (const glm::vec3& p : P.lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
    for (const glm::vec4& p : P.room_lights) if (glm::distance(glm::vec3(p), eye) < std::min(reach, 150.0f)) out.push_back(glm::vec3(p));
}

// (fx.cpp render_fx) The steam, the aviation lights from far, the wires.
//   glow(c, r_world, min px, far m, tint)   a lamp's glow (fx.cpp point_glow)
//   wire(points, half widths, alphas, tint) a ribbon turned to the eye (fx_ribbon.frag kind 16)
//   steam(c, r, squash, age, seed, density, fade, scroll)   a volume of the fx pass (fx_volume.frag kind 3)
void VulkanEngine::power_fx(glm::vec3 eye, float night, float now, float px_ang,
                            const std::function<void(glm::vec3, float, float, float, glm::vec3)>& glow,
                            const std::function<void(const std::vector<glm::vec3>&, const std::vector<float>&, const std::vector<float>&, glm::vec3)>& wire,
                            const std::function<void(glm::vec3, float, float, float, float, float, float, float)>& steam) {
    if (!power_ || !globe::current().home) return;
    PowerState& P = *power_;
    power_lines_fx(eye, night, now, px_ang, glow, wire);
    if (!P.col_ok) return;
    const float d_site = glm::distance(eye, P.base);
    if (d_site > 14000.0f) return;
    // THE AVIATION LIGHTS: steady red on the towers' mouths and waists, the stack, the domes. From far they are
    // points (their brightness falls with the square of the distance beyond 500 m): what marks the place at night.
    const float kb = glm::mix(0.05f, 1.0f, night);
    const size_t stride = d_site > 2500.0f ? 2 : 1;      // (from far: every other one - they merge anyway)
    for (size_t i = 0; i < P.beacons.size(); i += stride) {
        const glm::vec3& p = P.beacons[i];
        const float d = glm::distance(p, eye);
        if (d < 25.0f) continue;
        glow(p, glm::mix(0.5f, 1.5f, night), 2.2f, 500.0f, glm::vec3(1.0f, 0.06f, 0.03f) * (2.2f * kb * float(stride)));
        if (d < 900.0f && night > 0.2f) glow(p, glm::mix(0.15f, 0.45f, night), 0.66f, 500.0f, glm::vec3(1.0f, 0.35f, 0.25f) * (4.0f * kb));
    }
    // THE STEAM: over each cooling tower a column of kPuffs slow volumes. Puff k is born at the mouth every
    // kLife / kPuffs seconds, rises (fast at first, slower as it cools), widens, leans with the wind and thins
    // out - all a closed form of the time, no state. One tower's plume is 500 m high.
    static const bool no_steam = std::getenv("VIBE_NO_POWER_STEAM") != nullptr;      // VIBE_NO_POWER_STEAM=1: no steam over the power station's cooling towers
    if (no_steam) return;
    constexpr int kPuffs = 14;
    constexpr float kLife = 100.0f;
    const glm::vec3 wind(0.82f, 0.0f, 0.57f);      // (it drifts out over the sea)
    for (size_t ti = 0; ti < P.towers.size(); ++ti) {
        const PowerState::Tower& T = P.towers[ti];
        for (int k = 0; k < kPuffs; ++k) {
            const float u = glm::fract(now / kLife + float(k) / float(kPuffs) + 0.37f * float(ti));
            const float age = u * kLife;
            // ONE BODY, NOT A STACK OF BALLS (2026-12-07): the volumes overlap all the way up - a puff is never
            // further from the next than half its own radius (it rises slowly at the mouth, where it is small, and
            // faster as it widens) -, each is soft to its rim (fx_volume.frag kind 3) and they thin out toward the top.
            const float rise = 440.0f * (0.45f * u + 0.55f * u * u);      // (a column 440 m high on a calm day: it stands over the hills between it and the airfield)
            const float r = T.r * (1.3f + 2.7f * u) * (0.94f + 0.12f * glm::fract(float(k) * 0.618f + float(ti) * 0.31f));
            const glm::vec3 c = T.foot + glm::vec3(0.0f, T.h - 14.0f + rise, 0.0f) + wind * (200.0f * u * u + 20.0f * u);
            const float fade = glm::smoothstep(0.0f, 0.03f, u) * (1.0f - glm::smoothstep(0.6f, 1.0f, u));
            const float seed = 11.0f + 7.3f * float(ti) + 3.1f * float((int(std::floor(now / kLife + float(k) / float(kPuffs) + 0.37f * float(ti))) * 7 + k * 13) % 97);
            (void)age;
            steam(c, r, 0.95f, night, seed, glm::mix(1.9f, 0.6f, u), fade, u * kLife * 0.12f);      // (the "age" a steam volume is given is how much it is night: its light)
        }
    }
}

void VulkanEngine::power_destroy() {
    if (!power_) return;
    if (power_->job.valid()) power_->job.wait();
    destroy_mesh_parts(power_->parts);
    destroy_mesh_parts(power_->building);
    destroy_mesh_parts(power_->far_parts);
    for (auto& r : power_->retired) destroy_mesh_parts(r.second);
    for (auto& n : power_->near_spans) destroy_mesh_parts(n.part);
    delete power_;
    power_ = nullptr;
}

}  // namespace vibe
