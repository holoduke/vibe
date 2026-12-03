// What the tyre smoke is made with besides the particles themselves (2026-12-03, second round):
//
//   1. THE FLIPBOOK: one puff over its life, baked from a small fluid simulation by
//      tools/smoke/make_flipbook.py into assets/smoke/tyre_puff.bin - 8 x 8 frames, three layers
//      (light from right / above / front + coverage; from left / below / behind; motion + depth).
//      gpu_particles.frag draws a tyre-smoke particle with it: the six light pictures weighed by where
//      the sun, the sky and each lamp stand, two frames blended along the baked motion.
//      Its own texture (a 2D array), bound in the particles' set (binding 16): not one of the
//      scene's texture slots.
//   2. THE AIR: a fluid grid of 48 x 24 x 48 cells of 0.2 m that follows the smoking car
//      (shaders/smoke_fluid.comp: advection, the wheels as sources, buoyancy, the floor and the
//      body as solids, vorticity confinement, 16 pressure steps). The particles' simulation reads
//      it (binding 15) and is carried by it. engine/smoke_volume.h is what car_smoke.cpp tells it.
//
// VIBE_SMOKE_LOOK=0 the procedural billow (round one), 1 the flipbook (default when the file is there).
// VIBE_SMOKE_AIR=0 the vortons only (round one), 1 the grid only, 2 both (default).
// VIBE_LOG_SMOKE=1 says once a second what the grid does.
#include "engine/vk_engine/internal.h"
#include "engine/smoke_volume.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "engine/log.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

namespace {
using namespace smokevol;
constexpr int kImages = 5;                  // 0, 1 velocity + heat; 2, 3 pressure; 4 curl
constexpr int kPressureSteps = 16;
constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

struct In {
    glm::vec4 src_pos_r[kMaxSources], src_vel_heat[kMaxSources];
    glm::vec4 box_c, box_x, box_z, box_vel, par, wind;
};

struct SmokeVol {
    bool tried = false, ok = false, book = false;
    VkImage image[kImages] = {}; VmaAllocation alloc[kImages] = {}; VkImageView view[kImages] = {};
    VkSampler sampler = VK_NULL_HANDLE, book_sampler = VK_NULL_HANDLE;
    VkImage book_img = VK_NULL_HANDLE; VmaAllocation book_alloc = nullptr; VkImageView book_view = VK_NULL_HANDLE;
    VkBuffer ubo[kFrameOverlap] = {}; VmaAllocation ubo_alloc[kFrameOverlap] = {}; void* ubo_ptr[kFrameOverlap] = {};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; VkDescriptorSet set[kFrameOverlap] = {};
    VkPipelineLayout layout = VK_NULL_HANDLE; VkPipeline pipeline = VK_NULL_HANDLE; VkShaderModule module = VK_NULL_HANDLE;
    glm::ivec3 cell{0}; bool have_cell = false;
    float idle = 99.0f;                     // seconds since anything fed it
    bool live = false;                      // the grid holds moving air
    float log_t = 0.0f;
} g_sv;

int env_int(const char* k, int def) { const char* v = std::getenv(k); return v && *v ? std::atoi(v) : def; }
}  // namespace

int VulkanEngine::smoke_look() const { static const int v = env_int("VIBE_SMOKE_LOOK", 1); return g_sv.book ? v : 0; }
int VulkanEngine::smoke_air() const { static const int v = env_int("VIBE_SMOKE_AIR", 2); return g_sv.pipeline ? v : 0; }

void VulkanEngine::smoke_volume_init() {
    SmokeVol& G = g_sv;
    if (G.tried) return;
    G.tried = true;
    {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.sampler), "smoke volume sampler");
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.book_sampler), "smoke flipbook sampler");
    }
    for (int l = 0; l < kImages; ++l) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_3D; ici.format = kFormat;
        ici.extent = { uint32_t(kNX), uint32_t(kNY), uint32_t(kNZ) };
        ici.mipLevels = 1; ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &G.image[l], &G.alloc[l], nullptr), "smoke volume image");
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = G.image[l]; vci.viewType = VK_IMAGE_VIEW_TYPE_3D; vci.format = kFormat;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &G.view[l]), "smoke volume view");
    }
    // ---- the flipbook (or one clear texel when the file is not there: the binding is always valid)
    std::vector<uint8_t> px;
    uint32_t hd[5] = { 1, 1, 3, 1, 1 };
    if (FILE* f = std::fopen("assets/smoke/tyre_puff.bin", "rb")) {
        char tag[4] = {};
        if (std::fread(tag, 1, 4, f) == 4 && std::memcmp(tag, "VSFB", 4) == 0 && std::fread(hd, 4, 5, f) == 5 && hd[0] <= 4096 && hd[1] <= 4096 && hd[2] == 3) {
            px.resize(size_t(hd[0]) * hd[1] * 4 * hd[2]);
            G.book = std::fread(px.data(), 1, px.size(), f) == px.size();
        }
        std::fclose(f);
    }
    if (!G.book) { hd[0] = hd[1] = 1; hd[2] = 3; hd[3] = hd[4] = 1; px.assign(12, 0); log::warnf("[smoke] assets/smoke/tyre_puff.bin missing - tyre smoke keeps the procedural billow"); }
    {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = { hd[0], hd[1], 1 };
        ici.mipLevels = 1; ici.arrayLayers = 3; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &G.book_img, &G.book_alloc, nullptr), "smoke flipbook image");
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = G.book_img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 3 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &G.book_view), "smoke flipbook view");
        VkBuffer stage = VK_NULL_HANDLE; VmaAllocation stage_alloc = nullptr; VmaAllocationInfo info{};
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = px.size(); bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo sci{};
        sci.usage = VMA_MEMORY_USAGE_AUTO;
        sci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vk_check(vmaCreateBuffer(allocator_, &bci, &sci, &stage, &stage_alloc, &info), "smoke flipbook staging");
        std::memcpy(info.pMappedData, px.data(), px.size());
        vmaFlushAllocation(allocator_, stage_alloc, 0, VK_WHOLE_SIZE);
        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
            auto move = [&](VkImage img, VkImageLayout from, VkImageLayout to, uint32_t layers) {
                VkImageMemoryBarrier b{};
                b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                b.oldLayout = from; b.newLayout = to;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img; b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
                b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            };
            move(G.book_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 3);
            VkBufferImageCopy r{};
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 3 };
            r.imageExtent = { hd[0], hd[1], 1 };
            vkCmdCopyBufferToImage(cb, stage, G.book_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            move(G.book_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3);
            VkClearColorValue zero{};
            VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            for (int l = 0; l < kImages; ++l) {
                move(G.image[l], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 1);
                vkCmdClearColorImage(cb, G.image[l], VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
            }
        });
        vmaDestroyBuffer(allocator_, stage, stage_alloc);
    }
    // ---- the grid's passes: 0..4 the pictures to read, 5..9 the same to write, 10 what goes in
    VkDescriptorSetLayoutBinding b[11]{};
    for (uint32_t i = 0; i < 11; ++i) {
        b[i].binding = i; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        b[i].descriptorType = i < 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : (i < 10 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 11; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &G.dsl), "smoke volume set layout");
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 3; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &G.pool), "smoke volume pool");
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = sizeof(In); bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo info{};
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &G.ubo[s], &G.ubo_alloc[s], &info), "smoke volume inputs");
        G.ubo_ptr[s] = info.pMappedData;
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = G.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &G.dsl;
        vk_check(vkAllocateDescriptorSets(device_, &dai, &G.set[s]), "smoke volume set");
        VkDescriptorImageInfo ii[10]{};
        VkWriteDescriptorSet w[11]{};
        for (uint32_t i = 0; i < 10; ++i) {
            ii[i] = { i < 5 ? G.sampler : VK_NULL_HANDLE, G.view[i % 5], VK_IMAGE_LAYOUT_GENERAL };
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = G.set[s]; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = i < 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w[i].pImageInfo = &ii[i];
        }
        VkDescriptorBufferInfo bi{ G.ubo[s], 0, VK_WHOLE_SIZE };
        w[10].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[10].dstSet = G.set[s]; w[10].dstBinding = 10; w[10].descriptorCount = 1;
        w[10].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w[10].pBufferInfo = &bi;
        vkUpdateDescriptorSets(device_, 11, w, 0, nullptr);
    }
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::vec4) * 3 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &G.dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &G.layout), "smoke volume layout");
    const std::string sd = VIBE_SHADER_DIR;
    G.module = vkpipe::load_shader_module(device_, sd + "/smoke_fluid.comp.spv");
    if (G.module) {
        VkComputePipelineCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cci.stage.module = G.module; cci.stage.pName = "main";
        cci.layout = G.layout;
        vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &G.pipeline), "smoke volume pipeline");
    }
    G.ok = true;
    log::infof("[smoke] flipbook %s (%u x %u, %u x %u frames), the air grid %s (%d x %d x %d cells of %.1f m)", G.book ? "loaded" : "missing", hd[0], hd[1], hd[3], hd[4],
               G.pipeline ? "ready" : "missing", kNX, kNY, kNZ, double(kCell));
}

void VulkanEngine::smoke_volume_destroy() {
    SmokeVol& G = g_sv;
    if (G.pipeline) vkDestroyPipeline(device_, G.pipeline, nullptr);
    if (G.layout) vkDestroyPipelineLayout(device_, G.layout, nullptr);
    if (G.module) vkDestroyShaderModule(device_, G.module, nullptr);
    if (G.pool) vkDestroyDescriptorPool(device_, G.pool, nullptr);
    if (G.dsl) vkDestroyDescriptorSetLayout(device_, G.dsl, nullptr);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) if (G.ubo[s]) vmaDestroyBuffer(allocator_, G.ubo[s], G.ubo_alloc[s]);
    if (G.sampler) vkDestroySampler(device_, G.sampler, nullptr);
    if (G.book_sampler) vkDestroySampler(device_, G.book_sampler, nullptr);
    if (G.book_view) vkDestroyImageView(device_, G.book_view, nullptr);
    if (G.book_img) vmaDestroyImage(allocator_, G.book_img, G.book_alloc);
    for (int l = 0; l < kImages; ++l) {
        if (G.view[l]) vkDestroyImageView(device_, G.view[l], nullptr);
        if (G.image[l]) vmaDestroyImage(allocator_, G.image[l], G.alloc[l]);
    }
    g_sv = SmokeVol{};
}

// The particles' set: 15 the air grid, 16 the flipbook (every frame: one set per frame in flight).
void VulkanEngine::smoke_volume_bind(VkDescriptorSet set) {
    SmokeVol& G = g_sv;
    VkDescriptorImageInfo ii[2] = { { G.sampler, G.view[0], VK_IMAGE_LAYOUT_GENERAL }, { G.book_sampler, G.book_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = 15 + i; w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(device_, 2, w, 0, nullptr);
}

// Once a frame, before the particles are simulated. Returns the grid's corner (xyz) and 1 in w
// while the particles should read it.
glm::vec4 VulkanEngine::smoke_volume_update(VkCommandBuffer cmd, uint32_t slot, float dt) {
    SmokeVol& G = g_sv;
    if (!G.ok || !G.pipeline || smoke_air() == 0) return glm::vec4(0.0f);
    const Inputs& in = inputs();
    const bool fed = in.on && !in.src.empty();
    G.idle = fed ? 0.0f : G.idle + dt;
    // (nothing fed it for a while: the air has come to rest - no passes, and the particles do not read it)
    if (G.idle > 12.0f || !in.on || dt <= 0.0f) { if (G.idle > 12.0f) { G.live = false; G.have_cell = false; } return G.live ? glm::vec4(origin_world(G.cell), 1.0f) : glm::vec4(0.0f); }
    const glm::ivec3 cell = origin_cell(in.focus, in.floor_y);
    glm::ivec3 shift = G.have_cell ? cell - G.cell : glm::ivec3(0);
    if (!G.have_cell || !G.live) shift = glm::ivec3(1000);        // (a new place: what the pictures hold is not this air)
    G.cell = cell; G.have_cell = true; G.live = true;

    In u{};
    const size_t n = std::min(in.src.size(), size_t(kMaxSources));
    for (size_t i = 0; i < n; ++i) {
        u.src_pos_r[i] = glm::vec4(in.src[i].pos, std::max(in.src[i].radius, 0.1f));
        u.src_vel_heat[i] = glm::vec4(in.src[i].vel - wind_vel_, in.src[i].heat);
    }
    u.box_c = glm::vec4(in.box_c, in.box ? 1.0f : 0.0f);
    u.box_x = glm::vec4(in.box_x, in.box_half.x);
    u.box_z = glm::vec4(in.box_z, in.box_half.z);
    u.box_vel = glm::vec4(in.box_vel, in.box_half.y);
    u.par = glm::vec4(in.floor_y, 1.1f, 6.0f, 0.5f);
    u.wind = glm::vec4(wind_vel_, 0.0f);
    std::memcpy(G.ubo_ptr[slot], &u, sizeof(u));
    vmaFlushAllocation(allocator_, G.ubo_alloc[slot], 0, VK_WHOLE_SIZE);

    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask = mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    struct { glm::vec4 org, grid; glm::ivec4 shift; } pc{};
    pc.org = glm::vec4(origin_world(cell), dt);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 1, &G.set[slot], 0, nullptr);
    auto pass = [&](int mode, int psrc) {
        vkCmdPipelineBarrier2(cmd, &dep);
        pc.grid = glm::vec4(kCell, float(n), float(mode), float(psrc));
        pc.shift = glm::ivec4(shift, 0);
        vkCmdPushConstants(cmd, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, kNX / 8, kNY / 8, kNZ / 8);
    };
    pass(0, 0); pass(1, 0); pass(2, 0); pass(3, 0);
    for (int k = 0; k < kPressureSteps; ++k) pass(4, k & 1);
    pass(5, 0);
    vkCmdPipelineBarrier2(cmd, &dep);

    static const bool log_on = std::getenv("VIBE_LOG_SMOKE") != nullptr;
    if (log_on && (G.log_t += dt) >= 1.0f) {
        G.log_t = 0.0f;
        log::infof("[smoke] air grid: corner (%.1f %.1f %.1f), %zu sources, floor %.2f, body %d, %d passes a frame; look %d, air %d",
                   double(pc.org.x), double(pc.org.y), double(pc.org.z), n, double(in.floor_y), in.box ? 1 : 0, 5 + kPressureSteps, smoke_look(), smoke_air());
    }
    return glm::vec4(origin_world(cell), 1.0f);
}

}  // namespace vibe
