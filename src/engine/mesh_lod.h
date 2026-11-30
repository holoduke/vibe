// LEVELS OF DETAIL FOR MESH PARTS, MADE BEFOREHAND (2026-11-30).
//
// A mesh part (a car's body, the bus, a lamp post, a pump, a building's furniture - whatever
// vk_engine/castle_mesh.cpp make_mesh_part makes) had one index list: its 40 000 triangles were
// drawn whether it filled the screen or stood 3 km off, twelve pixels tall. Here each part gets
// up to three coarser index lists over THE SAME VERTICES (nothing but indices is added: a part
// whose vertices are written again - a dented car - keeps its levels), each with the error it
// makes, in metres. The renderer draws the coarsest level whose error is under a pixel from
// where the camera is (castle_mesh.cpp, "which level"), and nothing at all for a part smaller
// than a pixel or two.
//
// Made once per mesh: meshoptimizer's simplifier (edge collapses that keep the silhouette, the
// normals and the texture coordinates in place), the result kept in cache/lod_<hash>.bin - the
// next start reads it. Not a formula at run time: what is drawn was worked out beforehand.
//
// The big static parts of the level have the cluster hierarchy instead (cluster_lod.h: detail
// by the distance to each PART of a big mesh); this is for the many separate objects, each of
// which is near or far as a whole.
#pragma once

#include "engine/mesh.h"

#include <cstdint>
#include <vector>

namespace vibe {

constexpr int kMeshLods = 3;       // coarser levels beside the mesh itself

struct MeshLods {
    std::vector<uint32_t> indices;             // the levels' index lists, back to back
    uint32_t first[kMeshLods] = {};            // where each begins in `indices`
    uint32_t count[kMeshLods] = {};            // its indices (0: no such level)
    float    error[kMeshLods] = {};            // how far its surface is from the mesh's, metres
    int      levels = 0;
};

// The levels of one mesh (read from the cache when it has them). None for a mesh under 300
// triangles, or one the simplifier cannot take down by a quarter.
MeshLods build_mesh_lods_cached(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count);

}  // namespace vibe
