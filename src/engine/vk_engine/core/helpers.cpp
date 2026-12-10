// Implementation of the shared statics declared in
// src/engine/vk_engine/internal.h. Everything in this TU is engine-wide:
// validation messenger callback, the RT extension function-pointer table,
// the per-draw push-constant + per-frame UBO layouts, and a handful of
// small math / RNG helpers reached for by multiple sections of the engine.

#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/scene_ubo.h"

#include <cmath>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vibe {

// 240 bytes — past the Vulkan 128-byte minimum guarantee but well within the
// 256-byte limit every modern desktop GPU exposes. If a target device caps
// at 128, this layout would need to spill into a small per-draw UBO.
static_assert(sizeof(PushConstants) == 256, "push constant layout");
// 352 → 368 (terrain_extra) → 400 (water_params + water_color)
//     → 432 (water_color_shallow + water_shore) → 448 (fog_band)
//     → 464 (terrain_rt_extra) → 512 (grass_color_top + bottom + ground)
//     → 528 (grass_color_ground_far) → 544 (grass_shadow_params)
//     → 576 (water_foam_color + water_foam_params, +32 for shore foam UI)
//     → 608 (grass_shore_color + grass_shore_params, shoreline tint UI)
//     → 640 (terrain_shore_color + terrain_shore_params, terrain shore tint)
//     → 672 (distance_fog_color + distance_fog_params, exp² distance fog)
//     → 704 (terrain_shore_general_color + params, bare-terrain shore tint)
//     → 720 (terrain_sand_color, slider for the beach base colour)
//     → 752 (water_river_extra + water_river_extinct, river-style tuning)
//     → 784 (spom_params, slider for SPOM bump depth)
//     → 800 (terrain_local_info, reserved)
//     → 4896 (terrain_max_grid[256], 32x32 hi-Z max-cell grid).
//     → 4912 (terrain_disp_params, rocky-grass disp amp/smooth/POM far).
//     → 4960 (terrain_antitile_params + grass_shadow_on_terrain_params +
//             grass_side_lit_params, 3 vec4 trailing batch).
//     → 5008 (voxel_origin + voxel_dims + voxel_grid, Session B voxel RT).
//     → 6064 (road_info + road_bbox + road_pts[64], castle road polyline).
//     → 6096 (grass_rm_params + grass_rm_params2, grass blade shadows).
//     → 6208 (lamp_lights[2], road lanterns).
//     → 6272 (raymarched terrain palette, 4 x vec4).
//     → 6672 (craters[24] + crater_info).
//     → 6944 (ripples[16] + ripple_info, water splash rings).
//     → 7200 (fx_lights[8] + fx_light_col[8], gun flash / tracer glow).
//     → 7296 (lamp_lights[2] -> [8]: every lantern near the eye is a light).
//     → 7344 (flash_pos / flash_dir / flash_col, the hand flashlight).
//     → 7408 (flash_vp, the flashlight's small-plant shadow map).
//     → 7424 (lamp_info, lantern small-plant shadow maps).
//     → 7456 (cloud_a / cloud_b: cloud shadows follow the real clouds).
//     → 7968 (footprints[32]: prints in the snow).
//     → 7984 (season weights).
//     → 8448 (the globe: chart frame + FBM lattice).
//     → 9376 (wm_cache, wm_cache1: the world's slow fields as textures).
//     → 9696 (lamp_lights[8] -> [24]: a row of street lamps lights the road far ahead).
//     → 9760 (flower_field[4]: the flowering meadow's fields, for the ground's far colour).
//     → 9824 (hw_jn[4]: the junction of a side road with a highway).
//     → 9920 (lp_flags, lp_params, lp_vp: the lighting ports, light_port.cpp).
//     → 9952 (water_wind, water_swell: the wind on the water, the swell at the eye).
//     → 10080 (river_piers[8]: foam behind the piers in the river).
//     → 11248 (stream_info, stream_box[8], stream_pts[64]: the stream, engine/water_course.h).
//     → 11504 (river_piers[8] -> [24]: the rocks in the water join the piers).
//     → 11520 (water_body: the player's body, which the lilies part round).
//     → 11584 (water_fft, water_fft_L, water_rip, water_flags: the wind sea's cascades, the ripple field, water_sim.cpp).
//     → 11600 (water_sun: the sun's disc through the clouds, for the water's glints).
//     → 11632 (water_sw, water_sw2: the shallow-water solver's window, water_solver.cpp).
//     → 11664 (water_wet, water_grid: materials at the water, the sea's grid, water_wet.cpp).
//     → 13072 (stream_box[8] -> [16], stream_pts[64] -> [128]: a longer stream with tighter bends).
//     → 13136 (hw_jn[4] -> [8]: two junctions, the castle lane's and the airfield's mouth).
//     → 13536 (river_piers[24] -> [48]: the small boulders in the water part the current too).
//     → 13728 (river_piers_u[12]: the current at each stone - its standing waves did not change at the stream's joints).
//     → 14048 (river_piers[48] -> [64], river_piers_u[12] -> [16]: every stone near the eye parts the water).
//     → 14208 (fall_mist[8], fall_mist_s[2]: the waterfalls' mist in the fog volume).
//     → +64 (hw_jn[8] -> [12]: a third junction, the mouth of the quarry's dirt road; 2026-12-03).
//     → +128 (hw_jn[12] -> [20]: a fourth and a fifth record - a bus bay, Shoreside's mouth on the south highway; 2026-12-03).
//     → +16 (layout_end: the block's last member, the check of exe against shaders folder; 2026-12-04).
//     → +64 (hw_jn[20] -> [24]: a sixth record, the launch site's mouth; 2026-12-04).
//     → +384 (hw_jn[24] -> [48]: kJnMax 12 - the service station's mouth, and room; 2026-12-04).
//     → +256 (hw_jn[48] -> [64]: kJnMax 16 - the race track's access road, and room; 2026-12-04).
//     → +1024 (hw_jn[64] -> [128]: kJnMax 32 - the sixteen were full; 2026-12-07).
//     → +7104 (people_cbound[12], people_caps[432]: people's capsules for the light; 2026-12-07).
//     → +7296 (stream_course / stream_crange / stream_cdepth[8], stream_box[16] -> [64], stream_pts[128] -> [512]: several streams; 2026-12-10).
static_assert(sizeof(SceneUBO) == 14256 + 33 * 16 + 64 + 128 + 16 + 64 + 384 + 256 + 1024 + 7104 + 7296, "scene ubo layout");
static_assert(offsetof(SceneUBO, layout_end) + sizeof(glm::vec4) == sizeof(SceneUBO), "layout_end is the scene block's last member: add new members before it");      // (+ where people stand: people_info, people_blob)
// was:      // (+ the level's ground shapes, 2026-12-01)
// (the level's ground shapes, places::GpuStamps, were in the block until 2026-12-09: a storage buffer now - ground_shapes.cpp, binding 78)
// was: 14256      // (+16: car_flex, 2026-11-27; +48: weather, weather_b, weather_c, 2026-12-01)

RtFuncs g_rt;

// VIBE_CHECK_TLAS=1: every acceleration structure's address is kept while it lives (the
// address query and the destroy go through these two wrappers), and rebuild_tlas checks each
// instance's reference against them before the build (rt.cpp) - the CPU side of the
// validation layer's VUID-vkCmdBuildAccelerationStructuresKHR-pInfos-12281, which names only
// an instance number; this names the block it is in and the frame.
namespace {
std::mutex g_as_mx;
std::unordered_map<uint64_t, VkDeviceAddress> g_as_addr;      // live structure -> its address (once asked)
std::unordered_set<VkDeviceAddress> g_as_live;
std::unordered_map<VkDeviceAddress, uint64_t> g_as_buf;      // address -> the buffer its structure lies in
std::unordered_map<uint64_t, uint64_t> g_as_buf_of;           // structure -> that buffer
PFN_vkCreateAccelerationStructureKHR g_as_real_create = nullptr;
PFN_vkCmdBuildAccelerationStructuresKHR g_as_real_build = nullptr;
PFN_vkCmdCopyAccelerationStructureKHR g_as_real_copy = nullptr;
std::unordered_set<uint64_t> g_as_built;                      // structures a build was recorded for
std::unordered_set<VkDeviceAddress> g_as_unbuilt;             // addresses asked for before any build was recorded
PFN_vkDestroyAccelerationStructureKHR g_as_real_destroy = nullptr;
PFN_vkGetAccelerationStructureDeviceAddressKHR g_as_real_addr = nullptr;
std::unordered_map<VkDeviceAddress, uint64_t> g_as_used;     // address -> the last frame a TLAS build referred to it
uint64_t g_as_frame = 0;
VKAPI_ATTR void VKAPI_CALL as_check_destroy(VkDevice d, VkAccelerationStructureKHR as, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> lk(g_as_mx);
        if (auto it = g_as_addr.find(uint64_t(as)); it != g_as_addr.end()) {
            // (a structure a TLAS build of the last frames referred to may still be read by the GPU)
            if (auto u = g_as_used.find(it->second); u != g_as_used.end()) {
                if (g_as_frame < u->second + 4)
                    log::errorf("[rt] TLAS check: 0x%llx destroyed in frame %llu, a TLAS build of frame %llu referred to it",
                                (unsigned long long)it->second, (unsigned long long)g_as_frame, (unsigned long long)u->second);
                g_as_used.erase(u);
            }
            g_as_buf.erase(it->second);
g_as_unbuilt.erase(it->second);
            g_as_live.erase(it->second); g_as_addr.erase(it);
        }
        g_as_buf_of.erase(uint64_t(as));
        g_as_built.erase(uint64_t(as));
    }
    g_as_real_destroy(d, as, a);
}
VKAPI_ATTR VkResult VKAPI_CALL as_check_create(VkDevice d, const VkAccelerationStructureCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkAccelerationStructureKHR* out) {
    const VkResult r = g_as_real_create(d, ci, a, out);
    if (r == VK_SUCCESS) { std::lock_guard<std::mutex> lk(g_as_mx); g_as_buf_of[uint64_t(*out)] = uint64_t(ci->buffer); }
    return r;
}
VKAPI_ATTR void VKAPI_CALL as_check_build(VkCommandBuffer cmd, uint32_t n, const VkAccelerationStructureBuildGeometryInfoKHR* infos, const VkAccelerationStructureBuildRangeInfoKHR* const* ranges) {
    {
        std::lock_guard<std::mutex> lk(g_as_mx);
        for (uint32_t k = 0; k < n; ++k) {
            g_as_built.insert(uint64_t(infos[k].dstAccelerationStructure));
            if (auto it = g_as_addr.find(uint64_t(infos[k].dstAccelerationStructure)); it != g_as_addr.end()) g_as_unbuilt.erase(it->second);
        }
    }
    g_as_real_build(cmd, n, infos, ranges);
}
VKAPI_ATTR void VKAPI_CALL as_check_copy(VkCommandBuffer cmd, const VkCopyAccelerationStructureInfoKHR* ci) {
    {   // (a copy fills its target as a build does)
        std::lock_guard<std::mutex> lk(g_as_mx);
        g_as_built.insert(uint64_t(ci->dst));
        if (auto it = g_as_addr.find(uint64_t(ci->dst)); it != g_as_addr.end()) g_as_unbuilt.erase(it->second);
    }
    g_as_real_copy(cmd, ci);
}
VKAPI_ATTR VkDeviceAddress VKAPI_CALL as_check_addr(VkDevice d, const VkAccelerationStructureDeviceAddressInfoKHR* i) {
    const VkDeviceAddress r = g_as_real_addr(d, i);
    std::lock_guard<std::mutex> lk(g_as_mx);
    g_as_addr[uint64_t(i->accelerationStructure)] = r;
    g_as_live.insert(r);
    if (!g_as_built.count(uint64_t(i->accelerationStructure))) g_as_unbuilt.insert(r);
    if (auto b = g_as_buf_of.find(uint64_t(i->accelerationStructure)); b != g_as_buf_of.end()) g_as_buf[r] = b->second;
    return r;
}
}
bool gpu_map_buffer_live(uint64_t buffer);      // (mem_log.cpp)
bool as_check_enabled() {
    static const bool on = std::getenv("VIBE_CHECK_TLAS") != nullptr;
    return on;
}
void as_check_idle() {
    std::lock_guard<std::mutex> lk(g_as_mx);
    g_as_used.clear();
}
bool as_address_live(VkDeviceAddress a, uint64_t frame) {
    std::lock_guard<std::mutex> lk(g_as_mx);
    g_as_frame = frame;
    g_as_used[a] = frame;
    if (g_as_live.count(a) == 0) return false;
    // (the structure lives, but does the buffer it lies in? One freed under a live structure is what the
    //  validation layer calls "an invalid acceleration structure reference" as well - mem_log.cpp's map knows)
    if (auto b = g_as_buf.find(a); b != g_as_buf.end() && !gpu_map_buffer_live(b->second)) return false;
    if (g_as_unbuilt.count(a)) return false;      // (no build was ever recorded for it: its memory is not a structure yet)
    return true;
}

void load_rt_functions(VkDevice device) {
    g_rt.create_as = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
        vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR"));
    g_rt.destroy_as = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
        vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"));
    g_rt.cmd_build_as = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
        vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR"));
    g_rt.get_as_device_addr = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
        vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR"));
    g_rt.get_as_build_sizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
        vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR"));
    g_rt.cmd_write_as_props = reinterpret_cast<PFN_vkCmdWriteAccelerationStructuresPropertiesKHR>(
        vkGetDeviceProcAddr(device, "vkCmdWriteAccelerationStructuresPropertiesKHR"));
    g_rt.cmd_copy_as = reinterpret_cast<PFN_vkCmdCopyAccelerationStructureKHR>(
        vkGetDeviceProcAddr(device, "vkCmdCopyAccelerationStructureKHR"));
    if (as_check_enabled()) {      // (VIBE_CHECK_TLAS: above)
        g_as_real_destroy = g_rt.destroy_as;   g_rt.destroy_as = &as_check_destroy;
        g_as_real_create = g_rt.create_as;     g_rt.create_as = &as_check_create;
        g_as_real_build = g_rt.cmd_build_as;   g_rt.cmd_build_as = &as_check_build;
        g_as_real_copy = g_rt.cmd_copy_as;     g_rt.cmd_copy_as = &as_check_copy;
        g_as_real_addr = g_rt.get_as_device_addr; g_rt.get_as_device_addr = &as_check_addr;
    }
}

#ifdef _WIN32
void log_call_stack(const char* tag);     // (big_alloc_log.cpp)
#endif

VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*) {
    const char* msg = data && data->pMessage ? data->pMessage : "(no message)";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        g_validation_error_count.fetch_add(1, std::memory_order_relaxed);
        log::errorf("[vk] %s", msg);
#ifdef _WIN32
        // The first three of each kind of error also name the code that made the bad call (the layer
        // calls back on that thread; an error found at submit time shows the submit instead).
        static std::mutex m;
        static std::unordered_map<std::string, int> seen;
        const char* id = data && data->pMessageIdName ? data->pMessageIdName : "?";
        bool show = false;
        { std::lock_guard<std::mutex> lk(m); show = ++seen[id] <= 3; }
        if (show) log_call_stack(id);
#endif
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        g_validation_warning_count.fetch_add(1, std::memory_order_relaxed);
        log::warnf( "[vk] %s", msg);
    } else {
        log::infof( "[vk] %s", msg);
    }
    return VK_FALSE;
}

// Spark "temperature" gradient. `t` is 0 = cooled / dim, 1 = freshly emitted /
// hot orange-yellow. Peak intensity is intentionally below pure white so a
// cluster of sparks at frame-0 doesn't read as a "white blob" at the impact
// point — earlier versions used (3.2, 2.9, 2.3) which bloomed into a flash.
glm::vec3 spark_blackbody(float t) {
    t = glm::clamp(t, 0.0f, 1.0f);
    glm::vec3 c0(0.25f, 0.04f, 0.005f);   // dark red ember
    glm::vec3 c1(1.20f, 0.45f, 0.08f);    // orange
    glm::vec3 c2(1.80f, 1.20f, 0.30f);    // yellow-hot
    glm::vec3 c3(2.10f, 1.80f, 0.90f);    // peak — warm white, not pure white
    if (t < 0.33f)      return glm::mix(c0, c1, t / 0.33f);
    else if (t < 0.66f) return glm::mix(c1, c2, (t - 0.33f) / 0.33f);
    else                return glm::mix(c2, c3, (t - 0.66f) / 0.34f);
}

// Quaternion-only "rotate local +Y to dir" — used by both the matrix
// form below and by combat.cpp::fire_projectile where Jolt wants an
// orientation, not a full transform.
glm::quat align_local_y_to_quat(glm::vec3 dir) {
    const glm::vec3 from(0.0f, 1.0f, 0.0f);
    float dotp = glm::dot(from, dir);
    if (dotp > 0.99999f)  return glm::quat(1, 0, 0, 0);
    if (dotp < -0.99999f) return glm::angleAxis(kPi, glm::vec3(1, 0, 0));
    glm::vec3 axis = glm::normalize(glm::cross(from, dir));
    return glm::angleAxis(std::acos(dotp), axis);
}

// Rotate the local +Y axis to point along `dir`, then translate to `pos`.
// Used to align the cylinder bullet mesh to its current velocity vector each
// frame — keeps the visual following the actual (gravity-bent) trajectory.
glm::mat4 align_local_y_to(glm::vec3 pos, glm::vec3 dir) {
    return glm::translate(glm::mat4(1.0f), pos) *
           glm::mat4_cast(align_local_y_to_quat(dir));
}

// Smoothstep snap-back + half-sine spring-forward used by the viewmodel
// recoil animation. `t_remaining` decays from `duration` → 0; at duration
// the return is 0 (fully recovered), at fire (t_remaining=duration) we're
// in the snap-back portion.
float recoil_kick(float t_remaining, float duration, float stroke) {
    if (t_remaining <= 0.0f || duration <= 0.0f) return 0.0f;
    float t = 1.0f - (t_remaining / duration);   // 0 at fire → 1 at end
    if (t < 0.30f) {
        // Snap back: smooth ramp to full stroke at t=0.30.
        float k = t / 0.30f;
        return stroke * k * k * (3.0f - 2.0f * k);
    }
    // Spring forward: half-sine from full back to 0 between t=0.30 and t=1.0.
    float k = (t - 0.30f) / 0.70f;
    return stroke * std::cos(k * 1.57079632f);
}

// xorshift32 — fast deterministic RNG, plenty for box positions / spark dirs.
uint32_t xorshift32(uint32_t& s) {
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}
float frand(uint32_t& s) { return (xorshift32(s) >> 8) * (1.0f / 16777216.0f); }
float frand_range(uint32_t& s, float a, float b) { return a + frand(s) * (b - a); }

VkDeviceAddress buffer_device_address(VkDevice device, VkBuffer buffer) {
    VkBufferDeviceAddressInfo i{
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .pNext = nullptr,
        .buffer = buffer,
    };
    return vkGetBufferDeviceAddress(device, &i);
}

VkDeviceAddress as_device_address(VkDevice device, VkAccelerationStructureKHR as) {
    VkAccelerationStructureDeviceAddressInfoKHR i{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .pNext = nullptr,
        .accelerationStructure = as,
    };
    return g_rt.get_as_device_addr(device, &i);
}

// Write all scene descriptor bindings once. Buffer / TLAS / texture handles
// don't change after init, so this is one-shot — not per-frame.
//
// Texture views are passed in as kTextureCount-sized arrays (binding 3 =
// albedos, binding 4 = normals); a single shared sampler is used for both.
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
    VkBuffer reservoir_cur) {

    VkDescriptorBufferInfo ubo_bi{ ubo, 0, VK_WHOLE_SIZE };
    VkDescriptorBufferInfo mat_bi{ materials, 0, VK_WHOLE_SIZE };
    VkDescriptorBufferInfo prev_bi{ prev_transforms, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSetAccelerationStructureKHR as_info{};
    as_info.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    as_info.accelerationStructureCount = 1;
    as_info.pAccelerationStructures = &tlas;

    std::vector<VkDescriptorImageInfo> alb_infos(tex_count);
    std::vector<VkDescriptorImageInfo> nrm_infos(tex_count);
    for (uint32_t i = 0; i < tex_count; ++i) {
        alb_infos[i].sampler = tex_sampler;
        alb_infos[i].imageView = albedo_views[i];
        alb_infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        nrm_infos[i].sampler = tex_sampler;
        nrm_infos[i].imageView = normal_views[i];
        nrm_infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    // SPOM displacement-map array at binding 12. Each slot maps to a
    // material that runs parallax in cube.frag; missing views fall back to
    // the slot-1 albedo so the descriptor is always valid (cube.frag
    // gates SPOM separately on texture index, so a fallback is never
    // sampled in practice — defensive only).
    std::vector<VkDescriptorImageInfo> spom_infos(spom_count);
    for (uint32_t i = 0; i < spom_count; ++i) {
        spom_infos[i].sampler = tex_sampler;
        spom_infos[i].imageView = spom_height_views[i] ? spom_height_views[i]
                                                       : albedo_views[1];
        spom_infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    VkWriteDescriptorSet w[7]{};
    w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[0].dstSet = set; w[0].dstBinding = 0; w[0].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w[0].pBufferInfo = &ubo_bi;

    w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[1].pNext = &as_info;
    w[1].dstSet = set; w[1].dstBinding = 1; w[1].descriptorCount = 1;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

    w[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[2].dstSet = set; w[2].dstBinding = 2; w[2].descriptorCount = 1;
    w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[2].pBufferInfo = &mat_bi;

    w[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[3].dstSet = set; w[3].dstBinding = 3; w[3].descriptorCount = tex_count;
    w[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[3].pImageInfo = alb_infos.data();

    w[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[4].dstSet = set; w[4].dstBinding = 4; w[4].descriptorCount = tex_count;
    w[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[4].pImageInfo = nrm_infos.data();

    w[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[5].dstSet = set; w[5].dstBinding = 5; w[5].descriptorCount = 1;
    w[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[5].pBufferInfo = &prev_bi;

    w[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[6].dstSet = set; w[6].dstBinding = 12; w[6].descriptorCount = spom_count;
    w[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[6].pImageInfo = spom_infos.data();

    // Binding 13: grass-density mask. Falls back to slot-0 albedo if
    // the mask hasn't been baked yet (defensive — bake runs at level
    // load before this descriptor write, but the fallback keeps the
    // descriptor valid).
    VkDescriptorImageInfo grass_mask_bi{};
    grass_mask_bi.sampler = tex_sampler;
    grass_mask_bi.imageView = grass_mask_view ? grass_mask_view : albedo_views[0];
    grass_mask_bi.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet w8{};
    w8.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w8.dstSet = set; w8.dstBinding = 13; w8.descriptorCount = 1;
    w8.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w8.pImageInfo = &grass_mask_bi;

    // Binding 14: fog wisp pattern (R8). Same defensive fallback to
    // slot-0 albedo if the bake hasn't run yet.
    VkDescriptorImageInfo fog_wisp_bi{};
    fog_wisp_bi.sampler = tex_sampler;
    fog_wisp_bi.imageView = fog_wisp_view ? fog_wisp_view : albedo_views[0];
    fog_wisp_bi.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet w9{};
    w9.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w9.dstSet = set; w9.dstBinding = 14; w9.descriptorCount = 1;
    w9.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w9.pImageInfo = &fog_wisp_bi;

    // Bindings 15/16: ReSTIR reservoir SSBOs (ping-pong). Caller passes
    // the previous-frame slot at 15 (read in cube.frag's GI loop in
    // session 3+) and the current-frame slot at 16 (written in session 2+).
    VkDescriptorBufferInfo res_prev_bi{ reservoir_prev, 0, VK_WHOLE_SIZE };
    VkDescriptorBufferInfo res_cur_bi { reservoir_cur,  0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w_res_prev{};
    w_res_prev.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w_res_prev.dstSet = set; w_res_prev.dstBinding = 15; w_res_prev.descriptorCount = 1;
    w_res_prev.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w_res_prev.pBufferInfo = &res_prev_bi;
    VkWriteDescriptorSet w_res_cur = w_res_prev;
    w_res_cur.dstBinding = 16; w_res_cur.pBufferInfo = &res_cur_bi;

    VkWriteDescriptorSet writes[11] = { w[0], w[1], w[2], w[3],
                                         w[4], w[5], w[6], w8, w9,
                                         w_res_prev, w_res_cur };
    vkUpdateDescriptorSets(device, 11, writes, 0, nullptr);
}

} // namespace vibe
