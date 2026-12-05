// The tyre smoke's particle layer on the GPU (ninth round, 2026-12-04): vk_engine/smoke_tracers.cpp, run from
// smoke_volume.cpp only (the rules: engine/smoke_tracers.h; the passes: shaders/smoke_tracers.comp).
#pragma once
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <glm/glm.hpp>
#include <string>
#include <vector>
#include "engine/smoke_tracers.h"

namespace vibe::smoketrc {

// a wheel that emits this frame (the car the finest grid serves)
struct Emitter {
    glm::vec3 patch{0.0f}; float half_width = 0.12f;
    glm::vec3 axle{1.0f, 0.0f, 0.0f}; float spin_sign = 1.0f;
    glm::vec3 throw_vel{0.0f};
    float mass = 0.0f;              // smoke mass off it this frame (density x m3)
    float smoke = 0.0f;             // how hard it smokes (1 a tyre well alight)
    bool dust = false;              // a wheel's dust off unmade ground: dust tracers (engine/smoke_tracers.h DustTune)
};
struct FrameIn {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    uint32_t slot = 0;
    float dt = 0.0f;
    glm::vec3 grid_org{0.0f}, grid_ext{1.0f};
    float grid_cell = 0.1f;
    glm::vec3 focus{0.0f};          // the middle of the box's footprint
    float floor_y = 0.0f;
    glm::vec3 wind{0.0f};
    glm::vec3 sun{0.0f, 1.0f, 0.0f};    // towards the sun
    float sigma = 12.0f;            // extinction per density (1/m), the march's
    glm::vec4 dil{0.0f}, dil2{0.0f};
    int detail = 2;
    bool allowed = false;           // the volume is drawn and the finest grid is live
    std::vector<Emitter> em;
    uint64_t frame = 0;
};
struct FrameOut { bool live = false; glm::vec3 corner{0.0f}; int tracers = 0, vortons = 0; };

bool init(VkDevice dev, VmaAllocator al, const std::string& shader_dir, VkSampler linear, VkImageView grid_air, VkImageView grid_dye);
FrameOut update(VkDevice dev, const FrameIn& in);
VkImageView density_view();         // the box's density (r16f, GENERAL), for the march; VK_NULL_HANDLE when there is none
VkImageView light_view();           // the optical depth towards the sun through the box's smoke (r16f, GENERAL)
const Tune& tune();
void destroy(VkDevice dev, VmaAllocator al);

}  // namespace vibe::smoketrc
