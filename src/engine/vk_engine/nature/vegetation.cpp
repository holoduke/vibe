// GPU-driven vegetation + rocks ("open world" scale).
//
//   * Archetypes (pine / broadleaf / bush / rock variants) each carry a
//     4-level LOD chain, packed into ONE vertex + index buffer.
//   * Every instance on the whole 2 km map lives in a GPU buffer. Each
//     frame veg_cull.comp frustum-culls all of them, picks a LOD from the
//     projected size (dithered per instance), drops sub-pixel ones and
//     compacts survivors into per-(archetype, LOD) buckets, bumping the
//     matching VkDrawIndexedIndirectCommand. One vkCmdDrawIndexedIndirect
//     then draws everything - depth prepass and colour pass.
//   * Ray-traced shadows / GI: the instances nearest the camera are added
//     to the TLAS as instances of a per-archetype BLAS (LOD1 geometry).
//
// Cost scales with what's on screen, not with how much is placed: tens of
// thousands of trees cost a few hundred K triangles because everything
// past ~60 m is 20-100 triangles and anything below a pixel is skipped.

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/vk_engine/state/cluster_draw.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include <meshoptimizer.h>
#include "engine/log.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "engine/physics_world.h"
#include "engine/vk_engine/prim_stats.h"
#include "engine/veg_lod.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

// The trees' and bushes' triangle budget (2026-12-01; veg_cull.comp lod2.x): at most this many triangles per
// pixel of a crown's disc on the screen. VIBE_VEG_TRI_PX=<n> (0: none - only the detail curve).
static float veg_tri_budget() {
    static const float v = std::getenv("VIBE_VEG_TRI_PX") ? std::max(0.0f, float(std::atof(std::getenv("VIBE_VEG_TRI_PX")))) : 1.0f;
    return v;
}

namespace {
VkBuffer make_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage,
                     bool host, VmaAllocation& alloc, void** mapped) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = std::max<VkDeviceSize>(size, 16);
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host) aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                          VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocationInfo ai{};
    vk_check(vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai), "veg buffer");
    if (mapped) *mapped = ai.pMappedData;
    return b;
}
}  // namespace

void VulkanEngine::init_vegetation_data(const Heightmap& hm) {
    load_paint();                                   // painted presets steer the placement
    const WorldPropParams wp = veg_place_params();
    const auto tv0 = std::chrono::steady_clock::now();
    veg_arch_ = build_veg_archetypes(0xF0E57);
    const auto tv1 = std::chrono::steady_clock::now();
    std::vector<collision::AABB> cols;
    WorldPropStats st{};
    veg_inst_cpu_ = place_vegetation(hm, &castle_road_, wp, veg_arch_, cols, st);
    leaf_prep_start();                              // (2026-12-04: the leaf atlas + the tree impostors, 2.5 s on workers - begun here and not at init_textures, which waited for it. After the placement: begun before it, the two fought for the cores and the placement took 1.4 s instead of 0.2)
    veglod::give_home_reaches(veg_inst_cpu_, veg_arch_);      // (the home tile's woods thin with distance as the streamed ones do)
    garden_instances(veg_inst_cpu_);                 // the buildings' planters and pots (garden_world.cpp)
    log::infof("[init] veg archetypes %.0f ms, placement %.0f ms",
               std::chrono::duration<double, std::milli>(tv1 - tv0).count(),
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tv1).count());
    veg_col_begin_ = world_.aabbs.size();
    veg_col_count_ = cols.size();
    for (const auto& a : cols) world_.aabbs.push_back(a);

    // Merge every archetype's LODs into one VB/IB; build the indirect
    // template (one command per archetype x LOD).
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    veg_cmd_template_.clear();
    veg_lod_ranges_.clear();
    std::vector<uint32_t> per_arch(veg_arch_.size(), 0);
    for (const auto& vi : veg_inst_cpu_) per_arch[size_t(vi.rot_arch_phase.y + 0.5f)]++;
    for (size_t a = 0; a < per_arch.size(); ++a) per_arch[a] += wv_quota(a);      // room for the world's trees (veg_stream.cpp)
    uint32_t vis_base = 0;
    size_t tris_lod[kVegLods]{};
    veg_has_imp_.assign(veg_arch_.size(), 0);
    for (size_t a = 0; a < veg_arch_.size(); ++a) {
        // LOD 4 = impostor card for trees (procedural silhouette in
        // cube.frag): one quad, local x = u * half width, y = v * height;
        // the normal slot carries (u, v, kind) and uv.y = 5 (material).
        game::LevelMesh imp;
        const int sp = veg_arch_[a].species;
        if (sp <= 1 && !veg_arch_[a].lods[0].verts.empty()) {
            // (a square facing the camera over the sphere the tree was baked in: veg.vert)
            float cy = 0.0f, rcap = 1.0f;
            veg_impostor_frame(veg_arch_[a].lods[0], cy, rcap);
            const float kind = (sp == 0) ? 1.0f : 2.0f;
            const float us[4] = { -1.0f, 1.0f, 1.0f, -1.0f }, vs[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
            for (int k = 0; k < 4; ++k)
                imp.verts.push_back({ glm::vec3(us[k], vs[k], rcap),
                                      glm::vec3(cy, kind, 0.0f), 0.0f, 5.0f });
            imp.idx = { 0, 1, 2, 0, 2, 3 };
            veg_has_imp_[a] = 1;
        }
        // Rocks: also as a cluster hierarchy (seamless detail per part of the rock).
        if (veg_cluster_meshes_.size() != veg_arch_.size()) veg_cluster_meshes_.assign(veg_arch_.size(), ClusterMesh{});
        if (veg_arch_[a].species == 3 && !std::getenv("VIBE_NO_CLUSTERS")) {
            const auto& src = veg_arch_[a].lods[0];
            std::vector<Vertex> cv(src.verts.size());
            for (size_t k = 0; k < cv.size(); ++k) cv[k] = { src.verts[k].p, src.verts[k].n, glm::vec2(src.verts[k].u, src.verts[k].v) };
            veg_cluster_meshes_[a] = build_cluster_mesh_cached(cv.data(), cv.size(), src.idx.data(), src.idx.size());
            const ClusterMesh& cm = veg_cluster_meshes_[a];
            if (!cm.clusters.empty())
                log::infof("[cluster] rock archetype %zu: %u tris -> %zu clusters in %d levels (coarsest %u tris)",
                           a, cm.base_tris, cm.clusters.size(), cm.levels, cm.coarsest_tris);
        }
        static_assert(kVegDrawLods == veglod::kDrawBuckets + 1 && veglod::kLastBuilt == 2 * (kVegLods - 1), "draw buckets: the built meshes are the even ones up to kLastBuilt");
        size_t par_vb = 0, par_ib = 0, par_split = 0;      // the built mesh before an in-between bucket: where its vertices and indices lie
        for (int l = 0; l < kVegDrawLods; ++l) {
            // A FILTERED BUCKET (the odd ones, and those past the coarsest built mesh; engine/veg_lod.h kDrawBuckets): the triangles of the finer
            // built mesh whose element has a priority up to this bucket's detail - a second index
            // list over that mesh's vertices. Trees and bushes only (a rock has no elements).
            if (l < veglod::kDrawBuckets && veglod::bucket_filtered(l)) {
                const auto& pm = veg_arch_[a].lods[veglod::bucket_mesh(l)];
                VkDrawIndexedIndirectCommand c{};
                c.firstIndex = uint32_t(idx.size());
                c.vertexOffset = int32_t(par_vb);
                c.firstInstance = vis_base;
                vis_base += per_arch[a];
                uint32_t card_start = 0xFFFFFFFFu;
                if (sp <= 2 && !pm.idx.empty()) {
                    const float thr = veglod::kDrawDetail[l];
                    const size_t n_par = pm.idx.size();
                    for (size_t t = 0; t + 2 < n_par; t += 3) {
                        if (t == par_split && par_split < n_par) card_start = uint32_t(idx.size()) - c.firstIndex;
                        float pr = -1.0f;
                        for (int k = 0; k < 3; ++k) {
                            const Vertex& v = verts[par_vb + idx[par_ib + t + size_t(k)]];
                            pr = std::max(pr, veglod::element_priority(v.uv.x, v.uv.y));
                        }
                        if (pr > thr) continue;
                        for (int k = 0; k < 3; ++k) { const uint32_t i = idx[par_ib + t + size_t(k)]; idx.push_back(i); }
                    }
                    if (par_split < n_par && card_start == 0xFFFFFFFFu) card_start = uint32_t(idx.size()) - c.firstIndex;
                }
                c.indexCount = uint32_t(idx.size()) - c.firstIndex;
                veg_cmd_template_.push_back(c);
                veg_lod_ranges_.push_back({ uint32_t(par_vb), uint32_t(pm.verts.size()), c.firstIndex, c.indexCount,
                                            (card_start != 0xFFFFFFFFu && card_start < c.indexCount) ? card_start : 0xFFFFFFFFu, pm.card_cell });
                continue;
            }
            const auto& m = (l < veglod::kDrawBuckets) ? veg_arch_[a].lods[l / 2] : imp;
            par_vb = verts.size(); par_ib = idx.size();
            par_split = (m.card_index_start != 0xFFFFFFFFu && m.card_index_start < m.idx.size()) ? m.card_index_start : m.idx.size();
            VkDrawIndexedIndirectCommand c{};
            c.indexCount = uint32_t(m.idx.size());
            c.instanceCount = 0;
            c.firstIndex = uint32_t(idx.size());
            c.vertexOffset = int32_t(verts.size());
            c.firstInstance = vis_base;
            vis_base += per_arch[a];
            veg_cmd_template_.push_back(c);
            veg_lod_ranges_.push_back({ uint32_t(verts.size()), uint32_t(m.verts.size()),
                                        uint32_t(idx.size()), uint32_t(m.idx.size()),
                                        m.card_index_start, m.card_cell });
            // Triangle and vertex order for the GPU (meshoptimizer): triangles
            // that share vertices follow each other, vertices lie in the order
            // they are first used. Same mesh, fewer vertex-shader runs and
            // cache misses - these meshes are drawn thousands of times, twice.
            std::vector<uint32_t> oi = m.idx;
            std::vector<uint32_t> remap(m.verts.size());
            for (size_t k = 0; k < remap.size(); ++k) remap[k] = uint32_t(k);
            if (!m.verts.empty() && oi.size() >= 3) {
                // (the leaf cards are a second range that must stay behind the opaque part)
                const size_t split = (m.card_index_start != 0xFFFFFFFFu && m.card_index_start < oi.size()) ? m.card_index_start : oi.size();
                if (split >= 3) meshopt_optimizeVertexCache(oi.data(), m.idx.data(), split, m.verts.size());
                if (oi.size() - split >= 3) meshopt_optimizeVertexCache(oi.data() + split, m.idx.data() + split, oi.size() - split, m.verts.size());
                meshopt_optimizeVertexFetchRemap(remap.data(), oi.data(), oi.size(), m.verts.size());
                for (uint32_t& i : oi) i = remap[i];
            }
            {
                const size_t vb = verts.size();
                verts.resize(vb + m.verts.size());
                for (size_t k = 0; k < m.verts.size(); ++k) {
                    const auto& v = m.verts[k];
                    const uint32_t dst = remap[k] == ~0u ? uint32_t(k) : remap[k];      // (unused vertices keep a slot)
                    verts[vb + dst] = { v.p, v.n, glm::vec2(v.u, v.v) };
                }
            }
            idx.insert(idx.end(), oi.begin(), oi.end());
            if (l < veglod::kDrawBuckets) tris_lod[l / 2] += m.idx.size() / 3;
        }
    }
    veg_mesh_ = create_mesh_from_data(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                      verts.data(), uint32_t(verts.size()),
                                      idx.data(), uint32_t(idx.size()));
    // Clustered archetypes (rocks with a cluster hierarchy): their instances
    // go to the end of the list - the ordinary cull pass stops before them,
    // cluster_cull.comp handles them. Each gets a slot of its own in the
    // visible list (veg.vert reads the instance through it).
    {
        auto clustered = [&](const VegInstance& vi) {
            const size_t a = size_t(vi.rot_arch_phase.y + 0.5f);
            return a < veg_cluster_meshes_.size() && !veg_cluster_meshes_[a].clusters.empty();
        };
        const auto mid = std::stable_partition(veg_inst_cpu_.begin(), veg_inst_cpu_.end(),
                                               [&](const VegInstance& vi) { return !clustered(vi); });
        veg_cluster_first_ = uint32_t(mid - veg_inst_cpu_.begin());
        veg_cluster_count_ = uint32_t(veg_inst_cpu_.end() - mid);
        wv_insert_pool();
        cl_->vis_base = vis_base;
        vis_base += veg_cluster_count_;
    }
    veg_count_ = uint32_t(veg_inst_cpu_.size());
    veg_vis_capacity_ = std::max(vis_base, 1u);

    const VkBufferUsageFlags ssbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    void* mp = nullptr;
    veg_inst_buf_ = make_buffer(allocator_, sizeof(VegInstance) * std::max<size_t>(veg_count_, 1), ssbo,
                                true, veg_inst_alloc_, &mp);
    if (mp && veg_count_) std::memcpy(mp, veg_inst_cpu_.data(), sizeof(VegInstance) * veg_count_);
    veg_inst_mapped_ = mp;   // blast_vegetation() zeroes destroyed instances here
    vmaFlushAllocation(allocator_, veg_inst_alloc_, 0, VK_WHOLE_SIZE);
    veg_vis_buf_ = make_buffer(allocator_, sizeof(uint32_t) * veg_vis_capacity_, ssbo, false,
                               veg_vis_alloc_, nullptr);
    veg_fade_buf_ = make_buffer(allocator_, sizeof(float) * veg_vis_capacity_, ssbo, false,
                                veg_fade_alloc_, nullptr);
    create_veg_hiz();
    veg_ind_buf_ = make_buffer(allocator_, sizeof(VkDrawIndexedIndirectCommand) * veg_cmd_template_.size(),
                               ssbo | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               false, veg_ind_alloc_, nullptr);
    std::vector<glm::vec4> ainfo;
    int rock_variant = 0;
    int imp_row = 0;       // (the row of tiles in the impostor atlas: in the order of bake_veg_impostors)
    for (size_t a = 0; a < veg_arch_.size(); ++a) {
        const bool rock = veg_arch_[a].species == 3;
        // Rocks: .z = -(variant + 1) (cube.frag derives the shape parameters
        // of the per-pixel detail from it).
        ainfo.push_back(glm::vec4(veg_arch_[a].radius, veg_arch_[a].height * 0.5f,
                                  // (+100 = sculpted and baked in Blender: detail comes from its texture)
                                  rock ? -float(++rock_variant + (veg_arch_[a].baked >= 0 ? 100 : 0)) : (veg_has_imp_[a] ? float(++imp_row) : 0.0f),
                                  float(veg_arch_[a].species)));
    }
    veg_arch_buf_ = make_buffer(allocator_, sizeof(glm::vec4) * ainfo.size(), ssbo, true, veg_arch_alloc_, &mp);
    if (mp) std::memcpy(mp, ainfo.data(), sizeof(glm::vec4) * ainfo.size());
    vmaFlushAllocation(allocator_, veg_arch_alloc_, 0, VK_WHOLE_SIZE);
    init_cluster_draw();

    // Descriptor set (set 1): instances, visible list, indirect, arch info.
    VkDescriptorSetLayoutBinding b[6]{};
    for (uint32_t i = 0; i < 6; ++i) {
        b[i].binding = i;
        b[i].descriptorType = (i == 4) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                       : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 6; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &veg_set_layout_), "veg set layout");
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 },
                                   { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = 1; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &veg_pool_), "veg pool");
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = veg_pool_; dai.descriptorSetCount = 1; dai.pSetLayouts = &veg_set_layout_;
    vk_check(vkAllocateDescriptorSets(device_, &dai, &veg_set_), "veg set");
    VkDescriptorBufferInfo bi[5] = {
        { veg_inst_buf_, 0, VK_WHOLE_SIZE }, { veg_vis_buf_, 0, VK_WHOLE_SIZE },
        { veg_ind_buf_, 0, VK_WHOLE_SIZE },  { veg_arch_buf_, 0, VK_WHOLE_SIZE },
        { veg_fade_buf_, 0, VK_WHOLE_SIZE } };
    const uint32_t bmap[5] = { 0, 1, 2, 3, 5 };
    VkWriteDescriptorSet w[4 + 1]{};
    for (uint32_t i = 0; i < 5; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = veg_set_; w[i].dstBinding = bmap[i]; w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(device_, 5, w, 0, nullptr);
    write_veg_hiz_binding();

    log::infof("[veg] %d old-growth trees", st.old);
    log::infof("[veg] %d river-bank shrubs", st.river_shrubs);
    log::infof("[veg] %u instances (%d pines, %d broadleaf, %d bushes, %d rock formations, "
               "%d boulders), %zu archetypes; LOD tris per archetype avg %zu/%zu/%zu/%zu",
               veg_count_, st.pines, st.broadleaf, st.bushes, st.formations, st.boulders,
               veg_arch_.size(), tris_lod[0] / veg_arch_.size(), tris_lod[1] / veg_arch_.size(),
               tris_lod[2] / veg_arch_.size(), tris_lod[3] / veg_arch_.size());
}

void VulkanEngine::init_vegetation_pipelines() {
    if (!veg_set_layout_) return;
    const std::string sd = VIBE_SHADER_DIR;
    veg_vert_module_ = vkpipe::load_shader_module(device_, sd + "/veg.vert.spv");
    veg_cull_module_ = vkpipe::load_shader_module(device_, sd + "/veg_cull.comp.spv");

    VkPushConstantRange pc{};
    pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
                    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
                    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    pc.size = sizeof(PushConstants);
    VkDescriptorSetLayout sets[2] = { scene_desc_set_layout_, veg_set_layout_ };
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 2; plci.pSetLayouts = sets;
    plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pc;
    vk_check(vkCreatePipelineLayout(device_, &plci, nullptr, &veg_layout_), "veg layout");

    VkPushConstantRange cpc{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 224 };
    VkPipelineLayoutCreateInfo cplci = plci;
    cplci.pPushConstantRanges = &cpc;
    vk_check(vkCreatePipelineLayout(device_, &cplci, nullptr, &veg_cull_layout_), "veg cull layout");
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = veg_cull_module_;
    cci.stage.pName = "main";
    cci.layout = veg_cull_layout_;
    vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &veg_cull_pipeline_),
             "veg cull pipeline");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = veg_vert_module_;
    cfg.frag = frag_module_;
    cfg.layout = veg_layout_;
    cfg.color_formats = { scene_color_format_, motion_vec_format_, gbuffer0_format_, gbuffer1_format_ };
    cfg.depth_format = depth_format_;
    VkVertexInputBindingDescription vb{ 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
    cfg.vbindings = { vb };
    VkVertexInputAttributeDescription a0{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, position)) };
    VkVertexInputAttributeDescription a1{ 1, 0, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, normal)) };
    VkVertexInputAttributeDescription a2{ 2, 0, VK_FORMAT_R32G32_SFLOAT, uint32_t(offsetof(Vertex, uv)) };
    cfg.vattrs = { a0, a1, a2 };
    cfg.cull = VK_CULL_MODE_NONE;       // leaf cards are seen from both sides
    vkpipe::build_graphics_pipeline_startup(device_, cfg, &veg_color_pipeline_);       // (set at the end of init: vk_pipelines.h "the start's own builds")
    if (frag_gbuf_module_) {
        auto g = cfg; g.frag = frag_gbuf_module_;
        // The depth pre-pass has already laid down exactly these surfaces (same
        // vertex shader, `invariant gl_Position`): draw only the pixels that
        // ARE them. Before, every cut-out leaf pixel and every pixel of a
        // fading LOD ran the whole material shader up to its discard.
        if (!std::getenv("VIBE_VEG_NO_EQ")) { g.depth_compare = VK_COMPARE_OP_EQUAL; g.depth_write = false; }
        vkpipe::build_graphics_pipeline_startup(device_, g, &veg_gbuf_pipeline_);
    }
    auto d = cfg;
    veg_depth_frag_module_ = vkpipe::load_shader_module(device_, sd + "/veg_depth.frag.spv");
    d.frag = veg_depth_frag_module_;
    d.color_formats.clear();
    d.color_attachment_count = 0;
    d.depth_compare = VK_COMPARE_OP_LESS;
    vkpipe::build_graphics_pipeline_startup(device_, d, &veg_depth_pipeline_);
    // The far cards write the baked tree's own depth: their own pre-pass shader.
    veg_imp_depth_frag_module_ = vkpipe::load_shader_module(device_, sd + "/veg_imp_depth.frag.spv");
    if (veg_imp_depth_frag_module_) { d.frag = veg_imp_depth_frag_module_; veg_imp_depth_pipeline_ = vkpipe::build_graphics_pipeline(device_, d); }
    log::info("[veg] cull + draw pipelines built");
}

void VulkanEngine::cull_vegetation(VkCommandBuffer cmd) {
    if (!veg_cull_pipeline_ || veg_count_ == 0) return;
    wv_update(current_frame_view_.eye_pos);          // the world's trees around the camera (veg_stream.cpp)
    // Previous frame's indirect / vertex reads must be done before reset.
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    vkCmdUpdateBuffer(cmd, veg_ind_buf_, 0,
                      sizeof(VkDrawIndexedIndirectCommand) * veg_cmd_template_.size(),
                      veg_cmd_template_.data());
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);

    const FrameView& fv = current_frame_view_;
    // (the depth pyramids, the camera-cut test and the occlusion mode: occlusion_begin, earlier this frame)
    struct { glm::vec4 planes[6]; glm::vec4 cam; glm::vec4 params; glm::mat4 prev_vp; glm::vec4 hiz; glm::vec4 lod2; } pc{};
    // (veg_cull.comp: the trees' triangle budget; the hooks of engine/veg_lod.h; the camera's height
    //  as the streamed woods count it - veg_stream.cpp eye_h - for the trees' reach)
    pc.lod2 = glm::vec4(veg_tri_budget(), float(veglod::hook_force_lod() + 1),
                        float((veglod::hook_colours() ? 1 : 0) | (veglod::hook_no_fade() ? 2 : 0) | (veglod::hook_old_buckets() ? 4 : 0) | 8 | (veglod::hook_seven_buckets() ? 16 : 0)),      // (8: this program has veglod::kDrawBuckets = 9 ranges + the card - veg_cull.comp kLods)
                        std::max(current_frame_view_.eye_pos.y - rt_.water_level - 60.0f, 0.0f));
    for (int i = 0; i < 6; ++i) pc.planes[i] = fv.frustum.planes[i];
    // Detail is chosen for the OUTPUT resolution (the upscaler reconstructs
    // to it), not the internal render resolution.
    const float ppr = float(swapchain_extent_.height) / (2.0f * std::tan(glm::radians(80.0f) * 0.5f));
    pc.cam = glm::vec4(fv.eye_pos, ppr);
    const uint32_t regular = veg_cluster_count_ ? veg_cluster_first_ : veg_count_;     // (clustered rocks: cull_clusters)
    pc.params = glm::vec4(float(regular), std::min(object_far_, rt_.tree_draw_distance), std::max(0.25f, rt_.veg_lod_bias) * veg_lod_res_scale(),
                          occl_mode_);
    pc.prev_vp = veg_cull_prev_vp_;
    pc.hiz = glm::vec4(float(veg_hiz_w_), float(veg_hiz_h_), float(veg_hiz_mips_), glm::clamp(rt_.tree_impostor_px, 7.0f, 64.0f) * pc.params.z);   // .w: the size at which a tree becomes its card - in pixels of the OUTPUT, whatever the detail setting (the shader's measure carries that factor)
    // VIBE_LOG_VEGLOD=1: once a second, what the cull shader decides - counted here with the same
    // numbers (engine/veg_lod.h; the frustum, not the occlusion test): trees and bushes per level,
    // how many are blending with their card or fading in / out, how many changed level since the
    // last line, and how many plants of the streamed woods came or went while in sight ("pops").
    if (veglod::hook_log()) {
        static auto t_last = std::chrono::steady_clock::now();
        static std::vector<uint8_t> was;
        const auto t_now = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(t_now - t_last).count() > 1.0f) {
            t_last = t_now;
            if (was.size() != veg_count_) was.assign(veg_count_, 0xFF);
            uint32_t n_lvl[5]{}, n_blend = 0, n_fade = 0, n_change = 0;
            double tris = 0.0, tris_sp[3] = {};
            uint32_t n_sp[3][5] = {};
            const float scale = ppr * pc.params.z, far_m = pc.params.y;
            for (uint32_t i = 0; i < regular; ++i) {
                const VegInstance& v = veg_inst_cpu_[i];
                const size_t a = size_t(veglod::decode_arch(v.rot_arch_phase.y));
                uint8_t code = 0xFF;
                if (v.pos_scale.w > 0.0f && a < veg_arch_.size() && veg_arch_[a].species <= 2) {
                    const float ysq = v.rot_arch_phase.w > 0.0f ? v.rot_arch_phase.w : 1.0f;
                    const glm::vec3 c = glm::vec3(v.pos_scale) + glm::vec3(0.0f, veg_arch_[a].height * 0.5f * v.pos_scale.w * ysq, 0.0f);
                    const float r = veg_arch_[a].radius * v.pos_scale.w * std::max(ysq, 1.0f) + 0.6f;
                    const float d = glm::distance(c, fv.eye_pos);
                    bool in = d <= far_m + r;
                    for (int p = 0; p < 6 && in; ++p) in = glm::dot(glm::vec3(pc.planes[p]), c) + pc.planes[p].w >= -r;
                    if (in) {
                        const float px0 = r / std::max(d, 0.1f) * scale;
                        const float keep = veglod::keep_number(v.rot_arch_phase.z, v.pos_scale.x, v.pos_scale.z);
                        float pres = std::min(veglod::presence_size(keep, px0), veglod::presence_far(keep, d, far_m));
                        pres = std::min(pres, veglod::presence_reach(veglod::decode_reach(v.rot_arch_phase.y), std::max(d, pc.lod2.w)));
                        if (veglod::hook_no_fade()) pres = (px0 < 0.9f + 0.7f * keep || keep < veglod::smoothstep(0.8f * far_m, far_m, d)) ? 0.0f : 1.0f;
                        if (veglod::hide_steps(pres) < 32) {
                            const float px = px0 * veglod::inst_dither(v.rot_arch_phase.z);
                            const float full = float(veg_cmd_template_[a * kVegDrawLods].indexCount) / 3.0f;
                            const int lvl = veglod::detail_bucket(veglod::tree_detail(px, veg_arch_[a].species == 2, veg_tri_budget(), full));
                            const veglod::CardBlend b = veglod::card_blend(px, pc.hiz.w, veg_has_imp_[a] != 0);
                            code = uint8_t(b.card && !b.mesh ? veglod::kCardLevel : lvl);
                            ++n_lvl[code];
                            if (b.card && b.mesh) ++n_blend;
                            if (pres < 1.0f) ++n_fade;
                            int db = veglod::hook_old_buckets() ? veglod::bucket_of_level(lvl) : veglod::draw_bucket(veglod::tree_detail(px, veg_arch_[a].species == 2, veg_tri_budget(), full));
                            if (veglod::hook_seven_buckets()) db = std::min(db, veglod::kLastBuilt);
                            tris += code == veglod::kCardLevel ? 2.0 : double(veg_cmd_template_[a * kVegDrawLods + size_t(db)].indexCount) / 3.0;
                            ++n_sp[veg_arch_[a].species][code];
                            tris_sp[veg_arch_[a].species] += code == veglod::kCardLevel ? 2.0 : double(veg_cmd_template_[a * kVegDrawLods + size_t(db)].indexCount) / 3.0;
                            if (b.card && b.mesh) tris += 2.0;
                        }
                    }
                }
                if (was[i] != 0xFF && code != 0xFF && was[i] != code) ++n_change;
                was[i] = code;
            }
            log::infof("[veglod] in the view: %u whole, %u / %u / %u thinned, %u cards (%u blending mesh + card, %u fading in or out); %u changed level; %u pops; at most %.2f M triangles submitted; eye (%.0f, %.0f, %.0f)",
                       n_lvl[0], n_lvl[1], n_lvl[2], n_lvl[3], n_lvl[4], n_blend, n_fade, n_change, veglod::g_pops.exchange(0), tris * 1e-6,
                       double(fv.eye_pos.x), double(fv.eye_pos.y), double(fv.eye_pos.z));
            static const char* kSp[3] = { "conifers", "leaf trees", "bushes" };
            for (int sp = 0; sp < 3; ++sp)
                log::infof("[veglod]   %s: %u whole, %u / %u / %u thinned, %u cards, at most %.2f M triangles", kSp[sp],
                           n_sp[sp][0], n_sp[sp][1], n_sp[sp][2], n_sp[sp][3], n_sp[sp][4], tris_sp[sp] * 1e-6);
        }
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_cull_pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_cull_layout_, 1, 1, &veg_set_, 0, nullptr);
    vkCmdPushConstants(cmd, veg_cull_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (regular + 127) / 128, 1, 1);

    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);
}

// The detail level of a tree is chosen by its size in pixels of the final picture. The picture
// is drawn smaller and upscaled (render scale): triangles finer than the pixels they are
// rasterised to cost their full price and show nothing. So the size is counted mostly in the
// pixels actually drawn - three quarters of the way from output to render resolution (the
// upscaler does win back some detail finer than a drawn pixel, from the frames before).
float VulkanEngine::veg_lod_res_scale() const {
    const float rs = glm::clamp(float(render_extent_.height) / float(std::max(1u, swapchain_extent_.height)), 0.25f, 1.0f);
    return glm::mix(1.0f, rs, 0.75f);
}

void VulkanEngine::draw_vegetation(VkCommandBuffer cmd, bool depth_only) {
    if (!veg_color_pipeline_ || veg_count_ == 0) return;
    const FrameView& fv = current_frame_view_;
    VkPipeline p = depth_only ? veg_depth_pipeline_
                 : (deferred_owns_lighting() && veg_gbuf_pipeline_) ? veg_gbuf_pipeline_
                 : veg_color_pipeline_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkDescriptorSet sets[2] = { scene_desc_set_, veg_set_ };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, veg_layout_, 0, 2, sets, 0, nullptr);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &veg_mesh_.vertex_buffer, &off);
    vkCmdBindIndexBuffer(cmd, veg_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    PushConstants pc{};
    pc.mvp = fv.vp;
    pc.model = glm::mat4(1.0f);
    pc.prev_mvp = prev_view_proj_valid_ ? prev_view_proj_ : fv.vp;
    pc.color = glm::vec4(1.0f);
    pc.emissive = grass_trail_window();                    // (veg.vert: low plants lean away from who walks through them)
    pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
    pc.grass_params = glm::vec4(1.0f, 1.0f, 1.0f, -1.0f);   // veg draw, mesh mode, triplanar
    vkCmdPushConstants(cmd, veg_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
    // Near detail levels first, then the next, ...: the level follows the
    // distance, so this is roughly front to back - what is drawn first hides
    // what comes after and the depth test rejects it before its (cut-out)
    // fragment shader runs. (The commands lie archetype by archetype, one per
    // level: a stride of kVegDrawLods picks one level of every archetype.)
    {
        const uint32_t n_arch = uint32_t(veg_cmd_template_.size()) / uint32_t(kVegDrawLods);
        const bool by_level = !std::getenv("VIBE_VEG_NO_ORDER");
        if (by_level || depth_only) {
            for (int l = 0; l < kVegDrawLods; ++l) {
                if (veglod::hook_skip() & (depth_only ? 64u : l == kVegDrawLods - 1 ? 32u : 16u)) continue;
                if (depth_only && l == kVegDrawLods - 1 && veg_imp_depth_pipeline_) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, veg_imp_depth_pipeline_);
                vkCmdDrawIndexedIndirect(cmd, veg_ind_buf_, VkDeviceSize(l) * sizeof(VkDrawIndexedIndirectCommand), n_arch,
                                         uint32_t(kVegDrawLods) * sizeof(VkDrawIndexedIndirectCommand));
            }
            if (depth_only && veg_imp_depth_pipeline_) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);      // (the rocks' clusters below)
        } else {
            vkCmdDrawIndexedIndirect(cmd, veg_ind_buf_, 0, uint32_t(veg_cmd_template_.size()),
                                     sizeof(VkDrawIndexedIndirectCommand));
        }
    }
    const bool prim_split = prims::active_kind() == prims::kVeg;       // (VIBE_LOG_PRIMS: the rocks counted on their own)
    if (prim_split) prims::prim_switch(cmd, prims::kRockClusters);
    draw_clusters(cmd);     // the rocks, as clusters (same pipeline and sets)
    if (prim_split) prims::prim_switch(cmd, prims::kVeg);
    // Restore set 0 on the world layout for the callers' following draws.
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1,
                            &scene_desc_set_, 0, nullptr);
}

void VulkanEngine::build_veg_blas() {
    if (veg_arch_.empty() || !veg_mesh_.vertex_buffer) return;
    const uint32_t shared_families[2] = { graphics_queue_family_, compute_queue_family_ };
    const VkDeviceAddress vbo = buffer_device_address(device_, veg_mesh_.vertex_buffer);
    const VkDeviceAddress ibo = buffer_device_address(device_, veg_mesh_.index_buffer);
    // One RT shape per mesh LOD, so the shape a shadow ray meets is the
    // one that is drawn (see collect_veg_rt_instances).
    static constexpr int kRtLod[kVegRtLevels] = { 0, 2, 4, 6 };      // (the built meshes' draw buckets: veg_lod.h bucket_of_level)
    veg_blas_.resize(veg_arch_.size() * kVegRtLevels);
    for (size_t q = 0; q < veg_blas_.size(); ++q) {
        const size_t a = q / kVegRtLevels;
        const auto& r = veg_lod_ranges_[a * kVegDrawLods + kRtLod[q % kVegRtLevels]];
        VkAccelerationStructureGeometryTrianglesDataKHR tri{};
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = vbo + VkDeviceAddress(r.first_vertex) * sizeof(Vertex);
        tri.vertexStride = sizeof(Vertex);
        tri.maxVertex = r.vertex_count - 1;
        tri.indexType = VK_INDEX_TYPE_UINT32;
        tri.indexData.deviceAddress = ibo + VkDeviceAddress(r.first_index) * sizeof(uint32_t);
        VkAccelerationStructureGeometryKHR geom{};
        geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.geometry.triangles = tri;
        geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        VkAccelerationStructureBuildGeometryInfoKHR bgi{};
        bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bgi.flags = blas_data_access_flag() | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        // Leaf cards go in a second, NON-opaque geometry: shadow rays then
        // run the leaf cut-out test on them (see any_hit_m in the shaders)
        // instead of treating every card as a solid rectangle.
        VkAccelerationStructureGeometryKHR geoms[2] = { geom, geom };
        VkAccelerationStructureBuildRangeInfoKHR ranges[2]{};
        uint32_t prim_counts[2] = { r.index_count / 3, 0 };
        uint32_t ngeo = 1;
        if (r.card_start != 0xFFFFFFFFu && r.card_start > 0 && r.card_start < r.index_count) {
            prim_counts[0] = r.card_start / 3;
            prim_counts[1] = (r.index_count - r.card_start) / 3;
            geoms[1].flags = 0;
            ranges[1].primitiveOffset = r.card_start * uint32_t(sizeof(uint32_t));
            ngeo = 2;
        }
        ranges[0].primitiveCount = prim_counts[0];
        ranges[1].primitiveCount = prim_counts[1];
        bgi.geometryCount = ngeo; bgi.pGeometries = geoms;
        uint32_t prims = r.index_count / 3;
        (void)prims;

        VkAccelerationStructureBuildSizesInfoKHR sizes{};
        sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        g_rt.get_as_build_sizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, prim_counts, &sizes);
        auto& B = veg_blas_[q];
        {
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.size = sizes.accelerationStructureSize;
            bci.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
            bci.sharingMode = compute_queue_distinct_ ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
            bci.queueFamilyIndexCount = compute_queue_distinct_ ? 2u : 0u;
            bci.pQueueFamilyIndices = compute_queue_distinct_ ? shared_families : nullptr;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &B.buf, &B.alloc, nullptr), "veg blas buf");
        }
        VkAccelerationStructureCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        ci.buffer = B.buf; ci.size = sizes.accelerationStructureSize;
        ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        vk_check(g_rt.create_as(device_, &ci, nullptr, &B.as), "veg blas");
        bgi.dstAccelerationStructure = B.as;
        VmaAllocation salloc = nullptr;
        VkBuffer scratch = make_buffer(allocator_, sizes.buildScratchSize + kAsScratchPad,
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       false, salloc, nullptr);
        bgi.scratchData.deviceAddress = scratch_device_address(device_, scratch);
        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
            VkAccelerationStructureBuildRangeInfoKHR range{};
            (void)range;
            const VkAccelerationStructureBuildRangeInfoKHR* pr = ranges;
            g_rt.cmd_build_as(cb, 1, &bgi, &pr);
        });
        vmaDestroyBuffer(allocator_, scratch, salloc);
        B.addr = as_device_address(device_, B.as);
    }
}

void VulkanEngine::destroy_vegetation() {
    wv_shutdown();
    for (auto& B : veg_blas_) {
        if (B.as) g_rt.destroy_as(device_, B.as, nullptr);
        if (B.buf) vmaDestroyBuffer(allocator_, B.buf, B.alloc);
    }
    veg_blas_.clear();
    for (VkPipeline* p : { &veg_cull_pipeline_, &veg_color_pipeline_, &veg_gbuf_pipeline_, &veg_depth_pipeline_, &veg_imp_depth_pipeline_ })
        if (*p) { vkDestroyPipeline(device_, *p, nullptr); *p = VK_NULL_HANDLE; }
    if (veg_layout_) vkDestroyPipelineLayout(device_, veg_layout_, nullptr);
    if (veg_cull_layout_) vkDestroyPipelineLayout(device_, veg_cull_layout_, nullptr);
    veg_layout_ = veg_cull_layout_ = VK_NULL_HANDLE;
    destroy_veg_hiz();
    destroy_veg_hiz_pipeline();
    if (veg_fade_buf_) { vmaDestroyBuffer(allocator_, veg_fade_buf_, veg_fade_alloc_); veg_fade_buf_ = VK_NULL_HANDLE; }
    for (VkShaderModule* m : { &veg_vert_module_, &veg_cull_module_, &veg_depth_frag_module_, &veg_hiz_module_, &veg_imp_depth_frag_module_ })
        if (*m) { vkDestroyShaderModule(device_, *m, nullptr); *m = VK_NULL_HANDLE; }
    if (veg_pool_) vkDestroyDescriptorPool(device_, veg_pool_, nullptr);
    if (veg_set_layout_) vkDestroyDescriptorSetLayout(device_, veg_set_layout_, nullptr);
    veg_pool_ = VK_NULL_HANDLE; veg_set_layout_ = VK_NULL_HANDLE;
    auto kill = [&](VkBuffer& b, VmaAllocation& a) { if (b) vmaDestroyBuffer(allocator_, b, a); b = VK_NULL_HANDLE; };
    kill(veg_inst_buf_, veg_inst_alloc_);
    veg_inst_mapped_ = nullptr;
    kill(veg_vis_buf_, veg_vis_alloc_);
    kill(veg_ind_buf_, veg_ind_alloc_);
    kill(veg_arch_buf_, veg_arch_alloc_);
    destroy_cluster_draw();
    if (veg_mesh_.vertex_buffer) destroy_mesh(allocator_, veg_mesh_);
}

// TLAS: the instances nearest the camera (RT shadows / AO / GI).
void VulkanEngine::collect_veg_rt_instances(glm::vec3 eye, uint32_t cap,
                                            std::vector<uint32_t>& out) const {
    out.clear();
    if (veg_blas_.empty()) return;
    const float R = 650.0f;   // trees cast RT shadows out to here
    std::vector<std::pair<float, uint32_t>> cand;
    for (uint32_t i = 0; i < veg_count_; ++i) {
        const auto& v = veg_inst_cpu_[i];
        if (v.pos_scale.w <= 0.0f) continue;   // destroyed (blast_vegetation)
        float dx = v.pos_scale.x - eye.x, dz = v.pos_scale.z - eye.z;
        float d2 = dx * dx + dz * dz;
        if (d2 < R * R) cand.push_back({ d2, i });
    }
    // THE RIM OF THE SET (2026-12-03). The set is picked again every 12 m the camera moves: a tree
    // crossing its rim got or lost its whole shadow in one frame. The rim is where the set ends -
    // 650 m, or the furthest tree kept when there are more than `cap`. Over the last 18 % toward it
    // a tree's shape in the ray scene shrinks to nothing (rt.cpp reads the 6 bits): its shadow
    // dwindles as the camera leaves instead of going at once.
    float rim2 = R * R;
    if (cand.size() > cap) {
        std::nth_element(cand.begin(), cand.begin() + cap, cand.end());
        cand.resize(cap);
        rim2 = 0.0f;
        for (const auto& c : cand) rim2 = std::max(rim2, c.first);
    }
    const float rim = std::sqrt(rim2);
    // A LEVEL WITH A MEMORY: the shape a ray meets only changes once the tree's detail is 15 % past
    // the border (veg_lod.h detail_bucket_hyst) - picking again at a border flipped it both ways.
    static std::vector<uint8_t> prev_lvl;
    if (prev_lvl.size() != veg_count_) prev_lvl.assign(veg_count_, 0xFF);
    // Encode the RT shape level in the top 2 bits. It follows the LOD the
    // rasteriser picks (same pixel-radius thresholds as veg_cull.comp):
    // with a finer shape in the TLAS than on screen, the extra leaf clumps
    // of the fine model shadowed the coarse crown in black patches.
    const float ppr = float(swapchain_extent_.height) / (2.0f * std::tan(glm::radians(80.0f) * 0.5f)) *
                      std::max(0.25f, rt_.veg_lod_bias) * veg_lod_res_scale();
    for (const auto& c : cand) {
        const auto& v = veg_inst_cpu_[c.second];
        const size_t a = size_t(v.rot_arch_phase.y + 0.5f);
        const float ysq = v.rot_arch_phase.w > 0.0f ? v.rot_arch_phase.w : 1.0f;
        // Exactly veg_cull.comp's measure: 3D distance to the crown centre
        // and the same per-instance dither, so the shadow shape is the
        // bucket that is drawn (horizontal distance picked a finer one
        // looking down from hills, the missing dither one off at edges).
        const float hh = a < veg_arch_.size() ? veg_arch_[a].height * 0.5f : 0.0f;
        const float r = (a < veg_arch_.size() ? veg_arch_[a].radius : 1.0f) * v.pos_scale.w * std::max(ysq, 1.0f) + 0.6f;
        const glm::vec3 cc = glm::vec3(v.pos_scale) + glm::vec3(0.0f, hh * v.pos_scale.w * ysq, 0.0f);
        const float px = veglod::screen_px(r, glm::distance(cc, eye), ppr, v.rot_arch_phase.z);
        uint32_t lvl = px > 85.0f ? 0u : px > 40.0f ? 1u : px > 16.0f ? 2u : 3u;
        if (a < veg_arch_.size() && veg_arch_[a].species <= 2) {     // trees / bushes: same detail curve as veg_cull.comp
            const float full = size_t(a) * kVegDrawLods < veg_cmd_template_.size() ? float(veg_cmd_template_[size_t(a) * kVegDrawLods].indexCount) / 3.0f : 1.0f;
            const float detail = veglod::tree_detail(px, veg_arch_[a].species == 2, veg_tri_budget(), full);      // (veg_cull.comp's curve and triangle budget)
            const int was = prev_lvl[c.second] == 0xFF ? -1 : int(prev_lvl[c.second]);
            lvl = uint32_t(veglod::detail_bucket_hyst(detail, was));
            if (veglod::hook_force_lod() >= 0) lvl = uint32_t(std::min(veglod::hook_force_lod(), 3));
            prev_lvl[c.second] = uint8_t(lvl);
        }
        // (bits 24 .. 29: how far the shape has shrunk toward the rim, 0 whole .. 63 gone)
        const uint32_t shrink = veglod::hook_no_fade() ? 0u : uint32_t(std::clamp(veglod::smoothstep(0.82f * rim, rim, std::sqrt(c.first)) * 63.0f, 0.0f, 63.0f));
        if (shrink >= 62u) continue;
        out.push_back(c.second | (shrink << 24) | (lvl << 30));
    }
}


// ---------------------------------------------------------------------
// Hi-Z (max-depth pyramid) for vegetation occlusion culling. Built at the
// start of each frame from the PREVIOUS frame's prepass depth copy
// (binding-27 image); veg_cull.comp reprojects with that frame's vp.
// ---------------------------------------------------------------------
void VulkanEngine::create_veg_hiz() {
    if (!depth_copy_image_ || !depth_copy_view_) return;
    veg_hiz_w_ = std::max(1u, (render_extent_.width + 1) / 2);
    veg_hiz_h_ = std::max(1u, (render_extent_.height + 1) / 2);
    veg_hiz_mips_ = 1;
    for (uint32_t m = std::max(veg_hiz_w_, veg_hiz_h_); m > 1; m >>= 1) ++veg_hiz_mips_;
    veg_hiz_mips_ = std::min(veg_hiz_mips_, uint32_t(kVegHizMaxMips));
    veg_hiz_src_view_ = depth_copy_view_;

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R32_SFLOAT;
    ici.extent = { veg_hiz_w_, veg_hiz_h_, 1 };
    ici.mipLevels = veg_hiz_mips_; ici.arrayLayers = 2;      // (layer 1: this frame's terrain - build_terrain_hiz)
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &veg_hiz_image_, &veg_hiz_alloc_, nullptr), "hiz image");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = veg_hiz_image_;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_R32_SFLOAT;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, veg_hiz_mips_, 0, 1 };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &veg_hiz_view_), "hiz view");
    for (uint32_t m = 0; m < veg_hiz_mips_; ++m) {
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &veg_hiz_mip_views_[m]), "hiz mip view");
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 1, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &veg_hiz_t_mip_views_[m]), "hiz terrain mip view");
    }
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, veg_hiz_mips_, 0, 2 };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &veg_hiz_arr_view_), "hiz array view");
    if (!veg_hiz_sampler_) {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = VK_LOD_CLAMP_NONE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &veg_hiz_sampler_), "hiz sampler");
    }
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        VkImageMemoryBarrier2 b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        b.srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.image = veg_hiz_image_;
        b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, veg_hiz_mips_, 0, 2 };
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cb, &dep);
    });

    // Build pipeline (once) + per-mip descriptor sets.
    if (!veg_hiz_pipeline_) {
        VkDescriptorSetLayoutBinding hb[3]{};
        hb[0] = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        hb[1] = { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        hb[2] = { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = 3; lci.pBindings = hb;
        vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &veg_hiz_set_layout_), "hiz set layout");
        VkPushConstantRange pr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 };
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 1; plci.pSetLayouts = &veg_hiz_set_layout_;
        plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pr;
        vk_check(vkCreatePipelineLayout(device_, &plci, nullptr, &veg_hiz_layout_), "hiz layout");
        veg_hiz_module_ = vkpipe::load_shader_module(device_, std::string(VIBE_SHADER_DIR) + "/hiz_build.comp.spv");
        VkComputePipelineCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.stage.module = veg_hiz_module_;
        cci.stage.pName = "main";
        cci.layout = veg_hiz_layout_;
        vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &veg_hiz_pipeline_), "hiz pipeline");
    }
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(2 * kVegHizMaxMips) },
                                   { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, uint32_t(4 * kVegHizMaxMips) } };     // (two layers)
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = 2 * kVegHizMaxMips; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &veg_hiz_pool_), "hiz pool");
    for (uint32_t m = 0; m < veg_hiz_mips_; ++m) {
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = veg_hiz_pool_; dai.descriptorSetCount = 1; dai.pSetLayouts = &veg_hiz_set_layout_;
        vk_check(vkAllocateDescriptorSets(device_, &dai, &veg_hiz_sets_[m]), "hiz set");
        VkDescriptorImageInfo di0{ depth_copy_sampler_, depth_copy_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo di1{ VK_NULL_HANDLE, veg_hiz_mip_views_[m > 0 ? m - 1 : 0], VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo di2{ VK_NULL_HANDLE, veg_hiz_mip_views_[m], VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w[3]{};
        for (int k = 0; k < 3; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = veg_hiz_sets_[m]; w[k].dstBinding = uint32_t(k); w[k].descriptorCount = 1;
        }
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[0].pImageInfo = &di0;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;          w[1].pImageInfo = &di1;
        w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;          w[2].pImageInfo = &di2;
        vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);
    }
    // Layer 1's sets: the patch depth goes into binding 0 when it is there (build_terrain_hiz).
    for (uint32_t m = 0; m < veg_hiz_mips_; ++m) {
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = veg_hiz_pool_; dai.descriptorSetCount = 1; dai.pSetLayouts = &veg_hiz_set_layout_;
        vk_check(vkAllocateDescriptorSets(device_, &dai, &veg_hiz_t_sets_[m]), "hiz terrain set");
        VkDescriptorImageInfo di0{ depth_copy_sampler_, depth_copy_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo di1{ VK_NULL_HANDLE, veg_hiz_t_mip_views_[m > 0 ? m - 1 : 0], VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo di2{ VK_NULL_HANDLE, veg_hiz_t_mip_views_[m], VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w[3]{};
        for (int k = 0; k < 3; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = veg_hiz_t_sets_[m]; w[k].dstBinding = uint32_t(k); w[k].descriptorCount = 1;
        }
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[0].pImageInfo = &di0;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;          w[1].pImageInfo = &di1;
        w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;          w[2].pImageInfo = &di2;
        vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);
    }
    veg_hiz_t_src_ = VK_NULL_HANDLE;
    veg_hiz_terrain_ok_ = false;
    veg_hiz_ready_ = false;
}

void VulkanEngine::write_veg_hiz_binding() {
    if (!veg_set_ || !veg_hiz_view_) return;
    VkDescriptorImageInfo di{ veg_hiz_sampler_, veg_hiz_arr_view_, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = veg_set_; w.dstBinding = 4; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &di;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    write_cluster_hiz_binding();
    write_plant_hiz_binding();
    write_patch_hiz_binding();
}

void VulkanEngine::destroy_veg_hiz() {
    for (auto& v : veg_hiz_mip_views_) if (v) { vkDestroyImageView(device_, v, nullptr); v = VK_NULL_HANDLE; }
    for (auto& v : veg_hiz_t_mip_views_) if (v) { vkDestroyImageView(device_, v, nullptr); v = VK_NULL_HANDLE; }
    if (veg_hiz_arr_view_) { vkDestroyImageView(device_, veg_hiz_arr_view_, nullptr); veg_hiz_arr_view_ = VK_NULL_HANDLE; }
    veg_hiz_t_src_ = VK_NULL_HANDLE; veg_hiz_terrain_ok_ = false;
    if (veg_hiz_view_) vkDestroyImageView(device_, veg_hiz_view_, nullptr);
    if (veg_hiz_image_) vmaDestroyImage(allocator_, veg_hiz_image_, veg_hiz_alloc_);
    if (veg_hiz_pool_) vkDestroyDescriptorPool(device_, veg_hiz_pool_, nullptr);
    veg_hiz_view_ = VK_NULL_HANDLE; veg_hiz_image_ = VK_NULL_HANDLE; veg_hiz_pool_ = VK_NULL_HANDLE;
    veg_hiz_ready_ = false;
}

void VulkanEngine::destroy_veg_hiz_pipeline() {
    if (veg_hiz_pipeline_) vkDestroyPipeline(device_, veg_hiz_pipeline_, nullptr);
    if (veg_hiz_layout_) vkDestroyPipelineLayout(device_, veg_hiz_layout_, nullptr);
    if (veg_hiz_set_layout_) vkDestroyDescriptorSetLayout(device_, veg_hiz_set_layout_, nullptr);
    if (veg_hiz_sampler_) vkDestroySampler(device_, veg_hiz_sampler_, nullptr);
    veg_hiz_pipeline_ = VK_NULL_HANDLE; veg_hiz_layout_ = VK_NULL_HANDLE;
    veg_hiz_set_layout_ = VK_NULL_HANDLE; veg_hiz_sampler_ = VK_NULL_HANDLE;
}

void VulkanEngine::build_veg_hiz(VkCommandBuffer cmd) {
    if (!depth_copy_image_) return;
    // Resize / depth-copy recreation -> rebuild the pyramid resources.
    if (veg_hiz_src_view_ != depth_copy_view_ ||
        veg_hiz_w_ != std::max(1u, (render_extent_.width + 1) / 2) ||
        veg_hiz_h_ != std::max(1u, (render_extent_.height + 1) / 2) || !veg_hiz_image_) {
        vkDeviceWaitIdle(device_);
        destroy_veg_hiz();
        create_veg_hiz();
        write_veg_hiz_binding();
        veg_hiz_have_prev_ = false;
    }
    if (!veg_hiz_pipeline_ || !depth_copy_layout_valid_ || !veg_hiz_have_prev_) {
        veg_hiz_have_prev_ = depth_copy_layout_valid_;   // valid from next frame on
        veg_hiz_ready_ = false;
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_hiz_pipeline_);
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);   // previous frame's cull read the pyramid
    uint32_t sw = render_extent_.width, sh = render_extent_.height;
    for (uint32_t m = 0; m < veg_hiz_mips_; ++m) {
        uint32_t dw = std::max(1u, veg_hiz_w_ >> m), dh = std::max(1u, veg_hiz_h_ >> m);
        int32_t info[4] = { m == 0 ? 1 : 0, int32_t(sw), int32_t(sh), 0 };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_hiz_layout_, 0, 1,
                                &veg_hiz_sets_[m], 0, nullptr);
        vkCmdPushConstants(cmd, veg_hiz_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, info);
        vkCmdDispatch(cmd, (dw + 7) / 8, (dh + 7) / 8, 1);
        vkCmdPipelineBarrier2(cmd, &dep);
        sw = dw; sh = dh;
    }
    veg_hiz_ready_ = true;
}

// Once a frame, before any cull (frame.cpp): layer 0 of the pyramid from last frame's depth,
// the camera-cut test, and the occlusion mode every cull shader is handed (hiz_test.glsl).
//   VIBE_NO_HIZ=1   no occlusion culling at all;
//   VIBE_HIZ_OLD=1  the test before 2026-11-30 (sphere, four taps, near skips, off on a 25 degree turn).
// With the new test only a teleport (> 8 m) or a turn of more than 60 degrees in a frame is a
// cut: it widens its rect by the motion on screen instead, and this frame's terrain (layer 1,
// build_terrain_hiz) still culls on a cut.
void VulkanEngine::occlusion_begin(VkCommandBuffer cmd) {
    static const bool off = std::getenv("VIBE_NO_HIZ") != nullptr;
    static const bool old = std::getenv("VIBE_HIZ_OLD") != nullptr;
    const FrameView& fv = current_frame_view_;
    build_veg_hiz(cmd);
    const glm::vec3 fwd = -glm::vec3(fv.inv_view[2]);
    const bool cut = glm::distance(fv.eye_pos, veg_prev_eye_) > 8.0f ||
                     glm::dot(fwd, veg_prev_fwd_) < (old ? 0.9f : 0.5f);
    veg_prev_eye_ = fv.eye_pos;
    veg_prev_fwd_ = fwd;
    veg_cull_prev_vp_ = veg_prev_vp_;          // the view the pyramid's layer 0 was made for
    veg_cull_hiz_on_ = veg_hiz_ready_ && !off && !cut;
    veg_prev_vp_ = fv.vp;                      // next frame's layer 0 = this frame's depth
    veg_hiz_terrain_ok_ = false;
    occl_mode_ = !veg_cull_hiz_on_ ? 0.0f : (old ? 1.0f : 2.0f);
}

// Layer 1 of the pyramid: this frame's patch terrain, drawn before the culls
// (terrain_patches_early). View distance in metres, MAX of each 2 x 2 (hiz_build.comp mode 2).
void VulkanEngine::build_terrain_hiz(VkCommandBuffer cmd) {
    static const bool off = std::getenv("VIBE_NO_HIZ") != nullptr || std::getenv("VIBE_HIZ_OLD") != nullptr;
    if (off || !veg_hiz_pipeline_ || !veg_hiz_image_ || !tr_ || !tr_->lr_depth_view) return;
    if (tr_->lr_extent.width != render_extent_.width || tr_->lr_extent.height != render_extent_.height) return;
    if (veg_hiz_t_src_ != tr_->lr_depth_view) {
        // (the patch depth was made anew - a resize, the setting: rare; the sets may be in use)
        vkDeviceWaitIdle(device_);
        VkDescriptorImageInfo di0{ depth_copy_sampler_, tr_->lr_depth_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        for (uint32_t m = 0; m < veg_hiz_mips_; ++m) {
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = veg_hiz_t_sets_[m]; w.dstBinding = 0; w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &di0;
            vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
        }
        veg_hiz_t_src_ = tr_->lr_depth_view;
    }
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_hiz_pipeline_);
    uint32_t sw = render_extent_.width, sh = render_extent_.height;
    for (uint32_t m = 0; m < veg_hiz_mips_; ++m) {
        uint32_t dw = std::max(1u, veg_hiz_w_ >> m), dh = std::max(1u, veg_hiz_h_ >> m);
        int32_t info[4] = { m == 0 ? 2 : 0, int32_t(sw), int32_t(sh), 0 };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, veg_hiz_layout_, 0, 1,
                                &veg_hiz_t_sets_[m], 0, nullptr);
        vkCmdPushConstants(cmd, veg_hiz_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, info);
        vkCmdDispatch(cmd, (dw + 7) / 8, (dh + 7) / 8, 1);
        vkCmdPipelineBarrier2(cmd, &dep);
        sw = dw; sh = dh;
    }
    veg_hiz_terrain_ok_ = true;
    occl_mode_ = float(int(occl_mode_ + 0.5f) | 4);
}

// Blast damage to the forest. Every tree / bush whose base lies inside the
// blast radius is destroyed: hidden (instance scale 0 in the CPU copy and
// the host-mapped GPU buffer, so culling, impostors and the RT list drop
// it), its trunk collider removed from the Jolt compound, and its trunk
// thrown out as wood splinters - pushed away from the blast, harder the
// closer the tree was, some burning / smoking. The foliage simply goes up
// in the explosion (no green debris). Rocks are left alone.
void VulkanEngine::blast_vegetation(glm::vec3 pos, float radius) {
    if (veg_inst_cpu_.empty() || radius <= 0.5f) return;
    auto& R = spacejet_->rng_state;
    std::vector<glm::vec2> trunks;
    int n_trees = 0;
    static uint32_t next_id = 0x40000000u;
    for (size_t i = 0; i < veg_inst_cpu_.size(); ++i) {
        VegInstance& v = veg_inst_cpu_[i];
        const float s = v.pos_scale.w;
        if (s <= 0.0f) continue;
        const glm::vec3 p(v.pos_scale);
        const float dx = p.x - pos.x, dz = p.z - pos.z;
        const float d2 = dx * dx + dz * dz;
        const int a = int(v.rot_arch_phase.y + 0.5f);
        if (a < 0 || size_t(a) >= veg_arch_.size()) continue;
        const int sp = veg_arch_[size_t(a)].species;
        if (sp == 3) continue;                                    // rocks survive
        const float r_eff = radius * (sp == 2 ? 1.15f : 1.0f);   // bushes go a bit further out
        if (d2 > r_eff * r_eff || std::abs(p.y - pos.y) > 25.0f) continue;

        v.pos_scale.w = 0.0f;
        if (veg_inst_mapped_)
            static_cast<VegInstance*>(veg_inst_mapped_)[i].pos_scale.w = 0.0f;
        trunks.push_back(glm::vec2(p.x, p.z));
        ++n_trees;

        // Splinters: the trunk breaks into pieces along its height.
        const float d = std::sqrt(d2);
        const float h = veg_arch_[size_t(a)].height * s * (v.rot_arch_phase.w > 0.0f ? v.rot_arch_phase.w : 1.0f);
        const float closeness = 1.0f - glm::clamp(d / r_eff, 0.0f, 1.0f);
        glm::vec3 away = glm::vec3(dx, 0.0f, dz);
        away = glm::length(away) > 0.1f ? glm::normalize(away) : glm::vec3(1, 0, 0);
        const int pieces = sp == 2 ? 2 : 4 + int(xorshift32(R) % 4u);
        for (int k = 0; k < pieces; ++k) {
            JetDebris w{};
            w.chunk = -1;
            w.pos = w.prev_pos = p + glm::vec3(0.0f, h * frand_range(R, 0.05f, 0.55f), 0.0f);
            glm::vec3 dir = glm::normalize(away + glm::vec3(frand_range(R, -0.5f, 0.5f),
                                                            frand_range(R, 0.4f, 1.1f),
                                                            frand_range(R, -0.5f, 0.5f)));
            w.vel = dir * frand_range(R, 12.0f, 38.0f) * (0.45f + closeness);
            glm::vec3 ax(frand_range(R, -1, 1), frand_range(R, -1, 1), frand_range(R, -1, 1));
            w.spin_axis = glm::normalize(ax + glm::vec3(1e-3f));
            w.spin_rate = frand_range(R, 3.0f, 10.0f);
            w.rot = w.prev_rot = glm::mat3(glm::rotate(glm::mat4(1.0f), frand_range(R, 0.0f, 6.28f), w.spin_axis));
            const float girth = (sp == 2 ? 0.10f : 0.18f) * std::max(s, 0.5f);
            w.scale = 1.0f;
            w.dims = glm::vec3(girth * frand_range(R, 0.6f, 1.2f), girth * frand_range(R, 0.5f, 1.0f),
                               (sp == 2 ? 0.5f : 1.0f) * frand_range(R, 0.7f, 2.6f));
            w.color = glm::vec3(0.30f, 0.21f, 0.13f) * frand_range(R, 0.6f, 1.1f);   // raw / charred wood
            w.vt = frand_range(R, 30.0f, 55.0f);
            w.burning = (xorshift32(R) % 4u) == 0u;
            w.id = next_id++;
            jet_debris_.push_back(std::move(w));
        }
    }
    if (n_trees == 0) return;
    if (jet_debris_.size() > 400) jet_debris_.erase(jet_debris_.begin(), jet_debris_.begin() + (jet_debris_.size() - 400));
    size_t cols = !physics_ ? 0 : physics_->remove_compound_boxes_at(trunks.data(), trunks.size(), 0.8f) +
                                  physics_->static_remove_at(PhysicsWorld::kStaticVegetation, trunks.data(), trunks.size(), 0.8f);      // (the static world by cell: physics_world.h)
    veg_rt_valid_ = false;          // re-pick the RT tree set (destroyed ones drop out)
    log::infof("[veg] blast at (%.0f, %.0f, %.0f) r %.0f m: %d trees/bushes destroyed, %zu colliders removed",
               pos.x, pos.y, pos.z, radius, n_trees, cols);
}

} // namespace vibe
