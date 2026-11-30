#pragma once
// People's occlusion (chr_occl.cpp, shaders/chr_occl.comp): its state.
//
// Private to chr_occl.cpp - vk_engine.h only knows the name of this struct and holds a pointer to
// it (chrocc_). Made on first use, freed by destroy_chr_occl().

#include "engine/vk_engine.h"

#include <array>
#include <unordered_map>

namespace vibe {

struct VulkanEngine::ChrOcclState {
    static constexpr uint32_t kCap = 96;                         // bodies tested a frame (40 NPC bodies + the players)
    static constexpr uint32_t kCmdFirst = 16 + kCap;             // first uint of the draw commands in `io`
    static constexpr VkDeviceSize kIoSize = VkDeviceSize(kCmdFirst + kCap * 4 * 5) * 4;
    struct PerFrame {                                            // one per frame in flight
        VkBuffer boxes = VK_NULL_HANDLE, io = VK_NULL_HANDLE;
        VmaAllocation boxes_alloc = nullptr, io_alloc = nullptr;
        void* boxes_map = nullptr;
        uint32_t* io_map = nullptr;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkImageView hiz_bound = VK_NULL_HANDLE;
        uint32_t n = 0;                                          // bodies sent when this slot was last used
        std::array<uint32_t, kCap> key{};                        // ... who they were (chr_occl_key)
        bool written = false;
    };
    std::array<PerFrame, kFrameOverlap> fr{};
    VkShaderModule module = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool inited = false, failed = false;
    // This frame's bodies (draw_player_body finds its slot by the avatar's address).
    uint64_t stamp = ~0ull;
    uint32_t n = 0;
    std::array<const void*, kCap> who{};
    // What the read-backs said: per key, how many results in a row had it hidden, and when.
    struct Hidden { uint64_t frame = 0; uint32_t run = 0; };
    std::unordered_map<uint32_t, Hidden> hidden;
    // VIBE_LOG_CHR_OCCL: sums over the logging interval
    uint64_t sum_in = 0, sum_seen = 0, sum_out = 0, sum_hidden = 0, sum_frames = 0;
};

}  // namespace vibe
