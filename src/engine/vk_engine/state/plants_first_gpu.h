// The stop depth's picture (scene binding 75, shaders `u_stop_depth`): see state/plants_first.h.
// Made, destroyed and bound with the depth pre-pass copy (core/setup.cpp); filled every frame in
// frame.cpp "Pass 0.1" - with the small plants when they went first, else the pre-pass depth alone.
#pragma once
#include <vulkan/vulkan.h>

namespace plants_first {

struct StopDepth {
    VkImage     image = VK_NULL_HANDLE;
    VkImageView view  = VK_NULL_HANDLE;
    void*       alloc = nullptr;          // (a VmaAllocation)
    bool        layout_valid = false;     // false until the first copy after it was made
};
StopDepth& stop_depth();

}  // namespace plants_first
