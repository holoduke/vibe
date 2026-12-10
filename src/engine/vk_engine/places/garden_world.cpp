// Garden and house plants in the world (engine/garden.h has the rule and the kinds).
//
// The buildings' .col files name their planters and pots (rocket.cpp place_office / place_houses /
// place_gasstation and the tower and hospital in it, airfield.cpp airfield_init hand each line to
// garden_line). At start-up - all buildings are placed before the vegetation (world.cpp) - and after
// every replant (veg_zones.cpp), garden_instances turns them into ordinary vegetation instances of
// the garden archetypes (world_props.cpp build_veg_archetypes): the GPU culls them, picks their
// level of detail, ray traces and shadows them like any bush. Home's chart only (as the buildings).
//
// Their wind phase is NEGATIVE, which tells the shaders what they are (veg.vert, cube.frag,
// veg_depth.frag): -(1 + h) outdoors - no seasons (evergreen), no air pockets cut into the clipped
// shapes; -(3 + h) indoors - the same, and no wind.
// A tree in a planter keeps a positive phase: it is lit and shaped as the woods' trees are.
//
// VIBE_NO_GARDEN=1: none. VIBE_LOG_GARDEN=1: every plant in the log.
#include "engine/vk_engine.h"
#include "engine/vk_engine/state/garden.h"
#include "engine/world_props.h"
#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vibe {

bool VulkanEngine::garden_line(const char* line, glm::vec3 base) {
    if (line[0] != 'p') return false;                  // (planter / pot / plant: the rest of a .col file goes by)
    if (!garden_) garden_ = new GardenState();
    return garden::parse_line(line, base, garden_->spots);
}

// One plant as a vegetation instance (what garden_instances does for each of home's; a far package's planting asks it
// plant by plant: veg_stream.cpp wv_plants_set). False: no archetype of its kind.
bool VulkanEngine::garden_instance(const garden::Spot& s, VegInstance& vi) const {
    if (s.kind < 0 || s.kind >= garden::kKinds || std::getenv("VIBE_NO_GARDEN")) return false;
    int a = -1, a0 = -1;
    for (size_t i = 0; i < veg_arch_.size(); ++i) {
        const VegArchetype& A = veg_arch_[i];
        if (A.garden != s.kind) continue;
        if (A.garden_variant == (s.variant & 1)) a = int(i);
        if (A.garden_variant == 0) a0 = int(i);
    }
    if (a < 0) a = a0;
    if (a < 0) return false;
    const VegArchetype& A = veg_arch_[size_t(a)];
    const float gh = std::max(A.garden_h, 0.05f);
    float sc = s.height / gh, ysq = 1.0f;
    if (s.width > 0.0f && A.garden_w > 0.0f) {
        sc = s.width / A.garden_w;
        ysq = glm::clamp((s.height / gh) / std::max(sc, 1e-3f), 0.4f, 2.5f);
    }
    const float h01 = std::fmod(std::abs(s.pos.x * 0.618f + s.pos.z * 0.414f), 1.0f) * 0.999f;
    vi = VegInstance{};
    vi.pos_scale = glm::vec4(s.pos, sc);
    const float phase = s.kind == garden::Tree ? h01 * 6.0f : (s.indoor ? -(3.0f + h01) : -(1.0f + h01));
    vi.rot_arch_phase = glm::vec4(s.yaw, float(a), phase, ysq);
    return true;
}

void VulkanEngine::garden_instances(std::vector<VegInstance>& out) const {
    if (!garden_ || garden_->spots.empty() || std::getenv("VIBE_NO_GARDEN")) return;
    int arch[garden::kKinds][garden::kVariants];
    for (auto& k : arch) for (int& v : k) v = -1;
    for (size_t a = 0; a < veg_arch_.size(); ++a) {
        const VegArchetype& A = veg_arch_[a];
        if (A.garden >= 0 && A.garden < garden::kKinds && A.garden_variant >= 0 && A.garden_variant < garden::kVariants)
            arch[A.garden][A.garden_variant] = int(a);
    }
    const bool log_each = std::getenv("VIBE_LOG_GARDEN") != nullptr;
    int n = 0, per_kind[garden::kKinds] = {};
    for (const garden::Spot& s : garden_->spots) {
        if (s.kind < 0 || s.kind >= garden::kKinds) continue;
        int a = arch[s.kind][s.variant & 1];
        if (a < 0) a = arch[s.kind][0];
        if (a < 0) continue;
        const VegArchetype& A = veg_arch_[size_t(a)];
        const float gh = std::max(A.garden_h, 0.05f);
        float sc = s.height / gh, ysq = 1.0f;
        if (s.width > 0.0f && A.garden_w > 0.0f) {      // a clipped shrub: as wide as asked, as tall as asked
            sc = s.width / A.garden_w;
            ysq = glm::clamp((s.height / gh) / std::max(sc, 1e-3f), 0.4f, 2.5f);
        }
        const float h01 = std::fmod(std::abs(s.pos.x * 0.618f + s.pos.z * 0.414f), 1.0f) * 0.999f;
        VegInstance vi{};
        vi.pos_scale = glm::vec4(s.pos, sc);
        // (a tree in a planter is lit and shaped like the woods' trees - crown shading, air between its
        //  boughs, the seasons: a positive phase)
        const float phase = s.kind == garden::Tree ? h01 * 6.0f : (s.indoor ? -(3.0f + h01) : -(1.0f + h01));
        vi.rot_arch_phase = glm::vec4(s.yaw, float(a), phase, ysq);
        out.push_back(vi);
        ++n; ++per_kind[s.kind];
        if (log_each)
            log::infof("[garden] %s/%d at (%.2f, %.2f, %.2f) h %.2f w %.2f %s", garden::kind_name(s.kind), s.variant,
                       s.pos.x, s.pos.y, s.pos.z, s.height, s.width, s.indoor ? "in" : "out");
    }
    log::infof("[garden] %d plants: %d boxwood blocks, %d balls, %d grasses, %d trees, %d ficus, %d fiddle-leaf, %d monstera, %d snake plants, %d palms",
               n, per_kind[0], per_kind[1], per_kind[2], per_kind[3], per_kind[4], per_kind[5], per_kind[6], per_kind[7], per_kind[8]);
}

void VulkanEngine::garden_destroy() {
    delete garden_;
    garden_ = nullptr;
}

}  // namespace vibe
