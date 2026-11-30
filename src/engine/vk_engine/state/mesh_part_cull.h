#pragma once
// GPU visibility of the mesh parts (mesh_part_cull.cpp, shaders/mesh_part_cull.comp): its state.
//
// Private to mesh_part_cull.cpp - vk_engine.h only knows the name of this struct and holds a
// pointer to it (pcull_). Made on first use, freed by destroy_part_cull().

#include "engine/vk_engine.h"

#include <array>

namespace vibe {

struct VulkanEngine::PartCullState {
    struct PartIn {                      // = mesh_part_cull.comp Part
        glm::vec4  lo, hi;
        glm::uvec4 a, b;
        glm::vec4  err;
    };
    struct PerFrame {                    // one per frame in flight: the CPU writes `in` while the other frame runs
        VkBuffer in = VK_NULL_HANDLE, cmd = VK_NULL_HANDLE, rb = VK_NULL_HANDLE;
        VmaAllocation in_alloc = nullptr, cmd_alloc = nullptr, rb_alloc = nullptr;
        void* in_map = nullptr;
        void* rb_map = nullptr;
        bool rb_written = false;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkImageView hiz_bound = VK_NULL_HANDLE;
    };
    static constexpr uint32_t kCap = 16384;      // parts per frame (more: drawn from the CPU as before)
    std::array<PerFrame, kFrameOverlap> fr{};
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool      pool = VK_NULL_HANDLE;
    VkPipelineLayout      layout = VK_NULL_HANDLE;
    VkPipeline            pipeline = VK_NULL_HANDLE;
    VkShaderModule        module = VK_NULL_HANDLE;
    bool     failed = false;
    // This frame's selection (each part's slot: CastleMeshGpu::cull_slot / cull_frame) is valid while stamp == frame_number_.
    uint64_t stamp = ~0ull;
    VkBuffer cur_cmd = VK_NULL_HANDLE;
};

} // namespace vibe
