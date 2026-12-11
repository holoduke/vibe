#pragma once
// THE STORY'S ATLAS (2026-12-11, agent "lizard"; story_atlas.cpp): the intro's lizard's skin and its stone's scan,
// one 2D array of four layers at the scene set's binding 79 - not a texture slot (the 60 slots would grow every
// sampler array, the ray-marched ground's among them). Read by shaders/skin_finish.glsl (-37 the skin, -38 the stone,
// -39 pebbles and gravel).
//   layer 0: the skin's colour (sRGB values), a = roughness      assets/story/lizard/tex/lizard_c.png + lizard_r.png
//   layer 1: the skin's normal x, y (y along +t), b = occlusion   lizard_n.png
//   layer 2: the stone's colour, a = roughness                    stone_c.jpg + stone_r.png (ambientCG Rock047, CC0)
//   layer 3: the stone's normal, b = occlusion                    stone_n.jpg
// At start-up the binding holds a 4 x 4 grey placeholder; the real pictures (2048 px, their mip chains: 85 MB) are
// read when a story scene first loads its props (story_props_setup) and kept until the game ends. The binding is
// UPDATE_AFTER_BIND + UNUSED_WHILE_PENDING (core/descriptors.cpp): no frame in flight has drawn a part that reads it
// before the swap, so it may be rewritten while they run.
#include <vulkan/vulkan.h>

typedef struct VmaAllocator_T* VmaAllocator;

namespace vibe::story_atlas {
constexpr uint32_t kBinding = 79;
void init(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family, VkDescriptorSet set);      // the placeholder
bool load(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family, VkDescriptorSet set);      // once; true when the pictures are in
void destroy(VkDevice device, VmaAllocator alloc);
}  // namespace vibe::story_atlas
