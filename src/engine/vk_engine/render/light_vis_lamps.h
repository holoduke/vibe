// The visibility pass's lamps' pick (render/light_vis.cpp, shaders/light_vis_pick.comp; docs/ARCHITECTURE.md
// "The visibility pass", 2026-12-05): the views of the lighting set's bindings 43 (the choice of lights of each
// 2 x 2's traced pixel) and 44 (its light sprites' sum). Its own header so that internal.h, which 134 files
// include, did not change for it.
#pragma once

#include <vulkan/vulkan.h>

namespace vibe {
void light_vis_pick_bindings(VkImageView views[2]);
}
