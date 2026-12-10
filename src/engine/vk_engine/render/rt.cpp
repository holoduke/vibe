// Ray tracing acceleration structures + per-frame TLAS rebuild. The cube
// and cylinder BLAS are built once at init from their meshes; the TLAS is
// host-mapped (768 instances) and rewritten every frame from the static
// brush bake + DynRender cache + particles + projectiles. UPDATE mode is
// used when the instance count is unchanged (the common case); a full
// BUILD only happens on count changes (spawn / despawn).

#include "engine/veg_lod.h"
#include "engine/veg_rt_slots.h"
#include "engine/vk_engine/internal.h"
#include "engine/cpu_prof.h"
#include "engine/thread_prio.h"
#include "engine/terrain.h"
#include "engine/vk_engine/state/jeep.h"      // (the NPC cars that stand: JeepState - below)

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace vibe {

// Sentinel instanceCustomIndex for the merged-static-BLAS TLAS instance.
// cube.frag's GI loop sees this and switches to per-primitive material
// lookup (`materials[gl_PrimitiveID / 12]`) instead of per-instance
// (`materials[customIndex]`). Picked at the top of the 24-bit range so it
// never collides with a legitimate materials-buffer slot.
inline constexpr uint32_t kStaticBlasInstSentinel = 0xFFFFFFu;

// Tris per cube — shader does `prim_id / kCubeTrisPerBox` to recover the
// brush index inside the merged BLAS. Mirrored as `12` in cube.frag.
inline constexpr uint32_t kCubeTrisPerBox = 12;

void VulkanEngine::init_rt() {
    // RT buffers (BLAS/TLAS storage, instance buffer, scratch) are touched
    // by both the graphics queue (cube.frag's ray queries) and the compute
    // queue (per-frame TLAS rebuild). When those queues live in different
    // families we use SHARING_MODE_CONCURRENT to avoid emitting queue-family
    // ownership-transfer barriers around every cross-queue access. The cost
    // is a small driver-level overhead vs. EXCLUSIVE on some hardware.
    const uint32_t shared_families[2] = { graphics_queue_family_, compute_queue_family_ };
    const VkSharingMode rt_sharing = compute_queue_distinct_
        ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    const uint32_t rt_share_count = compute_queue_distinct_ ? 2u : 0u;
    const uint32_t* rt_share_indices = compute_queue_distinct_ ? shared_families : nullptr;

    // Build a BLAS for an arbitrary vibe::Mesh. Reused for cube + cylinder.
    auto build_mesh_blas = [&](const Mesh& mesh, const char* tag,
                               VkBuffer& out_buffer, VmaAllocation& out_alloc,
                               VkAccelerationStructureKHR& out_as,
                               VkDeviceAddress& out_addr, bool allow_update = false) {
        const uint32_t tri_count = mesh.index_count / 3;
        VkDeviceAddress vbo_addr = buffer_device_address(device_, mesh.vertex_buffer);
        VkDeviceAddress ibo_addr = buffer_device_address(device_, mesh.index_buffer);

        VkAccelerationStructureGeometryTrianglesDataKHR tri{};
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = vbo_addr;
        tri.vertexStride = sizeof(Vertex);
        tri.maxVertex = mesh.vertex_count - 1;
        tri.indexType = VK_INDEX_TYPE_UINT32;
        tri.indexData.deviceAddress = ibo_addr;

        VkAccelerationStructureGeometryKHR geom{};
        geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.geometry.triangles = tri;
        // NO_DUPLICATE: the wall relief counts surface crossings along a ray

        // (cube.frag br_open_air); a triangle reported twice breaks the count.
        geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR |
                     VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;

        VkAccelerationStructureBuildGeometryInfoKHR bgi{};
        bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bgi.flags = blas_data_access_flag() | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                    (allow_update ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR : 0u);
        bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        bgi.geometryCount = 1;
        bgi.pGeometries = &geom;

        uint32_t prim_count = tri_count;
        VkAccelerationStructureBuildSizesInfoKHR sizes{};
        sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        g_rt.get_as_build_sizes(device_,
            VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &prim_count, &sizes);

        {
            VkBufferCreateInfo bci{
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .pNext = nullptr, .flags = 0,
                .size = sizes.accelerationStructureSize,
                .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .sharingMode = rt_sharing,
                .queueFamilyIndexCount = rt_share_count,
                .pQueueFamilyIndices = rt_share_indices,
            };
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                     &out_buffer, &out_alloc, nullptr),
                     "blas buffer");
        }
        VkAccelerationStructureCreateInfoKHR aci_blas{};
        aci_blas.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        aci_blas.buffer = out_buffer;
        aci_blas.size = sizes.accelerationStructureSize;
        aci_blas.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        vk_check(g_rt.create_as(device_, &aci_blas, nullptr, &out_as),
                 "vkCreateAccelerationStructureKHR blas");
        bgi.dstAccelerationStructure = out_as;

        VkBuffer scratch = VK_NULL_HANDLE;
        VmaAllocation scratch_alloc = nullptr;
        {
            VkBufferCreateInfo bci{
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .pNext = nullptr, .flags = 0,
                .size = sizes.buildScratchSize + kAsScratchPad,
                .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
            };
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                     &scratch, &scratch_alloc, nullptr),
                     "blas scratch");
        }
        bgi.scratchData.deviceAddress = scratch_device_address(device_, scratch);

        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                                [&](VkCommandBuffer cb) {
            VkAccelerationStructureBuildRangeInfoKHR range{};
            range.primitiveCount = tri_count;
            const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;
            g_rt.cmd_build_as(cb, 1, &bgi, &p_range);
        });

        vmaDestroyBuffer(allocator_, scratch, scratch_alloc);
        out_addr = as_device_address(device_, out_as);
        log::infof("BLAS (%s) built: %u tris", tag, tri_count);
    };

    build_mesh_blas(cube_mesh_, "cube",
                    blas_buffer_, blas_alloc_, blas_, blas_device_address_);
    build_mesh_blas(cylinder_mesh_, "cylinder",
                    cylinder_blas_buffer_, cylinder_blas_alloc_,
                    cylinder_blas_, cylinder_blas_device_address_);
    // Terrain BLAS — same lambda, since the terrain mesh is just a
    // standard Vertex/uint32 indexed mesh (built in init_world via
    // build_terrain_mesh).
    if (terrain_mesh_.index_count > 0) {
        build_mesh_blas(terrain_mesh_, "terrain",
                        terrain_blas_buffer_, terrain_blas_alloc_,
                        terrain_blas_, terrain_blas_device_address_, true);   // refittable (craters)
    }
    // Single big BLAS over the entire static castle. Replaces ~190 small
    // per-brush TLAS instances with one — drops top-level traversal cost
    // and (more importantly) keeps RT load below the GPU TDR threshold
    // when many dyn props + projectiles + particles share the TLAS.
    bake_merged_static_blas();
    build_castle_mesh_blas();
    build_veg_blas();
    build_mesh_part_blas(aa_parts_);
    build_mesh_part_blas(sam_missile_parts_);
    build_mesh_part_blas(rocket_parts_);

    // --- Allocate TLAS storage + scratch + instance buffer (rebuilt each frame) ---
    // Sized for the FIFO box cap (200) + ~32 static brushes/lanterns +
    // ~80 in-flight projectiles + ~256 hit particles + headroom.
    // (2026-11-27: 16384 - at 8192 it was full every frame: some 7000 trees and rocks took all but
    //  1024, and of some 6000 mesh parts - the rock formations' among them - only the first few hundred
    //  got in; the rest had no traced shadow. VIBE_TLAS_MAX=<n> to measure another size.)
    // (2026-12-10: 32768 - the shopping centre's food court wanted ~16.6 k (7 k trees and rocks, 9.8 k mesh parts);
    //  the instance buffers are 64 B an instance, the structure ~350 B: ~15 MB more in all.)
    tlas_max_instances_ = [] { const char* e = std::getenv("VIBE_TLAS_MAX"); const long v = e ? std::atol(e) : 32768L; return uint32_t(std::clamp(v, 4096L, 65536L)); }();

    {
        VkDeviceSize ibuf_size = sizeof(VkAccelerationStructureInstanceKHR) *
                                 tlas_max_instances_;
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0, .size = ibuf_size,
            .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = rt_sharing,
            .queueFamilyIndexCount = rt_share_count,
            .pQueueFamilyIndices = rt_share_indices,
        };
        // Device-local with BAR-mapped host write. The AS-build reads
        // this every frame on the compute queue; over PCIe it would
        // burn 1-3 ms per frame on large TLAS rebuilds. AUTO_PREFER_DEVICE
        // + HOST_ACCESS_SEQUENTIAL_WRITE asks VMA for the resizable BAR
        // path on supported GPUs, falling back to internal staging.
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
        for (uint32_t s = 0; s < kFrameOverlap; ++s) {   // one per frame slot
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                     &instances_buffer_[s], &instances_alloc_[s], nullptr),
                     "tlas instance buffer");
            VmaAllocationInfo ai{};
            vmaGetAllocationInfo(allocator_, instances_alloc_[s], &ai);
            instances_mapped_[s] = ai.pMappedData;
            instances_buffer_address_[s] = buffer_device_address(device_, instances_buffer_[s]);
        }
    }

    // Per-instance material buffer. Read by every cube.frag fragment as
    // an SSBO — placing it in DEVICE_LOCAL memory keeps that read off
    // PCIe. AUTO_PREFER_DEVICE + HOST_ACCESS_SEQUENTIAL_WRITE asks VMA
    // to use BAR-mapped device memory if the GPU supports it, falling
    // back to internal staging otherwise. Three vec4 per entry: color
    // (rgb)+full_emissive(a); emissive(rgb)+reserved; tex_params
    // (albedo idx, normal idx, uv scale, reserved).
    //
    // After the static-brush BLAS merge, customIndex ranges from 0
    // (per-brush material via gl_PrimitiveID/12 — the merged-BLAS
    // instance itself uses the sentinel custom_index) up to
    // M + tlas_max_instances_ for dynamic entries. Size accordingly so
    // dynamic slot writes never overflow.
    const uint32_t kStaticMatSlots = static_cast<uint32_t>(world_.brushes.size());
    // +1 reserves a slot for the terrain instance (Phase 1 single
    // heightmap mesh) right after the per-brush materials.
    const uint32_t kTotalMatSlots  = kStaticMatSlots + 1u + tlas_max_instances_;
    {
        VkDeviceSize size = static_cast<VkDeviceSize>(kTotalMatSlots) *
                            (3u * sizeof(glm::vec4));
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0, .size = size,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &materials_buffer_, &materials_alloc_, nullptr),
                 "materials buffer");
        VmaAllocationInfo ai{};
        vmaGetAllocationInfo(allocator_, materials_alloc_, &ai);
        materials_mapped_ = ai.pMappedData;
    }

    // Per-instance previous-frame transforms (mat4 per slot). cube.frag's
    // motion-vector output uses prev_mvp passed via push constants today;
    // this SSBO stays around for a future compute-shader motion-vec pass
    // that can read prev_world via gl_InstanceCustomIndex without needing
    // the engine to re-emit prev_mvp on every draw.
    //
    // Sized to match the materials buffer's customIndex range so dynamic
    // entries with customIndex = M + i can write without overflow.
    {
        VkDeviceSize size = static_cast<VkDeviceSize>(kTotalMatSlots) *
                            sizeof(glm::mat4);
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0, .size = size,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        };
        // Device-local with BAR-mapped host write — same rationale as
        // materials_buffer_ above (read by every cube.frag fragment).
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &prev_transforms_buffer_,
                                 &prev_transforms_alloc_, nullptr),
                 "prev transforms buffer");
        VmaAllocationInfo ai{};
        vmaGetAllocationInfo(allocator_, prev_transforms_alloc_, &ai);
        prev_transforms_mapped_ = ai.pMappedData;
    }

    // Query TLAS size at max instance count.
    VkAccelerationStructureGeometryInstancesDataKHR inst_data{};
    inst_data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    inst_data.arrayOfPointers = VK_FALSE;
    inst_data.data.deviceAddress = instances_buffer_address_[frame_number_ % kFrameOverlap];

    VkAccelerationStructureGeometryKHR tlas_geom{};
    tlas_geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    tlas_geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tlas_geom.geometry.instances = inst_data;
    tlas_geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;

    VkAccelerationStructureBuildGeometryInfoKHR tlas_bgi{};
    tlas_bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    tlas_bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    // ALLOW_UPDATE lets rebuild_tlas() pick UPDATE mode (vs full BUILD) for
    // frames where instance count is unchanged. Update is far cheaper than
    // build for moving instances.
    tlas_bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                     VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    tlas_bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    tlas_bgi.geometryCount = 1;
    tlas_bgi.pGeometries = &tlas_geom;

    VkAccelerationStructureBuildSizesInfoKHR tlas_sizes{};
    tlas_sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    g_rt.get_as_build_sizes(device_,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlas_bgi,
        &tlas_max_instances_, &tlas_sizes);

    tlas_buffer_size_ = tlas_sizes.accelerationStructureSize;
    {
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = tlas_buffer_size_,
            .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            .sharingMode = rt_sharing,
            .queueFamilyIndexCount = rt_share_count,
            .pQueueFamilyIndices = rt_share_indices,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &tlas_buffer_, &tlas_alloc_, nullptr),
                 "tlas buffer");
    }
    VkAccelerationStructureCreateInfoKHR aci_tlas{};
    aci_tlas.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    aci_tlas.buffer = tlas_buffer_;
    aci_tlas.size = tlas_buffer_size_;
    aci_tlas.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    vk_check(g_rt.create_as(device_, &aci_tlas, nullptr, &tlas_),
             "vkCreateAccelerationStructureKHR tlas");
    // Per-slot build targets (frames in flight). Same size as tlas_ so a
    // CLONE copy into tlas_ is always legal.
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = tlas_buffer_size_,
            .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            .sharingMode = rt_sharing,
            .queueFamilyIndexCount = rt_share_count,
            .pQueueFamilyIndices = rt_share_indices,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &tlas_stage_buffer_[s], &tlas_stage_alloc_[s], nullptr),
                 "tlas stage buffer");
        VkAccelerationStructureCreateInfoKHR ci = aci_tlas;
        ci.buffer = tlas_stage_buffer_[s];
        vk_check(g_rt.create_as(device_, &ci, nullptr, &tlas_stage_[s]),
                 "vkCreateAccelerationStructureKHR tlas stage");
    }
    tlas_last_built_slot_ = -1;
    tlas_publish_pending_ = false;

    {
        // Scratch must hold whichever of {build, update} is bigger — the same
        // buffer is reused for both modes in rebuild_tlas().
        VkDeviceSize scratch_size = tlas_sizes.buildScratchSize + kAsScratchPad;
        if (tlas_sizes.updateScratchSize > scratch_size) {
            scratch_size = tlas_sizes.updateScratchSize + kAsScratchPad;
        }
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = scratch_size,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            // Scratch is only touched by the compute queue's AS build, but
            // we include CONCURRENT here for symmetry — the BLAS build at
            // init time uses one_time_submit on the graphics queue, which
            // means the FIRST scratch use is on graphics. CONCURRENT avoids
            // the implicit ownership claim getting "stuck" on graphics
            // family when the per-frame TLAS build then runs on compute.
            .sharingMode = rt_sharing,
            .queueFamilyIndexCount = rt_share_count,
            .pQueueFamilyIndices = rt_share_indices,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &tlas_scratch_buffer_, &tlas_scratch_alloc_, nullptr),
                 "tlas scratch");
        tlas_scratch_address_ = scratch_device_address(device_, tlas_scratch_buffer_);
    }

    rt_initialized_ = true;
    log::infof("RT initialized: max %u instances, TLAS buffer %llu B",
               tlas_max_instances_,
               static_cast<unsigned long long>(tlas_buffer_size_));
}

// Refit (UPDATE) the terrain BLAS in place after crater edits rewrote some
// of its vertices. Records into cb; the caller destroys *scratch after the
// submission completes. Built with ALLOW_UPDATE in init_rt.
void VulkanEngine::record_terrain_blas_refit(VkCommandBuffer cb, VkBuffer* scratch,
                                             VmaAllocation* scratch_alloc) {
    *scratch = VK_NULL_HANDLE; *scratch_alloc = nullptr;
    if (!terrain_blas_ || terrain_mesh_.index_count == 0) return;
    VkAccelerationStructureGeometryTrianglesDataKHR tri{};
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = buffer_device_address(device_, terrain_mesh_.vertex_buffer);
    tri.vertexStride = sizeof(Vertex);
    tri.maxVertex = terrain_mesh_.vertex_count - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = buffer_device_address(device_, terrain_mesh_.index_buffer);
    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.geometry.triangles = tri;
    // NO_DUPLICATE: the wall relief counts surface crossings along a ray

    // (cube.frag br_open_air); a triangle reported twice breaks the count.
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR |
                 VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR bgi{};
    bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bgi.flags = blas_data_access_flag() | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
    bgi.srcAccelerationStructure = terrain_blas_;
    bgi.dstAccelerationStructure = terrain_blas_;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;
    uint32_t prim_count = terrain_mesh_.index_count / 3;
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    g_rt.get_as_build_sizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &prim_count, &sizes);
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = std::max<VkDeviceSize>(sizes.updateScratchSize, 256) + kAsScratchPad;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateBuffer(allocator_, &bci, &aci, scratch, scratch_alloc, nullptr), "terrain refit scratch");
    bgi.scratchData.deviceAddress = scratch_device_address(device_, *scratch);
    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = prim_count;
    const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;
    g_rt.cmd_build_as(cb, 1, &bgi, &p_range);
}

void VulkanEngine::destroy_rt() {
    if (tlas_)               g_rt.destroy_as(device_, tlas_, nullptr);
    if (blas_)               g_rt.destroy_as(device_, blas_, nullptr);
    if (cylinder_blas_)      g_rt.destroy_as(device_, cylinder_blas_, nullptr);
    if (merged_static_blas_) g_rt.destroy_as(device_, merged_static_blas_, nullptr);
    if (terrain_blas_)       g_rt.destroy_as(device_, terrain_blas_, nullptr);
    if (tlas_scratch_buffer_) vmaDestroyBuffer(allocator_, tlas_scratch_buffer_, tlas_scratch_alloc_);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        if (tlas_stage_[s]) g_rt.destroy_as(device_, tlas_stage_[s], nullptr);
        if (tlas_stage_buffer_[s]) vmaDestroyBuffer(allocator_, tlas_stage_buffer_[s], tlas_stage_alloc_[s]);
        tlas_stage_[s] = VK_NULL_HANDLE; tlas_stage_buffer_[s] = VK_NULL_HANDLE; tlas_stage_alloc_[s] = nullptr;
        if (instances_buffer_[s]) vmaDestroyBuffer(allocator_, instances_buffer_[s], instances_alloc_[s]);
        instances_buffer_[s] = VK_NULL_HANDLE; instances_alloc_[s] = nullptr;
        instances_mapped_[s] = nullptr; instances_buffer_address_[s] = 0;
    }
    if (materials_buffer_)    vmaDestroyBuffer(allocator_, materials_buffer_, materials_alloc_);
    if (prev_transforms_buffer_) vmaDestroyBuffer(allocator_, prev_transforms_buffer_, prev_transforms_alloc_);
    if (tlas_buffer_)         vmaDestroyBuffer(allocator_, tlas_buffer_, tlas_alloc_);
    if (blas_buffer_)         vmaDestroyBuffer(allocator_, blas_buffer_, blas_alloc_);
    if (cylinder_blas_buffer_) vmaDestroyBuffer(allocator_, cylinder_blas_buffer_, cylinder_blas_alloc_);
    if (merged_static_blas_buffer_) vmaDestroyBuffer(allocator_, merged_static_blas_buffer_, merged_static_blas_alloc_);
    if (merged_static_mesh_.vertex_buffer) destroy_mesh(allocator_, merged_static_mesh_);
    if (terrain_blas_buffer_) vmaDestroyBuffer(allocator_, terrain_blas_buffer_, terrain_blas_alloc_);
    if (terrain_mesh_.vertex_buffer) destroy_mesh(allocator_, terrain_mesh_);
    destroy_terrain_clod();
    tlas_ = blas_ = cylinder_blas_ = merged_static_blas_ = terrain_blas_ = VK_NULL_HANDLE;
    tlas_buffer_ = blas_buffer_ = cylinder_blas_buffer_ = merged_static_blas_buffer_ =
        terrain_blas_buffer_ =
        tlas_scratch_buffer_ = materials_buffer_ =
        prev_transforms_buffer_ = VK_NULL_HANDLE;
    tlas_alloc_ = blas_alloc_ = cylinder_blas_alloc_ = merged_static_blas_alloc_ =
        terrain_blas_alloc_ =
        tlas_scratch_alloc_ = materials_alloc_ =
        prev_transforms_alloc_ = nullptr;
    cylinder_blas_device_address_ = 0;
    merged_static_blas_device_address_ = 0;
    merged_static_brush_count_ = 0;
    terrain_blas_device_address_ = 0;
    materials_mapped_ = nullptr;
    prev_transforms_mapped_ = nullptr;
    rt_initialized_ = false;
}

void VulkanEngine::bake_merged_static_blas() {
    // Concatenate every world_.brush's cube into one world-space triangle
    // soup. The unit-cube vertex template lives in cube_mesh_ but we need
    // *positions only* in world space — normals and UVs are unused for RT
    // (cube.frag's primary shading reads from raster, RT only sees triangle
    // intersections). We still pack the full Vertex struct because that's
    // the only path our `create_mesh_from_data` upload helper takes.
    //
    // 24 verts × N brushes; 36 indices × N brushes (12 tris × N brushes).
    // For a 200-brush castle that's 4800 verts / 7200 indices — trivial.
    const uint32_t M = static_cast<uint32_t>(world_.brushes.size());
    if (M == 0) {
        merged_static_brush_count_ = 0;
        return;
    }

    // Cube template (positions only — normals/UVs zeroed since RT ignores).
    constexpr float h = 0.5f;
    static const glm::vec3 kCubePos[24] = {
        // +X
        { h,-h,-h}, { h, h,-h}, { h, h, h}, { h,-h, h},
        // -X
        {-h,-h, h}, {-h, h, h}, {-h, h,-h}, {-h,-h,-h},
        // +Y
        {-h, h,-h}, {-h, h, h}, { h, h, h}, { h, h,-h},
        // -Y
        {-h,-h, h}, {-h,-h,-h}, { h,-h,-h}, { h,-h, h},
        // +Z
        {-h,-h, h}, { h,-h, h}, { h, h, h}, {-h, h, h},
        // -Z
        { h,-h,-h}, {-h,-h,-h}, {-h, h,-h}, { h, h,-h},
    };
    static const uint32_t kCubeIdx[36] = {
        0, 1, 2,    0, 2, 3,
        4, 5, 6,    4, 6, 7,
        8, 9,10,    8,10,11,
       12,13,14,   12,14,15,
       16,17,18,   16,18,19,
       20,21,22,   20,22,23,
    };

    std::vector<Vertex>   verts;
    std::vector<uint32_t> indices;
    verts.reserve(M * 24);
    indices.reserve(M * 36);
    // CRITICAL: brush ordering in the merged buffer must match the order the
    // shader recovers via `gl_PrimitiveID / 12`. We push in `world_.brushes`
    // order so brush[i] occupies primitive range [i*12, i*12 + 12).
    for (uint32_t bi = 0; bi < M; ++bi) {
        const auto& b = world_.brushes[bi];
        const uint32_t v_off = bi * 24;
        for (int v = 0; v < 24; ++v) {
            glm::vec3 wp = b.center + kCubePos[v] * b.size;
            verts.push_back({wp, glm::vec3(0.0f), glm::vec2(0.0f)});
        }
        for (int k = 0; k < 36; ++k) {
            indices.push_back(v_off + kCubeIdx[k]);
        }
    }

    merged_static_mesh_ = create_mesh_from_data(
        device_, allocator_, graphics_queue_, graphics_queue_family_,
        verts.data(), static_cast<uint32_t>(verts.size()),
        indices.data(), static_cast<uint32_t>(indices.size()));
    merged_static_brush_count_ = M;

    // Build a BLAS over the merged triangle soup. PREFER_FAST_TRACE +
    // single-build (no UPDATE flag) — this geometry never changes after
    // level load.
    const uint32_t tri_count = merged_static_mesh_.index_count / 3;
    VkDeviceAddress vbo_addr = buffer_device_address(device_, merged_static_mesh_.vertex_buffer);
    VkDeviceAddress ibo_addr = buffer_device_address(device_, merged_static_mesh_.index_buffer);

    VkAccelerationStructureGeometryTrianglesDataKHR tri{};
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = vbo_addr;
    tri.vertexStride = sizeof(Vertex);
    tri.maxVertex = merged_static_mesh_.vertex_count - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = ibo_addr;

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.geometry.triangles = tri;
    // NO_DUPLICATE: the wall relief counts surface crossings along a ray

    // (cube.frag br_open_air); a triangle reported twice breaks the count.
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR |
                 VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;

    VkAccelerationStructureBuildGeometryInfoKHR bgi{};
    bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    // ALLOW_COMPACTION lets us re-create the AS at its actual minimum size
    // after the initial build. NVIDIA's BVH builder typically over-allocates
    // by 30-50% for worst-case fits; compacting reclaims that VRAM AND tends
    // to give a slightly faster traversal because the post-compact tree fits
    // tighter in cache. Required because the merged BLAS for ~1800 tris is
    // permanent — we'd carry the over-allocation forever otherwise.
    bgi.flags = blas_data_access_flag() | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    uint32_t prim_count = tri_count;
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    g_rt.get_as_build_sizes(device_,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &prim_count, &sizes);

    // Mirror init_rt()'s rt_sharing decision so the BLAS storage is visible
    // from BOTH the graphics queue (during cube.frag ray traversal) and the
    // compute queue (during the per-frame TLAS rebuild that references this
    // BLAS by device address). Without this, NVIDIA's driver eventually
    // surfaces the EXCLUSIVE-with-cross-queue-access as a DEVICE_LOST.
    const uint32_t shared_families[2] = {
        graphics_queue_family_, compute_queue_family_
    };
    const VkSharingMode rt_sharing = compute_queue_distinct_
        ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    const uint32_t rt_share_count = compute_queue_distinct_ ? 2u : 0u;
    const uint32_t* rt_share_indices = compute_queue_distinct_ ? shared_families : nullptr;
    {
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = sizes.accelerationStructureSize,
            .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            .sharingMode = rt_sharing,
            .queueFamilyIndexCount = rt_share_count,
            .pQueueFamilyIndices = rt_share_indices,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &merged_static_blas_buffer_,
                                 &merged_static_blas_alloc_, nullptr),
                 "merged static blas buffer");
    }
    VkAccelerationStructureCreateInfoKHR aci_blas{};
    aci_blas.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    aci_blas.buffer = merged_static_blas_buffer_;
    aci_blas.size = sizes.accelerationStructureSize;
    aci_blas.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    vk_check(g_rt.create_as(device_, &aci_blas, nullptr, &merged_static_blas_),
             "vkCreateAccelerationStructureKHR merged static blas");
    bgi.dstAccelerationStructure = merged_static_blas_;

    VkBuffer scratch = VK_NULL_HANDLE;
    VmaAllocation scratch_alloc = nullptr;
    {
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = sizes.buildScratchSize + kAsScratchPad,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                 &scratch, &scratch_alloc, nullptr),
                 "merged static blas scratch");
    }
    bgi.scratchData.deviceAddress = scratch_device_address(device_, scratch);

    // Single-shot query pool to read back the post-build compacted size.
    VkQueryPoolCreateInfo qpci{};
    qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    qpci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    qpci.queryCount = 1;
    VkQueryPool qpool = VK_NULL_HANDLE;
    vk_check(vkCreateQueryPool(device_, &qpci, nullptr, &qpool),
             "compaction query pool");

    // Build + write compacted-size query in one submit. The barrier between
    // the build and the query is mandatory: writeProperties needs the build
    // result fully visible.
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                            [&](VkCommandBuffer cb) {
        vkCmdResetQueryPool(cb, qpool, 0, 1);
        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = tri_count;
        const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;
        g_rt.cmd_build_as(cb, 1, &bgi, &p_range);

        VkMemoryBarrier2 mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cb, &dep);

        g_rt.cmd_write_as_props(cb, 1, &merged_static_blas_,
            VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
            qpool, 0);
    });

    VkDeviceSize compacted_size = 0;
    vk_check(vkGetQueryPoolResults(device_, qpool, 0, 1,
                                   sizeof(VkDeviceSize), &compacted_size,
                                   sizeof(VkDeviceSize),
                                   VK_QUERY_RESULT_WAIT_BIT |
                                   VK_QUERY_RESULT_64_BIT),
             "compaction size query result");
    vkDestroyQueryPool(device_, qpool, nullptr);

    if (compacted_size > 0 && compacted_size < sizes.accelerationStructureSize) {
        // Allocate a new tighter buffer + AS, copy with COMPACT mode, swap in.
        VkBuffer compact_buf = VK_NULL_HANDLE;
        VmaAllocation compact_alloc = nullptr;
        {
            VkBufferCreateInfo bci{
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .pNext = nullptr, .flags = 0,
                .size = compacted_size,
                .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .sharingMode = rt_sharing,
                .queueFamilyIndexCount = rt_share_count,
                .pQueueFamilyIndices = rt_share_indices,
            };
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                                     &compact_buf, &compact_alloc, nullptr),
                     "merged static blas compact buffer");
        }
        VkAccelerationStructureKHR compact_as = VK_NULL_HANDLE;
        VkAccelerationStructureCreateInfoKHR aci_c{};
        aci_c.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        aci_c.buffer = compact_buf;
        aci_c.size = compacted_size;
        aci_c.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        vk_check(g_rt.create_as(device_, &aci_c, nullptr, &compact_as),
                 "compact AS");

        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                                [&](VkCommandBuffer cb) {
            VkCopyAccelerationStructureInfoKHR cinfo{};
            cinfo.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
            cinfo.src = merged_static_blas_;
            cinfo.dst = compact_as;
            cinfo.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
            g_rt.cmd_copy_as(cb, &cinfo);
        });

        const VkDeviceSize before = sizes.accelerationStructureSize;
        // Swap and free the original. Safe to do here because the
        // one_time_submit above already returned with vkQueueWaitIdle.
        g_rt.destroy_as(device_, merged_static_blas_, nullptr);
        vmaDestroyBuffer(allocator_, merged_static_blas_buffer_, merged_static_blas_alloc_);
        merged_static_blas_ = compact_as;
        merged_static_blas_buffer_ = compact_buf;
        merged_static_blas_alloc_ = compact_alloc;
        log::infof("BLAS (merged-static) compacted: %llu -> %llu bytes (%.0f%%)",
                   static_cast<unsigned long long>(before),
                   static_cast<unsigned long long>(compacted_size),
                   100.0 * static_cast<double>(compacted_size) /
                          static_cast<double>(before));
    }

    vmaDestroyBuffer(allocator_, scratch, scratch_alloc);
    merged_static_blas_device_address_ = as_device_address(device_, merged_static_blas_);
    log::infof("BLAS (merged-static): %u brushes, %u tris", M, tri_count);
}

void VulkanEngine::bake_static_brushes() {
    constexpr glm::vec4 kNoTex(-1.0f, -1.0f, 1.0f, 0.0f);
    const bool tex_on = rt_.textures_enabled;
    const bool merged = rt_.use_merged_static_blas &&
                        merged_static_blas_device_address_ != 0;

    static_brush_instances_.clear();
    static_brush_materials_.clear();
    static_brush_worlds_.clear();
    static_brush_materials_.reserve(world_.brushes.size() * 3);
    static_brush_worlds_.reserve(world_.brushes.size());

    if (merged && !world_.brushes.empty()) {
        // Merged path: one TLAS instance covering the whole castle. Material
        // lookup in cube.frag is routed through gl_PrimitiveID/12 by the
        // sentinel custom index.
        static_brush_instances_.reserve(1);
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform.matrix[0][0] = 1.0f;
        inst.transform.matrix[1][1] = 1.0f;
        inst.transform.matrix[2][2] = 1.0f;
        inst.instanceCustomIndex = kStaticBlasInstSentinel;
        inst.mask = 0xFF;
        inst.instanceShaderBindingTableRecordOffset = 0;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = merged_static_blas_device_address_;
        static_brush_instances_.push_back(inst);
    } else {
        // Legacy path: one TLAS instance per brush, all pointing at the
        // shared cube BLAS. customIndex matches the brush index so the
        // shader's `materials[customIndex]` keeps working.
        static_brush_instances_.reserve(world_.brushes.size());
        uint32_t i = 0;
        for (const auto& b : world_.brushes) {
            glm::mat4 m = glm::translate(glm::mat4(1.0f), b.center) *
                          glm::scale(glm::mat4(1.0f), b.size);
            VkAccelerationStructureInstanceKHR inst{};
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 4; ++col) {
                    inst.transform.matrix[row][col] = m[col][row];
                }
            }
            inst.instanceCustomIndex = i;
            inst.mask = 0xFF;
            inst.instanceShaderBindingTableRecordOffset = 0;
            inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            inst.accelerationStructureReference = blas_device_address_;
            static_brush_instances_.push_back(inst);
            ++i;
        }
    }

    // Per-brush material table — populated identically for both paths so
    // the materials[brush_idx] layout is consistent.
    for (const auto& b : world_.brushes) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), b.center) *
                      glm::scale(glm::mat4(1.0f), b.size);
        static_brush_worlds_.push_back(m);
        glm::vec4 base = tex_on ? b.color : b.fallback_color;
        glm::vec4 tex = tex_on
            ? glm::vec4(static_cast<float>(b.tex_albedo),
                        static_cast<float>(b.tex_normal),
                        b.uv_scale, 0.0f)
            : kNoTex;
        static_brush_materials_.push_back(
            glm::vec4(glm::vec3(base), b.full_emissive ? 1.0f : 0.0f));
        static_brush_materials_.push_back(glm::vec4(b.emissive, 0.0f));
        static_brush_materials_.push_back(tex);
    }
    // Terrain instance + material — appended at slot M (one entry per
    // call to bake_static_brushes). cube.frag's GI hit recovers the
    // terrain material via materials[customIndex] just like dynamic
    // instances. customIndex == M (= world_.brushes.size()).
    if (tlas_includes_terrain_blas()) {
        VkAccelerationStructureInstanceKHR tinst{};
        tinst.transform.matrix[0][0] = 1.0f;
        tinst.transform.matrix[1][1] = 1.0f;
        tinst.transform.matrix[2][2] = 1.0f;
        tinst.instanceCustomIndex = static_cast<uint32_t>(world_.brushes.size());
        // Mask convention extended for the terrain receiver case:
        //   bit 0 = "shadow caster, ray-mask 0x01 sees it" (legacy)
        //   bit 1 = "non-terrain shadow caster" — terrain receivers
        //           use ray mask 0x02 to fire RT shadow rays that
        //           skip the terrain BLAS (so the BLAS-vs-LOD-raster
        //           mismatch can't false-hit per triangle), but still
        //           hit castle / dyn-props for box-shadow-on-ground.
        // Terrain BLAS keeps bit 0 (non-terrain receivers still see it
        // for mountain-shadow-on-castle) but clears bit 1.
        // bit 2 (0x04) = "GI occluder" — terrain must bounce GI (the green
        // ground bounce), so it's set here. Dynamic crates clear bit 2 so
        // moving crates inject no GI; the GI ray uses cull-mask 0x04.
        // bit 3 (0x08) = "seen by the deferred reflection rays" (they used 0x01 before the far
        // mask: the terrain keeps being seen by them). See kRtMaskGiRefl in rebuild_tlas.
        tinst.mask = 0x0D;
        tinst.instanceShaderBindingTableRecordOffset = 0;
        tinst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        tinst.accelerationStructureReference = terrain_blas_device_address_;
        static_brush_instances_.push_back(tinst);
        // Material table slot for terrain.
        static_brush_materials_.push_back(glm::vec4(terrain_color_, 0.0f));
        static_brush_materials_.push_back(glm::vec4(0.0f));
        static_brush_materials_.push_back(kNoTex);
        static_brush_worlds_.push_back(glm::mat4(1.0f));
    }
    static_brush_tex_on_ = tex_on;
    static_brush_dirty_ = false;
    terrain_in_tlas_baked_ = tlas_includes_terrain_blas();
}

// The traced trees and rocks, each in a slot it keeps (engine/veg_rt_slots.h); veg_rt_list_ is its list.
static vegrt::Slots g_veg_rt_slots;
static uint32_t g_veg_rt_picks = 0, g_veg_rt_picks_same = 0, g_veg_rt_moved = 0;      // (VIBE_LOG_TLAS: picks, picks that changed no slot, trees that came or left)

void VulkanEngine::rebuild_tlas(VkCommandBuffer cmd) {
    if (!rt_initialized_) return;
    thread_prio::Watch off_cpu("tlas");
    // The soldiers near the camera: skinned and rebuilt every frame (body_rt.cpp).
    { CPU_SCOPE("+tlas-body"); record_body_rt(cmd); }

    // Skip the entire build when nothing in the dynamic set moved since
    // last frame. Static brushes are baked + memcpyed once per change;
    // dynamic instances are the only thing the per-frame TLAS rebuild
    // exists to track. Hash the (translation, projectile pose) state and
    // compare. On a static scene (no dyn motion, no projectiles) this
    // skips the AS-build + scratch + cross-queue semaphore signal path
    // entirely — frees the compute queue most frames.
    auto mix64 = [](uint64_t h, uint64_t v) {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    };
    auto hash_f = [](float f) {
        uint32_t u; std::memcpy(&u, &f, 4); return uint64_t(u);
    };
    uint64_t sig = 0xcbf29ce484222325ULL;
    sig = mix64(sig, dyn_props_.size());
    sig = mix64(sig, gpu_async_as_done());      // (a mesh part left out while its BLAS was being built comes in when it is: mesh.h)
    sig = mix64(sig, body_rt_list_.size());
    if (!body_rt_list_.empty()) sig = mix64(sig, frame_number_);      // a pose is new every frame
    sig = mix64(sig, projectiles_.size());
    sig = mix64(sig, static_brush_dirty_ ? 1u : 0u);
    // (a site's parts came, went, or the engine entered / left its chart: sites.cpp. Its old
    // parts are only freed some frames after the structure was built without them.)
    sig = mix64(sig, uint64_t(site_gen_) * 2u + (site_here() ? 1u : 0u));
    sig = mix64(sig, uint64_t(hw_gen_) + 0x9E37u);
    // Which mesh parts there are and which structure each has (2026-12-10): a part given back - a place package
    // out of reach after a travel, a level that went idle - must leave the TLAS before its 12 frames are over
    // and its BLAS is freed. Not every give-back moved a counter above, and then the structure built before
    // kept referring to freed BLAS (the validation layer's pInfos-12281 after a travel). (~20 k parts: ~30 us.)
    {
        CPU_SCOPE("+tlas-parts-sig");
        const auto& parts = mesh_parts_now();
        uint64_t ph = parts.size();
        for (const CastleMeshGpu* gp : parts) ph = ph * 0x100000001B3ULL ^ uint64_t(gp->blas_addr);
        sig = mix64(sig, ph);
    }
    sig = mix64(sig, jeep_signature());
    sig = mix64(sig, airfield_jet_signature());      // (the aircraft near the eye, as mesh parts: they move every frame - airfield.cpp)
    sig = mix64(sig, rt_.textures_enabled ? 1u : 0u);
    sig = mix64(sig, rt_.use_merged_static_blas ? 1u : 0u);
    for (size_t i = 0; i < dyn_render_cache_.size(); ++i) {
        const DynRender& dr = dyn_render_cache_[i];
        if (!dr.valid) continue;
        sig = mix64(sig, hash_f(dr.world[3].x));
        sig = mix64(sig, hash_f(dr.world[3].y));
        sig = mix64(sig, hash_f(dr.world[3].z));
        sig = mix64(sig, hash_f(dr.world[0].x));   // rotation hint
        sig = mix64(sig, hash_f(dr.world[2].z));
    }
    for (const auto& p : projectiles_) {
        glm::mat4 w;
        if (!physics_->get_body_world_matrix_h(p.jolt_handle, w)) continue;
        sig = mix64(sig, hash_f(w[3].x));
        sig = mix64(sig, hash_f(w[3].y));
        sig = mix64(sig, hash_f(w[3].z));
    }
    // Nearby vegetation / rocks enter the TLAS: re-pick when the camera has
    // moved 12 m from where the set was last picked (the set changes, the
    // rest is static). Distance, not grid cells: walking back and forth
    // across a cell border re-picked (34k-instance scan + full TLAS build)
    // on every crossing.
    {
        glm::vec3 eye = player_.eye_position();
        const float mdx = eye.x - veg_rt_pick_x_, mdz = eye.z - veg_rt_pick_z_;
        if (mdx * mdx + mdz * mdz > 12.0f * 12.0f || !veg_rt_valid_) {
            veg_rt_pick_x_ = eye.x; veg_rt_pick_z_ = eye.z; veg_rt_valid_ = true;
            ++veg_rt_cell_x_;   // now a re-pick counter (feeds the signature below)
            CPU_SCOPE("+tlas-vegpick");
            // EVERY TREE KEEPS ITS SLOT (2026-12-10, engine/veg_rt_slots.h): the pick used to replace the whole list
            // and force a full build - also when a wood cell far away changed and the set was the same. Now only
            // the trees that came or left change a slot, and those make the build a full one (ref_hash below: a
            // refit would stretch the old tree of boxes over a tree somewhere else).
            static const bool old_pick = std::getenv("VIBE_VEG_RT_OLD_PICK") != nullptr;      // VIBE_VEG_RT_OLD_PICK=1: every pick of the traced trees is a new list and a full build, as before 2026-12-10 (to compare)
            static std::vector<uint32_t> want;
            collect_veg_rt_instances(eye, 7000, want);
            if (old_pick) { g_veg_rt_slots.clear(); prev_tlas_n_ = UINT32_MAX; }
            const auto ch = g_veg_rt_slots.merge(want, [&](uint32_t i) {
                const VegInstance& I = veg_inst_cpu_[i];
                uint32_t b[4]; std::memcpy(b, &I.pos_scale, 16);
                return (((uint64_t(b[0]) << 32) | b[2]) ^ (uint64_t(b[3]) * 0x9E3779B97F4A7C15ULL) ^ (uint64_t(b[1]) << 17) ^ uint64_t(I.rot_arch_phase.y + 0.5f)) | 1ULL;
            }, 7000u, veg_count_, old_pick ? 62u : vegrt::kEnterShrink);
            veg_rt_list_ = g_veg_rt_slots.list;
            ++g_veg_rt_picks;
            if (ch.entered + ch.left == 0) ++g_veg_rt_picks_same;
            g_veg_rt_moved += ch.entered + ch.left;
        }
        sig = mix64(sig, uint64_t(uint32_t(veg_rt_cell_x_)) * 73856093ull);
    }
    for (const auto& v : aa_) { sig = mix64(sig, hash_f(v.turret_yaw)); sig = mix64(sig, hash_f(v.gun_pitch)); sig = mix64(sig, uint64_t(v.rails) + 1u); }
    sig = mix64(sig, wdoor_signature());      // (the world's doors near the eye: which, and how far open - doors.cpp)
    for (const auto& d : doors_) sig = mix64(sig, hash_f(d.angle));   // swinging doors move BLAS instances
    if (rocket_.stage != 0) { sig = mix64(sig, hash_f(float(rocket_.pos.y))); sig = mix64(sig, hash_f(float(rocket_.pos.x))); sig = mix64(sig, uint64_t(rocket_.stage)); }
    if (tlas_first_build_done_ && sig == prev_dyn_signature_) {
        return;   // tlas_ contents still valid — skip build + signal
    }
    prev_dyn_signature_ = sig;
    tlas_first_build_done_ = true;

    // Inter-submission AS-build hazard fence. Two TLAS builds across
    // consecutive frames write to the same `tlas_` buffer; submission order
    // on a single queue does NOT imply memory ordering for AS builds. Without
    // this barrier, the sync validator reports WAW hazards and NVIDIA can
    // (and does, ~40% of autodemo runs) eventually surface this as
    // VK_ERROR_DEVICE_LOST. The barrier waits for any prior AS-build write to
    // drain before the next AS-build starts, scoped to the AS-build stage so
    // it doesn't penalize anything else.
    {
        VkMemoryBarrier2 mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    const bool tex_on = rt_.textures_enabled;
    // Detect a flipped use_merged_static_blas toggle: the cached static
    // instances were emitted under the OLD value, so re-bake to match.
    const bool merged_active = !static_brush_instances_.empty() &&
        static_brush_instances_.front().instanceCustomIndex == kStaticBlasInstSentinel;
    const bool merged_wanted = rt_.use_merged_static_blas &&
                               merged_static_blas_device_address_ != 0 &&
                               !world_.brushes.empty();
    const bool terrain_in_tlas_now = tlas_includes_terrain_blas();
    if (static_brush_dirty_ || static_brush_tex_on_ != tex_on ||
        merged_active != merged_wanted ||
        terrain_in_tlas_baked_ != terrain_in_tlas_now) {
        CPU_SCOPE("+tlas-bake");
        bake_static_brushes();
        // Force a full TLAS rebuild (not UPDATE) on the next frame because
        // the instance count just changed.
        prev_tlas_n_ = UINT32_MAX;
        static_brush_uploaded_ = false;
    }

    const uint32_t inst_slot = uint32_t(frame_number_ % kFrameOverlap);
    auto* dst = static_cast<VkAccelerationStructureInstanceKHR*>(instances_mapped_[inst_slot]);
    // Materials / prev transforms are read by the in-flight frame's
    // shaders, so they go through the frame upload ring (static block only
    // when it changed, dynamic block every build) - see frame_upload.cpp.
    tlas_dyn_mats_.clear();
    tlas_dyn_prevs_.clear();

    // Materials/prev_transforms layout:
    //   slots [0..M-1]   per-brush data for the castle (always populated)
    //   slot M           terrain (only if terrain BLAS exists)
    //   slots [M+T..]    dynamic instances (write_instance fills these)
    const uint32_t M = static_cast<uint32_t>(world_.brushes.size());
    const uint32_t T = tlas_includes_terrain_blas() ? 1u : 0u;
    const uint32_t static_mats = M + T;
    // Static brush materials + worlds change rarely (texture toggle,
    // merged-vs-per-brush swap, brush count change). Gate the ~200 KB
    // upload on the dirty flag.
    if (!static_brush_uploaded_) {
        if (static_mats > 0) {
            upload(materials_buffer_, 0, static_brush_materials_.data(),
                   sizeof(glm::vec4) * 3 * static_mats, materials_mapped_);
            upload(prev_transforms_buffer_, 0, static_brush_worlds_.data(),
                   sizeof(glm::mat4) * static_mats, prev_transforms_mapped_);
        }
        static_brush_uploaded_ = true;
    }
    // TLAS instance block: 1 entry (merged) or M entries (legacy) +
    // optionally 1 terrain entry. memcpy the prebuilt instances directly.
    const uint32_t static_n = static_cast<uint32_t>(
        std::min<size_t>(static_brush_instances_.size(), tlas_max_instances_));
    if (static_n > 0) {
        std::memcpy(dst, static_brush_instances_.data(),
                    sizeof(VkAccelerationStructureInstanceKHR) * static_n);
    }
    uint32_t n = static_n;
    // WHICH STRUCTURE IN WHICH SLOT (2026-12-10): a refit (UPDATE) keeps the tree of the last full build and only
    // refreshes its boxes, so it is only good while every slot holds the same BLAS as then. Every structure
    // reference written below goes into this hash; a refit needs it unchanged (can_update, at the end).
    // Without it, a TLAS full to its cap had the same instance COUNT every frame, so it was refitted 29 frames
    // in 30 while the picked mesh parts came in another order (nth_element by size over distance, with cars
    // and the aircraft moving): each slot's box swung across the world, and the lighting passes went from
    // 1-2 ms to 9-12 ms each (the shopping centre's food court).
    uint64_t ref_hash = 0xcbf29ce484222325ULL;
    for (uint32_t i = 0; i < static_n; ++i) ref_hash = ref_hash * 0x100000001B3ULL ^ uint64_t(static_brush_instances_[i].accelerationStructureReference);
    // Dynamic customIndex starts past the static-mat block (brushes+terrain).
    uint32_t mat_idx = static_mats;

    auto write_instance = [&](const glm::mat4& m, const glm::mat4& prev_m,
                              const glm::vec4& color,
                              const glm::vec3& emissive, bool full_emissive,
                              VkDeviceAddress blas_ref,
                              const glm::vec4& tex_params,
                              uint32_t mask = 0x3F, uint32_t sbt_off = 0) {      // (no 0x40 by default: what is written through here moves - the mesh parts pass their own)
        if (n >= tlas_max_instances_) return;
        VkAccelerationStructureInstanceKHR inst{};
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 4; ++col) {
                inst.transform.matrix[row][col] = m[col][row];
            }
        }
        // customIndex is the materials buffer slot, NOT the TLAS slot. The
        // shader reads materials[customIndex] for dynamic hits. The merged
        // static BLAS uses kStaticBlasInstSentinel and is handled separately.
        inst.instanceCustomIndex = mat_idx;
        // Mask convention:
        //   bit 0 = "shadow caster / AO occluder"
        //   bit 1 = "visible to GI / reflection"
        //   bit 7 = "castle masonry" (static blocks + castle meshes only): the
        //           wall relief asks it whether a point lies inside stone
        // Shadow + AO rays use cull-mask 0x01 (excludes anything without
        // bit 0 set — sparks + bullets are mask 0xFE so they're skipped);
        // GI + reflection rays use 0xFF and see everything.
        // (2026-11-30: no longer so - the masks by ray type are listed at kRtMaskGiRefl below.)
        inst.mask = mask;
        // (no hit shaders are used - ray queries only - so the record offset is free as a tag: 1 = a person's
        //  traced copy, which the lighting's rays look through near their start: deferred_lighting.frag g_rq_body)
        inst.instanceShaderBindingTableRecordOffset = sbt_off;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = blas_ref;
        dst[n] = inst;

        // (a person's traced copy - sbt_off 1 - is built into another frame slot's structure every frame (body_rt.cpp:
        //  body_rt_[frame % kFrameOverlap]): its address alternates, and hashed as it is the references "changed" every
        //  frame - with one body near, the whole TLAS was BUILT every frame instead of refitted 29 in 30. A refit may
        //  point an instance at another structure; the slot counts as the same.)
        ref_hash = ref_hash * 0x100000001B3ULL ^ (sbt_off == 1u ? 0xB0D1ULL : uint64_t(blas_ref));
        tlas_dyn_mats_.push_back(glm::vec4(glm::vec3(color), full_emissive ? 1.0f : 0.0f));
        tlas_dyn_mats_.push_back(glm::vec4(emissive, 0.0f));
        tlas_dyn_mats_.push_back(tex_params);
        tlas_dyn_prevs_.push_back(prev_m);
        ++n;
        ++mat_idx;
    };

    constexpr glm::vec4 kNoTex(-1.0f, -1.0f, 1.0f, 0.0f);

    // Far TLAS masking, the mild form. The masks by ray type:
    //   0x01 sun shadow / AO for non-terrain receivers (and the terrain BLAS)
    //   0x02 the terrain's sun shadow / AO (no terrain BLAS)
    //   0x04 deferred GI bounce (deferred_lighting.frag) - static geometry only
    //   0x08 deferred reflections (deferred_lighting.frag; they used 0x01 before)
    //   0x10 the raymarched terrain's GI bounce and the water's reflection
    //        (terrain_raymarch.frag closest_hit_material_no_terrain; they used 0x02 before)
    //   0x80 castle masonry (wall relief); the sky probe uses 0xF2 (no terrain)
    //   0x40 (2026-12-01) what stands still: the ground's cached sun visibility (ground_sun.cpp) traces
    //        its rays against it - brushes, trees and rocks, mesh parts that do not move. Taken off
    //        everything that moves (props, doors, the rocket, the aa vehicles, cars, aircraft, the bus,
    //        people, bullets): with that cache on (opt-in, VIBE_GROUND_SUN_CACHE=1) their shadows on far
    //        ground come from the contact shadow. No other ray asks for 0x40 alone; the sky probe (0xF2)
    //        sees the same instances as before (what lost 0x40 keeps 0x02, bullets keep 0x20).
    // An instance beyond kFarMaskD from the eye whose box diagonal is under kFarMaskDiag loses
    // the GI / reflection bits (0x04 | 0x08 | 0x10) and keeps its shadow bits: Vibe's far sun
    // shadows are rays, so it still casts; only bounce light and reflections stop seeing it.
    // ON (2026-11-30, the owner: "make sure it's all active"; measured at the service station,
    // ~2100 of ~6000 instances masked, the lighting pass was within run-to-run noise - fewer
    // instances for the bounce and reflection rays to walk). VIBE_NO_RT_FAR_MASK=1: off.
    static const bool kFarMaskOn = std::getenv("VIBE_NO_RT_FAR_MASK") == nullptr;
    constexpr float kFarMaskD = 150.0f, kFarMaskDiag = 2.0f;
    constexpr uint32_t kRtMaskGiRefl = 0x04u | 0x08u | 0x10u;
    const glm::vec3 mask_eye = player_.eye_position();
    uint32_t n_far_masked = 0;
    auto far_mask = [&](uint32_t mask, const glm::vec3& mn, const glm::vec3& mx) -> uint32_t {
        if (!kFarMaskOn) return mask;
        if (glm::length(mx - mn) >= kFarMaskDiag) return mask;
        const glm::vec3 q = glm::clamp(mask_eye, mn, mx);
        if (glm::dot(q - mask_eye, q - mask_eye) <= kFarMaskD * kFarMaskD) return mask;
        ++n_far_masked;
        return mask & ~kRtMaskGiRefl;
    };

    // Vegetation / rocks near the camera (per-archetype LOD1 BLAS) - the
    // first dynamic block, so their material slots [static_mats,
    // static_mats + veg) are stable. The ~7000 instances only change when
    // the set is re-picked (12 m camera cell, blasts) or textures toggle:
    // their TLAS records are cached and their materials uploaded once per
    // change instead of every build (~0.8 MB of upload + 7000 matrix builds).
    {
        // (the seasons change the leaves' colour in reflections and bounce light, and in
        // winter the leaf trees are bare: re-made when the season state moves a step)
        const int season_sig = int(season_w_[0] * 12.0f) + 16 * int(season_w_[2] * 12.0f) + 256 * int(season_w_[3] * 12.0f);
        // (THE BUDGET: the mesh parts - buildings, the airfield, the rock formations, the aircraft near
        //  the eye - are kept room for before the trees and rocks take theirs: up to half the structure,
        //  then 1024 for crates, projectiles and the rest. 2026-11-27: before, the trees took all but
        //  1024 and most mesh parts were left out. Read again when the parts' count moves by 64.)
        static uint32_t mesh_reserve = 0;
        {
            const uint32_t want = std::min<uint32_t>(uint32_t(mesh_parts_now().size()), tlas_max_instances_ / 2u);
            if (want > mesh_reserve + 64u || want + 64u < mesh_reserve) mesh_reserve = want;
        }
        static uint32_t veg_cap_used = 0;
        static uint32_t veg_far_masked_n = 0;      // (the cached trees and rocks taken out of the GI / reflection masks)
        const uint32_t veg_cap_now = tlas_max_instances_ > static_n + 1024u + mesh_reserve ? tlas_max_instances_ - static_n - 1024u - mesh_reserve : 0u;
        // A RECORD PER SLOT, MADE AGAIN ONLY WHEN ITS SLOT CHANGED (2026-12-10): veg_rt_list_ is the slots' list
        // (engine/veg_rt_slots.h) - a slot's number is its place in the structure and its material slot. All of
        // them are made again when what they are made from changes (the material base, textures, the season, the
        // room, the trees' structures); otherwise only the slots whose tree or shape changed, and the far mask
        // of the others is read again after a pick. An empty slot is an instance no ray sees (mask 0).
        static std::vector<uint64_t> who_cache;           // (what stood in each slot when its record was made)
        static std::vector<glm::vec4> vmats;              // (3 a slot)
        static std::vector<glm::mat4> vprevs;
        static std::vector<float> vradius;                // (a slot's radius, for the far mask)
        static uint64_t veg_refs = 0;                     // (the slots' part of ref_hash)
        static uint64_t blas_sig_used = 0;
        static uint32_t picks_used = 0;
        uint64_t blas_sig = veg_blas_.size();
        VkDeviceAddress any_blas = 0;
        for (const VegBlas& b : veg_blas_) { blas_sig = blas_sig * 0x100000001B3ULL ^ uint64_t(b.addr); if (!any_blas) any_blas = b.addr; }
        const bool veg_all = veg_tlas_cache_base_ != static_mats || veg_tlas_cache_tex_ != tex_on || veg_tlas_cache_season_ != season_sig ||
                             veg_cap_used != veg_cap_now || blas_sig_used != blas_sig;
        if (veg_all || picks_used != g_veg_rt_picks || veg_tlas_cache_list_ != veg_rt_list_ || who_cache != g_veg_rt_slots.who) {
            CPU_SCOPE("+tlas-veg");
            veg_cap_used = veg_cap_now;
            veg_tlas_cache_season_ = season_sig;
            veg_tlas_cache_base_ = static_mats;
            veg_tlas_cache_tex_ = tex_on;
            blas_sig_used = blas_sig;
            picks_used = g_veg_rt_picks;
            // Leave room for the mesh parts (above), jets, crates, projectiles and particles.
            const size_t ns = std::min<size_t>(veg_rt_list_.size(), veg_cap_now);
            const size_t ns_was = veg_all ? 0 : std::min(ns, veg_tlas_inst_.size());
            veg_tlas_inst_.resize(ns);
            vmats.resize(3 * ns);
            vprevs.resize(ns);
            vradius.resize(ns);
            veg_tlas_cache_list_.resize(veg_rt_list_.size(), vegrt::kNone);
            who_cache.resize(veg_rt_list_.size(), 0);
            for (size_t slot = 0; slot < ns; ++slot) {
                VkAccelerationStructureInstanceKHR& inst_out = veg_tlas_inst_[slot];
                const uint32_t ve = veg_rt_list_[slot];
                if (slot < ns_was && veg_tlas_cache_list_[slot] == ve && who_cache[slot] == g_veg_rt_slots.who[slot]) {
                    // (unchanged: only the far mask, which goes by the eye's distance)
                    if (ve != vegrt::kNone && inst_out.mask != 0u) {
                        const glm::vec3 p(inst_out.transform.matrix[0][3], inst_out.transform.matrix[1][3], inst_out.transform.matrix[2][3]);
                        const float r = vradius[slot];
                        const bool far_one = kFarMaskOn && 2.0f * r < kFarMaskDiag && glm::distance(mask_eye, p) - r > kFarMaskD;
                        inst_out.mask = far_one ? (0x7Fu & ~kRtMaskGiRefl) : 0x7Fu;
                    }
                    continue;
                }
                veg_tlas_cache_list_[slot] = ve;
                who_cache[slot] = g_veg_rt_slots.who[slot];
                // (empty, or no structure for it: an instance no ray sees. It keeps the structure it had - or any -
                //  so that it stays a live instance: a refit may not turn an instance on or off.)
                auto hole = [&] {
                    if (slot >= ns_was || !inst_out.accelerationStructureReference) {
                        inst_out = {};
                        inst_out.transform.matrix[0][0] = inst_out.transform.matrix[1][1] = inst_out.transform.matrix[2][2] = 1.0f;
                        inst_out.accelerationStructureReference = any_blas;
                        vprevs[slot] = glm::mat4(1.0f);
                    }
                    inst_out.instanceCustomIndex = static_mats + uint32_t(slot);
                    inst_out.mask = 0;
                    vmats[3 * slot] = vmats[3 * slot + 1] = vmats[3 * slot + 2] = glm::vec4(0.0f);
                    vradius[slot] = 0.0f;
                };
                if (ve == vegrt::kNone) { hole(); continue; }
                const uint32_t vi = ve & 0x00FFFFFFu, lvl = ve >> 30;
                const float rim_k = 1.0f - float((ve >> 24) & 63u) / 63.0f;      // (a tree at the rim of the traced set: its shape shrinks away - vegetation.cpp collect_veg_rt_instances)
                const VegInstance& I = veg_inst_cpu_[vi];
                int a = int(I.rot_arch_phase.y + 0.5f);
                const size_t bq = size_t(a) * kVegRtLevels + lvl;
                if (a < 0 || bq >= veg_blas_.size() || !veg_blas_[bq].addr) { hole(); continue; }
                float s = I.pos_scale.w * rim_k, ysq = I.rot_arch_phase.w > 0.0f ? I.rot_arch_phase.w : 1.0f;
                glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(I.pos_scale)) *
                              glm::rotate(glm::mat4(1.0f), -I.rot_arch_phase.x, glm::vec3(0, 1, 0)) *
                              // (a rock tilted by its region's bedding: .z - world_props.cpp, veg.vert)
                              (veg_arch_[size_t(a)].species == 3 && I.rot_arch_phase.z != 0.0f ? glm::rotate(glm::mat4(1.0f), I.rot_arch_phase.z, glm::vec3(1, 0, 0)) : glm::mat4(1.0f)) *
                              glm::scale(glm::mat4(1.0f), glm::vec3(s, s * ysq, s));
                int sp = veg_arch_[size_t(a)].species;
                glm::vec4 col = sp == 3 ? glm::vec4(0.40f, 0.38f, 0.35f, 1.0f)
                              : sp == 0 ? glm::vec4(0.08f, 0.17f, 0.08f, 1.0f)
                                        : glm::vec4(0.15f, 0.27f, 0.07f, 1.0f);
                if ((sp == 1 || sp == 2) && I.rot_arch_phase.z > -0.5f) {      // (not the garden plants: evergreen - garden_world.cpp)
                    // The same colours as the leaves themselves (scene_ubo.glsl season_leaf, veg.vert's per-tree number).
                    const float spw = season_w_[0], auw = season_w_[2];
                    const float hs = std::sin(I.pos_scale.x * 12.9898f + I.pos_scale.z * 78.233f) * 43758.5453f;
                    const float h1 = hs - std::floor(hs);
                    const float h2x = h1 * 7.13f + 0.37f, h2 = h2x - std::floor(h2x);
                    glm::vec3 c(col);
                    const float lum = glm::dot(c, glm::vec3(0.3f, 0.5f, 0.2f));
                    c = glm::mix(c, lum * glm::vec3(1.05f, 1.42f, 0.62f), spw * 0.55f);
                    const glm::vec3 tone = h1 < 0.40f ? glm::vec3(2.05f, 1.45f, 0.32f)
                                         : (h1 < 0.75f ? glm::vec3(2.15f, 0.98f, 0.26f) : glm::vec3(1.75f, 0.55f, 0.24f));
                    c = glm::mix(c, lum * tone, glm::smoothstep(h2 * 0.55f, h2 * 0.55f + 0.45f, auw) * 0.85f);
                    if (sp == 1) c = glm::mix(c, glm::vec3(0.16f, 0.12f, 0.09f), season_w_[3]);      // bare: bark
                    col = glm::vec4(c, col.a);
                }
                glm::vec4 tex = (tex_on && sp == 3) ? glm::vec4(7.0f, 7.0f, 0.22f, 0.0f) : kNoTex;
                VkAccelerationStructureInstanceKHR inst{};
                for (int row = 0; row < 3; ++row)
                    for (int col4 = 0; col4 < 4; ++col4) inst.transform.matrix[row][col4] = m[col4][row];
                inst.instanceCustomIndex = static_mats + uint32_t(slot);
                inst.mask = 0x7F;
                {   // far small bush / rock: out of the GI and reflection masks (above; picked again every 12 m)
                    const float r = veg_arch_[size_t(a)].radius * s * std::max(ysq, 1.0f);
                    const float dv = glm::distance(mask_eye, glm::vec3(I.pos_scale)) - r;
                    if (kFarMaskOn && 2.0f * r < kFarMaskDiag && dv > kFarMaskD) inst.mask &= ~kRtMaskGiRefl;
                    vradius[slot] = r;
                }
                inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
                inst.accelerationStructureReference = veg_blas_[bq].addr;
                {   // foliage-atlas cell + 1 for the alpha-tested leaf cards (ray queries read it back)
                    const size_t ri = size_t(a) * size_t(kVegDrawLods) + size_t(veglod::bucket_of_level(int(lvl)));
                    if (ri < veg_lod_ranges_.size() && veg_lod_ranges_[ri].card_start != 0xFFFFFFFFu)
                        inst.instanceShaderBindingTableRecordOffset = uint32_t(veg_lod_ranges_[ri].card_cell) + 1u;
                    // Winter: a leaf tree casts the shadow of its branches only.
                    if (sp == 1 && season_w_[3] > 0.5f && inst.instanceShaderBindingTableRecordOffset != 0u)
                        inst.instanceShaderBindingTableRecordOffset = 100u;
                }
                inst_out = inst;
                vmats[3 * slot] = col;
                vmats[3 * slot + 1] = glm::vec4(0.0f);
                vmats[3 * slot + 2] = tex;
                vprevs[slot] = m;
            }
            for (size_t slot = ns; slot < veg_rt_list_.size(); ++slot) { veg_tlas_cache_list_[slot] = veg_rt_list_[slot]; who_cache[slot] = g_veg_rt_slots.who[slot]; }      // (no room for these: not asked again every frame)
            // (which tree in which slot: a slot that got another tree makes the next build a full one - ref_hash)
            veg_refs = 0xcbf29ce484222325ULL;
            veg_far_masked_n = 0;
            for (size_t slot = 0; slot < ns; ++slot) {
                veg_refs = veg_refs * 0x100000001B3ULL ^ (uint64_t(veg_tlas_inst_[slot].accelerationStructureReference) + who_cache[slot] * 0x9E3779B97F4A7C15ULL);
                if (veg_tlas_inst_[slot].mask != 0u && (veg_tlas_inst_[slot].mask & kRtMaskGiRefl) == 0u) ++veg_far_masked_n;
            }
            if (!veg_tlas_inst_.empty()) {
                upload(materials_buffer_, sizeof(glm::vec4) * 3 * static_mats, vmats.data(),
                       sizeof(glm::vec4) * vmats.size(), materials_mapped_);
                upload(prev_transforms_buffer_, sizeof(glm::mat4) * static_mats, vprevs.data(),
                       sizeof(glm::mat4) * vprevs.size(), prev_transforms_mapped_);
            }
        }
        const uint32_t nv = uint32_t(veg_tlas_inst_.size());
        n_far_masked += veg_far_masked_n;
        if (nv > 0) std::memcpy(dst + n, veg_tlas_inst_.data(), sizeof(VkAccelerationStructureInstanceKHR) * nv);
        ref_hash = ref_hash * 0x100000001B3ULL ^ veg_refs;
        n += nv;
        mat_idx += nv;
    }
    const uint32_t n_after_veg = n;          // (VIBE_CHECK_TLAS: the blocks it names)
    const uint32_t dyn_mat_base = mat_idx;   // first per-build dynamic material slot

    // Angular-size TLAS culling (Khronos hybrid-RT best practice; Wolfenstein
    // uses the same heuristic). A dyn-prop whose AABB subtends less than this
    // angle from the camera is small enough that its shadow / GI contribution
    // is sub-pixel; skipping it from the TLAS saves traversal cost and BLAS-
    // instance overhead. Threshold в‰€ 0.5° = ~tan(0.5°) в‰€ 0.0087 rad.
    constexpr float kMinAngularSize = 0.0087f;
    const glm::vec3 cam_pos = player_.eye_position();
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        const DynRender& dr = i < dyn_render_cache_.size() ? dyn_render_cache_[i]
                                                            : DynRender{};
        if (!dr.valid) continue;
        glm::vec3 prop_pos = glm::vec3(dr.world[3]);
        float dist = glm::distance(prop_pos, cam_pos);
        float radius = 0.5f * glm::length(dyn_props_[i].full_size);
        if (dist > radius * 2.0f &&
            (radius / std::max(dist, 0.001f)) < kMinAngularSize) {
            continue;
        }
        // dr.model / dr.prev_model: world * scale(full_size) baked once
        // per frame in rebuild_dyn_render_cache (was per-draw glm::scale
        // + 2 mat4 muls here).
        glm::vec4 tex = tex_on
            ? glm::vec4(static_cast<float>(dyn_props_[i].tex_albedo),
                        static_cast<float>(dyn_props_[i].tex_normal),
                        dyn_props_[i].uv_scale, 1.0f)
            : kNoTex;
        glm::vec4 dyn_base = tex_on
            ? dyn_props_[i].color
            : dyn_props_[i].fallback_color;
        // Mask 0x3B (no 0x40: it moves - see the mask list above).
        // Mask 0xFB: full visibility EXCEPT bit 2 (GI occluder). A moving
        // crate keeps its direct sun shadow + AO (bit 0) and shows in
        // reflections (mask 0xFF rays), but injects NO indirect light, so
        // it can't smear GI across the castle floor as it moves.
        write_instance(dr.model, dr.prev_model, dyn_base, glm::vec3(0.0f),
                       false, blas_device_address_, tex, 0x3Bu);
    }
    // Castle gate panels as TLAS instances so RT shadow + GI rays see
    // them. Same cube BLAS the dyn-props use; per-panel hinge-rotated
    // model matrix. mask 0xFF — visible to shadows AND GI/reflection
    // (matches the static castle brushes, which the doors functionally
    // extend). Materials pass tex_params for the Wood048 albedo so
    // bounce light off the doors tints reflected GI correctly.
    for (const auto& d : doors_) {
        const glm::mat4 model =
            glm::translate(glm::mat4(1.0f), d.hinge_world) *
            glm::rotate(glm::mat4(1.0f), d.angle, glm::vec3(0, 1, 0)) *
            glm::translate(glm::mat4(1.0f), d.closed_offset) *
            glm::scale(glm::mat4(1.0f), d.half_size * 2.0f);
        glm::vec4 door_color(0.55f, 0.33f, 0.16f, 1.0f);
        glm::vec4 door_tex = tex_on
            ? glm::vec4(2.0f, 2.0f, 0.7f, 0.0f)
            : kNoTex;
        write_instance(model, model, door_color, glm::vec3(0.0f),
                       false, blas_device_address_, door_tex, 0x3Fu);
    }

    // The rocket (shadows / reflections while it is near; a far proxy is not in the TLAS).
    if (!rocket_parts_.empty() && rocket_.stage != 3) {
        glm::mat4 rm, rpm; float rsc = 1.0f, rpsc = 1.0f;
        const glm::vec3 reye = current_frame_view_.eye_pos;
        if (glm::length(reye) < 20000.0f && rocket_view(rocket_.pos, rocket_.axis, reye, rm, rsc) && rsc >= 1.0f) {
            if (!rocket_view(rocket_.prev_pos, rocket_.prev_axis, reye, rpm, rpsc) || rpsc < 1.0f) rpm = rm;
            for (const auto& g : rocket_parts_) {
                if (!g.blas_addr || gpu_async_as_pending((uint64_t)g.blas)) continue;
                const glm::vec4 tex = (tex_on && g.tex_albedo >= 0) ? glm::vec4(float(g.tex_albedo), float(g.tex_normal), 1.0f, 0.0f) : kNoTex;
                write_instance(rm, rpm, glm::vec4(tex_on ? g.tint : g.fallback, 1.0f), glm::vec3(0.0f), false, g.blas_addr, tex);
            }
        }
    }
    // Anti-aircraft vehicles (hull, turret, guns; radar too small to matter).
    for (const auto& v : aa_) {
        glm::mat4 m[4], pm[4];
        aa_part_models(v, false, m);
        aa_part_models(v, true, pm);
        for (size_t i = 0; i < aa_parts_.size(); ++i) {
            const auto& g = aa_parts_[i];
            const int p = aa_part_kind_[i];
            if (!g.blas_addr || gpu_async_as_pending((uint64_t)g.blas) || p == 3 || aa_part_vtype_[i] != v.kind) continue;
            glm::vec4 tex = (tex_on && g.tex_albedo >= 0)
                ? glm::vec4(float(g.tex_albedo), float(g.tex_normal), 0.6f, 0.0f) : kNoTex;
            write_instance(m[p], pm[p], glm::vec4(tex_on ? g.tint : g.fallback, 1.0f),
                           glm::vec3(0.0f), false, g.blas_addr, tex);
        }
        if (v.kind == 1) {      // missiles on their rails (shadows / reflections)
            for (int k = 0; k < 4; ++k) {
                if (!(v.rails & (1u << k))) continue;
                const glm::mat4 t = glm::translate(glm::mat4(1.0f), sam_rail_[k]);
                for (const auto& g : sam_missile_parts_)
                    if (g.blas_addr && !gpu_async_as_pending((uint64_t)g.blas))
                        write_instance(m[2] * t, pm[2] * t, glm::vec4(g.tint, 1.0f), glm::vec3(0.0f), false, g.blas_addr, kNoTex);
            }
        }
    }

    // Castle mesh parts (round towers, roofs, gate arch): static, world-
    // space BLAS each, identity transform, full mask like the brushes.
    // GI hits shade them with world triplanar (tex .w = 0); .z = repeat
    // scale for that hit lookup.
    // BY PRIORITY when they do not all fit (2026-11-27): what is left after the trees and the rest,
    // less 256 for what comes after, goes to the parts that look biggest from the camera (bounding
    // radius / distance) - the near ones always get in, the far small ones are left out first. The
    // aircraft near the eye come first in mesh_parts_now and are always kept.
    // PARKED NPC CARS (2026-12-01, the commuters fill the tower's car park: npc/commute.h, jeep.cpp npc_cars_place
    // "the cars that stand"): a hundred cars of some twenty overlapping parts each, side by side, made every ray that
    // crossed the car park walk through two thousand instances - deferred lighting 0.36 -> 2 ms, the ground 0.5 ->
    // 1.2 ms at the car park view. Now a standing car is in the ray-traced set only within kParkedRt of the eye, and
    // then only its body, and only for shadow rays (mask bits 0 and 1); beyond, it is raster only.
    // VIBE_RT_PARKED_ALL=1: every part of them as before (to compare).
    static const bool kParkedAll = std::getenv("VIBE_RT_PARKED_ALL") != nullptr;
    constexpr float kParkedRt = 60.0f;
    static std::vector<uint8_t> parked;               // per jeep_draw_ entry: 0 not a standing car's, 1 its body, 2 another part of it
    parked.assign(jeep_draw_.size(), 0);
    if (!kParkedAll)
        for (const NpcCar& c : npc_cars_) {
            if (!c.still || c.agent < 0) continue;
            const JeepState& J = *c.car;
            const size_t n = J.n_parts();
            for (size_t i = 0; i < n && J.draw_first + i < parked.size(); ++i) parked[J.draw_first + i] = i < J.n_body ? 1 : 2;
        }
    auto parked_of = [&](const CastleMeshGpu* gp) -> uint8_t {
        if (jeep_draw_.empty() || gp < jeep_draw_.data() || gp >= jeep_draw_.data() + jeep_draw_.size()) return 0;
        return parked[size_t(gp - jeep_draw_.data())];
    };
    static std::vector<const CastleMeshGpu*> parts_f;
    parts_f.clear();
    CPU_SCOPE("+tlas-parts");      // (to the end of the function: the mesh parts, objects, the build)
    cpuprof::Lap tp_lap;           // (its steps: +tp-pick which parts, +tp-write their instances, +tp-rest the others and the upload)
    {
        const glm::vec3 eye = player_.eye_position();
        for (const CastleMeshGpu* gp : mesh_parts_now()) {
            const uint8_t pk = parked_of(gp);
            if (pk == 2) continue;
            if (pk == 1 && glm::distance(eye, 0.5f * (gp->bmin + gp->bmax)) > kParkedRt) continue;
            parts_f.push_back(gp);
        }
    }
    const std::vector<const CastleMeshGpu*>& parts_all = parts_f;
    static std::vector<const CastleMeshGpu*> parts_pick;
    parts_pick.clear();
    {
        const uint32_t room = tlas_max_instances_ > n + 256u ? tlas_max_instances_ - n - 256u : 0u;
        size_t cand = 0;
        for (const CastleMeshGpu* gp : parts_all) if (gp->blas_addr && gp->tex_albedo != -3) ++cand;      // (self-lit parts too: the reflections see them - below)
        if (cand <= room) {
            for (const CastleMeshGpu* gp : parts_all) parts_pick.push_back(gp);
        } else {
            static std::vector<std::pair<float, uint32_t>> pr;      // (-size over distance, index in parts_all)
            pr.clear();
            const glm::vec3 eye = player_.eye_position();
            for (size_t i = 0; i < parts_all.size(); ++i) {
                const CastleMeshGpu* gp = parts_all[i];
                if (!gp->blas_addr || gp->tex_albedo == -3) continue;
                const float r = 0.5f * glm::length(gp->bmax - gp->bmin);
                const float d = std::max(glm::distance(eye, glm::clamp(eye, gp->bmin, gp->bmax)), 1.0f);
                pr.push_back({ -(r / d), uint32_t(i) });
            }
            const size_t keep = std::min<size_t>(pr.size(), room);
            std::nth_element(pr.begin(), pr.begin() + ptrdiff_t(keep), pr.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            // The picked ones in the parts list's order, not nth_element's: the same set gives the same slots, so the
            // structure can be refitted (ref_hash above) instead of being built anew because the order moved.
            std::sort(pr.begin(), pr.begin() + ptrdiff_t(keep), [](const auto& a, const auto& b) { return a.second < b.second; });
            for (size_t i = 0; i < keep; ++i) parts_pick.push_back(parts_all[pr[i].second]);
            // Full: say so (every 10 s at most) - the far small parts have no traced shadow or bounce light now.
            static uint64_t warned_frame = 0;
            if (warned_frame == 0 || frame_number_ >= warned_frame + 600u) {
                warned_frame = frame_number_ + 1u;
                log::warnf("[rt] TLAS full: %zu of %zu mesh parts taken (room %u of %u instances; %u trees and rocks) - the far small ones are left out (VIBE_TLAS_MAX=<n> for a bigger structure)",
                           keep, cand, room, tlas_max_instances_, uint32_t(veg_tlas_inst_.size()));
            }
        }
        static const bool lg = std::getenv("VIBE_LOG_TLAS") != nullptr;
        if (lg && frame_number_ % 120 == 0)
            log::infof("[rt] TLAS: %u static, %u trees and rocks, %u up to the mesh parts; mesh parts %zu of %zu taken (room %u) - capacity %u",
                       static_n, uint32_t(veg_tlas_inst_.size()), n, parts_pick.size(), cand, room, tlas_max_instances_);
    }
    const uint32_t n_before_parts = n;       // (VIBE_CHECK_TLAS)
    CPU_LAP(tp_lap, "+tp-pick");
    for (const CastleMeshGpu* gp : parts_pick) {       // (home's, and the site's where the engine is at one)
        const CastleMeshGpu& g = *gp;
        if (!g.blas_addr || gpu_async_as_pending((uint64_t)g.blas)) continue;      // (still being built on the graphics queue: mesh.h)
        // Self-lit parts (stained glass, candle flames, lantern glass) let light
        // through: the sun shines in through the chapel windows.
        if (g.tex_albedo == -3) continue;                 // glass: the sun and the bounce light go through it
        // SELF-LIT PARTS IN THE REFLECTIONS (2026-12-10, "the mall's dark floor barely mirrors the lit shop
        // windows and signs"): a sign, a lamp's lens, a lit window band is an instance of the REFLECTION mask
        // only (0x08) - shadow, AO and bounce rays still pass through it as before - carrying its colour and
        // emissive as the colour pass draws them (mesh_part_consts: by-day dimming, the bar's closing, the
        // pixel fade) and the self-lit flag: deferred_lighting.frag lp_hit_glow shows it unlit, as cube.frag.
        // (Glass, -3, stays out: a reflection ray goes through the shop window to the goods behind it.)
        if (g.emissive.a > 0.5f) {
            glm::vec4 k[4];
            mesh_part_consts(gp, k);
            if (k[1].a > 2.5f) continue;                  // (a pane whose room the shader draws: .r is not a colour)
            const glm::vec4 etex = tex_on ? glm::vec4(float(g.tex_albedo), float(g.tex_normal), g.uv_scale, 0.0f) : kNoTex;
            write_instance(g.xf, g.xf_prev, glm::vec4(glm::vec3(k[0]), 1.0f), glm::vec3(k[1]), true, g.blas_addr, etex,
                           far_mask(0x08u, g.bmin, g.bmax));
            continue;
        }
        glm::vec4 tex = tex_on
            ? glm::vec4(static_cast<float>(g.tex_albedo),
                        static_cast<float>(g.tex_normal),
                        g.triplanar ? g.uv_scale : (g.tex_albedo == 1 ? 0.12f : 0.55f), 0.0f)
            : kNoTex;
        glm::vec3 hit_col = tex_on ? g.tint : g.fallback;
        // (white sandstone - rock_sandstone.cpp, normal index -11: its colour is the bake's key, which the
        //  hit shading does not read; the rock scan's mean in slot 7 made its bounce light and reflections
        //  dark grey. Its own mean colour instead (rock_form.glsl rf_sand_key), no texture.)
        //  (-12: a cliff wall / scree in the sandstone country - rock_cliffs.cpp - the same; the mean is
        //  sandstone_region.glsl kSandMeanColour)
        if (g.tex_normal == -11 || g.tex_normal == -12) { hit_col = glm::vec3(0.80f, 0.66f, 0.50f) * g.tint; tex.x = -1.0f; }
        write_instance(g.xf, g.xf_prev, glm::vec4(hit_col, 1.0f),
                       glm::vec3(0.0f), false, g.blas_addr, tex, parked_of(gp) == 1 ? 0x03u : far_mask(mesh_part_moves(gp) ? 0xBFu : 0xFFu, g.bmin, g.bmax));      // (a parked car's body: shadow rays only - above; 0x40 only on what stands still)
    }
    // Object fields (objects.cpp): the ones that look biggest from the eye, each an instance of its kind's ONE structure.
    for (const ObjDraw& od : objects_near_rt()) {
        const CastleMeshGpu& g = *od.proto;
        if (!g.blas_addr || gpu_async_as_pending((uint64_t)g.blas) || g.tex_albedo == -3 || g.emissive.a > 0.5f) continue;
        const glm::vec4 otex = tex_on ? glm::vec4(float(g.tex_albedo), float(g.tex_normal), g.triplanar ? g.uv_scale : 0.55f, 0.0f) : kNoTex;
        write_instance(od.xf, od.xf, glm::vec4(tex_on ? g.tint : g.fallback, 1.0f), glm::vec3(0.0f), false, g.blas_addr, otex, far_mask(0xFFu, od.lo, od.hi));
    }
    CPU_LAP(tp_lap, "+tp-write");
    { static const bool lg = std::getenv("VIBE_LOG_TLAS") != nullptr;
      if (lg && frame_number_ % 120 == 0)
          log::infof("[rt] far mask%s: %u instances out of the GI / reflection masks (beyond %.0f m, diagonal under %.1f m)",
                     kFarMaskOn ? "" : " (off)", n_far_masked, kFarMaskD, kFarMaskDiag); }
    { static const bool lg = std::getenv("VIBE_LOG_TLAS") != nullptr;      // (VIBE_LOG_TLAS=1: how full the structure is)
      if (lg && frame_number_ % 120 == 0) log::infof("[rt] TLAS instances after the mesh parts: %u of %u", n, tlas_max_instances_); }

    // Sparks are intentionally NOT added to the TLAS. With kMaxParticles=384
    // and high fire rates, including them costs ~hundreds of instance writes
    // + AS-build work per frame, plus they get traversed by every GI and
    // reflection ray for negligible visual contribution (sub-mm cylinders
    // moving fast). Their visual is fully handled by the trail rasterization
    // in draw_spark_trails — far cheaper, and indistinguishable on screen.

    for (const auto& p : projectiles_) {
        glm::mat4 world;
        if (!physics_->get_body_world_matrix_h(p.jolt_handle, world)) continue;
        glm::vec3 pos(world[3]);
        glm::vec3 vel = physics_->get_linear_velocity_h(p.jolt_handle);
        // Single sqrt for both length-test + normalize (was length()
        // then normalize() which is another sqrt internally).
        float v_len2 = glm::dot(vel, vel);
        glm::vec3 dir = v_len2 > 1e-6f
            ? vel * (1.0f / std::sqrt(v_len2))
            : p.initial_dir;
        glm::mat4 align = align_local_y_to(pos, dir);
        glm::mat4 scale_m = glm::scale(glm::mat4(1.0f),
                                       glm::vec3(0.006f, p.half_length, 0.006f));
        glm::mat4 m = align * scale_m;
        // Mask 0x20 (0x60 before 2026-12-01: 0x40 is now the still casters'): clears bit 0 (no shadow-caster for non-terrain
        // receivers) AND bit 1 (no shadow-caster for terrain receivers).
        // Bullets are sub-mm cylinders moving at 600 m/s — their contact
        // shadow streaks alias visibly in the soft-shadow penumbra. Rays
        // with mask 0xFF and the sky probe still see them. (Was 0x78; bits
        // 3 and 4 are now the reflection / terrain-GI masks, which did not
        // see bullets before either - see the far-mask note above.)
        write_instance(m, m, p.color, p.emissive,
                       /*full_emissive=*/true, cylinder_blas_device_address_,
                       kNoTex, 0x20);
    }

    // The soldiers (their BLAS is in model space).
    for (const RtBodyInstance& b : body_rt_list_)
        write_instance(b.model, b.prev_model, glm::vec4(0.23f, 0.26f, 0.17f, 1.0f), glm::vec3(0.0f), false, b.blas, kNoTex, 0x3F, 1u);

    if (as_check_enabled()) {      // VIBE_CHECK_TLAS=1: every reference must be a live structure's (helpers.cpp)
        static int reported = 0;
        for (uint32_t i = 0; i < n; ++i) {
            const VkDeviceAddress a = dst[i].accelerationStructureReference;
            if (a == 0 || as_address_live(a, frame_number_) || reported >= 200) continue;
            ++reported;
            const char* block = i < static_n ? "static" : i < n_after_veg ? "trees and rocks" : i < n_before_parts ? "dynamic (props, doors, rocket, aa)"
                              : i < n_before_parts + uint32_t(parts_pick.size()) ? "mesh parts" : "after the mesh parts";
            log::errorf("[rt] TLAS check: instance %u of %u (%s, frame %llu) refers to 0x%llx - no live, built acceleration structure in a live buffer has it",
                        i, n, block, (unsigned long long)frame_number_, (unsigned long long)a);
        }
    }

    VkAccelerationStructureGeometryInstancesDataKHR inst_data{};
    inst_data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    inst_data.arrayOfPointers = VK_FALSE;
    inst_data.data.deviceAddress = instances_buffer_address_[frame_number_ % kFrameOverlap];

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.geometry.instances = inst_data;
    // NO_DUPLICATE: the wall relief counts surface crossings along a ray

    // (cube.frag br_open_air); a triangle reported twice breaks the count.
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR |
                 VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;

    // UPDATE mode if instance count is unchanged; BUILD mode otherwise.
    // Refits degrade as dynamic instances (jets, crates) drift; rebuild
    // from scratch every 30 updates to keep traversal fast.
    // And only if every slot holds the same structure as at the last build (ref_hash, above): the count alone
    // stays the same when the TLAS is full to its cap while what is in it changes.
    static uint64_t prev_ref_hash = 0;
    const bool same_refs = ref_hash == prev_ref_hash;
    prev_ref_hash = ref_hash;
    const bool can_update = same_refs && (n == prev_tlas_n_) && rt_initialized_ && tlas_last_built_slot_ >= 0 &&
                            (++tlas_refits_ % 30u) != 0u;
    {   // (VIBE_LOG_TLAS: how often the structure is built from nothing, and what the traced trees' picks changed)
        static const bool lg = std::getenv("VIBE_LOG_TLAS") != nullptr;
        static uint32_t builds = 0, refits = 0;
        static uint64_t next_log = 0;
        ++(can_update ? refits : builds);
        if (lg && frame_number_ >= next_log) {
            next_log = frame_number_ + 600u;
            log::infof("[rt] TLAS so far: %u built, %u refitted; the traced trees picked %u times (%u changed no slot), %u trees came or left; %zu slots",
                       builds, refits, g_veg_rt_picks, g_veg_rt_picks_same, g_veg_rt_moved, veg_rt_list_.size());
        }
    }
    VkAccelerationStructureBuildGeometryInfoKHR bgi{};
    bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    bgi.mode = can_update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
                          : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    // Build into this slot's stage TLAS (the graphics queue may still be
    // tracing tlas_ for the previous frame); UPDATE refits from the newest
    // built stage. record_tlas_publish() clones it into tlas_.
    bgi.srcAccelerationStructure = can_update ? tlas_stage_[tlas_last_built_slot_] : VK_NULL_HANDLE;
    bgi.dstAccelerationStructure = tlas_stage_[inst_slot];
    tlas_last_built_slot_ = int(inst_slot);
    tlas_publish_pending_ = true;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;
    bgi.scratchData.deviceAddress = tlas_scratch_address_;
    prev_tlas_n_ = n;

    vmaFlushAllocation(allocator_, instances_alloc_[inst_slot], 0,
                       sizeof(VkAccelerationStructureInstanceKHR) * n);
    // Per-build dynamic materials / prev transforms: slots [dyn_mat_base, mat_idx).
    if (mat_idx > dyn_mat_base) {
        upload(materials_buffer_, sizeof(glm::vec4) * 3 * dyn_mat_base, tlas_dyn_mats_.data(),
               sizeof(glm::vec4) * tlas_dyn_mats_.size(), materials_mapped_);
        upload(prev_transforms_buffer_, sizeof(glm::mat4) * dyn_mat_base, tlas_dyn_prevs_.data(),
               sizeof(glm::mat4) * tlas_dyn_prevs_.size(), prev_transforms_mapped_);
    }

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = n;
    const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;
    CPU_LAP(tp_lap, "+tp-rest");
    { CPU_SCOPE("+tlas-cmd"); g_rt.cmd_build_as(cmd, 1, &bgi, &p_range); }

    last_tlas_n_ = n;

    // No in-CB memory barrier here — this command buffer is submitted on the
    // compute queue, and the cross-queue dependency to the graphics queue's
    // FRAGMENT_SHADER stage (where cube.frag reads the TLAS) is carried by
    // the binary semaphore signaled by this submission. Binary semaphores
    // implicitly carry both execution AND memory dependencies, making the
    // AS write visible to the graphics queue's reads. Adding an explicit
    // intra-queue barrier with dstStage=FRAGMENT_SHADER would also be a spec
    // error on a compute-only queue (which doesn't support that stage).
}

} // namespace vibe
