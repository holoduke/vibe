#include "engine/mesh.h"

#include "engine/log.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace vibe {

namespace {

void vk_check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) {
        log::errorf("mesh vk call failed: %s (%d)", what, static_cast<int>(r));
        throw std::runtime_error(std::string("mesh vk error: ") + what);
    }
}

struct Buffer {
    VkBuffer handle = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
};

Buffer make_buffer(VmaAllocator alloc, VkDeviceSize size,
                   VkBufferUsageFlags usage,
                   VmaMemoryUsage mem_usage,
                   VmaAllocationCreateFlags flags = 0) {
    VkBufferCreateInfo bci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .size = size, .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
    };
    VmaAllocationCreateInfo aci{};
    aci.usage = mem_usage;
    aci.flags = flags;
    Buffer b{};
    vk_check(vmaCreateBuffer(alloc, &bci, &aci, &b.handle, &b.alloc, nullptr),
             "vmaCreateBuffer");
    return b;
}

void copy_to_host_buffer(VmaAllocator alloc, VmaAllocation a,
                         const void* data, size_t bytes) {
    void* mapped = nullptr;
    vk_check(vmaMapMemory(alloc, a, &mapped), "vmaMapMemory");
    std::memcpy(mapped, data, bytes);
    vmaUnmapMemory(alloc, a);
}

} // namespace

// ---- asynchronous submits (mesh.h "ASYNCHRONOUS UPLOADS") ----
namespace {
struct AsyncOp {
    VkFence fence = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::function<void()> release;
    uint64_t as = 0;
    std::vector<uint64_t> bufs;              // (buffers it writes: pending too until it is done)
};
std::mutex g_async_mu;
std::vector<AsyncOp> g_async;
std::unordered_set<uint64_t> g_async_as;    // (handles - BLAS, buffers - whose work has not finished)
std::atomic<size_t> g_async_as_n{0};         // (its size: the TLAS asks per part, so no lock while nothing is pending)
std::atomic<uint64_t> g_async_as_done{0};    // (BLAS builds finished so far: the TLAS's change signature takes it - rt.cpp)
// Buffers destroy_mesh was asked to free while an upload still writes them (a mesh made and dropped at once - a
// load for its CPU copy only): freed by gpu_async_reap once that upload's fence has signalled.
struct LateFree { VmaAllocator alloc = nullptr; VkBuffer buf = VK_NULL_HANDLE; VmaAllocation mem = nullptr; };
std::vector<LateFree> g_late_free;
} // namespace

// The batch of this thread (GpuAsyncBatch): submits for its queue are recorded into one command buffer.
namespace {
struct AsyncBatch {
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    std::vector<std::function<void()>> release;
    std::vector<uint64_t> pending;          // (all its handles; the first BLAS counts as the op's `as`)
    uint64_t as = 0;
};
thread_local AsyncBatch* t_batch = nullptr;
}

GpuAsyncBatch::GpuAsyncBatch(VkDevice device, VkQueue queue, uint32_t queue_family) {
    static const bool off = std::getenv("VIBE_ASYNC_NO_BATCH") != nullptr;      // VIBE_ASYNC_NO_BATCH=1: one submit per upload / build, as before
    if (off || t_batch) return;                     // (nested: the outer batch takes it all)
    auto* b = new AsyncBatch;
    b->device = device; b->queue = queue; b->family = queue_family;
    t_batch = b;
    mine_ = b;
}

GpuAsyncBatch::~GpuAsyncBatch() {
    auto* b = static_cast<AsyncBatch*>(mine_);
    if (!b) return;
    t_batch = nullptr;
    if (b->cmd) {
        AsyncOp op;
        op.pool = b->pool;
        op.as = b->as;
        op.bufs = std::move(b->pending);
        auto rel = std::move(b->release);
        op.release = [rel = std::move(rel)]() { for (const auto& r : rel) if (r) r(); };
        vk_check(vkEndCommandBuffer(b->cmd), "async batch end");
        const VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
        vk_check(vkCreateFence(b->device, &fci, nullptr, &op.fence), "async batch fence");
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &b->cmd;
        vk_check(vkQueueSubmit(b->queue, 1, &si, op.fence), "async batch submit");
        std::lock_guard<std::mutex> lk(g_async_mu);
        g_async.push_back(std::move(op));          // (its handles went into the pending set as they were recorded)
    }
    delete b;
}

void gpu_async_submit(VkDevice device, VkQueue queue, uint32_t queue_family,
                      const std::function<void(VkCommandBuffer)>& record,
                      std::function<void()> release, uint64_t pending_as, std::vector<uint64_t> pending_bufs) {
    if (AsyncBatch* b = t_batch; b && b->queue == queue && b->device == device) {
        if (!b->cmd) {
            const VkCommandPoolCreateInfo pci{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                               VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, b->family };
            vk_check(vkCreateCommandPool(device, &pci, nullptr, &b->pool), "async batch pool");
            const VkCommandBufferAllocateInfo ai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                  b->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
            vk_check(vkAllocateCommandBuffers(device, &ai, &b->cmd), "async batch cmd");
            const VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                               VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
            vk_check(vkBeginCommandBuffer(b->cmd, &bi), "async batch begin");
        }
        record(b->cmd);
        // (the same barrier as a submit of its own ends in: what the next record reads - a BLAS build
        //  over the vertices just copied - sees this one's writes)
        VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
        vkCmdPipelineBarrier(b->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 1, &mb, 0, nullptr, 0, nullptr);
        if (release) b->release.push_back(std::move(release));
        std::lock_guard<std::mutex> lk(g_async_mu);
        if (pending_as) { if (!b->as) b->as = pending_as; else b->pending.push_back(pending_as); g_async_as.insert(pending_as); }
        for (uint64_t h : pending_bufs) { b->pending.push_back(h); g_async_as.insert(h); }
        g_async_as_n = g_async_as.size();
        return;
    }
    AsyncOp op;
    op.release = std::move(release);
    op.as = pending_as;
    op.bufs = std::move(pending_bufs);
    const VkCommandPoolCreateInfo pci{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                       VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queue_family };
    vk_check(vkCreateCommandPool(device, &pci, nullptr, &op.pool), "async pool");
    const VkCommandBufferAllocateInfo ai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                          op.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vk_check(vkAllocateCommandBuffers(device, &ai, &cmd), "async cmd");
    const VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                       VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vk_check(vkBeginCommandBuffer(cmd, &bi), "async begin");
    record(cmd);
    // (everything later on this queue, in submission order, sees what was written here)
    VkMemoryBarrier mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                        VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 1, &mb, 0, nullptr, 0, nullptr);
    vk_check(vkEndCommandBuffer(cmd), "async end");
    const VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
    vk_check(vkCreateFence(device, &fci, nullptr, &op.fence), "async fence");
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vk_check(vkQueueSubmit(queue, 1, &si, op.fence), "async submit");
    std::lock_guard<std::mutex> lk(g_async_mu);
    if (op.as) g_async_as.insert(op.as);
    for (uint64_t b : op.bufs) g_async_as.insert(b);
    g_async_as_n = g_async_as.size();
    g_async.push_back(std::move(op));
}

void gpu_async_adopt(VkDevice device, VkFence fence, VkCommandPool pool, std::function<void()> release) {
    (void)device;
    AsyncOp op;
    op.fence = fence;
    op.pool = pool;
    op.release = std::move(release);
    std::lock_guard<std::mutex> lk(g_async_mu);
    g_async.push_back(std::move(op));
}

void gpu_async_reap(VkDevice device, bool wait_all) {
    std::vector<AsyncOp> done;
    std::vector<LateFree> late;
    {
        std::lock_guard<std::mutex> lk(g_async_mu);
        for (size_t i = 0; i < g_async.size();) {
            AsyncOp& op = g_async[i];
            const VkResult r = wait_all ? vkWaitForFences(device, 1, &op.fence, VK_TRUE, UINT64_MAX)
                                        : vkGetFenceStatus(device, op.fence);
            if (r == VK_NOT_READY || r == VK_TIMEOUT) { ++i; continue; }
            // (VK_SUCCESS, or the device is lost: either way nothing more will run)
            if (op.as) { g_async_as.erase(op.as); g_async_as_done.fetch_add(1); }
            for (uint64_t b : op.bufs) g_async_as.erase(b);
            g_async_as_n = g_async_as.size();
            done.push_back(std::move(op));
            g_async[i] = std::move(g_async.back());
            g_async.pop_back();
        }
        for (size_t i = 0; i < g_late_free.size();) {
            if (g_async_as.count(uint64_t(g_late_free[i].buf))) { ++i; continue; }
            late.push_back(g_late_free[i]);
            g_late_free[i] = g_late_free.back();
            g_late_free.pop_back();
        }
    }
    for (AsyncOp& op : done) {
        vkDestroyFence(device, op.fence, nullptr);
        vkDestroyCommandPool(device, op.pool, nullptr);
        if (op.release) op.release();
    }
    for (const LateFree& f : late) vmaDestroyBuffer(f.alloc, f.buf, f.mem);
}

uint64_t gpu_async_as_done() { return g_async_as_done.load(); }

bool gpu_async_as_pending(uint64_t as_handle) {
    if (!as_handle || g_async_as_n.load(std::memory_order_relaxed) == 0) return false;
    std::lock_guard<std::mutex> lk(g_async_mu);
    return g_async_as.count(as_handle) != 0;
}

// Stage on host-visible, copy to device-local. Adds the AS-input usage bit so
// the same buffers can be referenced by VK_KHR_acceleration_structure builds.
Mesh create_mesh_from_data(VkDevice device, VmaAllocator alloc, VkQueue queue,
                           uint32_t queue_family,
                           const Vertex* verts, uint32_t vert_count,
                           const uint32_t* indices, uint32_t idx_count) {
    const VkDeviceSize vbo_size = sizeof(Vertex) * vert_count;
    const VkDeviceSize ibo_size = sizeof(uint32_t) * idx_count;

    Buffer vbo_stage = make_buffer(alloc, vbo_size,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VMA_MEMORY_USAGE_CPU_ONLY);
    copy_to_host_buffer(alloc, vbo_stage.alloc, verts, static_cast<size_t>(vbo_size));

    Buffer ibo_stage = make_buffer(alloc, ibo_size,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VMA_MEMORY_USAGE_CPU_ONLY);
    copy_to_host_buffer(alloc, ibo_stage.alloc, indices, static_cast<size_t>(ibo_size));

    constexpr VkBufferUsageFlags kRtFlags =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    Buffer vbo = make_buffer(alloc, vbo_size,
                             VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                             VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | kRtFlags,
                             VMA_MEMORY_USAGE_GPU_ONLY);
    Buffer ibo = make_buffer(alloc, ibo_size,
                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                             VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | kRtFlags,
                             VMA_MEMORY_USAGE_GPU_ONLY);

    // (TRANSFER_SRC on both: the batched mesh-part draws copy a part into their shared buffers -
    //  mesh_part_cull.cpp)
    // Both copies in one submit, not waited for: the staging is freed once its fence signals
    // (gpu_async_reap). Draws and BLAS builds recorded later on this queue are ordered after it.
    gpu_async_submit(device, queue, queue_family,
        [&](VkCommandBuffer cmd) {
            const VkBufferCopy rv{ 0, 0, vbo_size }, ri{ 0, 0, ibo_size };
            vkCmdCopyBuffer(cmd, vbo_stage.handle, vbo.handle, 1, &rv);
            vkCmdCopyBuffer(cmd, ibo_stage.handle, ibo.handle, 1, &ri);
        },
        [alloc, vbo_stage, ibo_stage]() {
            vmaDestroyBuffer(alloc, vbo_stage.handle, vbo_stage.alloc);
            vmaDestroyBuffer(alloc, ibo_stage.handle, ibo_stage.alloc);
        }, 0, { (uint64_t)vbo.handle, (uint64_t)ibo.handle });

    Mesh m{};
    m.vertex_buffer = vbo.handle;
    m.vertex_alloc = vbo.alloc;
    m.index_buffer = ibo.handle;
    m.index_alloc = ibo.alloc;
    m.vertex_count = vert_count;
    m.index_count = idx_count;
    m.index_capacity = idx_count;
    return m;
}

void (*g_destroy_mesh_hook)(const Mesh& mesh) = nullptr;

void destroy_mesh(VmaAllocator alloc, Mesh& m) {
    if (g_destroy_mesh_hook && m.vertex_buffer) g_destroy_mesh_hook(m);
    // (a buffer its upload still writes - gpu_async_submit's pending set - waits for that upload's fence: freeing
    //  it now pulled it from under a command buffer in flight, the validation layer's vkDestroyBuffer-00922)
    auto free_buf = [&](VkBuffer b, VmaAllocation a) {
        if (!b) return;
        if (g_async_as_n.load(std::memory_order_relaxed) != 0) {
            std::lock_guard<std::mutex> lk(g_async_mu);
            if (g_async_as.count(uint64_t(b))) { g_late_free.push_back({ alloc, b, a }); return; }
        }
        vmaDestroyBuffer(alloc, b, a);
    };
    free_buf(m.vertex_buffer, m.vertex_alloc);
    free_buf(m.index_buffer, m.index_alloc);
    m = {};
}

Mesh create_cube_mesh(VkDevice device, VmaAllocator alloc,
                      VkQueue queue, uint32_t queue_family) {
    // Unit cube, flat-shaded (one normal per face, so 4 unique verts per face).
    // UVs: each face is its own [0,1]² square with (0,0) at the lower-left
    // when looking at the face from outside the cube.
    constexpr float h = 0.5f;
    const Vertex verts[] = {
        // +X face (looking from +X toward origin, U along -Z, V along +Y)
        { { h,-h,-h}, { 1, 0, 0}, {1.0f, 0.0f} }, { { h, h,-h}, { 1, 0, 0}, {1.0f, 1.0f} },
        { { h, h, h}, { 1, 0, 0}, {0.0f, 1.0f} }, { { h,-h, h}, { 1, 0, 0}, {0.0f, 0.0f} },
        // -X face
        { {-h,-h, h}, {-1, 0, 0}, {1.0f, 0.0f} }, { {-h, h, h}, {-1, 0, 0}, {1.0f, 1.0f} },
        { {-h, h,-h}, {-1, 0, 0}, {0.0f, 1.0f} }, { {-h,-h,-h}, {-1, 0, 0}, {0.0f, 0.0f} },
        // +Y face (top, looking down: U along +X, V along +Z)
        { {-h, h,-h}, { 0, 1, 0}, {0.0f, 0.0f} }, { {-h, h, h}, { 0, 1, 0}, {0.0f, 1.0f} },
        { { h, h, h}, { 0, 1, 0}, {1.0f, 1.0f} }, { { h, h,-h}, { 0, 1, 0}, {1.0f, 0.0f} },
        // -Y face (bottom)
        { {-h,-h, h}, { 0,-1, 0}, {0.0f, 1.0f} }, { {-h,-h,-h}, { 0,-1, 0}, {0.0f, 0.0f} },
        { { h,-h,-h}, { 0,-1, 0}, {1.0f, 0.0f} }, { { h,-h, h}, { 0,-1, 0}, {1.0f, 1.0f} },
        // +Z face (looking from +Z back, U along +X, V along +Y)
        { {-h,-h, h}, { 0, 0, 1}, {0.0f, 0.0f} }, { { h,-h, h}, { 0, 0, 1}, {1.0f, 0.0f} },
        { { h, h, h}, { 0, 0, 1}, {1.0f, 1.0f} }, { {-h, h, h}, { 0, 0, 1}, {0.0f, 1.0f} },
        // -Z face
        { { h,-h,-h}, { 0, 0,-1}, {0.0f, 0.0f} }, { {-h,-h,-h}, { 0, 0,-1}, {1.0f, 0.0f} },
        { {-h, h,-h}, { 0, 0,-1}, {1.0f, 1.0f} }, { { h, h,-h}, { 0, 0,-1}, {0.0f, 1.0f} },
    };
    constexpr uint32_t kVtxCount = sizeof(verts) / sizeof(verts[0]);

    const uint32_t indices[] = {
        0, 1, 2,    0, 2, 3,
        4, 5, 6,    4, 6, 7,
        8, 9,10,    8,10,11,
       12,13,14,   12,14,15,
       16,17,18,   16,18,19,
       20,21,22,   20,22,23,
    };
    constexpr uint32_t kIdxCount = sizeof(indices) / sizeof(indices[0]);

    Mesh m = create_mesh_from_data(device, alloc, queue, queue_family,
                         verts, kVtxCount, indices, kIdxCount);
    log::infof("cube mesh created: %u verts, %u indices", kVtxCount, kIdxCount);
    return m;
}

Mesh create_cylinder_mesh(VkDevice device, VmaAllocator alloc, VkQueue queue,
                          uint32_t queue_family, int segments) {
    if (segments < 3) segments = 3;
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float r  = 1.0f;
    constexpr float hh = 1.0f;

    std::vector<Vertex> verts;
    verts.reserve(segments * 2 + (segments + 1) * 2);
    std::vector<uint32_t> indices;
    indices.reserve(segments * 6 + segments * 6);

    // Side: smooth radial normals, top + bottom ring.
    for (int i = 0; i < segments; ++i) {
        float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(segments);
        float cs = std::cos(a), sn = std::sin(a);
        glm::vec3 n(cs, 0.0f, sn);
        float u = static_cast<float>(i) / static_cast<float>(segments);
        verts.push_back({ glm::vec3(r * cs,  hh, r * sn), n, glm::vec2(u, 1.0f) });
        verts.push_back({ glm::vec3(r * cs, -hh, r * sn), n, glm::vec2(u, 0.0f) });
    }
    for (int i = 0; i < segments; ++i) {
        int j = (i + 1) % segments;
        uint32_t a = static_cast<uint32_t>(i) * 2 + 0;  // top i
        uint32_t b = static_cast<uint32_t>(i) * 2 + 1;  // bot i
        uint32_t c = static_cast<uint32_t>(j) * 2 + 1;  // bot j
        uint32_t d = static_cast<uint32_t>(j) * 2 + 0;  // top j
        indices.push_back(a); indices.push_back(b); indices.push_back(c);
        indices.push_back(a); indices.push_back(c); indices.push_back(d);
    }

    // Top cap fan (normal +Y). Verts duplicated so the cap is flat-shaded.
    // UVs: planar (XZ → UV), centred at 0.5,0.5 with radius 0.5.
    uint32_t top_center = static_cast<uint32_t>(verts.size());
    verts.push_back({ glm::vec3(0.0f, hh, 0.0f), glm::vec3(0, 1, 0),
                      glm::vec2(0.5f, 0.5f) });
    uint32_t top_first = static_cast<uint32_t>(verts.size());
    for (int i = 0; i < segments; ++i) {
        float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(segments);
        float cs = std::cos(a), sn = std::sin(a);
        verts.push_back({ glm::vec3(r * cs, hh, r * sn),
                          glm::vec3(0, 1, 0),
                          glm::vec2(0.5f + 0.5f * cs, 0.5f + 0.5f * sn) });
    }
    for (int i = 0; i < segments; ++i) {
        uint32_t a = top_first + static_cast<uint32_t>(i);
        uint32_t b = top_first + static_cast<uint32_t>((i + 1) % segments);
        indices.push_back(top_center); indices.push_back(b); indices.push_back(a);
    }

    // Bottom cap fan (normal -Y).
    uint32_t bot_center = static_cast<uint32_t>(verts.size());
    verts.push_back({ glm::vec3(0.0f, -hh, 0.0f), glm::vec3(0, -1, 0),
                      glm::vec2(0.5f, 0.5f) });
    uint32_t bot_first = static_cast<uint32_t>(verts.size());
    for (int i = 0; i < segments; ++i) {
        float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(segments);
        float cs = std::cos(a), sn = std::sin(a);
        verts.push_back({ glm::vec3(r * cs, -hh, r * sn),
                          glm::vec3(0, -1, 0),
                          glm::vec2(0.5f + 0.5f * cs, 0.5f - 0.5f * sn) });
    }
    for (int i = 0; i < segments; ++i) {
        uint32_t a = bot_first + static_cast<uint32_t>(i);
        uint32_t b = bot_first + static_cast<uint32_t>((i + 1) % segments);
        indices.push_back(bot_center); indices.push_back(a); indices.push_back(b);
    }

    Mesh m = create_mesh_from_data(device, alloc, queue, queue_family,
                         verts.data(), static_cast<uint32_t>(verts.size()),
                         indices.data(), static_cast<uint32_t>(indices.size()));
    log::infof("cylinder mesh created: %u verts, %u indices (%d segments)",
               m.vertex_count, m.index_count, segments);
    return m;
}

} // namespace vibe
