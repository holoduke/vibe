// Small plants on the GPU path (see shaders/plant_cull.comp).
//
// scatter.cpp places ~260 000 flowers, ferns, reeds, tufts and lilies. They
// used to be drawn in 32 m cells chosen on the CPU: every plant of a visible
// cell went through the vertex shader, also the thinned-out, the off-screen
// and the hidden ones. Now a compute pass looks at every plant each frame
// and packs the ones that can be seen into one list per (species, level of
// detail); each list is one instanced indirect draw. scatter.vert is
// unchanged - the packed list is bound as its per-instance vertex buffer.
//
// The plants' shadow map (clutter_shadow.cpp) still uses the CPU cells: it
// is drawn from the light, which this camera-side selection knows nothing of.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/veg_lod.h"
#include "engine/vk_engine/state/plant_gpu.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_initializers.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"
#include "engine/terrain.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "engine/heath.h"

namespace vibe {

namespace {
constexpr int kLevels = 3;
// The kinds of grass tuft_place.comp places (the game: the objects of a placement group), and
// how many vec4 each has after the species table in the buffer at binding 3.
constexpr int kGrassKinds = 13;          // 0 = long tufts (species 15), 1 = turf (species 17), 2 = flowering meadow (species 18, in fields only), 3 = small debris (species 19..29 by rule),
                                         // 4..8 = the sea's life (species 30..34: sea grass, kelp, fish shoals, gulls, kelp rafts - tuft_place.comp "THE SEA"), 9 = the far turf (species 17 again: THE FAR TURF),
                                         // 10..12 = THE HEATH (engine/heath.h): plume grass (species 35), heather (36), rusty tussocks (the long tuft's mesh, 15)
constexpr int kGrassParams = 17;      // (= tuft_place.comp P_* rows; 14: the projected-size cut; 15: P_PICK; 16: P_FAR)
constexpr uint32_t kTuftRoom = 60000u, kTurfRoom = 150000u, kMeadowRoom = 120000u, kDebrisRoom = 16000u, kPlumeRoom = 30000u, kHeatherRoom = 90000u;      // room in each list of the species
constexpr uint32_t kSeaRoom[5] = { 40000u, 12000u, 2000u, 256u, 512u };      // sea grass, kelp, fish shoals, gulls, kelp rafts
// (the debris' "mesh": 5 cm high at size 1, 0.5 m across - the culling sphere; tuft_place.comp P_SHAPE)
const float kDebrisShape[4] = { 0.05f, 0.0f, 0.25f, 0.0f };
// (the sea's: the height at size 1 and the reach the motion takes it to - the culling sphere: the
//  sway of the weed, the shoal's wander, the gull's circle)
const float kSeaShape[5][4] = { { 0.9f, 0.0f, 0.5f, 0.0f }, { 1.6f, 0.0f, 0.8f, 0.0f }, { 1.0f, 0.0f, 4.2f, 0.0f },
                                { 4.0f, 0.0f, 28.0f, 0.0f }, { 0.3f, 0.0f, 1.0f, 0.0f } };
// THE SEA GRID: the sea's weight and the water's level round the camera, from the CPU's twins
// (water_fx.cpp water_sea_weight, water_level_off) - kSeaN x kSeaN nodes kSeaStep apart, two a
// vec4 after the kinds' numbers (tuft_place.comp sea_at). Nodes are worked out once and kept.
// A BOMB'S CRATERS near the eye, after the sea's rows (tuft_place.comp P_PIX.zw: nothing grows or lies in one or on
// the earth thrown round it): xy its middle, z its bowl radius.
constexpr int kCraterRows = 16;
// THE CARS near the eye, after the craters (tuft_place.comp car_cut; 2026-12-08, the owner: "grass should never be inside
// cars"): no clump grows within a car's footprint. Two rows a car, the 8 nearest within 300 m: [0] xy its middle (world
// x, z), zw the way it faces (unit x, z); [1] x half its width, y half its length (the union of its collision boxes, 15 cm
// more), z its underside, w its top (world y). x = 0: no more cars.
constexpr int kCarRows = 16;
constexpr int kSeaN = 20;
constexpr float kSeaStep = 24.0f;
constexpr int kSeaRows = 1 + kSeaN * kSeaN / 2;
VkBuffer pg_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage, bool host, VmaAllocation& alloc, void** mapped) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = std::max<VkDeviceSize>(size, 64);
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host) aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocationInfo ai{};
    vk_check(vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai), "plant gpu buffer");
    if (mapped) *mapped = ai.pMappedData;
    return b;
}
}  // namespace

// After build_scatter (also after a re-plant in the editor).
void VulkanEngine::init_plant_gpu() {
    destroy_plant_gpu();
    if (std::getenv("VIBE_NO_PLANT_GPU") || !scatter_.plant_buffer) return;
    uint32_t total = 0;
    for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp) total += scatter_.plant_count[sp];
    // The automatic grass - long tufts and turf - is in no list: tuft_place.comp makes it every
    // frame, into the lists of species 15 and 17, which get room for it.
    const bool tufts_gpu = !scatter_.tuft_rules.empty() && !std::getenv("VIBE_NO_TUFTS_GPU");
    pg_->tuft_room = tufts_gpu ? kTuftRoom : 0u;
    pg_->turf_room = tufts_gpu && !std::getenv("VIBE_LAWN_RM") ? kTurfRoom : 0u;
    pg_->meadow_room = tufts_gpu && !std::getenv("VIBE_NO_MEADOW") ? kMeadowRoom : 0u;
    pg_->plume_room = tufts_gpu && !heath::hook_off() ? kPlumeRoom : 0u;         // (the heath: engine/heath.h)
    pg_->heather_room = tufts_gpu && !heath::hook_off() ? kHeatherRoom : 0u;
    pg_->debris_room = tufts_gpu ? kDebrisRoom : 0u;        // (the small debris, species 19..29: ground_fx; dispatched while rt_.ground_debris)
    {   // (the sea's life: VIBE_NO_SEAWEED - sea grass, kelp, kelp rafts; VIBE_NO_SEA_LIFE - fish, gulls)
        const bool no_weed = std::getenv("VIBE_NO_SEAWEED") != nullptr, no_life = std::getenv("VIBE_NO_SEA_LIFE") != nullptr;
        for (int k = 0; k < 5; ++k)
            pg_->sea_room[k] = tufts_gpu && !((k == 0 || k == 1 || k == 4) ? no_weed : no_life) ? kSeaRoom[k] : 0u;
    }
    if (total == 0 && !tufts_gpu) return;
    pg_->total = total;
    log::infof("[plants] GPU culling: %u plants", total);

    // Buckets: (species, level) -> a range of the packed list big enough for
    // every plant of the species (near levels are capped: only so many plants
    // fit inside their distance).
    std::vector<VkDrawIndexedIndirectCommand> tmpl(size_t(ScatterSet::kPlantSpecies) * kLevels);
    uint32_t base = 0;
    for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp) {
        const Mesh* lods[kLevels] = { &scatter_.plant_mesh[sp], &scatter_.plant_mesh_far[sp], &scatter_.plant_mesh_far2[sp] };
        if (!lods[1]->vertex_buffer) lods[1] = lods[0];
        if (!lods[2]->vertex_buffer) lods[2] = lods[1];
        for (int l = 0; l < kLevels; ++l) {
            VkDrawIndexedIndirectCommand& c = tmpl[size_t(sp) * kLevels + size_t(l)];
            c.indexCount = lods[l]->index_count;
            c.instanceCount = 0;
            c.firstIndex = 0;
            c.vertexOffset = 0;
            c.firstInstance = base;
            base += scatter_.plant_count[sp] + (sp == 15 ? pg_->tuft_room : sp == 17 ? pg_->turf_room : sp == 18 ? pg_->meadow_room :
                                                sp == ScatterSet::kPlumeSpecies ? pg_->plume_room : sp == ScatterSet::kHeatherSpecies ? pg_->heather_room :
                                                sp >= 30 ? pg_->sea_room[sp - 30] : sp >= 19 ? pg_->debris_room : 0u);
        }
    }
    pg_->packed_cap = std::max(base, 1u);

    const VkBufferUsageFlags ssbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    pg_->packed_buf = pg_buffer(allocator_, VkDeviceSize(pg_->packed_cap) * sizeof(ScatterInstance),
                               ssbo | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, false, pg_->packed_alloc, nullptr);
    const VkDeviceSize cmd_bytes = tmpl.size() * sizeof(VkDrawIndexedIndirectCommand);
    pg_->cmd_buf = pg_buffer(allocator_, cmd_bytes, ssbo | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            false, pg_->cmd_alloc, nullptr);
    void* mp = nullptr;
    pg_->tmpl_buf = pg_buffer(allocator_, cmd_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, pg_->tmpl_alloc, &mp);
    if (mp) std::memcpy(mp, tmpl.data(), size_t(cmd_bytes));
    vmaFlushAllocation(allocator_, pg_->tmpl_alloc, 0, VK_WHOLE_SIZE);
    // (in GPU memory, refreshed each frame with vkCmdUpdateBuffer: the shader reads it per plant)
    pg_->spec_buf = pg_buffer(allocator_, sizeof(glm::vec4) * (ScatterSet::kPlantSpecies + kGrassKinds * kGrassParams + kSeaRows + kCraterRows + kCarRows), ssbo | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, pg_->spec_alloc, nullptr);
    pg_->spec_mapped = this;       // (only says: the path is up)
    pg_->inst_buf = pg_buffer(allocator_, VkDeviceSize(total) * sizeof(ScatterInstance), ssbo | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, pg_->inst_alloc, nullptr);
    pg_->inst_gen = 0;

    VkDescriptorSetLayoutBinding b[11]{};       // (10: the rock formations' tops from above - rock_formations_gpu.cpp)
    for (uint32_t i = 0; i < 11; ++i) {          // (9: how much vegetation stands over the ground - the debris under trees, tuft_place.comp)
        b[i].binding = i;
        b[i].descriptorType = i >= 4 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 11; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &pg_->set_layout), "plant gpu set layout");
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 7 } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = 1; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &pg_->pool), "plant gpu pool");
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = pg_->pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &pg_->set_layout;
    vk_check(vkAllocateDescriptorSets(device_, &dai, &pg_->set), "plant gpu set");
    VkDescriptorBufferInfo bi[4] = {
        { pg_->inst_buf, 0, VK_WHOLE_SIZE }, { pg_->packed_buf, 0, VK_WHOLE_SIZE },
        { pg_->cmd_buf, 0, VK_WHOLE_SIZE }, { pg_->spec_buf, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet w[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = pg_->set; w[i].dstBinding = i; w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(device_, 4, w, 0, nullptr);
    pg_->hiz_bound = false;
    write_plant_hiz_binding();

    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::vec4) * 16 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &pg_->set_layout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &pg_->layout), "plant gpu layout");
    const std::string sd = VIBE_SHADER_DIR;
    pg_->module = vkpipe::load_shader_module(device_, sd + "/plant_cull.comp.spv");
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = pg_->module;
    cci.stage.pName = "main";
    cci.layout = pg_->layout;
    vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &pg_->pipeline), "plant cull pipeline");
    log::infof("[plants] GPU path: %u plants, %zu buckets, packed list %.1f MB", pg_->total, tmpl.size(),
               double(pg_->packed_cap) * sizeof(ScatterInstance) / 1048576.0);

    // ---- The automatic grass: the rules picture, the ground it stands on, the placement pipeline ----
    if (tufts_gpu) {
        const uint32_t N = uint32_t(ScatterSet::kTuftCapN);
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_NEAREST; si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &pg_->tuft_sampler), "tuft rules sampler");
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = { N, N, 1 };
        ici.mipLevels = 1; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &pg_->tuft_img, &pg_->tuft_img_alloc, nullptr), "tuft rules image");
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = pg_->tuft_img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &pg_->tuft_view), "tuft rules view");
        pg_->ground_view = VK_NULL_HANDLE; pg_->lawn_view = VK_NULL_HANDLE; pg_->near_view = VK_NULL_HANDLE;
        write_tuft_ground_bindings();
        pg_->tuft_gen = 0;
        upload_tuft_ground(true);
        pg_->tuft_module = vkpipe::load_shader_module(device_, sd + "/tuft_place.comp.spv");
        if (pg_->tuft_module) {
            VkComputePipelineCreateInfo tci = cci;
            tci.stage.module = pg_->tuft_module;
            vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &tci, nullptr, &pg_->tuft_pipeline), "tuft place pipeline");
        }
        if (!pg_->tuft_pipeline) log::warnf("[plants] tuft_place shader missing - no automatic grass");
        else log::infof("[plants] grass placed on the GPU: room for %u long tufts and %u turf clumps a list%s",
                        pg_->tuft_room, pg_->turf_room, pg_->turf_room ? " (the turf replaces the raymarched lawn)" : "");
    }
}

// The pictures tuft_place.comp reads the ground from: 5 = the rules (ours), 6 = the terrain's
// height map, 7 = the grass mask of the lawn, 8 = the ground round the camera beyond the home tile
// (veg_stream.cpp: until its first bake a placeholder - the shader looks for the mark of the bake). Written again when the engine has made one of them anew.
void VulkanEngine::write_tuft_ground_bindings() {
    if (!pg_->set || !pg_->tuft_view || !terrain_height_full_view_ || !grass_mask_.view) return;
    const VkImageView near_v = normal_textures_[kTexVegShade].view ? normal_textures_[kTexVegShade].view : grass_mask_.view;
    // (9: how much vegetation stands over the ground, the home tile - the debris under trees; ground_fx)
    const VkImageView shade_v = albedo_textures_[kTexVegShade].view ? albedo_textures_[kTexVegShade].view : grass_mask_.view;
    // (10: the rock formations' tops from above - rock_formations_gpu.cpp rockf_tops_poll; until it exists the lawn's mask stands in: its texel 1 does not carry the mark)
    {
        const VkImageView tops_v = rock_tops_view() ? rock_tops_view() : grass_mask_.view;
        if (pg_->tops_view != tops_v) {
            VkDescriptorImageInfo ti{ rock_tops_view() ? rock_tops_sampler() : terrain_height_full_sampler_, tops_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkWriteDescriptorSet tw{};
            tw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            tw.dstSet = pg_->set; tw.dstBinding = 10; tw.descriptorCount = 1;
            tw.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            tw.pImageInfo = &ti;
            vkUpdateDescriptorSets(device_, 1, &tw, 0, nullptr);
            pg_->tops_view = tops_v;
        }
    }
    if (pg_->ground_view == terrain_height_full_view_ && pg_->lawn_view == grass_mask_.view && pg_->near_view == near_v && pg_->shade_view == shade_v) return;
    VkDescriptorImageInfo ii[5] = {
        { pg_->tuft_sampler, pg_->tuft_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { terrain_height_full_sampler_, terrain_height_full_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { terrain_height_full_sampler_, grass_mask_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { texture_sampler_, near_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { texture_sampler_, shade_v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkWriteDescriptorSet w[5]{};
    for (uint32_t i = 0; i < 5; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = pg_->set; w[i].dstBinding = 5 + i; w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(device_, 5, w, 0, nullptr);
    pg_->ground_view = terrain_height_full_view_; pg_->lawn_view = grass_mask_.view; pg_->near_view = near_v; pg_->shade_view = shade_v;
}

// Is the ground's short grass drawn as turf clumps this frame (and the raymarched lawn left out)?
bool VulkanEngine::turf_on() const {
    static const bool off = std::getenv("VIBE_NO_TUFTS") != nullptr;
    return pg_->tuft_pipeline && pg_->ground_view && pg_->turf_room > 0 && pg_->drawn && !off && globe::current().home;
}

// The rules picture the placement reads, sent to the GPU: when it is made and when a crater
// has changed it. (A blocking upload of 4 MB: neither happens in passing.)
void VulkanEngine::upload_tuft_ground(bool first) {
    if (!pg_->tuft_img || scatter_.tuft_rules.empty() || pg_->tuft_gen == scatter_.tuft_cap_gen) return;
    const uint32_t N = uint32_t(ScatterSet::kTuftCapN);
    const VkDeviceSize bytes = VkDeviceSize(scatter_.tuft_rules.size());
    VmaAllocation sa = nullptr;
    void* mp = nullptr;
    VkBuffer stage = pg_buffer(allocator_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, sa, &mp);
    if (!mp) { vmaDestroyBuffer(allocator_, stage, sa); return; }
    std::memcpy(mp, scatter_.tuft_rules.data(), size_t(bytes));
    vmaFlushAllocation(allocator_, sa, 0, VK_WHOLE_SIZE);
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        vkinit::transition_image(cb, pg_->tuft_img, first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy r{};
        r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        r.imageExtent = { N, N, 1 };
        vkCmdCopyBufferToImage(cb, stage, pg_->tuft_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        vkinit::transition_image(cb, pg_->tuft_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    vmaDestroyBuffer(allocator_, stage, sa);
    pg_->tuft_gen = scatter_.tuft_cap_gen;
}

void VulkanEngine::write_plant_hiz_binding() {
    if (!pg_->set || !veg_hiz_arr_view_ || !veg_hiz_sampler_) return;
    VkDescriptorImageInfo ii{ veg_hiz_sampler_, veg_hiz_arr_view_, VK_IMAGE_LAYOUT_GENERAL };      // (both layers: hiz_test.glsl)
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = pg_->set; w.dstBinding = 4; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    pg_->hiz_bound = true;
}

void VulkanEngine::destroy_plant_gpu() {
    pg_->drawn = false;
    if (pg_->pipeline) vkDestroyPipeline(device_, pg_->pipeline, nullptr);
    if (pg_->layout) vkDestroyPipelineLayout(device_, pg_->layout, nullptr);
    if (pg_->module) vkDestroyShaderModule(device_, pg_->module, nullptr);
    if (pg_->pool) vkDestroyDescriptorPool(device_, pg_->pool, nullptr);
    if (pg_->set_layout) vkDestroyDescriptorSetLayout(device_, pg_->set_layout, nullptr);
    if (pg_->packed_buf) vmaDestroyBuffer(allocator_, pg_->packed_buf, pg_->packed_alloc);
    if (pg_->cmd_buf) vmaDestroyBuffer(allocator_, pg_->cmd_buf, pg_->cmd_alloc);
    if (pg_->tmpl_buf) vmaDestroyBuffer(allocator_, pg_->tmpl_buf, pg_->tmpl_alloc);
    if (pg_->spec_buf) vmaDestroyBuffer(allocator_, pg_->spec_buf, pg_->spec_alloc);
    if (pg_->inst_buf) vmaDestroyBuffer(allocator_, pg_->inst_buf, pg_->inst_alloc);
    for (int i = 0; i < 2; ++i) {      // (VIBE_LOG_GRASS's readback)
        if (pg_->grass_rb[i]) vmaDestroyBuffer(allocator_, pg_->grass_rb[i], pg_->grass_rb_alloc[i]);
        pg_->grass_rb[i] = VK_NULL_HANDLE; pg_->grass_rb_alloc[i] = nullptr; pg_->grass_rb_map[i] = nullptr;
    }
    if (pg_->sea_depth_pipeline) vkDestroyPipeline(device_, pg_->sea_depth_pipeline, nullptr);
    if (pg_->sea_depth_frag) vkDestroyShaderModule(device_, pg_->sea_depth_frag, nullptr);
    pg_->sea_depth_pipeline = VK_NULL_HANDLE; pg_->sea_depth_frag = VK_NULL_HANDLE; pg_->sea_depth_failed = false;
    for (uint32_t& r : pg_->sea_room) r = 0;
    if (pg_->tuft_pipeline) vkDestroyPipeline(device_, pg_->tuft_pipeline, nullptr);
    if (pg_->tuft_module) vkDestroyShaderModule(device_, pg_->tuft_module, nullptr);
    if (pg_->tuft_sampler) vkDestroySampler(device_, pg_->tuft_sampler, nullptr);
    if (pg_->tuft_view) vkDestroyImageView(device_, pg_->tuft_view, nullptr);
    if (pg_->tuft_img) vmaDestroyImage(allocator_, pg_->tuft_img, pg_->tuft_img_alloc);
    pg_->tuft_view = VK_NULL_HANDLE; pg_->tuft_img = VK_NULL_HANDLE; pg_->tuft_img_alloc = nullptr;
    pg_->tuft_pipeline = VK_NULL_HANDLE; pg_->tuft_module = VK_NULL_HANDLE; pg_->tuft_sampler = VK_NULL_HANDLE;
    pg_->tuft_room = 0; pg_->turf_room = 0; pg_->tuft_gen = 0;
    pg_->ground_view = VK_NULL_HANDLE; pg_->lawn_view = VK_NULL_HANDLE; pg_->near_view = VK_NULL_HANDLE; pg_->meadow_room = 0;
    pg_->inst_buf = VK_NULL_HANDLE;
    pg_->pipeline = VK_NULL_HANDLE; pg_->layout = VK_NULL_HANDLE; pg_->module = VK_NULL_HANDLE; pg_->pool = VK_NULL_HANDLE;
    pg_->set_layout = VK_NULL_HANDLE; pg_->set = VK_NULL_HANDLE;
    pg_->packed_buf = pg_->cmd_buf = pg_->tmpl_buf = pg_->spec_buf = VK_NULL_HANDLE;
    pg_->spec_mapped = nullptr; pg_->total = 0; pg_->hiz_bound = false;
}

// Each frame, after cull_vegetation (it decides whether the depth pyramid may be used).
void VulkanEngine::cull_plants(VkCommandBuffer cmd) {
    pg_->drawn = false;
    if (!pg_->pipeline || !pg_->hiz_bound || (pg_->total == 0 && !pg_->tuft_pipeline) || !pg_->spec_mapped) return;
    { CPU_SCOPE("+pl-upload");
    // A crater has changed where long grass may grow: the rules picture again, copied in this frame's command buffer
    // (2026-12-05: upload_tuft_ground's blocking one-time submit of 4 MB was a 10 - 13 ms frame each time a bomb fell -
    // a low flight past the airfield). The staging buffer is freed when the frame slot has cycled (retire_buffer).
    // VIBE_TUFT_SYNC_UPLOAD=1: the blocking upload, as before (to compare).
    static const bool sync_upload = std::getenv("VIBE_TUFT_SYNC_UPLOAD") != nullptr;
    if (sync_upload || pg_->tuft_gen == 0) upload_tuft_ground(false);      // (gen 0: never uploaded yet - the old path, as before)
    else if (pg_->tuft_img && !scatter_.tuft_rules.empty() && pg_->tuft_gen != scatter_.tuft_cap_gen) {
        const uint32_t N = uint32_t(ScatterSet::kTuftCapN);
        const VkDeviceSize bytes = VkDeviceSize(scatter_.tuft_rules.size());
        VmaAllocation sa = nullptr;
        void* mp = nullptr;
        VkBuffer stage = pg_buffer(allocator_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, sa, &mp);
        if (mp) {
            std::memcpy(mp, scatter_.tuft_rules.data(), size_t(bytes));
            vmaFlushAllocation(allocator_, sa, 0, VK_WHOLE_SIZE);
            vkinit::transition_image(cmd, pg_->tuft_img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkBufferImageCopy r{};
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            r.imageExtent = { N, N, 1 };
            vkCmdCopyBufferToImage(cmd, stage, pg_->tuft_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            vkinit::transition_image(cmd, pg_->tuft_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            pg_->tuft_gen = scatter_.tuft_cap_gen;
        }
        retire_buffer(stage, sa);
    }
    write_tuft_ground_bindings();    // (the height map or the lawn's mask has been made anew)
    }
    const FrameView& fv = current_frame_view_;
    static const bool tufts_off = std::getenv("VIBE_NO_TUFTS") != nullptr;
    const bool place = pg_->tuft_pipeline && pg_->ground_view && !tufts_off && globe::current().home;      // (bound: the height map and the lawn mask exist)
    // Per species: where its plants lie and how far it is drawn (a setting). After them: the
    // numbers of each kind of grass tuft_place.comp places.
    uint32_t grass_pts[kGrassKinds] = {};
    {
        glm::vec4 spec[ScatterSet::kPlantSpecies + kGrassKinds * kGrassParams + kSeaRows + kCraterRows + kCarRows] = {};
        for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp)
            spec[sp] = glm::vec4(float(scatter_.plant_first[sp]), float(scatter_.plant_count[sp]), plant_max_d(sp), 0.0f);
        // The numbers the game keeps per kind of plant and per quality setting (they are not in
        // its shaders): chosen here.
        struct Kind {
            int species; float room, range, candidates;      // candidates a square metre, before any rejection
            float density, noise, cluster, slope;            // keeps 1 - 1/(10 d + 1); clustering noise (1/m), cluster size; steepest (deg)
            float size0, size1, grow, share, band, fade0, fade1;           // sizes; growth with distance; share that keeps its size to the end, and its dissolve band (the game: neither for placed grass - all of it shrinks away)
            const float* shape; int lawn; glm::vec3 c0, c1, c2;     // lawn: 0 = by the rules picture, 1 = where the lawn grows, 2 = ... and only in a field (flower_fields_)
            int heath = 0;                                          // THE HEATH's kinds: 1 plume grass, 2 heather, 3 rusty tussocks (grown where heath_region.glsl has heath)
        };
        const float gdens = std::clamp(rt_.grass_density, 0.4f, 1.6f);       // (the grass quality's density: the heath's kinds follow it as the turf does)
        const glm::vec3 top = rt_.grass_color_top, bot = rt_.grass_color_bottom, straw(0.34f, 0.31f, 0.13f);
        const Kind kinds[kGrassKinds] = {
            // long tufts: patches some 15 m across with bare ground between, a third of the candidates
            { 15, float(pg_->tuft_room), std::min(plant_max_d(15), 300.0f), 3.2f, 0.05f, 0.12f, 0.15f, 19.8f,
              0.45f, 1.5f, 0.12f, 0.0f, 0.0f, 0.5f, 1.0f, ScatterSet::kTuftShape, 0,
              glm::vec3(0.085f, 0.20f, 0.045f), glm::vec3(0.20f, 0.30f, 0.07f), straw },
            // turf: everywhere the lawn's mask has grass. Thinned with distance as the meadow is (2026-12-05,
            // veg_lod.h GrassThin: the same branch of tuft_place.comp, its own growth only up to where the
            // thinning starts); VIBE_GRASS_OLD_TURF=1 every clump to the range, growing with distance
            { 17, float(pg_->turf_room), std::clamp(rt_.grass_raymarch_distance, 24.0f, 75.0f), 9.0f * std::clamp(rt_.grass_density, 0.4f, 1.6f),
              12.0f, 0.0f, 0.0f, 38.0f,
              0.65f, 1.05f, veglod::kTurfThin.grow,
              veglod::hook_old_turf() ? 0.0f : veglod::kTurfThin.share, veglod::hook_old_turf() ? 0.0f : veglod::kTurfThin.band,
              veglod::hook_old_turf() ? 0.5f : veglod::kTurfThin.fade0, veglod::hook_old_turf() ? 1.0f : veglod::kTurfThin.fade1, ScatterSet::kTurfShape, 1,
              glm::mix(bot, top, 0.8f), top * 1.15f, glm::mix(top, straw, 0.6f) },
            // flowering meadow: only in the fields (flower_fields_), dense, seen from far - close by
            // every clump, from an eighth of the range on a growing share shrinks away and the rest
            // (a fifth) grows to keep the field closed, dissolving at the very end (veg_lod.h kMeadowThin)
            { 18, float(pg_->meadow_room), veglod::kMeadowThin.range, 7.0f * std::clamp(rt_.grass_density, 0.4f, 1.6f),
              12.0f, 0.0f, 0.0f, 30.0f,
              0.75f, 1.25f, veglod::kMeadowThin.grow, veglod::kMeadowThin.share, veglod::kMeadowThin.band, veglod::kMeadowThin.fade0, veglod::kMeadowThin.fade1, ScatterSet::kMeadowShape, 2,
              glm::vec3(0.16f, 0.27f, 0.05f), glm::vec3(0.26f, 0.34f, 0.07f), straw },
            // small debris (species 19..26, one per kind - tuft_place.comp "debris" picks the kind
            // by rule): to 55 m, every candidate (the rules thin it), no clustering noise, flat
            // pieces of 5 cm (so full snow covers them); the last 40 % of the range shrinks away
            { 19, float(pg_->debris_room), 55.0f, 1.1f,
              12.0f, 0.0f, 0.0f, 42.0f,
              0.75f, 1.30f, 0.0f, 0.0f, 0.0f, 0.6f, 1.0f, kDebrisShape, 3,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
            // THE SEA (tuft_place.comp "THE SEA"; for these `density` is the share of candidates kept,
            // `noise` the size of the patches (1/m)). Sea grass: meadows on sand 0.5 - 6 m down.
            { 30, float(pg_->sea_room[0]), 55.0f, 1.6f,
              1.0f, 0.045f, 0.0f, 17.0f,
              0.6f, 1.15f, 0.0f, 0.0f, 0.0f, 0.6f, 1.0f, kSeaShape[0], 4,
              glm::vec3(0.045f, 0.12f, 0.035f), glm::vec3(0.10f, 0.17f, 0.05f), glm::vec3(0.22f, 0.18f, 0.08f) },
            // kelp: on rock (the rock formations' tops, steep bed, stony patches) 1.5 - 16 m down
            { 31, float(pg_->sea_room[1]), 85.0f, 0.2f,
              1.0f, 0.03f, 0.0f, 60.0f,
              0.8f, 1.2f, 0.0f, 0.0f, 0.0f, 0.6f, 1.0f, kSeaShape[1], 5,
              glm::vec3(0.055f, 0.045f, 0.018f), glm::vec3(0.085f, 0.068f, 0.026f), glm::vec3(0.11f, 0.09f, 0.035f) },
            // fish shoals: in water over 1.4 m deep (the sea, the river, the lakes)
            { 32, float(pg_->sea_room[2]), 60.0f, 0.02f,
              0.008f, 0.0f, 0.0f, 90.0f,
              0.8f, 1.2f, 0.0f, 0.0f, 0.0f, 0.75f, 1.0f, kSeaShape[2], 6,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
            // gulls: circling over the beach and the shallows
            { 33, float(pg_->sea_room[3]), 240.0f, 0.0005f,
              0.06f, 0.0f, 0.0f, 90.0f,
              0.9f, 1.1f, 0.0f, 0.0f, 0.0f, 0.9f, 1.0f, kSeaShape[3], 7,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
            // kelp rafts: torn-off weed afloat beyond the surf
            { 34, float(pg_->sea_room[4]), 120.0f, 0.01f,
              0.012f, 0.0f, 0.0f, 90.0f,
              0.8f, 1.4f, 0.0f, 0.0f, 0.0f, 0.75f, 1.0f, kSeaShape[4], 8,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
            // THE FAR TURF (2026-12-05, veg_lod.h): the turf past its near range, to the quality's grass distance. Only
            // the near kind's kept share of the candidates (cells three times as large: the placement's work is about
            // the near kind's), every one keeping its size (share 1, no thinning), grown in tuft_place.comp by P_FAR.x
            // as the near kind's kept ones are; it dissolves in where the near kind dissolves out (P_FAR.yz) and out
            // over its own last quarter. The same mesh lists (species 17), the size cut, the field rule, the colours.
            { 17, float(pg_->turf_room), veglod::far_turf_range(rt_.grass_raymarch_distance, veglod::hook_far_turf()),
              9.0f * std::clamp(rt_.grass_density, 0.4f, 1.6f) * veglod::far_turf_candidates(),
              12.0f, 0.0f, 0.0f, 38.0f,
              0.65f, 1.05f, 0.0f, 1.0f, veglod::kFarTurfBand, 1.0f, 1.0f, ScatterSet::kTurfShape, 1,
              glm::mix(bot, top, 0.8f), top * 1.15f, glm::mix(top, straw, 0.6f) },
            // THE HEATH (2026-12-06; shaders/heath_region.glsl, engine/heath.h): three kinds that grow only in its drifts,
            // thinned with distance as the meadow is (close by every clump, from an eighth of the range a growing share
            // shrinks away and the fifth that stays grows; the ground under them has their colour by 75 m). Colours: each
            // clump's own, tuft_place.comp.
            //   plume grass: GROUPS some 8 m across over a third of the heath (the clustering noise; second pass: they were
            //   sweeps of 20 m, thinly set), 0.8 - 1.5 m high - clearly over the cushions -, out into the fringe of a drift
            { ScatterSet::kPlumeSpecies, float(pg_->plume_room), heath::kPlumeRange, 2.2f * gdens,
              12.0f, 0.24f, -0.16f, 36.0f,
              0.72f, 1.25f, 0.0f, 0.20f, 0.10f, 0.12f, 0.50f, ScatterSet::kPlumeShape, 2,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f), 1 },
            //   heather: cushions that close up into the drift's body
            //   (second pass: a cushion is 16 sprays cut out of cards, 0.35 - 0.6 m high and up to 0.9 m across - fewer of them close the ground)
            { ScatterSet::kHeatherSpecies, float(pg_->heather_room), heath::kHeatherRange, 2.6f * gdens,
              12.0f, 0.0f, 0.0f, 36.0f,
              0.90f, 1.50f, 0.0f, 0.20f, 0.10f, 0.12f, 0.50f, ScatterSet::kHeatherShape, 2,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f), 2 },
            //   rusty tussocks: the long tuft's mesh in rust and straw, sparse, at the drifts' edges
            { 15, pg_->plume_room ? float(pg_->tuft_room) : 0.0f, heath::kTussockRange, 0.50f * gdens,
              12.0f, 0.0f, 0.0f, 36.0f,
              0.60f, 1.05f, 0.0f, 0.20f, 0.10f, 0.12f, 0.50f, ScatterSet::kTuftShape, 2,
              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f), 3 },
        };
        const int kFarTurf = 9;
        const bool heath_on = pg_->heather_room > 0;
        // The sea grid round the camera (tuft_place.comp sea_at): nodes kept in a toroidal cache, a
        // node worked out only when it first comes into the window (each costs the CPU's continent
        // field: a frame's whole grid at once would be ~a millisecond).
        const int SB = ScatterSet::kPlantSpecies + kGrassKinds * kGrassParams;
        const float tide = water_tide();
        const glm::vec2 sea_org = glm::vec2(std::floor(fv.eye_pos.x / kSeaStep) - float(kSeaN / 2 - 1), std::floor(fv.eye_pos.z / kSeaStep) - float(kSeaN / 2 - 1)) * kSeaStep;
        pg_->sea_near = false;
        if (place) {
            CPU_SCOPE("+pl-sea");
            if (pg_->sea_cache.size() != 32u * 32u) pg_->sea_cache.assign(32u * 32u, glm::vec4(1e9f, 1e9f, 0.0f, 0.0f));
            int fresh = 0;
            for (int j = 0; j < kSeaN; ++j)
                for (int i = 0; i < kSeaN; ++i) {
                    const float x = sea_org.x + float(i) * kSeaStep, z = sea_org.y + float(j) * kSeaStep;
                    const int ix = int(std::floor(x / kSeaStep + 0.5f)), iz = int(std::floor(z / kSeaStep + 0.5f));
                    glm::vec4& C = pg_->sea_cache[size_t(((iz % 32) + 32) % 32) * 32u + size_t(((ix % 32) + 32) % 32)];
                    if (C.x != x || C.y != z) {
                        const float sk = water_sea_weight(x, z);
                        C = glm::vec4(x, z, sk, water_level_off(x, z) - sk * tide);      // (the tide added back each frame)
                        ++fresh;
                    }
                    const int n = j * kSeaN + i;
                    spec[SB + 1 + n / 2][(n & 1) * 2 + 0] = C.z;
                    spec[SB + 1 + n / 2][(n & 1) * 2 + 1] = C.w + C.z * tide;
                    pg_->sea_near |= C.z > 0.3f;
                }
            spec[SB] = glm::vec4(sea_org, kSeaStep, float(kSeaN));
            static const bool log_sea = std::getenv("VIBE_LOG_SEA_LIFE") != nullptr;
            if (log_sea && (frame_number_ % 120) == 0)
                log::infof("[sea] grid at (%.0f, %.0f): sea near %d, %d new nodes, tide %.2f m", sea_org.x, sea_org.y, pg_->sea_near ? 1 : 0, fresh, tide);
        }
        // (the craters near the eye - the scene's list, security_world.cpp craters_frame: the 16 nearest within 330 m)
        int n_craters = 0;
        {
            std::vector<std::pair<float, glm::vec4>> near_c;
            for (const glm::vec4& c : craters_) {
                const float d = glm::distance(glm::vec2(c.x, c.z), glm::vec2(fv.eye_pos.x, fv.eye_pos.z));
                if (d < 330.0f + 2.0f * c.w) near_c.push_back({ d, c });
            }
            std::sort(near_c.begin(), near_c.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (const auto& c : near_c) { if (n_craters >= kCraterRows) break; spec[SB + kSeaRows + n_craters++] = glm::vec4(c.second.x, c.second.z, c.second.w, 0.0f); }
        }
        // (the cars near the eye: kCarRows above - the players' and parked cars, and the traffic's that have a model)
        {
            std::vector<std::pair<float, const JeepState*>> near_cars;
            auto consider = [&](const JeepState* c) {
                if (!c || !c->posed || c->boxes.empty()) return;
                const glm::mat4& B = c->st.body;
                if (B[1].y < 0.5f) return;                     // (on its side or its roof: its boxes do not stand on the ground)
                const float d = glm::distance(glm::vec2(B[3].x, B[3].z), glm::vec2(fv.eye_pos.x, fv.eye_pos.z));
                if (d < 300.0f) near_cars.push_back({ d, c });
            };
            for (const JeepState* c : jeep_all_) consider(c);
            for (const NpcCar& nc : npc_cars_) if (nc.agent >= 0 && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) consider(nc.car);
            std::sort(near_cars.begin(), near_cars.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            int n_cars = 0;
            for (const auto& nc : near_cars) {
                if (n_cars >= kCarRows / 2) break;
                const JeepState& c = *nc.second;
                glm::vec3 lo(1e9f), hi(-1e9f);
                for (const auto& b : c.boxes) { lo = glm::min(lo, b.center - b.half_extents); hi = glm::max(hi, b.center + b.half_extents); }
                const glm::mat4& B = c.st.body;
                const glm::vec3 mid = glm::vec3(B * glm::vec4(0.5f * (lo + hi), 1.0f));
                glm::vec2 fw(-B[2].x, -B[2].z);
                const float fl = glm::length(fw);
                if (fl < 1e-3f) continue;
                fw /= fl;
                const float half_h = 0.5f * (hi.y - lo.y) * B[1].y;
                spec[SB + kSeaRows + kCraterRows + 2 * n_cars]     = glm::vec4(mid.x, mid.z, fw.x, fw.y);
                spec[SB + kSeaRows + kCraterRows + 2 * n_cars + 1] = glm::vec4(0.5f * (hi.x - lo.x) + 0.15f, 0.5f * (hi.z - lo.z) + 0.15f, mid.y - half_h - 0.6f, mid.y + half_h);
                ++n_cars;
            }
        }
        for (int k = 0; k < kGrassKinds; ++k) {
            const Kind& K = kinds[k];
            if (!place || K.room <= 0.0f) continue;
            if (k == kFarTurf && (K.range <= 0.0f || veglod::hook_old_turf())) continue;      // (the far turf: not at a low grass distance, nor with the old turf)
            if (K.lawn == 3 && !rt_.ground_debris) continue;        // (the debris: ground_fx's switch)
            if (K.lawn >= 4 && K.lawn != 6 && !pg_->sea_near) continue;      // (the sea's: none away from the sea - the fish swim in any deep water)
            if (K.heath) {              // (the heath's kinds: not dispatched away from its two boxes)
                if (heath::box_distance(fv.eye_pos.x, fv.eye_pos.z) > K.range) continue;
            } else
            if (K.lawn == 2) {          // (a kind of the fields: not dispatched at all away from them)
                bool near_field = false;
                for (const glm::vec4& F : flower_fields_) near_field |= glm::distance(glm::vec2(fv.eye_pos.x, fv.eye_pos.z), glm::vec2(F.x, F.y)) < F.z + F.w + K.range;
                if (!near_field) continue;
            }
            const float cs = std::max(K.range / 3.0f, 4.0f);                     // half the side of a cell: the range is three of them
            // (the far ring to 560 m: 75 000 points a cell keep its candidates as dense as they were at 300 m - tuft_place.comp
            //  ends a far candidate the size cut is sure to drop before it looks at the ground)
            grass_pts[k] = uint32_t(std::clamp(K.candidates * 4.0f * cs * cs / 5.0f, 64.0f, k == kFarTurf ? 80000.0f : 40000.0f));
            glm::vec4* P = &spec[ScatterSet::kPlantSpecies + k * kGrassParams];
            P[0] = glm::vec4(cs, std::floor(fv.eye_pos.x / (2.0f * cs) + 0.5f), std::floor(fv.eye_pos.z / (2.0f * cs) + 0.5f), float(grass_pts[k]));
            P[1] = glm::vec4(K.fade0 * K.range, K.fade1 * K.range, K.share, float(k) * 977.0f);
            P[2] = glm::vec4(K.density, K.noise, K.cluster, K.slope);
            // VIBE_TEST_FISH=<share>: keep that share of the fish shoals' candidates (default 0.008) - shoals
            // all round a test camera in the water
            if (K.lawn == 6) { static const char* tf = std::getenv("VIBE_TEST_FISH"); if (tf) P[2].x = std::clamp(float(std::atof(tf)), 0.0f, 1.0f); }
            // VIBE_TEST_KELP=1: kelp on any bed of its depth (not only rock) - a kelp forest to look at
            if (K.lawn == 5 && std::getenv("VIBE_TEST_KELP")) P[2].z = 1.0f;
            P[3] = glm::vec4(K.size0, K.size1, K.grow, 1.0f);
            P[4] = glm::vec4(scatter_.tuft_cap_ext, float(K.species), K.room, float(K.lawn));
            P[5] = glm::vec4(K.shape[0], 2.0f * K.shape[2] + 0.5f * K.shape[0], K.range, K.band);
            P[6] = glm::vec4(K.c0, 0.0f); P[7] = glm::vec4(K.c1, 0.0f); P[8] = glm::vec4(K.c2, 0.0f);
            // (the turf gets the fields too - it is left out under the meadow, tuft_place.comp "THE TURF UNDER A FLOWER
            //  FIELD" - while the meadow is drawn; not with VIBE_GRASS_OLD_TURF)
            const bool fields = (K.lawn == 2 && !K.heath) || (K.lawn == 1 && pg_->meadow_room > 0 && !veglod::hook_old_turf());
            for (size_t i = 0; i < 4; ++i) P[9 + i] = fields && i < flower_fields_.size() ? flower_fields_[i] : glm::vec4(0.0f);
            if (K.lawn == 3) {
                // (the debris: where litter lies - the service station and the castle car park, terrain.h)
                // As rectangles (x0, z0, x1, z1) on the paving itself - the forecourt stops short
                // of the highway's verge - and P[11] the surface each lies on (0 = the ground's
                // own height; the car park: its slab's top, which stands over the terrain).
                P[9]  = glm::vec4(kStationRect[0] + 2.0f, kStationRect[1] + 2.0f, kStationRect[2] - 4.0f, kStationRect[3] - 2.0f);
                P[10] = glm::vec4(kCastlePark[0] + 0.6f, kCastlePark[1] + 0.6f, kCastlePark[2] - 0.6f, kCastlePark[3] - 0.6f);
                float park_top = 0.0f;
                for (const DrivePad& d : drive_pads_) if (std::abs(d.x0 - kCastlePark[0]) < 0.01f && std::abs(d.z0 - kCastlePark[1]) < 0.01f) park_top = d.h0;
                P[11] = glm::vec4(0.0f, park_top, 0.0f, 0.0f);
                P[12] = glm::vec4(0.0f);
                // The service station's paving (2026-11-27, "outside the fuel station much debris is
                // floating a bit in the air"): the forecourt and the walk along the shops are mesh
                // slabs (gasstation.col pad lines -> drive_pads_) at their own heights, and the
                // ground's height under them (what the debris stood on) is now over, now under
                // them by centimetres - floating grit, or litter hidden under the asphalt. On them
                // now: litter only, on the slab's top. (P_COL1 / P_COL2: the debris' colours are
                // its own - tuft_place.comp - so these carry this instead.) P[7] = (x where the
                // eastern slab begins, its top, the western slab's top, 1), P[8] = both together.
                {
                    const DrivePad* east = nullptr; const DrivePad* west = nullptr;
                    for (const DrivePad& d : drive_pads_) {
                        if (std::abs(d.h0 - d.h1) > 1e-3f) continue;                    // (a ramp)
                        if (d.x0 < kStationRect[0] - 4.0f || d.x1 > kStationRect[2] + 4.0f || d.z0 < kStationRect[1] - 4.0f || d.z1 > kStationRect[3] + 4.0f) continue;
                        if (!east || d.x0 > east->x0) east = &d;
                        if (!west || d.x0 < west->x0) west = &d;
                    }
                    static const bool old_debris = std::getenv("VIBE_DEBRIS_OLD") != nullptr;
                    if (east && !old_debris) {
                        const DrivePad& w = west ? *west : *east;
                        P[7] = glm::vec4(east->x0, east->h0, w.h0, 1.0f);
                        P[8] = glm::vec4(std::min(w.x0, east->x0), std::min(w.z0, east->z0), std::max(w.x1, east->x1), std::max(w.z1, east->z1));
                    } else {
                        P[7] = glm::vec4(0.0f); P[8] = glm::vec4(0.0f);
                    }
                }
            }
            // (the sea's kinds and the debris' strand line: where the sea grid starts in `par`, the tide)
            if (K.lawn >= 3) P[12] = glm::vec4(float(SB), tide, pg_->sea_near ? 1.0f : 0.0f, std::getenv("VIBE_NO_SHORE_DETAIL") ? 0.0f : 1.0f);
            // (.z: winter's snow cover - short grass is under it; .w: autumn, how much of the leaves are down - the debris)
            P[13] = glm::vec4(K.fade0, K.fade1, glm::clamp(env_->snow, 0.0f, 1.0f), season_w_[2]);
            // PROJECTED-SIZE CUT (2026-12-01, tuft_place.comp P_PIX): pixels a metre covers at 1 m (of the output), and
            // the height (px) under which clumps thin out (the ones left grown to keep the cover). VIBE_GRASS_MIN_PX=<px> (0: none).
            // (third round: the meadow takes its own, larger limit - veg_lod.h hook_meadow_min_px; the ground under a field makes up for it)
            // (2026-12-05: the turf keeps 9 px - at the meadow's 12 px its kept clumps, grown by the thinning and then
            //  by the cut, stood out of the flower field as a band of green tops 30 - 60 m out: veg_lod.h GrassThin)
            const float min_px = K.lawn == 2 ? veglod::hook_meadow_min_px() : veglod::hook_grass_min_px();      // (the heath's kinds: the meadow's - the ground under them has their colour)
            P[14] = glm::vec4(0.5f * float(std::max(swapchain_extent_.height, 1u)) * std::abs(fv.proj[1][1]), min_px, float(SB + kSeaRows), float(n_craters));
            // (tuft_place.comp P_PICK.x: 1 = the old placement and kept-share pick, in rows - veg_lod.h hook_old_pick)
            // (.w: FADE, NOT POP - clumps dissolve at the size cut and the thinning's end; VIBE_GRASS_POP=1: as before)
            // (.y THE HEATH: which of its kinds this is; .z: it is drawn and the camera is within reach of it - the turf
            //  and the long tufts then give way to it and turn russet in it, tuft_place.comp)
            const bool heath_near = heath_on && heath::box_distance(fv.eye_pos.x, fv.eye_pos.z) < 310.0f;
            P[15] = glm::vec4(veglod::hook_old_pick() ? 1.0f : 0.0f, float(K.heath), heath_near && !K.heath && K.lawn <= 2 ? 1.0f : 0.0f, veglod::hook_grass_pop() ? 0.0f : 1.0f);
            // (tuft_place.comp P_FAR: the far turf's growth and where it dissolves in - the near turf's own dissolve band)
            P[16] = k == kFarTurf ? glm::vec4(veglod::far_turf_growth(), veglod::far_turf_fade_in0(rt_.grass_raymarch_distance), veglod::far_turf_fade_in1(rt_.grass_raymarch_distance), veglod::kFarTurfLimit)
                                  : glm::vec4(0.0f);
        }
        vkCmdUpdateBuffer(cmd, pg_->spec_buf, 0, sizeof(spec), spec);
    }
    // The plants themselves, when the CPU has rewritten them (a crater, the surface they stand on).
    if (pg_->total > 0 && pg_->inst_gen != scatter_.plant_gen) {
        VkBufferCopy ic{ 0, 0, VkDeviceSize(pg_->total) * sizeof(ScatterInstance) };
        vkCmdCopyBuffer(cmd, scatter_.plant_buffer, pg_->inst_buf, 1, &ic);
        pg_->inst_gen = scatter_.plant_gen;
    }
    // VIBE_LOG_GRASS=1: what the GPU grass drew - last frame's draw commands of species 15..18 (still in
    // the command buffer here) copied to a host buffer of this frame slot, read when the slot comes round
    // again (its fence waited); once a second a "[grass]" line: instances per level and triangles per kind.
    // With it the colour pass and the placement get a GPU mark per kind (world_render.cpp w_g_*, c_place_*).
    if (static const bool log_grass = std::getenv("VIBE_LOG_GRASS") != nullptr; log_grass && pg_->cmd_buf) {      // VIBE_LOG_GRASS=1: GPU grass instances / triangles per kind and level once a second, GPU marks per kind (w_g_*, c_place_*)
        constexpr int kSp0 = 15, kNsp = 6;      // (15..18, then the heath's 35, 36)
        constexpr VkDeviceSize kBytes = VkDeviceSize(kNsp) * kLevels * sizeof(VkDrawIndexedIndirectCommand);
        const int slot = int(frame_number_ % 2);
        if (!pg_->grass_rb[slot]) {
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.size = kBytes;
            bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VmaAllocationInfo ai{};
            if (vmaCreateBuffer(allocator_, &bci, &aci, &pg_->grass_rb[slot], &pg_->grass_rb_alloc[slot], &ai) == VK_SUCCESS)
                pg_->grass_rb_map[slot] = ai.pMappedData;
        } else if (pg_->grass_rb_map[slot] && frame_number_ % 60 == 0 && frame_number_ > 4) {
            vmaInvalidateAllocation(allocator_, pg_->grass_rb_alloc[slot], 0, VK_WHOLE_SIZE);
            const auto* c = static_cast<const VkDrawIndexedIndirectCommand*>(pg_->grass_rb_map[slot]);
            static const char* kName[kNsp] = { "tufts", "lily", "turf", "meadow", "plume", "heather" };
            std::string s = "[grass]";
            for (int k = 0; k < kNsp; ++k) {
                if (k == 1) continue;
                double tris = 0.0; uint32_t n[kLevels] = {};
                for (int l = 0; l < kLevels; ++l) { n[l] = c[k * kLevels + l].instanceCount; tris += double(n[l]) * double(c[k * kLevels + l].indexCount / 3u); }
                char b[160];
                std::snprintf(b, sizeof(b), " %s %u/%u/%u = %u inst %.2f M tris;", kName[k], n[0], n[1], n[2], n[0] + n[1] + n[2], tris * 1e-6);
                s += b;
            }
            log::info(s.c_str());
        }
        if (pg_->grass_rb[slot]) {
            VkMemoryBarrier2 rb{};
            rb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
            rb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            rb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            rb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
            rb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            VkDependencyInfo rdep{};
            rdep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            rdep.memoryBarrierCount = 1; rdep.pMemoryBarriers = &rb;
            vkCmdPipelineBarrier2(cmd, &rdep);
            const VkDeviceSize one = VkDeviceSize(kLevels) * sizeof(VkDrawIndexedIndirectCommand);
            const VkBufferCopy rc[2] = { { VkDeviceSize(kSp0) * one, 0, 4 * one }, { VkDeviceSize(ScatterSet::kPlumeSpecies) * one, 4 * one, 2 * one } };
            vkCmdCopyBuffer(cmd, pg_->cmd_buf, pg_->grass_rb[slot], 2, rc);
            rb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT; rb.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;      // (before the reset below writes it)
            rb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier2(cmd, &rdep);
        }
    }
    // Counts back to zero: the command template over the command buffer.
    VkBufferCopy cp{ 0, 0, VkDeviceSize(ScatterSet::kPlantSpecies) * kLevels * sizeof(VkDrawIndexedIndirectCommand) };
    vkCmdCopyBuffer(cmd, pg_->tmpl_buf, pg_->cmd_buf, 1, &cp);
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);

    struct { glm::vec4 planes[6]; glm::vec4 cam; glm::vec4 params; glm::mat4 prev_vp; glm::vec4 hiz; } pc{};
    for (int i = 0; i < 6; ++i) pc.planes[i] = fv.frustum.planes[i];
    const float ppr = float(swapchain_extent_.height) / (2.0f * std::tan(glm::radians(80.0f) * 0.5f));
    pc.cam = glm::vec4(fv.eye_pos, ppr);
    const bool occl = !std::getenv("VIBE_NO_PLANT_OCCL");
    pc.params = glm::vec4(float(pg_->total), float(ScatterSet::kPlantSpecies), occl ? occl_mode_ : 0.0f, ScatterSet::kPlantFarLod);      // (.z the occlusion mode: occlusion_begin)
    pc.prev_vp = veg_cull_prev_vp_;
    pc.hiz = glm::vec4(float(veg_hiz_w_), float(veg_hiz_h_), float(veg_hiz_mips_), ScatterSet::kPlantFarLod2);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pg_->pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pg_->layout, 0, 1, &pg_->set, 0, nullptr);
    vkCmdPushConstants(cmd, pg_->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    if (pg_->total > 0) vkCmdDispatch(cmd, (pg_->total + 127) / 128, 1, 1);

    // ---- The automatic grass: placed now, into the same lists (tuft_place.comp) ----
    if (place) {
        VkMemoryBarrier2 cb{};
        cb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        cb.srcStageMask = cb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        cb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        cb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        VkDependencyInfo cdep{};
        cdep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        cdep.memoryBarrierCount = 1; cdep.pMemoryBarriers = &cb;
        vkCmdPipelineBarrier2(cmd, &cdep);
        struct { glm::vec4 planes[6]; glm::vec4 cam; glm::mat4 prev_vp; glm::vec4 misc; } tp{};
        for (int i = 0; i < 6; ++i) tp.planes[i] = fv.frustum.planes[i];
        tp.cam = glm::vec4(fv.eye_pos, occl ? occl_mode_ : 0.0f);
        tp.prev_vp = veg_cull_prev_vp_;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pg_->tuft_pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pg_->layout, 0, 1, &pg_->set, 0, nullptr);
        static const bool mark_kinds = std::getenv("VIBE_LOG_GRASS") != nullptr;      // (a GPU mark per kind's placement: c_place_*)
        if (mark_kinds) prof_mark(cmd, "c_plants_cull");
        for (int k = 0; k < kGrassKinds; ++k) {
            if (grass_pts[k] == 0) continue;
            // (.y: 1 = the raymarched ground, + 2 = with the open ground's relief - its bare features, where the grass gives
            //  way: tuft_place.comp, terrain_rm_ground_relief.glsl; the same switch as descriptors.cpp's rm_perf bit 4096)
            static const bool relief_off = std::getenv("VIBE_NO_GROUND_RELIEF") != nullptr;
            const bool relief = rt_.terrain_raymarch_enabled && rt_.textures_enabled && !relief_off;
            tp.misc = glm::vec4(float(ScatterSet::kPlantSpecies + k * kGrassParams), (rt_.terrain_raymarch_enabled ? 1.0f : 0.0f) + (relief ? 2.0f : 0.0f), rt_.water_level, 1.0f);
            vkCmdPushConstants(cmd, pg_->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(tp), &tp);
            vkCmdDispatch(cmd, (grass_pts[k] * 80u + 127u) / 128u, 1, 1);
            if (mark_kinds) prof_mark(cmd, k == 0 ? "c_place_tufts" : k == 1 ? "c_place_turf" : k == 2 ? "c_place_meadow" : k == 9 ? "c_place_turf_far" : k >= 10 ? "c_place_heath" : "c_place_other");
        }
    }

    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    mb.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);
    pg_->drawn = true;
}

// One species, with the plant pipeline and its push constants already set.
// Returns false when the GPU list is not available this frame (CPU cells then).
bool VulkanEngine::draw_plants_gpu(VkCommandBuffer cmd, int sp) {
    if (!pg_->drawn) return false;
    // VIBE_SKIP_SP=<bit mask>: leave species out (to see which plant is which).
    { static const char* sk = std::getenv("VIBE_SKIP_SP"); if (sk && ((std::atoll(sk) >> sp) & 1)) return true; }
    const Mesh* lods[kLevels] = { &scatter_.plant_mesh[sp], &scatter_.plant_mesh_far[sp], &scatter_.plant_mesh_far2[sp] };
    if (!lods[1]->vertex_buffer) lods[1] = lods[0];
    if (!lods[2]->vertex_buffer) lods[2] = lods[1];
    for (int l = 0; l < std::clamp(pg_->draw_levels, 1, kLevels); ++l) {
        VkBuffer vb[2] = { lods[l]->vertex_buffer, pg_->packed_buf };
        VkDeviceSize off[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, vb, off);
        vkCmdBindIndexBuffer(cmd, lods[l]->index_buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexedIndirect(cmd, pg_->cmd_buf, VkDeviceSize(sp * kLevels + l) * sizeof(VkDrawIndexedIndirectCommand), 1,
                                 sizeof(VkDrawIndexedIndirectCommand));
    }
    return true;
}

// THE SEA'S LIFE IN THE DEPTH PRE-PASS (render_world_depth_pass, after the vegetation). What lives under
// the water - sea grass, kelp, fish, the rafts' sunk part - is drawn in the world pass AFTER the water,
// as the rocks are; the water shows an object in it by a stochastic cut-out, and it finds the object
// in the pre-pass depth (terrain_rm_main_water.glsl wt_ob_t). So these species go into the pre-pass
// too: the same vertex shader (scatter.vert, the same push constants as the colour pass - the colour
// pass's LESS_OR_EQUAL then meets the same depth), a fragment shader that only drops what scatter.vert
// culled (sea_life_depth.frag), no colour attachments.
void VulkanEngine::draw_sea_life_depth(VkCommandBuffer cmd) {
    if (!pg_->drawn || !scatter_.plant_buffer || !scatter_vert_module_) return;
    const bool any = pg_->sea_room[2] > 0 || (pg_->sea_near && (pg_->sea_room[0] + pg_->sea_room[1] + pg_->sea_room[4]) > 0);
    if (!any) return;
    if (!pg_->sea_depth_pipeline) {
        if (pg_->sea_depth_failed) return;
        pg_->sea_depth_failed = true;        // (until it is built: not tried again every frame)
        pg_->sea_depth_frag = vkpipe::load_shader_module(device_, std::string(VIBE_SHADER_DIR) + "/sea_life_depth.frag.spv");
        if (!pg_->sea_depth_frag) { log::warnf("[sea] sea_life_depth.frag missing - the sea's life is not in the depth pre-pass"); return; }
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = scatter_vert_module_;
        cfg.frag = pg_->sea_depth_frag;
        cfg.layout = pipeline_layout_;
        cfg.color_formats.clear();
        cfg.color_attachment_count = 0;
        cfg.depth_format = depth_format_;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = true; cfg.depth_write = true;
        cfg.depth_compare = VK_COMPARE_OP_LESS;
        VkVertexInputBindingDescription b0{ 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputBindingDescription b1{ 1, sizeof(ScatterInstance), VK_VERTEX_INPUT_RATE_INSTANCE };
        cfg.vbindings = { b0, b1 };
        cfg.vattrs = {
            { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, position)) },
            { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, normal)) },
            { 2, 0, VK_FORMAT_R32G32_SFLOAT,    uint32_t(offsetof(Vertex, uv)) },
            { 3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
            { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16 },
        };
        pg_->sea_depth_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
        if (!pg_->sea_depth_pipeline) return;
        pg_->sea_depth_failed = false;
    }
    const FrameView& fv = current_frame_view_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pg_->sea_depth_pipeline);
    PushConstants ppc{};
    ppc.mvp = fv.vp;
    ppc.model = glm::mat4(1.0f);
    ppc.prev_mvp = prev_view_proj_;
    ppc.grass_params = glm::vec4(0.0f, 1.0f, anim_time_, rt_.terrain_raymarch_enabled ? 1.0f : 0.0f);      // (as world_render.cpp's plant loop)
    ppc.emissive = grass_trail_window();
    ppc.color = glm::vec4(0.871f, 0.490f, glm::clamp(rt_.grass_wind * 12.5f, 0.0f, 1.0f), 0.0f);
    for (int sp : { 30, 31, 32, 34 }) {
        if (pg_->sea_room[sp - 30] == 0) continue;
        ppc.grass_params.x = plant_max_d(sp);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &ppc);
        draw_plants_gpu(cmd, sp);
    }
}

}  // namespace vibe
