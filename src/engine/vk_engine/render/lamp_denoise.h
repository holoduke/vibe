// The lamps' shadow filter (render/lamp_denoise.cpp, shaders/lamp_shadow_dn.comp; docs/ARCHITECTURE.md "The lamps'
// shadow filter", 2026-12-10). Its own header so that internal.h, which most files include, did not change for it.
#pragma once

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace vibe {
// _stale: the pictures must be made again for this size or switch (call _prepare with the GPU idle);
// _bindings: the views of the lighting set's bindings 45 (the lighting pass's record), 46 / 47 (the history);
// _begin: before the lighting pass - the record cleared; _dispatch: after it, with the lit picture (staging) in
// GENERAL layout - returns false (and records nothing) when the filter is off.
bool lamp_dn_stale(VkExtent2D ext);
void lamp_dn_prepare(VkDevice dev, VmaAllocator al, VkCommandBuffer cb, VkPipelineCache cache,
                     VkPipelineLayout layout, VkExtent2D ext);
void lamp_dn_bindings(VkImageView views[3]);
bool lamp_dn_active();
void lamp_dn_begin(VkCommandBuffer cmd);
bool lamp_dn_dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet set, VkExtent2D ext);
void lamp_dn_destroy(VkDevice dev, VmaAllocator al);
}
