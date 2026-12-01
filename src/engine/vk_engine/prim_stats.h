#pragma once
// TRIANGLES BY KIND (VIBE_LOG_PRIMS=1): how many triangles each kind of thing sends to the GPU in a
// frame, counted by the GPU itself (pipeline-statistics queries, input-assembly primitives - every
// instance of an instanced draw counted, indirect draws included). Off (no queries recorded) without
// the variable. Every 2 s a "[prims]" line: per kind, the triangles of one frame.
//
// Use: prim_frame_begin once per frame outside any render pass; then prim_switch(cmd, kind) starts
// counting for `kind` (ending what was counted before); prim_stop(cmd) ends it. A switch and the stop
// after it must both be inside the same render pass, or both outside any (the Vulkan rule for queries).
// prim_read after the frame's fence; prim_log in the once-a-second log.

#include <vulkan/vulkan.h>
#include <cstdint>

namespace vibe::prims {

enum Kind : int {
    kTerrainPatches = 0,   // the patch terrain's depth picture (terrain_patches.cpp)
    kSunMap,               // the sun's shadow map, everything in it
    kPrepass,              // the camera's depth pre-pass, everything in it
    kTerrainMesh,          // colour pass: the CLOD mesh terrain (when the ray march is off)
    kGrassScatter,         // colour pass: grass, clutter, plants, scree
    kBrushes,              // colour pass: brushes
    kParts,                // colour pass: mesh parts (castle, sites, highway objects, rock formations, cars, station...) + cards
    kVeg,                  // colour pass: trees, bushes, impostors
    kRockClusters,         // colour pass: the rocks drawn as clusters
    kChars,                // colour pass: people (players, NPCs, corpses)
    kPrepassVeg,           // the depth pre-pass: trees, bushes, rocks
    kGrassGpu,             // colour pass: the grass placed on the GPU (tufts, turf, meadow)
    kPlants,               // colour pass: the other plants (flowers, ferns...)
    kViewmodel,            // colour pass: the gun and arms
    kKinds
};

bool on();
void frame_begin(VkDevice dev, VkCommandBuffer cmd, uint32_t slot);
void prim_switch(VkCommandBuffer cmd, Kind k);
void prim_stop(VkCommandBuffer cmd);
int  active_kind();    // (the kind being counted now, -1 none)
void read(VkDevice dev, uint32_t slot);
void log_line();      // (with the once-a-second gpu-passes line)
void destroy(VkDevice dev);

}  // namespace vibe::prims
