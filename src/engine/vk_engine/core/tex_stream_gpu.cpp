// TEXTURE STREAMING - the engine's part (2026-12-03). The rule is engine/tex_stream.h (unit tests
// [texstream]); the files are the packed textures of engine/tex_pack.h (.vtex: every mip made
// beforehand, BC7 or plain RGBA8), next to their sources or in cache/tex.
//
// WHAT IS STREAMED. The textures of the scene set's arrays - albedo (binding 3), normal (4), relief
// heights (12), the normal maps' own heights (74, vk_engine/nheight.h: they follow their normal map) - that were uploaded from a packed file (texture.cpp remembers which file an image
// came from). Each keeps only the levels somebody needs:
//   BY NEED   the slots whose every user is a thing with a place (kByNeed below): the castle's
//             stonework, the pavilion's, the service station's, the mart's goods, the rooms'
//             surfaces, the car paint. Their need is worked out every few frames from everything
//             that is drawn with them - mesh parts (their box, their texel density
//             CastleMeshGpu::uv_per_m), brushes, loose props: the distance to the nearest, the size
//             of a rendered pixel there, the sampler's bias and anisotropy (texstream::lod_for).
//             Not by the view cone: turning round must not find a blurred wall.
//   WHOLE     every other packed slot (the ground's materials, which the ground bake reads at any
//             time; atlases a shader reads by a fixed number): always wanted whole, but under the
//             same budget - when video memory is short they give up levels with the rest.
//   NOT       vegetation's slots, the fields the game writes into, slots other descriptor sets hold.
//
// HOW A LEVEL ARRIVES, WITHOUT A HITCH. A worker reads the wanted levels from the file straight
// into a staging buffer (jobs::Background); the main thread makes the new image and starts its copy
// with gpu_async_submit (not waited for; one a frame at most); when the GPU is done the slot's
// descriptor is rewritten to the new image (the arrays are UPDATE_AFTER_BIND: descriptors.cpp) and
// the old image is destroyed a few frames later. The new image is bound through a sampler whose
// LOWEST LEVEL is clamped to what was there before, and the clamp is let down over a fraction of a
// second (a pool of samplers, kFadeSteps a level) - sharpness comes in, it does not pop.
// The small levels every streamed texture was uploaded with at start-up (256 a side) stay for ever:
// going back to them needs no file, and the deferred set's mean-colour array binds them.
//
// Settings: tex_stream (on), tex_stream_budget_mb, tex_stream_bias. Hooks: VIBE_NO_TEX_STREAM=1
// (everything whole at start-up, as before), VIBE_LOG_TEX_STREAM=1 (every load / drop, a line of
// totals every 2 s), VIBE_TEX_STREAM_BUDGET=<MB>, VIBE_TEX_STREAM_NO_FADE=1,
// VIBE_TEX_STREAM_TAIL=<px> (the levels kept for ever, 256).
#include "engine/vk_engine.h"

#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/tex_pack.h"
#include "engine/tex_stream.h"
#include "engine/texture.h"
#include "engine/mesh.h"
#include "engine/vk_engine/nheight.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <limits>

namespace vibe {

VkSamplerCreateInfo g_texture_sampler_ci{};      // how texture_sampler_ was made (world_textures.cpp sets it)

namespace {

constexpr int kFadeSteps = 8;        // sampler steps a level
constexpr int kFadeLevels = 4;       // the most levels a fade starts from
constexpr int kFadeN = kFadeSteps * kFadeLevels + 1;
constexpr float kFadeLevelsPerSecond = 5.0f;

// The slots that follow need (see the top). Everything a part, a brush or a prop is drawn with by
// its own texture number - and nothing a shader reads by a fixed number.
bool by_need_slot(int kind, int slot) {
    if (kind == 3) kind = 1;                                                   // (a normal map's own height: as its normal map)
    if (kind == 2) return slot >= 0 && slot <= 3;                              // relief heights of albedo 1, 4, 5, 6
    if (slot >= 4 && slot <= 6) return true;                                   // the castle's 8K sets
    if (slot == 1) return kind == 1;                                           // (its albedo is also bound by the voxel set)
    if (slot >= 25 && slot <= 29) return true;                                 // the pavilion
    if (slot == 34 || slot == 35) return true;                                 // car paint, seat canvas
    if (slot >= 37 && slot <= 42) return true;                                 // the service station
    if (slot >= 47 && slot <= 52) return true;                                 // the mart's goods, room surfaces
    return false;
}
const int kSpomAlbedo[4] = { 1, 4, 5, 6 };

struct Tex {
    int kind = 0;                    // 0 albedo, 1 normal, 2 relief height, 3 a normal map's own height (binding 74)
    int slot = 0;
    TextureStreamSource src;
    VkImage tail_image = VK_NULL_HANDLE; VmaAllocation tail_alloc = nullptr; VkImageView tail_view = VK_NULL_HANDLE;
    VkImage cur_image = VK_NULL_HANDLE;
    int   phase = 0;                 // 0 idle, 1 a worker reads the file, 2 the GPU copies
    int   job_level = 0;
    std::future<TextureStreamStaged> job;
    Texture2D pending{};
    std::shared_ptr<std::atomic<bool>> gpu_done;
    float fade = 0.0f;               // levels the sampler still holds back
    bool  dead = false;              // its file could not be read: stays as it is
    int   fade_idx = 0;
};
struct Retired { VkImage image; VmaAllocation alloc; VkImageView view; uint64_t frame; };

struct TsState {
    bool registered = false, settled = false;
    std::vector<Tex> tex;
    std::vector<texstream::Item> items;
    texstream::Planner planner;
    std::vector<Retired> retired;
    VkSampler fade[kFadeN] = {};
    VkSampler fade_for = VK_NULL_HANDLE;
    float minq[4][64];
    uint64_t loads = 0, drops = 0, bytes_loaded = 0;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(), last = t0;
    double worst_tick_ms = 0.0;
};
TsState g_ts;

bool stream_off() { static const bool off = std::getenv("VIBE_NO_TEX_STREAM") != nullptr; return off; }
bool stream_log() { static const bool on = std::getenv("VIBE_LOG_TEX_STREAM") != nullptr; return on; }
uint32_t tail_dim() {
    static const uint32_t d = [] { const char* e = std::getenv("VIBE_TEX_STREAM_TAIL"); return e ? uint32_t(std::clamp(std::atoi(e), 16, 4096)) : 256u; }();
    return d;
}
const char* kind_name(int k) { return k == 0 ? "albedo" : k == 1 ? "normal" : k == 2 ? "height" : "nheight"; }

}  // namespace

// Before any texture is decoded: which ones start with their small levels only.
void VulkanEngine::tex_stream_opt_in() {
    texture_stream_opt_clear();
    if (stream_off()) return;
    const uint32_t t = tail_dim();
    // (by the start of the label / path texture.cpp sees: world_textures.cpp)
    for (const char* p : { "office/", "shop/",
                           "assets/tex/Bricks078/Bricks078_8K-JPG_NormalGL", "assets/tex/Bricks078/Bricks078_SSDM",
                           "assets/tex/PaintedBricks001/", "assets/tex/Tiles130/", "assets/tex/Tiles074/" })
        texture_stream_opt_in(p, t);
}

// After the slots are filled, before the scene set is written.
void VulkanEngine::tex_stream_register() {
    TsState& S = g_ts;
    S.tex.clear(); S.items.clear();
    S.registered = true;
    for (int kind = 0; kind < 4; ++kind) {
        const int n = kind == 2 ? kSpomMaterialCount : kind == 3 ? std::min(int(kTextureCount), nheight::kMaxSlots) : kTextureCount;
        for (int slot = 0; slot < n; ++slot) {
            const nheight::Slot nh = kind == 3 ? nheight::get(slot) : nheight::Slot{};
            const TextureSlot sl = kind == 0 ? albedo_textures_[slot] : kind == 1 ? normal_textures_[slot] : kind == 2 ? spom_height_textures_[slot] : TextureSlot{ nh.image, nh.alloc, nh.view };
            if (!sl.image) continue;
            if (kind != 2 && (slot == kTexLeaf || slot == kTexBark || slot == kTexPlant || slot == kTexVegShade ||
                             slot == kTexRoadField || slot == kTexRoadField + 1)) continue;
            if (kind == 0 && slot == 1) continue;                  // (voxel.cpp binds its view in a set of its own)
            if (kind == 2 && slot > 3) continue;                   // (the grass / rock relief: read by the ground)
            TextureStreamSource src;
            if (!texture_stream_source(sl.image, src)) continue;
            Tex T;
            T.kind = kind; T.slot = slot; T.src = src; T.cur_image = sl.image;
            texstream::Item it;
            it.w = src.width; it.h = src.height; it.mips = src.mips; it.format = src.pformat;
            it.tail = texstream::tail_level(src.width, src.height, src.mips, tail_dim());
            it.resident = int(src.top);
            it.pinned = stream_off() || !by_need_slot(kind, slot);
            if (int(src.top) >= it.tail && it.tail > 0) {          // uploaded with its small levels only: they stay for ever
                T.tail_image = sl.image; T.tail_alloc = sl.alloc; T.tail_view = sl.view;
                it.tail = int(src.top);
            }
            S.tex.push_back(std::move(T));
            S.items.push_back(it);
        }
    }
    uint64_t whole = 0, now = 0; int by_need = 0;
    for (const texstream::Item& it : S.items) { whole += texstream::bytes_from(it, 0); now += texstream::bytes_from(it, it.resident); by_need += it.pinned ? 0 : 1; }
    log::infof("[tex-stream] %zu streamed textures (%d follow need, %zu kept whole): %.0f MB whole, %.0f MB uploaded at start-up%s",
               S.tex.size(), by_need, S.tex.size() - size_t(by_need), double(whole) / 1048576.0, double(now) / 1048576.0,
               stream_off() ? " (VIBE_NO_TEX_STREAM: off)" : "");
}

// The deferred set's mean-colour array (binding 27, read at its last level only): a view that
// never changes while the texture is streamed, so that set is not rewritten at every swap.
VkImageView VulkanEngine::tex_stream_tail_view(int albedo_slot) const {
    for (const Tex& T : g_ts.tex)
        if (T.kind == 0 && T.slot == albedo_slot) return T.tail_view;
    return VK_NULL_HANDLE;
}

void VulkanEngine::tex_stream_shutdown() {
    TsState& S = g_ts;
    for (Tex& T : S.tex) {
        if (T.phase == 1 && T.job.valid()) { TextureStreamStaged st = T.job.get(); texture_stream_discard(device_, allocator_, st); }
        if (T.phase == 2) { gpu_async_reap(device_, true); Texture2D p = T.pending; destroy_texture_2d(device_, allocator_, p); }
        T.phase = 0;
        if (T.tail_image && T.tail_image != T.cur_image) {       // (the slot's own image is destroyed with the slots)
            texture_stream_forget(T.tail_image);
            vkDestroyImageView(device_, T.tail_view, nullptr);
            vmaDestroyImage(allocator_, T.tail_image, T.tail_alloc);
        }
    }
    for (Retired& r : S.retired) { vkDestroyImageView(device_, r.view, nullptr); vmaDestroyImage(allocator_, r.image, r.alloc); }
    S.retired.clear();
    for (VkSampler& s : S.fade) { if (s) vkDestroySampler(device_, s, nullptr); s = VK_NULL_HANDLE; }
    S.fade_for = VK_NULL_HANDLE;
    S.tex.clear(); S.items.clear();
    S.registered = false;
}

// Once a frame, in the frame's draw (after the culls: the part list is this frame's).
void VulkanEngine::tex_stream_tick() {
    TsState& S = g_ts;
    if (!S.registered || S.tex.empty()) return;
    const auto tick_t0 = std::chrono::steady_clock::now();
    const double now = std::chrono::duration<double>(tick_t0 - S.t0).count();
    const float dt = float(std::clamp(std::chrono::duration<double>(tick_t0 - S.last).count(), 0.0, 0.1));
    S.last = tick_t0;
    static const bool no_fade = std::getenv("VIBE_TEX_STREAM_NO_FADE") != nullptr;
    double lap_ms[5] = {};       // free, need, loads, plan, fades (a tick over 3 ms is logged with them)
    auto lap_t = tick_t0;
    auto lap = [&](int k) { const auto t = std::chrono::steady_clock::now(); lap_ms[k] += std::chrono::duration<double, std::milli>(t - lap_t).count(); lap_t = t; };

    auto slot_of = [&](const Tex& T) -> TextureSlot {
        if (T.kind == 3) { const nheight::Slot n = nheight::get(T.slot); return { n.image, n.alloc, n.view }; }
        return T.kind == 0 ? albedo_textures_[T.slot] : T.kind == 1 ? normal_textures_[T.slot] : spom_height_textures_[T.slot];
    };
    auto slot_set = [&](const Tex& T, const TextureSlot& v) {
        if (T.kind == 3) { nheight::set(T.slot, { v.image, v.alloc, v.view }); return; }
        (T.kind == 0 ? albedo_textures_[T.slot] : T.kind == 1 ? normal_textures_[T.slot] : spom_height_textures_[T.slot]) = v;
    };
    auto write_desc = [&](const Tex& T, VkSampler samp) {
        const TextureSlot sl = slot_of(T);
        VkDescriptorImageInfo ii{ samp, sl.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = scene_desc_set_;
        w.dstBinding = T.kind == 0 ? 3u : T.kind == 1 ? 4u : T.kind == 2 ? 12u : nheight::kBinding;
        w.dstArrayElement = uint32_t(T.slot);
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    };
    // the fade's samplers: the texture sampler with its lowest level clamped, kFadeSteps a level
    if (S.fade_for != texture_sampler_ && g_texture_sampler_ci.sType == VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO) {
        if (S.fade_for) wait_gpu_frames_idle();          // (a setting changed the texture sampler: frames in flight may hold the old ones)
        for (VkSampler& s : S.fade) if (s) { vkDestroySampler(device_, s, nullptr); s = VK_NULL_HANDLE; }      // (not bound: a fade under way is ended below)
        for (int i = 1; i < kFadeN; ++i) {
            VkSamplerCreateInfo si = g_texture_sampler_ci;
            si.minLod = float(i) / float(kFadeSteps);
            if (vkCreateSampler(device_, &si, nullptr, &S.fade[i]) != VK_SUCCESS) S.fade[i] = VK_NULL_HANDLE;
        }
        for (Tex& T : S.tex) if (T.fade > 0.0f) { T.fade = 0.0f; T.fade_idx = 0; write_desc(T, texture_sampler_); }
        S.fade_for = texture_sampler_;
    }
    // images let go a few frames ago
    for (size_t i = 0; i < S.retired.size();) {
        if (S.retired[i].frame + kFrameOverlap + 2 <= frame_number_) {
            texture_stream_forget(S.retired[i].image);
            vkDestroyImageView(device_, S.retired[i].view, nullptr);
            vmaDestroyImage(allocator_, S.retired[i].image, S.retired[i].alloc);
            S.retired[i] = S.retired.back(); S.retired.pop_back();
        } else ++i;
    }
    lap(0);
    // The slot's image put in place: `fresh` with its top level `top`.
    auto swap_in = [&](size_t i, VkImage image, VmaAllocation alloc, VkImageView view, int top, bool fade) {
        Tex& T = S.tex[i];
        texstream::Item& it = S.items[i];
        const TextureSlot old = slot_of(T);
        const int old_top = it.resident;
        slot_set(T, { image, alloc, view });
        T.cur_image = image;
        it.resident = top; it.target = -1;
        const float held = (fade && !no_fade && S.fade_for == texture_sampler_ && top < old_top)
                           ? float(std::min(old_top - top, kFadeLevels)) : 0.0f;
        T.fade = held;
        T.fade_idx = int(std::lround(held * float(kFadeSteps)));
        write_desc(T, T.fade_idx > 0 && S.fade[T.fade_idx] ? S.fade[T.fade_idx] : texture_sampler_);
        if (old.image && old.image != T.tail_image) S.retired.push_back({ old.image, old.alloc, old.view, frame_number_ });
    };

    // ---- somebody else put another image in a slot (a season's set, a re-bake): it is theirs now ----
    for (size_t i = 0; i < S.tex.size(); ++i) {
        Tex& T = S.tex[i];
        if (slot_of(T).image == T.cur_image) continue;
        if (T.phase == 1 && T.job.valid()) { TextureStreamStaged st = T.job.get(); texture_stream_discard(device_, allocator_, st); }
        if (T.phase == 2) S.retired.push_back({ T.pending.image, T.pending.alloc, T.pending.view, frame_number_ + 600 });      // (its copy may still run)
        T.phase = 0;
        if (T.tail_image && T.tail_image != T.cur_image) S.retired.push_back({ T.tail_image, T.tail_alloc, T.tail_view, frame_number_ });
        T.tail_image = VK_NULL_HANDLE; T.tail_view = VK_NULL_HANDLE;
        TextureStreamSource src;
        const TextureSlot sl = slot_of(T);
        if (sl.image && texture_stream_source(sl.image, src)) {       // streamed again, from where it is
            T.src = src; T.cur_image = sl.image; T.fade = 0.0f;
            texstream::Item& it = S.items[i];
            const bool pinned = it.pinned;
            it = texstream::Item{};
            it.w = src.width; it.h = src.height; it.mips = src.mips; it.format = src.pformat;
            it.tail = texstream::tail_level(src.width, src.height, src.mips, tail_dim());
            it.resident = int(src.top); it.pinned = pinned;
        } else {
            S.tex.erase(S.tex.begin() + std::ptrdiff_t(i));
            S.items.erase(S.items.begin() + std::ptrdiff_t(i));
            --i;
        }
    }

    // ---- need: the nearest user of every slot (every 4th frame; the first frame at once) ----
    if (!S.settled || frame_number_ % 4 == 0) {
        for (auto& k : S.minq) for (float& q : k) q = std::numeric_limits<float>::max();
        const glm::vec3 eye = current_frame_view_.eye_pos;
        auto touch = [&](int a, int n, float q) {
            for (int s : { a, n }) {
                if (s < 0 || s >= kTextureCount) continue;
                S.minq[0][s] = std::min(S.minq[0][s], q);
                S.minq[1][s] = std::min(S.minq[1][s], q);
            }
        };
        for (const CastleMeshGpu* gp : mesh_parts_now()) {
            const CastleMeshGpu& g = *gp;
            if (g.tex_albedo < 0 && g.tex_normal < 0) continue;
            const float d = std::max(glm::distance(eye, glm::clamp(eye, g.bmin, g.bmax)), 0.05f);
            // (texel density: the mesh's own where it was measured; 2 repeats a metre where not)
            const float upm = g.triplanar ? std::max(g.uv_scale, 0.01f) : (g.uv_per_m > 0.0f ? g.uv_per_m : 2.0f) * std::max(g.uv_scale, 0.01f);
            touch(g.tex_albedo, g.tex_normal, d * upm);
        }
        if (globe::current().home) {
            for (const auto& b : world_.brushes) {
                if (b.tex_albedo < 0 && b.tex_normal < 0) continue;
                const glm::vec3 h = 0.5f * b.size;
                const float d = std::max(glm::distance(eye, glm::clamp(eye, b.center - h, b.center + h)), 0.05f);
                touch(b.tex_albedo, b.tex_normal, d * std::max(1.0f, b.uv_scale));
            }
            const size_t np = std::min(dyn_props_.size(), dyn_render_cache_.size());
            for (size_t i = 0; i < np; ++i) {
                const DynamicProp& p = dyn_props_[i];
                if (p.tex_albedo < 0 && p.tex_normal < 0) continue;
                const float d = std::max(glm::distance(eye, glm::vec3(dyn_render_cache_[i].world[3])) - 0.5f * glm::length(p.full_size), 0.05f);
                touch(p.tex_albedo, p.tex_normal, d * std::max(1.0f, p.uv_scale));
            }
        }
        for (int k = 0; k < 4 && k < kSpomMaterialCount; ++k) S.minq[2][k] = S.minq[0][kSpomAlbedo[k]];
        for (int k = 0; k < 64; ++k) S.minq[3][k] = S.minq[1][k];           // (a normal map's own height: where its normal map is wanted)
        const float pix_angle = 2.0f / (std::max(std::abs(current_frame_view_.proj[1][1]), 0.05f) * float(std::max(render_extent_.height, 1u)));
        const float bias = g_texture_sampler_ci.mipLodBias;
        const float aniso = g_texture_sampler_ci.anisotropyEnable ? std::log2(std::max(g_texture_sampler_ci.maxAnisotropy, 1.0f)) : 0.0f;
        for (size_t i = 0; i < S.tex.size(); ++i) {
            const Tex& T = S.tex[i];
            const float q = S.minq[T.kind][T.slot];
            S.items[i].want = (T.dead || q >= std::numeric_limits<float>::max()) ? texstream::kNobody
                            : texstream::lod_for(q, pix_angle, 1.0f, T.src.width, bias, aniso + 0.5f);
        }
    }

    lap(1);
    // ---- budget: the setting, and never more than a share of what the driver gives us ----
    {
        static const int env_mb = [] { const char* e = std::getenv("VIBE_TEX_STREAM_BUDGET"); return e ? std::atoi(e) : 0; }();
        uint64_t budget = uint64_t(std::max(env_mb > 0 ? env_mb : rt_.tex_stream_budget_mb, 32)) << 20;
        if (frame_number_ % 30 == 0 || !S.settled) {
            const VkPhysicalDeviceMemoryProperties* mp = nullptr;
            vmaGetMemoryProperties(allocator_, &mp);
            VmaBudget bud[VK_MAX_MEMORY_HEAPS]{};
            vmaGetHeapBudgets(allocator_, bud);
            // (what the driver's budget leaves for these textures once everything else the game holds is
            //  taken off, less a reserve - it shrinks while other programs hold video memory; never under 192 MB)
            uint64_t dev = 0, used = 0;
            for (uint32_t h = 0; h < mp->memoryHeapCount; ++h)
                if (mp->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) { dev += bud[h].budget; used += bud[h].usage; }
            if (dev > 0 && env_mb <= 0) {
                const uint64_t ours = texstream::Planner::resident_bytes(S.items), reserve = uint64_t(384) << 20;
                const uint64_t others = used > ours ? used - ours : 0;
                const uint64_t room = dev > others + reserve ? dev - others - reserve : 0;
                budget = std::min(budget, std::max(room, uint64_t(192) << 20));
            }
            S.planner.cfg.budget_bytes = budget;
        }
        const bool on = rt_.tex_stream && !stream_off();
        if (!on) S.planner.cfg.budget_bytes = ~uint64_t(0) >> 2;      // (off: everything whole, whatever it takes - as before)
        else if (S.planner.pressure > 0 && frame_number_ % 600 == 0)
            log::warnf("[tex-stream] video memory is short: every streamed texture gives up %d level(s) (budget %.0f MB)", S.planner.pressure, double(S.planner.cfg.budget_bytes) / 1048576.0);
        S.planner.cfg.quality_bias = on ? std::clamp(rt_.tex_stream_bias, -2, 4) : 0;
        for (size_t i = 0; i < S.tex.size(); ++i) {
            S.items[i].pinned = !S.tex[i].dead && (!on || !by_need_slot(S.tex[i].kind, S.tex[i].slot));
            if (S.tex[i].dead) S.items[i].want = texstream::kNobody;
        }
    }

    // (start-up: the first view's textures are read and in before the first frame is drawn - a few rounds)
    int running = 0;
    for (int round = 0; round < (S.settled ? 1 : 8); ++round) {
    // ---- loads that came in ----
    running = 0;
    bool uploaded_one = false;
    for (size_t i = 0; i < S.tex.size(); ++i) {
        Tex& T = S.tex[i];
        if (T.phase == 1 && (!S.settled || (!uploaded_one && T.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready))) {
            TextureStreamStaged st = T.job.get();
            T.gpu_done = std::make_shared<std::atomic<bool>>(false);
            const VkDeviceSize bytes = st.bytes;
            T.pending = texture_stream_upload(device_, allocator_, graphics_queue_, graphics_queue_family_, T.src, st, T.gpu_done);
            if (T.pending.ok) { T.phase = 2; uploaded_one = true; S.bytes_loaded += bytes; }
            else { T.phase = 0; S.items[i].target = -1; log::warnf("[tex-stream] %s: its levels could not be read from %s - it stays as it is", T.src.label.c_str(), T.src.path.c_str()); T.dead = true; S.items[i].pinned = false; S.items[i].want = texstream::kNobody; S.items[i].tail = S.items[i].resident; }
        }
        if (T.phase != 0) ++running;
    }
    if (!S.settled) gpu_async_reap(device_, true);                // (start-up: the first view's textures are in before the first frame)
    for (size_t i = 0; i < S.tex.size(); ++i) {
        Tex& T = S.tex[i];
        if (T.phase == 2 && T.gpu_done && T.gpu_done->load()) {
            const bool raise = T.job_level < S.items[i].resident;
            if (stream_log()) log::infof("[tex-stream] %s %s[%d] %s: level %d -> %d (%.1f MB)", raise ? "sharper" : "let go", kind_name(T.kind), T.slot, T.src.label.c_str(),
                                         S.items[i].resident, T.job_level, double(texstream::bytes_from(S.items[i], T.job_level)) / 1048576.0);
            swap_in(i, T.pending.image, T.pending.alloc, T.pending.view, T.job_level, S.settled);
            T.pending = Texture2D{}; T.gpu_done.reset(); T.phase = 0; --running;
            if (raise) ++S.loads; else ++S.drops;
        }
    }

    lap(2);
    // ---- what to start ----
    S.planner.cfg.max_jobs = S.settled ? 2 : 256;
    const std::vector<texstream::Action> acts = S.planner.plan(S.items, now, running);
    for (const texstream::Action& a : acts) {
        Tex& T = S.tex[size_t(a.item)];
        if (!a.raise && a.level >= S.items[size_t(a.item)].tail && T.tail_image) {       // back to the levels kept for ever: no file
            if (stream_log()) log::infof("[tex-stream] let go %s[%d] %s: level %d -> %d (its small levels)", kind_name(T.kind), T.slot, T.src.label.c_str(), S.items[size_t(a.item)].resident, a.level);
            swap_in(size_t(a.item), T.tail_image, T.tail_alloc, T.tail_view, S.items[size_t(a.item)].tail, false);
            ++S.drops;
            continue;
        }
        T.job_level = a.level;
        T.phase = 1;
        const TextureStreamSource src = T.src;
        const VmaAllocator alloc = allocator_;
        const VkDevice dev = device_;
        const uint32_t level = uint32_t(a.level);
        T.job = std::async(std::launch::async, [dev, alloc, src, level]() { jobs::Background bg; return texture_stream_read(dev, alloc, src, level); });
    }
    if (!S.settled && acts.empty() && running == 0) {
        S.settled = true;
        uint64_t res = texstream::Planner::resident_bytes(S.items);
        log::infof("[tex-stream] first view: %.0f MB of textures in video memory (budget %.0f MB, pressure %d), %.0f MB read in %.2f s",
                   double(res) / 1048576.0, double(S.planner.cfg.budget_bytes) / 1048576.0, S.planner.pressure, double(S.bytes_loaded) / 1048576.0, now);
    }
    else if (!S.settled && round == 7) S.settled = true;
    if (S.settled) break;
    }

    lap(3);
    // ---- fades ----
    for (Tex& T : S.tex) {
        if (T.fade <= 0.0f) continue;
        T.fade = std::max(0.0f, T.fade - kFadeLevelsPerSecond * dt);
        const int idx = int(std::ceil(T.fade * float(kFadeSteps)));
        if (idx != T.fade_idx) {
            T.fade_idx = idx;
            write_desc(T, idx > 0 && S.fade[idx] ? S.fade[idx] : texture_sampler_);
        }
    }

    lap(4);
    const double tick_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tick_t0).count();
    if (S.settled && tick_ms > 3.0 && stream_log())
        log::infof("[tex-stream] slow tick %.1f ms: free %.1f, need %.1f, loads %.1f, plan %.1f, fades %.1f", tick_ms, lap_ms[0], lap_ms[1], lap_ms[2], lap_ms[3], lap_ms[4]);
    if (S.settled) S.worst_tick_ms = std::max(S.worst_tick_ms, tick_ms);
    if (stream_log() && frame_number_ % 240 == 0) {
        uint64_t whole = 0;
        for (const texstream::Item& it : S.items) whole += texstream::bytes_from(it, 0);
        log::infof("[tex-stream] %.0f MB resident of %.0f MB whole, budget %.0f MB, pressure %d; %llu loads (%.0f MB read), %llu let go; %d under way; worst tick %.2f ms",
                   double(texstream::Planner::resident_bytes(S.items)) / 1048576.0, double(whole) / 1048576.0,
                   double(S.planner.cfg.budget_bytes) / 1048576.0, S.planner.pressure,
                   static_cast<unsigned long long>(S.loads), double(S.bytes_loaded) / 1048576.0, static_cast<unsigned long long>(S.drops), running, S.worst_tick_ms);
        S.worst_tick_ms = 0.0;
    }
}

}  // namespace vibe
