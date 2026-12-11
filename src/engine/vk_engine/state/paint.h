#pragma once
// Painted markings on the GPU (vk_engine/render/paint.cpp; shaders/paint.glsl - keep the layouts the same; the file and
// the bake: engine/paint.h). Private to paint.cpp - vk_engine.h only knows the name of this struct and holds a pointer
// to it (marks_paint_). Made on first use, freed by destroy_paint().

#include "engine/vk_engine.h"
#include "engine/paint.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace vibe {

// = paint.glsl PaintRec (96 bytes): one box in the chart
struct GpuPaintRec {
    glm::vec4  c;      // centre, w half height
    glm::vec4  u;      // unit axis along, w half length
    glm::vec4  v;      // unit axis across, w half width
    glm::vec4  s;      // rect: dash on, off, phase; tile: the hatch's normal in (u, v), spacing, stripe width
    glm::vec4  k;      // x slope (rise per metre along u), y wear, z seed
    glm::uvec4 p;      // x shape | any << 8; y colour RGBA8 (linear); z atlas layer | tile slot << 16
};
static_assert(sizeof(GpuPaintRec) == 96, "paint.glsl PaintRec");

struct PaintConst {
    static constexpr uint32_t kMaxDraw   = 16384;    // boxes drawn a frame at most
    static constexpr uint32_t kLayers    = 32;       // the atlas: layer 0 the shared glyphs, the others a package's own tiles
    static constexpr uint32_t kLayerSide = 512;      // 8 x 8 tiles of 64
    static constexpr uint32_t kPerLayer  = 64;
    static constexpr uint32_t kUploadLayers = 4;     // layers sent a frame at most (the staging buffer's room)
    // (how far a box is drawn: its own range - paint::draw_range, `range R` or by its size)
    static constexpr float    kMinFeaturePx = 0.2f;  // a box whose finest feature is under this many pixels is not drawn
};
struct PaintImg { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE; };

struct VulkanEngine::PaintState : PaintConst {

    // A SOURCE of paint: a package's file (in its frame, placed by its X), the world file, or a list laid by code
    // (home coordinates: drawn while the engine is in home's chart).
    struct Source {
        int rank = 0;                                // the draw order between sources (then each decal's order and file order)
        std::string file;                            // what it was read from
        std::vector<paint::Decal> decals;            // in its own frame
        std::vector<paint::Tile>  tiles;
        std::vector<uint32_t> layers;                // the atlas layers its tiles are in
        bool uploaded = true;                        // its tiles are in the atlas
        bool home = false;                           // home coordinates (world, code): only in home's chart
        glm::mat4 X{1.0f};
        bool placed = false;
        std::vector<GpuPaintRec> recs;               // in the chart
        std::vector<glm::vec4> spheres;              // their bounds (centre, radius)
        std::vector<glm::vec2> reach;                // x the range it is drawn to, y its finest feature (metres)
    };
    std::map<std::string, Source> src;               // "pkg:<id>", "world", "code:<name>"
    int next_rank = 0;
    bool merged_dirty = true;
    struct Entry { GpuPaintRec r; glm::vec4 sphere; glm::vec2 reach; };
    std::vector<Entry> all;                          // every source's boxes, in drawing order
    uint32_t chart_serial = ~0u;
    uint64_t poll_frame = 0;
    bool world_read = false;

    // the atlas
    PaintImg atlas;
    VkSampler sampler = VK_NULL_HANDLE;
    std::array<bool, kLayers> layer_used{};
    struct Upload { uint32_t layer; std::vector<uint8_t> bytes; };      // a whole layer (kLayerSide^2)
    std::vector<Upload> uploads;
    bool atlas_ready = false;                        // its layout is SHADER_READ_ONLY (after the first upload)

    // the G-buffer's copies the shader reads (material, normal) while it writes the G-buffer itself
    PaintImg g0c, g1c;
    VkExtent2D copy_extent{ 0, 0 };
    struct Retired { PaintImg img; uint64_t frame; };
    std::vector<Retired> retired;

    struct PerFrame {
        VkBuffer recs = VK_NULL_HANDLE; VmaAllocation recs_alloc = nullptr; void* recs_map = nullptr;
        VkBuffer stage = VK_NULL_HANDLE; VmaAllocation stage_alloc = nullptr; void* stage_map = nullptr;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    std::array<PerFrame, kFrameOverlap> fr{};

    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool      pool = VK_NULL_HANDLE;
    VkPipelineLayout      layout = VK_NULL_HANDLE;
    VkPipeline            pipe = VK_NULL_HANDLE;
    VkShaderModule        mods[2] = {};
    bool inited = false, failed = false;

    bool log = false;
    uint32_t drawn = 0;                              // boxes drawn the last frame
};

} // namespace vibe
