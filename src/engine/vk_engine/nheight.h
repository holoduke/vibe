#pragma once
// THE HEIGHT OF A NORMAL MAP IN ITS OWN TEXTURE (2026-12-05; docs/ARCHITECTURE.md "Video memory and RAM").
//
// The surfaces made at start-up (the pavilion's and the service station's sets, the rooms', the jeep's,
// the launch site's hull and slabs, the mart's goods, timber, gravestone, stained glass) carried their
// height in the ALPHA of the normal map: four unrelated channels, which no block format keeps (BC7 20 - 32
// dB), so those maps stayed RGBA8 - 4 bytes a texel. Now the normal goes up opaque (the cook makes it BC5,
// 1 byte a texel) and the height as a grey picture of its own (BC4, half a byte): 4 -> 1.5 bytes.
//
// The shaders read the height with `nm_height(slot, normal.a, ...)` (shaders/nm_height.glsl): the smaller of
// the normal map's alpha and this array's texel. A slot without a height of its own has a white texel here
// (1): it reads its alpha as before. A split slot's normal has alpha 1 (BC5's view gives 1; the first run,
// before the cache has its copy, uploads RGBA8 with alpha 255): it reads its height from here. So no
// shader needs to know which slots are split, and a slot can be split or not without touching a shader.
// Scene set binding 74, one per texture slot (VulkanEngine::kTextureCount). Streamed by need with the normal maps.
//
// VIBE_NO_HEIGHT_SPLIT=1: the heights stay in the normal maps' alpha (the old way; for A/B pictures).
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <cstdint>
#include <string>
#include <vector>

namespace vibe::nheight {

constexpr uint32_t kBinding = 74;
constexpr int kMaxSlots = 64;

bool split_on();
// The label a normal map's height is uploaded under: "office/normal" -> "office/relief", "foliage/timber_n" ->
// "foliage/timber_relief". The same folder, so it is streamed when its normal map is (tex_stream_gpu.cpp
// tex_stream_opt_in, by the label's start); not "height", so the cook holds it to the normal map's bar (35 dB,
// what the alpha had in the BC7 copies) and not to the 46 dB of a displacement map, which BC4 misses on these
// drawn bricks and boards (39 - 45 dB) - that left them RGBA8 at full size.
std::string label_for(const char* normal_label);
struct Slot { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE; };
// Takes a texture as slot's height; returns the one it had, for the caller to destroy when the GPU is done.
Slot put(int slot, Slot s);
// The texture streamer's access (tex_stream_gpu.cpp, kind 3: binding 74): it swaps levels in as for the normal maps.
Slot get(int slot);
void set(int slot, Slot s);
// The white 1 x 1 texture the other slots read.
void ensure_white(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family);
// Writes binding 74 of the scene set: `count` slots.
void write(VkDevice device, VkDescriptorSet set, VkSampler sampler, int count);
void destroy(VkDevice device, VmaAllocator alloc);
// Video memory of the heights (for the log).
uint64_t bytes(VmaAllocator alloc);

}  // namespace vibe::nheight
