#pragma once
// NAVIGATION: the numbers every part of src/nav agrees on (docs/ARCHITECTURE.md "Navigation").
//
// One walker size for the whole navmesh: a person 0.35 m round (npc_impl.h kBody 0.34), 1.8 m tall, who steps up 0.45 m
// (a kerb, a stair's tread) and walks up slopes to 40 degrees. A bigger agent (a request's agent_radius) gets the same
// paths - corridors are at least 0.7 m wide.
//
// Tiles: squares of kTile metres on a fixed grid of the mesh's own frame (the current chart for the world's mesh, the
// package's frame for a package's), voxels of kCs x kCh. A tile is a TileCache tile: its compressed layers are kept, and
// a moving obstacle (a car, a door) rebuilds only the tiles it touches.
#include <cmath>
#include <cstdint>

namespace vibe::nav {

constexpr float kTile = 32.0f;                 // metres a tile's side
constexpr float kCs = 0.2f;                    // a voxel's side
constexpr float kCh = 0.15f;                   // a voxel's height
constexpr int   kTileCells = int(kTile / kCs + 0.5f);      // 160

constexpr float kAgentRadius = 0.35f;
constexpr float kAgentHeight = 1.8f;
constexpr float kAgentClimb = 0.45f;
constexpr float kAgentSlope = 40.0f;           // degrees

// Areas (Recast's per-voxel area ids; 0 = not walkable). Their costs: navmesh paths keep to pavements and floors and
// cross a road where they must.
enum Area : uint8_t { kAreaNull = 0, kAreaGround = 1, kAreaPaved = 2, kAreaRoad = 3, kAreaDoor = 4 };
constexpr float kAreaCost[5] = { 1.0f, 1.0f, 1.0f, 5.0f, 1.0f };      // (a road 5 x since 2026-12-10, 3 x before: with the zebras walkable at 1 - vk_engine/places/crossings.cpp crossing_at, nav_file.cpp col_boxes - a path takes a crossing within a sensible detour: 11 m of road cost what 55 m of pavement do)
enum Flag : uint16_t { kFlagWalk = 1, kFlagRoad = 2, kFlagDoor = 4 };

// Cover (nav_build.cpp "COVER"): a navmesh edge with something solid within reach of it, kCoverLow0 .. kCoverLow1 high
// (low cover: crouch behind, rise to fire), or higher than kCoverLow1 at a corner of it (high cover: step out to fire).
constexpr float kCoverLow0 = 0.8f, kCoverLow1 = 1.6f;
constexpr float kCoverSpacing = 1.2f;          // metres between two cover points along one edge

inline int tile_of(float v) { return int(std::floor(v / kTile)); }
inline int64_t tile_key(int tx, int tz) { return (int64_t(tx) << 32) | int64_t(uint32_t(tz)); }
inline int key_tx(int64_t k) { return int(k >> 32); }
inline int key_tz(int64_t k) { return int(int32_t(uint32_t(k & 0xffffffffu))); }

}  // namespace vibe::nav
