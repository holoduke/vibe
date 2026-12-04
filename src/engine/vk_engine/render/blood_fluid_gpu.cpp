// BLOOD AS A FLUID ON THE GROUND, the game's side (2026-12-03; the flow itself: engine/blood_fluid.h,
// tests tag [bloodfluid]; the shader: shaders/blood_fluid.frag; docs/ARCHITECTURE.md "Blood: a fluid
// on the ground").
//
//   blood_fluid_add     blood landed on a floor (npc_hits.cpp: the larger drops of a hit's spurt, every
//                       drip of a body's wound): into the grid that lies there, or - a wound's drip, a big
//                       drop - a new one. A new grid reads its floor once: what does not move in the physics
//                       (a building's floor, a slab), a road's own crown and cross fall, else the ground as
//                       drawn from close by (the world formula + its close relief) - 289 samples, bilinear
//                       to the 9216 cells.
//   blood_fluid_tick    every frame (blood_update): the grids blood moves in are stepped (the CPU: a
//                       grid is 9216 cells and only its wet box is walked - measured below), the player's
//                       shoes carry it out of a wet pool for six steps.
//   blood_fluid_upload  before the FX pass: the grids that changed go to their layer of a 96 x 96 x 12
//                       RGBA16F array texture (depth mm, floor m, stain, dry).
//   blood_fluid_draw    in the FX pass after the burn marks: a screen triangle a grid inside the scissor
//                       of the grid's box; blood_fluid.frag lays it on the floor's pixels.
//
// WHY THE FLOW RUNS ON THE CPU: it must be asked by the game (is this foot in a wet pool? what does the
// grid leave when it is given up?) and tested without a GPU; and it is small - `VIBE_LOG_BLOOD=1` says
// what it costs. The picture is the GPU's.
//
// The setting `blood_fluid` (0 off: pools as before 2026-12-03, 1: four grids, 2: twelve);
// VIBE_BLOOD_FLUID=0|1|2 wins. Hooks: VIBE_LOG_BLOOD=1 (npc_hits.cpp's line + the grids: awake, asleep,
// litres, ms a frame), VIBE_TEST_BLOOD=<frame>[,<ml>[,<metres ahead>]] (at that frame a hit's spurt and
// a wound that bleeds <ml> over 20 s on the floor <metres> ahead of the eye - default 600 ml, 4 m).
#include "engine/vk_engine/internal.h"
#include "engine/blood_fluid.h"
#include "engine/highway.h"
#include "engine/terrain.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"

#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

namespace {
constexpr uint32_t kLayers = 12;
constexpr VkDeviceSize kLayerBytes = VkDeviceSize(blood_fluid::kN) * blood_fluid::kN * 8;     // RGBA16F

struct BloodGpu {
    bool tried = false, ok = false;
    VkImage img = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE;
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE; VkPipeline pipe = VK_NULL_HANDLE;
    VkBuffer stage[kFrameOverlap] = {}; VmaAllocation stage_alloc[kFrameOverlap] = {}; void* stage_ptr[kFrameOverlap] = {};
    bool cleared = false;
    bool drawing = false;
};
BloodGpu g_bg;
blood_fluid::Store g_store;
int g_quality = 2;
// the cost, for VIBE_LOG_BLOOD
double g_ms_acc = 0.0; int g_ms_n = 0; double g_ms_init = 0.0;
// the player's shoes
float g_shoe = 0.0f, g_shoe_walk = 0.0f; int g_shoe_side = 1; glm::vec3 g_shoe_last{0.0f}; bool g_shoe_has = false;
// VIBE_TEST_BLOOD
float g_test_ml_left = 0.0f; glm::vec3 g_test_at{0.0f}; float g_test_rate = 0.0f;

struct PC { glm::mat4 inv_vp; glm::vec4 org; glm::vec4 par; };

int quality_now() {
    static const int env = [] { const char* v = std::getenv("VIBE_BLOOD_FLUID"); return v && *v ? std::clamp(std::atoi(v), 0, 2) : -1; }();
    return env >= 0 ? env : g_quality;
}

void layers_barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; b.dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
    b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, kLayers };
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}
}  // namespace

void VulkanEngine::blood_fluid_set_quality(int q) { g_quality = std::clamp(q, 0, 2); }
bool VulkanEngine::blood_fluid_on() const { return quality_now() > 0 && g_bg.ok; }
bool VulkanEngine::blood_fluid_drawing() const { return g_bg.drawing; }

void VulkanEngine::init_blood_fluid() {
    BloodGpu& G = g_bg;
    if (G.tried) return;
    G.tried = true;
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ici.extent = { uint32_t(blood_fluid::kN), uint32_t(blood_fluid::kN), 1 }; ici.mipLevels = 1; ici.arrayLayers = kLayers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &G.img, &G.alloc, nullptr), "blood fluid image");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = G.img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, kLayers };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &G.view), "blood fluid view");
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    vk_check(vkCreateSampler(device_, &si, nullptr, &G.samp), "blood fluid sampler");
    VkDescriptorSetLayoutBinding b{};
    b.binding = 0; b.descriptorCount = 1; b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 1; lci.pBindings = &b;
    vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &G.dsl), "blood fluid dsl");
    VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = 1; pci.poolSizeCount = 1; pci.pPoolSizes = &ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &G.pool), "blood fluid pool");
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = G.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &G.dsl;
    vk_check(vkAllocateDescriptorSets(device_, &dai, &G.set), "blood fluid set");
    VkDescriptorImageInfo ii{ G.samp, G.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.dstSet = G.set; w.dstBinding = 0; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    VkDescriptorSetLayout sets[2] = { scene_desc_set_layout_, G.dsl };
    VkPushConstantRange pcr{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PC) };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 2; pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &G.layout), "blood fluid layout");
    const std::string sd = VIBE_SHADER_DIR;
    VkShaderModule vm = vkpipe::load_shader_module(device_, sd + "/blood_fluid.vert.spv");
    VkShaderModule fm = vkpipe::load_shader_module(device_, sd + "/blood_fluid.frag.spv");
    if (vm && fm) {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = vm; cfg.frag = fm;
        cfg.layout = G.layout;
        cfg.color_format = scene_color_format_;
        cfg.color_attachment_count = 1;
        cfg.depth_format = depth_format_;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = false;
        cfg.depth_write = false;
        cfg.premultiplied_blend = true;
        G.pipe = vkpipe::build_graphics_pipeline(device_, cfg);
    }
    if (vm) vkDestroyShaderModule(device_, vm, nullptr);
    if (fm) vkDestroyShaderModule(device_, fm, nullptr);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = kLayerBytes * kLayers; bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo ba{};
        ba.usage = VMA_MEMORY_USAGE_AUTO;
        ba.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo info{};
        vk_check(vmaCreateBuffer(allocator_, &bci, &ba, &G.stage[s], &G.stage_alloc[s], &info), "blood fluid staging");
        G.stage_ptr[s] = info.pMappedData;
        std::memset(G.stage_ptr[s], 0, size_t(kLayerBytes * kLayers));
    }
    G.ok = G.pipe != VK_NULL_HANDLE;
    if (!G.ok) log::warnf("[blood] blood_fluid shaders missing - pools as before");
    else log::infof("[blood] fluid on the ground ready: %u grids of %d x %d cells of %.0f cm (%.1f MB)", kLayers, blood_fluid::kN, blood_fluid::kN, double(blood_fluid::kCell) * 100.0, double(kLayerBytes * kLayers) / 1048576.0);
    // A grid given up: a dried-blood decal where its stain lay (gpu_decals.cpp), so the place does not go clean at once.
    g_store.on_drop = [this](const blood_fluid::Grid& g) {
        glm::vec3 c; glm::vec2 half;
        if (!gpu_decals_on() || !g.stain_bounds(c, half)) return;
        GpuDecalSpec s;
        s.c = c; s.ax = glm::vec3(std::max(half.x, 0.05f), 0.0f, 0.0f); s.ay = glm::vec3(0.0f, 0.12f, 0.0f); s.az = glm::vec3(0.0f, 0.0f, std::max(half.y, 0.05f));
        s.look = 10; s.flags = 1u | 4u; s.ratio = 0.8f; s.seed = float(g.id) * 3.7f + g.origin.x;
        s.life = 600.0f; s.fade_in = 0.5f; s.fade_out = 120.0f;
        gpu_decal_add(s);
    };
}

void VulkanEngine::destroy_blood_fluid() {
    BloodGpu& G = g_bg;
    if (G.pipe) vkDestroyPipeline(device_, G.pipe, nullptr);
    if (G.layout) vkDestroyPipelineLayout(device_, G.layout, nullptr);
    if (G.pool) vkDestroyDescriptorPool(device_, G.pool, nullptr);
    if (G.dsl) vkDestroyDescriptorSetLayout(device_, G.dsl, nullptr);
    if (G.samp) vkDestroySampler(device_, G.samp, nullptr);
    if (G.view) vkDestroyImageView(device_, G.view, nullptr);
    if (G.img) vmaDestroyImage(allocator_, G.img, G.alloc);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) if (G.stage[s]) vmaDestroyBuffer(allocator_, G.stage[s], G.stage_alloc[s]);
    g_bg = BloodGpu{};
    g_store.grids.clear();
    g_store.on_drop = nullptr;
}

// Blood landed on a floor at `at`: `volume_m3` of it over a disc of `radius`.
// Returns false when it was not taken (off, or no pool there and `may_start` is not set: a lone drop far
// from any pool does not get a grid of its own - it stays a splat).
bool VulkanEngine::blood_fluid_add(glm::vec3 at, float volume_m3, float radius, bool may_start) {
    if (!blood_fluid_on() || !(volume_m3 > 0.0f) || !std::isfinite(at.x + at.y + at.z)) return false;
    g_store.max_grids = quality_now() >= 2 ? size_t(kLayers) : 4;
    if (blood_fluid::Grid* g = g_store.find(at.x, at.y, at.z)) { g->add(at.x, at.z, volume_m3, radius); return true; }
    if (!may_start) return false;
    // A NEW GRID: its floor. What does not move in the physics (a floor, a slab, a deck) where a ray
    // down finds it within half a metre of where the blood landed; else the ground as drawn from close
    // by (the formula at full octaves + its close relief) and the road's crown.
    const auto t0 = std::chrono::steady_clock::now();
    const bool home = globe::current().home;
    int built = 0, road = 0, n = 0;
    const float wl = rt_.water_level;
    auto floor_y = [&](float x, float z) {
        ++n;
        if (physics_) {
            const auto h = physics_->raycast_static(glm::vec3(x, at.y + 0.45f, z), glm::vec3(0.0f, -1.0f, 0.0f), 0.95f);
            if (h.hit) {
                float y = h.position.y;
                // (a road is its own smooth surface - its crown and cross fall; the ground's close relief is under it)
                if (float rd = 0.0f, rh = 0.0f, rs = 0.0f; home && highway::nearest(x, z, 8.0f, rd, rh, rs) && rd < 5.6f) { ++road; return std::max(y, rh - highway::cross_fall(rd)); }
                if (home) {
                    const float gh = world_ground_height(x, z, wl, 9);
                    if (y > gh + 0.08f) ++built;
                    else y = std::max(y, gh + std::max(0.0f, raymarch_ground_relief(x, z, gh, wl)));
                }
                return y;
            }
        }
        float y = people_ground(x, z);
        if (home) {
            if (float rd = 0.0f, rh = 0.0f, rs = 0.0f; highway::nearest(x, z, 8.0f, rd, rh, rs) && rd < 5.6f) { ++road; y = std::max(y, rh - highway::cross_fall(rd)); }
            else { const float gh = world_ground_height(x, z, wl, 9); y = std::max(y, gh + std::max(0.0f, raymarch_ground_relief(x, z, gh, wl))); }
        }
        // (a hole, a drop: no floor within reach - taken level, the blood does not fall through the grid)
        return std::abs(y - at.y) < 0.6f ? y : at.y;
    };
    blood_fluid::Grid& g = g_store.grid_for(at, floor_y, 0.5f);
    // (a built floor is sealed, a road drinks a little, earth a lot)
    g.porosity = built * 2 > n ? 0.04f : road * 2 > n ? 0.22f : 0.8f;
    g.add(at.x, at.z, volume_m3, radius);
    (void)0;
    g_ms_init = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (std::getenv("VIBE_LOG_BLOOD"))
        log::infof("[blood] a new grid (layer %u) at (%.1f, %.2f, %.1f): floor read in %.2f ms (%d samples, %d on a built floor, %d on a road), porosity %.2f; %zu grids",
                   g.id, double(at.x), double(at.y), double(at.z), g_ms_init, n, built, road, double(g.porosity), g_store.grids.size());
    return true;
}

void VulkanEngine::blood_fluid_tick(float dt) {
    blood_fluid_set_quality(rt_.blood_fluid);
    if (!g_bg.tried || dt <= 0.0f) return;
    // VIBE_TEST_BLOOD=<frame>[,<ml>[,<metres ahead>]]
    if (static const char* tb = std::getenv("VIBE_TEST_BLOOD"); tb) {
        static int at_frame = -1; static float ml = 600.0f, ahead = 4.0f;
        if (at_frame < 0) { at_frame = 0; std::sscanf(tb, "%d,%f,%f", &at_frame, &ml, &ahead); }
        if (int(frame_number_) == at_frame) {
            glm::vec3 f = player_.forward(); f.y = 0.0f;
            f = glm::length(f) > 1e-3f ? glm::normalize(f) : glm::vec3(0.0f, 0.0f, -1.0f);
            glm::vec3 p = player_.eye_position() + f * ahead;
            float gy = people_ground(p.x, p.z);
            if (physics_) { const auto h = physics_->raycast_static(glm::vec3(p.x, player_.eye_position().y, p.z), glm::vec3(0.0f, -1.0f, 0.0f), 30.0f); if (h.hit) gy = std::max(gy, h.position.y); }
            spawn_blood(glm::vec3(p.x, gy + 1.2f, p.z), f, true);
            g_test_at = glm::vec3(p.x, gy, p.z) + f * 0.4f; g_test_ml_left = ml; g_test_rate = ml / 20.0f;
            log::infof("[blood] test: a hit 1.2 m over (%.1f, %.2f, %.1f), and a wound of %.0f ml", double(p.x), double(gy), double(p.z), double(ml));
        }
        if (g_test_ml_left > 0.0f) {
            // (as a wound's drips come: fast at first)
            const float out = std::min(g_test_ml_left, g_test_rate * 2.0f * (g_test_ml_left / std::max(ml, 1.0f)) * dt + 0.02f * dt);
            g_test_ml_left -= out;
            blood_fluid_add(g_test_at, out * 1.0e-6f, 0.03f, true);
        }
    }
    if (!blood_fluid_on()) return;
    const auto t0 = std::chrono::steady_clock::now();
    const int awake = g_store.step(std::min(dt, 0.1f));
    g_ms_acc += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++g_ms_n;

    // THE PLAYER'S SHOES: through a wet pool they pick blood up and print it for the next steps (a
    // dried-blood decal a step, fainter each time - gpu_decals.cpp), left and right in turn.
    if (!body_seated_ && gpu_decals_on()) {
        const glm::vec3 feet = player_.position;
        if (!g_shoe_has) { g_shoe_has = true; g_shoe_last = feet; }
        const glm::vec3 d(feet.x - g_shoe_last.x, 0.0f, feet.z - g_shoe_last.z);
        const float moved = glm::length(d);
        if (moved > 3.0f) g_shoe_last = feet;           // (put somewhere else)
        else if (moved > 0.02f) {
            if (blood_fluid::Grid* g = g_store.find(feet.x, feet.y, feet.z, 0.0f))
                if (g->depth_at(feet.x, feet.z) > 0.0004f && g->dry[size_t(blood_fluid::Grid::at(std::clamp(int((feet.x - g->origin.x) / blood_fluid::kCell), 0, blood_fluid::kN - 1), std::clamp(int((feet.z - g->origin.z) / blood_fluid::kCell), 0, blood_fluid::kN - 1)))] < 0.6f) g_shoe = 1.0f;
            g_shoe_walk += moved;
            g_shoe_last = feet;
            if (g_shoe > 0.05f && g_shoe_walk > 0.72f) {
                g_shoe_walk = 0.0f; g_shoe_side = -g_shoe_side;
                const glm::vec3 fw = d / moved, side(-fw.z, 0.0f, fw.x);
                GpuDecalSpec s;
                s.c = glm::vec3(feet.x, feet.y + 0.02f, feet.z) + side * (0.11f * float(g_shoe_side));
                s.ax = fw * 0.14f; s.ay = glm::vec3(0.0f, 0.10f, 0.0f); s.az = side * 0.055f;
                s.look = 10; s.flags = 1u | 4u; s.ratio = 0.8f; s.seed = feet.x * 7.0f + feet.z;
                s.strength = g_shoe; s.life = 300.0f; s.fade_in = 0.05f; s.fade_out = 60.0f;
                gpu_decal_add(s);
                g_shoe -= 1.0f / 6.0f;
            }
        }
    }
    if (static const bool lg = std::getenv("VIBE_LOG_BLOOD") != nullptr; lg && frame_number_ % 120 == 0 && !g_store.grids.empty()) {
        int asleep = 0; double litres = 0.0, soaked = 0.0;
        for (const auto& g : g_store.grids) { asleep += g.asleep ? 1 : 0; litres += g.volume() * 1000.0; soaked += (g.soaked + g.dried + g.lost) * 1000.0; }
        log::infof("[blood] fluid: %zu grids (%d stepped this frame, %d asleep), %.3f l lying, %.3f l soaked / dried / over an edge; the flow %.3f ms a frame on the CPU (the last new grid's floor: %.2f ms)",
                   g_store.grids.size(), awake, asleep, litres, soaked, g_ms_acc / std::max(g_ms_n, 1), g_ms_init);
        g_ms_acc = 0.0; g_ms_n = 0;
    }
}

// Before the FX pass (frame.cpp, with the particles' update): the grids that changed, to their layers.
void VulkanEngine::blood_fluid_upload(VkCommandBuffer cmd) {
    BloodGpu& G = g_bg;
    G.drawing = false;
    if (quality_now() <= 0) return;
    if (!G.tried) init_blood_fluid();
    if (!G.ok) return;
    const uint32_t slot = uint32_t(frame_number_ % kFrameOverlap);
    std::vector<VkBufferImageCopy> regions;
    if (!G.cleared) {
        // (once: every layer empty)
        for (uint32_t l = 0; l < kLayers; ++l) {
            VkBufferImageCopy r{};
            r.bufferOffset = 0;
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1 };
            r.imageExtent = { uint32_t(blood_fluid::kN), uint32_t(blood_fluid::kN), 1 };
            regions.push_back(r);
        }
    } else {
        for (blood_fluid::Grid& g : g_store.grids) {
            if (!g.dirty || g.id >= kLayers || g.h.empty()) continue;
            g.dirty = false;
            uint16_t* out = static_cast<uint16_t*>(G.stage_ptr[slot]) + size_t(g.id) * size_t(blood_fluid::kN) * blood_fluid::kN * 4;
            const size_t cells = size_t(blood_fluid::kN) * blood_fluid::kN;
            for (size_t i = 0; i < cells; ++i) {
                out[4 * i + 0] = glm::packHalf1x16(g.h[i] * 1000.0f);
                out[4 * i + 1] = glm::packHalf1x16(g.floor[i]);
                out[4 * i + 2] = glm::packHalf1x16(g.stain[i]);
                out[4 * i + 3] = glm::packHalf1x16(g.dry[i]);
            }
            VkBufferImageCopy r{};
            r.bufferOffset = VkDeviceSize(g.id) * kLayerBytes;
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, g.id, 1 };
            r.imageExtent = { uint32_t(blood_fluid::kN), uint32_t(blood_fluid::kN), 1 };
            regions.push_back(r);
        }
    }
    if (!regions.empty()) {
        if (G.cleared) vmaFlushAllocation(allocator_, G.stage_alloc[slot], 0, VK_WHOLE_SIZE);
        layers_barrier(cmd, G.img, G.cleared ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(cmd, G.stage[slot], G.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(regions.size()), regions.data());
        layers_barrier(cmd, G.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!G.cleared) {
            G.cleared = true;
            for (blood_fluid::Grid& g : g_store.grids) g.dirty = true;
            // (the staging buffers were zero for the clear; from now on they hold the grids)
        }
    }
    G.drawing = !g_store.grids.empty();
}

// In the FX pass, after the burn marks: each grid near the eye, inside the scissor of its box.
void VulkanEngine::blood_fluid_draw(VkCommandBuffer cmd) {
    BloodGpu& G = g_bg;
    if (!G.drawing || !G.ok) return;
    const FrameView& fv = current_frame_view_;
    bool bound = false;
    const float W = float(render_extent_.width), H = float(render_extent_.height);
    for (const blood_fluid::Grid& g : g_store.grids) {
        if (g.x1 < g.x0 || g.id >= kLayers) continue;
        const float S = blood_fluid::kSize;
        const glm::vec3 mid = g.origin + glm::vec3(0.5f * S, 0.0f, 0.5f * S);
        const float dist = glm::distance(mid, fv.eye_pos);
        if (dist > 140.0f) continue;
        // the wet box's corners on the screen
        float lo_y = 1e9f, hi_y = -1e9f;
        for (int z = g.z0; z <= g.z1; z += std::max(1, (g.z1 - g.z0) / 6)) for (int x = g.x0; x <= g.x1; x += std::max(1, (g.x1 - g.x0) / 6)) { const float f = g.floor[size_t(blood_fluid::Grid::at(x, z))]; lo_y = std::min(lo_y, f); hi_y = std::max(hi_y, f); }
        const glm::vec3 bmin = g.origin + glm::vec3(float(g.x0) * blood_fluid::kCell - 0.06f, lo_y - 0.15f, float(g.z0) * blood_fluid::kCell - 0.06f);
        const glm::vec3 bmax = g.origin + glm::vec3(float(g.x1 + 1) * blood_fluid::kCell + 0.06f, hi_y + 0.15f, float(g.z1 + 1) * blood_fluid::kCell + 0.06f);
        float sx0 = 1e9f, sy0 = 1e9f, sx1 = -1e9f, sy1 = -1e9f; bool behind = false, any = false;
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 c((i & 1) ? bmax.x : bmin.x, (i & 2) ? bmax.y : bmin.y, (i & 4) ? bmax.z : bmin.z);
            const glm::vec4 cp = fv.vp * glm::vec4(c, 1.0f);
            if (cp.w < 0.05f) { behind = true; continue; }
            any = true;
            const float px = (cp.x / cp.w * 0.5f + 0.5f) * W, py = (cp.y / cp.w * 0.5f + 0.5f) * H;
            sx0 = std::min(sx0, px); sx1 = std::max(sx1, px); sy0 = std::min(sy0, py); sy1 = std::max(sy1, py);
        }
        if (!any) continue;                                  // (all of it behind the eye)
        if (behind) { sx0 = 0.0f; sy0 = 0.0f; sx1 = W; sy1 = H; }
        sx0 = std::clamp(std::floor(sx0) - 1.0f, 0.0f, W); sx1 = std::clamp(std::ceil(sx1) + 1.0f, 0.0f, W);
        sy0 = std::clamp(std::floor(sy0) - 1.0f, 0.0f, H); sy1 = std::clamp(std::ceil(sy1) + 1.0f, 0.0f, H);
        if (sx1 <= sx0 || sy1 <= sy0) continue;
        if (!bound) {
            bound = true;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.pipe);
            VkDescriptorSet sets[2] = { scene_desc_set_, G.set };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.layout, 0, 2, sets, 0, nullptr);
        }
        VkRect2D sc{ { int32_t(sx0), int32_t(sy0) }, { uint32_t(sx1 - sx0), uint32_t(sy1 - sy0) } };
        vkCmdSetScissor(cmd, 0, 1, &sc);
        PC pc{};
        pc.inv_vp = fv.inv_vp;
        pc.org = glm::vec4(g.origin, S);
        pc.par = glm::vec4(float(g.id), float(blood_fluid::kN), 1.0f - glm::smoothstep(110.0f, 140.0f, dist), 0.0f);
        vkCmdPushConstants(cmd, G.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    if (bound) {
        VkRect2D sc{ { 0, 0 }, render_extent_ };
        vkCmdSetScissor(cmd, 0, 1, &sc);
        // (the caller binds its own pipeline and the scene set again for what it draws next)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
    }
}

}  // namespace vibe
