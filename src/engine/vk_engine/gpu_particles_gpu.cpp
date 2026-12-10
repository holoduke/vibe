// GPU particles: the pool, the passes, the draw (docs/ARCHITECTURE.md "GPU particles"; the CPU's
// emitters are engine/gpu_particles.h; the passes shaders/gpu_particles.comp; the draw
// gpu_particles.vert / .frag).
//
//   * a pool of 131 072 particles (64 B), a dead list (the free slots) and two live lists that swap
//     every frame: the simulation reads one and appends the survivors to the other, so no particle is
//     ever looked at once dead and nothing is compacted on the CPU;
//   * once a frame, after the lit picture and before the FX pass (it collides with this frame's
//     depth): frame start -> emit (the frame's bursts from the CPU, a host buffer) -> simulate
//     (indirect, from the live count) -> the depth bins' offsets -> scatter into far-to-near order;
//   * drawn in the FX pass (render_fx) after the ribbons, indirect: 6 vertices a particle in view,
//     premultiplied alpha, lit and fogged from the froxel volume (fx_fog.glsl), soft against the scene.
//   * the compute set gets the scene depth (as SHADER_READ_ONLY) and the home height map (scene 17) and wind field (scene 45), written
//     every frame (they are rewritten on a resize / a bake): one set per frame in flight.
//
// After the reference game's GPU particles (notes outside the repo, dev/cd-shaders/particles/REPORT.md).
// Hooks: VIBE_NO_GPU_PARTICLES=1, VIBE_LOG_PARTICLES=1, VIBE_TEST_PARTICLES=<dust a second>[,<fire size>]
// (a fire and a dust stream on the ground 14 m in front of the camera, for pictures and timings),
// VIBE_NO_PARTICLE_COLLIDE=1 (no collisions).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/gpu_particles.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/smoke_volume.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "engine/globe.h"
#include "engine/log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

namespace {
gpup::GpuState g_gp;

bool env_on(const char* k) { const char* v = std::getenv(k); return v && *v && *v != '0'; }

void make_buf(VmaAllocator al, gpup::GpuState::Buf& b, VkDeviceSize size, VkBufferUsageFlags usage, int host, const char* name) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = host ? VMA_MEMORY_USAGE_AUTO : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host == 1) aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    if (host == 2) aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    vk_check(vmaCreateBuffer(al, &bci, &aci, &b.buf, &b.alloc, &info), name);
    b.ptr = host ? info.pMappedData : nullptr;
}
void free_buf(VmaAllocator al, gpup::GpuState::Buf& b) { if (b.buf) vmaDestroyBuffer(al, b.buf, b.alloc); b = gpup::GpuState::Buf{}; }

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src, VkPipelineStageFlags2 dst) {
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask = src;
    mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    mb.dstStageMask = dst;
    mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
}
constexpr VkPipelineStageFlags2 kComp = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
}  // namespace

void VulkanEngine::init_gpu_particles() {
    using namespace gpup;
    GpuState& G = g_gp;
    const VkBufferUsageFlags ssbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    make_buf(allocator_, G.parts,    VkDeviceSize(kPoolSize) * 64, ssbo, 0, "gpu particles");
    make_buf(allocator_, G.dead,     VkDeviceSize(kPoolSize) * 4, ssbo, 0, "gpu particles dead");
    make_buf(allocator_, G.alive[0], VkDeviceSize(kPoolSize) * 4, ssbo, 0, "gpu particles alive 0");
    make_buf(allocator_, G.alive[1], VkDeviceSize(kPoolSize) * 4, ssbo, 0, "gpu particles alive 1");
    make_buf(allocator_, G.vis,      VkDeviceSize(kPoolSize) * 8, ssbo, 0, "gpu particles in view");
    make_buf(allocator_, G.sorted,   VkDeviceSize(kPoolSize) * 4, ssbo, 0, "gpu particles sorted");
    make_buf(allocator_, G.counters, kCounters * 4, ssbo | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, "gpu particles counters");
    make_buf(allocator_, G.bins,     kBins * 4 * 4, ssbo, 0, "gpu particles bins");
    make_buf(allocator_, G.params,   sizeof(GpuParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, "gpu particles params");
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        make_buf(allocator_, G.req[s], VkDeviceSize(kMaxRequests) * sizeof(GpuRequest), ssbo, 1, "gpu particles requests");
        make_buf(allocator_, G.readback[s], kCounters * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 2, "gpu particles read-back");
        std::memset(G.readback[s].ptr, 0, kCounters * 4);
    }
    // The set: 0 the scene block, 1 the parameters, 2..9 the pool and its lists, 10 the requests,
    // 11 the scene's depth, 12 the home tile's heights, 13 the wind field (11..13 written each frame),
    // 14 the half-resolution particles' picture (written each frame it is drawn), 15 the air grid behind
    // a smoking car and 16 the tyre smoke's flipbook (smoke_volume.cpp, written each frame).
    smoke_volume_init();
    VkDescriptorSetLayoutBinding b[17]{};
    for (uint32_t i = 0; i < 17; ++i) {
        b[i].binding = i; b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        b[i].descriptorType = i <= 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i <= 10 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 17; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &G.dsl), "gpu particles dsl");
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 9 * kFrameOverlap },
                                   { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6 * kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 3; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &G.pool), "gpu particles pool");
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = G.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &G.dsl;
        vk_check(vkAllocateDescriptorSets(device_, &dai, &G.set[s]), "gpu particles set");
        VkDescriptorBufferInfo bi[11] = {
            { scene_ubo_buffer_, 0, VK_WHOLE_SIZE }, { G.params.buf, 0, VK_WHOLE_SIZE },
            { G.parts.buf, 0, VK_WHOLE_SIZE }, { G.dead.buf, 0, VK_WHOLE_SIZE }, { G.alive[0].buf, 0, VK_WHOLE_SIZE }, { G.alive[1].buf, 0, VK_WHOLE_SIZE },
            { G.vis.buf, 0, VK_WHOLE_SIZE }, { G.sorted.buf, 0, VK_WHOLE_SIZE }, { G.counters.buf, 0, VK_WHOLE_SIZE }, { G.bins.buf, 0, VK_WHOLE_SIZE },
            { G.req[s].buf, 0, VK_WHOLE_SIZE } };
        VkWriteDescriptorSet w[11]{};
        for (uint32_t i = 0; i < 11; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = G.set[s]; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = i <= 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(device_, 11, w, 0, nullptr);
    }
    {
        VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::ivec4) };
        VkPipelineLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pli.setLayoutCount = 1; pli.pSetLayouts = &G.dsl;
        pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
        vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &G.comp_layout), "gpu particles compute layout");
        VkDescriptorSetLayout sets[2] = { scene_desc_set_layout_, G.dsl };
        VkPushConstantRange dpc{ VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(glm::ivec4) };
        VkPipelineLayoutCreateInfo pld{};
        pld.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pld.setLayoutCount = 2; pld.pSetLayouts = sets;
        pld.pushConstantRangeCount = 1; pld.pPushConstantRanges = &dpc;
        vk_check(vkCreatePipelineLayout(device_, &pld, nullptr, &G.draw_layout), "gpu particles draw layout");
    }
    const std::string sd = VIBE_SHADER_DIR;
    if (VkShaderModule m = vkpipe::load_shader_module(device_, sd + "/gpu_particles.comp.spv")) {
        VkComputePipelineCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.stage.module = m; cci.stage.pName = "main";
        cci.layout = G.comp_layout;
        vk_check(vkCreateComputePipelines(device_, pipeline_cache_, 1, &cci, nullptr, &G.comp), "gpu particles compute");
        vkDestroyShaderModule(device_, m, nullptr);
    }
    VkShaderModule vm = vkpipe::load_shader_module(device_, sd + "/gpu_particles.vert.spv");
    VkShaderModule fm = vkpipe::load_shader_module(device_, sd + "/gpu_particles.frag.spv");
    if (vm && fm) {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = vm; cfg.frag = fm;
        cfg.layout = G.draw_layout;
        cfg.color_format = scene_color_format_;
        cfg.color_attachment_count = 1;
        cfg.depth_format = depth_format_;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = true;
        cfg.depth_write = false;
        cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
        cfg.premultiplied_blend = true;
        G.draw = vkpipe::build_graphics_pipeline(device_, cfg);
        // the big puffs at half resolution: their own picture, no depth attachment (the shader tests the depth)
        cfg.color_format = VK_FORMAT_R16G16B16A16_SFLOAT;
        cfg.depth_format = VK_FORMAT_UNDEFINED;
        cfg.depth_test = false;
        G.draw_half = vkpipe::build_graphics_pipeline(device_, cfg);
    }
    if (vm) vkDestroyShaderModule(device_, vm, nullptr);
    if (fm) vkDestroyShaderModule(device_, fm, nullptr);
    {
        VkShaderModule uv = vkpipe::load_shader_module(device_, sd + "/gpu_particles_full.vert.spv");
        VkShaderModule uf = vkpipe::load_shader_module(device_, sd + "/gpu_particles_up.frag.spv");
        if (uv && uf) {
            vkpipe::GraphicsPipelineConfig cfg{};
            cfg.vert = uv; cfg.frag = uf;
            cfg.layout = G.draw_layout;
            cfg.color_format = scene_color_format_;
            cfg.color_attachment_count = 1;
            cfg.depth_format = depth_format_;
            cfg.cull = VK_CULL_MODE_NONE;
            cfg.depth_test = false;
            cfg.depth_write = false;
            cfg.premultiplied_blend = true;
            G.up = vkpipe::build_graphics_pipeline(device_, cfg);
        }
        if (uv) vkDestroyShaderModule(device_, uv, nullptr);
        if (uf) vkDestroyShaderModule(device_, uf, nullptr);
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = 0.0f;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.samp), "gpu particles sampler");
    }
    G.ok = G.comp != VK_NULL_HANDLE && G.draw != VK_NULL_HANDLE;
    gpup::set_ready(G.ok);
    if (!G.ok) log::warnf("[particles] gpu_particles shaders missing - no GPU particles (the effects keep their CPU paths)");
    else log::infof("[particles] GPU particles ready: a pool of %u (%.1f MB), %u bursts and %u new particles a frame at most%s",
                    kPoolSize, double(kPoolSize) * 64.0 / 1048576.0, kMaxRequests, kMaxEmit,
                    env_on("VIBE_NO_GPU_PARTICLES") ? " - switched off (VIBE_NO_GPU_PARTICLES)" : "");
}

void VulkanEngine::destroy_gpu_particles() {
    using namespace gpup;
    GpuState& G = g_gp;
    gpup::set_ready(false);
    smoke_volume_destroy();
    if (G.comp) vkDestroyPipeline(device_, G.comp, nullptr);
    if (G.draw) vkDestroyPipeline(device_, G.draw, nullptr);
    if (G.draw_half) vkDestroyPipeline(device_, G.draw_half, nullptr);
    if (G.up) vkDestroyPipeline(device_, G.up, nullptr);
    if (G.samp) vkDestroySampler(device_, G.samp, nullptr);
    if (G.half_img) G.grave.push_back({ G.half_img, G.half_alloc, G.half_view, 0 });
    for (const GpuState::Grave& g : G.grave) { vkDestroyImageView(device_, g.view, nullptr); vmaDestroyImage(allocator_, g.img, g.alloc); }
    if (G.comp_layout) vkDestroyPipelineLayout(device_, G.comp_layout, nullptr);
    if (G.draw_layout) vkDestroyPipelineLayout(device_, G.draw_layout, nullptr);
    if (G.pool) vkDestroyDescriptorPool(device_, G.pool, nullptr);
    if (G.dsl) vkDestroyDescriptorSetLayout(device_, G.dsl, nullptr);
    for (GpuState::Buf* b : { &G.parts, &G.dead, &G.alive[0], &G.alive[1], &G.vis, &G.sorted, &G.counters, &G.bins, &G.params }) free_buf(allocator_, *b);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) { free_buf(allocator_, G.req[s]); free_buf(allocator_, G.readback[s]); }
    g_gp = GpuState{};
}

bool VulkanEngine::gpu_particles_drawing() const { return g_gp.drawing; }

VkDescriptorImageInfo wind_fluid_plants_image();      // (wind_fluid.cpp: what scene binding 45 holds)

// Once a frame, after the lit picture and before render_fx (the depth buffer is this frame's and
// still in SHADER_READ_ONLY).
void VulkanEngine::gpu_particles_update(VkCommandBuffer cmd) {
    using namespace gpup;
    GpuState& G = g_gp;
    G.drawing = false;
    if (!G.ok || !gpup::on()) { gpup::clear_queue(); return; }
    static const bool log_on = env_on("VIBE_LOG_PARTICLES"), no_coll = env_on("VIBE_NO_PARTICLE_COLLIDE");
    // VIBE_SMOKE_DRAW_HIDDEN=1: tyre-smoke particles hidden inside the smoke volume are listed and rasterised as
    // before 2026-12-04 (every pixel of them discarded) - for an A/B of the `particles` mark.
    static const bool draw_hidden = env_on("VIBE_SMOKE_DRAW_HIDDEN");
    const uint32_t slot = uint32_t(frame_number_ % kFrameOverlap);
    const FrameView& fv = current_frame_view_;
    const float dt = G.last_time < 0.0f ? 0.0f : std::clamp(anim_time_ - G.last_time, 0.0f, 0.1f);
    G.last_time = anim_time_;

    // ---- the counters two frames old (this slot's last copy): VIBE_LOG_PARTICLES
    if (log_on && G.rb_frame[slot] != 0) {
        vmaInvalidateAllocation(allocator_, G.readback[slot].alloc, 0, VK_WHOLE_SIZE);
        const uint32_t* c = static_cast<const uint32_t*>(G.readback[slot].ptr);
        G.emitted_s += c[16];
        if ((G.log_t -= dt) <= 0.0f) {
            G.log_t = 1.0f;
            const uint32_t live = c[1 + G.rb_list[slot]];
            log::infof("[particles] live %u of %u (free %u), in view %u, emitted %u in the last second (this frame %u), pool empty %u, collisions %u, died %u; fires %zu; bursts queued since start %llu (%llu particles, %llu dropped)",
                       live, kPoolSize, c[0], c[3], G.emitted_s, c[16], c[17], c[18], c[19], gpup::fire_count(),
                       (unsigned long long)gpup::stats().bursts, (unsigned long long)gpup::stats().particles, (unsigned long long)gpup::stats().dropped);
            G.emitted_s = 0;
        }
    }

    // ---- VIBE_TEST_PARTICLES=<dust a second>[,<fire size>]: a fire and a dust stream on the ground ahead
    {
        static float rate = -1.0f, fire = 1.5f;
        static bool parsed = false, fired = false;
        if (!parsed) { parsed = true; if (const char* e = std::getenv("VIBE_TEST_PARTICLES")) std::sscanf(e, "%f,%f", &rate, &fire); }
        if (rate >= 0.0f && dt > 0.0f) {
            glm::vec3 fw = -glm::vec3(fv.inv_view[2]); fw.y = 0.0f;
            fw = glm::length(fw) > 1e-3f ? glm::normalize(fw) : glm::vec3(0.0f, 0.0f, -1.0f);
            const glm::vec3 side(-fw.z, 0.0f, fw.x);
            // (what stands there: the physics' surfaces - a courtyard's paving, a road - else the ground's formula)
            auto ground_at = [&](glm::vec3 p) {
                float y = world_ground_height(p.x, p.z, rt_.water_level, 9);
                if (physics_) { auto rh = physics_->raycast(glm::vec3(p.x, fv.eye_pos.y + 25.0f, p.z), glm::vec3(0.0f, -1.0f, 0.0f), 80.0f); if (rh.hit) y = std::max(y, rh.position.y); }
                return y;
            };
            glm::vec3 at = fv.eye_pos + fw * 14.0f;
            at.y = ground_at(at);
            if (!fired && fire > 0.0f) { fired = true; gpup::add_fire(at, fire, 1.0e6f, at.y); }
            if (const uint32_t n = gpup::take_rate(G.test_acc, rate, dt)) {
                gpup::Burst b; b.kind = gpup::Dust; b.count = n;
                glm::vec3 d = fv.eye_pos + fw * 9.0f + side * 4.0f;
                d.y = ground_at(d);
                b.pos = d + glm::vec3(0.0f, 0.2f, 0.0f); b.pos_jit = glm::vec3(0.5f, 0.1f, 0.5f);
                b.vel = side * -3.0f + glm::vec3(0.0f, 1.5f, 0.0f); b.vel_jit = 1.5f;
                b.size = 0.35f; b.life = 3.0f; b.color = glm::vec3(0.52f, 0.44f, 0.34f); b.opacity = 0.35f; b.floor_y = d.y;
                gpup::emit(b);
            }
        }
    }
    gpup::tick_fires(dt);

    // ---- this frame's requests
    const uint32_t total = gpup::pack(G.reqs, kMaxEmit, kMaxRequests, uint32_t(frame_number_));
    if (!G.reqs.empty()) {
        std::memcpy(G.req[slot].ptr, G.reqs.data(), G.reqs.size() * sizeof(GpuRequest));
        vmaFlushAllocation(allocator_, G.req[slot].alloc, 0, G.reqs.size() * sizeof(GpuRequest));
    }
    for (const GpuRequest& r : G.reqs)
        if (r.meta.z == Smoke || r.meta.z == Dust || r.meta.z == Exhaust || r.meta.z == TyreSmoke) { G.puff_t = anim_time_; break; }
    // ---- big puffs at half resolution (VIBE_NO_PARTICLE_HALF=1: all at full): while any puff may live -
    //      45 s after the last smoke, dust or exhaust burst. Its picture follows the render size.
    static const bool no_half = env_on("VIBE_NO_PARTICLE_HALF");
    const bool want_half = G.draw_half && G.up && !no_half && anim_time_ - G.puff_t < 45.0f;
    for (size_t i = 0; i < G.grave.size();)
        if (G.grave[i].frame + kFrameOverlap + 1 <= frame_number_) {
            vkDestroyImageView(device_, G.grave[i].view, nullptr); vmaDestroyImage(allocator_, G.grave[i].img, G.grave[i].alloc);
            G.grave[i] = G.grave.back(); G.grave.pop_back();
        } else ++i;
    const VkExtent2D hx{ (render_extent_.width + 1) / 2, (render_extent_.height + 1) / 2 };
    if (want_half && (G.half_ext.width != hx.width || G.half_ext.height != hx.height || !G.half_img)) {
        if (G.half_img) G.grave.push_back({ G.half_img, G.half_alloc, G.half_view, frame_number_ });
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ici.extent = { hx.width, hx.height, 1 }; ici.mipLevels = 1; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &G.half_img, &G.half_alloc, nullptr), "gpu particles half picture");
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = G.half_img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &G.half_view), "gpu particles half view");
        G.half_ext = hx;
    }
    if (want_half) {
        VkDescriptorImageInfo ii{ G.samp, G.half_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.dstSet = G.set[slot]; w.dstBinding = 14; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    // ---- the scene's pictures this frame: depth, the home tile's heights (17), the wind field (45).
    //      The depth is written here, not copied from scene binding 29: that one says DEPTH_READ_ONLY (the
    //      FX pass, depth bound as attachment too), while these dispatches run with the depth in
    //      SHADER_READ_ONLY (render_fx moves it on afterwards) - the layout must be the one at use.
    {
        VkDescriptorImageInfo di{ depth_copy_sampler_, depth_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.dstSet = G.set[slot]; w.dstBinding = 11; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &di;
        if (depth_view_ && depth_copy_sampler_) vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
        // (written, not copied from the scene set: that set's layout and pool are update-after-bind and this
        //  one's are not - a copy between them breaks VkCopyDescriptorSet-srcSet-01918 / 01920)
        VkDescriptorImageInfo hi{ terrain_height_full_sampler_, terrain_height_full_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w.dstBinding = 12; w.pImageInfo = &hi;
        if (hi.imageView) vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
        VkDescriptorImageInfo wi = wind_fluid_plants_image();
        w.dstBinding = 13; w.pImageInfo = &wi;
        if (wi.imageView) vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    // ---- the air behind a smoking car (its passes run here, before the particles'), and the flipbook
    const glm::vec4 sair = smoke_volume_update(cmd, slot, dt);
    smoke_volume_bind(G.set[slot]);
    // ---- the parameters
    GpuParams P{};
    P.vp = fv.vp;
    {
        const glm::mat4& m = fv.vp;
        auto row = [&](int i) { return glm::vec4(m[0][i], m[1][i], m[2][i], m[3][i]); };
        const glm::vec4 pl[4] = { row(3) + row(0), row(3) - row(0), row(3) + row(1), row(3) - row(1) };
        for (int i = 0; i < 4; ++i) P.planes[i] = pl[i] / std::max(glm::length(glm::vec3(pl[i])), 1e-6f);
    }
    const glm::vec3 fwd = -glm::normalize(glm::vec3(fv.inv_view[2]));
    P.planes[4] = glm::vec4(fwd, -glm::dot(fwd, fv.eye_pos));
    P.cam = glm::vec4(fv.eye_pos, dt);
    P.fwd = glm::vec4(fwd, std::fmod(anim_time_, 1000.0f));
    const float px_ang = 2.0f / (std::max(std::abs(fv.proj[1][1]), 1e-3f) * float(std::max(render_extent_.height, 1u)));
    P.right = glm::vec4(glm::normalize(glm::vec3(fv.inv_view[0])), px_ang);
    P.up = glm::vec4(glm::normalize(glm::vec3(fv.inv_view[1])), 1.0f);
    P.wind = glm::vec4(wind_vel_, 1.0f);
    const bool hmap = globe::current().home && terrain_height_full_view_ != VK_NULL_HANDLE;
    P.misc = glm::vec4(float(G.reqs.size()), float(total), float(kPoolSize), hmap ? 1.0f : 0.0f);
    P.screen = glm::vec4(float(render_extent_.width), float(render_extent_.height), 1.0f / float(std::max(render_extent_.width, 1u)), 1.0f / float(std::max(render_extent_.height, 1u)));
    P.lp = glm::vec4(fv.proj[3][2], fv.proj[2][2], no_coll ? 0.0f : 1.0f, float(frame_number_ & 0xFFFF));
    P.opt = glm::vec4(want_half ? 1.0f : 0.0f, 20.0f, 0.0f, 0.0f);       // (half resolution from 20 render pixels of radius)

    {   // the air round the smoke: vortons and small lamps (engine/gpu_particles.h; car_smoke.cpp sets them)
        const auto& vs = gpup::vortons();
        const auto& ls = gpup::smoke_lamps();
        for (size_t i = 0; i < vs.size() && i < 64; ++i) P.vort[i] = vs[i];
        for (size_t i = 0; i < ls.size() && i < 8; ++i) P.lamp[i] = ls[i];
        P.field = glm::vec4(float(std::min(vs.size() / 2, size_t(32))), float(std::min(ls.size() / 2, size_t(4))), float(gpup::smoke_quality()), 0.0f);
        if (smoke_air() == 1) P.field.x = 0.0f;                  // (VIBE_SMOKE_AIR=1: the grid alone)
        P.fluid = glm::vec4(glm::vec3(sair), sair.w > 0.5f && smoke_air() >= 1 ? 1.0f : 0.0f);
        P.fluid2 = glm::vec4(smoke_look() >= 1 ? 1.0f : 0.0f, smoke_volume_drawing() ? 1.0f : 0.0f, draw_hidden ? 0.0f : 1.0f, 0.0f);
        P.fluid3 = smokevol::outer_corner();
    }

    // ---- the passes
    barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | kComp);
    vkCmdUpdateBuffer(cmd, G.params.buf, 0, sizeof(P), &P);
    barrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, kComp);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, G.comp);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, G.comp_layout, 0, 1, &G.set[slot], 0, nullptr);
    auto run = [&](int mode, uint32_t groups) {
        const glm::ivec4 pc(mode, int(G.cur), int(total), int(G.reqs.size()));
        vkCmdPushConstants(cmd, G.comp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, groups, 1, 1);
        barrier(cmd, kComp, kComp);
    };
    auto run_indirect = [&](int mode, VkDeviceSize off) {
        const glm::ivec4 pc(mode, int(G.cur), int(total), int(G.reqs.size()));
        vkCmdPushConstants(cmd, G.comp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatchIndirect(cmd, G.counters.buf, off);
        barrier(cmd, kComp, kComp);
    };
    if (!G.inited) { run(0, kPoolSize / 64); G.inited = true; G.cur = 0; }
    run(2, 2 * kBins / 64);                             // frame start
    if (total > 0) run(1, (total + 63) / 64);           // emit
    run(7, 1);                                          // the simulation's dispatch
    run_indirect(3, 16);                                // simulate
    run(4, 1);                                          // the bins' offsets, the draw's arguments
    run_indirect(5, 32);                                // scatter into depth order
    G.cur = 1 - G.cur;
    if (log_on) {
        VkBufferCopy bc{ 0, 0, kCounters * 4 };
        vkCmdCopyBuffer(cmd, G.counters.buf, G.readback[slot].buf, 1, &bc);
        G.rb_frame[slot] = frame_number_ + 1;
        G.rb_list[slot] = G.cur;
    }
    barrier(cmd, kComp, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT);
    G.drawing = true;
    // the big puffs into their half-resolution picture (cleared to nothing: premultiplied, coverage 0)
    G.half_drawn = false;
    if (want_half && G.half_img) {
        vkinit::transition_image(cmd, G.half_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        // (the fragment shader reads the depth through scene binding 29, which says DEPTH_READ_ONLY - the layout of
        //  the FX pass, where the full-resolution particles are drawn with the same shader; it is in that layout
        //  for this pass too, and back to SHADER_READ_ONLY after, where render_fx expects it)
        vkinit::transition_image_aspect(cmd, depth_image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
        VkRenderingAttachmentInfo ca{};
        ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        ca.imageView = G.half_view;
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ca.clearValue.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = { { 0, 0 }, G.half_ext };
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1; ri.pColorAttachments = &ca;
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vpt{ 0.0f, 0.0f, float(G.half_ext.width), float(G.half_ext.height), 0.0f, 1.0f };
        VkRect2D sc{ { 0, 0 }, G.half_ext };
        vkCmdSetViewport(cmd, 0, 1, &vpt);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.draw_half);
        VkDescriptorSet sets[2] = { scene_desc_set_, G.set[slot] };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.draw_layout, 0, 2, sets, 0, nullptr);
        const glm::ivec4 dpc(1, 0, 0, 0);
        vkCmdPushConstants(cmd, G.draw_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(dpc), &dpc);
        vkCmdDrawIndirect(cmd, G.counters.buf, 80, 1, sizeof(VkDrawIndirectCommand));
        vkCmdEndRendering(cmd);
        vkinit::transition_image_aspect(cmd, depth_image_, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
        vkinit::transition_image(cmd, G.half_img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        G.half_drawn = true;
    }
    prof_mark(cmd, "particles");
}

// In the FX pass (render_fx): the scene set at set 0, the particles' at set 1; indirect, the count
// from the sort.
void VulkanEngine::gpu_particles_draw(VkCommandBuffer cmd) {
    gpup::GpuState& G = g_gp;
    if (!G.drawing || !G.draw) return;
    const uint32_t slot = uint32_t(frame_number_ % kFrameOverlap);
    VkDescriptorSet sets[2] = { scene_desc_set_, G.set[slot] };
    const glm::ivec4 dpc(0, 0, 0, 0);
    // the half-resolution puffs first (they are the big, mostly far smoke), brought up with the depth in mind
    if (G.half_drawn) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.up);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.draw_layout, 0, 2, sets, 0, nullptr);
        vkCmdPushConstants(cmd, G.draw_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(dpc), &dpc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    // the smoke volume round a smoking car (smoke_volume.cpp: marched at half size, brought up here)
    smoke_volume_draw(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.draw);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.draw_layout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, G.draw_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(dpc), &dpc);
    vkCmdDrawIndirect(cmd, G.counters.buf, 48, 1, sizeof(VkDrawIndirectCommand));
}

}  // namespace vibe
