#pragma once
// A PLACE PACKAGE'S BAKED NAVMESH (docs/ARCHITECTURE.md "Navigation"): `navmesh <file>` in its manifest
// (place_package.h), written by `vibe_navbake <package folder>` (tools/nav/navbake_main.cpp).
//
// The tiles are baked in the PACKAGE'S OWN FRAME - x east, y up, z south from its base, as its sidecar's numbers are -
// on the same kTile grid from that base. The game keeps a package's tiles as a navmesh of their own and carries
// queries into and out of that frame (engine/place_frame.h): the package can stand anywhere, in any chart.
//
// What a package's tiles are built from: its sidecar(s) (`col`): every `box` (solid), every flat `pad` (a paved slab
// down to 0.7 m under it, as package_stream.cpp makes its colliders). Only tiles that hold something walkable are kept.
// The land round a package is not in its bake: the world's runtime tiles have it.
//
// The file (little-endian):
//   head (64 bytes): "VNAV", format, the FNV-1a of everything after the head, tile count, kCs, kCh, kTile,
//                    kAgentRadius, the TileCache layer version, the box the tiles cover (x0 z0 x1 z1)
//   a tile:          tx, tz, layer count, (size, bytes) a layer, cover count, (pos, normal, low) a point
// The head's first 16 bytes change whenever anything in the file does: the packed index holds a package to them
// (place_package::index_fresh).
#include <cstdint>
#include <string>
#include <vector>

#include "nav/nav_build.h"

namespace vibe::nav {

constexpr uint32_t kFileFormat = 1;
constexpr size_t kFileHead = 64;

struct Baked {
    std::vector<TileLayers> tiles;
    glm::vec4 rect{0.0f};                // (x0, z0, x1, z1) of the tiles, package frame
};

bool write_baked(const std::string& path, const Baked& b, std::string* why = nullptr);
bool read_baked(const uint8_t* data, size_t size, Baked& out, std::string* why = nullptr);
bool read_baked_file(const std::string& path, Baked& out, std::string* why = nullptr);

// A sidecar's solids, in the package's frame: `box x0 y0 z0 x1 y1 z1`, `pad x0 z0 x1 z1 h0 h1` (flat ones: a slab).
void col_boxes(const std::string& text, std::vector<Box>& out);
// Every tile of a set of boxes, built (the bake; also the tests' small level). `ms`: the time it took.
Baked bake_boxes(const std::vector<Box>& boxes, float* ms = nullptr);

}  // namespace vibe::nav
