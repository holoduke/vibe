// GPU decals (docs/ARCHITECTURE.md "GPU decals"): one store of box decals on the GPU, after the
// reference game's deferred decals (its visibility / compaction, tile list and tiled compute
// shaders; the reading notes are outside the repo, dev/cd-shaders/decals).
//
// THE STORE: 8192 records of 80 bytes (state/gpu_decals.h GpuDecalRec = shaders/gpu_decal.glsl
// GpuDecal): a box (centre, three half axes - ay the projection axis), a look (decal_looks.glsl: the
// "atlas" of looks, made in the shader), which G-buffer channels it writes (colour, normal,
// roughness, wetness), whether it takes any face, people, vehicles, a seed, a tint, a strength and
// the height-aware ratio, and its time: birth, life, fade-in, fade-out on the store's clock - the GPU
// ages them, the CPU writes a record only when a decal is made. Slots [0, 1024) hold the authored set
// near the camera (ground_fx.cpp's moss, damp, litter, dirt, oil, mud: written again when its cell
// changes); [1024, 8192) are a RING for marks - the gun's scorch and holes, dried blood, tyre marks,
// crater earth: the oldest is written over, and the ring's oldest 256 fade out before that happens.
// The CPU keeps a copy; each frame-in-flight copy on the GPU (host-visible) takes only the slots
// changed since it was last written.
//
// EVERY FRAME, after the world pass (the depth is final, the walls' and the ground's screen-space
// displacement included) and before the deferred lighting (frame.cpp):
//   gpu_decal_cull.comp   one thread a slot: alive, near, big enough, box vs the four side planes;
//                         compacted with a subgroup ballot into <= 1024 visible, each with its
//                         rectangle of 16 x 16-pixel tiles
//   gpu_decal_bin.comp    one group a visible decal (indirect): a bit per decal in each tile of its
//                         rectangle (32 words a tile); a tile's first bit lists the tile
//   gpu_decal_apply.comp  one 16 x 16 group a listed tile (indirect): depth -> world position, the
//                         G-buffer read once, the tile's decals applied in order, the result kept
//   gpu_decal_write.*     one quad a listed tile (indirect draw): the changed pixels copied into the
//                         G-buffer and the scene colour (the pre-lit ground is tinted there). The
//                         G-buffer's formats (sRGB colour, 10:10:10:2) are render targets only.
//
// Switches: VIBE_NO_GPU_DECALS=1 (the old CPU route: ground_decals.glsl in the lighting, the gun's
// marks through ground_fx.cpp), VIBE_LOG_DECALS=1 (every 2 s: slots in use, tested, visible,
// tiles), VIBE_TEST_DECALS=1 (a row of every mark kind on the ground ahead of the player at start).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/gpu_decals.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_initializers.h"
#include "engine/log.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

namespace {
// = decal_looks.glsl kGd*, gpu_decal.glsl kGdc*
enum : int { kLookScorch = 8, kLookHole = 9, kLookBlood = 10, kLookTyre = 11, kLookCrater = 12 };
enum : uint32_t { kAlbedo = 1, kNormal = 2, kRough = 4, kWet = 8, kOmni = 16, kVehicles = 32, kPeople = 64 };

struct GdPC {
    glm::mat4 vp, inv_vp;
    glm::vec4 planes[4];
    glm::vec4 eye, screen, params;
    glm::uvec4 ring;
};
static_assert(sizeof(GdPC) == 256, "gpu_decal.glsl GdPC");

const bool kOff = std::getenv("VIBE_NO_GPU_DECALS") && std::atoi(std::getenv("VIBE_NO_GPU_DECALS")) != 0;

VkBuffer gd_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage, bool host, VmaAllocation& alloc, void** mapped) {
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = size;
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    if (host) aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocationInfo ai{};
    if (vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (mapped) *mapped = ai.pMappedData;
    return b;
}

uint64_t g_seq = 0;                     // the store's change counter (a slot's `changed` is the count at its change)
}  // namespace

bool VulkanEngine::gpu_decals_on() const {
    return !kOff && deferred_lighting_active_ && !(gdec_ && gdec_->failed);
}

// The store's CPU side, made on first use (marks may come before the first frame draws them).
template <class GS>
static GS* gd_state(GS*& p) {
    if (!p) {
        p = new GS();
        p->rec.assign(GS::kCap, GpuDecalRec{});
        p->changed.assign(GS::kCap, 0);
        p->t0 = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        p->log = std::getenv("VIBE_LOG_DECALS") && std::atoi(std::getenv("VIBE_LOG_DECALS")) != 0;
    }
    return p;
}

template <class GS>
static float gd_clock(const GS& S) {
    return float(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - S.t0);
}

template <class Spec>
static GpuDecalRec gd_record(const Spec& s, float now) {
    GpuDecalRec r{};
    r.c  = glm::vec4(s.c, now + s.delay);
    r.ax = glm::vec4(s.ax, s.life > 0.0f ? s.life : 0.0f);
    r.ay = glm::vec4(s.ay, std::max(s.fade_in, 0.0f));
    r.az = glm::vec4(s.az, std::max(s.fade_out, 0.0f));
    uint32_t seed_bits;
    std::memcpy(&seed_bits, &s.seed, 4);
    r.p = glm::uvec4(uint32_t(s.look & 0xFF) | ((s.flags & 0xFFu) << 8), seed_bits,
                     glm::packUnorm4x8(glm::clamp(s.tint, glm::vec4(0.0f), glm::vec4(1.0f))),
                     glm::packHalf2x16(glm::vec2(glm::clamp(s.strength, 0.0f, 1.0f), glm::clamp(s.ratio, 0.0f, 1.0f))));
    return r;
}

void VulkanEngine::gpu_decal_add(const GpuDecalSpec& s) {
    if (!gpu_decals_on()) return;
    if (!std::isfinite(s.c.x + s.c.y + s.c.z) || glm::dot(s.ay, s.ay) <= 0.0f) return;
    GpuDecalState& S = *gd_state(gdec_);
    const uint32_t slot = GpuDecalState::kAuthored + S.ring_head;
    S.rec[slot] = gd_record(s, gd_clock(S));
    S.changed[slot] = ++g_seq;
    S.used = std::max(S.used, slot + 1);
    if (++S.ring_head == GpuDecalState::kRing) { S.ring_head = 0; S.ring_wrapped = true; }
    ++S.added;
}

void VulkanEngine::gpu_decals_authored(const std::vector<GpuDecalSpec>& set) {
    GpuDecalState& S = *gd_state(gdec_);
    const float now = gd_clock(S);
    const uint32_t n = uint32_t(std::min<size_t>(set.size(), GpuDecalState::kAuthored));
    for (uint32_t i = 0; i < n; ++i) {
        GpuDecalSpec s = set[i];
        s.delay = -1.0e6f;                 // (shown at once, for ever, no fade-in)
        S.rec[i] = gd_record(s, now);
        S.changed[i] = ++g_seq;
    }
    for (uint32_t i = n; i < S.authored_n; ++i) { S.rec[i] = GpuDecalRec{}; S.changed[i] = ++g_seq; }   // (zero axes: never seen)
    S.authored_n = n;
    S.used = std::max(S.used, n);
    if (S.log) log::infof("[decals] authored set: %u decals", n);
}

void VulkanEngine::gpu_decals_shift(glm::dvec2 s) {
    if (!gdec_) return;
    GpuDecalState& S = *gdec_;
    for (uint32_t i = 0; i < S.used; ++i) {
        S.rec[i].c.x -= float(s.x);
        S.rec[i].c.z -= float(s.y);
        S.changed[i] = ++g_seq;
    }
    for (auto& [car, w] : S.tyre_last) for (glm::vec4& p : w) { p.x -= float(s.x); p.z -= float(s.y); }
}

// TYRE MARKS (jeep.cpp jeep_marks, every wheel of a simulated car every frame): where a tyre slides -
// sideways past its grip, spinning, or locked under the brake (k: how hard, 0..1) - it lays a strip
// of decals along its way, a piece every 0.35 m or more, each a little longer than its step so they
// overlap. On a hard surface (the road, a slab) black rubber; on the open ground a fainter dark rut.
void VulkanEngine::gpu_decal_tyre(const void* car, int wheel, glm::vec3 at, glm::vec3 half_across, glm::vec3 up, float k, bool hard) {
    if (!gpu_decals_on() || wheel < 0 || wheel > 3) return;
    GpuDecalState& S = *gd_state(gdec_);
    if (S.tyre_last.size() > 64) S.tyre_last.clear();
    auto& slot = S.tyre_last[car];
    glm::vec4& last = slot[size_t(wheel)];
    if (k < (hard ? 0.08f : 0.25f)) { last.w = 0.0f; return; }
    if (last.w == 0.0f) { last = glm::vec4(at, 1.0f); return; }
    const glm::vec3 d = at - glm::vec3(last);
    const float len = glm::length(d);
    if (len < 0.35f) return;
    if (len > 3.0f) { last = glm::vec4(at, 1.0f); return; }       // (a jump: a new mark)
    const glm::vec3 along = d / len;
    const glm::vec3 across = glm::normalize(glm::cross(up, along) + glm::vec3(1e-6f)) * std::max(glm::length(half_across), 0.06f);
    GpuDecalSpec s;
    s.c = 0.5f * (at + glm::vec3(last));
    s.ax = along * (0.5f * len + 0.12f);
    s.ay = glm::normalize(up) * 0.28f;
    s.az = across;
    s.look = kLookTyre;
    s.flags = kAlbedo | kRough;
    s.strength = std::min(1.0f, k * 1.25f) * (hard ? 0.9f : 0.45f);
    s.ratio = 0.6f;
    s.seed = float((wheel * 7 + int(S.added)) % 97) * 0.37f;
    s.life = hard ? 240.0f : 120.0f;
    s.fade_in = 0.05f;
    s.fade_out = hard ? 60.0f : 40.0f;
    gpu_decal_add(s);
    last = glm::vec4(at, 1.0f);
}

void VulkanEngine::destroy_gpu_decals() {
    if (!gdec_) return;
    GpuDecalState& S = *gdec_;
    for (auto& F : S.fr) {
        if (F.store) vmaDestroyBuffer(allocator_, F.store, F.store_alloc);
        if (F.rb) vmaDestroyBuffer(allocator_, F.rb, F.rb_alloc);
    }
    if (S.ctl) vmaDestroyBuffer(allocator_, S.ctl, S.ctl_alloc);
    if (S.mask) vmaDestroyBuffer(allocator_, S.mask, S.mask_alloc);
    if (S.out) vmaDestroyBuffer(allocator_, S.out, S.out_alloc);
    for (VkPipeline p : { S.cull, S.bin, S.apply, S.write }) if (p) vkDestroyPipeline(device_, p, nullptr);
    for (VkShaderModule m : S.mods) if (m) vkDestroyShaderModule(device_, m, nullptr);
    if (S.layout) vkDestroyPipelineLayout(device_, S.layout, nullptr);
    if (S.pool) vkDestroyDescriptorPool(device_, S.pool, nullptr);
    if (S.set_layout) vkDestroyDescriptorSetLayout(device_, S.set_layout, nullptr);
    delete gdec_;
    gdec_ = nullptr;
}

// (a template: the state's type is private to VulkanEngine, named only by its members)
template <class GS>
static bool gd_init(VkDevice dev, VmaAllocator al, GS& S, VkFormat scene_fmt, VkFormat g0_fmt, VkFormat g1_fmt) {
    const std::string sd = VIBE_SHADER_DIR;
    const char* names[5] = { "gpu_decal_cull.comp", "gpu_decal_bin.comp", "gpu_decal_apply.comp", "gpu_decal_write.vert", "gpu_decal_write.frag" };
    for (int i = 0; i < 5; ++i) {
        S.mods[i] = vkpipe::load_shader_module(dev, sd + "/" + names[i] + ".spv");
        if (!S.mods[i]) return false;
    }
    VkDescriptorSetLayoutBinding b[8]{};
    for (uint32_t i = 0; i < 8; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i < 4 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = i < 4 ? (VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT) : VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    lci.bindingCount = 8; lci.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev, &lci, nullptr, &S.set_layout) != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    if (vkCreateDescriptorPool(dev, &pci, nullptr, &S.pool) != VK_SUCCESS) return false;
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GdPC) };
    VkPipelineLayoutCreateInfo pli{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1; pli.pSetLayouts = &S.set_layout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &S.layout) != VK_SUCCESS) return false;
    for (int i = 0; i < 3; ++i) {
        VkComputePipelineCreateInfo cci{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.stage.module = S.mods[i];
        cci.stage.pName = "main";
        cci.layout = S.layout;
        VkPipeline& p = i == 0 ? S.cull : i == 1 ? S.bin : S.apply;
        if (vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &p) != VK_SUCCESS) return false;
    }
    vkpipe::GraphicsPipelineConfig c{};
    c.vert = S.mods[3];
    c.frag = S.mods[4];
    c.layout = S.layout;
    c.color_formats = { scene_fmt, g0_fmt, g1_fmt };
    c.depth_format = VK_FORMAT_UNDEFINED;
    c.cull = VK_CULL_MODE_NONE;
    c.depth_test = false;
    c.depth_write = false;
    S.write = vkpipe::build_graphics_pipeline(dev, c);
    if (!S.write) return false;

    const VkBufferUsageFlags sb = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    S.ctl  = gd_buffer(al, GS::kCtlSize, sb | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, S.ctl_alloc, nullptr);
    S.mask = gd_buffer(al, VkDeviceSize(GS::kMaxScreenTiles) * 33 * 4, sb | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, S.mask_alloc, nullptr);
    S.out  = gd_buffer(al, VkDeviceSize(GS::kMaxTiles) * 256 * 16 + VkDeviceSize(GS::kMaxTiles) * 8 * 4, sb, false, S.out_alloc, nullptr);
    if (!S.ctl || !S.mask || !S.out) return false;
    for (auto& F : S.fr) {
        F.store = gd_buffer(al, sizeof(GpuDecalRec) * GS::kCap, sb, true, F.store_alloc, &F.store_map);
        F.rb = gd_buffer(al, 64, VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, F.rb_alloc, nullptr);
        if (!F.store || !F.store_map || !F.rb) return false;
        {   // (the read-back: host-readable)
            vmaDestroyBuffer(al, F.rb, F.rb_alloc);
            VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
            bci.size = 64; bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO;
            aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VmaAllocationInfo ai{};
            if (vmaCreateBuffer(al, &bci, &aci, &F.rb, &F.rb_alloc, &ai) != VK_SUCCESS) return false;
            F.rb_map = ai.pMappedData;
        }
        VkDescriptorSetAllocateInfo dai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = S.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.set_layout;
        if (vkAllocateDescriptorSets(dev, &dai, &F.set) != VK_SUCCESS) return false;
        VkDescriptorBufferInfo bi[4] = { { F.store, 0, VK_WHOLE_SIZE }, { S.ctl, 0, VK_WHOLE_SIZE }, { S.mask, 0, VK_WHOLE_SIZE }, { S.out, 0, VK_WHOLE_SIZE } };
        VkWriteDescriptorSet w[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = F.set; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(dev, 4, w, 0, nullptr);
    }
    return true;
}

// VIBE_TEST_DECALS=1: a row of every mark kind on the ground ahead of the player (once, at the
// 30th frame): scorch + hole, dried blood, a tyre skid (S-curve of pieces), crater earth, and a
// wet patch - for a screenshot.
template <class Spec, class Ground, class Add>
static void gd_test_row(glm::vec3 eye, float yaw, Ground ground, Add add) {
    const glm::vec3 fw(std::sin(yaw), 0.0f, -std::cos(yaw)), rt(std::cos(yaw), 0.0f, std::sin(yaw));
    auto at = [&](float f, float r) { glm::vec3 p = eye + fw * f + rt * r; p.y = ground(p.x, p.z); return p; };
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    Spec s;
    // scorch + hole
    s = {}; s.c = at(5.0f, -1.6f); s.ax = rt * 0.5f; s.ay = up * 0.3f; s.az = fw * 0.5f; s.look = kLookScorch; s.flags = kAlbedo | kRough; s.ratio = 0.6f; s.seed = 0.3f; add(s);
    s.look = kLookHole; s.ax = rt * 0.09f; s.az = fw * 0.09f; s.ratio = 1.0f; add(s);
    // dried blood
    s = {}; s.c = at(5.0f, 0.0f); s.ax = rt * 0.45f; s.ay = up * 0.3f; s.az = fw * 0.38f; s.look = kLookBlood; s.flags = kAlbedo | kRough; s.ratio = 0.8f; s.seed = 1.7f; add(s);
    // a skid: a curve of overlapping pieces, two tyres
    for (int t = 0; t < 2; ++t)
        for (int i = 0; i < 14; ++i) {
            const float f0 = 3.5f + 0.45f * float(i), f1 = f0 + 0.45f;
            const float side = 1.4f + 0.75f * float(t);
            glm::vec3 a = at(f0, side + 0.5f * std::sin(f0 * 0.5f)), b = at(f1, side + 0.5f * std::sin(f1 * 0.5f));
            const glm::vec3 d = b - a; const float len = glm::length(d);
            s = {}; s.c = 0.5f * (a + b); s.ax = d / len * (0.5f * len + 0.12f); s.ay = up * 0.28f;
            s.az = glm::normalize(glm::cross(up, d / len)) * 0.11f; s.look = kLookTyre; s.flags = kAlbedo | kRough; s.ratio = 0.6f; s.strength = 0.9f; s.seed = float(i);
            add(s);
        }
    // crater earth
    s = {}; s.c = at(9.0f, -0.5f); s.ax = rt * 2.2f; s.ay = up * 1.2f; s.az = fw * 2.2f; s.look = kLookCrater; s.flags = kAlbedo | kRough | kNormal; s.ratio = 0.9f; s.seed = 4.2f; add(s);
    // a wet patch
    s = {}; s.c = at(7.0f, -2.6f); s.ax = rt * 0.9f; s.ay = up * 0.3f; s.az = fw * 0.7f; s.look = 13; s.flags = kWet; s.ratio = 1.0f; s.seed = 2.0f; add(s);
    log::infof("[decals] VIBE_TEST_DECALS: a row of marks laid 3.5 - 11 m ahead of (%.1f, %.1f, %.1f)", double(eye.x), double(eye.y), double(eye.z));
}

void VulkanEngine::gpu_decals_render(VkCommandBuffer cmd) {
    if (!gpu_decals_on()) return;
    GpuDecalState& S = *gd_state(gdec_);
    if (!S.inited) {
        S.inited = true;
        if (!gd_init(device_, allocator_, S, scene_color_format_, gbuffer0_format_, gbuffer1_format_)) {
            S.failed = true;
            log::warnf("[decals] the GPU decals could not be set up (shader missing?): the old route draws the decals");
            return;
        }
        log::infof("[decals] GPU decal store ready: %u slots (%u authored, %u ring)", GpuDecalState::kCap, GpuDecalState::kAuthored, GpuDecalState::kRing);
    }
    static const bool test = std::getenv("VIBE_TEST_DECALS") && std::atoi(std::getenv("VIBE_TEST_DECALS")) != 0;
    static bool test_done = false;
    if (test && !test_done && frame_number_ >= 30) {
        test_done = true;
        gd_test_row<GpuDecalSpec>(player_.position, player_.yaw,
                    [this](float x, float z) { return people_ground(x, z); },
                    [this](const GpuDecalSpec& s) { gpu_decal_add(s); });
    }
    S.now = gd_clock(S);
    GpuDecalState::PerFrame& F = S.fr[frame_number_ % kFrameOverlap];

    // (this frame slot's last use has finished: its read-back can be read)
    if (S.log && F.rb_written && frame_number_ % 120 < kFrameOverlap) {
        F.rb_written = false;
        vmaInvalidateAllocation(allocator_, F.rb_alloc, 0, VK_WHOLE_SIZE);
        uint32_t c[16];
        std::memcpy(c, F.rb_map, sizeof(c));
        log::infof("[decals] store: %u slots in use (%u authored, ring head %u%s), %u made in the last 2 s; GPU: %u tested, %u visible (%u binned), %u tiles listed (of %u x %u)",
                   S.used, S.authored_n, S.ring_head, S.ring_wrapped ? ", wrapped" : "", S.added, c[2], c[0], c[4], c[1],
                   (render_extent_.width + 15) / 16, (render_extent_.height + 15) / 16);
        S.added = 0;
    }
    if (S.used == 0) return;
    const uint32_t W = render_extent_.width, H = render_extent_.height;
    const uint32_t tx = (W + GpuDecalState::kTile - 1) / GpuDecalState::kTile, ty = (H + GpuDecalState::kTile - 1) / GpuDecalState::kTile;
    if (tx * ty > GpuDecalState::kMaxScreenTiles) return;

    // This frame's store copy: the slots changed since it was last written.
    {
        auto* dst = static_cast<GpuDecalRec*>(F.store_map);
        uint32_t lo = UINT32_MAX, hi = 0;
        for (uint32_t i = 0; i < S.used; ++i)
            if (S.changed[i] > F.synced) { dst[i] = S.rec[i]; lo = std::min(lo, i); hi = i; }
        if (lo != UINT32_MAX) vmaFlushAllocation(allocator_, F.store_alloc, VkDeviceSize(lo) * sizeof(GpuDecalRec), VkDeviceSize(hi - lo + 1) * sizeof(GpuDecalRec));
        F.synced = g_seq;
    }

    // Images into this frame slot's set (a resize makes new views)
    {
        VkDescriptorImageInfo ii[4] = {
            { linear_sampler_, depth_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { linear_sampler_, gbuffer0_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { linear_sampler_, gbuffer1_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { linear_sampler_, scene_color_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        VkWriteDescriptorSet w[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = F.set; w[i].dstBinding = 4 + i;
            w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
        }
        vkUpdateDescriptorSets(device_, 4, w, 0, nullptr);
    }

    // ---- Counters and the tiles' bits to zero (after last frame's passes read them) ----
    VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);
    const uint32_t head[16] = { 0, 0, 0, 0,  0, 1, 1, 0,  0, 1, 1, 0,  6, 0, 0, 0 };
    vkCmdUpdateBuffer(cmd, S.ctl, 0, sizeof(head), head);
    vkCmdFillBuffer(cmd, S.mask, 0, VkDeviceSize(tx) * ty * 33 * 4, 0u);
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);

    // ---- The push constants: camera, screen, the ring ----
    const FrameView& fv = current_frame_view_;
    GdPC pc{};
    pc.vp = fv.vp;
    pc.inv_vp = fv.inv_vp;
    for (int i = 0; i < 4; ++i) pc.planes[i] = fv.frustum.planes[i];
    pc.eye = glm::vec4(fv.eye_pos, S.now);
    pc.screen = glm::vec4(float(W), float(H), float(tx), float(ty));
    pc.params = glm::vec4(float(S.used), 260.0f, 0.5f * float(H) * std::abs(fv.proj[1][1]), 0.75f);
    pc.ring = glm::uvec4(GpuDecalState::kAuthored, GpuDecalState::kRing, GpuDecalState::kAuthored + S.ring_head, S.ring_wrapped ? 1u : 0u);

    auto compute_to_compute = [&](VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
        mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mb.dstStageMask  = dst_stage;
        mb.dstAccessMask = dst_access;
        vkCmdPipelineBarrier2(cmd, &dep);
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &F.set, 0, nullptr);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
    // cull
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.cull);
    vkCmdDispatch(cmd, (S.used + 63) / 64, 1, 1);
    compute_to_compute(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                       VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    // bin (a group per visible decal)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.bin);
    vkCmdDispatchIndirect(cmd, S.ctl, 16);
    compute_to_compute(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                       VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    // apply (a group per listed tile)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.apply);
    vkCmdDispatchIndirect(cmd, S.ctl, 32);
    compute_to_compute(VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                       VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    if (S.log) {
        VkBufferCopy cp{ 0, 0, 64 };
        vkCmdCopyBuffer(cmd, S.ctl, F.rb, 1, &cp);
        F.rb_written = true;
    }

    // ---- write: the changed pixels into the scene colour and the G-buffer ----
    const vkinit::ImageTransition to_att[] = {
        { scene_color_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { gbuffer0_image_,    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { gbuffer1_image_,    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
    };
    vkinit::transition_images_batch(cmd, to_att, 3);
    VkRenderingAttachmentInfo at[3] = {
        vkinit::color_attachment_info(scene_color_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        vkinit::color_attachment_info(gbuffer0_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        vkinit::color_attachment_info(gbuffer1_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) };
    VkRect2D sc{ { 0, 0 }, render_extent_ };
    VkRenderingInfo ri{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    ri.renderArea = sc; ri.layerCount = 1; ri.colorAttachmentCount = 3; ri.pColorAttachments = at;
    vkCmdBeginRendering(cmd, &ri);
    VkViewport vpt{ 0.0f, 0.0f, float(W), float(H), 0.0f, 1.0f };
    vkCmdSetViewport(cmd, 0, 1, &vpt);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.write);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &F.set, 0, nullptr);
    vkCmdDrawIndirect(cmd, S.ctl, 48, 1, sizeof(VkDrawIndirectCommand));
    vkCmdEndRendering(cmd);
    const vkinit::ImageTransition to_read[] = {
        { scene_color_image_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { gbuffer0_image_,    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { gbuffer1_image_,    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    vkinit::transition_images_batch(cmd, to_read, 3);
}

}  // namespace vibe
