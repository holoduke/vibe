// THE ROAD WORKS DEPOT's behaviour in the game (2026-12-04; a place package since 2026-12-09). The depot itself -
// its model in two levels, colliders, floodlights, room lamps, roofs, the yard's slab as a drive pad, its
// materials - is DATA: assets/places/works_depot/ (place.pkg; made by tools/works/make_depot.py), streamed by the
// one loader of all packages (package_stream.cpp). Its ground is the place `works_depot` of the level file; its road:
// engine/highway.cpp (off the south highway, a side-mouth record and a road-end record: engine/works_depot.h).
//
// What is left here is what the repair teams need of the place, found by its id:
//   works_init         at start-up: the six bays and the gate from the package's sidecar (`bay x y z yaw`, `gate`)
//   works_parts        the patches of fresh asphalt the teams laid (works_world.cpp)
// Its people are the NPC world's: the package's depot.nav is an added site ("dress worker": npc_world.cpp).
// Its doors are of the one door system: a row in doors.cpp kSites.
//
// Hooks: VIBE_NO_WORKS_DEPOT=1 (no road, no teams, no people; the model goes with VIBE_NO_PLACE=works_depot),
// VIBE_LOG_PLACE=works_depot (streaming).
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/world_places.h"
#include "engine/vk_engine/state/works.h"
#include "engine/works_depot.h"
#include "engine/log.h"
#include "engine/globe.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

void VulkanEngine::works_init() {
    static const bool off = std::getenv("VIBE_NO_WORKS_DEPOT") != nullptr;
    if (off || works_) return;
    works_ = new WorksState();
    WorksState& W = *works_;
    W.base = places::home().origin("works_depot", glm::vec3(works_depot::kOriginX, works_depot::kOriginY, works_depot::kOriginZ));      // (assets/world/home.places)
    const res::Blob blob = res::read("pkg:works_depot/depot.col");
    if (!blob.ok) { log::warnf("[works] the package works_depot has no depot.col - no repair teams (blender -b --python tools/works/make_depot.py)"); return; }
    const glm::vec3 b = W.base;
    const std::string_view t = blob.text();
    for (size_t a = 0; a < t.size();) {
        size_t e = t.find('\n', a);
        if (e == std::string_view::npos) e = t.size();
        const std::string ln(t.substr(a, e - a));
        a = e + 1;
        glm::vec3 p; float yaw = 0.0f;
        if (std::sscanf(ln.c_str(), "bay %f %f %f %f", &p.x, &p.y, &p.z, &yaw) == 4) W.bays.push_back(glm::vec4(b + p, yaw));
        else if (std::sscanf(ln.c_str(), "gate %f %f %f", &p.x, &p.y, &p.z) == 3) W.gate = b + p;
    }
    W.col_ok = true;
    log::infof("[works] the depot at (%.0f, %.0f, %.0f): %zu bays, the gate at (%.0f, %.0f) (the place itself is the package works_depot)", b.x, b.y, b.z, W.bays.size(), double(W.gate.x), double(W.gate.z));
}

void VulkanEngine::works_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!works_ || !globe::current().home) return;
    for (const CastleMeshGpu& p : works_->patch_gpu) out.push_back(&p);      // (the patches of fresh asphalt the teams laid: works_world.cpp)
}

void VulkanEngine::works_destroy() {
    if (!works_) return;
    destroy_mesh_parts(works_->patch_gpu);
    for (auto& r : works_->patch_retired) destroy_mesh_parts(r.second);
    delete works_;
    works_ = nullptr;
}

}  // namespace vibe
