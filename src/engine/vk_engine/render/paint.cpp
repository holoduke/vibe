// PAINTED MARKINGS (docs/ARCHITECTURE.md "Painted markings"; the file and the bake: engine/paint.h).
//
// WHERE THE PAINT COMES FROM - "sources", each baked once into boxes in its own frame:
//   pkg:<id>     a place package's `paint <file>` (in the package's frame, carried into the chart by its X: the
//                packages whose sidecar is in, asked every 30 frames - pkg_paint_list)
//   world        assets/world/home.paint (home coordinates; optional)
//   code:<name>  markings laid by code (paint_code_set: the traffic lights' stop lines), home coordinates
// Home-coordinate sources are drawn while the engine is in home's chart.
//
// THE ATLAS: one 2D array of bytes, 512 x 512 x 32: layer 0 the shared glyph tiles (letters, arrows, symbols), every
// other layer 64 tiles of ONE source's polygons (a package's own). A source's layers are sent on the next frames (at
// most 4 a frame) and it is drawn once they are in; when it goes, its layers are free again.
//
// EVERY FRAME, after the GPU decals and before the deferred lighting (frame.cpp): the boxes in drawing order (a source's
// own: order, then file order; between sources the one that came first), culled on the CPU (the side planes, each
// box's own range - paint::draw_range -, its finest feature at least kMinFeaturePx), copied into this frame's buffer; the G-buffer's two images copied (the shader reads the
// material and the normal while it writes the G-buffer); one instanced draw of the boxes' back faces
// (shaders/paint.vert / .frag) into the scene colour (x: the pre-lit ground's tint), the G-buffer's colour (blended)
// and its roughness (blended to paint's own, 0.55 .. 0.8). GPU mark `paint`.
// Switches: VIBE_NO_PAINT=1 (none), VIBE_LOG_PAINT=1 (sources as they come and go; boxes drawn every 2 s).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/paint.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_initializers.h"
#include "engine/globe.h"
#include "engine/resource.h"
#include "engine/log.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

namespace {
struct PaintPC {
    glm::mat4 vp, inv_vp;
    glm::vec4 screen, params;
};
static_assert(sizeof(PaintPC) == 160, "paint.glsl PaintPC");

const bool kPaintOff = std::getenv("VIBE_NO_PAINT") && std::atoi(std::getenv("VIBE_NO_PAINT")) != 0;
constexpr VkDeviceSize kLayerBytes = VkDeviceSize(PaintConst::kLayerSide) * PaintConst::kLayerSide;

template <class PS>
PS* ps_state(PS*& p) {
    if (!p) {
        p = new PS();
        p->log = std::getenv("VIBE_LOG_PAINT") && std::atoi(std::getenv("VIBE_LOG_PAINT")) != 0;
        p->layer_used[0] = true;
        // layer 0: the shared glyph tiles
        typename PS::Upload u{ 0, std::vector<uint8_t>(size_t(kLayerBytes), 0) };
        const std::vector<paint::Tile>& G = paint::glyph_tiles();
        for (size_t i = 0; i < G.size(); ++i) {
            const size_t cx = i % 8, cy = i / 8;
            for (int y = 0; y < paint::kTile; ++y)
                std::memcpy(&u.bytes[(cy * paint::kTile + size_t(y)) * PaintConst::kLayerSide + cx * paint::kTile], &G[i].sdf[size_t(y) * paint::kTile], paint::kTile);
        }
        p->uploads.push_back(std::move(u));
    }
    return p;
}

// A source's boxes into the chart (nothing while a home-coordinate source is out of home's chart, or its tiles are not in)
template <class Src>
void ps_place(Src& s) {
    s.recs.clear(); s.spheres.clear(); s.reach.clear();
    s.placed = true;
    if (s.home && !globe::current().home) return;
    const glm::mat3 R(s.X);
    for (const paint::Decal& d : s.decals) {
        uint32_t layer = 0, slot = 0;
        if (d.shape == paint::kShapeTile) {
            if (d.tile < paint::kGlyphTiles) slot = uint32_t(d.tile);
            else {
                const uint32_t t = uint32_t(d.tile - paint::kGlyphTiles);
                if (t / PaintConst::kPerLayer >= s.layers.size()) continue;      // (no room in the atlas for it)
                layer = s.layers[t / PaintConst::kPerLayer]; slot = t % PaintConst::kPerLayer;
            }
        }
        GpuPaintRec r;
        r.c = glm::vec4(glm::vec3(s.X * glm::vec4(d.c, 1.0f)), d.hy);
        r.u = glm::vec4(glm::normalize(R * d.u), d.hu);
        r.v = glm::vec4(glm::normalize(R * d.v), d.hv);
        r.s = d.s;
        r.k = glm::vec4(d.slope, d.wear, d.seed, 0.0f);
        r.p = glm::uvec4(uint32_t(d.shape) | (d.any ? 256u : 0u), glm::packUnorm4x8(glm::vec4(glm::clamp(d.colour, glm::vec3(0.0f), glm::vec3(1.0f)), 1.0f)),
                         layer | (slot << 16), uint32_t(d.order + 32768));
        const float hy = d.hy + std::abs(d.slope) * d.hu;
        s.recs.push_back(r);
        s.spheres.push_back(glm::vec4(glm::vec3(r.c), std::sqrt(d.hu * d.hu + d.hv * d.hv + hy * hy)));
        s.reach.push_back(glm::vec2(d.range, d.feature));
    }
}

template <class PS, class Src>
void ps_free(PS& S, Src& s) {
    for (uint32_t l : s.layers) S.layer_used[l] = false;
    S.uploads.erase(std::remove_if(S.uploads.begin(), S.uploads.end(), [&](const auto& u) { return std::find(s.layers.begin(), s.layers.end(), u.layer) != s.layers.end(); }), S.uploads.end());
    s.layers.clear();
}

// A source from a parsed file: baked, its tiles given layers of the atlas and queued to be sent.
template <class PS>
void ps_set(PS& S, const std::string& key, const paint::File& f, const std::string& from, bool home, const glm::mat4& X) {
    auto it = S.src.find(key);
    if (it != S.src.end()) ps_free(S, it->second);
    auto& s = S.src[key];
    if (it == S.src.end()) s.rank = S.next_rank++;
    s.file = from; s.home = home; s.X = X;
    paint::bake(f, s.decals, s.tiles);
    const size_t need = (s.tiles.size() + PaintConst::kPerLayer - 1) / PaintConst::kPerLayer;
    for (uint32_t l = 1; l < PaintConst::kLayers && s.layers.size() < need; ++l)
        if (!S.layer_used[l]) { S.layer_used[l] = true; s.layers.push_back(l); }
    if (s.layers.size() < need) log::warnf("[paint] %s: the atlas is full - %zu of its %zu shapes are left out", key.c_str(), s.tiles.size() - s.layers.size() * PaintConst::kPerLayer, s.tiles.size());
    for (size_t li = 0; li < s.layers.size(); ++li) {
        typename PS::Upload u{ s.layers[li], std::vector<uint8_t>(size_t(kLayerBytes), 0) };
        for (size_t i = li * PaintConst::kPerLayer; i < std::min(s.tiles.size(), (li + 1) * PaintConst::kPerLayer); ++i) {
            const size_t k = i - li * PaintConst::kPerLayer, cx = k % 8, cy = k / 8;
            for (int y = 0; y < paint::kTile; ++y)
                std::memcpy(&u.bytes[(cy * paint::kTile + size_t(y)) * PaintConst::kLayerSide + cx * paint::kTile], &s.tiles[i].sdf[size_t(y) * paint::kTile], paint::kTile);
        }
        S.uploads.push_back(std::move(u));
    }
    s.uploaded = s.layers.empty();
    ps_place(s);
    S.merged_dirty = true;
    if (S.log) log::infof("[paint] %s: %zu items -> %zu boxes, %zu shapes of its own (%zu atlas layers), from %s", key.c_str(), f.items.size(), s.decals.size(), s.tiles.size(), s.layers.size(), from.c_str());
}

bool ps_read(const std::string& uri, paint::File& f, std::string& path) {
    const res::Blob b = res::read(uri);
    if (!b.ok) return false;
    path = b.path.empty() ? uri : b.path;
    std::string err;
    if (!paint::parse(b.text(), f, &err)) { log::warnf("[paint] %s: refused - %s", path.c_str(), err.c_str()); return false; }
    return true;
}
}  // namespace

void VulkanEngine::paint_code_set(const std::string& name, const std::vector<paint::Item>& items) {
    if (kPaintOff) return;
    PaintState& S = *ps_state(marks_paint_);
    paint::File f;
    f.format = paint::kFormat;
    f.wear_seed = uint32_t(std::hash<std::string>{}(name));
    f.items = items;
    ps_set(S, "code:" + name, f, "code", true, glm::mat4(1.0f));
}

void VulkanEngine::destroy_paint() {
    if (!marks_paint_) return;
    PaintState& S = *marks_paint_;
    auto drop = [&](PaintImg& i) { if (i.view) vkDestroyImageView(device_, i.view, nullptr); if (i.image) vmaDestroyImage(allocator_, i.image, i.alloc); i = PaintImg{}; };
    drop(S.g0c); drop(S.g1c);
    for (auto& r : S.retired) drop(r.img);
    drop(S.atlas);
    if (S.sampler) vkDestroySampler(device_, S.sampler, nullptr);
    for (auto& F : S.fr) {
        if (F.recs) vmaDestroyBuffer(allocator_, F.recs, F.recs_alloc);
        if (F.stage) vmaDestroyBuffer(allocator_, F.stage, F.stage_alloc);
    }
    if (S.pipe) vkDestroyPipeline(device_, S.pipe, nullptr);
    for (VkShaderModule m : S.mods) if (m) vkDestroyShaderModule(device_, m, nullptr);
    if (S.layout) vkDestroyPipelineLayout(device_, S.layout, nullptr);
    if (S.pool) vkDestroyDescriptorPool(device_, S.pool, nullptr);
    if (S.set_layout) vkDestroyDescriptorSetLayout(device_, S.set_layout, nullptr);
    delete marks_paint_;
    marks_paint_ = nullptr;
}

namespace {
VkBuffer ps_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocation& alloc, void** mapped) {
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = size; bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocationInfo ai{};
    if (vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai) != VK_SUCCESS) return VK_NULL_HANDLE;
    *mapped = ai.pMappedData;
    return b;
}
bool ps_image(VkDevice dev, VmaAllocator al, VkFormat fmt, VkExtent2D ext, uint32_t layers, VkImageUsageFlags usage, PaintImg& out) {
    VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ici.imageType = VK_IMAGE_TYPE_2D; ici.format = fmt; ici.extent = { ext.width, ext.height, 1 };
    ici.mipLevels = 1; ici.arrayLayers = layers; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    if (vmaCreateImage(al, &ici, &aci, &out.image, &out.alloc, nullptr) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.image = out.image; vci.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vci.format = fmt;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
    return vkCreateImageView(dev, &vci, nullptr, &out.view) == VK_SUCCESS;
}
template <class PS>
bool ps_init(VkDevice dev, VmaAllocator al, PS& S, VkFormat scene_fmt, VkFormat g0_fmt, VkFormat g1_fmt) {
    const std::string sd = VIBE_SHADER_DIR;
    S.mods[0] = vkpipe::load_shader_module(dev, sd + "/paint.vert.spv");
    S.mods[1] = vkpipe::load_shader_module(dev, sd + "/paint.frag.spv");
    if (!S.mods[0] || !S.mods[1]) return false;
    VkDescriptorSetLayoutBinding b[5]{};
    for (uint32_t i = 0; i < 5; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = i == 0 ? (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT) : VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    lci.bindingCount = 5; lci.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev, &lci, nullptr, &S.set_layout) != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFrameOverlap }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    if (vkCreateDescriptorPool(dev, &pci, nullptr, &S.pool) != VK_SUCCESS) return false;
    VkPushConstantRange pcr{ VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PaintPC) };
    VkPipelineLayoutCreateInfo pli{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1; pli.pSetLayouts = &S.set_layout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &S.layout) != VK_SUCCESS) return false;

    vkpipe::GraphicsPipelineConfig c{};
    c.vert = S.mods[0];
    c.frag = S.mods[1];
    c.layout = S.layout;
    c.color_formats = { scene_fmt, g0_fmt, g1_fmt };
    c.depth_format = VK_FORMAT_UNDEFINED;
    c.cull = VK_CULL_MODE_FRONT_BIT;          // (the back faces: one fragment a pixel, the eye inside the box or not)
    c.front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    c.depth_test = false;
    c.depth_write = false;
    VkPipelineColorBlendAttachmentState mul{}, over{};
    mul.blendEnable = VK_TRUE;                // dst x src: the scene's tint, the roughness factor
    mul.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO; mul.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR; mul.colorBlendOp = VK_BLEND_OP_ADD;
    mul.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; mul.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE; mul.alphaBlendOp = VK_BLEND_OP_ADD;
    over.blendEnable = VK_TRUE;               // the paint's colour over the G-buffer's
    over.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; over.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; over.colorBlendOp = VK_BLEND_OP_ADD;
    over.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; over.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE; over.alphaBlendOp = VK_BLEND_OP_ADD;
    const VkColorComponentFlags rgb = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendAttachmentState scene = mul, g0 = over, g1 = over;      // (g1: paint's roughness over the surface's, by the paint's amount)
    scene.colorWriteMask = rgb;
    g0.colorWriteMask = rgb;                  // (alpha: the material id - kept)
    g1.colorWriteMask = VK_COLOR_COMPONENT_B_BIT;      // (the roughness only: the normal and the flags kept)
    c.blend_states = { scene, g0, g1 };
    S.pipe = vkpipe::build_graphics_pipeline(dev, c);
    if (!S.pipe) return false;

    // the atlas
    if (!ps_image(dev, al, VK_FORMAT_R8_UNORM, { PaintConst::kLayerSide, PaintConst::kLayerSide }, PaintConst::kLayers, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, S.atlas))
        return false;
    VkSamplerCreateInfo sci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR; sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    if (vkCreateSampler(dev, &sci, nullptr, &S.sampler) != VK_SUCCESS) return false;

    for (auto& F : S.fr) {
        F.recs = ps_buffer(al, sizeof(GpuPaintRec) * PaintConst::kMaxDraw, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, F.recs_alloc, &F.recs_map);
        F.stage = ps_buffer(al, kLayerBytes * PaintConst::kUploadLayers, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, F.stage_alloc, &F.stage_map);
        if (!F.recs || !F.recs_map || !F.stage || !F.stage_map) return false;
        VkDescriptorSetAllocateInfo dai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = S.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.set_layout;
        if (vkAllocateDescriptorSets(dev, &dai, &F.set) != VK_SUCCESS) return false;
        VkDescriptorBufferInfo bi{ F.recs, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        w.dstSet = F.set; w.dstBinding = 0; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    }
    return true;
}
}  // namespace

void VulkanEngine::paint_render(VkCommandBuffer cmd) {
    if (kPaintOff || !deferred_lighting_active_) return;
    PaintState& S = *ps_state(marks_paint_);
    if (S.failed) return;
    if (!S.inited) {
        S.inited = true;
        if (!ps_init(device_, allocator_, S, scene_color_format_, gbuffer0_format_, gbuffer1_format_)) {
            S.failed = true;
            log::warnf("[paint] the painted markings could not be set up (shader missing?): none are drawn");
            return;
        }
    }
    // ---- the sources: the world file once; the packages every 30 frames and when the chart changes ----
    if (!S.world_read) {
        S.world_read = true;
        paint::File f; std::string path;
        if (ps_read("asset:world/home.paint", f, path)) ps_set(S, "world", f, path, true, glm::mat4(1.0f));
        else if (S.log) log::infof("[paint] no assets/world/home.paint - no world paint");
    }
    const bool chart_moved = S.chart_serial != globe::chart_serial();
    if (chart_moved) {
        S.chart_serial = globe::chart_serial();
        for (auto& [k, s] : S.src) if (s.home) ps_place(s);
        S.merged_dirty = true;
    }
    if (chart_moved || frame_number_ >= S.poll_frame + 30) {
        S.poll_frame = frame_number_;
        std::vector<PkgPaint> list;
        pkg_paint_list(list);
        for (const PkgPaint& p : list) {
            const std::string key = "pkg:" + p.id, from = p.root + "/" + p.file;
            auto it = S.src.find(key);
            if (it == S.src.end() || it->second.file != from) {
                paint::File f; std::string path;
                if (ps_read("file:" + from, f, path)) ps_set(S, key, f, from, false, p.X);
                else { auto& s = S.src[key]; s.rank = S.next_rank++; s.file = from; s.placed = true; }      // (refused or missing: remembered, not read again every poll)
            } else if (std::memcmp(&it->second.X, &p.X, sizeof(glm::mat4)) != 0) {
                it->second.X = p.X;
                ps_place(it->second);
                S.merged_dirty = true;
            }
        }
        for (auto it = S.src.begin(); it != S.src.end();) {
            const bool pkg = it->first.compare(0, 4, "pkg:") == 0;
            bool listed = false;
            if (pkg) for (const PkgPaint& p : list) listed = listed || it->first.compare(4, std::string::npos, p.id) == 0;
            if (pkg && !listed) {
                if (S.log) log::infof("[paint] %s: gone (its package's sidecar is out)", it->first.c_str());
                ps_free(S, it->second);
                it = S.src.erase(it);
                S.merged_dirty = true;
            } else ++it;
        }
    }
    auto& F = S.fr[frame_number_ % kFrameOverlap];
    // ---- the atlas: up to 4 queued layers sent ----
    if (!S.uploads.empty()) {
        const size_t n = std::min<size_t>(S.uploads.size(), PaintConst::kUploadLayers);
        std::vector<VkBufferImageCopy> regions;
        for (size_t i = 0; i < n; ++i) {
            std::memcpy(static_cast<uint8_t*>(F.stage_map) + i * kLayerBytes, S.uploads[i].bytes.data(), size_t(kLayerBytes));
            VkBufferImageCopy r{};
            r.bufferOffset = i * kLayerBytes;
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, S.uploads[i].layer, 1 };
            r.imageExtent = { PaintConst::kLayerSide, PaintConst::kLayerSide, 1 };
            regions.push_back(r);
        }
        vmaFlushAllocation(allocator_, F.stage_alloc, 0, n * kLayerBytes);
        vkinit::transition_image(cmd, S.atlas.image, S.atlas_ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(cmd, F.stage, S.atlas.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(regions.size()), regions.data());
        vkinit::transition_image(cmd, S.atlas.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        S.atlas_ready = true;
        S.uploads.erase(S.uploads.begin(), S.uploads.begin() + std::ptrdiff_t(n));
        // (a source whose layers are all in now is drawn)
        for (auto& [k, s] : S.src)
            if (!s.uploaded) {
                bool pending = false;
                for (const auto& u : S.uploads) pending = pending || std::find(s.layers.begin(), s.layers.end(), u.layer) != s.layers.end();
                if (!pending) { s.uploaded = true; S.merged_dirty = true; }
            }
    }
    if (!S.atlas_ready) return;
    // ---- every source's boxes in drawing order: each decal's order, then the sources' order, then the file's ----
    if (S.merged_dirty) {
        S.merged_dirty = false;
        struct K { int order, rank; uint32_t i; };
        std::vector<K> keys;
                S.all.clear();
        for (const auto& [k, s] : S.src) {
            if (!s.uploaded) continue;
            for (size_t i = 0; i < s.recs.size(); ++i) {
                keys.push_back({ int(s.recs[i].p.w) - 32768, s.rank, uint32_t(S.all.size()) });
                S.all.push_back({ s.recs[i], s.spheres[i], s.reach[i] });
            }
        }
        std::stable_sort(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.order != b.order ? a.order < b.order : a.rank < b.rank; });
        std::vector<PaintState::Entry> sorted;
        sorted.reserve(keys.size());
        for (const K& k : keys) sorted.push_back(S.all[k.i]);
        S.all.swap(sorted);
        if (S.log) log::infof("[paint] %zu boxes from %zu sources", S.all.size(), S.src.size());
    }
    // (the copies of an older size, once no frame in flight reads them)
    for (auto it = S.retired.begin(); it != S.retired.end();) {
        if (frame_number_ > it->frame + kFrameOverlap + 1) {
            if (it->img.view) vkDestroyImageView(device_, it->img.view, nullptr);
            if (it->img.image) vmaDestroyImage(allocator_, it->img.image, it->img.alloc);
            it = S.retired.erase(it);
        } else ++it;
    }
    if (S.all.empty()) return;

    // ---- cull: the side planes, each box's range, its finest feature at least kMinFeaturePx ----
    const FrameView& fv = current_frame_view_;
    const uint32_t W = render_extent_.width, H = render_extent_.height;
    const float px_per_m = 0.5f * float(H) * std::abs(fv.proj[1][1]);
    auto* dst = static_cast<GpuPaintRec*>(F.recs_map);
    uint32_t n = 0;
    for (const auto& e : S.all) {
        const glm::vec3 c(e.sphere);
        const float dist = glm::length(c - fv.eye_pos);
        if (dist - e.sphere.w > e.reach.x) continue;
        const float near_d = std::max(dist - e.sphere.w, 1.0f);      // (the box's nearest point: a long line's near end)
        if (e.reach.y / near_d * px_per_m < PaintConst::kMinFeaturePx) continue;
        bool out = false;
        for (int k = 0; k < 4 && !out; ++k) out = glm::dot(glm::vec3(fv.frustum.planes[k]), c) + fv.frustum.planes[k].w < -e.sphere.w;
        if (out) continue;
        dst[n++] = e.r;
        if (n == PaintConst::kMaxDraw) break;
    }
    if (S.log && frame_number_ % 120 == 0) log::infof("[paint] %u of %zu boxes drawn", n, S.all.size());
    S.drawn = n;
    if (n == 0) return;
    vmaFlushAllocation(allocator_, F.recs_alloc, 0, VkDeviceSize(n) * sizeof(GpuPaintRec));

    // ---- the G-buffer's copies (made again at a new size; the old ones go when no frame reads them) ----
    if (S.copy_extent.width != W || S.copy_extent.height != H || !S.g0c.image) {
        if (S.g0c.image) S.retired.push_back({ S.g0c, frame_number_ });
        if (S.g1c.image) S.retired.push_back({ S.g1c, frame_number_ });
        S.g0c = PaintImg{}; S.g1c = PaintImg{};
        if (!ps_image(device_, allocator_, gbuffer0_format_, render_extent_, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, S.g0c) ||
            !ps_image(device_, allocator_, gbuffer1_format_, render_extent_, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, S.g1c)) {
            S.failed = true;
            log::warnf("[paint] the G-buffer's copies could not be made: no paint from now on");
            return;
        }
        S.copy_extent = render_extent_;
    }
    {
        const vkinit::ImageTransition pre[] = {
            { gbuffer0_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            { gbuffer1_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            { S.g0c.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
            { S.g1c.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
        };
        vkinit::transition_images_batch(cmd, pre, 4);
        VkImageCopy r{};
        r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        r.extent = { W, H, 1 };
        vkCmdCopyImage(cmd, gbuffer0_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, S.g0c.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        vkCmdCopyImage(cmd, gbuffer1_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, S.g1c.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        const vkinit::ImageTransition post[] = {
            { S.g0c.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { S.g1c.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { gbuffer0_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { gbuffer1_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { scene_color_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        };
        vkinit::transition_images_batch(cmd, post, 5);
    }
    {
        VkDescriptorImageInfo ii[4] = {
            { linear_sampler_, depth_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { linear_sampler_, S.g0c.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { linear_sampler_, S.g1c.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { S.sampler, S.atlas.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        VkWriteDescriptorSet w[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = F.set; w[i].dstBinding = 1 + i;
            w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
        }
        vkUpdateDescriptorSets(device_, 4, w, 0, nullptr);
    }
    PaintPC pc{};
    pc.vp = fv.vp;
    pc.inv_vp = fv.inv_vp;
    pc.screen = glm::vec4(float(W), float(H), 1.0f / float(W), 1.0f / float(H));
    pc.params = glm::vec4(0.15f, 0.55f, 0.80f, 0.0f);    // (the pre-lit ground's albedo under paint: asphalt; paint's roughness: the surface's, held to 0.55 .. 0.8)
    VkRenderingAttachmentInfo at[3] = {
        vkinit::color_attachment_info(scene_color_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        vkinit::color_attachment_info(gbuffer0_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        vkinit::color_attachment_info(gbuffer1_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) };
    VkRect2D sc{ { 0, 0 }, render_extent_ };
    VkRenderingInfo ri{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    ri.renderArea = sc; ri.layerCount = 1; ri.colorAttachmentCount = 3; ri.pColorAttachments = at;
    vkCmdBeginRendering(cmd, &ri);
    VkViewport vpt{ 0.0f, 0.0f, float(W), float(H), 0.0f, 1.0f };
    vkCmdSetViewport(cmd, 0, 1, &vpt);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &F.set, 0, nullptr);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 36, n, 0, 0);
    vkCmdEndRendering(cmd);
    const vkinit::ImageTransition to_read[] = {
        { scene_color_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { gbuffer0_image_,    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { gbuffer1_image_,    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    vkinit::transition_images_batch(cmd, to_read, 3);
}

}  // namespace vibe
