// THE TYRE SMOKE'S PARTICLE LAYER on the GPU (ninth round, 2026-12-04; docs/ARCHITECTURE.md "Car smoke", ninth round).
// Tracers and vortons over the finest smoke grid near the smoking wheels (engine/smoke_tracers.h the rules,
// shaders/smoke_tracers.comp the passes), splatted each frame into the detail box's density that smoke_march.frag reads
// there instead of the grid. smoke_volume.cpp calls `update` once a frame after the grids' steps, before the march.
// VIBE_SMOKE_TRACERS=0: the layer off (the eighth round's look, to compare from one build).
#include "engine/vk_engine/smoke_tracers_gpu.h"
#include "engine/smoke_volume.h"
#include "engine/vk_pipelines.h"
#include "engine/log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace vibe::smoketrc {
namespace {

constexpr uint32_t kSlots = 2;      // (frames in flight: vk_engine.h kFrameOverlap)

struct TUbo {
    glm::vec4 grid_org, grid_ext, box_org, box_ext, wind, par, par2, dil, dil2;
    glm::ivec4 cnt;
    glm::vec4 e_patch[kMaxEmitters], e_axle[kMaxEmitters], e_throw[kMaxEmitters];
    glm::ivec4 e_trc[kMaxEmitters], e_vor[kMaxEmitters];
    glm::vec4 sun;
    glm::vec4 dust, dust2;      // (2026-12-05) dust tracers: x tau, y grit, z settle, w deposit / x gravity, y dilution factor
};
static_assert(kMaxEmitters == 8, "smoke_tracers.comp TU's arrays");

struct Gpu {
    bool ok = false, ready_layouts = false;
    VmaAllocator al = nullptr;
    VkBuffer trc = VK_NULL_HANDLE, vor = VK_NULL_HANDLE; VmaAllocation trc_al = nullptr, vor_al = nullptr;
    VkImage ind = VK_NULL_HANDLE, sum = VK_NULL_HANDLE, den = VK_NULL_HANDLE, lit = VK_NULL_HANDLE, sumd = VK_NULL_HANDLE;
    VmaAllocation ind_al = nullptr, sum_al = nullptr, den_al = nullptr, lit_al = nullptr, sumd_al = nullptr;
    VkImageView ind_v = VK_NULL_HANDLE, sum_v = VK_NULL_HANDLE, den_v = VK_NULL_HANDLE, lit_v = VK_NULL_HANDLE, sumd_v = VK_NULL_HANDLE;      // (sumd: the dust's own splat, 2026-12-05)
    VkBuffer ubo[kSlots] = {}; VmaAllocation ubo_al[kSlots] = {}; void* ubo_ptr[kSlots] = {};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; VkDescriptorSet set[kSlots] = {};
    VkPipelineLayout layout = VK_NULL_HANDLE; VkPipeline pipe = VK_NULL_HANDLE;
    // the rings (CPU side: where the next tracer / vorton goes), what is alive
    int trc_head = 0, vor_head = 0;
    float trc_acc[kMaxEmitters] = {}, vor_acc[kMaxEmitters] = {};
    float since_emit = 1.0e3f;      // s since a tracer was last made
    int budget_trc = 0, budget_vor = 0;
    double emitted_window = 0.0;    // (VIBE_LOG_SMOKE: tracers made in the last life)
} g;

Tune& tune_mut() {
    static Tune t = [] {
        Tune v;
        if (const char* e = std::getenv("VIBE_SMOKE_TUNE")) {
            const struct { const char* k; float* p; } ks[] = { { "tmass", &v.mass_rate }, { "tlife", &v.life }, { "tr0", &v.r0 }, { "tnu", &v.nu }, { "ttau", &v.tau }, { "tlanes", &v.lanes },
                                                               { "vrate", &v.vrate }, { "vsig", &v.vsigma }, { "vnu", &v.vnu }, { "vgain", &v.vgain }, { "vrand", &v.vrand } };
            std::string s = e;
            size_t at = 0;
            while (at < s.size()) {
                const size_t end = std::min(s.find(',', at), s.size()), eq = s.find('=', at);
                if (eq != std::string::npos && eq < end)
                    for (const auto& k : ks) if (eq - at == std::strlen(k.k) && s.compare(at, eq - at, k.k) == 0) *k.p = float(std::atof(s.c_str() + eq + 1));
                at = end + 1;
            }
        }
        return v;
    }();
    return t;
}

void make_buffer(VmaAllocator al, VkDeviceSize size, VkBufferUsageFlags use, bool host, VkBuffer& b, VmaAllocation& a, void** ptr) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = size; bci.usage = use;
    VmaAllocationCreateInfo aci{};
    aci.usage = host ? VMA_MEMORY_USAGE_AUTO : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host) aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    vmaCreateBuffer(al, &bci, &aci, &b, &a, &info);
    if (ptr) { *ptr = info.pMappedData; if (*ptr) std::memset(*ptr, 0, size_t(size)); }
}
void make_image(VkDevice dev, VmaAllocator al, VkFormat f, glm::ivec3 e, VkImageUsageFlags use, VkImage& img, VmaAllocation& a, VkImageView& v) {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_3D; ici.format = f; ici.extent = { uint32_t(e.x), uint32_t(e.y), uint32_t(e.z) };
    ici.mipLevels = 1; ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL; ici.usage = use;
    VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vmaCreateImage(al, &ici, &aci, &img, &a, nullptr);
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = img; vci.viewType = VK_IMAGE_VIEW_TYPE_3D; vci.format = f;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCreateImageView(dev, &vci, nullptr, &v);
}
void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src, VkAccessFlags2 sa, VkPipelineStageFlags2 dst, VkAccessFlags2 da) {
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask = src; mb.srcAccessMask = sa; mb.dstStageMask = dst; mb.dstAccessMask = da;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
}
void cc(VkCommandBuffer cmd) {
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);
}

}  // namespace

const Tune& tune() { return tune_mut(); }
VkImageView density_view() { return g.ok ? g.den_v : VK_NULL_HANDLE; }
VkImageView light_view() { return g.ok ? g.lit_v : VK_NULL_HANDLE; }

bool init(VkDevice dev, VmaAllocator al, const std::string& shader_dir, VkSampler linear, VkImageView grid_air, VkImageView grid_dye) {
    if (g.ok) return true;
    g.al = al;
    if (const char* e = std::getenv("VIBE_SMOKE_TRACERS"); e && std::atoi(e) == 0) return false;     // VIBE_SMOKE_TRACERS=0: the tyre smoke's particle layer off (the eighth round's look)
    make_buffer(al, VkDeviceSize(kMaxTracers) * 32, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, g.trc, g.trc_al, nullptr);
    make_buffer(al, VkDeviceSize(kMaxVortons) * 32, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, g.vor, g.vor_al, nullptr);
    const VkImageUsageFlags use = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    make_image(dev, al, VK_FORMAT_R16G16B16A16_SFLOAT, { kUX, kUY, kUZ }, use, g.ind, g.ind_al, g.ind_v);
    make_image(dev, al, VK_FORMAT_R32_UINT, { kBX, kBY, kBZ }, use, g.sum, g.sum_al, g.sum_v);
    make_image(dev, al, VK_FORMAT_R32_UINT, { kBX, kBY, kBZ }, use, g.sumd, g.sumd_al, g.sumd_v);
    make_image(dev, al, VK_FORMAT_R16G16B16A16_SFLOAT, { kBX, kBY, kBZ }, use, g.den, g.den_al, g.den_v);      // (x the density, y its dust: 2026-12-05)
    make_image(dev, al, VK_FORMAT_R16_SFLOAT, { kBX / 2, kBY / 2, kBZ / 2 }, use, g.lit, g.lit_al, g.lit_v);
    VkDescriptorSetLayoutBinding b[12]{};
    const VkDescriptorType ty[12] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
    for (uint32_t i = 0; i < 12; ++i) { b[i].binding = i; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; b[i].descriptorType = ty[i]; }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; lci.bindingCount = 12; lci.pBindings = b;
    vkCreateDescriptorSetLayout(dev, &lci, nullptr, &g.dsl);
    VkDescriptorPoolSize ps[4] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kSlots }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * kSlots }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5 * kSlots }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSlots } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO; pci.maxSets = kSlots; pci.poolSizeCount = 4; pci.pPoolSizes = ps;
    vkCreateDescriptorPool(dev, &pci, nullptr, &g.pool);
    for (uint32_t s = 0; s < kSlots; ++s) {
        make_buffer(al, sizeof(TUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, g.ubo[s], g.ubo_al[s], &g.ubo_ptr[s]);
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO; dai.descriptorPool = g.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &g.dsl;
        vkAllocateDescriptorSets(dev, &dai, &g.set[s]);
        VkDescriptorBufferInfo bi[3] = { { g.trc, 0, VK_WHOLE_SIZE }, { g.vor, 0, VK_WHOLE_SIZE }, { g.ubo[s], 0, VK_WHOLE_SIZE } };
        VkDescriptorImageInfo ii[9] = { { linear, grid_air, VK_IMAGE_LAYOUT_GENERAL }, { linear, grid_dye, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, g.ind_v, VK_IMAGE_LAYOUT_GENERAL },
                                        { linear, g.ind_v, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, g.sum_v, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, g.den_v, VK_IMAGE_LAYOUT_GENERAL }, { linear, g.den_v, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, g.lit_v, VK_IMAGE_LAYOUT_GENERAL },
                                        { VK_NULL_HANDLE, g.sumd_v, VK_IMAGE_LAYOUT_GENERAL } };
        VkWriteDescriptorSet w[12]{};
        for (uint32_t i = 0; i < 12; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = g.set[s]; w[i].dstBinding = i; w[i].descriptorCount = 1; w[i].descriptorType = ty[i];
            if (i == 0 || i == 1) w[i].pBufferInfo = &bi[i];
            else if (i == 8) w[i].pBufferInfo = &bi[2];
            else w[i].pImageInfo = &ii[i < 8 ? i - 2 : i - 3];
        }
        vkUpdateDescriptorSets(dev, 12, w, 0, nullptr);
    }
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::ivec4) };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO; pli.setLayoutCount = 1; pli.pSetLayouts = &g.dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vkCreatePipelineLayout(dev, &pli, nullptr, &g.layout);
    VkShaderModule m = vkpipe::load_shader_module(dev, shader_dir + "/smoke_tracers.comp.spv");
    if (m) {
        VkComputePipelineCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cci.stage.module = m; cci.stage.pName = "main";
        cci.layout = g.layout;
        vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &g.pipe);
        vkDestroyShaderModule(dev, m, nullptr);
    }
    g.ok = g.pipe && g.trc && g.vor && g.den_v && g.sum_v && g.ind_v && g.lit_v && g.sumd_v;
    log::infof("[smoke] the particle layer %s (%d tracers, %d vortons at most; a box of %d x %d x %d cells of %.0f cm)", g.ok ? "ready" : "MISSING",
               kMaxTracers, kMaxVortons, kBX, kBY, kBZ, double(kBCell * 100.0f));
    return g.ok;
}

FrameOut update(VkDevice, const FrameIn& in) {
    FrameOut out;
    if (!g.ok) return out;
    const Tune& k = tune_mut();
    const Budget bud = budget_of(in.detail);
    VkCommandBuffer cmd = in.cmd;
    if (!g.ready_layouts) {
        // (first use: the pictures into GENERAL, the buffers emptied - no tracer, no vorton)
        VkImageMemoryBarrier2 ib[5]{};
        VkImage imgs[5] = { g.ind, g.sum, g.den, g.lit, g.sumd };
        for (int i = 0; i < 5; ++i) {
            ib[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            ib[i].srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; ib[i].dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            ib[i].dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
            ib[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; ib[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
            ib[i].srcQueueFamilyIndex = ib[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib[i].image = imgs[i]; ib[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        }
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO; dep.imageMemoryBarrierCount = 5; dep.pImageMemoryBarriers = ib;
        vkCmdPipelineBarrier2(cmd, &dep);
        VkClearColorValue zero{};
        VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        for (VkImage im : imgs) vkCmdClearColorImage(cmd, im, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        vkCmdFillBuffer(cmd, g.trc, 0, VK_WHOLE_SIZE, 0u);
        vkCmdFillBuffer(cmd, g.vor, 0, VK_WHOLE_SIZE, 0u);
        barrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
        g.ready_layouts = true;
    }
    const bool emitting = in.allowed && bud.tracers > 0 && !in.em.empty();
    g.since_emit = emitting ? 0.0f : g.since_emit + in.dt;
    // (a change of quality, or nothing left alive: start the rings afresh)
    if (bud.tracers != g.budget_trc || bud.vortons != g.budget_vor) {
        g.budget_trc = bud.tracers; g.budget_vor = bud.vortons; g.trc_head = g.vor_head = 0;
        if (bud.tracers > 0) { vkCmdFillBuffer(cmd, g.trc, 0, VK_WHOLE_SIZE, 0u); vkCmdFillBuffer(cmd, g.vor, 0, VK_WHOLE_SIZE, 0u);
            barrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT); }
    }
    if (!in.allowed || bud.tracers <= 0 || g.since_emit > k.life + 0.5f || in.dt <= 0.0f) return out;

    TUbo u{};
    const glm::vec3 corner = box_corner(in.focus, in.floor_y);
    u.grid_org = glm::vec4(in.grid_org, in.grid_cell);
    u.grid_ext = glm::vec4(in.grid_ext, k.vrand);
    u.box_org = glm::vec4(corner, kBCell);
    u.box_ext = glm::vec4(box_extent(), kUCell);
    u.wind = glm::vec4(in.wind, std::min(in.dt, 1.0f / 30.0f));
    const float m0 = tracer_mass(bud.tracers, k);
    u.par = glm::vec4(m0, k.r0, k.nu, k.tau);
    smokevol::Dilution dl{ in.dil.x, in.dil.y, in.dil.z, in.dil.w, in.dil2.x, in.dil2.y, in.dil2.z, in.dil2.w };
    const float vdecay = k.vlink * smokevol::dilution_rate(4.0f, glm::length(in.wind), 1.0f, dl);
    u.par2 = glm::vec4(k.life, k.vnu, vdecay, k.vlife);
    u.dil = in.dil; u.dil2 = in.dil2;
    int nt = 0, nv = 0;
    const int ne = std::min(int(in.em.size()), kMaxEmitters);
    for (int e = 0; e < ne; ++e) {
        const Emitter& em = in.em[e];
        u.e_patch[e] = glm::vec4(em.patch, em.half_width);
        u.e_axle[e] = glm::vec4(em.axle, em.spin_sign);
        const float U = glm::length(glm::vec2(em.throw_vel.x, em.throw_vel.z));
        u.e_throw[e] = glm::vec4(em.throw_vel, vorton_strength(U, 2.0f * em.half_width, k.vrate, k.vgain) * std::min(em.smoke, 1.0f));
        const int ct = std::min(tracers_for(em.mass, em.dust ? kDustMass * m0 : m0, g.trc_acc[e]), bud.tracers / 8);      // (dust: fewer, heavier tracers)
        const int cv = std::min(vortons_for(em.smoke, k.vrate, in.dt, g.vor_acc[e]), bud.vortons / 8);
        u.e_trc[e] = glm::ivec4(nt, ct, g.trc_head, int(k.lanes + 0.5f)); nt += ct; g.trc_head = (g.trc_head + ct) % bud.tracers;
        u.e_vor[e] = glm::ivec4(nv, cv, g.vor_head, em.dust ? 1 : 0); nv += cv; g.vor_head = (g.vor_head + cv) % bud.vortons;
    }
    u.sun = glm::vec4(glm::normalize(in.sun), in.sigma);
    { const DustTune dk; u.dust = glm::vec4(dk.tau, dk.grit, dk.settle, dk.deposit); u.dust2 = glm::vec4(dk.grav, dk.dilute, kDustMass, 0.0f); }
    u.cnt = glm::ivec4(bud.tracers, bud.vortons, ne, int(in.frame & 0x7fffffff));
    std::memcpy(g.ubo_ptr[in.slot % kSlots], &u, sizeof(u));
    vmaFlushAllocation(g.al, g.ubo_al[in.slot % kSlots], 0, VK_WHOLE_SIZE);
    g.emitted_window = g.emitted_window * std::exp(-in.dt / k.life) + double(nt);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 0, 1, &g.set[in.slot % kSlots], 0, nullptr);
    auto run = [&](int mode, int threads) {
        if (threads <= 0) return;
        const glm::ivec4 pc(mode, threads, 0, 0);
        vkCmdPushConstants(cmd, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, uint32_t((threads + 63) / 64), 1, 1);
    };
    cc(cmd);
    run(1, nv); cc(cmd);
    run(2, bud.vortons); cc(cmd);
    run(3, kUX * kUY * kUZ); cc(cmd);
    run(0, nt); cc(cmd);
    run(4, bud.tracers);
    {   // (the splat starts from nothing each frame)
        VkClearColorValue zero{};
        VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdClearColorImage(cmd, g.sum, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        vkCmdClearColorImage(cmd, g.sumd, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        barrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }
    cc(cmd);
    run(5, bud.tracers); cc(cmd);
    run(6, kBX * kBY * kBZ); cc(cmd);
    run(7, (kBX / 2) * (kBY / 2) * (kBZ / 2));
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    out.live = true; out.corner = corner;
    out.tracers = int(std::min(g.emitted_window, double(bud.tracers))); out.vortons = bud.vortons;
    return out;
}

void destroy(VkDevice dev, VmaAllocator al) {
    if (g.pipe) vkDestroyPipeline(dev, g.pipe, nullptr);
    if (g.layout) vkDestroyPipelineLayout(dev, g.layout, nullptr);
    if (g.pool) vkDestroyDescriptorPool(dev, g.pool, nullptr);
    if (g.dsl) vkDestroyDescriptorSetLayout(dev, g.dsl, nullptr);
    for (uint32_t s = 0; s < kSlots; ++s) if (g.ubo[s]) vmaDestroyBuffer(al, g.ubo[s], g.ubo_al[s]);
    for (VkImageView v : { g.ind_v, g.sum_v, g.den_v, g.lit_v, g.sumd_v }) if (v) vkDestroyImageView(dev, v, nullptr);
    if (g.sumd) vmaDestroyImage(al, g.sumd, g.sumd_al);
    if (g.ind) vmaDestroyImage(al, g.ind, g.ind_al);
    if (g.sum) vmaDestroyImage(al, g.sum, g.sum_al);
    if (g.den) vmaDestroyImage(al, g.den, g.den_al);
    if (g.lit) vmaDestroyImage(al, g.lit, g.lit_al);
    if (g.trc) vmaDestroyBuffer(al, g.trc, g.trc_al);
    if (g.vor) vmaDestroyBuffer(al, g.vor, g.vor_al);
    g = Gpu{};
}

}  // namespace vibe::smoketrc
