// THE STORY'S ATLAS (2026-12-11, agent "lizard"): what it holds and why it is not a texture slot - story_atlas.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/vk_engine/story/story_atlas.h"
#include "engine/vk_initializers.h"
#include "engine/log.h"
#include <vk_mem_alloc.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

extern "C" {
    unsigned char* stbi_load(const char*, int*, int*, int*, int);
    void           stbi_image_free(void*);
}

namespace vibe::story_atlas {
namespace {
constexpr uint32_t kLayers = 4;
struct Img {
    VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
};
Img g_hold, g_real;
VkSampler g_sampler = VK_NULL_HANDLE;
bool g_tried = false, g_loaded = false;

// the next smaller level of an RGBA8 picture (a box of four)
std::vector<uint8_t> half(const std::vector<uint8_t>& s, uint32_t w, uint32_t h) {
    const uint32_t w2 = (std::max)(w / 2, 1u), h2 = (std::max)(h / 2, 1u);
    std::vector<uint8_t> d(size_t(w2) * h2 * 4);
    for (uint32_t y = 0; y < h2; ++y)
        for (uint32_t x = 0; x < w2; ++x)
            for (int c = 0; c < 4; ++c) {
                const uint32_t x0 = (std::min)(2 * x, w - 1), x1 = (std::min)(2 * x + 1, w - 1), y0 = (std::min)(2 * y, h - 1), y1 = (std::min)(2 * y + 1, h - 1);
                const uint32_t v = s[(size_t(y0) * w + x0) * 4 + c] + s[(size_t(y0) * w + x1) * 4 + c] + s[(size_t(y1) * w + x0) * 4 + c] + s[(size_t(y1) * w + x1) * 4 + c];
                d[(size_t(y) * w2 + x) * 4 + c] = uint8_t((v + 2) / 4);
            }
    return d;
}

// Layers (w x h RGBA8, all the same size) with their mip chains into a new 2D array image; the view bound at `set`.
void make(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t family, VkDescriptorSet set, std::vector<std::vector<uint8_t>> layers,
          uint32_t w, uint32_t h, Img& out) {
    struct Lv { uint32_t w, h; std::vector<size_t> off; };
    std::vector<Lv> lv;
    std::vector<uint8_t> all;
    uint32_t lw = w, lh = h;
    for (;;) {
        Lv l{ lw, lh, {} };
        for (auto& L : layers) { l.off.push_back(all.size()); all.insert(all.end(), L.begin(), L.end()); }
        lv.push_back(std::move(l));
        if (lw == 1 && lh == 1) break;
        for (auto& L : layers) L = half(L, lw, lh);
        lw = (std::max)(lw / 2, 1u); lh = (std::max)(lh / 2, 1u);
    }
    const uint32_t nl = uint32_t(layers.size()), levels = uint32_t(lv.size());
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = { w, h, 1 };
    ici.mipLevels = levels; ici.arrayLayers = nl; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(alloc, &ici, &aci, &out.image, &out.alloc, nullptr), "story atlas image");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = out.image; vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.format = VK_FORMAT_R8G8B8A8_UNORM;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, nl };
    vk_check(vkCreateImageView(device, &vci, nullptr, &out.view), "story atlas view");
    if (!g_sampler) {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;     // (the stone's scan repeats; the skin's regions keep inside)
        si.anisotropyEnable = VK_TRUE; si.maxAnisotropy = 16.0f; si.maxLod = VK_LOD_CLAMP_NONE;
        vk_check(vkCreateSampler(device, &si, nullptr, &g_sampler), "story atlas sampler");
    }
    VkBuffer stage = VK_NULL_HANDLE; VmaAllocation stage_alloc = nullptr; VmaAllocationInfo info{};
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = all.size(); bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo sci{};
    sci.usage = VMA_MEMORY_USAGE_AUTO;
    sci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    vk_check(vmaCreateBuffer(alloc, &bci, &sci, &stage, &stage_alloc, &info), "story atlas staging");
    std::memcpy(info.pMappedData, all.data(), all.size());
    vmaFlushAllocation(alloc, stage_alloc, 0, VK_WHOLE_SIZE);
    vkinit::one_time_submit(device, queue, family, [&](VkCommandBuffer cb) {
        auto move = [&](VkImageLayout from, VkImageLayout to) {
            VkImageMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.oldLayout = from; b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = out.image; b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, nl };
            b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        move(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        std::vector<VkBufferImageCopy> cp;
        for (size_t m = 0; m < lv.size(); ++m)
            for (uint32_t l = 0; l < nl; ++l) {
                VkBufferImageCopy r{};
                r.bufferOffset = lv[m].off[l];
                r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(m), l, 1 };
                r.imageExtent = { lv[m].w, lv[m].h, 1 };
                cp.push_back(r);
            }
        vkCmdCopyBufferToImage(cb, stage, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(cp.size()), cp.data());
        move(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    vmaDestroyBuffer(alloc, stage, stage_alloc);
    VkDescriptorImageInfo ii{ g_sampler, out.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr{};
    wr.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wr.dstSet = set; wr.dstBinding = kBinding; wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(device, 1, &wr, 0, nullptr);
}

void free_img(VkDevice device, VmaAllocator alloc, Img& m) {
    if (m.view) vkDestroyImageView(device, m.view, nullptr);
    if (m.image) vmaDestroyImage(alloc, m.image, m.alloc);
    m = Img{};
}
}  // namespace

void init(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t family, VkDescriptorSet set) {
    std::vector<std::vector<uint8_t>> L(kLayers, std::vector<uint8_t>(4 * 4 * 4, 128));
    for (int l = 1; l < int(kLayers); l += 2)
        for (size_t i = 0; i < 16; ++i) { L[size_t(l)][i * 4 + 2] = 255; L[size_t(l)][i * 4 + 3] = 255; }     // (a flat normal, no occlusion)
    make(device, alloc, queue, family, set, std::move(L), 4, 4, g_hold);
}

bool load(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t family, VkDescriptorSet set) {
    if (g_tried) return g_loaded;
    g_tried = true;
    const auto t0 = std::chrono::steady_clock::now();
    struct Pic { unsigned char* p = nullptr; int w = 0, h = 0; };
    auto rd = [](const char* f) { Pic q; int c = 0; q.p = ::stbi_load(f, &q.w, &q.h, &c, 4); return q; };
    const char* files[6] = { "assets/story/lizard/tex/lizard_c.png", "assets/story/lizard/tex/lizard_r.png", "assets/story/lizard/tex/lizard_n.png",
                             "assets/story/lizard/tex/stone_c.jpg", "assets/story/lizard/tex/stone_r.png", "assets/story/lizard/tex/stone_n.jpg" };
    Pic P[6];
    bool ok = true;
    for (int i = 0; i < 6; ++i) {
        P[i] = rd(files[i]);
        if (!P[i].p || P[i].w != P[0].w || P[i].h != P[0].h) { ok = false; log::warnf("[story] %s missing or not %d x %d (blender -b --python tools/story/make_lizard.py)", files[i], P[0].w, P[0].h); }
    }
    if (ok) {
        const uint32_t w = uint32_t(P[0].w), h = uint32_t(P[0].h);
        const size_t n = size_t(w) * h;
        std::vector<std::vector<uint8_t>> L(kLayers, std::vector<uint8_t>(n * 4));
        for (size_t i = 0; i < n; ++i) {
            for (int c = 0; c < 3; ++c) { L[0][i * 4 + c] = P[0].p[i * 4 + c]; L[1][i * 4 + c] = P[2].p[i * 4 + c]; L[2][i * 4 + c] = P[3].p[i * 4 + c]; L[3][i * 4 + c] = P[5].p[i * 4 + c]; }
            L[0][i * 4 + 3] = P[1].p[i * 4]; L[1][i * 4 + 3] = 255; L[2][i * 4 + 3] = P[4].p[i * 4]; L[3][i * 4 + 3] = 255;
        }
        make(device, alloc, queue, family, set, std::move(L), w, h, g_real);
        g_loaded = true;
        log::infof("[story] the story's atlas: %u x %u, %u layers, %.1f MB, read in %.0f ms", w, h, kLayers, double(n) * 4.0 * kLayers * 4.0 / 3.0 / 1048576.0,
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    for (auto& q : P) if (q.p) ::stbi_image_free(q.p);
    return g_loaded;
}

void destroy(VkDevice device, VmaAllocator alloc) {
    free_img(device, alloc, g_real);
    free_img(device, alloc, g_hold);
    if (g_sampler) vkDestroySampler(device, g_sampler, nullptr);
    g_sampler = VK_NULL_HANDLE;
    g_tried = g_loaded = false;
}

}  // namespace vibe::story_atlas
