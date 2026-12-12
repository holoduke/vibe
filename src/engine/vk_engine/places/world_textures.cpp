// World texture array, HDR skybox, procedural terrain-material baking, and
// the FSR2 sampler swap. Owns the disk->GPU decode path (resolve_tex_path,
// the kWorldTexSpec table) and the photogrammetry PBR splat overrides.
// Split out of the old monolithic world.cpp (maintainability pass).

#include "engine/vk_engine/internal.h"
#include "engine/gltf_loader.h"
#include "engine/grass.h"
#include "engine/skybox.h"
#include "engine/terrain.h"
#include "engine/texture.h"
#include "engine/tex_format.h"
#include "engine/vk_engine/nheight.h"
#include "engine/mh_people.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <future>
#include "engine/jobs.h"
#include <limits>
#include <utility>
#include <vector>

// stb_image raw loader (implementation lives in skybox.cpp's TU) - used to
// AO-multiply the stylized-grass albedo before upload.
extern "C" {
    unsigned char* stbi_load(const char*, int*, int*, int*, int);
    void           stbi_image_free(void*);
    const char*    stbi_failure_reason(void);
}

namespace vibe {

// ---- the heights of the normal maps, in their own textures (vk_engine/nheight.h)
namespace nheight {
namespace {
Slot g_slot[kMaxSlots];
Slot g_white;
void kill(VkDevice device, VmaAllocator alloc, Slot& s) {
    if (s.view) vkDestroyImageView(device, s.view, nullptr);
    if (s.image) vmaDestroyImage(alloc, s.image, s.alloc);
    s = {};
}
}  // namespace
bool split_on() { static const bool off = std::getenv("VIBE_NO_HEIGHT_SPLIT") != nullptr; return !off; }      // VIBE_NO_HEIGHT_SPLIT=1: the normal maps keep their height in the alpha (one RGBA8 / BC7 map, as before 2026-12-05)
std::string label_for(const char* normal_label) {
    std::string l = normal_label ? normal_label : "";
    if (const size_t p = l.rfind("normal"); p != std::string::npos) return l.replace(p, 6, "relief");
    if (l.size() >= 2 && l.compare(l.size() - 2, 2, "_n") == 0) return l.replace(l.size() - 2, 2, "_relief");
    return l + "_relief";
}
Slot put(int slot, Slot s) {
    if (slot < 0 || slot >= kMaxSlots) return s;
    const Slot old = g_slot[slot];
    g_slot[slot] = s;
    return old;
}
Slot get(int slot) { return slot >= 0 && slot < kMaxSlots ? g_slot[slot] : Slot{}; }
void set(int slot, Slot s) { if (slot >= 0 && slot < kMaxSlots) g_slot[slot] = s; }
void ensure_white(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family) {
    if (g_white.view) return;
    const unsigned char white[4] = { 255, 255, 255, 255 };
    Texture2D t = upload_texture_from_pixels(device, alloc, queue, queue_family, white, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, "height/none", false);
    if (t.ok) g_white = { t.image, t.alloc, t.view };
}
void write(VkDevice device, VkDescriptorSet set, VkSampler sampler, int count) {
    count = std::min(count, kMaxSlots);
    std::vector<VkDescriptorImageInfo> infos(static_cast<size_t>(count));
    for (int k = 0; k < count; ++k) {
        const Slot* sl = g_slot + k;
        VkDescriptorImageInfo& info = infos.at(size_t(k));
        info.sampler = sampler;
        info.imageView = sl->view ? sl->view : g_white.view;
        info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    if (!g_white.view) return;
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set; w.dstBinding = kBinding; w.descriptorCount = uint32_t(count);
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = infos.data();
    vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
}
void destroy(VkDevice device, VmaAllocator alloc) {
    for (Slot& s : g_slot) kill(device, alloc, s);
    kill(device, alloc, g_white);
}
uint64_t bytes(VmaAllocator alloc) {
    uint64_t b = 0;
    for (const Slot& s : g_slot) if (s.alloc) { VmaAllocationInfo info{}; vmaGetAllocationInfo(alloc, s.alloc, &info); b += info.size; }
    return b;
}
}  // namespace nheight

void VulkanEngine::init_skybox() {
    // EXR first — keeps real sun radiance so the bloom pass naturally produces
    // a glaring sun disc. Falls back to the LDR JPG if EXR is missing or
    // tinyexr can't decode it. Engine is invoked from build/ on Windows but
    // from the project root in CI, so probe both.
    static const char* kSkyboxCandidates[] = {
        "assets/sky/MorningSkyHDRI002B_4K_HDR.exr",
        "../assets/sky/MorningSkyHDRI002B_4K_HDR.exr",
        "../../assets/sky/MorningSkyHDRI002B_4K_HDR.exr",
        "assets/sky/MorningSkyHDRI002B_4K_TONEMAPPED.jpg",
        "../assets/sky/MorningSkyHDRI002B_4K_TONEMAPPED.jpg",
        "../../assets/sky/MorningSkyHDRI002B_4K_TONEMAPPED.jpg",
    };
    for (const char* path : kSkyboxCandidates) {
        skybox_ = load_skybox(device_, allocator_, graphics_queue_,
                              graphics_queue_family_, path);
        if (skybox_.image != VK_NULL_HANDLE) break;
    }
    if (skybox_.image == VK_NULL_HANDLE) {
        log::info("[skybox] no asset loaded — creating 1x1 placeholder so the "
                  "compose descriptor stays bound");
        // Build a 1x1 black image manually (cheap fallback).
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_SRGB;
        ici.extent = { 1, 1, 1 };
        ici.mipLevels = 1; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci,
                                 &skybox_.image, &skybox_.alloc, nullptr),
                 "skybox dummy image");

        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = skybox_.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8G8B8A8_SRGB;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.baseMipLevel = 0; vci.subresourceRange.levelCount = 1;
        vci.subresourceRange.baseArrayLayer = 0; vci.subresourceRange.layerCount = 1;
        vk_check(vkCreateImageView(device_, &vci, nullptr, &skybox_.view),
                 "skybox dummy view");

        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_LINEAR; si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &skybox_.sampler),
                 "skybox dummy sampler");

        skybox_.width = 1; skybox_.height = 1;
        skybox_.sun_direction = glm::vec3(0.45f, 0.7f, 0.55f);

        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                                [&](VkCommandBuffer cb) {
            vkinit::transition_image(cb, skybox_.image,
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        });
    } else {
        // Real asset loaded — sync the directional-light angles to the
        // brightest pixel in the panorama so cast shadows match the visible
        // sun.
        glm::vec3 d = glm::normalize(skybox_.sun_direction);
        float pitch_deg = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
        float yaw_deg = glm::degrees(std::atan2(d.x, d.z));
        rt_.sun_pitch_deg = pitch_deg;
        rt_.sun_yaw_deg = yaw_deg;
        log::infof("[skybox] sun synced to UI: pitch=%.1f° yaw=%.1f°",
                   pitch_deg, yaw_deg);
    }
}

void VulkanEngine::destroy_skybox_resources() {
    destroy_skybox(device_, allocator_, skybox_);
}

// Resolve "assets/tex/<tail>" trying the three roots the engine
// supports (build/, ../, ../../). Shared between the early-kickoff
// decode path and the in-init upload path so the two see the same
// resolved files.
static std::string resolve_tex_path(const std::string& tail) {
    const std::string roots[] = {
        "assets/tex/" + tail,
        "../assets/tex/" + tail,
        "../../assets/tex/" + tail,
    };
    for (const std::string& p : roots) {
        if (texture_file_exists(p)) return p;   // (or its packed copy: a release)
    }
    return std::string();
}

// Canonical list of the file-loaded world textures. Kept here so the
// early-kickoff decode and the in-init upload walk the same indices.
namespace {
struct WorldTexSpec {
    const char* color_jpg;
    const char* normal_jpg;
};
const WorldTexSpec kWorldTexSpecs[] = {
    { "Ground054/Ground054_2K-JPG_Color.jpg",
      "Ground054/Ground054_2K-JPG_NormalGL.jpg" },
    { "Bricks078/Bricks078_8K-JPG_Color.jpg",
      "Bricks078/Bricks078_8K-JPG_NormalGL.jpg" },
    { "Wood048/Wood048_2K-JPG_Color.jpg",
      "Wood048/Wood048_2K-JPG_NormalGL.jpg" },
    { "Metal042A/Metal042A_2K-JPG_Color.jpg",
      "Metal042A/Metal042A_2K-JPG_NormalGL.jpg" },
    { "PaintedBricks001/PaintedBricks001_8K-JPG_Color.jpg",
      "PaintedBricks001/PaintedBricks001_8K-JPG_NormalGL.jpg" },
    { "Tiles130/Tiles130_8K-JPG_Color.jpg",
      "Tiles130/Tiles130_8K-JPG_NormalGL.jpg" },
    { "Tiles074/Tiles074_8K-JPG_Color.jpg",
      "Tiles074/Tiles074_8K-JPG_NormalGL.jpg" },
};
const char* kWorldSpomPaths[] = {
    "Bricks078/Bricks078_SSDM.png",                  // (tools/textures/make_ssdm_heights.py: joint 0, stone top 1)
    "PaintedBricks001/PaintedBricks001_8K-JPG_Displacement.jpg",
    "Tiles130/Tiles130_SSDM.png",                    // (the same)
    "Tiles074/Tiles074_8K-JPG_Displacement.jpg",
};
}  // namespace

void VulkanEngine::start_world_texture_decodes() {
    tex_stream_opt_in();        // (which textures start with their small levels only: tex_stream_gpu.cpp)
    // The 4K HDR sky decode (~0.4 s) overlaps world generation too.
    skybox_prefetch("assets/sky/MorningSkyHDRI002B_4K_HDR.exr");
    // Resolve paths NOW on the main thread (filesystem access is fast)
    // so the worker threads only do JPG decode. paths[i] empty => skip.
    std::vector<std::string> paths;
    paths.reserve(VulkanEngine::kFileTextureCount * 2);
    for (int i = 0; i < VulkanEngine::kFileTextureCount; ++i) {
        paths.push_back(resolve_tex_path(kWorldTexSpecs[i].color_jpg));
        paths.push_back(resolve_tex_path(kWorldTexSpecs[i].normal_jpg));
    }
    world_tex_decode_handle_ = start_background_decode(paths);

    std::vector<std::string> spom_paths;
    spom_paths.reserve(4);
    for (int i = 0; i < 4; ++i) {
        spom_paths.push_back(resolve_tex_path(kWorldSpomPaths[i]));
    }
    world_spom_decode_handle_ = start_background_decode(spom_paths);
}

void VulkanEngine::init_textures() {
    leaf_prep_start();       // (the leaf atlas + the tree impostors, on a worker: taken in load_foliage_textures)
    auto wtm_ = [t_prev = std::chrono::steady_clock::now()](int line) mutable {
        static const bool li = std::getenv("VIBE_LOG_INIT") != nullptr;
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - t_prev).count();
        t_prev = now;
        if (li && ms > 30.0) log::infof("[tex-step] up to line %d: %.0f ms", line, ms);
    };
#define TTM() wtm_(__LINE__)
    {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.anisotropyEnable = VK_FALSE;
        // VK_LOD_CLAMP_NONE lets the sampler pick from the entire mip chain
        // texture.cpp generates — eliminates far-distance moiré and halves
        // average sample bandwidth on receding floors/walls.
        si.maxLod = VK_LOD_CLAMP_NONE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &texture_sampler_),
                 "texture sampler");
    } TTM();

    auto resolve_path = [](const std::string& tail) -> std::string {
        const std::string roots[] = {
            "assets/tex/" + tail,
            "../assets/tex/" + tail,
            "../../assets/tex/" + tail,
        };
        for (const std::string& p : roots) {
            if (texture_file_exists(p)) return p;   // (or its packed copy: a release)
        }
        return std::string();
    };
    auto probe = [&](const std::string& tail, VkFormat fmt) -> TextureSlot {
        std::string p = resolve_path(tail);
        if (!p.empty()) {
            Texture2D r = upload_texture_from_file(
                device_, allocator_, graphics_queue_,
                graphics_queue_family_, p, fmt);
            if (r.ok) {
                TextureSlot s{};
                s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                return s;
            }
        }
        log::warnf("[texture] %s missing on every probe path", tail.c_str());
        return {};
    };
    // Parallel-decode helper: kicks off N JPG decodes on worker threads,
    // then serialises the GPU uploads on the calling (graphics-queue)
    // thread. Wall-clock for init drops from sum(decode+upload) to
    // max(decode) + sum(upload) — ~5× on 8K JPGs with 8 CPU cores.
    auto probe_parallel = [&](const std::vector<std::pair<std::string, VkFormat>>& items,
                              std::vector<TextureSlot>& out) {
        out.assign(items.size(), {});
        std::vector<std::string> paths(items.size());
        for (size_t i = 0; i < items.size(); ++i) {
            paths[i] = resolve_path(items[i].first);
        }
        std::vector<std::future<TextureCpuPixels>> futs(items.size());
        for (size_t i = 0; i < items.size(); ++i) {
            if (paths[i].empty()) continue;
            futs[i] = std::async(std::launch::async,
                                  decode_texture_pixels, paths[i]);
        }
        for (size_t i = 0; i < items.size(); ++i) {
            if (paths[i].empty()) {
                log::warnf("[texture] %s missing on every probe path",
                            items[i].first.c_str());
                continue;
            }
            TextureCpuPixels cpu = futs[i].get();
            if (!cpu.loaded()) {
                log::warnf("[texture] %s decode failed",
                            items[i].first.c_str());
                continue;
            }
            Texture2D r = upload_decoded_pixels(device_, allocator_,
                                                  graphics_queue_,
                                                  graphics_queue_family_,
                                                  std::move(cpu),
                                                  items[i].second);
            if (r.ok) {
                TextureSlot s{};
                s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                out[i] = s;
            }
        }
    };

    struct Spec {
        const char* name;
        const char* color_jpg;
        const char* normal_jpg;
    };
    // Index → category. Indices ALSO match what level.cpp / spawn_random_box
    // pass into Brush::tex_albedo, so reordering here means reordering there.
    const Spec specs[] = {
        { "Ground054",         "Ground054/Ground054_2K-JPG_Color.jpg",
                               "Ground054/Ground054_2K-JPG_NormalGL.jpg" },
        { "Bricks078",         "Bricks078/Bricks078_8K-JPG_Color.jpg",
                               "Bricks078/Bricks078_8K-JPG_NormalGL.jpg" },
        { "Wood048",           "Wood048/Wood048_2K-JPG_Color.jpg",
                               "Wood048/Wood048_2K-JPG_NormalGL.jpg" },
        { "Metal042A",         "Metal042A/Metal042A_2K-JPG_Color.jpg",
                               "Metal042A/Metal042A_2K-JPG_NormalGL.jpg" },
        { "PaintedBricks001",  "PaintedBricks001/PaintedBricks001_8K-JPG_Color.jpg",
                               "PaintedBricks001/PaintedBricks001_8K-JPG_NormalGL.jpg" },
        { "Tiles130",          "Tiles130/Tiles130_8K-JPG_Color.jpg",
                               "Tiles130/Tiles130_8K-JPG_NormalGL.jpg" },
        { "Tiles074",          "Tiles074/Tiles074_8K-JPG_Color.jpg",
                               "Tiles074/Tiles074_8K-JPG_NormalGL.jpg" },
    };

    static_assert(sizeof(specs) / sizeof(specs[0]) == kFileTextureCount,
                  "specs[] must list exactly the file-loaded textures");
    // Albedos go through an sRGB sampler so the GPU does the gamma decode
    // automatically; normals stay UNORM (linear-space, already in [0,1]).
    // Decodes were kicked off in start_world_texture_decodes() BEFORE
    // init_world ran, so they overlapped with the 6-second terrain mesh
    // upload + chunk build. By the time we walk the futures here the
    // decode work is typically already done and only the serial uploads
    // remain — saves another ~1s over the pure-batched approach.
    {
        std::vector<TextureCpuPixels> cpu =
            finish_background_decode(world_tex_decode_handle_);
        world_tex_decode_handle_ = {};
        for (int i = 0; i < kFileTextureCount; ++i) {
            const int ci = i * 2 + 0, ni = i * 2 + 1;
            // Re-do the path probe-log on miss so users still see which
            // file was missing.
            if (cpu.size() <= static_cast<size_t>(ni) ||
                !cpu[ci].loaded()) {
                log::warnf("[texture] %s missing on every probe path",
                            specs[i].color_jpg);
            } else {
                Texture2D r = upload_decoded_pixels(device_, allocator_,
                                                     graphics_queue_,
                                                     graphics_queue_family_,
                                                     std::move(cpu[ci]),
                                                     VK_FORMAT_R8G8B8A8_SRGB);
                if (r.ok) {
                    TextureSlot s{};
                    s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                    albedo_textures_[i] = s;
                }
            }
            if (cpu.size() <= static_cast<size_t>(ni) ||
                !cpu[ni].loaded()) {
                log::warnf("[texture] %s missing on every probe path",
                            specs[i].normal_jpg);
            } else {
                Texture2D r = upload_decoded_pixels(device_, allocator_,
                                                     graphics_queue_,
                                                     graphics_queue_family_,
                                                     std::move(cpu[ni]),
                                                     VK_FORMAT_R8G8B8A8_UNORM);
                if (r.ok) {
                    TextureSlot s{};
                    s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                    normal_textures_[i] = s;
                }
            }
        }
    } TTM();
    // Slots 7-11: procedurally-baked seamless terrain materials.
    bake_terrain_materials(); TTM();

    // SPOM displacement maps — bound to cube.frag as sampler2D u_height[5].
    // Order MUST match cube.frag's height_idx_for_albedo() switch:
    //   [0] Bricks078         (albedo idx 1) — castle outer walls
    //   [1] PaintedBricks001  (albedo idx 4) — keep walls
    //   [2] Tiles130          (albedo idx 5) — courtyard floor
    //   [3] Tiles074          (albedo idx 6) — keep interior floor
    //   [4] stylized-grass1 (albedo idx kTexGrass / 8) -- terrain grass
    //                       band material (ground under blades); also
    //                       sampled by .tese for vertex displacement
    //                       on the grass band.
    // Displacement maps — already decoded during init_world by the
    // early-kickoff handle. Just upload the finished CPU buffers.
    {
        std::vector<TextureCpuPixels> cpu =
            finish_background_decode(world_spom_decode_handle_);
        world_spom_decode_handle_ = {};
        for (int i = 0; i < 4; ++i) {
            if (cpu.size() <= static_cast<size_t>(i) || !cpu[i].loaded()) {
                log::warnf("[texture] %s missing on every probe path",
                            kWorldSpomPaths[i]);
                continue;
            }
            Texture2D r = upload_decoded_pixels(device_, allocator_,
                                                  graphics_queue_,
                                                  graphics_queue_family_,
                                                  std::move(cpu[i]),
                                                  VK_FORMAT_R8G8B8A8_UNORM);
            if (r.ok) {
                TextureSlot s{};
                s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                spom_height_textures_[i] = s;
            }
        }
    } TTM();

    // Stylized-grass texture set (assets/stylized_grass/...). Used as the
    // ground beneath where grass blades grow -- replaces the procedurally
    // baked grass at slot kTexGrass (8). Feeds:
    //   - cube.frag's is_terrain splat path (per-texel grass detail under
    //     the blades) via albedo_textures_[8] + normal_textures_[8].
    //   - cube.frag's per-pixel SPOM displacement in the is_terrain block
    //     and terrain_tess.tese's vertex displacement, both via
    //     spom_height_textures_[4] (height_idx_for_albedo returns 4 for
    //     albedo idx 8).
    // The albedo is multiplied by the AO map at load time to bake in the
    // crevice darkening before sampling (no extra texture binding, no
    // per-frame ALU). Paths probed under multiple roots so the engine
    // runs from build/ (Windows) or the project root (CI) alike.
    auto resolve_grass_path = [&](const char* tail) -> std::string {
        const std::string roots[] = {
            std::string("assets/stylized_grass/stylized-grass1-bl/") + tail,
            std::string("../assets/stylized_grass/stylized-grass1-bl/") + tail,
            std::string("../../assets/stylized_grass/stylized-grass1-bl/") + tail,
        };
        for (const std::string& p : roots) {
            if (texture_file_exists(p)) return p;   // (or its packed copy: a release)
        }
        return std::string();
    };
    auto probe_grass = [&](const char* tail, VkFormat fmt) -> TextureSlot {
        std::string p = resolve_grass_path(tail);
        if (!p.empty()) {
            Texture2D r = upload_texture_from_file(
                device_, allocator_, graphics_queue_,
                graphics_queue_family_, p, fmt);
            if (r.ok) {
                TextureSlot s{};
                s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                return s;
            }
        }
        log::warnf("[texture] stylized-grass %s missing on every probe path",
                   tail);
        return {};
    };
    // Build the AO-multiplied albedo CPU-side. stbi_load is brought in by
    // texture.cpp's TU; the prototypes are re-declared at file scope above
    // to avoid pulling stb_image.h into world.cpp.
    TextureSlot sg_alb{};
    {
        std::string alb_path = resolve_grass_path("stylized-grass1_albedo.png");
        std::string ao_path  = resolve_grass_path("stylized-grass1_ao.png");
        if (!alb_path.empty()) {
            int aw = 0, ah = 0, ac = 0;
            unsigned char* alb_px = stbi_load(alb_path.c_str(),
                                              &aw, &ah, &ac, 4);
            if (alb_px) {
                int ow = 0, oh = 0, oc = 0;
                unsigned char* ao_px = ao_path.empty()
                    ? nullptr
                    : stbi_load(ao_path.c_str(), &ow, &oh, &oc, 4);
                // Multiply RGB by AO.r. If the AO map size differs from
                // the albedo (it shouldn't with this asset, but be safe)
                // use nearest sampling rather than skipping the AO bake.
                if (ao_px) {
                    for (int y = 0; y < ah; ++y) {
                        int ay = (oh > 0) ? (y * oh / ah) : 0;
                        for (int x = 0; x < aw; ++x) {
                            int ax = (ow > 0) ? (x * ow / aw) : 0;
                            int ai = (y  * aw + x ) * 4;
                            int oi = (ay * ow + ax) * 4;
                            unsigned int ao = ao_px[oi]; // R channel
                            // gamma-aware-ish: AO maps are usually linear,
                            // so multiply straight on the sRGB-encoded
                            // albedo. Slightly stronger than linear-space
                            // would be, which matches the artistic intent
                            // (deepen the crevices).
                            for (int c = 0; c < 3; ++c) {
                                unsigned int v = alb_px[ai + c];
                                alb_px[ai + c] =
                                    static_cast<unsigned char>((v * ao) / 255U);
                            }
                        }
                    }
                    stbi_image_free(ao_px);
                }
                Texture2D r = upload_texture_from_pixels(
                    device_, allocator_, graphics_queue_,
                    graphics_queue_family_, alb_px, aw, ah,
                    VK_FORMAT_R8G8B8A8_SRGB, "stylized-grass1_albedo*AO");
                stbi_image_free(alb_px);
                if (r.ok) {
                    sg_alb.image = r.image;
                    sg_alb.alloc = r.alloc;
                    sg_alb.view  = r.view;
                }
            } else {
                log::warnf("[texture] stylized-grass albedo decode failed");
            }
        } else {
            log::warnf("[texture] stylized-grass albedo missing on every probe path");
        }
    } TTM();
    TextureSlot sg_nrm = probe_grass(
        "stylized-grass1_normal-ogl.png", VK_FORMAT_R8G8B8A8_UNORM);
    TextureSlot sg_h   = probe_grass(
        "stylized-grass1_height.png",     VK_FORMAT_R8G8B8A8_UNORM);
    // Swap the procedural-grass slot for the stylized-grass albedo/normal.
    // The procedural bake just ran above, so destroy its slot-8 image to
    // avoid leaking before overwriting. If the disk asset failed to load
    // (probe miss) we keep the procedural fallback intact.
    auto kill_slot = [&](TextureSlot& s) {
        if (s.image) texture_upload_batch_sync(device_, allocator_, graphics_queue_);   // may be mid-upload
        if (s.view)  vkDestroyImageView(device_, s.view, nullptr);
        if (s.image) vmaDestroyImage(allocator_, s.image, s.alloc);
        s = {};
    };
    if (sg_alb.image) {
        kill_slot(albedo_textures_[kTexGrass]);
        albedo_textures_[kTexGrass] = sg_alb;
    } TTM();
    if (sg_nrm.image) {
        kill_slot(normal_textures_[kTexGrass]);
        normal_textures_[kTexGrass] = sg_nrm;
    } TTM();
    // SPOM slot 4 is the stylized-grass height. Always populated; cube.frag's
    // height_idx_for_albedo() returns 4 for albedo idx kTexGrass, and the
    // .tese reads it through u_height[4] for vertex displacement.
    spom_height_textures_[4] = sg_h;

    // Restore the rocky-rugged-terrain PNG on the ROCK slot (kTexRock).
    // The user originally asked for this asset; the earlier integration
    // put it on the grass slot and the stylized-grass swap replaced it.
    // Rocky terrain (cliffs / steep slopes) is the natural home for a
    // realistic rock texture, so we overwrite the procedural rock slot
    // with the PNGs. Probes follow the same multi-root pattern as
    // probe_grass so the engine still finds them from build/ or root.
    auto resolve_rock_path = [&](const char* tail) -> std::string {
        const std::string roots[] = {
            std::string("assets/rocky_terrain/rocky-rugged-terrain-bl/") + tail,
            std::string("../assets/rocky_terrain/rocky-rugged-terrain-bl/") + tail,
            std::string("../../assets/rocky_terrain/rocky-rugged-terrain-bl/") + tail,
        };
        for (const std::string& p : roots) {
            if (texture_file_exists(p)) return p;   // (or its packed copy: a release)
        }
        return std::string();
    };
    auto probe_rock = [&](const char* tail, VkFormat fmt) -> TextureSlot {
        std::string p = resolve_rock_path(tail);
        if (!p.empty()) {
            Texture2D r = upload_texture_from_file(
                device_, allocator_, graphics_queue_,
                graphics_queue_family_, p, fmt);
            if (r.ok) {
                TextureSlot s{};
                s.image = r.image; s.alloc = r.alloc; s.view = r.view;
                return s;
            }
        }
        log::warnf("[texture] rocky-rugged %s missing on every probe path",
                   tail);
        return {};
    };
    TextureSlot rr_alb = probe_rock(
        "rocky-rugged-terrain_1_albedo.png",    VK_FORMAT_R8G8B8A8_SRGB);
    TextureSlot rr_nrm = probe_rock(
        "rocky-rugged-terrain_1_normal-ogl.png", VK_FORMAT_R8G8B8A8_UNORM);
    TextureSlot rr_h   = probe_rock(
        "rocky-rugged-terrain_1_height.png",    VK_FORMAT_R8G8B8A8_UNORM);
    // SPOM slot 5 = rocky-rugged height. Lets the tess displacement +
    // per-pixel SPOM bump where the visible STONES are (not where the
    // grass-height noise wanted them).
    if (rr_h.image) {
        kill_slot(spom_height_textures_[5]);
        spom_height_textures_[5] = rr_h;
    } TTM();
    // Rocky-rugged goes into the GRASS-BAND NON-MASK FALLBACK slot
    // (kTexProcGrass / slot 12). cube.frag's grass splat lerps:
    //   grass_mask = 1  -> kTexGrass slot 8  (stylized green grass)
    //   grass_mask = 0  -> kTexProcGrass slot 12 (now rocky-rugged)
    // So on the green terrain band, areas without grass blades read
    // as rocky ground -- which is what the user wants visible.
    // Cliffs / steep slopes keep the procedural rock at kTexRock.
    if (rr_alb.image) {
        kill_slot(albedo_textures_[kTexProcGrass]);
        albedo_textures_[kTexProcGrass] = rr_alb;
    } TTM();
    if (rr_nrm.image) {
        kill_slot(normal_textures_[kTexProcGrass]);
        normal_textures_[kTexProcGrass] = rr_nrm;
    } TTM();

    load_terrain_pbr_overrides(); TTM();
    load_foliage_textures(); TTM();
}

// ----------------------------------------------------------------------
// AAA-terrain Phase 1: real photogrammetry PBR sets over the procedural
// bakes. For each splat layer, assets/terrain_pbr/<Name>/ holds an
// ambientCG 2K-JPG set; we bake AO into the albedo at load (same trick
// as the stylized-grass path) and pack Displacement into the normal
// map's ALPHA — cube.frag's rock POM reads height from
// u_normal[kMatRock].a, so every layer that ships displacement gets
// parallax-capable normals for free. Missing sets leave the procedural
// bake in place (probe-and-fallback like every other asset).
// Foliage textures (assets/foliage): the leaf / needle card atlas (RGBA,
// alpha = coverage) and tree bark. The bark ships as albedo only; its
// The vegetation cover map (see load_foliage_textures): 2048 x 2048 RGBA8.
std::vector<unsigned char> VulkanEngine::bake_veg_shade_pixels() const {
    const int N = 2048;
    std::vector<float> cov(size_t(N) * N, 0.0f);
    std::vector<float> con(size_t(N) * N, 0.0f);     // (the conifers' crowns alone, unblurred: G - the debris under them, tuft_place.comp)
    for (const VegInstance& vi : veg_inst_cpu_) {
        const size_t a = size_t(vi.rot_arch_phase.y + 0.5f);
        if (a >= veg_arch_.size() || vi.pos_scale.w <= 0.0f) continue;
        const int sp = veg_arch_[a].species;
        if (sp > 2) continue;                                   // rocks cast no litter
        const float r = std::max(veg_arch_[a].radius * vi.pos_scale.w * (sp == 2 ? 1.25f : 0.95f), 1.0f);
        const float k = sp == 2 ? 0.55f : 1.0f;
        const float cx = vi.pos_scale.x + 1024.0f, cz = vi.pos_scale.z + 1024.0f;
        const int x0 = std::max(0, int(cx - r)), x1 = std::min(N - 1, int(cx + r) + 1);
        const int z0 = std::max(0, int(cz - r)), z1 = std::min(N - 1, int(cz + r) + 1);
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                const float dx = (float(x) + 0.5f - cx) / r, dz = (float(z) + 0.5f - cz) / r;
                const float d2 = dx * dx + dz * dz;
                if (d2 >= 1.0f) continue;
                const float w = (1.0f - d2) * (1.0f - d2) * k;
                float& c = cov[size_t(z) * N + size_t(x)];
                c = 1.0f - (1.0f - c) * (1.0f - w);             // overlapping crowns add up, never past 1
                if (sp == 0) { float& q = con[size_t(z) * N + size_t(x)]; q = 1.0f - (1.0f - q) * (1.0f - w); }
            }
    }
    // Two box blurs of 2 m: soft outer borders.
    std::vector<float> tmp(cov.size());
    for (int pass = 0; pass < 2; ++pass) {
        for (int z = 0; z < N; ++z)
            for (int x = 0; x < N; ++x) {
                float sum = 0.0f;
                for (int k = -2; k <= 2; ++k) sum += cov[size_t(z) * N + size_t(std::clamp(x + k, 0, N - 1))];
                tmp[size_t(z) * N + size_t(x)] = sum * 0.2f;
            }
        for (int z = 0; z < N; ++z)
            for (int x = 0; x < N; ++x) {
                float sum = 0.0f;
                for (int k = -2; k <= 2; ++k) sum += tmp[size_t(std::clamp(z + k, 0, N - 1)) * N + size_t(x)];
                cov[size_t(z) * N + size_t(x)] = sum * 0.2f;
            }
    }
    std::vector<unsigned char> px(size_t(N) * N * 4);
    for (size_t i = 0; i < cov.size(); ++i) {
        const unsigned char v = static_cast<unsigned char>(std::clamp(cov[i], 0.0f, 1.0f) * 255.0f + 0.5f);
        px[i * 4] = px[i * 4 + 2] = v; px[i * 4 + 3] = 255;
        px[i * 4 + 1] = static_cast<unsigned char>(std::clamp(con[i], 0.0f, 1.0f) * 255.0f + 0.5f);    // (G: conifers; the readers of the cover read R)
    }
    return px;
}

// After the vegetation was re-planted (editor): bake again and swap the texture in.
// The caller has waited for the device to be idle.
void VulkanEngine::rebake_veg_shade() {
    if (veg_inst_cpu_.empty() || !scene_desc_set_) return;
    const std::vector<unsigned char> px = bake_veg_shade_pixels();
    Texture2D t = upload_texture_from_pixels(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                             px.data(), 2048, 2048, VK_FORMAT_R8G8B8A8_UNORM, "veg_shade");
    if (!t.ok) return;
    texture_upload_batch_sync(device_, allocator_, graphics_queue_);
    TextureSlot old = albedo_textures_[kTexVegShade];
    albedo_textures_[kTexVegShade] = { t.image, t.alloc, t.view };
    VkDescriptorImageInfo ii{ texture_sampler_, t.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = scene_desc_set_; w.dstBinding = 3; w.dstArrayElement = uint32_t(kTexVegShade); w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    if (old.view) vkDestroyImageView(device_, old.view, nullptr);
    if (old.image) vmaDestroyImage(allocator_, old.image, old.alloc);
}

// normal map (height in alpha) is derived from the luminance.
namespace {
std::string foliage_path(const std::string& tail) {
    for (const std::string& p : { "assets/foliage/" + tail, "../assets/foliage/" + tail, "../../assets/foliage/" + tail }) {
        std::ifstream f(p);
        if (f.good()) return p;
    }
    return std::string();
}
// The leaf atlas as it is uploaded, and the tree impostors baked from it (see load_foliage_textures).
struct LeafPrep { std::vector<unsigned char> wide; int w = 0, h = 0; VegImpostorAtlas ia; double bake_ms = 0.0; };
std::future<LeafPrep> g_leaf_prep;
std::future<LeafPrep> g_leaf_sheet;      // the sheet alone, begun at the game's start (early_texture_prep)
template <class Arch> LeafPrep leaf_prep_make(const Arch* arch) {
    LeafPrep r;
    bool have = false;
    if (arch && g_leaf_sheet.valid()) { r = g_leaf_sheet.get(); have = true; }
    int w = 0, h = 0, c = 0;
    const std::string p = foliage_path("leaf_atlas.png");
    unsigned char* px0 = (have || p.empty()) ? nullptr : ::stbi_load(p.c_str(), &w, &h, &c, 4);
    if (px0) {
        // TWO SHEETS SIDE BY SIDE (2026-11-29): the first (cells 0..3: oak, spruce, birch,
        // pine) and leaf_atlas2.png (4..7: maple, larch, willow, larch; tools/foliage/
        // make_leaf_atlas2.py) - without the second its half is the first again.
        r.wide.resize(size_t(w) * 2 * size_t(h) * 4);
        {
            int w2 = 0, h2 = 0, c2 = 0;
            unsigned char* p2 = nullptr;
            if (const std::string q = foliage_path("leaf_atlas2.png"); !q.empty()) p2 = ::stbi_load(q.c_str(), &w2, &h2, &c2, 4);
            const bool ok2 = p2 && w2 == w && h2 == h;
            for (int y = 0; y < h; ++y) {
                std::memcpy(&r.wide[size_t(y) * size_t(w) * 8], px0 + size_t(y) * size_t(w) * 4, size_t(w) * 4);
                std::memcpy(&r.wide[size_t(y) * size_t(w) * 8 + size_t(w) * 4], (ok2 ? p2 : px0) + size_t(y) * size_t(w) * 4, size_t(w) * 4);
            }
            if (p2) ::stbi_image_free(p2);
        }
        ::stbi_image_free(px0);
        unsigned char* px = r.wide.data();
        w *= 2;
        // The colour of the leaves is carried out into the empty texels round them (24 texels, a
        // pass each). The picture's empty parts are grey; filtering and the smaller mips
        // mixed that grey into every leaf's edge, and a crown against the sky had a dark
        // grey fringe (the owner's "gray borders"). The coverage (alpha) is not touched.
        // (A pass reads only texels filled by the passes before it and writes only empty ones:
        //  its rows are done side by side on the workers.)
        {
            const size_t n = size_t(w) * size_t(h);
            std::vector<unsigned char> filled(n), next_f(n);
            for (size_t i = 0; i < n; ++i) filled[i] = px[i * 4 + 3] >= 96 ? 1 : 0;
            const int cw = w / 4, ch = h / 2;
            for (int pass = 0; pass < 24; ++pass) {
                next_f = filled;
                jobs::parallel_for(h, 64, [&](int y_begin, int y_end) {
                    for (int y = y_begin; y < y_end; ++y) {
                        const int y0 = y / ch * ch;
                        for (int x = 0; x < w; ++x) {
                            const size_t i = size_t(y) * size_t(w) + size_t(x);
                            if (filled[i]) continue;
                            int cr = 0, cg = 0, cb = 0, cn = 0;
                            // (within the leaf's own quarter of the atlas: no colour from the next species)
                            const int x0 = x / cw * cw;
                            for (int k = 0; k < 4; ++k) {
                                const int xx = x + (k == 0) - (k == 1), yy = y + (k == 2) - (k == 3);
                                if (xx < x0 || yy < y0 || xx >= x0 + cw || yy >= y0 + ch) continue;
                                const size_t j = size_t(yy) * size_t(w) + size_t(xx);
                                if (!filled[j]) continue;
                                cr += px[j * 4]; cg += px[j * 4 + 1]; cb += px[j * 4 + 2]; ++cn;
                            }
                            if (!cn) continue;
                            // (a little darker with every texel out: what lies between the leaves is their own colour in shade)
                            px[i * 4] = static_cast<unsigned char>(cr * 94 / (cn * 100)); px[i * 4 + 1] = static_cast<unsigned char>(cg * 95 / (cn * 100)); px[i * 4 + 2] = static_cast<unsigned char>(cb * 94 / (cn * 100));
                            next_f[i] = 1;
                        }
                    }
                });
                filled.swap(next_f);
            }
        }
        r.w = w; r.h = h;
    }
    if (arch && !arch->empty()) {
        const auto t0 = std::chrono::steady_clock::now();
        r.ia = bake_veg_impostors(*arch, r.wide.empty() ? nullptr : r.wide.data(), r.w, r.h);
        r.bake_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return r;
}
// The buildings' textures: read, and their normal maps made (load_foliage_textures uploads them).
struct OT { const char* file; float strength; };
        // (and the jeep's: its paint and its seat canvas - assets/jeep/tex/)
        // (and the service station's six: assets/gasstation/tex/)
        // (and the rooms' five: assets/airfield/tex/)
const OT ot[19] = { { "corten", 2.6f }, { "oak", 1.6f }, { "floor", 0.7f }, { "board", 3.2f }, { "fabric", 3.0f },
                           { "../../jeep/tex/paint", 1.1f }, { "../../jeep/tex/canvas", 2.6f }, { "screens", 0.0f },
                            { "../../gasstation/tex/brick", 3.0f }, { "../../gasstation/tex/asphalt", 2.2f }, { "../../gasstation/tex/checker", 0.5f },
                            { "../../gasstation/tex/cladding", 2.4f }, { "../../gasstation/tex/pavers", 2.6f }, { "../../gasstation/tex/subway", 1.4f },
                            { "../../airfield/tex/plaster", 1.2f }, { "../../airfield/tex/ceiling", 3.0f }, { "../../airfield/tex/leather", 2.6f },
                            { "../../airfield/tex/metal", 1.0f }, { "../../airfield/tex/laminate", 1.0f } };
        // (Each was read, and its normal map made, one after the other: 1.6 s. Now six at a time
        //  on the workers; the uploads stay in order on this thread.)
struct OTex { unsigned char* px = nullptr; int w = 0, h = 0; std::vector<unsigned char> nrm; };
OTex office_tex_make(int k) {
            OTex r;
            const std::string p = foliage_path(std::string("../office/tex/") + ot[k].file + ".png");
            if (p.empty()) return r;
            int w = 0, h = 0, c = 0;
            unsigned char* px = ::stbi_load(p.c_str(), &w, &h, &c, 4);
            if (!px) return r;
            r.px = px; r.w = w; r.h = h;
            std::vector<float> lum(size_t(w) * size_t(h));
            for (size_t i = 0; i < lum.size(); ++i)
                lum[i] = (0.30f * float(px[i * 4]) + 0.59f * float(px[i * 4 + 1]) + 0.11f * float(px[i * 4 + 2])) / 255.0f;
            // A height map of its own beside the picture ("<name>_h.png", same size): the relief
            // is read from it. Where the picture's light and dark is not its relief - light
            // mortar between dark bricks, black and white tiles - the derived one is wrong
            // (tools/gasstation/make_maps.py writes these).
            if (const std::string ph = foliage_path(std::string("../office/tex/") + ot[k].file + "_h.png"); !ph.empty()) {
                int hw = 0, hh = 0, hc = 0;
                if (unsigned char* hx = ::stbi_load(ph.c_str(), &hw, &hh, &hc, 1)) {
                    if (hw == w && hh == h) for (size_t i = 0; i < lum.size(); ++i) lum[i] = float(hx[i]) / 255.0f;
                    ::stbi_image_free(hx);
                }
            }
            r.nrm.resize(lum.size() * 4);
            auto Hh = [&](int x, int y) { return lum[size_t((y + h) % h) * size_t(w) + size_t((x + w) % w)]; };
            const float st = ot[k].strength;
            // The height in the alpha, for the screen-space displacement (ssdm_height.frag): the
            // station's surfaces stretched so their joints are 0 and their tops 1 (5th and 98th
            // percentile), as the reference game's height maps are made; the others as they are.
            float h_lo = 0.0f, h_sc = 1.0f;
            if (k >= 8 && k < 14 && !lum.empty()) {
                std::vector<float> s;
                s.reserve(lum.size() / 16 + 1);
                for (size_t i = 0; i < lum.size(); i += 16) s.push_back(lum[i]);
                std::sort(s.begin(), s.end());
                h_lo = s[size_t(0.05f * float(s.size() - 1))];
                const float hi = s[size_t(0.98f * float(s.size() - 1))];
                h_sc = hi > h_lo + 0.02f ? 1.0f / (hi - h_lo) : 1.0f;
            }
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    // (over two texels: the generator's finest grain is noise, not relief)
                    const float dx = (Hh(x + 2, y) - Hh(x - 2, y)) * st, dy = (Hh(x, y + 2) - Hh(x, y - 2)) * st;
                    const float il = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
                    unsigned char* o = &r.nrm[(size_t(y) * size_t(w) + size_t(x)) * 4];
                    o[0] = static_cast<unsigned char>(std::clamp((-dx * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[1] = static_cast<unsigned char>(std::clamp((dy * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[2] = static_cast<unsigned char>(std::clamp((il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[3] = static_cast<unsigned char>(std::clamp((Hh(x, y) - h_lo) * h_sc * 255.0f, 0.0f, 255.0f));
                }
            return r;
}
std::vector<std::future<OTex>> g_office_fut;
// BEGUN EARLY, TAKEN LATE (2026-12-04, start-up). early_texture_prep calls bake_terrain_materials and
// load_terrain_pbr_overrides with this set: they start their worker jobs (which need the disk and the
// processor only) and return; the call from init_textures, eight seconds later, takes the results and
// uploads. Before, the jobs were started there and waited for: 1.0 s + 1.2 s of every start.
bool g_tex_start_only = false;
// Pictures that load_foliage_textures decodes: begun early too (path, channels asked for).
struct EarlyImg { unsigned char* px = nullptr; int w = 0, h = 0, c = 0; };
std::vector<std::pair<std::string, std::future<EarlyImg>>> g_early_img;
void early_img_start(const std::string& path, int req) {
    std::ifstream f(path);
    if (!f.good()) return;
    g_early_img.emplace_back(path, std::async(std::launch::async, [path, req]() {
        EarlyImg r; r.px = ::stbi_load(path.c_str(), &r.w, &r.h, &r.c, req); return r; }));
}
// stbi_load, or the picture begun early when it is one of those (each is given out once).
unsigned char* early_img_load(const char* path, int* w, int* h, int* c, int req) {
    for (auto& e : g_early_img)
        if (e.first == path && e.second.valid()) { EarlyImg r = e.second.get(); *w = r.w; *h = r.h; *c = r.c; return r.px; }
    return ::stbi_load(path, w, h, c, req);
}
} // namespace

// AT THE GAME'S VERY START, before the graphics device is made (3.5 s in the driver, the
// processor idle): what needs only the disk and the processor is begun on the workers - the
// leaf atlas's sheet and the buildings' 19 textures. Taken in load_foliage_textures.
void VulkanEngine::early_texture_prep() {
    using Arch = std::remove_reference_t<decltype(veg_arch_)>;
    g_leaf_sheet = std::async(std::launch::async, []() { return leaf_prep_make<Arch>(nullptr); });
    g_office_fut.clear();
    for (int k = 0; k < 19; ++k) g_office_fut.push_back(std::async(std::launch::async, office_tex_make, k));
    // (2026-12-04) the ground's procedural materials, the scanned ground sets, and the pictures the
    // foliage step decodes: begun here, taken in init_textures (g_tex_start_only above)
    g_tex_start_only = true;
    bake_terrain_materials();
    load_terrain_pbr_overrides();
    g_tex_start_only = false;
    g_early_img.clear();
    for (const char* p : { "assets/foliage/timber.png", "assets/church/grave_stone.png", "assets/church/stained_glass.png",
                           "assets/foliage/plant_atlas.png", "assets/character/soldier_atlas.jpg", "assets/rocks/rocks_bake.png",
                           "assets/rocket/hull.png", "assets/rocket/concrete.png", "assets/shop/goods.png",
                           // (2026-12-12, agent "perf4": the shopping centre's three pictures too - 0.55 s of serial decoding in the textures step)
                           "assets/places/mall/tex/granite.png", "assets/places/mall/tex/atlas.png", "assets/places/mall/tex/brand.png" })
        early_img_start(p, 4);
    for (const char* p : { "assets/rocket/hull_h.png", "assets/rocket/concrete_h.png", "assets/shop/goods_h.png", "assets/character/soldier_atlas_alpha.png",
                           "assets/places/mall/tex/granite_h.png", "assets/places/mall/tex/atlas_h.png" })
        early_img_start(p, 1);
}

// Starts the leaf atlas and the tree impostors on a worker (init_textures calls it first; the
// vegetation's archetypes are made by then and not touched until load_foliage_textures takes it).
void VulkanEngine::leaf_prep_start() {
    if (g_leaf_prep.valid()) return;                 // (begun already: init_vegetation_data starts it the moment the archetypes exist)
    const auto* arch = &veg_arch_;
    g_leaf_prep = std::async(std::launch::async, [arch]() { return leaf_prep_make(arch); });
}

void VulkanEngine::load_foliage_textures() {
    auto resolve = [](const std::string& tail) -> std::string {
        // (the game's own folder first, by the name early_texture_prep begins it with)
        if (const std::string e = tail.rfind("../", 0) == 0 ? "assets/" + tail.substr(3) : "assets/foliage/" + tail; std::ifstream(e).good()) return e;
        for (const std::string& p : { "assets/foliage/" + tail, "../assets/foliage/" + tail,
                                      "../../assets/foliage/" + tail }) {
            std::ifstream f(p);
            if (f.good()) return p;
        }
        return std::string();
    };
    std::vector<TextureSlot> retired;
    auto put = [&](TextureSlot& slot, const unsigned char* px, int w, int h, VkFormat fmt, const char* label) {
        Texture2D t = upload_texture_from_pixels(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                                 px, w, h, fmt, label);
        if (!t.ok) return;
        retired.push_back(slot);
        slot = { t.image, t.alloc, t.view };
    };
    // A normal map with its height in the alpha (vk_engine/nheight.h): the normal opaque into the slot (BC5 by the
    // cook), the height as a grey picture of its own (BC4) into nheight's slot. VIBE_NO_HEIGHT_SPLIT=1: as one RGBA8.
    auto put_nh = [&](int slot, const unsigned char* px, int w, int h, const char* label) {
        if (!nheight::split_on()) { put(normal_textures_[slot], px, w, h, VK_FORMAT_R8G8B8A8_UNORM, label); return; }
        std::vector<uint8_t> nrm, hgt;
        texfmt::split_normal_height(px, w, h, nrm, hgt);
        put(normal_textures_[slot], nrm.data(), w, h, VK_FORMAT_R8G8B8A8_UNORM, label);
        const std::string hl = nheight::label_for(label);      // ("office/relief": streamed as "office/" is; the normal map's bar - nheight.h)
        Texture2D t = upload_texture_from_pixels(device_, allocator_, graphics_queue_, graphics_queue_family_, hgt.data(), w, h, VK_FORMAT_R8G8B8A8_UNORM, hl.c_str());
        if (!t.ok) return;
        const nheight::Slot old = nheight::put(slot, { t.image, t.alloc, t.view });
        if (old.image) retired.push_back({ old.image, old.alloc, old.view });
    };
    // All of them decode at once on worker threads (they were ~0.35 s of
    // serial start-up); the uploads below take them in order.
    struct Pre { unsigned char* px = nullptr; int w = 0, h = 0, c = 0; };
    std::vector<std::pair<std::string, std::future<Pre>>> pre;
    for (const char* tail : { "timber.png", "../church/grave_stone.png", "../church/stained_glass.png",
                              "plant_atlas.png", "../character/soldier_atlas.jpg", "../rocks/rocks_bake.png",
                              "../character/people_face.jpg", "../character/people_face_n.jpg", "../character/people_atlas_n.png" }) {
        std::string p = resolve(tail);
        if (p.empty()) continue;
        pre.emplace_back(p, std::async(std::launch::async, [p]() {
            Pre r; r.px = early_img_load(p.c_str(), &r.w, &r.h, &r.c, 4); return r; }));
    }
    auto stbi_load = [&](const char* path, int* w, int* h, int* c, int req) -> unsigned char* {
        for (auto& e : pre)
            if (e.first == path && e.second.valid()) { Pre r = e.second.get(); *w = r.w; *h = r.h; *c = r.c; return r.px; }
        return ::stbi_load(path, w, h, c, req);
    };
    int leaf_w = 0, leaf_h = 0; (void)leaf_w; (void)leaf_h;
    int loaded = 0;
    // The leaf atlas (two sheets side by side, the leaves' colour carried out into the empty
    // texels) and the tree impostors baked from it were 2 s of this function, one after the
    // other on this thread. They are made on a worker from the start of init_textures
    // (leaf_prep_start) and only taken here.
    LeafPrep lp;
    if (g_leaf_prep.valid()) lp = g_leaf_prep.get();
    else lp = leaf_prep_make(&veg_arch_);
    if (!lp.wide.empty()) {
        put(albedo_textures_[kTexLeaf], lp.wide.data(), lp.w, lp.h, VK_FORMAT_R8G8B8A8_SRGB, "foliage/leaf_atlas");
        leaf_w = lp.w; leaf_h = lp.h;
        ++loaded;
    }
    for (int which = 0; which < 3; ++which) {
        const int slot = which == 0 ? kTexTimber : which == 1 ? kTexGrave : kTexGlass;
        const std::string p = resolve(which == 0 ? "timber.png" : which == 1 ? "../church/grave_stone.png" : "../church/stained_glass.png");
        if (p.empty()) continue;
        int w = 0, h = 0, c = 0;
        if (unsigned char* px = stbi_load(p.c_str(), &w, &h, &c, 4)) {
            put(albedo_textures_[slot], px, w, h, VK_FORMAT_R8G8B8A8_SRGB, "foliage/timber");
            // Height = luminance (furrows are dark), normal = its gradient.
            std::vector<float> ht(size_t(w) * size_t(h));
            for (size_t i = 0; i < ht.size(); ++i)
                ht[i] = (0.2126f * px[i * 4] + 0.7152f * px[i * 4 + 1] + 0.0722f * px[i * 4 + 2]) / 255.0f;
            std::vector<unsigned char> nrm(size_t(w) * size_t(h) * 4);
            auto H = [&](int x, int y) { return ht[size_t((y + h) % h) * size_t(w) + size_t((x + w) % w)]; };
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float dx = (H(x + 1, y) - H(x - 1, y)) * 3.0f, dy = (H(x, y + 1) - H(x, y - 1)) * 3.0f;
                    const float il = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
                    unsigned char* o = &nrm[(size_t(y) * size_t(w) + size_t(x)) * 4];
                    o[0] = static_cast<unsigned char>(std::clamp((-dx * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[1] = static_cast<unsigned char>(std::clamp((dy * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[2] = static_cast<unsigned char>(std::clamp((il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[3] = static_cast<unsigned char>(std::clamp(H(x, y) * 255.0f, 0.0f, 255.0f));
                }
            put_nh(slot, nrm.data(), w, h, "foliage/timber_n");
            stbi_image_free(px);
            ++loaded;
        }
    }
    // The pavilion's materials (assets/office/tex/, made with an image generator and upscaled to
    // 2K): colour as it is; the normal map and the height (its alpha) from the picture's own
    // light and dark, which for these surfaces - grain, weave, rust, pores - is what the relief is.
    {
        // (made on the workers from the game's very start - early_texture_prep - while the graphics
        //  device comes up; any that are not there are made here)
        for (int k = 0; k < 19; ++k) {
            OTex r = (k < int(g_office_fut.size()) && g_office_fut[size_t(k)].valid()) ? g_office_fut[size_t(k)].get() : office_tex_make(k);
            if (!r.px) continue;
            const int slot = k < 5 ? kTexOffice + k : k < 7 ? kTexJeep + (k - 5) : k == 7 ? kTexScreens : k < 14 ? kTexStation + (k - 8) : kTexInterior + (k - 14);
            put(albedo_textures_[slot], r.px, r.w, r.h, VK_FORMAT_R8G8B8A8_SRGB, "office/albedo");
            put_nh(slot, r.nrm.data(), r.w, r.h, "office/normal");
            ::stbi_image_free(r.px);
            ++loaded;
        }
        g_office_fut.clear();
    }
    // The launch site's own materials: colour from <name>.png, the normal map from the height
    // in <name>_h.png (tools/rocket/make_rocket.py writes both).
    for (int which = 0; which < 2; ++which) {
        const int slot = which == 0 ? kTexHull : kTexConcrete;
        const float strength = which == 0 ? 2.2f : 5.0f;
        const std::string p  = resolve(which == 0 ? "../rocket/hull.png" : "../rocket/concrete.png");
        const std::string ph = resolve(which == 0 ? "../rocket/hull_h.png" : "../rocket/concrete_h.png");
        if (p.empty() || ph.empty()) continue;
        int w = 0, h = 0, c = 0, hw = 0, hh = 0, hc = 0;
        unsigned char* px = early_img_load(p.c_str(), &w, &h, &c, 4);
        unsigned char* hx = early_img_load(ph.c_str(), &hw, &hh, &hc, 1);
        if (px && hx && hw == w && hh == h) {
            put(albedo_textures_[slot], px, w, h, VK_FORMAT_R8G8B8A8_SRGB, "rocket/albedo");
            std::vector<unsigned char> nrm(size_t(w) * size_t(h) * 4);
            auto Hh = [&](int x, int y) { return float(hx[size_t((y + h) % h) * size_t(w) + size_t((x + w) % w)]) / 255.0f; };
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float dx = (Hh(x + 1, y) - Hh(x - 1, y)) * strength, dy = (Hh(x, y + 1) - Hh(x, y - 1)) * strength;
                    const float il = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
                    unsigned char* o = &nrm[(size_t(y) * size_t(w) + size_t(x)) * 4];
                    o[0] = static_cast<unsigned char>(std::clamp((-dx * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[1] = static_cast<unsigned char>(std::clamp((dy * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[2] = static_cast<unsigned char>(std::clamp((il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[3] = hx[size_t(y) * size_t(w) + size_t(x)];
                }
            put_nh(slot, nrm.data(), w, h, "rocket/normal");
            ++loaded;
        }
        if (px) stbi_image_free(px);
        if (hx) stbi_image_free(hx);
    }
    // The mart's goods (tools/shop/make_goods.py): every product's print in one atlas, read by
    // the goods' own uv (shop_goods.cpp); the normal map from goods_h.png (paper grain, creases,
    // crimped seals), its height in the alpha.
    {
        const std::string p = resolve("../shop/goods.png"), ph = resolve("../shop/goods_h.png");
        int w = 0, h = 0, c = 0, hw = 0, hh = 0, hc = 0;
        unsigned char* px = p.empty() ? nullptr : early_img_load(p.c_str(), &w, &h, &c, 4);
        unsigned char* hx = ph.empty() ? nullptr : early_img_load(ph.c_str(), &hw, &hh, &hc, 1);
        if (px) {
            put(albedo_textures_[kTexGoods], px, w, h, VK_FORMAT_R8G8B8A8_SRGB, "shop/albedo");
            std::vector<unsigned char> nrm(size_t(w) * size_t(h) * 4, 128);
            const bool hok = hx && hw == w && hh == h;
            auto Hh = [&](int x, int y) { return hok ? float(hx[size_t(std::clamp(y, 0, h - 1)) * size_t(w) + size_t(std::clamp(x, 0, w - 1))]) / 255.0f : 0.5f; };
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float dx = (Hh(x + 1, y) - Hh(x - 1, y)) * 2.0f, dy = (Hh(x, y + 1) - Hh(x, y - 1)) * 2.0f;
                    const float il = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
                    unsigned char* o = &nrm[(size_t(y) * size_t(w) + size_t(x)) * 4];
                    o[0] = static_cast<unsigned char>(std::clamp((-dx * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[1] = static_cast<unsigned char>(std::clamp((dy * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[2] = static_cast<unsigned char>(std::clamp((il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[3] = static_cast<unsigned char>(std::clamp(Hh(x, y) * 255.0f, 0.0f, 255.0f));
                }
            put_nh(kTexGoods, nrm.data(), w, h, "shop/normal");
            ++loaded;
        }
        if (px) stbi_image_free(px);
        if (hx) stbi_image_free(hx);
    }
    // THE SHOPPING CENTRE (2026-12-10, agent mall2; tools/mall/make_mall_tex.py): kTexMall + 0 the concourse's polished
    // black granite (one 1.2 m tile with its joint: the floor's uv repeats it), + 1 its atlas (menu boards, posters,
    // screens, packaging, book spines, garment prints - read by the model's own uv). The relief from <name>_h.png
    // (the granite's joints and crystals, the atlas' print edges); without it flat. Inside the package's folder, so a
    // release ships them with it. + 2 (2026-12-10, agent "brand"; tools/mall/make_brand_tex.py): the BRAND atlas - the
    // centre's and its shops' logos, every self-lit sign of the place (the picture is the sign's light: cube.frag); no
    // relief and no normal map of its own (a self-lit part is not shaded - the slot keeps its flat placeholder).
    for (int k = 0; k < 3; ++k) {
        const char* name = k == 0 ? "granite" : k == 1 ? "atlas" : "brand";
        const std::string p = resolve(std::string("../places/mall/tex/") + name + ".png"), ph = resolve(std::string("../places/mall/tex/") + name + "_h.png");
        int w = 0, h = 0, c = 0, hw = 0, hh = 0, hc = 0;
        unsigned char* px = p.empty() ? nullptr : early_img_load(p.c_str(), &w, &h, &c, 4);
        unsigned char* hx = ph.empty() ? nullptr : early_img_load(ph.c_str(), &hw, &hh, &hc, 1);
        if (px && k == 2) {
            put(albedo_textures_[kTexMall + k], px, w, h, VK_FORMAT_R8G8B8A8_SRGB, "shop/mall_brand");
            ++loaded;
        } else if (px) {
            put(albedo_textures_[kTexMall + k], px, w, h, VK_FORMAT_R8G8B8A8_SRGB, "shop/mall_albedo");
            std::vector<unsigned char> nrm(size_t(w) * size_t(h) * 4, 128);
            const bool hok = hx && hw == w && hh == h;
            const float st = k == 0 ? 1.5f : 2.0f;
            // (the granite tiles: wrapped at its edges; the atlas: clamped - its cells are not neighbours)
            auto Hh = [&](int x, int y) {
                if (!hok) return 0.5f;
                if (k == 0) { x = (x + w) % w; y = (y + h) % h; } else { x = std::clamp(x, 0, w - 1); y = std::clamp(y, 0, h - 1); }
                return float(hx[size_t(y) * size_t(w) + size_t(x)]) / 255.0f;
            };
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float dx = (Hh(x + 1, y) - Hh(x - 1, y)) * st, dy = (Hh(x, y + 1) - Hh(x, y - 1)) * st;
                    const float il = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
                    unsigned char* o = &nrm[(size_t(y) * size_t(w) + size_t(x)) * 4];
                    o[0] = static_cast<unsigned char>(std::clamp((-dx * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[1] = static_cast<unsigned char>(std::clamp((dy * il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[2] = static_cast<unsigned char>(std::clamp((il * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    o[3] = static_cast<unsigned char>(std::clamp(Hh(x, y) * 255.0f, 0.0f, 255.0f));
                }
            put_nh(kTexMall + k, nrm.data(), w, h, "shop/mall_normal");
            ++loaded;
        }
        if (px) stbi_image_free(px);
        if (hx) stbi_image_free(hx);
    }
    if (std::string p = resolve("plant_atlas.png"); !p.empty()) {
        int w = 0, h = 0, c = 0;
        if (unsigned char* px = stbi_load(p.c_str(), &w, &h, &c, 4)) {
            // THE HEATH'S CARDS share the slot (2026-12-06; no texture slot is free): one picture of 1024 x 1024 -
            // the small plants' atlas (leaf | petal) drawn out over the upper half, the heath's four cut-out cards
            // (assets/foliage/heath_cards.png, 1024 x 512: two heather sprays, two plume heads; R = flower,
            // G = leaf, B = brightness, A = cover - tools/foliage/make_heath_cards.py) in the lower half.
            // scatter.frag reads the leaf and the petal at v * 0.5 and the cards at 0.5 + v * 0.5. Without the
            // cards' file the lower half is plain flower colour, opaque (the cards are then drawn as strips).
            constexpr int kAw = 1024, kAh = 1024;
            std::vector<unsigned char> at(size_t(kAw) * kAh * 4);
            for (int y = 0; y < kAh / 2; ++y)
                for (int x = 0; x < kAw; ++x) {
                    const float fx = (float(x) + 0.5f) * float(w) / float(kAw) - 0.5f, fy = (float(y) + 0.5f) * float(h) / float(kAh / 2) - 0.5f;
                    const int x0 = std::clamp(int(std::floor(fx)), 0, w - 1), y0 = std::clamp(int(std::floor(fy)), 0, h - 1);
                    const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
                    const float ax = std::clamp(fx - float(x0), 0.0f, 1.0f), ay = std::clamp(fy - float(y0), 0.0f, 1.0f);
                    for (int c = 0; c < 4; ++c) {
                        const float a = float(px[(size_t(y0) * w + x0) * 4 + c]) * (1.0f - ax) + float(px[(size_t(y0) * w + x1) * 4 + c]) * ax;
                        const float b = float(px[(size_t(y1) * w + x0) * 4 + c]) * (1.0f - ax) + float(px[(size_t(y1) * w + x1) * 4 + c]) * ax;
                        at[(size_t(y) * kAw + x) * 4 + c] = static_cast<unsigned char>(a * (1.0f - ay) + b * ay + 0.5f);
                    }
                }
            int cw = 0, ch = 0, cc = 0;
            unsigned char* cx = nullptr;
            if (std::string cp = resolve("heath_cards.png"); !cp.empty()) cx = stbi_load(cp.c_str(), &cw, &ch, &cc, 4);
            if (cx && cw == kAw && ch == kAh / 2) std::memcpy(&at[size_t(kAh / 2) * kAw * 4], cx, size_t(kAw) * (kAh / 2) * 4);
            else {
                log::warnf("[foliage] assets/foliage/heath_cards.png missing or not 1024 x 512: the heath's cards are plain strips");
                for (size_t i = size_t(kAh / 2) * kAw; i < size_t(kAh) * kAw; ++i) { at[i * 4] = 255; at[i * 4 + 1] = 0; at[i * 4 + 2] = 200; at[i * 4 + 3] = 255; }
            }
            if (cx) stbi_image_free(cx);
            put(albedo_textures_[kTexPlant], at.data(), kAw, kAh, VK_FORMAT_R8G8B8A8_SRGB, "foliage/plant_atlas");
            stbi_image_free(px);
            ++loaded;
        }
    }
    if (std::string p = resolve("../character/soldier_atlas.jpg"); !p.empty()) {
        int w = 0, h = 0, c = 0;
        if (unsigned char* px = stbi_load(p.c_str(), &w, &h, &c, 4)) {
            // Its alpha (hair cards, brows: coverage; the eye: where the iris is) is a picture of
            // its own: tools/character/make_people.py, shaders/people.glsl.
            if (std::string pa = resolve("../character/soldier_atlas_alpha.png"); !pa.empty()) {
                int aw = 0, ah = 0, ac = 0;
                if (unsigned char* a = early_img_load(pa.c_str(), &aw, &ah, &ac, 1)) {
                    if (aw == w && ah == h) for (size_t i = 0; i < size_t(w) * size_t(h); ++i) px[i * 4 + 3] = a[i];
                    stbi_image_free(a);
                }
            }
            put(albedo_textures_[kTexSoldier], px, w, h, VK_FORMAT_R8G8B8A8_SRGB, "character/soldier_atlas");
            stbi_image_free(px);
            ++loaded;
        }
    }
    // PEOPLE (2026-12-07; tools/character/make_people.py section 4b, shaders/people.glsl): the faces at the skin
    // pictures' full resolution with teeth, tongue and lashes; their relief / roughness / cavity; the atlas' normal maps.
    {
        struct P { const char* file; TextureSlot* slot; VkFormat fmt; const char* label; };
        const P people[] = { { "../character/people_face.jpg",    &albedo_textures_[kTexPeople],     VK_FORMAT_R8G8B8A8_SRGB,  "character/people_face" },
                             { "../character/people_face_n.jpg",  &normal_textures_[kTexPeople],     VK_FORMAT_R8G8B8A8_UNORM, "character/people_face_n" },
                             { "../character/people_atlas_n.png", &normal_textures_[kTexPeople + 1], VK_FORMAT_R8G8B8A8_UNORM, "character/people_atlas_n" } };
        for (const P& q : people) {
            const std::string p = resolve(q.file);
            if (p.empty()) { log::warnf("[people] assets/character/%s missing: faces from the atlas, no normal maps", q.file + 13); continue; }
            int w = 0, h = 0, c = 0;
            if (unsigned char* px = stbi_load(p.c_str(), &w, &h, &c, 4)) { put(*q.slot, px, w, h, q.fmt, q.label); stbi_image_free(px); ++loaded; }
        }
    }
    // METAHUMAN PEOPLE (2026-12-08; tools/character/make_mh_people.py, shaders/people.glsl people_mh_surface). Two atlases,
    // colour (+ coverage of cards and lashes in a) and normal xy / roughness / specular each: 55 THE SKIN - each identity's
    // head and body pictures, a tile of 2048 x 1024 apiece, four to a row in the cast's order; 56 THE WARDROBE - what the
    // cast shares: garments, hair and brow cards, eyes, teeth, lashes (each once, wherever many wear it). The folder is
    // git-ignored (the MetaHuman licence): without it nobody is a MetaHuman (player_body.cpp init_people).
    for (int k = 0; k < 2; ++k) {
        const char* what = k == 0 ? "skin" : "wardrobe";
        for (int n = 0; n < 2; ++n) {
            const std::string file = std::string("../people_mh/mh_") + what + (n ? "_n.png" : "_c.png");
            const std::string p = resolve(file.c_str());
            if (p.empty()) {
                if (std::ifstream("assets/people_mh/cast.txt").good())      // (no folder at all - the licence's: nobody is a MetaHuman, as meant)
                    log::warnf("[people] assets/people_mh/mh_%s%s MISSING - every MetaHuman is drawn with the grey placeholder (no eye whites, grey skin)", what, n ? "_n.png" : "_c.png");
                continue;
            }
            // (2026-12-11, agent cast3fix: a git-lfs POINTER in place of the picture - the tree was copied without `git lfs pull` -
            //  failed to decode without a word; mh_people.h is_lfs_pointer)
            {
                char head[32] = {};
                std::ifstream f(p, std::ios::binary);
                f.read(head, sizeof(head));
                if (mhp::is_lfs_pointer(std::string_view(head, size_t(f.gcount())))) {
                    log::errorf("[people] %s is a GIT-LFS POINTER, not the picture: run `git lfs pull` in this tree. Every MetaHuman is drawn with the grey placeholder (no eye whites, grey skin)", p.c_str());
                    continue;
                }
            }
            // (2026-12-12, agent "perf4": by the FILE - its packed copy next to it, mh_<what>_<c|n>.png.vtex, is read without
            //  decoding the 8192-wide PNG; the four decodes were 4.3 s of every start. texture.cpp upload_texture_from_file_as)
            const std::string label = std::string("people_mh/") + what + (n ? "_normal" : "_colour");
            TextureSlot& slot = n ? normal_textures_[kTexMetaHuman + k] : albedo_textures_[kTexMetaHuman + k];
            if (Texture2D t = upload_texture_from_file_as(device_, allocator_, graphics_queue_, graphics_queue_family_, p,
                                                          n ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB, label.c_str()); t.ok) {
                retired.push_back(slot);
                slot = { t.image, t.alloc, t.view };
                ++loaded;
            } else {
                log::errorf("[people] %s did not decode (%s) - every MetaHuman is drawn with the grey placeholder (no eye whites, grey skin)", p.c_str(), stbi_failure_reason() ? stbi_failure_reason() : "?");
            }
        }
    }
    // Rock bake atlas (tools/rocks): in the normal-map slot next to the character atlas.
    if (std::string p = resolve("../rocks/rocks_bake.png"); !p.empty()) {
        int w = 0, h = 0, c = 0;
        if (unsigned char* px = stbi_load(p.c_str(), &w, &h, &c, 4)) {
            put(normal_textures_[kTexSoldier], px, w, h, VK_FORMAT_R8G8B8A8_UNORM, "rocks/rocks_bake");
            stbi_image_free(px);
            ++loaded;
        }
    }
    // Vegetation cover over the ground (terrain_raymarch.frag darkens the soil
    // by it): every placed tree and bush leaves a soft disc the size of its
    // crown - trees fully, bushes about half - then the map is blurred so the
    // borders are soft. 2048 x 2048 over the 2048 m world (1 m per texel).
    if (!veg_inst_cpu_.empty()) {
        const std::vector<unsigned char> px = bake_veg_shade_pixels();
        put(albedo_textures_[kTexVegShade], px.data(), 2048, 2048, VK_FORMAT_R8G8B8A8_UNORM, "veg_shade");
    }
    // The far trees' cards (veg_impostor.cpp): each tree archetype baked from 8 sides. The two
    // atlases take the normal-map slots of the leaf and the small-plant atlas, which nothing
    // else reads (cube.frag / veg_depth.frag: IMP_COLOR, IMP_NORMAL).
    if (!veg_arch_.empty()) {
        const VegImpostorAtlas& ia = lp.ia;
        if (ia.rows > 0) {
            put(normal_textures_[kTexLeaf], ia.color.data(), ia.w, ia.h, VK_FORMAT_R8G8B8A8_SRGB, "tree impostors (colour)");
            put(normal_textures_[kTexPlant], ia.normal.data(), ia.w, ia.h, VK_FORMAT_R8G8B8A8_UNORM, "tree impostors (normal)");
            log::infof("[veg] tree impostors: %d archetypes x 64 views baked in %.0f ms on a worker (%d x %d)", ia.rows, lp.bake_ms, ia.w, ia.h);
            if (const char* dump = std::getenv("VIBE_DUMP_IMPOSTORS")) {       // (test hook: the colour atlas as a raw RGBA file)
                if (FILE* fp = std::fopen(dump, "wb")) { std::fwrite(ia.color.data(), 1, ia.color.size(), fp); std::fclose(fp); }
            }
        }
    }
    if (!retired.empty()) texture_upload_batch_sync(device_, allocator_, graphics_queue_);
    for (TextureSlot& s : retired) {
        if (s.view)  vkDestroyImageView(device_, s.view, nullptr);
        if (s.image) vmaDestroyImage(allocator_, s.image, s.alloc);
    }
    log::infof("[foliage] %d/3 textures loaded (leaf atlas, timber, plant atlas)", loaded);
}

void VulkanEngine::load_terrain_pbr_overrides() {

    struct PbrSet { int slot; const char* name; const char* res = "2K"; bool rough_in_alpha = false; };
    static const PbrSet sets[] = {
        { kTexRock,  "Rock035"   },
        { kTexGrass, "Grass004"  },
        { kTexDirt,  "Ground024" },
        { kTexSand,  "Ground027" },
        { kTexSnow,  "Snow006"   },
        { kTexRoof,  "RoofingTiles012A" },
        { kTexRoad,  "PavingStones142" },       // (old cobbles for the castle road; PavingStones131 before)
        { kTexBark,  "Bark012" },
        { kTexAsphalt, "Asphalt031" },
        { kTexGravel,  "Gravel040" },
        // the water's bed (shaders/water_bed.glsl): river stones, silt, steep rock, growth - 1K, the
        // roughness in the colour's alpha (assets/terrain_pbr/LICENSE.md)
        { kTexBed + 0, "Rocks024S", "1K", true },
        { kTexBed + 1, "Ground083", "1K", true },
        { kTexBed + 2, "Rock046S",  "1K", true },
        { kTexBed + 3, "Moss001",   "1K", true },
    };
    auto resolve = [](const std::string& tail) -> std::string {
        const std::string roots[] = {
            "assets/terrain_pbr/" + tail,
            "../assets/terrain_pbr/" + tail,
            "../../assets/terrain_pbr/" + tail,
        };
        for (const std::string& p : roots) {
            std::ifstream f(p);
            if (f.good()) return p;
        }
        return std::string();
    };
    auto kill_slot = [&](TextureSlot& s) {
        if (s.image) texture_upload_batch_sync(device_, allocator_, graphics_queue_);   // may be mid-upload
        if (s.view)  vkDestroyImageView(device_, s.view, nullptr);
        if (s.image) vmaDestroyImage(allocator_, s.image, s.alloc);
        s = {};
    };
    // Phase 1 (worker threads): decode + AO bake + albedo lift + displacement
    // pack for every set in parallel - ~21 2K JPG decodes were ~1.2 s of
    // serial startup. Phase 2 (this thread): GPU uploads in order.
    struct CpuSet {
        unsigned char* alb = nullptr; int aw = 0, ah = 0;
        unsigned char* nrm = nullptr; int nw = 0, nh = 0;
    };
    constexpr int kSets = int(sizeof(sets) / sizeof(sets[0]));
    static CpuSet cpu[kSets];
    // (nothing of the engine in here: it runs before the graphics device exists - g_tex_start_only)
    auto prepare = [resolve](int si) {
        const PbrSet& set = sets[si];
        CpuSet& out = cpu[si];
        std::string base = std::string(set.name) + "/" + set.name + "_" + set.res + "-JPG_";
        std::string p_alb  = resolve(base + "Color.jpg");
        std::string p_nrm  = resolve(base + "NormalGL.jpg");
        std::string p_disp = resolve(base + "Displacement.jpg");
        // (a height map made for the screen-space displacement - joint 0, stone top 1 - in place
        //  of the scan's: tools/textures/make_ssdm_heights.py)
        if (std::string p_ssdm = resolve(std::string(set.name) + "/" + set.name + "_SSDM.png"); !p_ssdm.empty()) p_disp = p_ssdm;
        std::string p_ao   = resolve(base + "AmbientOcclusion.jpg");
        if (p_alb.empty() || p_nrm.empty()) {
            log::warnf("[terrain pbr] %s incomplete - keeping procedural slot %d",
                       set.name, set.slot);
            return;
        }
        // Albedo x AO.
        int aw = 0, ah = 0, ac = 0;
        unsigned char* alb = stbi_load(p_alb.c_str(), &aw, &ah, &ac, 4);
        if (!alb) return;
        if (!p_ao.empty()) {
            int ow = 0, oh = 0, oc = 0;
            unsigned char* ao = stbi_load(p_ao.c_str(), &ow, &oh, &oc, 4);
            if (ao) {
                for (int y = 0; y < ah; ++y) {
                    int ay = (oh > 0) ? (y * oh / ah) : 0;
                    for (int x = 0; x < aw; ++x) {
                        int ax = (ow > 0) ? (x * ow / aw) : 0;
                        int ai = (y * aw + x) * 4, oi = (ay * ow + ax) * 4;
                        unsigned int o = ao[oi];
                        for (int c = 0; c < 3; ++c) {
                            alb[ai + c] = static_cast<unsigned char>(
                                (static_cast<unsigned int>(alb[ai + c]) * o) / 255U);
                        }
                    }
                }
                stbi_image_free(ao);
            }
        }
        // Albedo floor. Rock035 is a near-black basalt (mean sRGB ~23/255
        // ~ 0.9% linear reflectance) - rendered as pitch-black clutter
        // rocks and cliffs. Real weathered rock sits ~15-30%. Scale in
        // LINEAR space so the texture's contrast is kept, only exposure
        // shifts. Sets already brighter than the floor are untouched.
        if (set.slot == kTexRock) {
            float lut[256];
            for (int i = 0; i < 256; ++i) {
                float c = i / 255.0f;
                lut[i] = c <= 0.04045f ? c / 12.92f
                                       : std::pow((c + 0.055f) / 1.055f, 2.4f);
            }
            double sum = 0.0;
            const size_t px = static_cast<size_t>(aw) * ah;
            for (size_t i = 0; i < px; ++i)
                sum += 0.2126 * lut[alb[i * 4]] + 0.7152 * lut[alb[i * 4 + 1]] +
                       0.0722 * lut[alb[i * 4 + 2]];
            const float mean = static_cast<float>(sum / std::max<size_t>(px, 1));
            const float kFloor = 0.15f;
            if (mean > 1e-4f && mean < kFloor) {
                const float k = kFloor / mean;
                // Basalt is cool-tinted; the 13x lift turned that into a
                // teal cast. Pull 60% toward per-pixel luminance so the
                // rock reads as neutral grey stone.
                const float kDesat = 0.6f;
                // linear -> sRGB byte via a 4096-entry table (was 12 M pow()).
                unsigned char enc[4096];
                for (int i = 0; i < 4096; ++i) {
                    float l = (float(i) + 0.5f) / 4096.0f;
                    float s = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
                    enc[i] = static_cast<unsigned char>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
                }
                for (size_t i = 0; i < px; ++i) {
                    const float lr = lut[alb[i * 4]], lg = lut[alb[i * 4 + 1]],
                                lb = lut[alb[i * 4 + 2]];
                    const float y = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
                    const float ch[3] = { lr + (y - lr) * kDesat,
                                          lg + (y - lg) * kDesat,
                                          lb + (y - lb) * kDesat };
                    for (int c = 0; c < 3; ++c) {
                        float l = std::clamp(ch[c] * k, 0.0f, 1.0f);
                        alb[i * 4 + c] = enc[std::min(4095, int(l * 4096.0f))];
                    }
                }
                log::infof("[terrain pbr] %s albedo lifted: mean %.3f -> %.2f linear",
                           set.name, mean, kFloor);
            }
        }
        // (the water's bed sets: the scan's roughness into the colour's alpha)
        if (set.rough_in_alpha) {
            if (std::string p_r = resolve(base + "Roughness.jpg"); !p_r.empty()) {
                int rw = 0, rh = 0, rc = 0;
                if (unsigned char* rg = stbi_load(p_r.c_str(), &rw, &rh, &rc, 4)) {
                    for (int y = 0; y < ah; ++y)
                        for (int x = 0; x < aw; ++x)
                            alb[(y * aw + x) * 4 + 3] = rg[((y * rh / ah) * rw + (x * rw / aw)) * 4];
                    stbi_image_free(rg);
                }
            }
        }
        out.alb = alb; out.aw = aw; out.ah = ah;

        // Normal with Displacement packed into alpha.
        int nw = 0, nh = 0, nc = 0;
        unsigned char* nrm = stbi_load(p_nrm.c_str(), &nw, &nh, &nc, 4);
        if (nrm && !p_disp.empty()) {
            int dw = 0, dh = 0, dc = 0;
            unsigned char* dsp = stbi_load(p_disp.c_str(), &dw, &dh, &dc, 4);
            if (dsp) {
                for (int y = 0; y < nh; ++y) {
                    int dy = (dh > 0) ? (y * dh / nh) : 0;
                    for (int x = 0; x < nw; ++x) {
                        int dx = (dw > 0) ? (x * dw / nw) : 0;
                        nrm[(y * nw + x) * 4 + 3] = dsp[(dy * dw + dx) * 4];
                    }
                }
                stbi_image_free(dsp);
            }
        }
        out.nrm = nrm; out.nw = nw; out.nh = nh;
    };
    {
        static std::vector<std::future<void>> futs;
        static bool begun = false;
        if (!begun) {
            begun = true;
            for (int si = 0; si < kSets; ++si)
                futs.push_back(std::async(std::launch::async, prepare, si));
        }
        if (g_tex_start_only) return;
        for (auto& f : futs) f.get();
        futs.clear();
    }
    // Replaced procedural slots are destroyed after ONE batch sync at the end
    // (they may still be in a pending batched upload).
    std::vector<TextureSlot> retired;
    int loaded = 0;
    for (int si = 0; si < kSets; ++si) {
        const PbrSet& set = sets[si];
        CpuSet& c = cpu[si];
        if (!c.alb) { if (c.nrm) stbi_image_free(c.nrm); continue; }
        Texture2D t_alb = upload_texture_from_pixels(
            device_, allocator_, graphics_queue_, graphics_queue_family_,
            c.alb, c.aw, c.ah, VK_FORMAT_R8G8B8A8_SRGB, set.name);
        stbi_image_free(c.alb);
        Texture2D t_nrm{};
        if (c.nrm) {
            t_nrm = upload_texture_from_pixels(
                device_, allocator_, graphics_queue_, graphics_queue_family_,
                c.nrm, c.nw, c.nh, VK_FORMAT_R8G8B8A8_UNORM, set.name);
            stbi_image_free(c.nrm);
        }
        if (t_alb.ok) {
            retired.push_back(albedo_textures_[set.slot]);
            albedo_textures_[set.slot] = { t_alb.image, t_alb.alloc, t_alb.view };
        }
        if (t_nrm.ok) {
            retired.push_back(normal_textures_[set.slot]);
            normal_textures_[set.slot] = { t_nrm.image, t_nrm.alloc, t_nrm.view };
        }
        ++loaded;
    }
    for (TextureSlot& s : retired) kill_slot(s);   // first one syncs the batch
    log::infof("[terrain pbr] %d/7 photogrammetry layer sets loaded "
               "(AO-baked albedo, displacement in normal alpha)", loaded);
}

// ----------------------------------------------------------------------
// Procedural terrain materials.
//
// No ground textures ship on disk (only Ground054), so the 5 splat
// materials are generated at load: seamless tiling albedo (sRGB) + a
// matching tangent-space normal map (UNORM, GL/+Y convention) for each
// of rock / grass / dirt / sand / snow. cube.frag's is_terrain block
// blends them by the existing height/slope weights.
//
// Seamlessness is by construction: every noise octave uses a lattice
// whose period equals the number of cells across the [0,1) tile, so the
// value at u=1 hashes to the same lattice point as u=0. The normal map
// is the central-difference gradient of the same periodic height field,
// so it tiles too — no visible seams at any tiling rate.
// ----------------------------------------------------------------------
namespace {

inline uint32_t tm_hash(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16; return x;
}
// Hash of a lattice node, wrapped to `period` so the tile is seamless.
inline float tm_lat(int xi, int yi, int period, uint32_t seed) {
    xi = ((xi % period) + period) % period;
    yi = ((yi % period) + period) % period;
    uint32_t h = tm_hash(static_cast<uint32_t>(xi) * 73856093U ^
                          static_cast<uint32_t>(yi) * 19349663U ^ seed);
    return static_cast<float>(h & 0xFFFFFFu) / float(0x1000000);
}
// Periodic value noise. `cells` lattice cells span the whole tile, and
// the lattice period equals `cells`, so f(u=0)==f(u=1) → seamless.
inline float tm_vnoise(float u, float v, int cells, uint32_t seed) {
    float x = u * cells, y = v * cells;
    int x0 = static_cast<int>(std::floor(x));
    int y0 = static_cast<int>(std::floor(y));
    float fx = x - x0, fy = y - y0;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = tm_lat(x0,     y0,     cells, seed);
    float b = tm_lat(x0 + 1, y0,     cells, seed);
    float c = tm_lat(x0,     y0 + 1, cells, seed);
    float d = tm_lat(x0 + 1, y0 + 1, cells, seed);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}
// Tileable fBm: each octave's period == its cell count, so the sum
// stays seamless.
inline float tm_fbm(float u, float v, int base_cells, int octaves,
                     uint32_t seed) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    int cells = base_cells;
    for (int o = 0; o < octaves; ++o) {
        sum  += amp * tm_vnoise(u, v, cells, seed + o * 1013u);
        norm += amp;
        amp  *= 0.5f;
        cells *= 2;
    }
    return sum / norm;                       // ~0..1
}
inline float tm_clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
// Ridged multifractal — the standard "eroded mountain" basis. Each
// octave is a sharp ridge (1-|2n-1|), and its amplitude is WEIGHTED by
// the previous octave's value, so detail accumulates on exposed ridges
// and valleys stay smooth (mirrors how real erosion distributes relief
// — crisp crests, clean gullies). `gain` sharpens, `offset` ~1.
inline float tm_ridged_mf(float u, float v, int base_cells, int octaves,
                          uint32_t seed) {
    float sum = 0.0f, freqAmp = 0.5f, norm = 0.0f, prev = 1.0f;
    int   cells = base_cells;
    for (int o = 0; o < octaves; ++o) {
        float n = tm_vnoise(u, v, cells, seed + o * 2237u);
        float r = 1.0f - std::fabs(2.0f * n - 1.0f);   // ridge
        r = r * r;                                      // sharpen crest
        float contrib = r * freqAmp * tm_clamp01(prev); // weight by prev
        sum  += contrib;
        norm += freqAmp;
        prev  = r;
        freqAmp *= 0.55f;
        cells   *= 2;
    }
    return sum / norm;                       // ~0..1, ridged
}
inline float tm_smooth(float a, float b, float x) {
    float t = tm_clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
// Linear → sRGB 8-bit. Authored colours are linear (matching the old
// in-shader palette); the array sampler is sRGB and decodes on read, so
// we must store the sRGB-encoded byte here.
inline unsigned char tm_lin2srgb8(float c) {
    c = tm_clamp01(c);
    float s = (c <= 0.0031308f) ? (c * 12.92f)
                                : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
    int b = static_cast<int>(s * 255.0f + 0.5f);
    return static_cast<unsigned char>(b < 0 ? 0 : (b > 255 ? 255 : b));
}
inline unsigned char tm_unorm8(float c) {
    int b = static_cast<int>(tm_clamp01(c) * 255.0f + 0.5f);
    return static_cast<unsigned char>(b);
}

enum TmKind { TM_ROCK, TM_GRASS, TM_DIRT, TM_SAND, TM_SNOW };

// Fill albedo (sRGB bytes) + normal (UNORM bytes, GL +Y) for one
// material. Builds a periodic height field first, then derives both the
// colour ramp and the normal from it so relief and shading agree.
void tm_generate(TmKind kind, int W, int H,
                 std::vector<unsigned char>& albedo,
                 std::vector<unsigned char>& normal) {
    albedo.resize(static_cast<size_t>(W) * H * 4);
    normal.resize(static_cast<size_t>(W) * H * 4);
    std::vector<float> hf(static_cast<size_t>(W) * H);  // low-freq: drives albedo
    std::vector<float> rf(static_cast<size_t>(W) * H);  // fine relief: drives normal

    // Per-material recipe. n_strength is the bump depth of the detail
    // normal map. The normal is the gradient of a HIGH-frequency relief
    // field (rf) so adjacent texels actually differ — the old code took
    // the gradient of the low-freq albedo field, which barely changed
    // texel-to-texel, so every normal map came out flat (в‰€(0,0,1)) and
    // the strength slider did nothing.
    int   base_cells, octaves;
    float n_strength;            // 0..1-ish bump depth
    uint32_t seed;
    switch (kind) {
        case TM_ROCK:  base_cells = 6;  octaves = 9; n_strength = 1.45f; seed = 11u; break;
        case TM_GRASS: base_cells = 4;  octaves = 6; n_strength = 0.45f; seed = 23u; break;
        case TM_DIRT:  base_cells = 5;  octaves = 6; n_strength = 0.65f; seed = 37u; break;
        case TM_SAND:  base_cells = 3;  octaves = 5; n_strength = 0.55f; seed = 53u; break;
        default:       base_cells = 3;  octaves = 5; n_strength = 0.30f; seed = 71u; break; // SNOW
    }

    // Height field (periodic).
    for (int y = 0; y < H; ++y) {
        float v = static_cast<float>(y) / H;
        for (int x = 0; x < W; ++x) {
            float u = static_cast<float>(x) / W;
            float f = tm_fbm(u, v, base_cells, octaves, seed);
            if (kind == TM_ROCK) {
                // Eroded-mountain rock: ridged multifractal (crisp
                // crests, smooth valleys) + a sharper high-frequency
                // drainage/gully layer carved in for fine cracks.
                float mf    = tm_ridged_mf(u, v, base_cells, octaves, seed);
                float gully = tm_ridged_mf(u, v, base_cells * 4, 4,
                                           seed + 901u);
                gully = gully * gully;                  // tighten ravines
                f = tm_clamp01(mf - 0.35f * gully);
            } else if (kind == TM_SAND) {
                // Isotropic — no baked directional content (that caused
                // either fixed world stripes or, when rotated per-pixel
                // in cube.frag, per-triangle UV seams). The shore-
                // following ripple is added smoothly in cube.frag from
                // the height field instead. Soft dunes + fine grain.
                float dune  = tm_fbm(u, v, 6,  4, seed + 7u);
                float grain = tm_fbm(u, v, 48, 2, seed + 13u);
                f = 0.70f * dune + 0.30f * grain;
            } else if (kind == TM_SNOW) {
                // Smooth dunes + sparse sparkle specks.
                float spark = tm_vnoise(u, v, 256, seed + 9u);
                f = 0.85f * f + (spark > 0.93f ? 0.15f : 0.0f);
            }
            hf[static_cast<size_t>(y) * W + x] = f;

            // Fine relief for the NORMAL map: a high-frequency field
            // whose neighbouring texels differ enough to give a real
            // gradient. Mix in the low-freq f so big shapes still cast
            // the right macro tilt.
            float fine_r = tm_fbm(u, v, base_cells * 6, octaves, seed + 101u);
            float micro  = tm_vnoise(u, v, 256, seed + 211u);
            float relief = 0.45f * f + 0.40f * fine_r + 0.15f * micro;
            if (kind == TM_ROCK) {
                // Crisp chiselled relief: the eroded height (f, already
                // ridged-MF) plus a fine high-frequency ridged-MF layer
                // → sharp ridge/crack normal at close range.
                float fine_mf = tm_ridged_mf(u, v, base_cells * 5, 5,
                                             seed + 701u);
                relief = 0.40f * f + 0.60f * fine_mf;
            } else if (kind == TM_SAND) {
                // Isotropic relief (matches the isotropic albedo). The
                // directional ripple is a smooth cube.frag overlay.
                float dn = tm_fbm(u, v, 5,  4, seed + 211u);
                float gr = tm_fbm(u, v, 40, 3, seed + 311u);
                relief = 0.6f * dn + 0.4f * gr;
            }
            rf[static_cast<size_t>(y) * W + x] = relief;
        }
    }

    auto Hsamp = [&](int x, int y) -> float {
        x = (x % W + W) % W; y = (y % H + H) % H;
        return rf[static_cast<size_t>(y) * W + x];
    };

    for (int y = 0; y < H; ++y) {
        float v = static_cast<float>(y) / H;
        for (int x = 0; x < W; ++x) {
            float u = static_cast<float>(x) / W;
            float h = hf[static_cast<size_t>(y) * W + x];
            // Fine break-up so flat patches don't read as one colour.
            float fine = tm_vnoise(u, v, 256, seed + 3u) - 0.5f;

            float rl, gl, bl;       // linear albedo
            switch (kind) {
                case TM_ROCK: {
                    float t = tm_smooth(0.25f, 0.85f, h);
                    rl = 0.085f + (0.215f - 0.085f) * t;
                    gl = 0.080f + (0.205f - 0.080f) * t;
                    bl = 0.072f + (0.190f - 0.072f) * t;
                    float s = fine * 0.045f; rl += s; gl += s; bl += s;
                } break;
                case TM_GRASS: {
                    float t = tm_smooth(0.30f, 0.72f, h);
                    // Brighter, lower-contrast green so the cross-fade
                    // with neighbouring layers reads as a smooth tonal
                    // gradient, not dark speckle over green.
                    rl = 0.085f + (0.150f - 0.085f) * t;
                    gl = 0.150f + (0.240f - 0.150f) * t;
                    bl = 0.045f + (0.075f - 0.045f) * t;
                    float clump = (tm_vnoise(u, v, 96, seed + 5u) - 0.5f) * 0.020f;
                    rl += clump * 0.6f; gl += clump; bl += clump * 0.3f;
                } break;
                case TM_DIRT: {
                    float t = tm_smooth(0.25f, 0.80f, h);
                    rl = 0.075f + (0.185f - 0.075f) * t;
                    gl = 0.048f + (0.115f - 0.048f) * t;
                    bl = 0.025f + (0.060f - 0.025f) * t;
                    // gentle embedded pebbles (no harsh dark stamps)
                    float peb = tm_vnoise(u, v, 64, seed + 6u);
                    if (peb > 0.82f) { rl *= 0.85f; gl *= 0.85f; bl *= 0.85f; }
                    float s = fine * 0.025f; rl += s; gl += s; bl += s;
                } break;
                case TM_SAND: {
                    float t = tm_smooth(0.30f, 0.75f, h);
                    rl = 0.300f + 0.070f * t;
                    gl = 0.235f + 0.060f * t;
                    bl = 0.120f + 0.040f * t;
                    float s = fine * 0.030f; rl += s; gl += s; bl += s;
                } break;
                default: { // SNOW
                    float t = tm_smooth(0.35f, 0.80f, h);
                    rl = 0.760f + 0.180f * t;
                    gl = 0.790f + 0.170f * t;
                    bl = 0.880f + 0.110f * t;     // faint cool tint
                    float s = fine * 0.020f; rl += s; gl += s; bl += s;
                } break;
            }

            size_t idx = (static_cast<size_t>(y) * W + x) * 4;
            albedo[idx + 0] = tm_lin2srgb8(rl);
            albedo[idx + 1] = tm_lin2srgb8(gl);
            albedo[idx + 2] = tm_lin2srgb8(bl);
            albedo[idx + 3] = 255;

            // Tangent-space normal from the FINE relief field's central
            // difference. GL convention: G = +Y; a bump (higher centre)
            // tilts the normal toward -gradient. The RELIEF_GAIN turns
            // the small texel-to-texel relief delta into a visible
            // surface slope so the detail-normal strength slider has a
            // real, wide effect.
            const float RELIEF_GAIN = 14.0f;
            float g = n_strength * RELIEF_GAIN;
            float dhx = (Hsamp(x + 1, y) - Hsamp(x - 1, y)) * g;
            float dhy = (Hsamp(x, y + 1) - Hsamp(x, y - 1)) * g;
            dhx = dhx < -4.0f ? -4.0f : (dhx > 4.0f ? 4.0f : dhx);
            dhy = dhy < -4.0f ? -4.0f : (dhy > 4.0f ? 4.0f : dhy);
            float nx = -dhx, ny = -dhy, nz = 1.0f;
            float inv = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
            normal[idx + 0] = tm_unorm8(nx * inv * 0.5f + 0.5f);
            normal[idx + 1] = tm_unorm8(ny * inv * 0.5f + 0.5f);
            normal[idx + 2] = tm_unorm8(nz * inv * 0.5f + 0.5f);
            // Alpha = the relief HEIGHT field itself (0..1). cube.frag's
            // terrain parallax-occlusion march samples this — free, no
            // extra texture/binding. Rock gets an extra eroded-gully
            // term so the POM carves cracked, weathered rock.
            float reliefH = rf[static_cast<size_t>(y) * W + x];
            if (kind == TM_ROCK) {
                // POM height = eroded ridged-MF + deep drainage gullies
                // so parallax carves crisp ravines into the rock.
                float ru = static_cast<float>(x) / W;
                float rv = static_cast<float>(y) / H;
                float mf  = tm_ridged_mf(ru, rv, base_cells * 2, 6,
                                         seed + 401u);
                float gul = tm_ridged_mf(ru, rv, base_cells * 5, 4,
                                         seed + 411u);
                reliefH = tm_clamp01(0.60f * mf + 0.40f * gul * gul);
            }
            normal[idx + 3] = tm_unorm8(reliefH);
        }
    }
}

} // namespace

void VulkanEngine::bake_terrain_materials() {
    const int W = 512, H = 512;
    struct Mat { TmKind kind; int slot; const char* name; };
    const Mat mats[kTerrainMatCount] = {
        { TM_ROCK,  kTexRock,      "terrain/rock"  },
        { TM_GRASS, kTexGrass,     "terrain/grass" },
        { TM_DIRT,  kTexDirt,      "terrain/dirt"  },
        { TM_SAND,  kTexSand,      "terrain/sand"  },
        { TM_SNOW,  kTexSnow,      "terrain/snow"  },
        // Second copy of the procedural grass into slot 12. The
        // probe_grass step will overwrite slot 8 with the stylized
        // PNG; slot 12 keeps the procedural grass so cube.frag can
        // lerp grass-mask=0 -> procedural, grass-mask=1 -> stylized.
        { TM_GRASS, kTexProcGrass, "terrain/proc_grass" },
        // Placeholders for the roof / road slots (replaced by the
        // ambientCG sets in load_terrain_pbr_overrides()).
        { TM_ROCK,  kTexRoof,      "terrain/roof_placeholder" },
        { TM_DIRT,  kTexRoad,      "terrain/road_placeholder" },
        // Placeholders for the foliage slots (load_foliage_textures()).
        { TM_GRASS, kTexLeaf,      "foliage/leaf_placeholder" },
        { TM_ROCK,  kTexBark,      "foliage/bark_placeholder" },
        { TM_DIRT,  kTexTimber,    "foliage/timber_placeholder" },
        { TM_GRASS, kTexPlant,     "foliage/plant_placeholder" },
        { TM_DIRT,  kTexSoldier,   "character/placeholder" },
        { TM_ROCK,  kTexGrave,     "church/grave_placeholder" },
        { TM_ROCK,  kTexGlass,     "church/glass_placeholder" },
        { TM_ROCK,  kTexVegShade,  "veg_shade_placeholder" },
        { TM_ROCK,  kTexHull,      "rocket/hull_placeholder" },
        { TM_ROCK,  kTexConcrete,  "rocket/concrete_placeholder" },
        { TM_ROCK,  kTexAsphalt, "road/asphalt_placeholder" },
        { TM_ROCK,  kTexGravel,  "road/gravel_placeholder" },
        { TM_ROCK,  kTexRoadField + 0, "road_field/placeholder" },
        { TM_ROCK,  kTexRoadField + 1, "road_field/placeholder" },
        { TM_ROCK,  kTexOffice + 0, "office/placeholder" },
        { TM_DIRT,  kTexOffice + 1, "office/placeholder" },
        { TM_ROCK,  kTexOffice + 2, "office/placeholder" },
        { TM_ROCK,  kTexOffice + 3, "office/placeholder" },
        { TM_ROCK,  kTexOffice + 4, "office/placeholder" },
        { TM_ROCK,  kTexStation + 0, "station/placeholder" },
        { TM_ROCK,  kTexStation + 1, "station/placeholder" },
        { TM_ROCK,  kTexStation + 2, "station/placeholder" },
        { TM_ROCK,  kTexStation + 3, "station/placeholder" },
        { TM_ROCK,  kTexStation + 4, "station/placeholder" },
        { TM_ROCK,  kTexStation + 5, "station/placeholder" },
        { TM_ROCK,  kTexInterior + 0, "interior/placeholder" },
        { TM_ROCK,  kTexInterior + 1, "interior/placeholder" },
        { TM_ROCK,  kTexInterior + 2, "interior/placeholder" },
        { TM_ROCK,  kTexInterior + 3, "interior/placeholder" },
        { TM_ROCK,  kTexInterior + 4, "interior/placeholder" },
        // (the water's bed: replaced by the ambientCG sets in load_terrain_pbr_overrides())
        { TM_ROCK,  kTexBed + 0, "bed/stones_placeholder" },
        { TM_SAND,  kTexBed + 1, "bed/silt_placeholder" },
        { TM_ROCK,  kTexBed + 2, "bed/rock_placeholder" },
        { TM_GRASS, kTexBed + 3, "bed/growth_placeholder" },
        // (the people's faces and normal maps: load_foliage_textures, after the atlas)
        { TM_DIRT,  kTexPeople + 0, "character/face_placeholder" },
        { TM_DIRT,  kTexPeople + 1, "character/normal_placeholder" },
        { TM_DIRT,  kTexMetaHuman + 0, "people_mh/placeholder" },      // (the MetaHuman identities: load_foliage_textures, when assets/people_mh is there)
        { TM_DIRT,  kTexMetaHuman + 1, "people_mh/placeholder" },
        { TM_ROCK,  kTexMall + 0, "mall/placeholder" },          // (the shopping centre's granite and atlas: load_foliage_textures)
        { TM_ROCK,  kTexMall + 1, "mall/placeholder" },
        { TM_ROCK,  kTexMall + 2, "mall/placeholder" },          // (the brand atlas: 2026-12-10, agent "brand")
    };
    // CPU generation of all materials in parallel (pure functions of
    // kind + size); uploads stay on this thread (queue owner).
    // EACH KIND ONCE (2026-12-04): the list above has 46 entries of 5 kinds - 41 of them stand-ins that a
    // later step replaces - and every entry was generated anew, the rock 28 times: 1.0 s of every start.
    // A kind is made once (the same bytes) and uploaded to each of its slots. Begun before the graphics
    // device exists (early_texture_prep, g_tex_start_only), taken here.
    constexpr int kKinds = 5;
    static std::vector<unsigned char> albs[kKinds], nrms[kKinds];
    {
        static std::vector<std::future<void>> futs;
        static bool begun = false;
        if (!begun) {
            begun = true;
            for (int k = 0; k < kKinds; ++k)
                futs.push_back(std::async(std::launch::async, [k]() { tm_generate(TmKind(k), 512, 512, albs[k], nrms[k]); }));
        }
        if (g_tex_start_only) return;
        for (auto& f : futs) f.get();
        futs.clear();
    }
    for (int i = 0; i < kTerrainMatCount; ++i) {
        const Mat& m = mats[i];
        std::vector<unsigned char>& alb = albs[int(m.kind)];
        std::vector<unsigned char>& nrm = nrms[int(m.kind)];
        Texture2D a = upload_texture_from_pixels(
            device_, allocator_, graphics_queue_, graphics_queue_family_,
            alb.data(), W, H, VK_FORMAT_R8G8B8A8_SRGB, m.name);
        Texture2D n = upload_texture_from_pixels(
            device_, allocator_, graphics_queue_, graphics_queue_family_,
            nrm.data(), W, H, VK_FORMAT_R8G8B8A8_UNORM, m.name);
        albedo_textures_[m.slot] = { a.image, a.alloc, a.view };
        normal_textures_[m.slot] = { n.image, n.alloc, n.view };
    }
    for (int k = 0; k < kKinds; ++k) { std::vector<unsigned char>().swap(albs[k]); std::vector<unsigned char>().swap(nrms[k]); }
    log::infof("[texture] baked %d procedural terrain materials (%dx%d)",
               kTerrainMatCount, W, H);
}

void VulkanEngine::destroy_textures() {
    auto kill = [&](TextureSlot& s) {
        if (s.view)  vkDestroyImageView(device_, s.view, nullptr);
        if (s.image) vmaDestroyImage(allocator_, s.image, s.alloc);
        s = {};
    };
    for (int i = 0; i < kTextureCount; ++i) {
        kill(albedo_textures_[i]);
        kill(normal_textures_[i]);
    }
    for (int i = 0; i < kSpomMaterialCount; ++i) {
        kill(spom_height_textures_[i]);
    }
    nheight::destroy(device_, allocator_);
    if (texture_sampler_) {
        vkDestroySampler(device_, texture_sampler_, nullptr);
        texture_sampler_ = VK_NULL_HANDLE;
    }
}

// FSR2 mip-bias (AMD recommendation): when input is rendered below the
// display resolution, the sampler should bias towards sharper mips so
// the upscaler's frequency content matches the display. Formula from
// FSR2 docs:  log2(render_w / display_w) - 1.
//
// Called from init() between apply_render_scale() and the scene
// descriptor write so the new sampler is captured by the descriptor.
// Live toggling rt_.fsr2_enabled mid-game does NOT update the bias
// (would require waiting on the device + rewriting every descriptor
// set that captures the sampler — a follow-up).
extern VkSamplerCreateInfo g_texture_sampler_ci;
void VulkanEngine::update_texture_sampler_for_fsr2() {
    if (!device_) return;
    float bias = 0.0f;
    if (rt_.fsr2_enabled && swapchain_extent_.width > 0 &&
        render_extent_.width > 0 &&
        swapchain_extent_.width != render_extent_.width) {
        float ratio = static_cast<float>(render_extent_.width) /
                      static_cast<float>(swapchain_extent_.width);
        bias = std::log2(ratio) - 1.0f;
    }
    if (texture_sampler_) {
        vkDestroySampler(device_, texture_sampler_, nullptr);
        texture_sampler_ = VK_NULL_HANDLE;
    }
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    // Anisotropic filtering — keeps the terrain ground crisp at grazing
    // angles (the dominant "blurry everywhere" cause for a big flat
    // surface). Clamp to the device's supported max.
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_device_, &props);
    // 4x, not 16x: terrain is triplanar (3 albedo + 3 normal taps per
    // fragment), so anisotropy cost is multiplied 6x over a screen-
    // filling ground. 4x removes essentially all the grazing-angle blur
    // while keeping the per-frame cost sane (16x cratered it to ~20fps).
    float aniso = std::min(4.0f, props.limits.maxSamplerAnisotropy);
    si.anisotropyEnable = (aniso > 1.0f) ? VK_TRUE : VK_FALSE;
    si.maxAnisotropy = aniso;
    si.maxLod = VK_LOD_CLAMP_NONE;
    si.mipLodBias = bias;
    vk_check(vkCreateSampler(device_, &si, nullptr, &texture_sampler_),
             "texture sampler (fsr2 update)");
    g_texture_sampler_ci = si;      // (texture streaming's fade makes samplers like it: tex_stream_gpu.cpp)
    if (bias != 0.0f) {
        log::infof("[fsr2] texture sampler bias = %.2f", bias);
    }
}

// Bake grass eligibility into an RG8 texture once at level load.
//   R = presence  (low-freq FBM, smoothed 0..1)
//   G = slope mag (raw |в€‡h| clamped to [0..2] / 2 → [0..1])
// Storing them separately lets the shaders apply the slope-cutoff
// slider (`grass_slope_n_min`) at runtime without re-baking. Both
// raymarched grass + the terrain green-tint sample this same texture
// for consistent eligibility.

} // namespace vibe
