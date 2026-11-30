#pragma once
// The light list: every local light near the player in one storage buffer, with a grid of
// cell lists to bound what a pixel looks at (vk_engine/lights.cpp; GPU side shaders/light_list.glsl;
// docs/ARCHITECTURE.md "Many lights").
//
// HOW TO READ IT FROM A SHADER (deferred pass binding 26, scene set binding 65; any other pass
// binds light_list_buffer() and defines VL_SET / VL_BINDING before including light_list.glsl):
//   the buffer is an array of kFrameOverlap REGIONS (one a frame in flight; this frame's is
//   scene.lp_flags.w). A region is VlRegion below, std430, byte for byte:
//     head   vec4   x, y = the grid's corner (chart x, z, m), z = a cell's side (m), w unused
//     head2  ivec4  x = lights in use, y = cells a side, z = cell refs in use, w = cap per cell
//     light  VlLight[kVlMaxLights]   (4 vec4 each, see VlLight)
//     cell   uvec2[kVlGrid^2]        (first ref, count) for cell (ix, iz) at iz * kVlGrid + ix
//     ref    uint[kVlMaxRefs]        light indices, per cell the strongest there first
//   The grid covers kVlGrid x kVlGrid cells of kVlCell m round the eye in x / z (no height
//   test); a cell lists every light whose reach touches it, at most kVlCellCap (the strongest
//   at the cell). Outside the grid: no lights.
//   scene.lp_flags.x bit 16 = the list is in use (else the old 24-slot loop: VIBE_OLD_LIGHTS=1),
//   lp_flags.y = lights this frame, lp_flags.w = this frame's region, lp_params.w = the lights
//   shaded exactly per pixel before the one picked (< 0: the shader's default).

#include <glm/glm.hpp>
#include <cstdint>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace vibe {

constexpr uint32_t kVlMaxLights = 2048;
constexpr uint32_t kVlGrid      = 48;       // cells a side
constexpr float    kVlCell      = 24.0f;    // m (the grid: 1152 m square round the eye)
constexpr uint32_t kVlMaxRefs   = 32768;
constexpr uint32_t kVlCellCap   = 64;       // the reference game loops over all below 64

// One light (64 bytes).
//   pos_reach: xyz position (chart m), w reach (m; nothing beyond it, at most 64)
//   col_size:  rgb colour x intensity (the light at falloff 1), w the source's radius (m): the
//              shadow ray aims at a random point within twice it, the highlight widens by it
//   dir_cos:   xyz the spot's axis (unit), w cos of the cone's outer edge (< -1: all round)
//   info:      x falloff: > 0 (1 - d / reach)^x; <= 0 1 / (1 + (d / -x)^2) x (1 - (d / reach)^4)^2
//                (the reference's windowed inverse square, -x the distance it starts to fall)
//              y slot in scene.lamp_lights (small-plant shadow map) or -1
//              z flags: 1 casts a shadow ray, 2 a glow (diffuse only, wrapped N.L 0.3 + 0.7 N.L),
//                4 a dipped car beam (nothing above the axis), 8 already lit by another path
//                (the car beam in the flashlight slot) - skipped
//              w cos of the cone's inner edge (full light inside)
struct VlLight {
    glm::vec4 pos_reach;
    glm::vec4 col_size;
    glm::vec4 dir_cos;
    glm::vec4 info;
};
struct VlRegion {
    glm::vec4  head;
    glm::ivec4 head2;
    VlLight    light[kVlMaxLights];
    glm::uvec2 cell[kVlGrid * kVlGrid];
    uint32_t   ref[kVlMaxRefs];
};
static_assert(sizeof(VlLight) == 64, "light_list.glsl VlLight");
static_assert(sizeof(VlRegion) == 32 + 64 * kVlMaxLights + 8 * kVlGrid * kVlGrid + 4 * kVlMaxRefs, "light_list.glsl VlRegion");
static_assert(sizeof(VlRegion) % 16 == 0, "std430 array stride");

enum : uint32_t { kVlShadow = 1u, kVlGlow = 2u, kVlDipped = 4u, kVlSkip = 8u };

// A light for this frame's list (lights.cpp turns them into VlLight).
struct LightIn {
    glm::vec3 pos{ 0.0f };
    float     reach = 34.0f;
    glm::vec3 col{ 0.0f };
    float     size = 0.17f;
    glm::vec3 dir{ 0.0f };
    float     cos_outer = -2.0f;       // < -1: all round
    float     cos_inner = 1.0f;
    float     falloff = 5.0f;
    int       slot = -1;
    uint32_t  flags = kVlShadow;
};

// Add a light to this frame's list (cleared by VulkanEngine::light_list_fill once uploaded).
void light_list_add(const LightIn& l);
// The buffer (kFrameOverlap regions; made on first use) - the same as light_port_lamp_buffer().
VkBuffer light_list_buffer(VmaAllocator a);
void light_list_destroy(VmaAllocator a);
// VIBE_OLD_LIGHTS=1: the list is off (the old loop over the 24 slots of the scene block).
bool light_list_old();

} // namespace vibe
