#pragma once
// Which level of a mesh part to draw (engine/mesh_lod.h pick_mesh_lod), and whether to draw it at
// all - ONE rule for every place that draws mesh parts: castle_mesh.cpp draw_castle_meshes (the
// CPU path, the sun map's CPU path), mesh_part_cull.cpp (the GPU cull's input, camera and sun map).
// By the camera's eye whichever pass it is, so every pass draws the same triangles.
//
// Switches: VIBE_NO_MESH_LOD=1 (whole meshes), VIBE_MESH_LOD_PX=<px> (the error allowed, default 1),
// VIBE_LOD_QUALITY=<q> (the reference rule's C, default 1: higher keeps detail longer),
// VIBE_LOD_ERROR_ONLY=1 (only the error rule: what was picked before 2026-12-01).

#include "engine/mesh_lod.h"
#include "engine/mesh.h"

#include <glm/glm.hpp>
#include <algorithm>
#include <cstdlib>

namespace vibe {

struct PartLodParams {
    bool  off = false;
    bool  error_only = false;
    float lod_px = 1.0f;
    float quality = 1.0f;
};

inline const PartLodParams& part_lod_params() {
    static const PartLodParams p = [] {
        PartLodParams q;
        q.off = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
        q.error_only = std::getenv("VIBE_LOD_ERROR_ONLY") != nullptr;
        if (const char* s = std::getenv("VIBE_MESH_LOD_PX")) q.lod_px = (std::max)(0.1f, float(std::atof(s)));
        if (const char* s = std::getenv("VIBE_LOD_QUALITY")) q.quality = (std::max)(0.01f, float(std::atof(s)));
        return q;
    }();
    return p;
}

// The levels the part's CURRENT index buffer really holds: the leading ones that end inside it. A part
// whose mesh was swapped for one without levels (a dented car: car_damage.cpp gives it a buffer of
// its own) keeps its level table, but none of those ranges is in the new buffer - drawing or copying
// them read past its end (device lost, 2026-12-01). Every reader of lod_first / lod_count goes by this.
template <class Part>
int part_lod_levels(const Part& g) {
    const uint32_t cap = mesh_index_capacity(g.mesh);
    int L = 0;
    while (L < g.lod_levels && g.lod_count[L] > 0 && g.lod_first[L] + g.lod_count[L] <= cap) ++L;
    return L;
}

// A PART WITH SCREEN-SPACE DISPLACEMENT (2026-12-04) is drawn whole while ssdm.cpp may draw it again
// (its height feed draws the whole mesh: the two must agree) - that is within kSsdmReach (48 m) of its
// box grown by its amplitude. Beyond kSsdmWholeWithin it takes its levels as any part: before, such parts
// (the station's brick, asphalt, tile and cladding; the castle's masonry; chalk and sandstone rocks) were
// drawn whole at any distance. ssdm.cpp static_asserts the margin. VIBE_SSDM_WHOLE=1: whole everywhere (as before).
constexpr float kSsdmWholeWithin = 56.0f;
inline bool part_ssdm_whole(float ssdm, float dist) {
    static const bool always = std::getenv("VIBE_SSDM_WHOLE") != nullptr;      // VIBE_SSDM_WHOLE=1: displaced parts never take a coarser level (as before 2026-12-04)
    return ssdm > 0.0f && (always || dist <= kSsdmWholeWithin);
}

// -1: the mesh itself; else the level. px_m: pixels a metre covers at 1 m; half_h: half the view height (px).
template <class Part>
int part_lod_pick(const Part& g, const glm::vec3& eye, float px_m, float half_h) {
    const PartLodParams& P = part_lod_params();
    const int levels = part_lod_levels(g);
    if (P.off || levels <= 0) return -1;
    const float dist = glm::distance(eye, glm::clamp(eye, g.bmin, g.bmax));
    if (part_ssdm_whole(g.ssdm, dist)) return -1;     // (a displaced wall near the eye is drawn again whole by ssdm.cpp)
    const float diag = glm::length(g.bmax - g.bmin);
    if (P.error_only) {
        const float px = px_m / (std::max)(dist, 0.5f);
        int lod = -1;
        for (int k = 0; k < levels; ++k) if (g.lod_error[k] * px < P.lod_px) lod = k;
        return lod;
    }
    return pick_mesh_lod(g.lod_error, g.lod_count, levels, g.mesh.index_count, diag, dist, px_m, half_h, P.lod_px, P.quality);
}

// The far small-object cut (the reference game's mass placement): beyond 1024 m a part whose
// half-extent sum is under saturate((d - 1024) / 1024) x 2 m is not drawn; lamps kept. (The GPU cull
// has the same test: mesh_part_cull.comp.) And a part marked as fine detail (show_m, e.g. the launch
// site's bolts, labels, gratings: tools/rocket/pad_kit.py) is not drawn beyond its distance.
template <class Part>
bool part_far_cut(const Part& g, const glm::vec3& eye) {
    if (g.emissive.a > 0.0f) return false;
    const float d = glm::distance(eye, glm::clamp(eye, g.bmin, g.bmax));
    if (g.show_m > 0.0f && d > g.show_m) return true;      // (fine detail: LevelMesh::show_m)
    if (d <= 1024.0f) return false;
    const glm::vec3 e = 0.5f * (g.bmax - g.bmin);
    return e.x + e.y + e.z < (std::clamp)((d - 1024.0f) / 1024.0f, 0.0f, 1.0f) * 2.0f;
}

}  // namespace vibe
