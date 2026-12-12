// GPU visibility of the mesh parts (docs/ARCHITECTURE.md "Mesh parts on the GPU").
//
// The mesh parts - castle, sites, highway stretches, rock formations, the station, the
// airfield, the mart's goods, the cars, the bus: everything mesh_parts_now() lists and
// draw_castle_meshes() draws - were culled by the CPU against the view frustum only, and
// every part in the frustum was drawn whole-or-at-its-level in the depth pre-pass and the colour
// pass, however hidden behind a hill or a building.
//
// Now, once per frame after the vegetation's cull (same depth pyramid, last frame's):
//   CPU  - the parts in the frustum that draw_castle_meshes would draw from one plain index
//          list (not glass, not the clustered ones) get a slot; their box, index ranges of the
//          levels made beforehand and flags go into this frame's input buffer.
//   GPU  - mesh_part_cull.comp writes one VkDrawIndexedIndirectCommand per slot: instance
//          count 0/1 (frustum, too small, far small-object cut, last frame's Hi-Z) and the
//          level's index range.
//   draw - draw_castle_meshes keeps its order, pipelines and push constants; for a part with a
//          slot it calls vkCmdDrawIndexedIndirect on that command (part_cull_draw). The depth
//          pre-pass and the colour pass read the SAME command, so they agree (depth EQUAL).
//
// BATCHED DRAWS (the reference game's stages 1-3 for these parts). Every part above has its own
// vertex and index buffer and its own push constants, so the CPU still recorded 4-5 calls a part
// a pass. Now a part whose geometry has a copy in two shared buffers (the "arena": copied on the
// GPU from the part's own buffers the first time it is in view, freed when its mesh is destroyed -
// g_destroy_mesh_hook - or rewritten - part_geometry_changed) is BATCHED:
//   CPU  - writes its record (model, last frame's model, color, emissive, tex_params,
//          grass_params: what its draw pushed) into this frame's instance buffer at its slot;
//   GPU  - the cull appends each visible batched part's command (firstIndex / vertexOffset into the
//          arena, firstInstance = the slot) to the colour pass's list and, unless the part is kept
//          out of the depth pre-pass (relief stone), to the pre-pass's list;
//   draw - each pass draws its whole list with ONE vkCmdDrawIndexedIndirectCount (part_batch_draw)
//          through builds of the world pipelines that read the record by gl_InstanceIndex
//          (cube_batch.vert, cube_batch.frag / cube_gbuf_batch.frag; shaders/part_batch.glsl).
//   The CPU's recording no longer grows with the number of parts. Not batched (drawn one by one as
//   before): clustered parts, glass, parts while the arena is full or their upload is pending, and
//   everything until the pipelines have been compiled (in the background). Cars are batched: a dented
//   car's rewritten meshes are let go by car_damage.cpp (part_geometry_changed).
//
// SHADOW CASTERS (the sun map, every other frame). The parts in the light's box get slots of their
// own; the same shader in shadow mode writes a command each (whole mesh, as the map draws them),
// with 0 instances when last time's shadow depth already holds something nearer the sun over the
// whole box (shadow_hiz_test.glsl). That depth is turned into a MAX pyramid after each redraw
// (build_shadow_pyramid, hiz_build.comp mode 3). The static clusters' sun selection takes the same
// test (static_cluster_cull.comp, params.w).
//
// Switches: VIBE_NO_PART_CULL=1 (all from the CPU as before), VIBE_NO_PART_OCCL=1 (no Hi-Z
// test), VIBE_NO_PART_LOD=1 (the GPU path draws whole meshes; VIBE_NO_MESH_LOD=1 switches the
// levels off everywhere), VIBE_NO_PART_FARCUT=1, VIBE_NO_PART_BATCH=1 (each part its own draw),
// VIBE_NO_SHADOW_OCCL=1 (no shadow-caster occlusion), VIBE_LOG_PART_CULL=1 (every 2 s: parts in,
// drawn, dropped by which test, by level, triangles, batched; the sun map's casters),
// VIBE_LOG_PART_RECORD=1 (castle_mesh.cpp: the CPU time of recording the parts' draws).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/rel_view.h"
#include "engine/vk_engine/state/mesh_part_cull.h"
#include "engine/vk_engine/part_lod.h"
#include "engine/vk_engine/state/static_clusters.h"
#include "engine/vk_engine/state/sun_shadow.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_initializers.h"
#include "engine/frustum.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

namespace {
VkBuffer pc_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags host,
                   VmaAllocation& alloc, void** mapped) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = host;
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocationInfo ai{};
    vk_check(vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai), "part cull buffer");
    vmaSetAllocationName(a, alloc, "part cull / batched arena");
    if (mapped) *mapped = ai.pMappedData;
    return b;
}

constexpr VkBufferUsageFlags kArenaVbUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
constexpr VkBufferUsageFlags kArenaIbUsage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

// The arena's vertex (`vertices`) or index buffer doubles (at least to hold `need` more), up to
// its largest size: a new buffer, the old contents copied into it on the GPU this frame (before
// the parts' copies), the old one freed once no frame in flight reads it. Once a frame.
template <class PS>
bool arena_grow(PS& S, VmaAllocator al, uint64_t frame, bool vertices, uint32_t need) {
    if (S.arena_grown_frame[vertices ? 0 : 1] == frame) return false;   // (a second copy into a buffer made this frame would need ordering)
    RangeAlloc& R = vertices ? S.vtx : S.idx;
    const uint32_t max_cap = vertices ? PS::kArenaVerts : PS::kArenaIdx;
    const uint32_t cap = R.capacity();
    if (cap >= max_cap) return false;
    uint32_t ncap = cap * 2;
    while (ncap < max_cap && ncap - R.used() < need * 2u) ncap *= 2;
    ncap = std::min(ncap, max_cap);
    const VkDeviceSize elem = vertices ? sizeof(Vertex) : sizeof(uint32_t);
    VkBuffer& buf = vertices ? S.arena_vb : S.arena_ib;
    VmaAllocation& alloc = vertices ? S.arena_vb_alloc : S.arena_ib_alloc;
    VmaAllocation nalloc = nullptr;
    VkBuffer nb = pc_buffer(al, VkDeviceSize(ncap) * elem, vertices ? kArenaVbUsage : kArenaIbUsage, 0, nalloc, nullptr);
    S.arena_grow_copies.push_back({ buf, nb, VkDeviceSize(cap) * elem });
    S.arena_retired.push_back({ frame + kFrameOverlap + 2, buf, alloc });
    buf = nb;
    alloc = nalloc;
    R.grow(ncap);
    S.arena_grown_frame[vertices ? 0 : 1] = frame;
    log::infof("[part-cull] batched draws' shared %s buffer grew: %u -> %u (%.0f MB)", vertices ? "vertex" : "index", cap, ncap,
               double(VkDeviceSize(ncap) * elem) / 1048576.0);
    return true;
}

// The world pipelines' set-up (init_pipeline): colour and depth pre-pass.
vkpipe::GraphicsPipelineConfig g_colour_cfg, g_depth_cfg;
bool g_have_cfg = false;

const bool kNoBatch = std::getenv("VIBE_NO_PART_BATCH") != nullptr;
const bool kNoShadowOccl = std::getenv("VIBE_NO_SHADOW_OCCL") != nullptr;

// destroy_mesh's hook: the state (PartCullState) whose arena holds copies, while there is one.
void* g_hook_state = nullptr;

// (templates: the state's type is private to VulkanEngine, named only by its members)
template <class PS>
void arena_forget(PS& S, VkBuffer vb, VkBuffer ib) {
    auto it = S.arena.find(typename PS::ArenaKey{ vb, ib });
    if (it == S.arena.end()) return;
    // (frames in flight may still draw from its ranges: free them only after those have finished)
    S.arena_dead.push_back({ S.now + kFrameOverlap + 2, it->second });
    S.arena.erase(it);
}
}  // namespace

void part_batch_keep_configs(const vkpipe::GraphicsPipelineConfig& colour, const vkpipe::GraphicsPipelineConfig& depth) {
    g_colour_cfg = colour;
    g_depth_cfg = depth;
    g_have_cfg = true;
}

// (a template: the state's type is private to VulkanEngine, named only by its members)
template <class PS>
static bool part_cull_init(VkDevice dev, VmaAllocator al, PS& S) {
    const std::string sd = VIBE_SHADER_DIR;
    S.module = vkpipe::load_shader_module(dev, sd + "/mesh_part_cull.comp.spv");
    if (!S.module) return false;
    VkDescriptorSetLayoutBinding b[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 3; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &S.set_layout), "part cull set layout");
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = 2 * kFrameOverlap; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(dev, &pci, nullptr, &S.pool), "part cull pool");
    for (auto& F : S.fr) {
        // (the camera's parts at [0, kCap), the sun map's at [kCap, 2 kCap))
        F.in = pc_buffer(al, sizeof(typename PS::PartIn) * 2 * PS::kCap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.in_alloc, &F.in_map);
        F.cmd = pc_buffer(al, PS::kCmdSize,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, F.cmd_alloc, nullptr);
        F.scmd = pc_buffer(al, 64 + VkDeviceSize(PS::kCap) * PS::kCmdStride,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                           VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, F.scmd_alloc, nullptr);
        F.rb = pc_buffer(al, 128, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.rb_alloc, &F.rb_map);
        F.inst = pc_buffer(al, sizeof(typename PS::PartInst) * PS::kCap,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.inst_alloc, &F.inst_map);
        if (!F.in_map || !F.rb_map || !F.inst_map) return false;
        F.inst_addr = buffer_device_address(dev, F.inst);
        for (int s = 0; s < 2; ++s) {
            VkDescriptorSet& set = s == 0 ? F.set : F.sset;
            VkDescriptorSetAllocateInfo dai{};
            dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            dai.descriptorPool = S.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.set_layout;
            vk_check(vkAllocateDescriptorSets(dev, &dai, &set), "part cull set");
            VkDescriptorBufferInfo bi[2] = { { F.in, 0, VK_WHOLE_SIZE }, { s == 0 ? F.cmd : F.scmd, 0, VK_WHOLE_SIZE } };
            VkWriteDescriptorSet w[2]{};
            for (uint32_t i = 0; i < 2; ++i) {
                w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w[i].dstSet = set; w[i].dstBinding = i; w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                w[i].pBufferInfo = &bi[i];
            }
            vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
        }
    }
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::vec4) * 14 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &S.set_layout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(dev, &pli, nullptr, &S.layout), "part cull layout");
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = S.module;
    cci.stage.pName = "main";
    cci.layout = S.layout;
    vk_check(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &S.pipeline), "part cull pipeline");

    // The batched draws' shared buffers (device memory; filled by GPU copies).
    if (!kNoBatch) {
        // (small at first: arena_grow doubles them when a part does not fit)
        S.arena_vb = pc_buffer(al, VkDeviceSize(PS::kArenaVerts0) * sizeof(Vertex), kArenaVbUsage, 0, S.arena_vb_alloc, nullptr);
        S.arena_ib = pc_buffer(al, VkDeviceSize(PS::kArenaIdx0) * sizeof(uint32_t), kArenaIbUsage, 0, S.arena_ib_alloc, nullptr);
        S.vtx.reset(PS::kArenaVerts0);
        S.idx.reset(PS::kArenaIdx0);
        S.arena_ok = true;
    }
    return true;
}

void VulkanEngine::destroy_part_cull() {
    if (!pcull_) return;
    PartCullState& S = *pcull_;
    if (g_hook_state == pcull_) { g_hook_state = nullptr; g_destroy_mesh_hook = nullptr; }
    for (auto& F : S.fr) {
        if (F.in) vmaDestroyBuffer(allocator_, F.in, F.in_alloc);
        if (F.cmd) vmaDestroyBuffer(allocator_, F.cmd, F.cmd_alloc);
        if (F.scmd) vmaDestroyBuffer(allocator_, F.scmd, F.scmd_alloc);
        if (F.rb) vmaDestroyBuffer(allocator_, F.rb, F.rb_alloc);
        if (F.inst) vmaDestroyBuffer(allocator_, F.inst, F.inst_alloc);
    }
    if (S.arena_vb) vmaDestroyBuffer(allocator_, S.arena_vb, S.arena_vb_alloc);
    if (S.arena_ib) vmaDestroyBuffer(allocator_, S.arena_ib, S.arena_ib_alloc);
    for (auto& r : S.arena_retired) vmaDestroyBuffer(allocator_, r.buf, r.alloc);
    S.arena_retired.clear();
    for (int k = 0; k < 3; ++k) {
        if (S.bp_build[k].valid()) { VkPipeline p = S.bp_build[k].get(); if (p) vkDestroyPipeline(device_, p, nullptr); }
        if (S.bp[k]) vkDestroyPipeline(device_, S.bp[k], nullptr);
    }
    for (VkShaderModule m : { S.bvert, S.bfrag, S.bfrag_gbuf, S.bfrag_depth }) if (m) vkDestroyShaderModule(device_, m, nullptr);
    for (auto& v : S.spyr_mip) if (v) vkDestroyImageView(device_, v, nullptr);
    if (S.spyr_arr) vkDestroyImageView(device_, S.spyr_arr, nullptr);
    if (S.spyr) vmaDestroyImage(allocator_, S.spyr, S.spyr_alloc);
    if (S.spyr_pool) vkDestroyDescriptorPool(device_, S.spyr_pool, nullptr);
    if (S.pipeline) vkDestroyPipeline(device_, S.pipeline, nullptr);
    if (S.layout) vkDestroyPipelineLayout(device_, S.layout, nullptr);
    if (S.module) vkDestroyShaderModule(device_, S.module, nullptr);
    if (S.pool) vkDestroyDescriptorPool(device_, S.pool, nullptr);
    if (S.set_layout) vkDestroyDescriptorSetLayout(device_, S.set_layout, nullptr);
    delete pcull_;
    pcull_ = nullptr;
}

// A part's vertices were rewritten in place (craters.cpp): its copy is made again when next drawn.
void VulkanEngine::part_geometry_changed(const CastleMeshGpu& g) {
    if (pcull_) arena_forget(*pcull_, g.mesh.vertex_buffer, g.mesh.index_buffer);
}

// Each frame after cull_static_clusters (the depth pyramid is built by cull_vegetation, and the
// static clusters' `ready` says which parts draw their own selection).
void VulkanEngine::cull_mesh_parts(VkCommandBuffer cmd) {
    static const bool off = std::getenv("VIBE_NO_PART_CULL") != nullptr;
    if (off || castle_meshes_.empty()) return;
    if (!pcull_) pcull_ = new PartCullState();
    PartCullState& S = *pcull_;
    if (!S.inited && !S.failed) {
        S.inited = true;
        if (!part_cull_init(device_, allocator_, S)) {
            S.failed = true;
            log::warnf("[part-cull] could not set up (shader missing?): mesh parts drawn from the CPU");
        } else if (S.arena_ok) {
            g_hook_state = &S;
            g_destroy_mesh_hook = [](const Mesh& m) {
                if (g_hook_state) arena_forget(*static_cast<PartCullState*>(g_hook_state), m.vertex_buffer, m.index_buffer);
            };
        }
    }
    if (S.failed || !veg_hiz_arr_view_ || !veg_hiz_sampler_) return;
    PartCullState::PerFrame& F = S.fr[frame_number_ % kFrameOverlap];
    static const bool lg = std::getenv("VIBE_LOG_PART_CULL") != nullptr;
    S.now = frame_number_;

    // (this frame slot's last use has finished - its fence was waited for: its counters can be read)
    static uint64_t logged = ~0ull;
    if (lg && F.rb_written && frame_number_ % 120 < kFrameOverlap && logged / 120 != frame_number_ / 120) {
        logged = frame_number_;
        vmaInvalidateAllocation(allocator_, F.rb_alloc, 0, VK_WHOLE_SIZE);
        uint32_t c[32];
        std::memcpy(c, F.rb_map, sizeof(c));
        log::infof("[part-cull] %u parts tested, %u drawn (%u at level 1, %u at 2, %u at 3); dropped: %u frustum, %u too small, %u far cut, %u hidden; %u triangles instead of %u; batched: %u in the colour list, %u in the pre-pass list (arena %u / %u vertices, %u / %u indices, %zu parts)",
                   c[0], c[1], c[6], c[7], c[8], c[2], c[3], c[4], c[5], c[9], c[10], c[11], c[12],
                   S.vtx.used(), S.vtx.capacity(), S.idx.used(), S.idx.capacity(), S.arena.size());
        if (c[16] > 0)
            log::infof("[part-cull] sun map casters: %u tested, %u drawn; dropped: %u light box, %u covered by last time's shadow depth (%u triangles drawn)",
                       c[16], c[17], c[18], c[21], c[25]);
    }

    // Descriptors: the pyramids (re-made when the window / shadow map size changes) - this frame slot's sets are not in use now.
    auto bind_pyr = [&](VkDescriptorSet set, VkImageView view, VkImageView& bound) {
        if (bound == view) return;
        VkDescriptorImageInfo ii{ veg_hiz_sampler_, view, VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = set; w.dstBinding = 2; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
        bound = view;
    };
    bind_pyr(F.set, veg_hiz_arr_view_, F.hiz_bound);
    bind_pyr(F.sset, S.spyr_arr ? S.spyr_arr : veg_hiz_arr_view_, F.shiz_bound);

    // ---- The batched draws this frame: pipelines compiled, room in the arena ----
    {   // (with the video memory report, VIBE_LOG_VRAM=<frame>: how full the arena is)
        static const long long vr_at = [] { const char* e = std::getenv("VIBE_LOG_VRAM"); return e ? std::atoll(e) : -1LL; }();
        if (vr_at >= 0 && frame_number_ == uint64_t(vr_at))
            log::infof("[vram-report]   batched parts' arena: %u / %u vertices, %u / %u indices in use", S.vtx.used(), S.vtx.capacity(), S.idx.used(), S.idx.capacity());
    }
    for (auto it = S.arena_retired.begin(); it != S.arena_retired.end();) {   // (buffers the arena grew out of)
        if (it->frame <= frame_number_) { vmaDestroyBuffer(allocator_, it->buf, it->alloc); it = S.arena_retired.erase(it); }
        else ++it;
    }
    for (auto it = S.arena_dead.begin(); it != S.arena_dead.end();) {
        if (it->first <= frame_number_) {
            S.vtx.release(it->second.vfirst, it->second.vcount);
            S.idx.release(it->second.ifirst, it->second.icount);
            it = S.arena_dead.erase(it);
        } else ++it;
    }
    const bool want_gbuf = pipeline_gbuf_ && world_pipeline() == pipeline_gbuf_;
    S.batch_colour = want_gbuf ? 2 : 1;
    bool batch_on = false;
    if (!kNoBatch && S.arena_ok && g_have_cfg) {
        const std::string sd = VIBE_SHADER_DIR;
        if (!S.bvert) S.bvert = vkpipe::load_shader_module(device_, sd + "/cube_batch.vert.spv");
        auto ask = [&](int k) {
            if (S.bp[k] || S.bp_asked[k] || !S.bvert) return;
            vkpipe::GraphicsPipelineConfig c = k == 0 ? g_depth_cfg : g_colour_cfg;
            c.vert = S.bvert;
            if (k == 1) { if (!S.bfrag) S.bfrag = vkpipe::load_shader_module(device_, sd + "/cube_batch.frag.spv"); c.frag = S.bfrag; }
            if (k == 2) { if (!S.bfrag_gbuf) S.bfrag_gbuf = vkpipe::load_shader_module(device_, sd + "/cube_gbuf_batch.frag.spv"); c.frag = S.bfrag_gbuf; }
            // (the pre-pass: its own fragment shader for the level cross-fade's dither - the colour pass drops the same pixels)
            if (k == 0) { if (!S.bfrag_depth) S.bfrag_depth = vkpipe::load_shader_module(device_, sd + "/cube_depth_batch.frag.spv"); if (S.bfrag_depth) c.frag = S.bfrag_depth; }
            if (k > 0 && !c.frag) return;
            S.bp_asked[k] = true;
            S.bp_build[k] = vkpipe::build_graphics_pipeline_async(device_, c, 1);
        };
        ask(0);
        ask(S.batch_colour);
        for (int k = 0; k < 3; ++k)
            if (S.bp_build[k].valid() && S.bp_build[k].wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                S.bp[k] = S.bp_build[k].get();
                if (S.bp[k]) log::infof("[part-cull] batched mesh-part pipeline %d ready (%s)", k, k == 0 ? "depth pre-pass" : k == 1 ? "colour" : "G-buffer");
            }
        batch_on = S.bp[0] && S.bp[S.batch_colour] && F.inst_addr;
    }

    // ---- The parts draw_castle_meshes would draw from a plain index list ----
    CPU_SCOPE("+part-cull");
    const FrameView& fv = current_frame_view_;
    static const bool mesh_lod_off = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    // (the "too small to draw" limit, as castle_mesh.cpp "WHICH LEVEL"; the levels' tolerance is the setting: part_lod.h)
    part_lod_set_px(rt_.mesh_lod_px);
    const float lod_px = part_lod_params().cull_px;
    const float lod_scale = 0.5f * float(render_extent_.height) * std::abs(fv.proj[1][1]);
    auto* in = static_cast<PartCullState::PartIn*>(F.in_map);
    auto* inst = static_cast<PartCullState::PartInst*>(F.inst_map);
    const bool relief_out_of_prepass = rt_.spom_strength > 0.01f;      // (castle_mesh.cpp: relief stone is not in the depth pre-pass)
    const float half_h = 0.5f * float(render_extent_.height);
    // (VIBE_LOG_PART_CULL: the levels sent, and the parts with the most triangles - what they are)
    uint32_t lod_hist[kMeshLods + 1] = {};
    struct Top { const CastleMeshGpu* g; uint32_t tris; int lod; };
    Top top[10] = {};
    auto top_note = [&](const CastleMeshGpu* tg, uint32_t tris, int tl) {
        int at = -1;
        for (int k = 0; k < 10; ++k) if (!top[k].g || top[k].tris < tris) { at = k; break; }
        if (at < 0) return;
        for (int k = 9; k > at; --k) top[k] = top[k - 1];
        top[at] = { tg, tris, tl };
    };
    struct Copy { VkBuffer src_v, src_i; VkBufferCopy v, i; };
    static std::vector<Copy> copies;
    copies.clear();
    uint32_t n = 0, nb = 0, nfade = 0;
    // LEVEL CROSS-FADE (2026-12-01): a part whose level changes draws both levels for kLodFadeFrames, each
    // keeping the pixels the other drops (part_batch.glsl part_lod_dither_drop), in both camera passes.
    // Batched parts only, and only with the pre-pass's dither shader. VIBE_NO_LOD_FADE=1: none.
    static const bool no_fade = std::getenv("VIBE_NO_LOD_FADE") != nullptr;
    static const bool no_part_lod = std::getenv("VIBE_NO_PART_LOD") != nullptr;
    const bool fade_on = !no_fade && !no_part_lod && S.bfrag_depth != VK_NULL_HANDLE;
    const auto& parts = mesh_parts_now();
    const auto& groups = mesh_part_groups();
    // (group by group - castle_mesh.cpp mesh_part_groups: a group out of view, or all of it too small to draw, is
    //  not walked. A part lies inside its group's box, so it is no bigger and no nearer than the box.)
    for (const MeshPartGroup& G : groups) {
      if (n >= PartCullState::kCap) break;
      if (!aabb_visible(fv.frustum, G.bmin, G.bmax)) continue;
      if (!mesh_lod_off && !G.keep) {
          const float gd = std::max(glm::distance(fv.eye_pos, glm::clamp(fv.eye_pos, G.bmin, G.bmax)), 0.5f);
          if (0.5f * glm::length(G.bmax - G.bmin) * (lod_scale / gd) < 1.5f * lod_px) continue;
      }
      for (uint32_t gi = G.first; gi < G.first + G.count; ++gi) {
        if (n >= PartCullState::kCap) break;
        const CastleMeshGpu* gp = parts[gi];
        const CastleMeshGpu& g = *gp;
        if (g.tex_albedo == -3) continue;                                                     // (glass: the glass pass)
        if (g.imp_frame == frame_number_) continue;                                           // (its group's far card: part_impostor.cpp)
        if (scl_->ready && g.cl_part >= 0 && size_t(g.cl_part) < scl_->parts.size()) continue;   // (its clusters: cull_static_clusters)
        if (!aabb_visible(fv.frustum, g.bmin, g.bmax)) continue;
        // (too small to draw: draw_castle_meshes skips it before it would ask for the slot - castle_mesh.cpp
        //  "WHICH LEVEL"; most of the parts in view are such, so they are not sent at all)
        if (!mesh_lod_off && g.emissive.a <= 0.0f) {
            const float d = std::max(glm::distance(fv.eye_pos, glm::clamp(fv.eye_pos, g.bmin, g.bmax)), 0.5f);
            if (0.5f * glm::length(g.bmax - g.bmin) * (lod_scale / d) < 1.5f * lod_px) continue;
            if (part_far_cut(g, fv.eye_pos)) continue;          // (part_lod.h; the GPU tests it again)
        }
        // The level: picked here (part_lod.h - the one rule; there are more levels than the GPU record holds)
        const int lod = part_lod_pick(g, fv.eye_pos, lod_scale, half_h);
        uint32_t lod_first = lod >= 0 ? g.lod_first[lod] : 0u, lod_count = lod >= 0 ? g.lod_count[lod] : g.mesh.index_count;
        {   // (never a range past the end of the part's index buffer: the indirect draws read it as given)
            const uint32_t cap = mesh_index_capacity(g.mesh);
            if (lod_first >= cap || lod_count > cap - lod_first) { lod_first = 0u; lod_count = std::min(g.mesh.index_count, cap); }
        }
        // (the cross-fade's state: a part not seen in the last frames starts at its level)
        if (g.lod_shown == -2 || g.lod_seen + 2 < frame_number_) { g.lod_shown = lod; g.lod_from = -2; }
        else if (lod != g.lod_shown) { g.lod_from = g.lod_shown; g.lod_shown = lod; g.lod_since = frame_number_; }
        g.lod_seen = frame_number_;
        float lod_fade = 0.0f;
        if (g.lod_from != -2 && frame_number_ - g.lod_since < PartCullState::kLodFadeFrames)
            lod_fade = float(frame_number_ - g.lod_since + 1) / float(PartCullState::kLodFadeFrames + 1);
        else g.lod_from = -2;
        if (lg) { ++lod_hist[lod + 1]; top_note(gp, lod_count / 3, lod); }
        const bool car = !jeep_draw_.empty() && gp >= jeep_draw_.data() && gp < jeep_draw_.data() + jeep_draw_.size();
        // Occlusion only for what stands still: a moving part's old surface is in last frame's depth
        // (and a car's live flex moves its vertices beyond its box).
        // MOVING PARTS AND CARS (chr_occl.cpp, 2026-11-30): tested all the same, against the box of
        // this frame's AND last frame's place (the box taken back through xf_prev * inverse(xf)) - its
        // own old surface lies in that box and cannot hide it; a car's box 0.3 m wider for the live
        // flex, and no test for a car within 12 m of the eye (the driven one, one stood beside).
        // VIBE_NO_CHR_OCCL=1: as before (only what stands still is tested).
        static const bool kMovingOccl = std::getenv("VIBE_NO_CHR_OCCL") == nullptr;
        glm::vec3 blo = g.bmin, bhi = g.bmax;
        bool moving_ok = false;
        if (kMovingOccl && (car || g.xf != g.xf_prev) && std::abs(glm::determinant(glm::mat3(g.xf))) > 1e-9f) {
            const glm::mat4 back = g.xf_prev * glm::inverse(g.xf);
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 p((k & 1) ? g.bmax.x : g.bmin.x, (k & 2) ? g.bmax.y : g.bmin.y, (k & 4) ? g.bmax.z : g.bmin.z);
                const glm::vec3 w = glm::vec3(back * glm::vec4(p, 1.0f));
                blo = glm::min(blo, w); bhi = glm::max(bhi, w);
            }
            if (car) { blo -= glm::vec3(0.3f); bhi += glm::vec3(0.3f); }
            moving_ok = !car || glm::distance(fv.eye_pos, glm::clamp(fv.eye_pos, blo, bhi)) > 12.0f;
        }
        const bool still = (!car && g.xf == g.xf_prev) || moving_ok;
        uint32_t flags = (still ? 1u : 0u) | ((g.ssdm <= 0.0f && part_lod_levels(g) > 0) ? 2u : 0u) | (g.emissive.a > 0.0f ? 4u : 0u);
        PartCullState::PartIn& P = in[n];
        P.lo = glm::vec4(blo, 0.0f);
        P.hi = glm::vec4(bhi, 0.0f);
        P.a = glm::uvec4(g.mesh.index_count, lod_first, lod_count, 0u);
        P.b = glm::uvec4(0u, 0u, 0u, flags);
        P.err = glm::vec4(float(lod), 0.0f, 0.0f, 0.0f);
        P.c = glm::uvec4(0u);
        uint32_t slot = n;
        // Batched: its geometry in the arena (copied now if it is not there yet).
        // (cars too: the live flex reads tex_params.w from the record; a dented car's meshes are
        //  let go when car_damage.cpp writes them again - part_geometry_changed)
        if (batch_on && g.mesh.vertex_count > 0) {
            const PartCullState::ArenaKey key{ g.mesh.vertex_buffer, g.mesh.index_buffer };
            auto it = S.arena.find(key);
            if (it == S.arena.end() && !gpu_async_as_pending((uint64_t)g.mesh.vertex_buffer) && !gpu_async_as_pending((uint64_t)g.mesh.index_buffer)) {
                // (what the buffers really hold - not the level table, which a swapped mesh - a dented
                //  car's - does not match: part_lod.h part_lod_levels)
                uint32_t icount = mesh_index_capacity(g.mesh);
                // (and never more than the buffers' memory: a mesh made some other way that says more
                //  than it holds is drawn one by one, with one warning)
                bool fits = true;
                if (g.mesh.vertex_alloc && g.mesh.index_alloc) {
                    VmaAllocationInfo va{}, ia{};
                    vmaGetAllocationInfo(allocator_, g.mesh.vertex_alloc, &va);
                    vmaGetAllocationInfo(allocator_, g.mesh.index_alloc, &ia);
                    fits = VkDeviceSize(g.mesh.vertex_count) * sizeof(Vertex) <= va.size && VkDeviceSize(icount) * sizeof(uint32_t) <= ia.size;
                    if (!fits) {
                        static int warned = 0;
                        if (warned++ < 4)
                            log::warnf("[part-cull] a part says it has %u vertices / %u indices but its buffers hold %llu / %llu bytes: drawn one by one",
                                       g.mesh.vertex_count, icount, (unsigned long long)va.size, (unsigned long long)ia.size);
                    }
                }
                uint32_t vf = fits ? S.vtx.alloc(g.mesh.vertex_count) : RangeAlloc::kFail;
                if (fits && vf == RangeAlloc::kFail && arena_grow(S, allocator_, frame_number_, true, g.mesh.vertex_count))
                    vf = S.vtx.alloc(g.mesh.vertex_count);
                uint32_t ifs = vf == RangeAlloc::kFail ? RangeAlloc::kFail : S.idx.alloc(icount);
                if (vf != RangeAlloc::kFail && ifs == RangeAlloc::kFail && arena_grow(S, allocator_, frame_number_, false, icount))
                    ifs = S.idx.alloc(icount);
                if (vf != RangeAlloc::kFail && ifs != RangeAlloc::kFail) {
                    PartCullState::ArenaEntry e{ vf, g.mesh.vertex_count, ifs, icount, frame_number_ };
                    it = S.arena.emplace(key, e).first;
                    copies.push_back({ g.mesh.vertex_buffer, g.mesh.index_buffer,
                                       VkBufferCopy{ 0, VkDeviceSize(vf) * sizeof(Vertex), VkDeviceSize(g.mesh.vertex_count) * sizeof(Vertex) },
                                       VkBufferCopy{ 0, VkDeviceSize(ifs) * sizeof(uint32_t), VkDeviceSize(icount) * sizeof(uint32_t) } });
                } else if (fits) {
                    if (vf != RangeAlloc::kFail) S.vtx.release(vf, g.mesh.vertex_count);
                    if (!S.arena_full_logged) {
                        S.arena_full_logged = true;
                        log::warnf("[part-cull] the batched draws' shared buffers are full (%u / %u vertices, %u / %u indices): parts beyond drawn one by one; the parts not seen for 600 frames are let go",
                                   S.vtx.used(), S.vtx.capacity(), S.idx.used(), S.idx.capacity());
                    }
                    // (let go of what has not been in view for a while: their room is free in a few frames)
                    for (auto jt = S.arena.begin(); jt != S.arena.end();) {
                        if (jt->second.used + 600 < frame_number_) { S.arena_dead.push_back({ frame_number_ + kFrameOverlap + 2, jt->second }); jt = S.arena.erase(jt); }
                        else ++jt;
                    }
                }
            }
            if (it != S.arena.end()) {
                it->second.used = frame_number_;
                P.c = glm::uvec4(it->second.ifirst, it->second.vfirst, 0u, 0u);
                flags |= 8u;
                if (relief_out_of_prepass && (g.tex_albedo == 1 || g.tex_albedo == 4)) flags |= 16u;
                P.b.w = flags;
                PartCullState::PartInst& I = inst[n];
                I.model = g.xf;
                I.prev_model = g.xf_prev;
                glm::vec4 k[4];
                mesh_part_consts(gp, k);
                I.color = k[0]; I.emissive = k[1]; I.tex_params = k[2]; I.grass_params = k[3];
                I.lod_fade = glm::vec4(0.0f);
                if (fade_on && lod_fade > 0.0f && n + nb + nfade + 2 < PartCullState::kCap) {
                    const int old = g.lod_from < part_lod_levels(g) ? g.lod_from : -1;     // (the mesh may have been swapped since)
                    P.b.x = old >= 0 ? g.lod_first[old] : 0u;
                    P.b.y = old >= 0 ? g.lod_count[old] : g.mesh.index_count;
                    P.b.w |= 32u;
                    I.lod_fade.x = lod_fade;
                    ++nfade;
                }
                slot |= PartCullState::kBatchedBit;
                ++nb;
            }
        }
        g.cull_slot = slot;
        g.cull_frame = frame_number_;
        ++n;
    }
    }

    // ---- Object fields (objects.cpp): thousands of objects of a few kinds. Batched only: each is a record and a
    // command over its kind's ONE copy in the shared buffers (no slot of its own to draw from, no cross-fade state).
    if (batch_on) {
        const CastleMeshGpu* last = nullptr;
        const PartCullState::ArenaEntry* le = nullptr;
        uint32_t last_cap = 0;
        for (const ObjDraw& od : objects_visible(lod_scale, half_h, lod_px)) {
            if (n + nfade + 2 >= PartCullState::kCap) break;
            const CastleMeshGpu& g = *od.proto;
            if (od.proto != last) {
                last = od.proto; le = nullptr;
                last_cap = mesh_index_capacity(g.mesh);
                const PartCullState::ArenaKey key{ g.mesh.vertex_buffer, g.mesh.index_buffer };
                auto it = S.arena.find(key);
                if (it == S.arena.end() && g.mesh.vertex_count > 0 && !gpu_async_as_pending((uint64_t)g.mesh.vertex_buffer) && !gpu_async_as_pending((uint64_t)g.mesh.index_buffer)) {
                    uint32_t vf = S.vtx.alloc(g.mesh.vertex_count);
                    if (vf == RangeAlloc::kFail && arena_grow(S, allocator_, frame_number_, true, g.mesh.vertex_count)) vf = S.vtx.alloc(g.mesh.vertex_count);
                    uint32_t ifs = vf == RangeAlloc::kFail ? RangeAlloc::kFail : S.idx.alloc(last_cap);
                    if (vf != RangeAlloc::kFail && ifs == RangeAlloc::kFail && arena_grow(S, allocator_, frame_number_, false, last_cap)) ifs = S.idx.alloc(last_cap);
                    if (vf != RangeAlloc::kFail && ifs != RangeAlloc::kFail) {
                        it = S.arena.emplace(key, PartCullState::ArenaEntry{ vf, g.mesh.vertex_count, ifs, last_cap, frame_number_ }).first;
                        copies.push_back({ g.mesh.vertex_buffer, g.mesh.index_buffer,
                                           VkBufferCopy{ 0, VkDeviceSize(vf) * sizeof(Vertex), VkDeviceSize(g.mesh.vertex_count) * sizeof(Vertex) },
                                           VkBufferCopy{ 0, VkDeviceSize(ifs) * sizeof(uint32_t), VkDeviceSize(last_cap) * sizeof(uint32_t) } });
                    } else if (vf != RangeAlloc::kFail) S.vtx.release(vf, g.mesh.vertex_count);
                }
                if (it != S.arena.end()) { it->second.used = frame_number_; le = &it->second; }
            }
            if (!le) continue;
            uint32_t lf = od.lod >= 0 ? g.lod_first[od.lod] : 0u, lc = od.lod >= 0 ? g.lod_count[od.lod] : g.mesh.index_count;
            if (lf >= last_cap || lc > last_cap - lf) { lf = 0u; lc = std::min(g.mesh.index_count, last_cap); }
            PartCullState::PartIn& P = in[n];
            P.lo = glm::vec4(od.lo, 0.0f);
            P.hi = glm::vec4(od.hi, 0.0f);
            P.a = glm::uvec4(g.mesh.index_count, lf, lc, 0u);
            P.b = glm::uvec4(0u, 0u, 0u, 1u | (g.lod_levels > 0 ? 2u : 0u) | 8u);
            P.err = glm::vec4(float(od.lod), 0.0f, 0.0f, 0.0f);
            P.c = glm::uvec4(le->ifirst, le->vfirst, 0u, 0u);
            PartCullState::PartInst& I = inst[n];
            I.model = od.xf;
            I.prev_model = od.xf;
            I.color = od.consts[0]; I.emissive = od.consts[1]; I.tex_params = od.consts[2]; I.grass_params = od.consts[3];
            I.lod_fade = glm::vec4(fade_on ? od.fade : 0.0f, 0.0f, 0.0f, 0.0f);      // (an object part fading in or out by distance: objects.cpp)
            if (lg) ++lod_hist[od.lod + 1];
            ++n; ++nb;
        }
    }

    // ---- The sun map's casters (on the frames it is drawn: record_shadow_passes) ----
    uint32_t ns = 0;
    const bool shadow_frame = (frame_number_ & 1) == 0;
    if (shadow_frame) {
        const Frustum lf = extract_frustum(sun_->shadow_light_vp);
        for (const MeshPartGroup& G : groups) {
          if (ns >= PartCullState::kCap) break;
          if (!aabb_visible(lf, G.bmin, G.bmax)) continue;
          for (uint32_t gi = G.first; gi < G.first + G.count; ++gi) {
            if (ns >= PartCullState::kCap) break;
            const CastleMeshGpu* gp = parts[gi];
            const CastleMeshGpu& g = *gp;
            if (g.tex_albedo == -3) continue;
            if (scl_->ready && g.cl_part >= 0 && size_t(g.cl_part) < scl_->parts.size()) continue;
            if (!aabb_visible(lf, g.bmin, g.bmax)) continue;
            const bool car = !jeep_draw_.empty() && gp >= jeep_draw_.data() && gp < jeep_draw_.data() + jeep_draw_.size();
            PartCullState::PartIn& P = in[PartCullState::kCap + ns];
            P.lo = glm::vec4(g.bmin, 0.0f);
            P.hi = glm::vec4(g.bmax, 0.0f);
            // (by the camera's eye, at a looser tolerance than the camera's passes: part_lod.h shadow_scale)
            const int slod = part_lod_pick(g, fv.eye_pos, lod_scale, half_h, part_lod_shadow_tol());
            uint32_t sf = slod >= 0 ? g.lod_first[slod] : 0u, sc = slod >= 0 ? g.lod_count[slod] : g.mesh.index_count;
            const uint32_t scap = mesh_index_capacity(g.mesh);
            if (sf >= scap || sc > scap - sf) { sf = 0u; sc = std::min(g.mesh.index_count, scap); }      // (as above)
            P.a = glm::uvec4(g.mesh.index_count, sf, sc, 0u);
            P.b = glm::uvec4(0u, 0u, 0u, (!car && g.xf == g.xf_prev) ? 1u : 0u);
            P.err = glm::vec4(0.0f);
            P.c = glm::uvec4(0u);
            g.shadow_slot = ns;
            g.shadow_frame = frame_number_;
            ++ns;
        }
        }
    }
    if (lg && frame_number_ % 120 == 0) {
        log::infof("[part-cull] levels sent: whole %u, 1..8: %u %u %u %u %u %u %u %u", lod_hist[0], lod_hist[1], lod_hist[2], lod_hist[3],
                   lod_hist[4], lod_hist[5], lod_hist[6], lod_hist[7], lod_hist[8]);
        for (int k = 0; k < 10 && top[k].g; ++k) {
            const CastleMeshGpu& tg = *top[k].g;
            const float d = glm::distance(fv.eye_pos, glm::clamp(fv.eye_pos, tg.bmin, tg.bmax));
            log::infof("[part-cull]   top %d: %u tris (whole %u, level %d of %d), %.0f m off, %.1f m across, at (%.0f, %.0f, %.0f), albedo %d%s", k, top[k].tris,
                       tg.mesh.index_count / 3, top[k].lod + 1, tg.lod_levels, double(d), double(glm::length(tg.bmax - tg.bmin)),
                       double(0.5f * (tg.bmin.x + tg.bmax.x)), double(0.5f * (tg.bmin.y + tg.bmax.y)), double(0.5f * (tg.bmin.z + tg.bmax.z)), tg.tex_albedo,
                       tg.rock_piece >= 0 ? " (rock)" : "");
        }
    }
    if (n == 0 && ns == 0) return;
    if (n > 0) vmaFlushAllocation(allocator_, F.in_alloc, 0, VkDeviceSize(n) * sizeof(PartCullState::PartIn));
    if (ns > 0) vmaFlushAllocation(allocator_, F.in_alloc, VkDeviceSize(PartCullState::kCap) * sizeof(PartCullState::PartIn), VkDeviceSize(ns) * sizeof(PartCullState::PartIn));
    if (nb > 0) vmaFlushAllocation(allocator_, F.inst_alloc, 0, VkDeviceSize(n) * sizeof(PartCullState::PartInst));

    // ---- Counters to zero (after this slot's last draws read it), the copies, the selection, then the draws ----
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    vkCmdFillBuffer(cmd, F.cmd, 0, 64, 0u);
    vkCmdFillBuffer(cmd, F.scmd, 0, 64, 0u);
    if (!S.arena_grow_copies.empty()) {
        // (the arena grew this frame: its old contents first, then the parts' copies - some go into
        //  free ranges of the old part, so they are ordered after it)
        VkMemoryBarrier2 gb{};
        gb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        gb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        gb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        gb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        gb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        VkDependencyInfo gd{};
        gd.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        gd.memoryBarrierCount = 1; gd.pMemoryBarriers = &gb;
        vkCmdPipelineBarrier2(cmd, &gd);
        for (const auto& g : S.arena_grow_copies) {
            const VkBufferCopy rg{ 0, 0, g.bytes };
            vkCmdCopyBuffer(cmd, g.from, g.to, 1, &rg);
        }
        vkCmdPipelineBarrier2(cmd, &gd);
        S.arena_grow_copies.clear();
    }
    for (const Copy& c : copies) {
        vkCmdCopyBuffer(cmd, c.src_v, S.arena_vb, 1, &c.v);
        vkCmdCopyBuffer(cmd, c.src_i, S.arena_ib, 1, &c.i);
    }
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                       VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);

    static const bool no_occl = std::getenv("VIBE_NO_PART_OCCL") != nullptr;
    static const bool no_lod = std::getenv("VIBE_NO_PART_LOD") != nullptr || std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    static const bool no_far = std::getenv("VIBE_NO_PART_FARCUT") != nullptr;
    struct { glm::vec4 planes[6]; glm::vec4 cam; glm::vec4 params; glm::mat4 prev_vp; glm::vec4 hiz; glm::vec4 ext; } pc{};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipeline);
    if (n > 0) {
        for (int i = 0; i < 6; ++i) pc.planes[i] = fv.frustum.planes[i];
        pc.cam = glm::vec4(fv.eye_pos, lod_scale);
        // (occl_mode_: which pyramids this frame has - hiz_test.glsl, set by occlusion_begin in vegetation.cpp)
        const bool occl = !no_occl;
        pc.params = glm::vec4(float(n), occl ? occl_mode_ : 0.0f, no_lod ? 0.0f : 1.0f, lod_px);
        pc.prev_vp = veg_cull_prev_vp_;
        pc.hiz = glm::vec4(float(veg_hiz_w_), float(veg_hiz_h_), float(veg_hiz_mips_), no_far ? 0.0f : 1.0f);
        pc.ext = glm::vec4(float(PartCullState::kListC / 4), float(PartCullState::kListD / 4), 0.0f, 0.0f);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &F.set, 0, nullptr);
        vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, (n + 63) / 64, 1, 1);
    }
    if (ns > 0) {
        // The sun map: its box's planes; occlusion against last time's map when that is the latest one.
        const Frustum lf = extract_frustum(sun_->shadow_light_vp);
        for (int i = 0; i < 6; ++i) pc.planes[i] = lf.planes[i];
        glm::mat4 lvp(1.0f);
        glm::vec4 info(0.0f);
        const bool socc = shadow_occl_params(lvp, info);
        pc.cam = glm::vec4(fv.eye_pos, 0.0f);
        pc.params = glm::vec4(float(ns), socc ? 1.0f : 0.0f, 0.0f, 0.0f);
        pc.prev_vp = lvp;
        pc.hiz = info;
        pc.ext = glm::vec4(0.0f, 0.0f, 1.0f, float(PartCullState::kCap));
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &F.sset, 0, nullptr);
        vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, (ns + 63) / 64, 1, 1);
    }

    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);
    if (lg) {
        VkBufferCopy cp{ 0, 0, 64 };
        vkCmdCopyBuffer(cmd, F.cmd, F.rb, 1, &cp);
        VkBufferCopy sp{ 0, 64, 64 };
        if (ns > 0) vkCmdCopyBuffer(cmd, F.scmd, F.rb, 1, &sp);
        else vkCmdFillBuffer(cmd, F.rb, 64, 64, 0u);
        mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        vkCmdPipelineBarrier2(cmd, &dep);
        F.rb_written = true;
    }
    if (n > 0) {
        S.stamp = frame_number_;
        S.cur_cmd = F.cmd;
        S.batched = nb;
        S.batched_max = nb + nfade;
    }
    if (ns > 0) {
        S.shadow_stamp = frame_number_;
        S.cur_scmd = F.scmd;
    }
}

// draw_castle_meshes / the sun map: the part's command from cull_mesh_parts, if it has one.
bool VulkanEngine::part_cull_draw(VkCommandBuffer cmd, const CastleMeshGpu* gp, bool shadow) {
    if (!pcull_) return false;
    if (shadow) {
        if (pcull_->shadow_stamp != frame_number_ || gp->shadow_frame != frame_number_) return false;
        vkCmdDrawIndexedIndirect(cmd, pcull_->cur_scmd, 64 + VkDeviceSize(gp->shadow_slot) * sizeof(VkDrawIndexedIndirectCommand),
                                 1, sizeof(VkDrawIndexedIndirectCommand));
        return true;
    }
    if (pcull_->stamp != frame_number_) return false;
    if (gp->cull_frame != frame_number_) return false;
    if (gp->cull_slot & PartCullState::kBatchedBit) return true;          // (drawn by the batch: part_batch_draw)
    vkCmdDrawIndexedIndirect(cmd, pcull_->cur_cmd, 64 + VkDeviceSize(gp->cull_slot) * sizeof(VkDrawIndexedIndirectCommand),
                             1, sizeof(VkDrawIndexedIndirectCommand));
    return true;
}

// The end of draw_castle_meshes, camera passes: every batched part of the pass in one draw.
void VulkanEngine::part_batch_draw(VkCommandBuffer cmd, bool depth_only, const glm::mat4& vp, const glm::mat4& prev_vp) {
    if (!pcull_ || pcull_->stamp != frame_number_ || pcull_->batched == 0) return;
    PartCullState& S = *pcull_;
    const VkPipeline p = depth_only ? S.bp[0] : S.bp[S.batch_colour];
    if (!p) return;
    const PartCullState::PerFrame& F = S.fr[frame_number_ % kFrameOverlap];
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &S.arena_vb, &off);
    vkCmdBindIndexBuffer(cmd, S.arena_ib, 0, VK_INDEX_TYPE_UINT32);
    // (cam, prev_cam: the eye a part with a place of its own is drawn relative to - .w 1 when there is one; proj3: the
    //  projection's last column, which with vp's first three is projection x the view's rotation: state/rel_view.h)
    struct { glm::mat4 vp, prev_vp; glm::uvec4 addr; glm::vec4 cam, prev_cam, proj3; } pc{ vp, prev_vp,
        glm::uvec4(uint32_t(F.inst_addr & 0xFFFFFFFFull), uint32_t(F.inst_addr >> 32), 0u, 0u), glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f) };
    if (vp == current_frame_view_.vp) {
        const RelView& rv = rel_view(uint64_t(frame_number_), current_frame_view_.proj, current_frame_view_.view, current_frame_view_.inv_view, current_frame_view_.eye_pos, story_active());
        pc.cam = glm::vec4(rv.cam, 1.0f);
        pc.proj3 = current_frame_view_.proj[3];
        // (last frame's rotation: prev_vp's own first three columns - the same projection's last column)
        if (rv.prev_ok && prev_view_proj_valid_) pc.prev_cam = glm::vec4(rv.prev_cam, 1.0f);
    }
    vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(pc), &pc);
    vkCmdDrawIndexedIndirectCount(cmd, S.cur_cmd, depth_only ? PartCullState::kListD : PartCullState::kListC,
                                  S.cur_cmd, depth_only ? 48 : 44, S.batched_max, sizeof(VkDrawIndexedIndirectCommand));
    // (the caller goes on with its own pipeline)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_only ? depth_pipeline_ : world_pipeline());
}

// ---- Shadow-caster occlusion: the sun map's MAX pyramid ----

// Made / re-made at the start of the frame's culls (cull_static_clusters), before anything binds the
// sets it changes: the static clusters' sun selection reads it at its binding 3.
template <class PS>
static void spyr_destroy(VkDevice dev, VmaAllocator al, PS& S) {
    for (auto& v : S.spyr_mip) if (v) { vkDestroyImageView(dev, v, nullptr); v = VK_NULL_HANDLE; }
    if (S.spyr_arr) { vkDestroyImageView(dev, S.spyr_arr, nullptr); S.spyr_arr = VK_NULL_HANDLE; }
    if (S.spyr) { vmaDestroyImage(al, S.spyr, S.spyr_alloc); S.spyr = VK_NULL_HANDLE; }
    if (S.spyr_pool) { vkDestroyDescriptorPool(dev, S.spyr_pool, nullptr); S.spyr_pool = VK_NULL_HANDLE; }
    S.spyr_frame = ~0ull;
    S.spyr_src = VK_NULL_HANDLE;
}

VkImageView VulkanEngine::shadow_occl_view() const {
    return pcull_ ? pcull_->spyr_arr : VK_NULL_HANDLE;
}

bool VulkanEngine::shadow_occl_params(glm::mat4& light_vp, glm::vec4& info) const {
    if (kNoShadowOccl || !pcull_ || !pcull_->spyr_arr || pcull_->spyr_frame == ~0ull) return false;
    const PartCullState& S = *pcull_;
    // (the latest map only: built at the last redraw - two frames ago at most)
    if (frame_number_ < S.spyr_frame || frame_number_ - S.spyr_frame > 2) return false;
    light_vp = S.spyr_vp;
    // (the box's depth range: its projection's z row has length 1 / range - orthographic, rotation in the view)
    const float zr = glm::length(glm::vec3(S.spyr_vp[0][2], S.spyr_vp[1][2], S.spyr_vp[2][2]));
    info = glm::vec4(float(S.spyr_w), float(S.spyr_h), float(S.spyr_mips), zr > 1e-9f ? 1.0f / zr : 1000.0f);
    return true;
}

void VulkanEngine::build_shadow_pyramid(VkCommandBuffer cmd) {
    if (kNoShadowOccl || !pcull_ || !pcull_->spyr || !veg_hiz_pipeline_) return;
    PartCullState& S = *pcull_;
    if (S.spyr_src != sun_->shadow_view || S.spyr_dim != sun_->shadow_dim) return;     // (re-made at the next frame's start)
    // The map was just drawn and turned to SHADER_READ_ONLY; last time's culls read the pyramid.
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    mb.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_hiz_pipeline_);
    uint32_t sw = uint32_t(sun_->shadow_dim), sh = uint32_t(sun_->shadow_dim);
    for (uint32_t m = 0; m < S.spyr_mips; ++m) {
        const uint32_t dw = std::max(1u, S.spyr_w >> m), dh = std::max(1u, S.spyr_h >> m);
        int32_t info[4] = { m == 0 ? 3 : 0, int32_t(sw), int32_t(sh), 0 };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_hiz_layout_, 0, 1, &S.spyr_set[m], 0, nullptr);
        vkCmdPushConstants(cmd, veg_hiz_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, info);
        vkCmdDispatch(cmd, (dw + 7) / 8, (dh + 7) / 8, 1);
        vkCmdPipelineBarrier2(cmd, &dep);
        sw = dw; sh = dh;
    }
    S.spyr_vp = sun_->shadow_light_vp;
    S.spyr_frame = frame_number_;
}

// At the start of the frame's culls (cull_static_clusters), before anything of this frame binds the
// sets it writes: the pyramid made or re-made for the sun map's size, the static clusters' sun
// selection pointed at it.
void VulkanEngine::shadow_pyramid_prepare() {
    if (kNoShadowOccl || !sun_ || !sun_->shadow_view || !sun_->shadow_image || !veg_hiz_pipeline_ || !veg_hiz_set_layout_ || !veg_hiz_sampler_) return;
    if (!pcull_) pcull_ = new PartCullState();
    PartCullState& S = *pcull_;
    if (S.spyr && S.spyr_src == sun_->shadow_view && S.spyr_dim == sun_->shadow_dim) return;
    // (first time, or the shadow map was made anew: rare - the sets may be in use by frames in flight)
    vkDeviceWaitIdle(device_);
    spyr_destroy(device_, allocator_, S);
    const uint32_t dim = uint32_t(sun_->shadow_dim);
    S.spyr_w = std::max(1u, (dim + 1) / 2);
    S.spyr_h = S.spyr_w;
    S.spyr_mips = 1;
    for (uint32_t m = S.spyr_w; m > 1; m >>= 1) ++S.spyr_mips;
    S.spyr_mips = std::min(S.spyr_mips, PartCullState::kSpyrMaxMips);
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R32_SFLOAT;
    ici.extent = { S.spyr_w, S.spyr_h, 1 };
    ici.mipLevels = S.spyr_mips; ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &S.spyr, &S.spyr_alloc, nullptr), "shadow pyramid");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = S.spyr;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_R32_SFLOAT;
    for (uint32_t m = 0; m < S.spyr_mips; ++m) {
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &S.spyr_mip[m]), "shadow pyramid mip");
    }
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, S.spyr_mips, 0, 1 };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &S.spyr_arr), "shadow pyramid view");
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        VkImageMemoryBarrier2 b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        b.srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.image = S.spyr;
        b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, S.spyr_mips, 0, 1 };
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cb, &dep);
    });
    // The build's sets (hiz_build.comp's layout, vegetation.cpp): level 0 reads the map itself.
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, PartCullState::kSpyrMaxMips },
                                   { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * PartCullState::kSpyrMaxMips } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = PartCullState::kSpyrMaxMips; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &S.spyr_pool), "shadow pyramid pool");
    for (uint32_t m = 0; m < S.spyr_mips; ++m) {
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = S.spyr_pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &veg_hiz_set_layout_;
        vk_check(vkAllocateDescriptorSets(device_, &dai, &S.spyr_set[m]), "shadow pyramid set");
        VkDescriptorImageInfo di0{ veg_hiz_sampler_, sun_->shadow_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo di1{ VK_NULL_HANDLE, S.spyr_mip[m > 0 ? m - 1 : 0], VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo di2{ VK_NULL_HANDLE, S.spyr_mip[m], VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w[3]{};
        for (int k = 0; k < 3; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = S.spyr_set[m]; w[k].dstBinding = uint32_t(k); w[k].descriptorCount = 1;
        }
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[0].pImageInfo = &di0;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;          w[1].pImageInfo = &di1;
        w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;          w[2].pImageInfo = &di2;
        vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);
    }
    S.spyr_src = sun_->shadow_view;
    S.spyr_dim = sun_->shadow_dim;
    S.spyr_frame = ~0ull;
    // The static clusters' sun selection: binding 3 = this pyramid (not yet bound this frame; the
    // rocks' sets that write_cluster_hiz_binding also writes are, so not through it).
    if (scl_ && scl_->set_shadow) {
        VkDescriptorImageInfo si{ veg_hiz_sampler_, S.spyr_arr, VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet sw{};
        sw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sw.dstSet = scl_->set_shadow; sw.dstBinding = 3; sw.descriptorCount = 1;
        sw.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sw.pImageInfo = &si;
        vkUpdateDescriptorSets(device_, 1, &sw, 0, nullptr);
    }
    log::infof("[shadow-occl] sun map pyramid %u x %u, %u levels", S.spyr_w, S.spyr_h, S.spyr_mips);
}

}  // namespace vibe
