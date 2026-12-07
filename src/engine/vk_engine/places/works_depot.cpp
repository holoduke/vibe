// THE ROAD WORKS DEPOT in the game (2026-12-04). Where it stands: engine/works_depot.h and the place
// `works_depot` in assets/world/home.places (its terrace); its road: engine/highway.cpp (the depot's road
// off the south highway, a side-mouth record and a road-end record); the model: tools/works/make_depot.py ->
// assets/works/depot.mesh, .col, .nav, .doors; the teams that work from it: npc/works.h, works_world.cpp.
//
//   works_init         at start-up, from depot.col (a few kilobytes): colliders, floodlights, room lamps,
//                      roofs (rain stays out), the six bays, the gate
//   works_poll         every frame: THE MODEL IS STREAMED (as the quarry's) - read on a worker when the eye
//                      comes within 900 m of the yard (home's chart only), made into GPU parts four a frame,
//                      swapped in; given back beyond 1.3 km
//   works_parts / works_colliders / works_lamps_near   drawn and traced; a walker's and a car's boxes; the
//                      floodlights at night
// Its people are the NPC world's: assets/works/depot.nav is an added site ("dress worker": npc_world.cpp).
// Its doors are of the one door system: a row in doors.cpp kSites.
//
// Hooks: VIBE_NO_WORKS_DEPOT=1 (no road, no model, no teams; the terrace stays), VIBE_LOG_WORKS=1 (streaming).
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/jobs.h"
#include "engine/far_model.h"
#include "engine/world_places.h"
#include "engine/vk_engine/state/works.h"
#include "engine/works_depot.h"
#include "engine/log.h"
#include "engine/globe.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {

void quarry_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base);      // (quarry.cpp: the yards' shared materials, q_*)

namespace {
constexpr float kIn = 900.0f, kOut = 1300.0f;
bool w_off() { static const bool off = std::getenv("VIBE_NO_WORKS_DEPOT") != nullptr; return off; }
bool w_log() { static const bool on = std::getenv("VIBE_LOG_WORKS") != nullptr; return on; }

// The depot's own materials (the rest are the quarry's: quarry.cpp kQMats). Slots: 24 concrete; -1 painted, -2 bare steel.
struct WMat { const char* name; int tex; glm::vec3 tint; float tile; };
const WMat kWMats[] = {
    { "w_asphalt",  24, { 0.30f, 0.30f, 0.31f }, 3.0f },
    { "w_line",     -1, { 0.85f, 0.85f, 0.80f }, 1.0f },
    { "w_fence",    -2, { 0.55f, 0.57f, 0.58f }, 1.0f },
    { "w_render",   24, { 1.25f, 1.18f, 1.02f }, 3.0f },
    { "w_wall_in",  -1, { 0.86f, 0.86f, 0.83f }, 1.0f },
    { "w_floor",    -1, { 0.30f, 0.36f, 0.40f }, 1.0f },
    { "w_ceiling",  -1, { 0.90f, 0.90f, 0.88f }, 1.0f },
    { "w_roof",     -1, { 0.20f, 0.22f, 0.24f }, 1.0f },
    { "w_millings", 24, { 0.16f, 0.16f, 0.17f }, 0.7f },
    { "w_cone",     -1, { 0.95f, 0.30f, 0.03f }, 1.0f },
    { "w_map",      -1, { 0.78f, 0.82f, 0.68f }, 1.0f },
};
void w_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base) {
    for (const WMat& k : kWMats) {
        if (name != k.name) continue;
        m.tex_albedo = m.tex_normal = k.tex;
        m.tint = k.tint; m.fallback = k.tex >= 0 ? k.tint * 0.5f : k.tint;
        m.emissive = glm::vec3(0.0f); m.full_emissive = false; m.lit_by_day = false; m.relief = 0.0f;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (auto& v : m.verts) { v.p += base; v.u /= k.tile; v.v /= k.tile; m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        return;
    }
    quarry_dress(m, name, base);
}
}  // namespace

void VulkanEngine::works_init() {
    if (w_off() || works_) return;
    works_ = new WorksState();
    WorksState& W = *works_;
    W.base = places::home().origin("works_depot", glm::vec3(works_depot::kOriginX, works_depot::kOriginY, works_depot::kOriginZ));      // (assets/world/home.places)
    FILE* fp = std::fopen(res::where("asset:works/depot.col").c_str(), "r");
    if (!fp) { log::warnf("[works] assets/works/depot.col missing - no depot, no repair teams (blender -b --python tools/works/make_depot.py)"); return; }
    char line[200];
    int shelters = 0;
    const glm::vec3 b = W.base;
    while (std::fgets(line, sizeof(line), fp)) {
        glm::vec3 p, q; float t = 0.0f;
        if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) W.cols.push_back({ b + glm::min(p, q), b + glm::max(p, q) });
        else if (std::sscanf(line, "lightin %f %f %f %f", &p.x, &p.y, &p.z, &t) >= 3) W.room_lights.push_back(glm::vec4(b + p, t > 0.0f ? t : 1.0f));
        else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) W.lamps.push_back(b + p);
        else if (std::sscanf(line, "shelter %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &t) == 5) { shelters_.push_back({ glm::vec2(b.x + p.x, b.z + p.z), glm::vec2(b.x + q.x, b.z + q.z), b.y + t, 10.0f }); ++shelters; }
        else if (std::sscanf(line, "bay %f %f %f %f", &p.x, &p.y, &p.z, &t) == 4) W.bays.push_back(glm::vec4(b + p, t));
        else if (std::sscanf(line, "gate %f %f %f", &p.x, &p.y, &p.z) == 3) W.gate = b + p;
    }
    std::fclose(fp);
    // THE YARD'S SLAB IS WHAT STANDS ON IT (2026-12-05, the owner: "cars parked at car repair center are inside the
    // concrete for 30 cm"). The ground under the yard is sunk 0.4 m below the slab's foot (home.places
    // works_depot_paving: no grass, no land through the paving) - and the depot gave no drive pad, so car_ground and
    // people_ground (the cars laid on their wheels, the roller, the teams' ground, a player's car) answered the sunk
    // land, 0.5 m under the slab's top. The slab is a pad now, as the airfield's and Shoreside's paving.
    {
        const float x0 = -works_depot::kHalfX, z0 = -works_depot::kHalfZ, x1 = works_depot::kHalfX, z1 = works_depot::kHalfZ, h = works_depot::kSlabTop;
        drive_pads_.push_back({ b.x + x0, b.z + z0, b.x + x1, b.z + z1, b.y + h, b.y + h });
        paved_colliders(W.cols, b, x0, z0, x1, z1, h, h, -0.7f);
    }
    // (no grass through the yard: the near field's cuts - as the airfield's and Shoreside's paving)
    home_grass_cuts_.push_back(glm::vec4(b.x - works_depot::kHalfX - 0.4f, b.z - works_depot::kHalfZ - 0.4f, b.x + works_depot::kHalfX + 0.4f, b.z + works_depot::kHalfZ + 0.4f));
    W.col_ok = true;
    log::infof("[works] the depot at (%.0f, %.0f, %.0f): %zu colliders, %zu floodlights, %zu room lamps, %d roofs, %zu bays, the gate at (%.0f, %.0f) (the model is streamed in within %.0f m)",
               b.x, b.y, b.z, W.cols.size(), W.lamps.size(), W.room_lights.size(), shelters, W.bays.size(), double(W.gate.x), double(W.gate.z), double(kIn));
}

void VulkanEngine::works_poll() {
    if (!works_ || !works_->col_ok) return;
    WorksState& W = *works_;
    for (auto it = W.retired.begin(); it != W.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = W.retired.erase(it);
    }
    if (!scene_desc_set_) return;
    // THE FAR STAND-IN (engine/far_model.h, 2026-12-07; VIBE_NO_FAR_STANDIN=1: none, as before): read and made on a worker
    // once, from the first frame; drawn while the model is not in (works_parts below).
    if (!W.far_asked && !std::getenv("VIBE_NO_FAR_STANDIN")) {      // VIBE_NO_FAR_STANDIN=1: the airfield, the quarry and the works depot are not drawn at all beyond their model's reach (before 2026-12-07)
        W.far_asked = true;
        const glm::vec3 base = W.base;
        W.far_job = std::async(std::launch::async, [base]() { jobs::Background bg;
            std::vector<game::LevelMesh> ms;
            for (auto& g : game::load_mesh_groups(res::where("asset:works/depot.mesh").c_str())) {
                w_dress(g.mesh, g.name, base);
                ms.push_back(std::move(g.mesh));
            }
            // (shown beyond kOut: an error of a thousandth of the distance is under half a pixel there; what is smaller than
            //  about a pixel across is left out)
            far_model::Stats st;
            std::vector<game::LevelMesh> fm = far_model::build(ms, 0.001f * kOut, 0.0015f * kOut, &st);
            log::infof("[works] far stand-in: %zu of %zu groups, %zu of %zu triangles, in %zu parts (one a material)", st.groups_kept, st.groups_in, st.tris_out, st.tris_in, fm.size());
            return fm;
        });
    } else if (W.far_job.valid() && W.far_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        for (const game::LevelMesh& m : W.far_job.get()) W.far_parts.push_back(make_mesh_part(m));
        build_mesh_part_blas(W.far_parts);
        ++hw_gen_;
    }
    const bool home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const float dx = std::max(std::abs(eye.x - W.base.x) - works_depot::kHalfX, 0.0f), dz = std::max(std::abs(eye.z - W.base.z) - works_depot::kHalfZ, 0.0f);
    const float d = home ? std::sqrt(dx * dx + dz * dz) : 1e9f;
    switch (W.stage) {
    case WorksState::Out:
        if (d < kIn) {
            const glm::vec3 base = W.base;
            W.job = std::async(std::launch::async, [base]() { jobs::Background bg;
                std::vector<game::MeshGroup> g = game::load_mesh_groups(res::where("asset:works/depot.mesh").c_str());
                for (auto& m : g) w_dress(m.mesh, m.name, base);
                return g;
            });
            W.stage = WorksState::Reading;
            if (w_log()) log::infof("[works] reading the depot's model (%.0f m from the yard)", double(d));
        }
        break;
    case WorksState::Reading:
        if (W.job.valid() && W.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            W.groups = W.job.get();
            if (W.groups.empty()) {
                if (!W.warned) log::warnf("[works] assets/works/depot.mesh missing - the depot is a bare terrace (blender -b --python tools/works/make_depot.py)");
                W.warned = true;
                W.stage = WorksState::In;
                break;
            }
            W.next = 0; W.building.clear(); W.tris = 0;
            W.stage = WorksState::Building;
        }
        break;
    case WorksState::Building: {
        if (d > kOut) { destroy_mesh_parts(W.building); W.groups.clear(); W.stage = WorksState::Out; break; }
        for (int k = 0; k < 4 && W.next < W.groups.size(); ++k, ++W.next) {
            const game::LevelMesh& lm = W.groups[W.next].mesh;
            if (lm.idx.empty()) continue;
            std::vector<CastleMeshGpu> one;
            one.push_back(make_mesh_part(lm));
            if (W.groups[W.next].name == "q_lamp_w") one[0].emissive = glm::vec4(glm::vec3(one[0].emissive) * 4.0f, 1.25f);      // (the floodlights' faces: as the quarry's)
            build_mesh_part_blas(one);
            W.building.push_back(one[0]);
            W.tris += lm.idx.size() / 3;
        }
        if (W.next < W.groups.size()) break;
        W.parts = std::move(W.building); W.building.clear(); W.groups.clear(); W.groups.shrink_to_fit();
        W.stage = WorksState::In;
        ++hw_gen_;
        log::infof("[works] the depot's model is in: %zu parts, %zu triangles (%.0f m from the yard)", W.parts.size(), W.tris, double(d));
        break; }
    case WorksState::In:
        if (d > kOut) {
            if (!W.parts.empty()) { W.retired.emplace_back(12, std::move(W.parts)); W.parts.clear(); ++hw_gen_; }
            W.stage = WorksState::Out;
            log::infof("[works] the depot's model given back (%.0f m from the yard)", double(d));
        }
        break;
    }
}

void VulkanEngine::works_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!works_ || !globe::current().home) return;
    for (const CastleMeshGpu& p : works_->patch_gpu) out.push_back(&p);      // (the patches of fresh asphalt the teams laid: works_world.cpp)
    if (works_->stage != WorksState::In) { for (const CastleMeshGpu& p : works_->far_parts) out.push_back(&p); return; }      // (its far stand-in: engine/far_model.h)
    for (const CastleMeshGpu& p : works_->parts) out.push_back(&p);
}

const std::vector<collision::AABB>& VulkanEngine::works_colliders() const {
    static const std::vector<collision::AABB> none;
    // (2026-12-07, the engine round: COLLISION BEFORE THE PICTURE - the boxes are read at start-up from the
    //  sidecar and do not depend on the model being on the card. They were given only while the model was in,
    //  so a car set down there by the travel menu, the NPC systems' paths while the player was far, and the
    //  server module had no buildings here. Only a model found missing (a broken install) takes them away.)
    if (!works_ || !works_->col_ok || works_->warned || !globe::current().home) return none;
    return works_->cols;
}

void VulkanEngine::works_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!works_ || works_->stage != WorksState::In || works_->parts.empty() || !globe::current().home) return;
    for (const glm::vec3& p : works_->lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
    for (const glm::vec4& p : works_->room_lights) if (glm::distance(glm::vec3(p), eye) < std::min(reach, 150.0f)) out.push_back(glm::vec3(p));
}

void VulkanEngine::works_destroy() {
    if (!works_) return;
    if (works_->job.valid()) works_->job.wait();
    if (works_->far_job.valid()) works_->far_job.wait();
    destroy_mesh_parts(works_->far_parts);
    destroy_mesh_parts(works_->parts);
    destroy_mesh_parts(works_->building);
    for (auto& r : works_->retired) destroy_mesh_parts(r.second);
    destroy_mesh_parts(works_->patch_gpu);
    for (auto& r : works_->patch_retired) destroy_mesh_parts(r.second);
    delete works_;
    works_ = nullptr;
}

}  // namespace vibe
