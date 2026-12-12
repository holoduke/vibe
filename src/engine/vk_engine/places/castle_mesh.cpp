// Castle mesh parts (round towers, conical roofs, gate arch).
//
// Level::meshes is built in game/level.cpp in castle-local space; init_world
// lifts it onto the plateau and calls init_castle_meshes() to upload it.
// init_rt() calls build_castle_mesh_blas() (one BLAS per part); the parts
// are written into the TLAS every rebuild like the gate doors. Raster goes
// through the regular world pipeline with grass_params.w = -1, which cube.frag
// / cube.vert treat as "static mesh": vertex-UV texturing with a derivative
// tangent frame, and none of the axis-aligned-box-only paths (box relief,
// SPOM, corner softening, shell extrusion).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/rel_view.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/static_clusters.h"
#include "engine/vk_engine/state/place_stream.h"
#include "engine/world_places.h"
#include "engine/globe.h"
#include "engine/jobs.h"
#include "engine/vk_engine/river_stream.h"
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include "engine/log.h"
#include "engine/mesh_lod.h"
#include "engine/cpu_prof.h"
#include "engine/frame_budget.h"
#include "engine/vk_engine/part_lod.h"
#include "engine/vk_initializers.h"

#include <chrono>
#include <cstring>

namespace vibe {
float beach_bar_lamps(const glm::vec3& at);       // (places/beach.cpp: 1 anywhere but at the beach's bar after closing)

static_assert(sizeof(game::LevelVertex) == sizeof(Vertex),
              "LevelVertex must match the engine Vertex layout");

// One mesh part of a level onto the GPU (home's at start-up; a site's when it is loaded).
VulkanEngine::CastleMeshGpu VulkanEngine::make_mesh_part(const game::LevelMesh& lm) {
    static_assert(sizeof(CastleMeshGpu::lod_first) == kMeshLods * sizeof(uint32_t), "CastleMeshGpu::lod_* hold kMeshLods levels");
    {
        CastleMeshGpu g{};
        // LEVELS OF DETAIL MADE BEFOREHAND (engine/mesh_lod.h): up to three coarser index lists over the
        // same vertices, laid after the mesh's own in its index buffer. Not for what sways (its vertices
        // move in the shader by their own rule), nor for glass (a pane is two triangles), nor for what is
        // lit (full_emissive: lamps, bulbs, neon - its light is what it shows, and a simplifier took whole
        // strokes of the beach bar's neon away from 20 m on; 2026-12-07).
        static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
        MeshLods lods;
        if (!no_lod && !lm.sway && lm.tex_albedo != -3 && !lm.full_emissive)
            lods = build_mesh_lods_cached(reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size());
        if (lods.levels > 0) {
            std::vector<uint32_t> all(lm.idx.begin(), lm.idx.end());
            all.insert(all.end(), lods.indices.begin(), lods.indices.end());
            g.mesh = create_mesh_from_data(
                device_, allocator_, graphics_queue_, graphics_queue_family_,
                reinterpret_cast<const Vertex*>(lm.verts.data()),
                static_cast<uint32_t>(lm.verts.size()),
                all.data(), static_cast<uint32_t>(all.size()));
            g.mesh.index_count = static_cast<uint32_t>(lm.idx.size());      // (the mesh itself: what everything else draws and traces)
            g.lod_levels = lods.levels;
            for (int k = 0; k < lods.levels; ++k) {
                g.lod_first[k] = static_cast<uint32_t>(lm.idx.size()) + lods.first[k];
                g.lod_count[k] = lods.count[k];
                g.lod_error[k] = lods.error[k];
            }
        } else
        g.mesh = create_mesh_from_data(
            device_, allocator_, graphics_queue_, graphics_queue_family_,
            reinterpret_cast<const Vertex*>(lm.verts.data()),
            static_cast<uint32_t>(lm.verts.size()),
            lm.idx.data(), static_cast<uint32_t>(lm.idx.size()));
        g.tex_albedo = lm.tex_albedo;
        g.tex_normal = lm.tex_normal;
        // How densely its texture lies on it (repeats per metre: the 90th percentile over a sample of its
        // triangles) - what texture streaming asks its texture's levels by (tex_stream_gpu.cpp).
        if ((lm.tex_albedo >= 0 || lm.tex_normal >= 0) && !lm.triplanar && lm.idx.size() >= 3) {
            std::vector<float> dens;
            const size_t tris = lm.idx.size() / 3, step = std::max<size_t>(1, tris / 512);
            for (size_t t = 0; t < tris; t += step) {
                const Vertex* vv = reinterpret_cast<const Vertex*>(lm.verts.data());
                const Vertex& a = vv[lm.idx[t * 3]]; const Vertex& b = vv[lm.idx[t * 3 + 1]]; const Vertex& c = vv[lm.idx[t * 3 + 2]];
                const float wa = glm::length(glm::cross(b.position - a.position, c.position - a.position));
                const glm::vec2 e1 = b.uv - a.uv, e2 = c.uv - a.uv;
                const float ua = std::abs(e1.x * e2.y - e1.y * e2.x);
                if (wa > 1e-8f && ua > 1e-12f) dens.push_back(std::sqrt(ua / wa));
            }
            if (!dens.empty()) {
                const size_t k = std::min(dens.size() - 1, dens.size() * 9 / 10);
                std::nth_element(dens.begin(), dens.begin() + std::ptrdiff_t(k), dens.end());
                g.uv_per_m = std::clamp(dens[k], 0.01f, 64.0f);
            }
        }
        g.tint = lm.tint;
        g.fallback = lm.fallback;
        g.bmin = lm.bmin;
        g.bmax = lm.bmax;
        g.triplanar = lm.triplanar;
        g.sway = lm.sway;
        g.uv_scale = lm.uv_scale;
        g.relief = lm.relief;
        // Screen-space displacement (ssdm.cpp): how far the stones stand out, in metres. Given
        // outright (LevelMesh::ssdm), or from the relief depth for masonry that has a height
        // texture (cube.frag height_idx_for_albedo: 1 castle walls, 4 keep walls) - the same
        // ~20 cm at relief 1 the parallax relief shows.
        g.ssdm = lm.ssdm > 0.0f ? lm.ssdm
               : ((lm.tex_albedo == 1 || lm.tex_albedo == 4) && !lm.triplanar) ? 0.16f * glm::clamp(lm.relief, 0.0f, 1.0f) : 0.0f;      // (0.28 before: capped at the full 0.2 m - a little less, the user asked)
        // The service station's surfaces carry their height in the normal map's alpha
        // (world_textures.cpp): displaced too, as the reference game does every object with a
        // height texture. How far each stands out (m): brick, asphalt, checker tile, cladding,
        // pavers, wall tile.
        if (g.ssdm <= 0.0f && !lm.triplanar && lm.tex_albedo >= kTexStation && lm.tex_albedo < kTexStation + 6 &&
            lm.tex_normal == lm.tex_albedo) {
            static constexpr float kStationRelief[6] = { 0.020f, 0.006f, 0.0f, 0.012f, 0.020f, 0.004f };
            g.ssdm = kStationRelief[lm.tex_albedo - kTexStation];      // (their `relief` is 0: no parallax march on them)
        }
        g.emissive = glm::vec4(lm.emissive, lm.full_emissive ? (lm.lit_by_day ? 2.0f : 1.0f) : 0.0f);      // (.a 2: as bright by day)
        g.point_lamp = lm.point_lamp;
        g.show_m = lm.show_m;
        return g;
    }
}

void VulkanEngine::init_castle_meshes() {
    size_t total_tris = 0;
    castle_of_level_mesh_.assign(world_.meshes.size(), -1);
    PlaceStreamState::setup(*this);          // (which mesh is of which place: state/place_stream.h "places stream")
    {   // every part's levels of detail read (the first time ever: made) on all cores, taken by make_mesh_part
        // below (engine/mesh_lod.h "many meshes at once": 8.3 s of a first-ever start, one after the other)
        static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
        std::vector<MeshLodAsk> asks;
        for (const auto& lm : world_.meshes)
            if (!lm.verts.empty() && !lm.idx.empty() && !no_lod && !lm.sway && lm.tex_albedo != -3 && !lm.full_emissive)
                asks.push_back({ reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size() });
        prepare_mesh_lods_many(asks);
        // (the far versions: their arrays, then THEIR levels the same way - a first-ever start made those one by one)
        std::vector<MeshLodAsk> far_asks;
        for (size_t lmi = 0; lmi < world_.meshes.size(); ++lmi) {
            if (pstream_->lm_place[lmi] < 0) continue;
            PlaceStreamState::prep_far(*this, lmi);
            const game::LevelMesh& fm = pstream_->prep[lmi].fm;
            if (!pstream_->prep[lmi].whole && !pstream_->prep[lmi].fine && !fm.idx.empty())
                far_asks.push_back({ reinterpret_cast<const Vertex*>(fm.verts.data()), fm.verts.size(), fm.idx.data(), fm.idx.size() });
        }
        prepare_mesh_lods_many(far_asks);
    }
    for (size_t lmi = 0; lmi < world_.meshes.size(); ++lmi) {
        const auto& lm = world_.meshes[lmi];
        if (lm.verts.empty() || lm.idx.empty()) continue;
        castle_of_level_mesh_[lmi] = int(castle_meshes_.size());
        // (a place's part: only its far version now, the part itself when the player comes near)
        if (const int pl = pstream_->lm_place[lmi]; pl >= 0) { CastleMeshGpu g = PlaceStreamState::make_far(*this, lmi, pl); castle_meshes_.push_back(g); }
        else castle_meshes_.push_back(make_mesh_part(lm));
        total_tris += lm.idx.size() / 3;
    }
    drop_prepared_mesh_lods();
    log::infof("[castle] %zu static mesh parts, %zu tris", castle_meshes_.size(), total_tris);
    {
        PlaceStreamState& S = *pstream_;
        S.far_ver.resize(castle_meshes_.size()); S.fresh.resize(castle_meshes_.size(), 0);
        size_t n = 0;
        for (const auto& P : S.places) { n += P.parts.size(); if (!P.parts.empty()) log::infof("[places] %s: %zu parts, %zu triangles stream", P.id.c_str(), P.parts.size(), P.tris); }
        log::infof("[places] %zu parts of %zu places stream: %zu triangles whole, %zu as their far versions at the start%s", n, S.places.size(), S.full_tris, S.far_tris, S.off ? " - OFF (VIBE_NO_PLACE_STREAM)" : "");
    }
    init_static_clusters();
    init_landmarks();        // (what is seen from far further than anything is streamed: landmarks.cpp)
}

void VulkanEngine::build_castle_mesh_blas() {
    PlaceStreamState::prime(*this);          // (the places round where the player stands: whole before the first frame)
    build_mesh_part_blas(castle_meshes_);
    if (pstream_) build_mesh_part_blas(pstream_->far_ver);
}

void VulkanEngine::build_mesh_part_blas(std::vector<CastleMeshGpu>& parts) {
    const uint32_t shared_families[2] = { graphics_queue_family_, compute_queue_family_ };
    const VkSharingMode rt_sharing = compute_queue_distinct_
        ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    // ONE SUBMIT FOR ALL THE PARTS (2026-12-08, agent fps1). Each part used to get its own command pool,
    // command buffer, scratch buffer, fence and vkQueueSubmit: a coast-road stretch of a few hundred parts
    // spent 2.6 - 12.5 ms of the frame thread here (`+hw-remake-blas` in the [hitch] lines while driving).
    // Now the parts' builds go into one command buffer with one scratch buffer (each build its own aligned
    // slice of it, so they need no barrier between them), all their structures pending until its one fence.
    // VIBE_BLAS_PER_PART=1: one submit per part, as before (to compare).
    static const bool per_part = std::getenv("VIBE_BLAS_PER_PART") != nullptr;
    struct Build {
        VkAccelerationStructureGeometryKHR geom{};
        VkAccelerationStructureBuildGeometryInfoKHR bgi{};
        VkAccelerationStructureBuildRangeInfoKHR range{};
        VkDeviceSize scratch_off = 0;
    };
    std::vector<Build> builds;
    builds.reserve(parts.size());
    VkDeviceSize scratch_total = 0;
    for (auto& g : parts) {
        if (g.blas || !g.mesh.vertex_buffer) continue;      // (no buffers: a place's part that is not in - state/place_stream.h)
        const uint32_t tri_count = g.mesh.index_count / 3;
        VkAccelerationStructureGeometryTrianglesDataKHR tri{};
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = buffer_device_address(device_, g.mesh.vertex_buffer);
        tri.vertexStride = sizeof(Vertex);
        tri.maxVertex = g.mesh.vertex_count - 1;
        tri.indexType = VK_INDEX_TYPE_UINT32;
        tri.indexData.deviceAddress = buffer_device_address(device_, g.mesh.index_buffer);

        VkAccelerationStructureGeometryKHR geom{};
        geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.geometry.triangles = tri;
        geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR |
                     VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;   // see rt.cpp

        VkAccelerationStructureBuildGeometryInfoKHR bgi{};
        bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bgi.flags = blas_data_access_flag() | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        bgi.geometryCount = 1;
        bgi.pGeometries = &geom;

        VkAccelerationStructureBuildSizesInfoKHR sizes{};
        sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        g_rt.get_as_build_sizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                &bgi, &tri_count, &sizes);

        {
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.size = sizes.accelerationStructureSize;
            bci.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
            bci.sharingMode = rt_sharing;
            bci.queueFamilyIndexCount = compute_queue_distinct_ ? 2u : 0u;
            bci.pQueueFamilyIndices = compute_queue_distinct_ ? shared_families : nullptr;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &g.blas_buf,
                                     &g.blas_alloc, nullptr),
                     "castle mesh blas buffer");
        }
        VkAccelerationStructureCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        ci.buffer = g.blas_buf;
        ci.size = sizes.accelerationStructureSize;
        ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        vk_check(g_rt.create_as(device_, &ci, nullptr, &g.blas), "castle mesh blas");
        bgi.dstAccelerationStructure = g.blas;
        g.blas_addr = as_device_address(device_, g.blas);
        if (!per_part) {
            Build b;
            b.geom = geom;
            b.bgi = bgi;
            b.range.primitiveCount = tri_count;
            b.scratch_off = scratch_total;
            scratch_total += (sizes.buildScratchSize + kAsScratchPad - 1) & ~(kAsScratchPad - 1);
            builds.push_back(b);
            continue;
        }

        VkBuffer scratch = VK_NULL_HANDLE;
        VmaAllocation scratch_alloc = nullptr;
        {
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.size = sizes.buildScratchSize + kAsScratchPad;
            bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
            bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &scratch,
                                     &scratch_alloc, nullptr),
                     "castle mesh blas scratch");
        }
        bgi.scratchData.deviceAddress = scratch_device_address(device_, scratch);
        // Not waited for (mesh.h "ASYNCHRONOUS UPLOADS"): the scratch is freed once the build's
        // fence signals, and the TLAS - built on the compute queue - leaves this BLAS out until
        // then (gpu_async_as_pending, rt.cpp). It used to drain the graphics queue per part.
        VmaAllocator al = allocator_;
        gpu_async_submit(device_, graphics_queue_, graphics_queue_family_,
            [&](VkCommandBuffer cb) {
                VkAccelerationStructureBuildRangeInfoKHR range{};
                range.primitiveCount = tri_count;
                const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;
                g_rt.cmd_build_as(cb, 1, &bgi, &p_range);
            },
            [al, scratch, scratch_alloc]() { vmaDestroyBuffer(al, scratch, scratch_alloc); },
            (uint64_t)g.blas);
    }
    if (builds.empty()) return;
    VkBuffer scratch = VK_NULL_HANDLE;
    VmaAllocation scratch_alloc = nullptr;
    {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = scratch_total + kAsScratchPad;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &scratch, &scratch_alloc, nullptr), "mesh part blas scratch");
    }
    const VkDeviceAddress base = scratch_device_address(device_, scratch);
    std::vector<uint64_t> pending;
    pending.reserve(builds.size());
    for (Build& b : builds) {
        b.bgi.pGeometries = &b.geom;
        b.bgi.scratchData.deviceAddress = base + b.scratch_off;
        pending.push_back(uint64_t(b.bgi.dstAccelerationStructure));
    }
    const uint64_t first = pending.front();
    pending.erase(pending.begin());
    VmaAllocator al = allocator_;
    gpu_async_submit(device_, graphics_queue_, graphics_queue_family_,
        [&](VkCommandBuffer cb) {
            // (in groups: the driver takes the infos as arrays)
            constexpr size_t kGroup = 64;
            std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
            std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> ranges;
            for (size_t i = 0; i < builds.size(); i += kGroup) {
                const size_t n = std::min(kGroup, builds.size() - i);
                infos.clear(); ranges.clear();
                for (size_t k = 0; k < n; ++k) { infos.push_back(builds[i + k].bgi); ranges.push_back(&builds[i + k].range); }
                g_rt.cmd_build_as(cb, uint32_t(n), infos.data(), ranges.data());
            }
        },
        [al, scratch, scratch_alloc]() { vmaDestroyBuffer(al, scratch, scratch_alloc); },
        first, std::move(pending));
}

// Every static mesh part there is to draw or trace now: home's, and the site's while the
// engine is in its chart.
const std::vector<const VulkanEngine::CastleMeshGpu*>& VulkanEngine::mesh_parts_now() {
    // ONCE A FRAME (2026-12-01). Every pass asks for this list (the culls, the pre-pass, the colour pass, the sun
    // map, the ray-tracing structure, glass, displacement ...: ten times a frame), and it used to be made again -
    // and its moving parts sorted - each time: with 22 000 parts (21 000 of them car parts) that alone was
    // milliseconds. All callers are in the frame's draw; what the list is made from changes in the update before it.
    // VIBE_PARTS_UNCACHED=1: made again at every call, as before (to compare).
    static const bool uncached = std::getenv("VIBE_PARTS_UNCACHED") != nullptr;
    if (!uncached && mesh_parts_frame_ == frame_number_) return mesh_parts_now_;
    mesh_parts_frame_ = frame_number_;
    mesh_parts_now_.clear();
    CPU_SCOPE("+parts-list");      // (the first call of a frame - in the TLAS build - makes the list: places stream in here)
    PlaceStreamState::tick(*this);           // (places come in and are given back here, once a frame, before the list is made)
    { std::vector<CastleMeshGpu> none; destroy_mesh_parts(none); }      // (frees the given-back parts whose frames are over: destroy_mesh_parts)
    // (VIBE_LOG_TLAS: where each source's parts end in the list, for the line "mesh parts' geometry by source")
    static const bool src_log = std::getenv("VIBE_LOG_TLAS") != nullptr;
    struct SrcEnd { const char* name; size_t end; };
    static std::vector<SrcEnd> src_ends;
    src_ends.clear();
    auto src = [&](const char* name) { if (src_log) src_ends.push_back({ name, mesh_parts_now_.size() }); };
    airfield_jet_parts(mesh_parts_now_);                                                                     // (the aircraft near the eye: first, so that the ray-tracing structure always has room for them - airfield.cpp)
    const size_t n_jets = mesh_parts_now_.size();
    src("aircraft");
    // (home's own parts only in home's chart: in any other the same coordinates are another place)
    if (globe::current().home)
        for (size_t i = 0; i < castle_meshes_.size(); ++i)
            if (const CastleMeshGpu* g = PlaceStreamState::shown(*this, i)) mesh_parts_now_.push_back(g);      // (the part, or its far version)
    src("home's level");
    if (site_here()) for (const auto& g : site_meshes_) mesh_parts_now_.push_back(&g);
    src("site");
    for (const auto& ch : hw_chunks_) for (const auto& g : ch.second) mesh_parts_now_.push_back(&g);
    src("roadside");
    const size_t n_before_rocks = mesh_parts_now_.size();
    rockf_parts(mesh_parts_now_);                                                                            // (rock formations: rock_formations_gpu.cpp)
    src("rock formations");
    const size_t n_rocks = mesh_parts_now_.size() - n_before_rocks;
    shop_parts(mesh_parts_now_);                                                                             // (the mart's goods: shop_goods.cpp)
    src("mart's goods");
    const size_t n_before_af = mesh_parts_now_.size();
    airfield_parts(mesh_parts_now_);                                                                         // (the airfield's model, while it is in: airfield.cpp)
    src("airfield");
    pkg_stream_parts(mesh_parts_now_);                                                                       // (the streamed place packages, what is drawn of each now: package_stream.cpp)
    src("place packages");
    src("quarry");
    power_parts(mesh_parts_now_);                                                                            // (the power station - its model or its far version - and the nearest wires: power_station.cpp)
    src("power station");
    works_parts(mesh_parts_now_);                                                                            // (the patches of fresh asphalt the repair teams laid: works_depot.cpp)
    src("works depot");
    const size_t n_af = mesh_parts_now_.size() - n_before_af;
    const size_t n_before_cars = mesh_parts_now_.size();
    // (not the cars waiting in the pool: npc_car_add parks them 20 km under the ground - they were 9 in 10 of all parts,
    //  walked by every pass and taking the ray-tracing structure's room from what is really there)
    if (globe::current().home) for (const auto& g : jeep_draw_) if (g.bmax.y > -5000.0f) mesh_parts_now_.push_back(&g);
    pilot_parts(mesh_parts_now_);
    src("cars and cockpit");
    const size_t n_after_cars = mesh_parts_now_.size();
    landmark_parts(mesh_parts_now_);                                                               // (far landmarks: landmarks.cpp)
    src("landmarks");
    const size_t n_before_bus = mesh_parts_now_.size();
    wdoor_parts(mesh_parts_now_);                                                               // (the doors' leaves near the eye: doors.cpp)
    src("doors");
    signals_parts(mesh_parts_now_);                                                             // (traffic lights: signals.cpp)
    src("signals");
    rbreak_parts(mesh_parts_now_);                                                              // (signs, lamps, posts that broke loose: roadside_break.cpp)
    src("broken roadside");
    bus_parts(mesh_parts_now_);                                                              // (the shuttle bus and its stops: rocket.cpp)                                                                            // (the cockpit, from the pilot's eye: pilot.cpp)              // (jeep.cpp)       // (a highway's roadside objects: highway_furniture.cpp)
    story_parts(mesh_parts_now_);                                                            // (a story scene's props: the lizard, its stone - story/story.cpp)
    src("bus and stops");
    // The ones that can move - the aircraft, the cars, the cockpit, the bus (and its stops, with it):
    // kept out of what is cached of the sun's shadows (sun_shadow.cpp, ground_sun.cpp; mesh_part_moves).
    mesh_parts_moving_.clear();
    for (size_t i = 0; i < mesh_parts_now_.size(); ++i)
        if (i < n_jets || (i >= n_before_cars && i < n_after_cars) || i >= n_before_bus) mesh_parts_moving_.push_back(mesh_parts_now_[i]);
    std::sort(mesh_parts_moving_.begin(), mesh_parts_moving_.end());
    // GROUPS: runs of neighbours in the list that stand together (a car's parts, a stretch of rail, a building's
    // pieces), each with the box round all of them. A pass tests the group's box first and walks its parts only
    // when the group is in view (mesh_part_groups): the work follows what is seen, not what exists.
    mesh_part_groups_.clear();
    {
        const size_t np = mesh_parts_now_.size();
        const size_t bounds[4] = { n_jets, n_before_cars, n_after_cars, n_before_bus };      // (a group is of one kind: moving or not)
        glm::vec3 c0(0.0f);
        for (size_t i = 0; i < np; ++i) {
            const CastleMeshGpu& g = *mesh_parts_now_[i];
            const glm::vec3 c = 0.5f * (g.bmin + g.bmax);
            bool fresh = mesh_part_groups_.empty() || mesh_part_groups_.back().count >= 64u;
            for (size_t b : bounds) fresh = fresh || i == b;
            if (!fresh) { const glm::vec3 d = c - c0; fresh = glm::dot(d, d) > 16.0f * 16.0f; }
            if (fresh) { mesh_part_groups_.push_back({ uint32_t(i), 0u, g.bmin, g.bmax, false }); c0 = c; }
            MeshPartGroup& G = mesh_part_groups_.back();
            ++G.count;
            G.bmin = glm::min(G.bmin, g.bmin); G.bmax = glm::max(G.bmax, g.bmax);
            G.keep = G.keep || g.emissive.a > 0.0f;
        }
    }
    // (VIBE_LOG_TLAS=1: how many parts each kind gives - the ray-tracing structure takes them by priority: rt.cpp)
    if (static const bool lg = std::getenv("VIBE_LOG_TLAS") != nullptr; lg) {
        static uint64_t logged = ~0ull;
        if (frame_number_ % 120 == 0 && logged != frame_number_) {
            logged = frame_number_;
            log::infof("[rt] mesh parts: %zu in all - home castle %zu, highway objects up to the rocks %zu, rock formations %zu, airfield %zu (aircraft near the eye included)",
                       mesh_parts_now_.size(), globe::current().home ? castle_meshes_.size() : size_t(0), n_before_rocks, n_rocks, n_af);
            log::infof("[rt] mesh parts: the mart's goods %zu, cars %zu, landmarks %zu, bus and stops %zu", n_before_af - n_before_rocks - n_rocks, n_after_cars - n_before_cars, n_before_bus - n_after_cars, mesh_parts_now_.size() - n_before_bus);
            // (the video memory of each source's parts: vertices and index lists with their levels, each buffer once)
            std::string by;
            std::vector<VkBuffer> seen;
            size_t at = 0;
            for (const SrcEnd& e : src_ends) {
                double mb = 0.0; size_t tris = 0; seen.clear();
                for (size_t i = at; i < e.end; ++i) {
                    const Mesh& m = mesh_parts_now_[i]->mesh;
                    if (std::find(seen.begin(), seen.end(), m.vertex_buffer) != seen.end()) continue;
                    seen.push_back(m.vertex_buffer);
                    mb += (double(m.vertex_count) * sizeof(Vertex) + double(mesh_index_capacity(m)) * sizeof(uint32_t)) / 1048576.0;
                    tris += m.index_count / 3;
                }
                if (e.end > at) { char t[160]; std::snprintf(t, sizeof(t), "%s%s %zu parts / %zu meshes / %zu k triangles / %.1f MB", by.empty() ? "" : "; ", e.name, e.end - at, seen.size(), tris / 1000, mb); by += t; }
                at = e.end;
            }
            log::infof("[rt] mesh parts' geometry by source: %s", by.c_str());
        }
    }
    return mesh_parts_now_;
}

const std::vector<VulkanEngine::MeshPartGroup>& VulkanEngine::mesh_part_groups() {
    (void)mesh_parts_now();
    return mesh_part_groups_;
}

// A part that moves or may move (of the last mesh_parts_now): not cached in the sun's shadows.
bool VulkanEngine::mesh_part_moves(const CastleMeshGpu* gp) const {
    return gp->sway || gp->xf != gp->xf_prev || std::binary_search(mesh_parts_moving_.begin(), mesh_parts_moving_.end(), gp);
}

void VulkanEngine::destroy_castle_meshes() {
    destroy_sites();
    hw_objects_destroy();
    rockf_destroy();
    shop_destroy();
    garden_destroy();
    airfield_destroy();
    pkg_stream_destroy();
    sleep_destroy();                     // (the beds came with the place packages' sidecars)
    quarry_destroy();
    works_destroy();
    power_destroy();
    stdet_destroy();
    objects_destroy();
    scree_destroy();
    river_stream::destroy(allocator_);
    destroy_jeep();
    PlaceStreamState::destroy(*this);
    destroy_mesh_parts(castle_meshes_);
}

// Parts given to destroy_mesh_parts wait here until the frames that may still use them are done (2026-12-10).
// The countdowns of the callers' own retire lists (12) count calls, not frames - upkeep can run several times in
// one slow frame (a travel) - and some callers free at once. A part still in a TLAS of a frame in flight had its
// BLAS freed under it (the validation layer's pInfos-12281 after a travel). Now: freed by frame number, once
// every frame that could have listed it has passed its fence; the TLAS leaves the part out from the first build
// after it left the parts list (rt.cpp: the parts are in the build's signature). mesh_parts_grave_flush: all now
// (the full shutdown, before the allocator goes).
namespace { bool g_part_grave_flush = false; }
void mesh_parts_grave_flush() { g_part_grave_flush = true; }

void VulkanEngine::destroy_mesh_parts(std::vector<CastleMeshGpu>& parts) {
    struct PartGrave { uint64_t frame; std::vector<CastleMeshGpu> parts; };
    static std::vector<PartGrave> g_part_grave;
    if (!parts.empty()) { g_part_grave.push_back({ frame_number_, std::move(parts) }); }
    parts.clear();
    for (size_t i = 0; i < g_part_grave.size();) {
        if (!g_part_grave_flush && frame_number_ < g_part_grave[i].frame + kFrameOverlap + 2) { ++i; continue; }
        std::vector<CastleMeshGpu> dead = std::move(g_part_grave[i].parts);
        g_part_grave.erase(g_part_grave.begin() + ptrdiff_t(i));
        // (an upload or BLAS build still running may write into what is freed here: finish those
        //  first - nothing to wait for unless something was submitted in the last frame or so)
        bool busy = false;
        for (const auto& g : dead)
            busy = busy || gpu_async_as_pending((uint64_t)g.blas) || gpu_async_as_pending((uint64_t)g.mesh.vertex_buffer) || gpu_async_as_pending((uint64_t)g.mesh.index_buffer);
        if (busy) gpu_async_reap(device_, true);      // (only when one of THESE is still being written: other uploads of this frame are not waited for)
        for (auto& g : dead) {
            if (g.blas) g_rt.destroy_as(device_, g.blas, nullptr);
            if (g.blas_buf) vmaDestroyBuffer(allocator_, g.blas_buf, g.blas_alloc);
            if (g.mesh.vertex_buffer) destroy_mesh(allocator_, g.mesh);
        }
    }
}

// A part's constants as the colour pass pushes them (color, emissive, tex_params, grass_params) -
// for its own draw here and for its record in the batched draws (mesh_part_cull.cpp).
void VulkanEngine::mesh_part_consts(const CastleMeshGpu* gp, glm::vec4 out[4]) {
    const CastleMeshGpu& g = *gp;
    const bool tex_on = rt_.textures_enabled;
    // Static-mesh mode flag (see file header).
    // .y = wind sway (uv = weight, phase), .z = world triplanar.
    // .x <= 0: relief reduction (0 = full depth, -1 = flat).
    // (a part displaced in screen space is drawn flat: its stones are moved there)
    const float relief = (g.ssdm > 0.0f && ssdm_active()) ? 0.0f : glm::clamp(g.relief, 0.0f, 1.0f);
    out[3] = glm::vec4(relief - 1.0f, g.sway ? 1.0f : 0.0f, g.triplanar ? 1.0f : 0.0f, -1.0f);
    // (.a: 2 + the kit piece of a rock formation - cube_main_surfaces.glsl reads its bake by it)
    glm::vec4 color = glm::vec4(tex_on ? g.tint : g.fallback, g.rock_piece >= 0 ? 2.0f + float(g.rock_piece) : 1.0f);
    // Self-lit parts (lantern glass) glow faintly by day, fully at night.
    glm::vec4 emissive = g.emissive;
    if (g.tex_albedo == -7) {          // (a pane whose room the shader draws - cube.frag interior_window: .r how much it is night)
        const float night7 = env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
        emissive = glm::vec4(night7, 0.0f, 0.0f, 3.0f);
    }
    if (g.emissive.a > 0.5f && g.emissive.a < 1.5f && (g.emissive.r < 3.5f || g.emissive.a > 1.2f)) {       // (flames burn at full strength by day too; .a 1.25: a bright lamp that is dimmed by day all the same - the airfield's runway lights, airfield.cpp)
        const float night = env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
        emissive = glm::vec4(glm::vec3(g.emissive) * glm::mix(0.12f, 1.0f, night), g.emissive.a);
        color = glm::vec4(glm::vec3(color) * glm::mix(0.45f, 1.0f, night), color.a);
    }
    if (g.emissive.a > 0.5f && g.emissive.a < 2.5f) emissive = glm::vec4(glm::vec3(emissive) * beach_bar_lamps(g.bmin), emissive.a);      // (the beach bar's bulbs, lanterns and fridges go out when it closes: places/beach.cpp)
    // A LAMP UNDER A PIXEL (2026-12-01, the owner: "the red lights at the launch pad glow too much,
    // also far away"): a lit lamp head a few decimetres across is under a render pixel from a hundred
    // metres on, and a surface that small is hit by the pixel's sample in some frames and not in
    // others - a full-brightness red pixel or none, which the upscaler and the bloom turned into a
    // blob of fixed size and brightness at any distance. A lamp that has a glow sprite of its own
    // (fx.cpp point_glow: never under 3 px, dimming with 1/d^2) lets the sprite carry its light: its
    // lit surface fades out between 3 and 1 px across. VIBE_TEST_GLOW_OLD=1: as it was.
    static const bool glow_old = std::getenv("VIBE_TEST_GLOW_OLD") != nullptr;
    if (g.point_lamp > 0.0f && emissive.a > 0.5f && !glow_old) {
        const glm::vec3 eye = current_frame_view_.eye_pos;
        const float d = std::max(glm::distance(eye, glm::clamp(eye, g.bmin, g.bmax)), 0.5f);
        const float px = g.point_lamp * 0.5f * float(render_extent_.height) * std::abs(current_frame_view_.proj[1][1]) / d;
        const float f = glm::smoothstep(1.0f, 3.0f, px);
        emissive = glm::vec4(glm::vec3(emissive) * f, emissive.a);
        color = glm::vec4(glm::vec3(color) * f, color.a);       // (a full-emissive surface shows its tint as light too: cube.frag)
    }
    out[0] = color;
    out[1] = emissive;
    // (w -1: the cars are kept clean of the ground paste - cube.frag, ground_paste.glsl)
    const bool car = (!jeep_draw_.empty() && gp >= jeep_draw_.data() && gp < jeep_draw_.data() + jeep_draw_.size()) || shop_owns(gp);       // (and the mart's goods)
    out[2] = tex_on
        ? glm::vec4(static_cast<float>(g.tex_albedo),
                    static_cast<float>(g.tex_normal), g.uv_scale, car ? jeep_draw_w(gp) : 0.0f)
        : glm::vec4(-1.0f, -1.0f, 1.0f, car ? jeep_draw_w(gp) : 0.0f);
}

void VulkanEngine::draw_castle_meshes(VkCommandBuffer cmd, const glm::mat4& vp,
                                      const glm::mat4& prev_vp, const Frustum& fr,
                                      bool depth_only, VkPipelineLayout shadow_layout) {
    if (castle_meshes_.empty()) return;
    // VIBE_LOG_PART_RECORD=1: the CPU time of recording the camera passes' mesh-part draws (depth
    // pre-pass + colour pass), averaged over 120 frames - with and without the batched draws
    // (VIBE_NO_PART_BATCH=1), mesh_part_cull.cpp.
    static const bool rec_log = std::getenv("VIBE_LOG_PART_RECORD") != nullptr;
    const auto rec_t0 = std::chrono::steady_clock::now();
    static double rec_sum = 0.0;
    static uint32_t rec_n = 0, rec_calls = 0;
    VkDeviceSize off = 0;
    // WHICH LEVEL (engine/mesh_lod.h). By the camera, whichever pass this is (the depth pre-pass, the
    // colour pass and the sun's shadow must draw the same triangles): the coarsest level whose error is
    // under a pixel at the part's nearest point, and nothing for a part whose whole box is under a pixel
    // and a half (a lamp's lit panel is kept: a light is seen from far). VIBE_MESH_LOD_PX=<px> (default 1);
    // VIBE_NO_MESH_LOD=1: none; VIBE_LOG_MESH_LOD=1: every 2 s, the parts and triangles by level.
    static const bool  lod_off = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    static const bool  lod_log = std::getenv("VIBE_LOG_MESH_LOD") != nullptr;
    const float lod_px = part_lod_params().cull_px;      // (the "too small to draw" limit; the levels' tolerance is the setting mesh_lod_px: part_lod.h)
    const glm::vec3 lod_eye = current_frame_view_.eye_pos;
    const float lod_scale = 0.5f * float(render_extent_.height) * std::abs(current_frame_view_.proj[1][1]);      // pixels a metre covers at 1 m
    size_t lod_parts[kMeshLods + 2] = {}, lod_tris[2] = {};       // [whole, level 1..kMeshLods, culled], [drawn, as if all were whole]
    // (the camera's passes: the parts in this frame's batch are drawn together at the end - part_batch_draw)
    const bool batch_skip = !shadow_layout;
    // (2026-12-12: a part with a place of its own - a bus, a car - is drawn relative to the eye in the camera's passes, and
    //  its last frame's side likewise: state/rel_view.h. The batched parts: part_batch_draw, shaders/part_batch.glsl)
    const RelView* rv = !shadow_layout && vp == current_frame_view_.vp ? &rel_view(uint64_t(frame_number_), current_frame_view_.proj, current_frame_view_.view, current_frame_view_.inv_view, current_frame_view_.eye_pos, story_active()) : nullptr;
    const auto& parts_list = mesh_parts_now();
    // (group by group: a group whose box is out of this pass's view, or all too small to draw, is not walked)
    for (const MeshPartGroup& G : mesh_part_groups()) {
      if (!aabb_visible(fr, G.bmin, G.bmax)) continue;
      if (!lod_off && !G.keep) {
          const float gd = std::max(glm::distance(lod_eye, glm::clamp(lod_eye, G.bmin, G.bmax)), 0.5f);
          if (0.5f * glm::length(G.bmax - G.bmin) * (lod_scale / gd) < 1.5f * lod_px) continue;
      }
      for (uint32_t gi = G.first; gi < G.first + G.count; ++gi) {
        const CastleMeshGpu* gp = parts_list[gi];
        const CastleMeshGpu& g = *gp;
        if (batch_skip && g.cull_frame == frame_number_ && (g.cull_slot & 0x80000000u)) continue;
        if (batch_skip && g.imp_frame == frame_number_) continue;      // (its group's far card stands in for it: part_impostor.cpp)
        if (!aabb_visible(fr, g.bmin, g.bmax)) continue;
        int lod = -1;                                // -1: the mesh itself
        if (!lod_off) {
            const glm::vec3 nearest = glm::clamp(lod_eye, g.bmin, g.bmax);
            const float d = std::max(glm::distance(lod_eye, nearest), 0.5f);
            const float px_m = lod_scale / d;
            if (g.emissive.a <= 0.0f && 0.5f * glm::length(g.bmax - g.bmin) * px_m < 1.5f * lod_px) { ++lod_parts[kMeshLods + 1]; continue; }
            if (part_far_cut(g, lod_eye)) { ++lod_parts[kMeshLods + 1]; continue; }
            lod = part_lod_pick(g, lod_eye, lod_scale, 0.5f * float(render_extent_.height), shadow_layout ? part_lod_shadow_tol() : 1.0f);      // (part_lod.h: the one rule)
        }
        // Glass (material -3): not in the depth pre-pass nor in any shadow pass - it is drawn
        // see-through (cube.frag), and what is behind it must be there to see.
        // Nor here at all: the panes are drawn after the lighting (fx.cpp, glass.frag).
        if (g.tex_albedo == -3) continue;
        // Depth PRE-pass: skip the relief stone parts. cube.frag discards
        // their silhouette pixels (parallax relief clipping on curved
        // towers); the flat pre-pass depth would hide those cut-outs.
        if (depth_only && !shadow_layout && rt_.spom_strength > 0.01f &&
            (g.tex_albedo == 1 || g.tex_albedo == 4)) continue;
        // The clusters picked for this frame (cull_static_clusters): one selection for the camera, one for the sun.
        const bool clustered = scl_->ready && g.cl_part >= 0 && size_t(g.cl_part) < scl_->parts.size();
        if (!shadow_layout) ++rec_calls;
        vkCmdBindVertexBuffers(cmd, 0, 1, &g.mesh.vertex_buffer, &off);
        VkBuffer ib = g.mesh.index_buffer;
        if (clustered) { const SclPart& P = scl_->parts[size_t(g.cl_part)]; ib = (P.state == 2 && P.ib_full) ? P.ib_full : P.ib_coarse; }
        vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
        if (shadow_layout) {
            glm::mat4 mvp = vp * g.xf;        // (the part's own shift: CastleMeshGpu::xf)
            vkCmdPushConstants(cmd, shadow_layout, VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(glm::mat4), &mvp);
        } else {
            PushConstants pc{};
            pc.mvp = vp * g.xf;
            pc.model = g.xf;
            pc.prev_mvp = prev_vp * g.xf_prev;
            if (rv && glm::vec3(g.xf[3]) != glm::vec3(0.0f)) {
                glm::mat4 m = g.xf;
                m[3] = glm::vec4(glm::vec3(m[3]) - rv->cam, 1.0f);
                pc.mvp = rv->vp * m;
                if (rv->prev_ok && prev_view_proj_valid_) {
                    glm::mat4 pm = g.xf_prev;
                    pm[3] = glm::vec4(glm::vec3(pm[3]) - rv->prev_cam, 1.0f);
                    pc.prev_mvp = rv->prev_vp * pm;
                }
            }
            glm::vec4 k[4];
            mesh_part_consts(gp, k);
            pc.grass_params = k[3];
            if (!depth_only) { pc.color = k[0]; pc.emissive = k[1]; pc.tex_params = k[2]; }
            // (the depth pre-pass too: the driven car's live flex moves its vertices - cube.vert - and the two passes must agree)
            if (depth_only && !jeep_draw_.empty() && gp >= jeep_draw_.data() && gp < jeep_draw_.data() + jeep_draw_.size()) pc.tex_params.w = jeep_draw_w(gp);
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                               0, sizeof(PushConstants), &pc);
        }
        if (clustered) {
            VkBuffer cb = shadow_layout ? scl_->cmd_shadow_buf : scl_->cmd_buf;       // the sun's selection / the camera's
            vkCmdDrawIndexedIndirectCount(cmd, cb, 256 + VkDeviceSize(g.cl_cmd_base) * sizeof(VkDrawIndexedIndirectCommand),
                                          cb, VkDeviceSize(g.cl_part) * 4, g.cl_count, sizeof(VkDrawIndexedIndirectCommand));
        }
        // (the camera's passes: the part's command from the GPU cull - hidden or not, at which level: mesh_part_cull.cpp)
        else if (part_cull_draw(cmd, gp, shadow_layout != VK_NULL_HANDLE)) {}
        else if (lod >= 0)
            vkCmdDrawIndexed(cmd, g.lod_count[lod], 1, g.lod_first[lod], 0, 0);
        else
            vkCmdDrawIndexed(cmd, g.mesh.index_count, 1, 0, 0, 0);
        if (lod_log && !clustered) { ++lod_parts[lod + 1]; lod_tris[0] += (lod >= 0 ? g.lod_count[lod] : g.mesh.index_count) / 3; lod_tris[1] += g.mesh.index_count / 3; }
    }
    }
    if (!shadow_layout) part_batch_draw(cmd, depth_only, vp, prev_vp);
    if (!shadow_layout) part_imp_draw(cmd, depth_only, vp, prev_vp);      // (far groups' cards, colour pass: part_impostor.cpp)
    if (rec_log && !shadow_layout) {
        rec_sum += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - rec_t0).count();
        if (!depth_only && ++rec_n == 120) {
            log::infof("[part-record] mesh-part draws recorded on the CPU: %.1f us a frame (depth pre-pass + colour pass), %.1f parts a frame drawn one by one%s",
                       rec_sum / 120.0, double(rec_calls) / 120.0, std::getenv("VIBE_NO_PART_BATCH") ? " (batching off)" : "");
            rec_sum = 0.0; rec_n = 0; rec_calls = 0;
        }
    }
    if (lod_log && !depth_only && !shadow_layout && frame_number_ % 120 == 0)
        log::infof("[mesh-lod] parts drawn from the CPU: %zu whole, at levels 1..8: %zu %zu %zu %zu %zu %zu %zu %zu; %zu too small or far cut; %zu triangles instead of %zu",
                   lod_parts[0], lod_parts[1], lod_parts[2], lod_parts[3], lod_parts[4], lod_parts[5], lod_parts[6], lod_parts[7], lod_parts[8],
                   lod_parts[kMeshLods + 1], lod_tris[0], lod_tris[1]);
}

// ------------------------------------------------------------------ places stream (state/place_stream.h)
namespace {
bool ps_in_outline(const places::Place& p, float x, float z) {
    const auto one = [&](places::Shape k, const glm::vec4& a) {
        if (k == places::Shape::Rect) return x > a.x && x < a.z && z > a.y && z < a.w;
        return k == places::Shape::Disc && glm::distance(glm::vec2(x, z), glm::vec2(a.x, a.y)) < a.z;
    };
    for (const auto& m : p.more) if (one(m.first, m.second)) return true;
    return one(p.shape, p.a);
}
float ps_outline_area(const places::Place& p) {
    const auto one = [](places::Shape k, const glm::vec4& a) {
        if (k == places::Shape::Rect) return (a.z - a.x) * (a.w - a.y);
        return k == places::Shape::Disc ? 3.14159265f * a.z * a.z : 0.0f;
    };
    float s = one(p.shape, p.a);
    for (const auto& m : p.more) s += one(m.first, m.second);
    return s;
}
double ps_now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}  // namespace

void VulkanEngine::PlaceStreamState::setup(VulkanEngine& E) {
    if (!E.pstream_) E.pstream_ = new PlaceStreamState();
    PlaceStreamState& S = *E.pstream_;
    S.off = std::getenv("VIBE_NO_PLACE_STREAM") != nullptr;
    S.log = std::getenv("VIBE_LOG_PLACES") != nullptr;
    S.far_only = std::getenv("VIBE_PLACE_FAR_ONLY") != nullptr;
    if (const char* e = std::getenv("VIBE_PLACE_IN")) { const float v = float(std::atof(e)); if (v >= 30.0f) { S.r_in = v; S.r_out = v * 1.33f; } }
    if (const char* e = std::getenv("VIBE_PLACE_OUT")) { const float v = float(std::atof(e)); if (v > S.r_in) S.r_out = v; }
    S.places.clear();
    S.lm_place.assign(E.world_.meshes.size(), -1);
    S.prep.clear(); S.prep.resize(E.world_.meshes.size());
    if (S.off) return;
    // The place a mesh stands in: the SMALLEST outline its box's middle is in (a place inside a larger one is
    // its own stream). Not an outline of a square kilometre or more: that is a district, not a place to load
    // as one (home's 2 km tile is such a block of the file).
    const places::Registry& R = places::home();
    std::unordered_map<const places::Place*, int> slot;
    for (size_t lmi = 0; lmi < E.world_.meshes.size(); ++lmi) {
        const game::LevelMesh& lm = E.world_.meshes[lmi];
        if (lm.verts.empty() || lm.idx.empty()) continue;
        if (lm.tex_albedo == -3 || lm.sway || lm.triplanar || lm.card_index_start != 0xFFFFFFFFu) continue;
        const glm::vec3 c = 0.5f * (lm.bmin + lm.bmax);
        const places::Place* best = nullptr;
        float best_area = 1.0e6f;
        for (const places::Place& p : R.all()) {
            if (p.shape != places::Shape::Disc && p.shape != places::Shape::Rect) continue;
            const float a = ps_outline_area(p);
            if (a < best_area && ps_in_outline(p, c.x, c.z)) { best = &p; best_area = a; }
        }
        if (!best) continue;
        auto it = slot.find(best);
        if (it == slot.end()) { it = slot.emplace(best, int(S.places.size())).first; S.places.emplace_back(); S.places.back().id = best->id; }
        S.lm_place[lmi] = it->second;
    }
}

// The far version of world_.meshes[lmi] as arrays: which level, and only the corners it uses. No GPU work, so
// that all of them can be made first and their own levels of detail then read - or made - on all cores.
void VulkanEngine::PlaceStreamState::prep_far(VulkanEngine& E, size_t lmi) {
    PlaceStreamState& S = *E.pstream_;
    game::LevelMesh& lm = E.world_.meshes[lmi];
    FarPrep& F = S.prep[lmi];
    F.done = true;
    F.fine = lm.show_m > 0.0f && lm.show_m < S.r_in;      // (fine detail: not drawn from far anyway - no far version)
    MeshLods L;
    int lvl = -1;
    if (!F.fine) {
        L = build_mesh_lods_cached(reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size());
        for (int k = 0; k < L.levels; ++k) if (L.count[k] >= 3 && (lvl < 0 || L.error[k] <= kFarError)) lvl = k;
        // (nothing coarser, or what there is saves under a third: the part stays whole, as before)
        if (lvl < 0 || size_t(L.count[lvl]) * 3 > lm.idx.size() * 2) { F.whole = true; return; }
    }
    // (the part's material, bounds and switches without its arrays)
    std::vector<game::LevelVertex> keep_v; std::vector<uint32_t> keep_i;
    keep_v.swap(lm.verts); keep_i.swap(lm.idx);
    F.fm = lm;
    keep_v.swap(lm.verts); keep_i.swap(lm.idx);
    if (F.fine) return;
    std::vector<uint32_t> remap(lm.verts.size(), 0xFFFFFFFFu);
    F.fm.idx.reserve(L.count[lvl]);
    for (uint32_t i = 0; i < L.count[lvl]; ++i) {
        const uint32_t v = L.indices[size_t(L.first[lvl]) + i];
        uint32_t& r = remap[v];
        if (r == 0xFFFFFFFFu) { r = uint32_t(F.fm.verts.size()); F.fm.verts.push_back(lm.verts[v]); }
        F.fm.idx.push_back(r);
    }
}

// The far version of world_.meshes[lmi], kept in S.far_ver by the slot the caller is about to fill; returns
// the slot's part: empty (no vertex buffer), or - when the part has nothing coarser worth having - the part
// itself, whole and resident (then it is taken out of its place's stream).
VulkanEngine::CastleMeshGpu VulkanEngine::PlaceStreamState::make_far(VulkanEngine& E, size_t lmi, int place) {
    PlaceStreamState& S = *E.pstream_;
    game::LevelMesh& lm = E.world_.meshes[lmi];
    const size_t slot = E.castle_meshes_.size();
    if (S.far_ver.size() <= slot) { S.far_ver.resize(slot + 1); S.fresh.resize(slot + 1, 0); }
    FarPrep& F = S.prep[lmi];
    if (!F.done) prep_far(E, lmi);
    if (F.whole) { S.lm_place[lmi] = -1; F = FarPrep{}; return E.make_mesh_part(lm); }
    const bool fine = F.fine;
    game::LevelMesh& fm = F.fm;
    CastleMeshGpu shell{};
    if (!fine) {
        S.far_ver[slot] = E.make_mesh_part(fm);
        S.far_tris += fm.idx.size() / 3;
        shell = S.far_ver[slot];
    } else {
        // (the fields a part gets from its mesh, without a mesh: made from one triangle of it and that freed)
        fm.verts.assign(lm.verts.begin(), lm.verts.begin() + 3); fm.idx = { 0, 1, 2 };
        std::vector<CastleMeshGpu> one{ E.make_mesh_part(fm) };
        shell = one[0];
        E.destroy_mesh_parts(one);
    }
    F = FarPrep{};
    S.full_tris += lm.idx.size() / 3;
    // The slot: the part's own fields, no buffers, no levels - and the mesh's real counts (the static
    // clusters ask them when they take the part: cluster_draw.cpp).
    shell.mesh = Mesh{};
    shell.mesh.vertex_count = uint32_t(lm.verts.size());
    shell.mesh.index_count = uint32_t(lm.idx.size());
    shell.blas = VK_NULL_HANDLE; shell.blas_buf = VK_NULL_HANDLE; shell.blas_alloc = nullptr; shell.blas_addr = 0;
    shell.lod_levels = 0;
    shell.bmin = lm.bmin; shell.bmax = lm.bmax;
    Place& P = S.places[size_t(place)];
    P.parts.push_back(int(slot)); P.lmi.push_back(int(lmi));
    P.bmin = glm::min(P.bmin, lm.bmin); P.bmax = glm::max(P.bmax, lm.bmax);
    P.tris += lm.idx.size() / 3;
    return shell;
}

// One part of a place onto the card, whole (its levels are in P.lods[k], read on the worker).
bool VulkanEngine::PlaceStreamState::load_part(VulkanEngine& E, Place& P, size_t k) {
    PlaceStreamState& S = *E.pstream_;
    const size_t slot = size_t(P.parts[k]);
    CastleMeshGpu& g = E.castle_meshes_[slot];
    if (g.mesh.vertex_buffer) return false;
    const game::LevelMesh& lm = E.world_.meshes[size_t(P.lmi[k])];
    if (k < P.lods.size())
        stash_mesh_lods(reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size(), std::move(P.lods[k]));
    std::vector<CastleMeshGpu> one{ E.make_mesh_part(lm) };
    one[0].cl_part = g.cl_part; one[0].cl_count = g.cl_count; one[0].cl_cmd_base = g.cl_cmd_base;      // (its clusters: their lists are over these same corners)
    E.build_mesh_part_blas(one);
    g = one[0];
    S.fresh[slot] = 1;
    return true;
}

void VulkanEngine::PlaceStreamState::give_back(VulkanEngine& E, Place& P) {
    PlaceStreamState& S = *E.pstream_;
    std::vector<CastleMeshGpu> gone;
    for (int slot : P.parts) {
        CastleMeshGpu& g = E.castle_meshes_[size_t(slot)];
        if (!g.mesh.vertex_buffer) continue;
        gone.push_back(g);
        const uint32_t nv = g.mesh.vertex_count, ni = g.mesh.index_count;
        g.mesh = Mesh{}; g.mesh.vertex_count = nv; g.mesh.index_count = ni;
        g.blas = VK_NULL_HANDLE; g.blas_buf = VK_NULL_HANDLE; g.blas_alloc = nullptr; g.blas_addr = 0;
        g.lod_levels = 0; g.lod_shown = -2; g.lod_from = -2;
        S.fresh[size_t(slot)] = 0;
    }
    if (!gone.empty()) { S.retired.emplace_back(12, std::move(gone)); ++E.hw_gen_; }
    P.lods.clear(); P.lods.shrink_to_fit();
    P.next = 0;
    P.stage = Out;
}

void VulkanEngine::PlaceStreamState::prime(VulkanEngine& E) {
    if (!E.pstream_) return;
    PlaceStreamState& S = *E.pstream_;
    if (S.off || S.far_only) return;
    const glm::vec3 eye = E.player_.eye_position();
    const double t0 = ps_now();
    size_t parts = 0, tris = 0;
    for (Place& P : S.places) {
        if (P.parts.empty() || glm::distance(eye, glm::clamp(eye, P.bmin, P.bmax)) >= S.r_in) continue;
        std::vector<MeshLodAsk> asks;
        for (int lmi : P.lmi) { const game::LevelMesh& lm = E.world_.meshes[size_t(lmi)]; asks.push_back({ reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size() }); }
        prepare_mesh_lods_many(asks);
        for (size_t k = 0; k < P.parts.size(); ++k) if (load_part(E, P, k)) ++parts;
        drop_prepared_mesh_lods();
        P.next = P.parts.size(); P.stage = In; tris += P.tris;
        log::infof("[places] %s is in at the start: %zu parts, %zu triangles", P.id.c_str(), P.parts.size(), P.tris);
    }
    if (parts) log::infof("[places] round the player at the start: %zu parts, %zu triangles, %.0f ms", parts, tris, (ps_now() - t0) * 1000.0);
}

void VulkanEngine::PlaceStreamState::tick(VulkanEngine& E) {
    if (!E.pstream_) return;
    PlaceStreamState& S = *E.pstream_;
    if (S.off || S.ticked == E.frame_number_) return;
    S.ticked = E.frame_number_;
    {   // (2026-12-05: a whole place given back - the launch site's 343 parts, three or four frees each - was freed in
        //  one frame; now at most ~1 ms of it a frame, the rest the next. The countdown keeps running below zero.)
        const FrameBudget fb(1.0);
        bool freed = false;
        for (auto it = S.retired.begin(); it != S.retired.end();) {
            if (--it->first > 0) { ++it; continue; }
            CPU_SCOPE("+place-free");
            while (!it->second.empty() && (!freed || !fb.spent())) {
                std::vector<CastleMeshGpu> chunk;
                const size_t n = std::min<size_t>(16, it->second.size());
                chunk.assign(it->second.end() - ptrdiff_t(n), it->second.end());
                it->second.resize(it->second.size() - n);
                E.destroy_mesh_parts(chunk);
                freed = true;
            }
            if (it->second.empty()) it = S.retired.erase(it); else ++it;
        }
    }
    if (S.far_only) return;
    const bool home = globe::current().home;
    const glm::vec3 eye = E.player_.eye_position();
    size_t budget = kFrameTris;
    // (and a time budget, 2026-12-05: the parts' allocations and submits, not their triangles, were the 30 - 60 ms
    //  "tlas" frames - the first mesh_parts_now of a frame is in the TLAS build. The first part always goes.
    //  VIBE_PLACE_NO_TIME_BUDGET=1: triangles only, as before)
    static const bool no_time = std::getenv("VIBE_PLACE_NO_TIME_BUDGET") != nullptr;
    const FrameBudget fb(kFrameMs);
    bool loaded_one = false;
    for (Place& P : S.places) {
        if (P.parts.empty()) continue;
        const float d = home ? glm::distance(eye, glm::clamp(eye, P.bmin, P.bmax)) : 1e9f;
        switch (P.stage) {
        case Out:
            if (d < S.r_in) {
                // (each part's levels read - a new model's: made - on a worker; the arrays are the level's own and stay)
                std::vector<MeshLodAsk> asks;
                for (int lmi : P.lmi) { const game::LevelMesh& lm = E.world_.meshes[size_t(lmi)]; asks.push_back({ reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size() }); }
                P.job = std::async(std::launch::async, [asks]() { jobs::Background bg;
                    std::vector<MeshLods> out(asks.size());
                    for (size_t k = 0; k < asks.size(); ++k) out[k] = build_mesh_lods_cached(asks[k].verts, asks[k].vertex_count, asks[k].indices, asks[k].index_count);
                    return out; });
                P.t_ask = ps_now(); P.stage = Preparing;
                if (S.log) log::infof("[places] %s: reading (%.0f m off)", P.id.c_str(), double(d));
            }
            break;
        case Preparing:
            if (P.job.valid() && P.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) { P.lods = P.job.get(); P.next = 0; P.stage = Building; }
            break;
        case Building: {
            if (d > S.r_out) { give_back(E, P); break; }
            CPU_SCOPE("+place-load");
            bool any = false;
            GpuAsyncBatch upload_batch(E.device_, E.graphics_queue_, E.graphics_queue_family_);      // (mesh.h: this frame's parts in one submit - 2026-12-08)
            while (P.next < P.parts.size() && budget > 0 && (no_time || !loaded_one || !fb.spent())) {
                const size_t t = E.world_.meshes[size_t(P.lmi[P.next])].idx.size() / 3;
                if (load_part(E, P, P.next)) { any = true; loaded_one = true; }
                ++P.next;
                budget = budget > t ? budget - t : 0;
            }
            if (any) ++E.hw_gen_;
            if (P.next >= P.parts.size()) {
                P.lods.clear(); P.lods.shrink_to_fit();
                P.stage = In;
                log::infof("[places] %s is in: %zu parts, %zu triangles, %.0f ms after it was asked for (%.0f m off)", P.id.c_str(), P.parts.size(), P.tris, (ps_now() - P.t_ask) * 1000.0, double(d));
            }
            break; }
        case In:
            if (d > S.r_out) {
                give_back(E, P);
                log::infof("[places] %s given back (%.0f m off): its far version stands", P.id.c_str(), double(d));
            }
            break;
        }
    }
    if (S.log && E.frame_number_ % 600 == 0) {
        size_t in = 0, tris = 0;
        for (const Place& P : S.places) if (P.stage == In) { ++in; tris += P.tris; }
        log::infof("[places] %zu of %zu places whole (%zu triangles); streamed parts: %zu triangles whole, %zu as far versions", in, S.places.size(), tris, S.full_tris, S.far_tris);
    }
}

const VulkanEngine::CastleMeshGpu* VulkanEngine::PlaceStreamState::shown(VulkanEngine& E, size_t slot) {
    const CastleMeshGpu& g = E.castle_meshes_[slot];
    PlaceStreamState* S = E.pstream_;
    if (!S || slot >= S->far_ver.size()) return g.mesh.vertex_buffer ? &g : nullptr;
    const CastleMeshGpu& f = S->far_ver[slot];
    if (g.mesh.vertex_buffer) {
        // (made a moment ago: its far version stands until its ray-tracing structure is built - no frame without its shadow)
        if (S->fresh[slot] && f.mesh.vertex_buffer && g.blas && gpu_async_as_pending(uint64_t(g.blas))) return &f;
        S->fresh[slot] = 0;
        return &g;
    }
    return f.mesh.vertex_buffer ? &f : nullptr;
}

void VulkanEngine::PlaceStreamState::destroy(VulkanEngine& E) {
    if (!E.pstream_) return;
    PlaceStreamState& S = *E.pstream_;
    for (Place& P : S.places) if (P.job.valid()) P.job.wait();
    for (auto& r : S.retired) E.destroy_mesh_parts(r.second);
    E.destroy_mesh_parts(S.far_ver);
    delete E.pstream_;
    E.pstream_ = nullptr;
}

} // namespace vibe
