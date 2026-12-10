// ground_shapes.cpp - the level's ground shapes for the shaders: the shapes by cell round the camera
// (engine/world_places.h GpuGround; shaders/world_map.glsl GroundShapes, scene binding 78;
// docs/ARCHITECTURE.md "Ground shapes by cell").
//
//   init_ground_shapes()            the buffer (GPU memory: every height the terrain works out reads it) and its binding
//   record_ground_shapes_upload()   once a frame, before anything draws: when the camera has left the windows' middle
//                                   or the level's registry was swapped (a package arrived), the windows are made again
//                                   (places::Registry::fill_gpu_grid) and copied in with the frame's other uploads
//
// VIBE_LOG_GROUND_SHAPES=1: a line for every time the windows are made - shapes, list entries, bytes, microseconds.

#include "engine/vk_engine/internal.h"
#include "engine/globe.h"
#include "engine/world_places.h"
#include "engine/place_frame.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace vibe {

namespace {
constexpr size_t kMaxV = 262144;        // vec4s of lists and records the buffer holds (4 MB: some 30 000 shapes in reach)
constexpr size_t kBufBytes = places::GpuGround::kHeadBytes + places::GpuGround::kCellBytes + kMaxV * 16;
struct GroundShapesGpu {
    VkBuffer       buf = VK_NULL_HANDLE;
    VmaAllocation  alloc = nullptr;
    VkBuffer       stage[kFrameOverlap]{};
    VmaAllocation  stage_alloc[kFrameOverlap]{};
    void*          stage_map[kFrameOverlap]{};
    places::GpuGround g;
    bool           written = false;
    place_frame::GroundFrame f;             // (the windows' frame in the chart they were made in)
    uint32_t       serial = ~0u;            // ... globe::chart_serial() then
} G;
}  // namespace

void VulkanEngine::init_ground_shapes() {
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = kBufBytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &G.buf, &G.alloc, nullptr), "ground shapes buffer");
    // (no shape anywhere until the first frame's copy: both windows empty)
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        vkCmdFillBuffer(cb, G.buf, 0, VK_WHOLE_SIZE, 0u);
    });
    VkDescriptorBufferInfo bi{ G.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    w.dstSet = scene_desc_set_; w.dstBinding = 78; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &bi;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanEngine::destroy_ground_shapes() {
    for (uint32_t k = 0; k < kFrameOverlap; ++k) if (G.stage[k]) { vmaDestroyBuffer(allocator_, G.stage[k], G.stage_alloc[k]); G.stage[k] = VK_NULL_HANDLE; }
    if (G.buf) vmaDestroyBuffer(allocator_, G.buf, G.alloc);
    G.buf = VK_NULL_HANDLE;
}

void VulkanEngine::record_ground_shapes_upload(VkCommandBuffer cmd, uint32_t fslot) {
    if (!G.buf) return;
    // IN ANY CHART (2026-12-10). The shapes are home coordinates; the windows are round the camera wherever on the planet
    // it is, counted from an origin of their own near it (GpuGround), and the shader takes a chart point to them through
    // the frame made here when they are (place_frame.h ground_frame: home coordinates near the camera = h0 + J (p - wp0)).
    // Made again when the camera has left the windows' middle, the registry was swapped, or the chart changed.
    const glm::dvec2 eye(double(current_frame_view_.eye_pos.x), double(current_frame_view_.eye_pos.z));
    const uint32_t serial = globe::chart_serial();
    const places::Registry& R = places::home();
    if (G.written && G.serial == serial && !R.gpu_grid_stale(G.g, glm::vec2(G.f.home(eye)))) return;
    const auto t0 = std::chrono::steady_clock::now();
    G.f = place_frame::ground_frame(globe::current(), eye, double(places::kGgCell[places::kGgLevels - 1]));
    G.serial = serial;
    const glm::vec2 cam(G.f.home(eye));
    R.fill_gpu_grid(G.g, cam, kMaxV, G.f.o);
    G.g.set_frame(G.f.row0, G.f.row1);
    fslot %= kFrameOverlap;
    if (!G.stage[fslot]) {
        VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.size = kBufBytes;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo ai{};
        if (vmaCreateBuffer(allocator_, &bci, &aci, &G.stage[fslot], &G.stage_alloc[fslot], &ai) != VK_SUCCESS) return;
        G.stage_map[fslot] = ai.pMappedData;
    }
    const size_t bytes = G.g.bytes();
    G.g.pack(G.stage_map[fslot]);
    vmaFlushAllocation(allocator_, G.stage_alloc[fslot], 0, bytes);
    VkBufferMemoryBarrier b{ VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.buffer = G.buf; b.offset = 0; b.size = VK_WHOLE_SIZE;
    const VkPipelineStageFlags readers = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, readers, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &b, 0, nullptr);
    const VkBufferCopy cp{ 0, 0, bytes };
    vkCmdCopyBuffer(cmd, G.stage[fslot], G.buf, 1, &cp);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, readers, 0, 0, nullptr, 1, &b, 0, nullptr);
    G.written = true;
    if (static bool told = false; (G.g.left_out > 0 || G.g.dropped > 0) && !told) {
        told = true;
        log::warnf("[places] the ground shapes near the camera do not all fit the shader's buffer: %s, %d list entries dropped (a cell holds %d) - ground_shapes.cpp kMaxV",
                   G.g.left_out == 0 ? "all windows kept" : G.g.left_out == 1 ? "the far window left out (far places are drawn on the formula's ground)" : "NO shape is drawn", G.g.dropped, places::kGgCellMost);
    }
    if (static const bool lg = std::getenv("VIBE_LOG_GROUND_SHAPES") != nullptr; lg)      // VIBE_LOG_GROUND_SHAPES=1: a line each time the ground shapes' windows round the camera are made again - shapes, bytes, microseconds
    {
        // (how many shapes a height walks: in the camera's own 64 m cell, and the most in any cell of each window)
        const size_t cells = size_t(places::kGgWin) * places::kGgWin;
        const glm::vec2 lc = cam - G.g.o_m();
        const int cx = std::clamp(int(std::floor(lc.x / places::kGgCell[0])) - G.g.org[0].x, 0, places::kGgWin - 1), cz = std::clamp(int(std::floor(lc.y / places::kGgCell[0])) - G.g.org[0].y, 0, places::kGgWin - 1);
        uint32_t here = G.g.cell.empty() ? 0u : (G.g.cell[size_t(cz) * places::kGgWin + size_t(cx)] & 255u), most0 = 0, most1 = 0;
        for (size_t c = 0; c < cells && !G.g.cell.empty(); ++c) { most0 = std::max(most0, G.g.cell[c] & 255u); most1 = std::max(most1, G.g.cell[cells + c] & 255u); }
        log::infof("[ground-shapes] windows made at (%.0f, %.0f): %d shapes of %zu; the camera's cell holds %u, the fullest 64 m cell %u, the fullest 512 m cell %u; %zu vec4 of lists and records, %zu bytes copied, %.0f us",
                   double(cam.x), double(cam.y), G.g.shapes, R.stamps().size(), here, most0, most1, G.g.v.size(), bytes,
                   std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
    }
}

}  // namespace vibe
