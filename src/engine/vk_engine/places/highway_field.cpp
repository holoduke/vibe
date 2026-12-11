// The highways' field for the shaders (engine/highway.h: bake()).
//
// Two 1024 x 1024 RGBA8 textures in normal-texture slots kTexRoadField and + 1: the distance
// to the nearest road line, the road's height and the distance along it, for a 4096 m window
// round the camera. Baked again when the camera has moved 600 m from the window's centre (a
// few milliseconds on the main thread) and copied into the textures with that frame's other
// uploads, through one staging buffer per frame in flight. The scene block tells the shader
// where the window is (scene.hw_info) and where in it there is road (scene.hw_bbox).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/scene_ubo.h"
#include "engine/jobs.h"
#include "engine/vk_initializers.h"
#include "engine/highway.h"
#include "engine/road_field_window.h"
#include "engine/globe.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>

namespace vibe {

namespace {

struct HwField {
    bool        made = false;                 // the two textures exist and are bound
    VkImage     image[2]{};
    VkBuffer    stage[kFrameOverlap]{};
    VmaAllocation stage_alloc[kFrameOverlap]{};
    void*       stage_map[kFrameOverlap]{};
    std::vector<uint8_t> px[2];
    bool        upload_pending = false;
    bool        fresh = false;                // the images were just made: their first copy goes from UNDEFINED
    bool        valid = false;
    uint32_t    serial = 0;                   // the chart the field was baked in (globe::chart_serial)
    glm::vec2   center{1e9f};
    // (a rebake on a worker: its own pixels and junctions, swapped in when done; `moved`: the
    //  coordinate shift that happened while it ran - hw_shift)
    std::future<bool> job;
    std::vector<uint8_t> jpx[2];
    glm::vec4   jbbox{0.0f}, jjn[4 * highway::kJnMax]{};
    glm::vec2   jcenter{0.0f}, moved{0.0f};
    uint32_t    jserial = 0;
};
HwField g_hw;
constexpr VkDeviceSize kBytes = VkDeviceSize(highway::kFieldN) * highway::kFieldN * 4;
glm::vec4 g_hw_jn[4 * highway::kJnMax]{};     // the junctions' records for the scene block (highway.h Junction), in the field's coordinates

// A NEW WINDOW IS IN USE (engine/road_field_window.h - the rule and why): the ground it holds road in and the window
// before it did not hold is drawn again in the baked ground texture, whose pictures keep what they read from the field.
// `redraw(x0, z0, x1, z1)`: terrain_bake_redraw.
template <class Redraw>
void hw_window_changed(bool was_valid, glm::vec2 was, bool any, glm::vec4 bbox, Redraw&& redraw) {
    static const bool off = std::getenv("VIBE_ROAD_FIELD_NO_REDO") != nullptr;      // VIBE_ROAD_FIELD_NO_REDO=1: a new road field does not have the baked ground drawn again where it brings road (before 2026-12-11: roads drawn as grass after a fast travel - a before / after picture)
    if (off || !any) return;
    glm::vec4 box[4];
    const int n = road_field_window::redo_boxes(was_valid, was, highway::kFieldSide, bbox, box);
    for (int i = 0; i < n; ++i) redraw(box[i].x, box[i].y, box[i].z, box[i].w);
}

}  // namespace

static_assert(sizeof(SceneUBO::hw_jn) == sizeof(glm::vec4) * 4 * highway::kJnMax, "scene.hw_jn holds kJnMax junctions");
const glm::vec4* hw_junction_scene() { return g_hw_jn; }

void VulkanEngine::hw_poll() {
    if (!scene_desc_set_ || !highway::ready()) return;
    HwField& F = g_hw;
    // In home's chart, or in one near enough for home's roads to be in it (engine/globe.h Ring).
    const globe::Ring rg = globe::ring_now();
    const bool home = globe::current().home || rg.on;
    const glm::vec3 eye = player_.eye_position();
    if (F.serial != globe::chart_serial()) { F.serial = globe::chart_serial(); F.valid = false; }     // (another chart: other coordinates)
    if (!home || eye.y - rt_.water_level > 3000.0f) {             // (too far from home's roads, or far above them: no field)
        F.valid = false;
        hw_info_ = glm::vec4(0.0f);
        return;
    }
    const glm::vec2 e2(eye.x, eye.z);
    // A rebake that ran on a worker (later ones: the first is made here, the textures need it):
    // taken when done - into this frame's upload - unless the chart changed meanwhile.
    if (F.job.valid()) {
        if (F.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const bool any = F.job.get();
        if (F.jserial == globe::chart_serial()) {
            F.px[0].swap(F.jpx[0]); F.px[1].swap(F.jpx[1]);
            const glm::vec2 c = F.jcenter - F.moved;
            glm::vec4 bb = F.jbbox - glm::vec4(F.moved, F.moved);
            for (int r = 0; r < highway::kJnMax; ++r) { g_hw_jn[4 * r] = F.jjn[4 * r] - glm::vec4(F.moved, 0.0f, 0.0f); for (int q = 1; q < 4; ++q) g_hw_jn[4 * r + q] = F.jjn[4 * r + q]; }
            hw_window_changed(F.valid, F.center, any, bb, [this](float x0, float z0, float x1, float z1) { terrain_bake_redraw(x0, z0, x1, z1); });
            F.center = c; F.valid = true; F.upload_pending = true;
            hw_info_ = any ? glm::vec4(c.x, c.y, 1.0f, highway::kFieldSide) : glm::vec4(0.0f);
            hw_bbox_ = bb;
        }
        return;
    }
    // (engine/road_field_window.h step: keep it, make a new one on a worker, or - after a jump - make it now)
    static const bool no_jump_rule = std::getenv("VIBE_ROAD_FIELD_NO_REDO") != nullptr;
    road_field_window::Step how = road_field_window::step(F.valid, glm::distance(e2, F.center));
    if (how == road_field_window::Step::Keep) return;
    if (no_jump_rule && F.valid) how = road_field_window::Step::Worker;
    const glm::vec2 c = glm::round(e2 / 256.0f) * 256.0f;
    const bool had = F.valid; const glm::vec2 had_c = F.center;
    if (F.made && how == road_field_window::Step::Worker) {
        // (a few million distance tests: on a worker - it was tens of ms on the main thread every 600 m;
        //  the old field stays in use meanwhile, 600 m from the edge of its 4 km window)
        F.jcenter = c; F.moved = glm::vec2(0.0f); F.jserial = globe::chart_serial();
        F.job = std::async(std::launch::async, [&F, c, rg]() { jobs::Background bg; return highway::bake(c, F.jpx[0], F.jpx[1], F.jbbox, rg, F.jjn); });
        return;
    }
    glm::vec4 bbox(0.0f);
    const bool any = highway::bake(c, F.px[0], F.px[1], bbox, rg, g_hw_jn);
    // (no window before this one, or one of another chart, or the eye was too high for one: all of its road; after a
    //  jump: what the window before it did not hold)
    hw_window_changed(had, had_c, any, bbox, [this](float x0, float z0, float x1, float z1) { terrain_bake_redraw(x0, z0, x1, z1); });
    F.center = c;
    F.valid = true;
    if (!F.made) {
        // The first time: make the two images and put them in their slots. Made here at exactly kFieldN x kFieldN,
        // one level: the field is data (distances, heights), and record_hw_upload copies whole kFieldN-sized bakes
        // into it. (Until 2026-12-10 they came from upload_texture_from_pixels, which near the video-memory budget
        // makes a smaller picture - 512 for 1024 - and every later bake was then copied past the image's end.)
        // Their first contents go up with this frame's uploads (record_hw_upload, from UNDEFINED).
        vkDeviceWaitIdle(device_);      // (once: frames in flight read the placeholder in the slot until now)
        for (int k = 0; k < 2; ++k) {
            VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
            ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R8G8B8A8_UNORM;
            ici.extent = { uint32_t(highway::kFieldN), uint32_t(highway::kFieldN), 1 };
            ici.mipLevels = 1; ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            VkImage img = VK_NULL_HANDLE; VmaAllocation mem = nullptr; VkImageView view = VK_NULL_HANDLE;
            // (no memory: the field is not valid - it said so before its images existed, and nothing tried again until
            //  the eye had moved 600 m, with a picture never filled in the slot)
            if (vmaCreateImage(allocator_, &ici, &aci, &img, &mem, nullptr) != VK_SUCCESS) { F.valid = false; return; }
            VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
            vci.image = img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = VK_FORMAT_R8G8B8A8_UNORM;
            vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (vkCreateImageView(device_, &vci, nullptr, &view) != VK_SUCCESS) { vmaDestroyImage(allocator_, img, mem); F.valid = false; return; }
            TextureSlot old = normal_textures_[kTexRoadField + k];
            normal_textures_[kTexRoadField + k] = { img, mem, view };      // (freed with the other slots at shutdown)
            F.image[k] = img;
            VkDescriptorImageInfo ii{ texture_sampler_, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkWriteDescriptorSet w{};
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = scene_desc_set_; w.dstBinding = 4; w.dstArrayElement = uint32_t(kTexRoadField + k); w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &ii;
            vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
            if (old.view) vkDestroyImageView(device_, old.view, nullptr);
            if (old.image) { texture_stream_forget(old.image); vmaDestroyImage(allocator_, old.image, old.alloc); }
        }
        F.made = true;
        F.fresh = true;
        F.upload_pending = true;                                  // (record_hw_upload, this frame: the first contents)
    } else {
        F.upload_pending = true;                                  // (record_hw_upload, this frame)
    }
    // (the scene block is written this frame, before the upload is recorded: both are this frame's)
    hw_info_ = any ? glm::vec4(c.x, c.y, 1.0f, highway::kFieldSide) : glm::vec4(0.0f);
    hw_bbox_ = bbox;
}

// The engine's coordinates have shifted by whole tiles. What the field holds - distances,
// heights, metres along the road - does not depend on coordinates; only where its window lies
// does. So the window is moved and the field stays as it is.
void VulkanEngine::hw_shift(glm::dvec2 s) {
    HwField& F = g_hw;
    if (F.job.valid()) { F.moved += glm::vec2(s); F.jserial = globe::chart_serial(); }      // (a rebake running: its window is shifted when it is taken - the same chart, new coordinates)
    if (!F.valid) return;
    F.center -= glm::vec2(s);
    F.serial = globe::chart_serial();
    if (hw_info_.z > 0.5f) {
        hw_info_.x -= float(s.x); hw_info_.y -= float(s.y);
        hw_bbox_ -= glm::vec4(float(s.x), float(s.y), float(s.x), float(s.y));
        for (int r = 0; r < highway::kJnMax; ++r) { g_hw_jn[4 * r].x -= float(s.x); g_hw_jn[4 * r].y -= float(s.y); }
    }
}

void VulkanEngine::record_hw_upload(VkCommandBuffer cmd, uint32_t slot) {
    HwField& F = g_hw;
    if (!F.upload_pending || !F.made) return;
    F.upload_pending = false;
    slot %= kFrameOverlap;
    if (!F.stage[slot]) {
        VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.size = kBytes * 2;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo ai{};
        if (vmaCreateBuffer(allocator_, &bci, &aci, &F.stage[slot], &F.stage_alloc[slot], &ai) != VK_SUCCESS) { F.upload_pending = true; return; }      // (tried again next frame: the bake is not lost)
        F.stage_map[slot] = ai.pMappedData;
    }
    for (int k = 0; k < 2; ++k) {
        if (F.px[k].size() != size_t(kBytes)) return;
        std::memcpy(static_cast<uint8_t*>(F.stage_map[slot]) + size_t(kBytes) * size_t(k), F.px[k].data(), size_t(kBytes));
    }
    vmaFlushAllocation(allocator_, F.stage_alloc[slot], 0, VK_WHOLE_SIZE);
    for (int k = 0; k < 2; ++k) {
        vkinit::transition_image(cmd, F.image[k], F.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy reg{};
        reg.bufferOffset = kBytes * VkDeviceSize(k);
        reg.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        reg.imageExtent = { uint32_t(highway::kFieldN), uint32_t(highway::kFieldN), 1 };
        vkCmdCopyBufferToImage(cmd, F.stage[slot], F.image[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
        vkinit::transition_image(cmd, F.image[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    F.fresh = false;
}

void VulkanEngine::hw_shutdown() {
    for (uint32_t i = 0; i < kFrameOverlap; ++i)
        if (g_hw.stage[i]) { vmaDestroyBuffer(allocator_, g_hw.stage[i], g_hw.stage_alloc[i]); g_hw.stage[i] = VK_NULL_HANDLE; }
    g_hw = HwField{};
}

}  // namespace vibe
