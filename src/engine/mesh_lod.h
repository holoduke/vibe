// LEVELS OF DETAIL FOR MESH PARTS, MADE BEFOREHAND (2026-11-30; eight levels and the reference
// game's pick 2026-12-01).
//
// A mesh part (a car's body, the bus, a lamp post, a pump, a rock, a building's furniture - whatever
// vk_engine/castle_mesh.cpp make_mesh_part makes) had one index list: its 40 000 triangles were
// drawn whether it filled the screen or stood 3 km off, twelve pixels tall. Here each part gets
// up to kMeshLods coarser index lists over THE SAME VERTICES (nothing but indices is added: a part
// whose vertices are written again - a dented car - keeps its levels), each with the error it
// makes, in metres. Any mesh that goes through make_mesh_part gets them: nothing to do per model.
//
// THE CHAIN. Each level aims at half the triangles of the one before (the reference game's levels
// halve too), down to a few dozen triangles: level k is simplified from level k-1 (meshoptimizer's
// edge collapses: the silhouette and the surface kept by a geometric error, normals and texture
// coordinates weighed in; across normal seams too - most models here are flat-shaded, every edge
// a seam), its error the sum of the steps (a bound on its distance from the mesh itself). From
// the fourth level on, pieces smaller than the level's error are let go whole (prune: the forty
// planters' leaves of a plot vanish one by one instead of being joined across the plot by long
// triangles). A level that is not a fifth fewer than the one before is not kept.
//
// WHICH LEVEL (pick_mesh_lod; the camera's passes and the sun's map draw the same one):
//   * the reference game's rule: with s = the part's half diagonal over the half screen height it
//     covers, the mesh itself while s >= C/2, level i while s >= max(0.01, C/2^(i+1)), the coarsest
//     below; C = quality x complexity, complexity = min(1, index count / diag^2 x 2e-5) for a part
//     of 2 m or less (a small, simple thing drops its detail sooner). Taken as a TRIANGLE BUDGET of
//     whole / 2^i - the level drawn is the finest within it - since a level the simplifier could not
//     halve is not where the rule's index puts it;
//   * bounded by the error on the screen: never a level whose error at the part's nearest point is
//     over kMaxErrPx x lod_px pixels; and always the coarsest whose error is under lod_px (what the
//     pick was before: a big, simple part far off).
//
// Made once per mesh, kept in cache/lod_<hash>.bin (kCacheVersion) - the next start reads it.
#pragma once

#include "engine/mesh.h"

#include <cstdint>
#include <vector>

namespace vibe {

constexpr int kMeshLods = 8;       // coarser levels beside the mesh itself (= CastleMeshGpu::lod_*)

struct MeshLods {
    std::vector<uint32_t> indices;             // the levels' index lists, back to back
    uint32_t first[kMeshLods] = {};            // where each begins in `indices`
    uint32_t count[kMeshLods] = {};            // its indices (0: no such level)
    float    error[kMeshLods] = {};            // how far its surface is from the mesh's, metres
    int      levels = 0;
};

// The levels of one mesh (read from the cache when it has them). None for a mesh under 64
// triangles, or one the simplifier cannot take down by a fifth.
MeshLods build_mesh_lods_cached(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count);

// MADE BEFOREHAND, ON ANOTHER THREAD. build_mesh_lods_cached hashes the whole mesh and reads (or
// makes) its levels: 25 ms for a big rock, 100 ms the first time ever - a stall when the game
// thread does it for a mesh that streams in. A worker calls prepare_mesh_lods for the mesh
// first; the next build_mesh_lods_cached for the SAME arrays (the same pointers and counts: the
// caller keeps them alive and unchanged in between) takes the result without hashing or reading.
// A few are kept (the oldest is dropped). Any thread.
void prepare_mesh_lods(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count);

// The same, not cached (unit tests).
MeshLods build_mesh_lods(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count);

// The level to draw: -1 the mesh itself, else 0..levels-1 (see the header comment).
//   err / count: the levels' errors (m) and index counts; whole: the mesh's index count;
//   diag: its box's diagonal (m); dist: from the eye to the box's nearest point (m);
//   px_m: pixels a metre covers at 1 m (0.5 x view height x proj[1][1]); half_h: half the view height (px);
//   lod_px: the error allowed on the screen (px); quality: C's first factor (1 = the reference's).
constexpr float kMaxErrPx = 4.0f;
int pick_mesh_lod(const float* err, const uint32_t* count, int levels, uint32_t whole, float diag, float dist,
                  float px_m, float half_h, float lod_px, float quality);

// MANY MESHES AT ONCE (2026-12-04, start-up). The levels of every mesh in the list are read - or, the
// first time ever, made - on all cores, and kept for the build_mesh_lods_cached calls that follow for the
// same arrays (as prepare_mesh_lods keeps one). A first-ever start made the levels of the level's 621
// static parts one after the other on the main thread: 8.3 s. Call drop_prepared_mesh_lods() when the
// calls are done (what was asked for and never taken is let go). Main thread; blocks until all are in.
// Levels worked out elsewhere (a worker's build_mesh_lods_cached, kept by its caller) handed to the next
// build_mesh_lods_cached for the same arrays. Any thread.
void stash_mesh_lods(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count, MeshLods lods);
struct MeshLodAsk { const Vertex* verts; size_t vertex_count; const uint32_t* indices; size_t index_count; };
void prepare_mesh_lods_many(const std::vector<MeshLodAsk>& asks);
void drop_prepared_mesh_lods();

}  // namespace vibe
