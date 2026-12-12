// The baked ground texture: the ground's material kept in pictures round the camera, so the
// terrain pass does not work it out again for every pixel of every frame.
//
// What it is, and what is in the pictures: shaders/terrain_rm_bake.glsl. In short - kLevels
// square pictures of kSize texels, each level's texel twice the last, all centred on the camera;
// a texel's place in a picture is its world index modulo kSize (the sampler repeats), so when
// the camera moves only the strips that came into a level's window are drawn anew. They are
// drawn by a build of the terrain shader itself (terrain_bake.frag.spv, -DVIBE_BAKE): the same
// material code, standing over each texel at the level's own distance.
//
// update_terrain_bake(), once a frame before the world pass:
//   * the material's inputs are hashed (terrain_bake_signature, from the scene constants: snow,
//     season, the palette, the road, the chart ...). When the hash has changed and then stood
//     still for 20 frames, every level is made again - a quarter of a level a frame; until they
//     are whole the terrain pass works the material out per pixel, as without the bake.
//   * a level whose window has moved (by kSnap texels or more) gets its new strips at once.
// The terrain pass (terrain_raymarch.frag, with the patch terrain only) reads the pictures for
// ground nearer than 512 x t0 (1.6 km; 64 x t0 with VIBE_NO_GROUND_VT=1) and works the material
// out itself beyond that, on steep faces, under water and round footprints.
//
// The levels are kept block-compressed: the bake draws into uncompressed staging pictures and
// terrain_bake_bc.comp encodes the same rectangles (VIBE_GROUND_VT_RAW=1: uncompressed).
//
// Setting: rt_.terrain_bake (VIBE_TERRAIN_BAKE=0|1). VIBE_LOG_TERRAIN_BAKE=1 logs what is drawn.

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/scene_ubo.h"
#include "engine/vk_engine/state/terrain_bake.h"

#include "engine/bake_levels.h"
#include "engine/bake_octaves.h"
#include "engine/globe.h"
#include "engine/highway_jn_key.h"
#include "engine/log.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

void VulkanEngine::init_terrain_bake() {
    TerrainBakeState& S = *tb_;
    // The far levels (7..9: the ground out to 1.6 km from the cache too). VIBE_NO_GROUND_VT=1: the
    // near seven only, as before (the terrain pass is told by terrain_bake_read_t0).
    {
        const char* e = std::getenv("VIBE_NO_GROUND_VT");
        S.levels = (e && std::atoi(e) != 0) ? TerrainBakeState::kNearLevels : TerrainBakeState::kLevels;
    }
    // The normal's two numbers want more than 8 bits (the asphalt's gloss shows steps).
    S.format[0] = VK_FORMAT_R8G8B8A8_UNORM;
    S.format[1] = VK_FORMAT_R16G16_UNORM;
    S.format[2] = VK_FORMAT_R8G8B8A8_UNORM;
    {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physical_device_, S.format[1], &fp);
        const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((fp.optimalTilingFeatures & need) != need) S.format[1] = VK_FORMAT_R16G16_SFLOAT;
    }
    // Block compression (terrain_bake_bc.comp): BC7 / BC5 / BC3 when the device filters them and
    // the encoder is there. VIBE_GROUND_VT_RAW=1: uncompressed, as before.
    {
        const char* e = std::getenv("VIBE_GROUND_VT_RAW");
        S.bc = !(e && std::atoi(e) != 0);
        const VkFormat bcf[3] = { VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC5_UNORM_BLOCK, VK_FORMAT_BC3_UNORM_BLOCK };
        for (int i = 0; i < 3 && S.bc; ++i) {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(physical_device_, bcf[i], &fp);
            if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) S.bc = false;
        }
        if (S.bc) {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(physical_device_, VK_FORMAT_R32G32B32A32_UINT, &fp);
            if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) S.bc = false;
        }
        if (S.bc) {
            S.bc_module = vkpipe::load_shader_module(device_, std::string(VIBE_SHADER_DIR) + "/terrain_bake_bc.comp.spv");
            if (!S.bc_module) S.bc = false;
        }
        if (S.bc)
            for (int i = 0; i < 3; ++i) { S.stage_format[i] = S.format[i]; S.format[i] = bcf[i]; }
    }
    for (int i = 0; i < 3; ++i) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = S.format[i];
        ici.extent = { uint32_t(TerrainBakeState::kSize), uint32_t(TerrainBakeState::kSize), 1 };
        ici.mipLevels = 1;
        ici.arrayLayers = uint32_t(S.levels);
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = S.bc ? (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT) : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        // (compressed: written as 128-bit blocks through a R32G32B32A32_UINT view of each layer)
        if (S.bc) ici.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &S.image[i], &S.alloc[i], nullptr), "terrain bake image");
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = S.image[i];
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        vci.format = S.format[i];
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, uint32_t(S.levels) };
        VkImageViewUsageCreateInfo vu{};       // (a BC view is only sampled; the storage use is the block view's)
        vu.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO;
        vu.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        vci.pNext = S.bc ? &vu : nullptr;
        vk_check(vkCreateImageView(device_, &vci, nullptr, &S.array_view[i]), "terrain bake view");
        vci.pNext = nullptr;
        for (int l = 0; l < S.levels; ++l) {
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, uint32_t(l), 1 };
            if (S.bc) {
                vci.format = VK_FORMAT_R32G32B32A32_UINT;
                vk_check(vkCreateImageView(device_, &vci, nullptr, &S.block_view[i][l]), "terrain bake block view");
                vci.format = S.format[i];
            } else {
                vk_check(vkCreateImageView(device_, &vci, nullptr, &S.layer_view[i][l]), "terrain bake layer view");
            }
        }
        if (!S.bc) continue;
        // The staging picture the bake draws into (one level's size, uncompressed).
        ici.flags = 0;
        ici.format = S.stage_format[i];
        ici.arrayLayers = 1;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &S.stage[i], &S.stage_alloc[i], nullptr), "terrain bake staging");
        vci.image = S.stage[i];
        vci.format = S.stage_format[i];
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &S.stage_view[i]), "terrain bake staging view");
    }
    {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &S.sampler), "terrain bake sampler");
    }
    // (readable from the start: the terrain shader's bindings must be valid before anything is baked)
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        for (int i = 0; i < 3; ++i) {
            VkImageMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = S.image[i];
            b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS };
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            if (!S.stage[i]) continue;
            b.image = S.stage[i];
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        }
    });
    VkDescriptorImageInfo ii[3]{};
    VkWriteDescriptorSet w[3]{};
    for (int i = 0; i < 3; ++i) {
        ii[i] = { S.sampler, S.array_view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = scene_desc_set_;
        w[i].dstBinding = uint32_t(46 + i);
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);

    // The encoder's sets, one a level: 0..2 the staging pictures, 3..5 the level's block views.
    if (S.bc) {
        VkDescriptorSetLayoutBinding b[6]{};
        for (uint32_t i = 0; i < 6; ++i) {
            b[i].binding = i;
            b[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = 6; lci.pBindings = b;
        vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &S.bc_set_layout), "terrain bake bc set layout");
        const uint32_t nl = uint32_t(S.levels);
        VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * nl }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * nl } };
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = nl; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
        vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &S.bc_pool), "terrain bake bc pool");
        for (int l = 0; l < S.levels; ++l) {
            VkDescriptorSetAllocateInfo dai{};
            dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            dai.descriptorPool = S.bc_pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.bc_set_layout;
            vk_check(vkAllocateDescriptorSets(device_, &dai, &S.bc_set[l]), "terrain bake bc set");
            VkDescriptorImageInfo bi[6]{};
            VkWriteDescriptorSet bw[6]{};
            for (uint32_t i = 0; i < 6; ++i) {
                bi[i] = i < 3 ? VkDescriptorImageInfo{ S.sampler, S.stage_view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }
                              : VkDescriptorImageInfo{ VK_NULL_HANDLE, S.block_view[i - 3][l], VK_IMAGE_LAYOUT_GENERAL };
                bw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                bw[i].dstSet = S.bc_set[l]; bw[i].dstBinding = i; bw[i].descriptorCount = 1;
                bw[i].descriptorType = b[i].descriptorType;
                bw[i].pImageInfo = &bi[i];
            }
            vkUpdateDescriptorSets(device_, 6, bw, 0, nullptr);
        }
        VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::ivec4) * 2 };
        VkPipelineLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pli.setLayoutCount = 1; pli.pSetLayouts = &S.bc_set_layout;
        pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
        vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &S.bc_layout), "terrain bake bc layout");
        VkComputePipelineCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.stage.module = S.bc_module;
        cci.stage.pName = "main";
        cci.layout = S.bc_layout;
        vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &S.bc_pipeline), "terrain bake bc pipeline");
    }

    S.frag =vkpipe::load_shader_module(device_, std::string(VIBE_SHADER_DIR) + "/terrain_bake.frag.spv");
    if (S.frag && terrain_raymarch_vert_module_) {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = terrain_raymarch_vert_module_;       // the full-screen triangle
        cfg.frag = S.frag;
        cfg.layout = pipeline_layout_;
        cfg.color_formats = S.bc ? std::vector<VkFormat>{ S.stage_format[0], S.stage_format[1], S.stage_format[2] }
                                 : std::vector<VkFormat>{ S.format[0], S.format[1], S.format[2] };
        cfg.depth_format = VK_FORMAT_UNDEFINED;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = false;
        cfg.depth_write = false;
        // (in the queue of the large builds, vk_pipelines.h: first - the smallest, and the ground's
        // look waits for it)
        S.build = vkpipe::build_graphics_pipeline_async(device_, cfg, -1);
    }
    const double mtex = double(TerrainBakeState::kSize) * TerrainBakeState::kSize / (1024.0 * 1024.0);
    log::infof("[terrain] baked ground texture: %d levels of %d x %d texels (3 pictures, %.0f MB%s), level 0 at %.2f cm a texel",
               S.levels, TerrainBakeState::kSize, TerrainBakeState::kSize,
               S.bc ? double(S.levels) * mtex * 3.0 + mtex * 12.0 : double(S.levels) * mtex * 12.0,
               S.bc ? ": BC7 / BC5 / BC3 + 48 MB staging" : ", uncompressed",
               double(TerrainBakeState::kTexel0) * 100.0);
}

void VulkanEngine::destroy_terrain_bake() {
    if (!tb_) return;
    TerrainBakeState& S = *tb_;
    if (S.build.valid()) S.pipeline = S.build.get();
    if (S.pipeline) vkDestroyPipeline(device_, S.pipeline, nullptr);
    if (S.frag) vkDestroyShaderModule(device_, S.frag, nullptr);
    if (S.sampler) vkDestroySampler(device_, S.sampler, nullptr);
    if (S.bc_pipeline) vkDestroyPipeline(device_, S.bc_pipeline, nullptr);
    if (S.bc_layout) vkDestroyPipelineLayout(device_, S.bc_layout, nullptr);
    if (S.bc_pool) vkDestroyDescriptorPool(device_, S.bc_pool, nullptr);
    if (S.bc_set_layout) vkDestroyDescriptorSetLayout(device_, S.bc_set_layout, nullptr);
    if (S.bc_module) vkDestroyShaderModule(device_, S.bc_module, nullptr);
    for (int i = 0; i < 3; ++i) {
        for (VkImageView& v : S.block_view[i]) if (v) vkDestroyImageView(device_, v, nullptr);
        if (S.stage_view[i]) vkDestroyImageView(device_, S.stage_view[i], nullptr);
        if (S.stage[i]) vmaDestroyImage(allocator_, S.stage[i], S.stage_alloc[i]);
        for (VkImageView& v : S.layer_view[i]) if (v) vkDestroyImageView(device_, v, nullptr);
        if (S.array_view[i]) vkDestroyImageView(device_, S.array_view[i], nullptr);
        if (S.image[i]) vmaDestroyImage(allocator_, S.image[i], S.alloc[i]);
    }
    S = TerrainBakeState{};
}

// The ground is made anew (sculpting, a crater): so are the pictures.
// (A crater changes it too, but only round itself: update_terrain_bake draws that part again and
//  this call, arriving with the crater or a frame or two later, is then not a reason to make
//  everything again.)
void VulkanEngine::terrain_bake_invalidate() { if (tb_) tb_->height_dirty = true; }
// The ground inside a box changed (a region's height tile: regions.cpp): only that part of the
// pictures is drawn again.
void VulkanEngine::terrain_bake_redraw(float x0, float z0, float x1, float z1) {
    if (tb_ && tb_->redo_boxes.size() < 64) tb_->redo_boxes.push_back(glm::vec4(x0, z0, x1, z1));
    else if (tb_) tb_->height_dirty = true;
}

// What the ground's material is worked out from, hashed: called by update_scene_ubo with the
// frame's scene constants. (Not the sun, not the camera: lighting stays per pixel, and the
// pictures follow the camera by themselves.)
void VulkanEngine::terrain_bake_signature(const SceneUBO& d) {
    uint64_t h = 1469598103934665603ull;
    const auto add = [&](const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    const auto addv = [&](const glm::vec4& v) { add(&v, sizeof(v)); };
    // (VIBE_LOG_TERRAIN_BAKE: the running hash after each group of inputs, so a change can be NAMED)
    static const bool lg_groups = std::getenv("VIBE_LOG_TERRAIN_BAKE") != nullptr;
    static constexpr int kGroups = 8;
    // VIBE_BAKE_K_STEPS=1: the camera's height factor in the hash in 11 steps, every step all ten levels made again (before 2026-12-07)
    static const bool kbake_steps = std::getenv("VIBE_BAKE_K_STEPS") != nullptr;
    static const char* const kGroupName[kGroups] = { "palette", "road / site / extra", "flower fields", "junctions", "stream", "water / globe / season", "viewport / perf", "formula / chart / textures" };
    static uint64_t g_was[kGroups] = {};
    uint64_t g_now[kGroups] = {};
    int gi = 0;
    const auto group = [&]() { if (lg_groups && gi < kGroups) g_now[gi++] = h; };
    addv(d.rm_rock); addv(d.rm_ground_dry); addv(d.rm_ground_green); addv(d.rm_red_sand);
    addv(d.terrain_sand_color); addv(d.grass_color_ground); addv(d.grass_color_ground_far); addv(d.grass_color_bottom);
    group();
    addv(d.road_info); addv(d.spom_params); addv(d.site_ground); addv(d.site_shape); addv(d.terrain_extra);
    group();
    for (const glm::vec4& f : d.flower_field) addv(f);       // (the ground in a flower field takes the field's colour with distance)
    group();
    // (a junction's paving and markings: highway.h Junction. Not the records as they are: their metres along the
    //  road are counted from the road field's own reference, which is another with every new field - each one
    //  was taken for a change of the ground and all ten pictures were drawn again, 42 million texels, three
    //  times on the coast drive. engine/highway_jn_key.h)
    for (size_t r = 0; r + 3 < sizeof(d.hw_jn) / sizeof(d.hw_jn[0]); r += 4) {
        float key[16];
        highway::jn_bake_key(&d.hw_jn[r], key);
        add(key, sizeof(key));
    }
    group();
    addv(d.stream_info); for (const glm::vec4& f : d.stream_pts) addv(f);      // (the stream's channel is cut into the ground: engine/water_course.h)
    group();
    const float q[] = { d.water_params.x, d.water_params.y, std::floor(d.ripple_info.z), d.globe_info.x, d.globe_info.w,
                        std::round(d.season.x * 64.0f), std::round(d.season.y * 64.0f), std::round(d.season.z * 64.0f), std::round(d.season.w * 64.0f),
                        d.viewport.w, float(int(d.rm_perf.x) & (2 | 64 | 128 | 3840 | 4096 | 8192)), d.rm_perf.w,
                        float(rt_.terrain_raymarch_octaves), float(rt_.terrain_raymarch_normal_octaves),
                        // (the formula's distances grow with the camera's height over the water - in steps
                        //  here: read to the last digit they changed every frame of a drive over a hill, and
                        //  the pictures were never made)
                        rt_.terrain_raymarch_lod_near_m, rt_.terrain_raymarch_lod_far_m, kbake_steps ? std::round(std::log2(std::max(rm_air_lod_k_, 1.0f)) * 2.0f) : 0.0f,
                        float(rt_.terrain_raymarch_lod_min_octaves), float(globe::chart_serial()), rt_.textures_enabled ? 1.0f : 0.0f };
    add(q, 9 * sizeof(float)); group();
    add(q + 9, 3 * sizeof(float)); group();
    add(q + 12, sizeof(q) - 12 * sizeof(float)); group();
    // (the height factor is not in the hash: what it changes - each level's octaves - is followed level by level,
    //  engine/bake_octaves.h; update_terrain_bake draws a level whose count changed again in place)
    {
        bake_octaves::In in;
        in.k = rm_air_lod_k_;
        in.near_m = rt_.terrain_raymarch_lod_near_m; in.far_m = rt_.terrain_raymarch_lod_far_m;
        in.octaves = rt_.terrain_raymarch_octaves; in.normal_octaves = rt_.terrain_raymarch_normal_octaves;
        in.min_octaves = rt_.terrain_raymarch_lod_min_octaves;
        in.t0 = std::min(3.2f, TerrainBakeState::kTexel0 * float(render_extent_.height) / 1.68f);      // (= update_terrain_bake's S.t0)
        in.pixel = d.viewport.w; in.normal_px = d.rm_perf.w;
        const auto key = bake_octaves::key<TerrainBakeState::kLevels>(in);
        for (int l = 0; l < TerrainBakeState::kLevels; ++l)
            tb_->okey_now[l] = { key[size_t(3 * l)], key[size_t(3 * l + 1)], key[size_t(3 * l + 2)] };
    }
    // (VIBE_LOG_TERRAIN_BAKE: every change of the inputs - each one costs all the pictures)
    if (static const bool lg = std::getenv("VIBE_LOG_TERRAIN_BAKE") != nullptr; lg && h != tb_->sig && tb_->sig != 0)
    {
        // (the hash runs on through the groups: the first group after which it differs is the one that changed)
        const char* which = "?";
        for (int k = 0; k < kGroups; ++k) if (g_now[k] != g_was[k]) { which = kGroupName[k]; break; }
        log::infof("[terrain-bake] frame %llu: the material's inputs changed (%s) - every level will be drawn again", static_cast<unsigned long long>(frame_number_), which);
    }
    if (lg_groups) std::memcpy(g_was, g_now, sizeof(g_was));
    tb_->sig = h;
}

bool VulkanEngine::terrain_bake_ready() const { return tb_ && tb_->ready && (terrain_patches_active() || tb_->air); }
// (with the first level in use this frame in the eights: terrain_raymarch.frag takes the two apart)
float VulkanEngine::terrain_bake_t0() const { return tb_ ? tb_->t0 + 8.0f * float(tb_->lmin) : 0.0f; }
// The same for the terrain pass, plus 4 when the far levels are not there (VIBE_NO_GROUND_VT=1;
// t0 is at most 3.2: terrain_raymarch.frag takes the 4 off and reads levels 0..6 only).
float VulkanEngine::terrain_bake_read_t0() const {
    // (the profiling sweep's "far ground cache off" step: bit 268435456 of prof_rm_skip_ - gfx_quality.cpp)
    const bool no_far = tb_ && (tb_->levels < TerrainBakeState::kLevels || (prof_rm_skip_ & 268435456) != 0);
    return tb_ ? terrain_bake_t0() + (no_far ? 4.0f : 0.0f) : 0.0f;
}

void VulkanEngine::update_terrain_bake(VkCommandBuffer cmd) {
    if (!tb_) return;
    TerrainBakeState& S = *tb_;
    S.texels_frame = 0;
    if (S.build.valid() && S.build.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        S.pipeline = S.build.get();
        log::info("[terrain] baked ground texture: its shader is compiled");
    }
    static const bool kLogState = std::getenv("VIBE_LOG_TERRAIN_BAKE") != nullptr;
    // FROM THE AIR (the eye above 260 m: terrain_raymarch.frag `air`, where the patch terrain is not drawn) the
    // pictures are made and read too (2026-12-08): the ground pass worked out every pixel's material there,
    // 2.1 to 2.9 ms 300 to 700 m up. The setting for the patch terrain still has to be on (the pass's way of
    // reading them is that of the patch terrain). The terrain pass is told by a negative t0 (world_render.cpp).
    {
        // (VIBE_AIR_BAKE=0: not from the air, as before)
        static const bool kAirBake = [] { const char* e = std::getenv("VIBE_AIR_BAKE"); return !e || std::atoi(e) != 0; }();
        S.air = kAirBake && terrain_patches_on() && !terrain_patches_active() && current_frame_view_.eye_pos.y > 260.0f;
    }
    if (kLogState && (frame_number_ % 120) == 60)
        log::infof("[terrain-bake] state: setting %d, shader %d, patches drawn %d, ready %d, inputs unchanged for %d frames%s; %u levels redrawn for the height's octaves",
                   rt_.terrain_bake ? 1 : 0, S.pipeline ? 1 : 0, terrain_patches_active() ? 1 : 0, S.ready ? 1 : 0, S.sig_still,
                   S.sig != S.sig_baked ? " (changed since the pictures were made)" : "", S.okey_redraws);
    if (!rt_.terrain_bake || !S.pipeline || !(terrain_patches_active() || S.air)) { S.ready = false; return; }

    // Craters (scene.craters: the bowl in the height, the mud, the paving gone): what is new or
    // changed in the list is drawn again in every level, at once and only within its reach.
    std::vector<glm::vec4> redo;
    for (size_t i = 0; i < craters_.size(); ++i)
        if (i >= S.craters_seen.size() || S.craters_seen[i] != craters_[i]) redo.push_back(craters_[i]);
    if (!redo.empty()) { S.craters_seen = craters_; S.crater_last = redo; S.crater_cool = 4; }
    else if (S.craters_seen.size() != craters_.size()) S.craters_seen = craters_;
    if (S.height_dirty) {
        S.height_dirty = false;
        if (S.crater_cool > 0) redo = S.crater_last;      // (the crater's bowl reached the height texture now)
        else S.sig_baked = ~0ull;                         // (sculpting: anywhere)
    }
    if (S.crater_cool > 0) --S.crater_cool;
    // Made again when the material's inputs have changed and then stood still for a moment
    // (snow that is still falling changes them every few frames: no use chasing it).
    if (S.sig != S.sig_baked) {
        if (S.sig == S.sig_seen) ++S.sig_still; else { S.sig_seen = S.sig; S.sig_still = 0; }
        S.ready = false;
        if (S.sig_still < 20) return;
        S.sig_baked = S.sig;
        for (TerrainBakeState::Level& lv : S.level) { lv.valid = false; lv.tiles = 0; }
        S.redo_boxes.clear();                                 // (everything is drawn again anyway)
    }
    // Level 0 is made for the distance at which one of its texels is one pixel (never further
    // than its window allows: 3.2 m).
    S.t0 = std::min(3.2f, TerrainBakeState::kTexel0 * float(render_extent_.height) / 1.68f);

    const int N = TerrainBakeState::kSize, H = N / 2;
    const glm::vec3 eye = current_frame_view_.eye_pos;
    struct Rect { int level; glm::ivec2 w0; VkRect2D sc; };
    std::vector<Rect> rects;
    // A rectangle of world texel indices [x0, x1) x [z0, z1) of a level, as the one to four
    // rectangles of the picture it falls on (the picture repeats).
    const auto add_world = [&](int level, glm::ivec2 w0, int x0, int x1, int z0, int z1) {
        if (x1 <= x0 || z1 <= z0) return;
        // (compressed: whole 4 x 4 blocks - the encoder reads and writes blocks; a picture texel drawn
        //  beyond the box is still drawn right for the window it is in)
        if (S.bc) {
            x0 &= ~3; z0 &= ~3; x1 = std::min((x1 + 3) & ~3, x0 + N); z1 = std::min((z1 + 3) & ~3, z0 + N);
        }
        int xs[2][2], zs[2][2], nx = 0, nz = 0;
        const auto spans = [&](int a, int b, int out[2][2], int& n) {
            const int am = a & (N - 1), len = b - a;
            if (am + len <= N) { out[0][0] = am; out[0][1] = len; n = 1; }
            else { out[0][0] = am; out[0][1] = N - am; out[1][0] = 0; out[1][1] = len - (N - am); n = 2; }
        };
        spans(x0, x1, xs, nx); spans(z0, z1, zs, nz);
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                rects.push_back({ level, w0, VkRect2D{ { xs[i][0], zs[j][0] }, { uint32_t(xs[i][1]), uint32_t(zs[j][1]) } } });
                S.texels_frame += uint32_t(xs[i][1]) * uint32_t(zs[j][1]);
            }
    };
    for (int l = 0; l < S.levels; ++l) {
        const TerrainBakeState::Level& lv = S.level[l];
        if (!lv.valid) continue;                              // (being filled: it gets the crater anyway)
        const double texel = double(TerrainBakeState::kTexel0) * double(1 << l);
        const glm::ivec2 w0 = lv.c - H;
        for (const glm::vec4& cr : redo) {
            const double reach = 3.0 * double(std::max(cr.w, 0.5f)) + 1.0;
            const int x0 = std::max(int(std::floor((cr.x - reach) / texel)), w0.x), x1 = std::min(int(std::ceil((cr.x + reach) / texel)), w0.x + N);
            const int z0 = std::max(int(std::floor((cr.z - reach) / texel)), w0.y), z1 = std::min(int(std::ceil((cr.z + reach) / texel)), w0.y + N);
            add_world(l, w0, x0, x1, z0, z1);
        }
    }
    // Boxes whose height changed (terrain_bake_redraw): the same. A level that is being filled
    // and has drawn part of such a box already starts again.
    for (int l = 0; l < S.levels; ++l) {
        TerrainBakeState::Level& lv = S.level[l];
        const double texel = double(TerrainBakeState::kTexel0) * double(1 << l);
        const glm::ivec2 w0 = lv.c - H;
        for (const glm::vec4& bx : S.redo_boxes) {
            const int x0 = std::max(int(std::floor(double(bx.x) / texel)), w0.x), x1 = std::min(int(std::ceil(double(bx.z) / texel)), w0.x + N);
            const int z0 = std::max(int(std::floor(double(bx.y) / texel)), w0.y), z1 = std::min(int(std::ceil(double(bx.w) / texel)), w0.y + N);
            if (x1 <= x0 || z1 <= z0) continue;
            if (lv.valid) add_world(l, w0, x0, x1, z0, z1);
            else lv.tiles = 0;
        }
    }
    S.redo_boxes.clear();
    // (a blast the size of a crashed aircraft reaches further than the near levels are wide: that
    //  is not a strip but most of the pictures - they are filled again at the usual rate, and the
    //  terrain pass works the material out per pixel meanwhile)
    if (S.texels_frame > 3u * 1024u * 1024u) {
        rects.clear();
        S.texels_frame = 0;
        for (TerrainBakeState::Level& lv : S.level) { lv.valid = false; lv.tiles = 0; }
    }
    const uint32_t crater_texels = S.texels_frame;
    // At speed the finest levels are left alone: their windows are the narrowest in metres, so
    // they are the ones a moving camera redraws most of (at 40 m/s level 0 alone was a third of
    // the texels drawn per frame, 1 ms in all), and what they hold - detail of millimetres - is
    // not seen on ground that crosses the screen that fast. Above 12 m/s reading starts at level
    // 1, above 28 m/s at level 2; slower again, the finer levels are filled before they are read.
    {
        const float dt = glm::clamp(last_frame_dt_, 1.0f / 500.0f, 0.1f);
        const float v = glm::length(glm::vec2(eye.x - S.prev_eye.x, eye.z - S.prev_eye.z)) / dt;
        S.prev_eye = eye;
        S.speed += (std::min(v, 400.0f) - S.speed) * 0.1f;
        if (S.speed > 28.0f) S.speed_min = 2;
        else if (S.speed > 12.0f) S.speed_min = std::max(S.speed_min == 2 && S.speed > 20.0f ? 2 : 1, 1);
        else if (S.speed < 8.0f) S.speed_min = 0;
    }
    // FLYING (engine/bake_levels.h, 2026-12-11): the levels made for ground nearer than the eye is high are never read,
    // and at an aircraft's speed the finer ones cost more texels a second than the GPU has (measured: the pass was
    // 15 - 23 ms of every frame of a fast flight, at every height). VIBE_BAKE_FLY_RATE=<texels a second>: the
    // strips' allowance in the air (0: the rule off, as before).
    bool flying = false;
    {
        static const float kRate = [] { const char* e = std::getenv("VIBE_BAKE_FLY_RATE"); return e ? float(std::atof(e)) : 8.0e6f; }();      // VIBE_BAKE_FLY_RATE=<texels a second>: what the baked ground's strips may cost in the air (0: every level kept, as before 2026-12-11)
        bake_levels::In in;
        in.h = eye.y - std::max(sample_terrain_height(eye.x, eye.z), rt_.water_level);
        in.speed = S.speed; in.t0 = S.t0; in.texel0 = TerrainBakeState::kTexel0; in.size = N; in.levels = S.levels; in.rate = kRate;
        flying = kRate > 0.0f && bake_levels::flying(in.h);
        S.fly_min = kRate > 0.0f ? bake_levels::next_first_level(S.fly_min, in) : 0;
        S.want_min = std::max(S.speed_min, S.fly_min);
    }
    // A level is filled in 64 tiles: 16 a frame on the ground (a quarter of it, as it always was: 4 - 7 ms), 4 in the
    // air, where the strips already take their share of the frame.
    const int T = N / 8;
    int fill_tiles = flying ? 4 : 16;
    bool all = true;
    for (int l = S.levels - 1; l >= 0; --l) {      // (the coarse levels first: they are needed whatever the speed)
        TerrainBakeState::Level& lv = S.level[l];
        if (l < S.want_min) { lv.valid = false; lv.tiles = 0; continue; }
        const double step = double(TerrainBakeState::kTexel0) * double(1 << l) * double(TerrainBakeState::kSnap);
        const glm::ivec2 c(int(std::llround(double(eye.x) / step)) * TerrainBakeState::kSnap,
                           int(std::llround(double(eye.z) / step)) * TerrainBakeState::kSnap);
        if (lv.valid && c != lv.c) {
            const glm::ivec2 d = c - lv.c;
            if (std::abs(d.x) >= H || std::abs(d.y) >= H) { lv.valid = false; lv.tiles = 0; }      // (a jump: the whole level)
            else {
                const glm::ivec2 w0 = c - H;
                if (d.x > 0) add_world(l, w0, lv.c.x + H, c.x + H, w0.y, w0.y + N);
                if (d.x < 0) add_world(l, w0, w0.x, lv.c.x - H, w0.y, w0.y + N);
                if (d.y > 0) add_world(l, w0, w0.x, w0.x + N, lv.c.y + H, c.y + H);
                if (d.y < 0) add_world(l, w0, w0.x, w0.x + N, w0.y, lv.c.y - H);
                lv.c = c;
            }
        }
        if (!lv.valid) {
            if (lv.tiles == 0) { lv.c = c; S.okey_baked[l] = S.okey_now[l]; S.okey_redo[l] = -1; }      // (made with the octaves of now)
            while (lv.tiles < 64 && fill_tiles > 0) {
                // (a tile of the picture as it lies: which part of the world it holds follows from the window)
                rects.push_back({ l, lv.c - H, VkRect2D{ { (lv.tiles & 7) * T, (lv.tiles >> 3) * T }, { uint32_t(T), uint32_t(T) } } });
                S.texels_frame += uint32_t(T) * uint32_t(T);
                --fill_tiles;
                ++lv.tiles;
            }
            if (lv.tiles == 64) lv.valid = true;      // (drawn below, this frame)
        }
        all = all && lv.valid;
    }
    // A LEVEL WHOSE OCTAVES CHANGED WITH THE CAMERA'S HEIGHT (engine/bake_octaves.h; 2026-12-07): drawn again in place, a
    // sixteenth a frame (a quarter of the fill's texels: ~1 ms instead of 4), and read all the while (VIBE_BAKE_K_STEPS=1: the old way, the hash).
    if (!std::getenv("VIBE_BAKE_K_STEPS"))
        for (int l = S.levels - 1; l >= 0 && fill_tiles > 0; --l) {
            if (!S.level[l].valid) continue;
            if (S.okey_redo[l] < 0 && S.okey_baked[l] != S.okey_now[l]) { S.okey_redo[l] = 0; S.okey_baked[l] = S.okey_now[l]; ++S.okey_redraws; }
            if (S.okey_redo[l] < 0) continue;
            // (one level's share a frame, whatever is left: a sixteenth on the ground as it was, a 64th in the air)
            for (int k = flying ? 1 : 4; k > 0 && S.okey_redo[l] >= 0; --k) {
                const int qd = S.okey_redo[l];
                rects.push_back({ l, S.level[l].c - H, VkRect2D{ { (qd & 7) * T, (qd >> 3) * T }, { uint32_t(T), uint32_t(T) } } });
                S.texels_frame += uint32_t(T) * uint32_t(T);
                if (++S.okey_redo[l] == 64) S.okey_redo[l] = -1;
            }
            fill_tiles = 0;
        }
    const bool was_ready = S.ready;
    // (read from the finest level below which all are whole - so after a fill, or when the camera
    //  slows down, the coarser levels serve until the finer ones are there)
    int le = S.levels;
    while (le > 0 && S.level[le - 1].valid) --le;
    (void)all;
    S.ready = le <= std::max(2, S.want_min);
    S.lmin = le;
    if (rects.empty()) return;

    const auto barrier = [&](VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier b[3]{};
        for (int i = 0; i < 3; ++i) {
            b[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b[i].oldLayout = from; b[i].newLayout = to;
            b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b[i].image = S.image[i];
            b[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS };
            b[i].srcAccessMask = from == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
            b[i].dstAccessMask = to == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ? (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT) : VK_ACCESS_SHADER_READ_BIT;
        }
        const VkPipelineStageFlags fs = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, co = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        vkCmdPipelineBarrier(cmd, from == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ? co : fs,
                             to == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ? co : fs, 0, 0, nullptr, 0, nullptr, 3, b);
    };
    // Compressed: the staging pictures and the arrays' layouts (terrain_bake_bc.comp).
    const auto ibar = [&](VkImage* imgs, VkImageLayout from, VkImageLayout to, VkAccessFlags sa, VkAccessFlags da,
                          VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
        VkImageMemoryBarrier b[3]{};
        for (int i = 0; i < 3; ++i) {
            b[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b[i].oldLayout = from; b[i].newLayout = to;
            b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b[i].image = imgs[i];
            b[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS };
            b[i].srcAccessMask = sa; b[i].dstAccessMask = da;
        }
        vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, nullptr, 0, nullptr, 3, b);
    };
    const VkPipelineStageFlags kFs = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, kCs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               kCo = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (!S.bc) barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    else ibar(S.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT, kFs | kCs, kCs);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
    PushConstants pc{};
    pc.mvp = current_frame_view_.vp;
    pc.prev_mvp = current_frame_view_.vp;
    // (the terrain pass's constants for the height formula - world_render.cpp render_world; the
    //  step factor positive: this is not the full-resolution pass with its per-pixel helpers)
    pc.color = glm::vec4(0.0f, 0.0f, 11.5f, 22.0f);
    pc.emissive = glm::vec4(
        std::clamp(rt_.terrain_raymarch_step_factor, 0.05f, 0.8f),
        std::max(1.0f, rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_),
        std::max(rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_ + 1.0f, rt_.terrain_raymarch_lod_far_m * rm_air_lod_k_),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_lod_min_octaves, 2, 8)));
    pc.tex_params = glm::vec4(
        static_cast<float>(std::clamp(rt_.terrain_raymarch_max_steps, 60, 300)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_shadow_steps, 16, 96)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_octaves, 4, 24)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_normal_octaves, 4, 32)));
    VkViewport vp{};
    vp.width = float(N); vp.height = float(N);
    vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
    for (int l = 0; l < S.levels; ++l) {
        bool any = false;
        for (const Rect& r : rects) any = any || r.level == l;
        if (!any) continue;
        if (S.bc) ibar(S.stage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, kCs, kCo);
        VkRenderingAttachmentInfo att[3]{};
        for (int i = 0; i < 3; ++i) {
            att[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            att[i].imageView = S.bc ? S.stage_view[i] : S.layer_view[i][l];
            att[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            att[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            att[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = { { 0, 0 }, { uint32_t(N), uint32_t(N) } };
        ri.layerCount = 1;
        ri.colorAttachmentCount = 3;
        ri.pColorAttachments = att;
        vkCmdBeginRendering(cmd, &ri);
        vkCmdSetViewport(cmd, 0, 1, &vp);
        const float texel = TerrainBakeState::kTexel0 * float(1 << l);
        for (const Rect& r : rects) {
            if (r.level != l) continue;
            vkCmdSetScissor(cmd, 0, 1, &r.sc);
            pc.model = glm::mat4(0.0f);
            pc.model[0] = glm::vec4(float(r.w0.x), float(r.w0.y), texel, S.t0 * float(1 << l));
            // (VIBE_TEST_GROUND_VT=1: the far levels are baked tinted magenta, to see where they are read)
            static const bool kTestVt = std::getenv("VIBE_TEST_GROUND_VT") && std::atoi(std::getenv("VIBE_TEST_GROUND_VT")) != 0;
            pc.model[1] = glm::vec4(kTestVt ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        }
        vkCmdEndRendering(cmd);
        if (!S.bc) continue;
        // The same rectangles, encoded into this level's layer (one thread a 4 x 4 block).
        ibar(S.stage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
             VK_ACCESS_SHADER_READ_BIT, kCo, kCs);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.bc_pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.bc_layout, 0, 1, &S.bc_set[l], 0, nullptr);
        for (const Rect& r : rects) {
            if (r.level != l) continue;
            const glm::ivec4 bp[2] = { glm::ivec4(r.sc.offset.x / 4, r.sc.offset.y / 4, int(r.sc.extent.width + 3) / 4, int(r.sc.extent.height + 3) / 4), glm::ivec4(0) };
            vkCmdPushConstants(cmd, S.bc_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(bp), bp);
            vkCmdDispatch(cmd, uint32_t(bp[0].z + 7) / 8u, uint32_t(bp[0].w + 7) / 8u, 1);
        }
    }
    if (!S.bc) barrier(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    else ibar(S.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, kCs, kFs | kCs);

    static const bool kLog = std::getenv("VIBE_LOG_TERRAIN_BAKE") != nullptr;
    // (VIBE_LOG_TERRAIN_BAKE: the texels drawn by level, summed over each 60 frames - with the gpu-passes line, what a level's texel costs)
    if (kLog) {
        static uint64_t acc[TerrainBakeState::kLevels] = {}; static int acc_n = 0;
        for (const auto& r : rects) acc[r.level] += uint64_t(r.sc.extent.width) * r.sc.extent.height;
        if (++acc_n >= 60) {
            log::infof("[terrain-bake] 60 drawing frames to frame %llu: k texels by level %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu; first level wanted %d (speed %d, flying %d), %.0f m/s",
                       static_cast<unsigned long long>(frame_number_), acc[0] / 1000, acc[1] / 1000, acc[2] / 1000, acc[3] / 1000, acc[4] / 1000, acc[5] / 1000, acc[6] / 1000, acc[7] / 1000, acc[8] / 1000, acc[9] / 1000,
                       S.want_min, S.speed_min, S.fly_min, double(S.speed));
            for (uint64_t& a : acc) a = 0;
            acc_n = 0;
        }
    }
    if (kLog && crater_texels > 0) log::infof("[terrain-bake] crater: %u texels drawn again round it", crater_texels);
    if (kLog && S.texels_frame > 150000u) {          // (a heavy frame for the GPU: what was drawn)
        uint32_t per[TerrainBakeState::kLevels] = {};
        for (const auto& r : rects) per[r.level] += r.sc.extent.width * r.sc.extent.height;
        log::infof("[terrain-bake] frame %llu: %u texels in %zu rectangles (by level: %u %u %u %u %u %u %u %u %u %u), levels read from %d",
                   static_cast<unsigned long long>(frame_number_), S.texels_frame, rects.size(), per[0], per[1], per[2], per[3], per[4], per[5], per[6], per[7], per[8], per[9], S.lmin);
    }
    if (kLog && (S.ready != was_ready || (frame_number_ % 60) == 0))
        log::infof("[terrain-bake] %u texels drawn this frame in %zu rectangles; %s (level 0 for ground nearer than %.2f m)",
                   S.texels_frame, rects.size(), S.ready ? "all levels whole" : "filling", double(S.t0));
}

} // namespace vibe
