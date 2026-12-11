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
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace vibe {

namespace game { struct LevelMesh; }

constexpr uint32_t kVlMaxLights = 4096;     // (2048 with the grid; the tree takes every light of the world)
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
// THE LIGHT TREE (2026-12-01; docs/ARCHITECTURE.md "Light from far away"): a binary tree over every
// light of the world (no radius round the player), built on the CPU each frame over the lights
// sorted along a Morton curve (so a light keeps its index from frame to frame while the set stays
// the same - the neighbour reuse checks it). One node (64 bytes):
//   bmin_lum:   xyz the lights' positions' lower corner, w their summed luminance
//   bmax_reach: xyz the upper corner, w the longest reach of a light below
//   cone:       xyz the spots' mean axis, w cos of the half angle that holds every light's cone
//               (< -1: some light shines all round)
//   kids:       x, y the two children: >= 0 a node, < 0 the light -(c + 1); z lights below; w unused
struct VlNode {
    glm::vec4  bmin_lum;
    glm::vec4  bmax_reach;
    glm::vec4  cone;
    glm::ivec4 kids;
};
struct VlRegion {
    glm::vec4  head;
    glm::ivec4 head2;
    VlLight    light[kVlMaxLights];
    glm::uvec2 cell[kVlGrid * kVlGrid];
    uint32_t   ref[kVlMaxRefs];
    // the tree: x nodes in use (0: the grid is used), y the root (a node, or < 0 one light),
    // z the reuse buffer's width (half the render width; 0: no reuse), w its height
    glm::ivec4 head3;
    // x, y: the band (m from the eye) over which shadowed lights turn into light sprites
    // (unshadowed, diffuse only); z the reuse taps (0: none); w unused
    glm::vec4  head4;
    VlNode     node[kVlMaxLights];
};
static_assert(sizeof(VlLight) == 64, "light_list.glsl VlLight");
static_assert(sizeof(VlNode) == 64, "light_list.glsl VlNode");
static_assert(sizeof(VlRegion) == 32 + 64 * kVlMaxLights + 8 * kVlGrid * kVlGrid + 4 * kVlMaxRefs + 32 + 64 * kVlMaxLights, "light_list.glsl VlRegion");
static_assert(sizeof(VlRegion) % 16 == 0, "std430 array stride");

// flags: 16 = a LIGHT SPRITE - the cheap class (the reference game's): no shadow ray, diffuse only,
// summed exactly wherever it reaches (lit windows, signs). Any light seen from beyond the far
// band (head4) is treated as one too.
enum : uint32_t { kVlShadow = 1u, kVlGlow = 2u, kVlDipped = 4u, kVlSkip = 8u, kVlSprite = 16u,
                  kVlFine = 32u,        // (kVlFine: a set light over small things - its shadow ray starts 8 mm off the surface, deferred_lighting.frag)
                  kVlMatte = 64u };     // (kVlMatte: a set light from behind its subject - no highlight, deferred_lighting.frag)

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
// A room's lamp (descriptors.cpp: a package's `lightin`, x kRoomLampPower) as a SPOT (2026-12-10, agent "mallnight";
// place_package.h RoomLamp): the room lamp's white light, reach and law (lights.cpp lamp_light), with that axis and
// cone - the cone is the lamp list's (light_list.glsl vl_at), nothing new in the shaders. No slot of the scene block
// (the slots' readers - fog, grass, the ground's passes - have no cone).
constexpr float kRoomSpotReach = 12.0f;     // (m: a room spot's reach - lights.cpp; mount one no higher than ~10 m over what it lights)
constexpr float kRoomLampPower = 2.1f;      // (a room lamp's strength 1 -> its light; 3.0 bleached the white walls)
void light_list_add_room_spot(glm::vec3 pos, float power, glm::vec3 dir, float cos_inner, float cos_outer);
// The buffer (kFrameOverlap regions; made on first use) - the same as light_port_lamp_buffer().
VkBuffer light_list_buffer(VmaAllocator a);
void light_list_destroy(VmaAllocator a);
// VIBE_OLD_LIGHTS=1: the list is off (the old loop over the 24 slots of the scene block).
bool light_list_old();
// The light tree is in use (the list on, VIBE_NO_LIGHT_TREE unset): every lamp of the world goes in,
// not those within 800 m (descriptors.cpp, lights.cpp).
bool light_tree_on();

// Lights that belong to a building's model (home coordinates; registered once as the model is
// placed - rocket.cpp): the lit rooms of a facade of interior-mapped windows (material g_t_window:
// one light sprite per lit section of a few rooms and floors, by the room shader's own lit-room
// rule, interior_window.glsl) and its neon signs (g_neon_*: one sprite per few metres of tube).
// The office's glazing (o_glass): one sprite per few metres of glass, the hall's light at night.
// Called with each dressed mesh group (world positions); groups of other names are ignored.
void light_static_from_mesh(const game::LevelMesh& m, const std::string& name, glm::vec3 off = glm::vec3(0.0f), int owner = -1);      // (owner: a place package's slot - its lights are kept in its model's terms and carried into the chart by its frame, VulkanEngine::pkg_frame)
//      // (off: added to every corner - a place package's model is kept from its own base)

// THE NEIGHBOUR REUSE (the reference's spatial pass, here over last frame's picks): per half-
// resolution pixel the light picked of "the rest" and its weight, three frames' regions. Device
// memory; made / grown for the render size, bound at deferred set binding 31.
VkBuffer light_reuse_buffer(VmaAllocator a, VkExtent2D render);
void light_reuse_destroy(VmaAllocator a);

} // namespace vibe
