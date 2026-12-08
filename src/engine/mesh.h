#pragma once

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <functional>
#include <vector>

namespace vibe {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
};

struct Mesh {
    VkBuffer vertex_buffer = VK_NULL_HANDLE;
    VmaAllocation vertex_alloc = nullptr;
    VkBuffer index_buffer = VK_NULL_HANDLE;
    VmaAllocation index_alloc = nullptr;
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;
    // How many indices the index buffer really holds (create_mesh_from_data); 0 = index_count. More than
    // index_count when coarser levels follow the mesh's own list (castle_mesh.cpp make_mesh_part).
    uint32_t index_capacity = 0;
};
inline uint32_t mesh_index_capacity(const Mesh& m) { return m.index_capacity ? m.index_capacity : m.index_count; }

void destroy_mesh(VmaAllocator alloc, Mesh& mesh);
// Called by destroy_mesh before a mesh's buffers are freed, when set: the batched mesh-part draws
// (vk_engine/mesh_part_cull.cpp) keep a copy of a part's geometry by its vertex buffer and let it go here.
extern void (*g_destroy_mesh_hook)(const Mesh& mesh);

// Build a unit cube mesh (extents -0.5..+0.5) with per-face flat normals.
// Uses 24 vertices (4 per face for sharp normals) and 36 indices.
Mesh create_cube_mesh(VkDevice device, VmaAllocator alloc, VkQueue queue,
                      uint32_t queue_family);

// Cylinder mesh aligned with the Y axis (matching Jolt's CylinderShape
// convention), unit radius, half-length 1 (so total length 2). Instances
// scale and rotate it. Smooth side normals, flat caps.
Mesh create_cylinder_mesh(VkDevice device, VmaAllocator alloc, VkQueue queue,
                          uint32_t queue_family, int segments = 16);

// Upload an arbitrary indexed mesh (e.g. from a glTF or procedural builder).
// Buffers are device-local and wear the AS-input usage bits so they can also
// be referenced by a BLAS build.
Mesh create_mesh_from_data(VkDevice device, VmaAllocator alloc, VkQueue queue,
                           uint32_t queue_family,
                           const Vertex* vertices, uint32_t vertex_count,
                           const uint32_t* indices, uint32_t index_count);

// ASYNCHRONOUS UPLOADS (streaming without stalls). create_mesh_from_data and the mesh-part
// BLAS builds used to end each copy in vkQueueWaitIdle: every streamed part drained the
// graphics queue (10-16 ms of frames in flight), which made the 35-65 ms bursts while the
// airfield, rocks or highway streamed in. Now the work is recorded once, ends in a global
// barrier (so later work on the SAME queue sees it, in submission order), is submitted with
// its own fence, and what it borrowed (staging, scratch, pool) is freed when that fence has
// signalled - gpu_async_reap, once a frame. Work on ANOTHER queue (the TLAS build on the
// compute queue) is not ordered by that barrier: a BLAS built this way is "pending" until its
// fence signals, and the TLAS leaves it out until then (gpu_async_as_pending).
//   record:  fills the command buffer (the barrier is added after it);
//   release: runs on the main thread once the GPU is done (frees what record borrowed).
void gpu_async_submit(VkDevice device, VkQueue queue, uint32_t queue_family,
                      const std::function<void(VkCommandBuffer)>& record,
                      std::function<void()> release, uint64_t pending_as = 0,
                      std::vector<uint64_t> pending_bufs = {});
// Work submitted by the caller with its own fence (and command pool): tracked as a submit of its own - the fence
// and the pool destroyed and `release` run once the fence has signalled (gpu_async_reap). Main thread.
void gpu_async_adopt(VkDevice device, VkFence fence, VkCommandPool pool, std::function<void()> release);
// A BATCH (2026-12-08): while one lives on this thread, gpu_async_submit for that queue records into ONE
// command buffer (each record followed by the same barrier as before, so later records see earlier writes)
// and the batch is submitted once, with one fence, when it goes out of scope. For work that makes many small
// uploads and builds in one go - a roadside stretch of hundreds of parts was hundreds of pools, fences and
// submits on the frame thread. Nested batches join the outer one. VIBE_ASYNC_NO_BATCH=1: no batching.
class GpuAsyncBatch {
public:
    GpuAsyncBatch(VkDevice device, VkQueue queue, uint32_t queue_family);
    ~GpuAsyncBatch();
    GpuAsyncBatch(const GpuAsyncBatch&) = delete;
    GpuAsyncBatch& operator=(const GpuAsyncBatch&) = delete;
private:
    void* mine_ = nullptr;
};
// Frees what finished submits borrowed; wait_all: first wait for every one (shutdown, or
// before destroying a queue's resources wholesale).
void gpu_async_reap(VkDevice device, bool wait_all);
// Is this handle - an acceleration structure, or a buffer an upload writes - still being written?
bool gpu_async_as_pending(uint64_t as_handle);
// How many BLAS builds have finished so far (a part left out of the TLAS while pending comes in
// when its build finishes: the TLAS's change signature takes this)
uint64_t gpu_async_as_done();

} // namespace vibe
