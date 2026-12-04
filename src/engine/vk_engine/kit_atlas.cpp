// THE EQUIPMENT KIT'S ATLAS (2026-12-04): one baked picture for the launch site's instruments and
// fittings - dial faces, nameplates, tags, a flange's bolt circle, a weld bead, a jacket's seam
// (tools/rocket/gse_kit.py paints it; shaders/gse_kit.glsl reads it; docs/ARCHITECTURE.md "The tank
// farm's instruments").
//
// WHERE IT IS BOUND. The 53 scene texture slots are all taken, and one more would change the count in
// every shader that declares the arrays (the ground's, the lighting pass's, the ray-marched
// terrain's). So the atlas is NOT a slot: it is a texture of its own, a 2D array of two layers, at the
// scene set's binding 68. Only the mesh pass's fragment shader (cube.frag) declares it; a mesh part
// asks for it with texture index -26 (rocket.cpp kMats `gse_kit`) and its uv is the place in the atlas.
//   layer 0: colour (sRGB values in an UNORM picture; the shader takes them to linear), a = roughness
//   layer 1: the normal's x, y (tangent space, 0.5 = flat), b = metal, a = occlusion
// Files: assets/rocket/kit_c.png (colour), kit_n.png (normal x, y; b occlusion), kit_m.png (r
// roughness, g metal). Missing: a grey 4 x 4 picture - the binding must be valid.
// Not streamed: 2048 x 1024, two layers with their mip chain = 21 MB.
#include "engine/vk_engine/internal.h"
#include "engine/vk_initializers.h"
#include "engine/log.h"
#include <cstring>
#include <vector>

extern "C" {
    unsigned char* stbi_load(const char*, int*, int*, int*, int);
    void           stbi_image_free(void*);
}

namespace vibe {
namespace {
struct KitAtlas {
    VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE; VkSampler sampler = VK_NULL_HANDLE;
};
KitAtlas g_kit;

// the next smaller level of an RGBA8 picture (a box of four)
std::vector<uint8_t> half(const std::vector<uint8_t>& s, uint32_t w, uint32_t h) {
    const uint32_t w2 = std::max(w / 2, 1u), h2 = std::max(h / 2, 1u);
    std::vector<uint8_t> d(size_t(w2) * h2 * 4);
    for (uint32_t y = 0; y < h2; ++y)
        for (uint32_t x = 0; x < w2; ++x)
            for (int c = 0; c < 4; ++c) {
                const uint32_t x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1), y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
                const uint32_t v = s[(size_t(y0) * w + x0) * 4 + c] + s[(size_t(y0) * w + x1) * 4 + c] + s[(size_t(y1) * w + x0) * 4 + c] + s[(size_t(y1) * w + x1) * 4 + c];
                d[(size_t(y) * w2 + x) * 4 + c] = uint8_t((v + 2) / 4);
            }
    return d;
}
}  // namespace

void VulkanEngine::init_kit_atlas() {
    KitAtlas& K = g_kit;
    int w = 0, h = 0, c = 0, wn = 0, hn = 0, wm = 0, hm = 0;
    unsigned char* pc = ::stbi_load("assets/rocket/kit_c.png", &w, &h, &c, 4);
    unsigned char* pn = ::stbi_load("assets/rocket/kit_n.png", &wn, &hn, &c, 4);
    unsigned char* pm = ::stbi_load("assets/rocket/kit_m.png", &wm, &hm, &c, 4);
    const bool ok = pc && pn && pm && w == wn && h == hn && w == wm && h == hm && w > 0 && h > 0;
    if (!ok) { w = h = 4; log::warnf("[kit] assets/rocket/kit_c.png / kit_n.png / kit_m.png missing or of different sizes - the equipment's atlas is plain grey (blender -b --python tools/rocket/make_rocket.py)"); }
    std::vector<uint8_t> L0(size_t(w) * h * 4), L1(size_t(w) * h * 4);
    for (size_t i = 0; i < size_t(w) * h; ++i) {
        if (ok) {
            L0[i * 4 + 0] = pc[i * 4 + 0]; L0[i * 4 + 1] = pc[i * 4 + 1]; L0[i * 4 + 2] = pc[i * 4 + 2]; L0[i * 4 + 3] = pm[i * 4 + 0];
            L1[i * 4 + 0] = pn[i * 4 + 0]; L1[i * 4 + 1] = pn[i * 4 + 1]; L1[i * 4 + 2] = pm[i * 4 + 1]; L1[i * 4 + 3] = pn[i * 4 + 2];
        } else {
            L0[i * 4 + 0] = L0[i * 4 + 1] = L0[i * 4 + 2] = 128; L0[i * 4 + 3] = 150;
            L1[i * 4 + 0] = L1[i * 4 + 1] = 128; L1[i * 4 + 2] = 0; L1[i * 4 + 3] = 255;
        }
    }
    if (pc) ::stbi_image_free(pc);
    if (pn) ::stbi_image_free(pn);
    if (pm) ::stbi_image_free(pm);
    // the levels, both layers, in one staging buffer
    struct Lv { uint32_t w, h; size_t off[2]; };
    std::vector<Lv> lv;
    std::vector<uint8_t> all;
    {
        std::vector<uint8_t> a = std::move(L0), b = std::move(L1);
        uint32_t lw = uint32_t(w), lh = uint32_t(h);
        for (;;) {
            Lv l{ lw, lh, { all.size(), all.size() + a.size() } };
            all.insert(all.end(), a.begin(), a.end()); all.insert(all.end(), b.begin(), b.end());
            lv.push_back(l);
            if (lw == 1 && lh == 1) break;
            a = half(a, lw, lh); b = half(b, lw, lh);
            lw = std::max(lw / 2, 1u); lh = std::max(lh / 2, 1u);
        }
    }
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = { uint32_t(w), uint32_t(h), 1 };
    ici.mipLevels = uint32_t(lv.size()); ici.arrayLayers = 2; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &K.image, &K.alloc, nullptr), "kit atlas image");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = K.image; vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.format = VK_FORMAT_R8G8B8A8_UNORM;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(lv.size()), 0, 2 };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &K.view), "kit atlas view");
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.anisotropyEnable = VK_TRUE; si.maxAnisotropy = 8.0f; si.maxLod = VK_LOD_CLAMP_NONE;
    vk_check(vkCreateSampler(device_, &si, nullptr, &K.sampler), "kit atlas sampler");

    VkBuffer stage = VK_NULL_HANDLE; VmaAllocation stage_alloc = nullptr; VmaAllocationInfo info{};
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = all.size(); bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo sci{};
    sci.usage = VMA_MEMORY_USAGE_AUTO;
    sci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    vk_check(vmaCreateBuffer(allocator_, &bci, &sci, &stage, &stage_alloc, &info), "kit atlas staging");
    std::memcpy(info.pMappedData, all.data(), all.size());
    vmaFlushAllocation(allocator_, stage_alloc, 0, VK_WHOLE_SIZE);
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        auto move = [&](VkImageLayout from, VkImageLayout to) {
            VkImageMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.oldLayout = from; b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = K.image; b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(lv.size()), 0, 2 };
            b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        move(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        std::vector<VkBufferImageCopy> cp;
        for (size_t m = 0; m < lv.size(); ++m)
            for (uint32_t l = 0; l < 2; ++l) {
                VkBufferImageCopy r{};
                r.bufferOffset = lv[m].off[l];
                r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(m), l, 1 };
                r.imageExtent = { lv[m].w, lv[m].h, 1 };
                cp.push_back(r);
            }
        vkCmdCopyBufferToImage(cb, stage, K.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(cp.size()), cp.data());
        move(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    vmaDestroyBuffer(allocator_, stage, stage_alloc);

    VkDescriptorImageInfo ii{ K.sampler, K.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr{};
    wr.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wr.dstSet = scene_desc_set_;
    wr.dstBinding = 68;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &wr, 0, nullptr);
    if (ok) log::infof("[kit] the equipment's atlas: %d x %d, 2 layers, %zu levels, %.1f MB", w, h, lv.size(), double(all.size()) / 1048576.0);
}

void VulkanEngine::destroy_kit_atlas() {
    KitAtlas& K = g_kit;
    if (K.sampler) vkDestroySampler(device_, K.sampler, nullptr);
    if (K.view) vkDestroyImageView(device_, K.view, nullptr);
    if (K.image) vmaDestroyImage(allocator_, K.image, K.alloc);
    K = KitAtlas{};
}

}  // namespace vibe
