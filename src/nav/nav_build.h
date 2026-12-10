#pragma once
// A NAVMESH TILE FROM THE WALKABLE WORLD (docs/ARCHITECTURE.md "Navigation").
//
// What a tile is built from - TileInput, all in the mesh's own frame:
//   ground  a height grid (the land, a paved pad as people see it): a height per sample and an area per cell
//           (kAreaNull where nobody walks: water, a cliff);
//   boxes   solid axis-aligned boxes (the colliders: walls, shelves, kerbs, a parked car, a pad's slab) - their tops
//           are floors where they are low and wide enough, their sides walls;
//   tris    any other triangles (a floor of a model, a stair), each with its area.
// build_tile voxelises that (Recast: kCs x kCh voxels, the walker of nav_config.h), splits it into the TileCache's
// height layers (a floor under a roof is two layers) and compresses them; it also finds the tile's COVER points.
// The result is data only: NavMesh::add_tile puts it in a mesh, nav_file.h writes it to a package. Any thread.
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "nav/nav_config.h"
#include "npc/nav_query.h"

struct dtTileCacheCompressor;

namespace vibe::nav {

struct Box { glm::vec3 lo{0.0f}, hi{0.0f}; uint8_t area = kAreaPaved; bool see = false; };      // (area: what its top is, when walkable; see: a see-through collider - a fence's mesh, the sidecar's `box .. see` - a wall, never cover)

struct Ground {
    float x0 = 0.0f, z0 = 0.0f, step = 1.0f;       // the first sample, and the samples' spacing
    int nx = 0, nz = 0;                             // samples along x, along z (nx * nz heights)
    std::vector<float> h;                           // [z * nx + x]
    std::vector<uint8_t> area;                      // [(z) * (nx - 1) + x] per cell; empty: all kAreaGround
    bool empty() const { return nx < 2 || nz < 2 || h.size() < size_t(nx) * size_t(nz); }
};

struct Tris {
    std::vector<glm::vec3> v;
    std::vector<int> idx;                           // three a triangle
    std::vector<uint8_t> area;                      // one a triangle
};

struct TileInput {
    int tx = 0, tz = 0;
    Ground ground;
    std::vector<Box> boxes;
    Tris tris;
};

// The square a tile covers (x0, z0, x1, z1), and the one its input must cover: a border of voxels round it, where
// the walker's radius reaches into the next tile.
glm::vec4 tile_rect(int tx, int tz);
glm::vec4 tile_input_rect(int tx, int tz);

struct TileLayers {
    int tx = 0, tz = 0;
    std::vector<std::vector<uint8_t>> layers;       // compressed TileCache layers (dtTileCacheLayerHeader + data)
    std::vector<npc::CoverPoint> cover;             // cover points on it
    float build_ms = 0.0f;
    int   tris = 0;                                 // input triangles voxelised
};

// False: the input could not be voxelised (out of memory) - `why` says so. A tile with nothing walkable on it is
// built (no layers): it is known to be empty.
bool build_tile(const TileInput& in, TileLayers& out, std::string* why = nullptr);

// The TileCache's compressor (FastLZ) - the mesh needs the same one to read the layers.
::dtTileCacheCompressor* compressor();

}  // namespace vibe::nav
