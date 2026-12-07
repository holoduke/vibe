#pragma once

// Implementation-private header for vk_engine's split-up .cpp files. Holds
// the shared statics — push-constant + UBO layouts, RT extension function
// pointers, the validation messenger callback, and small math/RNG helpers
// that several engine sections reach for. Outside of `src/engine/vk_engine/`
// nothing should include this file.

#include "engine/vk_engine.h"
#include "engine/log.h"
#include "engine/vk_initializers.h"

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <algorithm>

#include "engine/world_places.h"      // (the level's ground shapes in the scene constants; after the headers above: included first, min / max end up as macros in what follows)

// SHADER HOT RELOAD (engine/shader_hot.h; VIBE_HOT=1): every pipeline the engine's files bind, destroy or
// make as a compute pipeline goes through these three hooks, so a shader edited while the game runs can be
// swapped in without its owner knowing. Without VIBE_HOT each is the plain Vulkan call after one flag read.
// Rule: bind and destroy pipelines with exactly these names, in a file that includes this header.
#include "engine/shader_hot.h"
#define vkCmdBindPipeline(...)        ::vibe::hot::cmd_bind_pipeline(__VA_ARGS__)
#define vkDestroyPipeline(...)        ::vibe::hot::destroy_pipeline(__VA_ARGS__)
#define vkCreateComputePipelines(...) ::vibe::hot::create_compute_pipelines(__VA_ARGS__)

namespace vibe {

// A level paved pad (a .col file's `pad` line, place-local) as solid boxes in `out`: from `deep` under
// `base` to its top, tiles of at most 32 m; a sloping pad gives none. Returns how many (rocket.cpp).
int paved_colliders(std::vector<collision::AABB>& out, glm::vec3 base, float x0, float z0, float x1, float z1, float h0, float h1, float deep);
// The top of the highest SLOPING pad (h0 != h1: a ramp; a level one is a box) over (x, z), -1e30 if none. The
// player's floor as the stone bridge's deck is (game_loop.cpp ground_at); the physics has it as triangles
// (world.cpp phys_stream_tick, PhysicsWorld::kStaticPaving).
template <class Pads>          // (drive_pads_: a vector of VulkanEngine::DrivePad)
inline float sloped_pad_top(const Pads& pads, float x, float z) {
    float top = -1e30f;
    for (const auto& p : pads) {
        if (std::abs(p.h1 - p.h0) <= 1e-3f || x < p.x0 || x > p.x1 || z < p.z0 || z > p.z1) continue;
        const float t = (std::clamp)((x - p.x0) / (std::max)(p.x1 - p.x0, 0.01f), 0.0f, 1.0f);
        top = (std::max)(top, p.h0 + (p.h1 - p.h0) * t);
    }
    return top;
}

// The shuttle bus's two places on the coast road (npc_world.cpp npc_set_ground gives them to the
// NPC world, which lays a stop either side of the road 12 m before and after the nearest point;
// highway_furniture.cpp leaves the guard rail, lamps and reflector posts out there).
inline constexpr glm::vec2 kBusStopHints[2] = { glm::vec2(1534.8f, -430.0f), glm::vec2(1680.0f, 760.0f) };
// (the first is the airfield's mouth; its stops stand this many metres north of it along the road - bus_stop_hints)
inline constexpr float kAirfieldStopNorth = 70.0f;
// ... and every place it has: those two and the one by the mine's haul road, worked out from the roads (highway_furniture.cpp).
std::vector<glm::vec2> bus_stop_hints(float water_level, glm::vec3* mine_work = nullptr);

// How tinted a pane of glass (a -3 material) is, from its colour: 0 clear (every window's
// colour, green 0.075 .. 0.085), 1 privacy glass (green 0.02 and below; rocket.cpp g_glass_t).
// glass.frag darkens what is seen through it by this (push constant grass_params.w).
inline float glass_shade(glm::vec3 tint) { return glm::clamp((0.07f - tint.g) / 0.05f, 0.0f, 1.0f); }

// ---- Validation layer toggle ----
// Debug builds: always on. Release builds: OFF by default (validation
// is far too slow for shipping), but force-enable when the env var
// VIBE_VK_VALIDATION is set to a non-empty value. This lets us run
// the normal Release exe WITH SYNC + GPU-ASSISTED validation to
// diagnose intermittent device-lost crashes that leave no signal in
// a plain Release build (validation was previously compiled out, so
// "vk_err=0" was meaningless — nothing was checking).
inline bool vk_validation_enabled() {
#ifndef NDEBUG
    return true;
#else
    static const bool v = []{
        const char* e = std::getenv("VIBE_VK_VALIDATION");
        return e != nullptr && e[0] != '\0';
    }();
    return v;
#endif
}

// Path of the autosaved settings file relative to CWD.
// VIBE_CFG=<path>: another settings file (test runs use a copy, so a game the user is playing is not disturbed).
inline const char* const kSettingsPath = std::getenv("VIBE_CFG") ? std::getenv("VIBE_CFG") : "vibe_settings.cfg";

// Pi constants used by several engine sections. Float-precision; matches the
// literal `3.14159265f` previously scattered across combat / world / helpers.
inline constexpr float kPi     = 3.14159265358979f;
inline constexpr float kHalfPi = 1.57079632679490f;
inline constexpr float kTwoPi  = 6.28318530717958f;

// Stage flags used for every vkCmdPushConstants call against pipeline_layout_.
// The PushConstants struct is consumed by the vertex, fragment, tessellation-
// control AND tessellation-evaluation stages (see init_pipeline). Same bit
// pattern was previously inlined at 16+ call sites; lifting it removes both
// the line-noise and the per-site mismatch risk.
inline constexpr VkShaderStageFlags kPushConstantStages =
    VK_SHADER_STAGE_VERTEX_BIT |
    VK_SHADER_STAGE_FRAGMENT_BIT |
    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;

// ---- Shared push-constant + UBO layouts ----

// Per-draw push constants for the cube/cylinder raster pipeline. The depth
// pre-pass uses the same layout (depth_pipeline_'s shader ignores everything
// past mvp/model); grass.vert reads `grass_params` and ignores the rest.
// 256 bytes total — see static_assert in helpers.cpp.
struct PushConstants {
    glm::mat4 mvp        = glm::mat4(1.0f);
    glm::mat4 model      = glm::mat4(1.0f);
    // prev_view_proj × prev_model. cube.vert emits `vPrevClip` from this
    // and cube.frag turns it into a screen-space motion vector (location=1)
    // for the TAA / SVGF pass.
    glm::mat4 prev_mvp   = glm::mat4(1.0f);
    glm::vec4 color      = glm::vec4(1.0f);
    glm::vec4 emissive   = glm::vec4(0.0f);
    // x: albedo idx (-1 = none), y: normal idx (-1 = none), z: uv scale,
    // w: 0 = world-space triplanar, 1 = object-space triplanar, 2 = terrain.
    glm::vec4 tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
    // Grass-only knobs (read by grass.vert):
    //   x: max draw distance (m). beyond this the vertex shader collapses
    //      the blade to a degenerate triangle so the rasteriser drops it.
    //   y: wind strength (peak side-sway in metres at the blade tip).
    //   z: time (seconds; drives the wind sin).
    //   w: unused.
    glm::vec4 grass_params = glm::vec4(80.0f, 0.04f, 0.0f, 0.0f);
};

// (struct SceneUBO, the per-frame scene block: vk_engine/scene_ubo.h - included only by the files that name its fields)
struct SceneUBO;
// Materials at the water and the sea's surface switches (water_wet.cpp): fills water_wet / water_grid.
void water_wet_fill(SceneUBO& d);
const glm::vec4* hw_junction_scene();      // (highway_field.cpp: four vec4 a junction, highway::kJnMax of them, in the chart's coordinates)
// The wind sea's height (m about the level) from the FFT cascades read back from the GPU, and the
// bound of it the shader's hit search uses (water_sim.cpp; the CPU twin of water_waves.glsl).
float water_fft_height(float x, float z);
float water_fft_bound();
// The cascades' slope / fold / height picture and its sampler (deferred_lighting.cpp binding 29:
// the reflected caustics); null before water_sim.cpp made them.
void water_sim_grad_view(VkImageView& view, VkSampler& sampler);
// The water's level under the datum rt_.water_level at (x, z) (<= 0; water_fx.cpp, the twin of
// shaders/water_level.glsl): the open sea 1 m under it, the river falling to it down its course.
float water_level_off(float x, float z);
void  water_set_tide(float t);      // the sea's tide over its level (m; water_fx.cpp THE TIDE)
float water_tide();
// The piers standing in the river, for the foam behind them (water_fx.cpp; scene_ubo.glsl river_piers).
void river_piers_clear();
// top: the height of its top (1e5 = unknown, a wall standing out of the water); a stone whose top lies
// under the water is a round stone in the solver's bed and a hump in the stream's surface (river_piers w).
void river_pier_add(glm::vec2 p, float half_width, float top = 1e5f);
// The boulders standing in the water (scatter.cpp adds them; their boxes near a place, for a walker: props.cpp).
void water_boulder_add(glm::vec2 p, float ground, float r);
void water_boulder_colliders(glm::vec3 c, float reach, std::vector<collision::AABB>& out);
void river_piers_stone_bridge(glm::vec3 a, glm::vec3 b, const std::function<float(float, float)>& ground, float water_level);
int  fall_mist_fill(glm::vec4* pos8, glm::vec4* str2, glm::vec3 eye, float water_level);      // (the waterfalls' feet near the eye: froxel_fog.comp's mist)
constexpr int kRiverPiers = 64;      // (SceneUBO::river_piers; scene_ubo.glsl)
int  river_piers_fill(glm::vec4* out, glm::vec4* out_u, glm::vec3 eye, float water_level);      // (out_u: the current at each, four a vec4)
// The same piers, rocks and boulders as raised bed for the shallow-water solver (water_fx.cpp;
// water_solver.cpp): x z, radius, w = the centre's height of a round stone, or >= 5e4 for a wall
// (a pier, a rock standing out of the water). Those within `reach` of c; returns a signature that
// changes when the list does.
uint64_t water_bed_obstacles(glm::vec2 c, float reach, std::vector<glm::vec4>& out);
// The open sea's weight at (x, z) (0 inland, 1 out at sea; water_fx.cpp - the shader's wt_sea_k).
float water_sea_weight(float x, float z);
// The surf's height over the sea's level at (x, z) for the bed z0 over that level and its slope
// (water_fx.cpp, the CPU twin of shaders/water_surf.glsl su_at); brk (may be null): how hard a
// front breaks there now, 0..1 (the spray off the breakers, water_spray.cpp).
float surf_eta(float x, float z, float z0, float beta, float t, float W, glm::vec2 drift, float* brk);
// The lighting ports' per-frame numbers that passes other than the scene block need (light_port.cpp).
struct LightPortFrame {
    float cache_scale = 1.0f;    // this frame's scale of the bounce-light caches (< 1: the sky's light dropped suddenly)
};
const LightPortFrame& light_port_frame();
// Lamps beyond the scene block's 24 slots, this frame (position, intensity): update_scene_ubo
// hands them over, light_port_fill puts them in the lamp list.
void light_port_extra_lamps(const glm::vec4* lamps, size_t n);
// More of them, added to those (white: the ceiling lamp of a room - neutral white, not the warm glow of a lantern).
void light_port_add_lamps(const glm::vec4* lamps, size_t n, bool white);
// Which of the scene block's slots hold the ceiling lamp of a room this frame (bit k = slot k).
void light_port_white_slots(uint32_t mask);
// Is the lamp list in use (the setting, or VIBE_LP_LAMP_PICK)?
bool light_port_pick_on(bool setting);
// The lamp list's buffer (deferred pass binding 26; made on first use) and its release.
VkBuffer light_port_lamp_buffer(VmaAllocator a);
void light_port_destroy(VmaAllocator a);
// Last frame's lit picture for the screen march (deferred pass binding 28; null until one was
// kept) and the copy that keeps it (end of the deferred pass; src in TRANSFER_SRC layout).
VkImageView light_port_prev_lit();
void light_port_copy_lit(VkCommandBuffer cmd, VkDevice dev, VmaAllocator a, VkImage src, VkExtent2D ext, VkFormat fmt);

// The visibility pass (render/light_vis.cpp, 2026-12-05): the sun's shadow and the occlusion rays traced before
// the lighting pass, over a tile list - at the quarter rate one pixel of each 2 x 2 a frame.
// light_vis_frame_bits: this frame's mode from the settings (lv_tiles, lv_quarter) as scene.lp_flags.x bits;
// _stale: the pictures must be made again (call _prepare with the GPU idle); _bindings: the views of the
// lighting set's bindings 33..40 and 42 and the buffer of 41; _dispatch: records the pass (true when it ran).
struct RtSettings;
int  light_vis_frame_bits(const RtSettings& rt, bool rt_ready, uint64_t frame);
bool light_vis_stale(VkExtent2D ext);
void light_vis_prepare(VkDevice dev, VmaAllocator al, VkCommandBuffer cb, VkPipelineCache cache,
                       VkPipelineLayout layout, VkExtent2D ext);
void light_vis_bindings(VkImageView views[9], VkBuffer& list);
bool light_vis_dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet set, const void* pc, uint32_t pc_size, VkExtent2D ext);
void light_vis_destroy(VkDevice dev, VmaAllocator al);

// The notice while background pipelines compile (loader_screen.cpp; from vkpipe::compile_status):
// what is happening, n of m, which one, the estimated time left; fades out when done. Call
// between ImGui::NewFrame and ImGui::Render.
void draw_compile_notice();
void pipeline_cache_checkpoint();       // (pipelines_setup.cpp) the driver's compiled pipelines to disk now, when there are new ones

// ---- KHR ray tracing entry points ----
//
// Not exported by vulkan-1.lib; loaded once at device-create time and
// shared across rt.cpp / world.cpp / pipeline.cpp via this struct. The
// definition lives in helpers.cpp.
struct RtFuncs {
    PFN_vkCreateAccelerationStructureKHR create_as = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroy_as = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR cmd_build_as = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR get_as_device_addr = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR get_as_build_sizes = nullptr;
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmd_write_as_props = nullptr;
    PFN_vkCmdCopyAccelerationStructureKHR cmd_copy_as = nullptr;
    // VK_KHR_ray_tracing_position_fetch is on (setup.cpp): every BLAS is built with
    // ALLOW_DATA_ACCESS (blas_data_access_flag) and the deferred pass reads a hit triangle's
    // corners for its true normal (light_port.cpp).
    bool pos_fetch = false;
};
extern RtFuncs g_rt;
// The extra BLAS build flag position fetch needs (0 when it is off).
inline VkBuildAccelerationStructureFlagsKHR blas_data_access_flag() {
    return g_rt.pos_fetch ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_BIT_KHR : 0u;
}
void load_rt_functions(VkDevice device);

// Validation messenger callback — increments g_validation_warning_count /
// g_validation_error_count from vk_engine.h and forwards the message to the
// engine logger.
VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*);

// ---- Geometry / animation helpers ----

// Spark "temperature" gradient. t ∈ [0, 1], 0 = cooled / dim ember,
// 1 = freshly emitted yellow-white.
glm::vec3 spark_blackbody(float t);

// Rotate the local +Y axis to point along `dir`, then translate to `pos`.
// Used by projectile + spark trail rendering to align the cylinder mesh
// to its current velocity vector.
glm::mat4 align_local_y_to(glm::vec3 pos, glm::vec3 dir);

// Quaternion-only counterpart of align_local_y_to — used at Jolt body
// spawn time where the engine needs an orientation, not a full transform.
glm::quat align_local_y_to_quat(glm::vec3 dir);

// Compute the world-space AABB of an axis-aligned local box (half-extents
// `he`, centred at the local origin) under a rigid/non-shearing transform
// `m`. Closed-form alternative to the 8-corner loop: extent = |R| * he
// where R is the rotation/scale 3x3 — saves ~120 mul + 24 min/max per call
// and is exact for any rotation-and-scale transform (which is everything
// Jolt produces for rigid bodies).
inline void world_aabb_of_box(const glm::mat4& m, const glm::vec3& he,
                              glm::vec3& out_min, glm::vec3& out_max) {
    const glm::mat3 R(m);
    const glm::vec3 ext = glm::abs(R[0]) * he.x +
                          glm::abs(R[1]) * he.y +
                          glm::abs(R[2]) * he.z;
    const glm::vec3 ctr(m[3]);
    out_min = ctr - ext;
    out_max = ctr + ext;
}

// Smoothstep-ish curve for viewmodel recoil offset given how much of the
// recoil-stroke duration has already elapsed.
float recoil_kick(float t_remaining, float duration, float stroke);

// ---- Deterministic RNG used for box / spark spawns ----
uint32_t xorshift32(uint32_t& s);
float    frand(uint32_t& s);
float    frand_range(uint32_t& s, float a, float b);

// ---- Buffer / acceleration-structure address lookups ----
VkDeviceAddress buffer_device_address(VkDevice device, VkBuffer buffer);
// Acceleration-structure scratch memory must start on a multiple of the
// GPU's scratch alignment (AMD: a fault / device lost when it does not).
// Scratch buffers are made kAsScratchPad bytes larger and the address rounded up.
constexpr VkDeviceSize kAsScratchPad = 256;
inline VkDeviceAddress scratch_device_address(VkDevice device, VkBuffer buffer) {
    return (buffer_device_address(device, buffer) + (kAsScratchPad - 1)) & ~VkDeviceAddress(kAsScratchPad - 1);
}
VkDeviceAddress as_device_address(VkDevice device, VkAccelerationStructureKHR as);
// VIBE_CHECK_TLAS=1: the live acceleration structures' addresses are kept (helpers.cpp) and
// rebuild_tlas checks every instance against them (rt.cpp).
bool as_check_enabled();
bool as_address_live(VkDeviceAddress a, uint64_t frame);      // (also notes the frame it was referred to in)
void as_check_idle();      // (the device is idle - shutdown: what is destroyed after it is in use nowhere)

// ---- Descriptor wiring ----
//
// Writes the scene desc set's bindings 0–5 (UBO, TLAS, materials, albedo[N],
// normal[N], prev_transforms). Called once after init_rt(); buffer/TLAS/view
// handles are stable for the life of the engine.
void write_scene_descriptors_once(
    VkDevice device, VkDescriptorSet set,
    VkBuffer ubo, VkAccelerationStructureKHR tlas, VkBuffer materials,
    VkBuffer prev_transforms,
    const VkImageView* albedo_views, const VkImageView* normal_views,
    uint32_t tex_count, VkSampler tex_sampler,
    const VkImageView* spom_height_views, uint32_t spom_count,
    VkImageView grass_mask_view,
    VkImageView fog_wisp_view,
    VkBuffer reservoir_prev,
    VkBuffer reservoir_cur);

// Hash + value noise shared by the terrain sculpt / texture bakes.
inline float fbm_hash(float x, float y) {
    float n = std::sin(x * 12.9898f + y * 78.233f) * 43758.5453f;
    return n - std::floor(n);
}
inline float fbm_noise2(float x, float y) {
    float ix = std::floor(x), iy = std::floor(y);
    float fx = x - ix,        fy = y - iy;
    float a = fbm_hash(ix,        iy);
    float b = fbm_hash(ix + 1.0f, iy);
    float c = fbm_hash(ix,        iy + 1.0f);
    float d = fbm_hash(ix + 1.0f, iy + 1.0f);
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    return (a * (1 - ux) + b * ux) * (1 - uy) +
           (c * (1 - ux) + d * ux) * uy;
}

// Hash + value-noise with analytical derivatives, matching the
// `noised()` GLSL helper in terrain_raymarch.frag. The brush's
// "FBM erosion" mode uses this so a stroke's high-frequency detail
// matches the procedural raymarched terrain in character.
} // namespace vibe
