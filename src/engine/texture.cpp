#include "engine/texture.h"

#include "engine/log.h"
#include "engine/loader.h"
#include "engine/tex_pack.h"
#include "engine/tex_format.h"
#include "engine/tex_cache.h"
#include "engine/mesh.h"
#include "engine/vk_initializers.h"

// stb_image declarations — the implementation is owned by skybox.cpp's TU.
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vibe {

namespace {

// On-disk cache for decoded textures. Skips the JPG decode (the
// dominant cost for the engine's 8K source textures) on every run
// after the first. Layout:
//   header (32 bytes, see CacheHeader)
//   width × height × 4 bytes of RGBA8 pixels
// Cache is stored as `<source_path>.qtc` next to the JPG. Staleness
// detected via stored source-file mtime; if the JPG is newer than what
// the cache was baked from we re-decode + overwrite.
struct CacheHeader {
    char     magic[4];        // 'Q','T','C','1'
    uint32_t width;
    uint32_t height;
    uint32_t format_tag;      // 1 = RGBA8 (only one we cache)
    uint64_t source_mtime;    // file_time_type.time_since_epoch().count()
    uint64_t reserved;
};
static_assert(sizeof(CacheHeader) == 32, "qtc header layout");

constexpr uint32_t kCacheRGBA8 = 1u;

uint64_t file_mtime_count(const std::string& path) {
    std::error_code ec;
    auto t = std::filesystem::last_write_time(path, ec);
    if (ec) return 0;
    return static_cast<uint64_t>(t.time_since_epoch().count());
}

// Try to read a .qtc cache file. On success, fills `out_w`, `out_h`
// and returns the malloc()'d RGBA8 pixel buffer (caller frees with
// free()). On miss / stale / corrupt, returns nullptr.
unsigned char* try_load_cache(const std::string& source_path,
                               int* out_w, int* out_h) {
    const std::string cache_path = source_path + ".qtc";
    std::error_code ec;
    if (!std::filesystem::exists(cache_path, ec)) return nullptr;
    uint64_t src_mtime = file_mtime_count(source_path);
    if (src_mtime == 0) return nullptr;     // can't validate → re-decode

    std::ifstream f(cache_path, std::ios::binary);
    if (!f.is_open()) return nullptr;
    CacheHeader hdr{};
    f.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!f.good()) return nullptr;
    if (std::memcmp(hdr.magic, "QTC1", 4) != 0)   return nullptr;
    if (hdr.format_tag != kCacheRGBA8)            return nullptr;
    if (hdr.source_mtime != src_mtime)            return nullptr;
    if (hdr.width == 0 || hdr.height == 0)        return nullptr;

    const size_t bytes = static_cast<size_t>(hdr.width) * hdr.height * 4;
    auto* px = static_cast<unsigned char*>(std::malloc(bytes));
    if (!px) return nullptr;
    f.read(reinterpret_cast<char*>(px), static_cast<std::streamsize>(bytes));
    if (!f.good()) { std::free(px); return nullptr; }

    *out_w = static_cast<int>(hdr.width);
    *out_h = static_cast<int>(hdr.height);
    return px;
}

// Save a freshly-decoded RGBA8 buffer to the .qtc cache so subsequent
// runs skip the JPG decode. Best-effort: failures are logged but don't
// break the engine — we still have the in-memory pixels for this run.
void save_cache(const std::string& source_path,
                const unsigned char* pixels, int w, int h) {
    const std::string cache_path = source_path + ".qtc";
    std::ofstream f(cache_path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        log::warnf("[texture] could not write cache %s", cache_path.c_str());
        return;
    }
    CacheHeader hdr{};
    std::memcpy(hdr.magic, "QTC1", 4);
    hdr.width  = static_cast<uint32_t>(w);
    hdr.height = static_cast<uint32_t>(h);
    hdr.format_tag = kCacheRGBA8;
    hdr.source_mtime = file_mtime_count(source_path);
    f.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    const size_t bytes = static_cast<size_t>(w) * h * 4;
    f.write(reinterpret_cast<const char*>(pixels),
            static_cast<std::streamsize>(bytes));
}

void layout_transition(VkCommandBuffer cb, VkImage img,
                       VkImageLayout from, VkImageLayout to,
                       VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                       VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access,
                       uint32_t base_mip = 0, uint32_t mip_count = 1) {
    VkImageMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = img;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.baseMipLevel = base_mip;
    b.subresourceRange.levelCount = mip_count;
    b.subresourceRange.baseArrayLayer = 0; b.subresourceRange.layerCount = 1;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &dep);
}

// floor(log2(max(w,h))) + 1 — number of mips down to 1×1.
uint32_t mip_levels_for(int w, int h) {
    uint32_t m = 1;
    int dim = (w > h ? w : h);
    while (dim > 1) { dim >>= 1; ++m; }
    return m;
}

} // namespace

// Shared GPU-upload core: takes a tightly-packed RGBA8 mip-0 buffer and
// produces a sampled device-local texture with a full GPU-blitted mip
// chain. Used by both the file loader and the procedural-bake path so
// the proven staging/barrier/mip sequence lives in exactly one place.
// Batched uploads: while a batch is open, each texture is submitted
// without vkQueueWaitIdle and its staging buffer + command pool are kept
// until texture_upload_batch_flush(). The GPU then copies + builds mips
// for the whole set back to back while the CPU prepares the next one,
// instead of a full CPU<->GPU round trip per texture. Safe without
// semaphores: every texture ends with a barrier into FRAGMENT_SHADER
// reads, and later submissions on the same queue are ordered after it.
namespace {
struct PendingUpload { VkCommandPool pool; VkBuffer buf; VmaAllocation alloc; };
bool g_upload_batch = false;
// Set by upload_texture_from_pixels_async: the upload is not waited for; this turns true when the GPU is done (2026-12-08).
std::shared_ptr<std::atomic<bool>> g_upload_async_done;
std::vector<PendingUpload> g_pending_uploads;
VkDeviceSize g_pending_bytes = 0;
void flush_pending(VkDevice device, VmaAllocator alloc, VkQueue queue) {
    if (g_pending_uploads.empty()) return;
    vk_check(vkQueueWaitIdle(queue), "tex batch wait");
    for (auto& p : g_pending_uploads) {
        vkDestroyCommandPool(device, p.pool, nullptr);
        vmaDestroyBuffer(alloc, p.buf, p.alloc);
    }
    g_pending_uploads.clear();
    g_pending_bytes = 0;
}
} // namespace

// Video memory the file textures took (all mips), for the log: VIBE_LOG_TEX_MEM=1 prints it at
// each batch flush - how the packed copies' saving is measured.
static std::atomic<uint64_t> g_tex_bytes{ 0 }, g_tex_packed_bytes{ 0 };
static std::atomic<uint64_t> g_tex_format_bytes[8];      // by texpack::kFormat* (0: uploaded as plain RGBA8, mips made on the GPU)
static uint64_t mip_chain_bytes(int w, int h, uint64_t bytes_per_texel_x16, bool blocks) {
    uint64_t t = 0;
    for (int lw = w, lh = h;; lw = (std::max)(1, lw / 2), lh = (std::max)(1, lh / 2)) {
        t += blocks ? uint64_t((lw + 3) / 4) * uint64_t((lh + 3) / 4) * 16 : uint64_t(lw) * uint64_t(lh) * bytes_per_texel_x16 / 16;
        if (lw == 1 && lh == 1) break;
    }
    return t;
}

// ---- STREAMED TEXTURES (2026-12-03; the rule: engine/tex_stream.h, the engine's part: vk_engine/tex_stream_gpu.cpp) ----
// Every image uploaded from a packed file (.vtex next to its source, or the run-time cache's) is
// remembered with that file: its levels can be read again at any time, so the image can be made
// anew with more or fewer of them. texture_stream_opt_in names the textures (by the start of their
// label / path) that are uploaded with only their small levels at start-up.
namespace {
std::mutex g_stream_mu;
std::unordered_map<VkImage, TextureStreamSource> g_stream_src;
std::vector<std::pair<std::string, uint32_t>> g_stream_opt;
uint32_t stream_tail_for(const char* label) {
    if (!label) return 0;
    std::lock_guard<std::mutex> lk(g_stream_mu);
    for (const auto& o : g_stream_opt)
        if (std::strncmp(label, o.first.c_str(), o.first.size()) == 0) return o.second;
    return 0;
}
void stream_register(Texture2D& r, const std::string& path, uint32_t pformat, VkFormat format, const char* label) {
    texpack::Header h{};
    if (!texpack::read_header(path, h) || h.format != pformat) return;
    uint32_t top = 0;
    while (top + 1 < h.mips && ((std::max)(1u, h.width >> top) != uint32_t(r.width) || (std::max)(1u, h.height >> top) != uint32_t(r.height))) ++top;
    if ((std::max)(1u, h.width >> top) != uint32_t(r.width)) return;
    TextureStreamSource s;
    s.path = path; s.label = label ? label : "";
    s.width = h.width; s.height = h.height; s.mips = h.mips; s.pformat = pformat; s.format = format; s.top = top;
    std::lock_guard<std::mutex> lk(g_stream_mu);
    g_stream_src[r.image] = std::move(s);
}
// WHAT A PACKED COPY IS SAMPLED AS (engine/tex_format.h chooses the copy's format): `asked` is what the
// caller would have sampled the RGBA8 image as (R8G8B8A8 _SRGB / _UNORM). VK_FORMAT_UNDEFINED: this copy
// cannot stand in for that (a one- or two-channel copy asked for as colour).
VkFormat packed_vk_format(uint32_t pformat, VkFormat asked) {
    const bool srgb = asked == VK_FORMAT_R8G8B8A8_SRGB;
    if (!srgb && asked != VK_FORMAT_R8G8B8A8_UNORM) return VK_FORMAT_UNDEFINED;
    switch (pformat) {
        case texpack::kFormatRGBA8: return asked;
        case texpack::kFormatBC7: return srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
        case texpack::kFormatBC1: return srgb ? VK_FORMAT_BC1_RGB_SRGB_BLOCK : VK_FORMAT_BC1_RGB_UNORM_BLOCK;
        case texpack::kFormatBC4: return srgb ? VK_FORMAT_UNDEFINED : VK_FORMAT_BC4_UNORM_BLOCK;
        case texpack::kFormatBC5: return srgb ? VK_FORMAT_UNDEFINED : VK_FORMAT_BC5_UNORM_BLOCK;
        default: return VK_FORMAT_UNDEFINED;
    }
}
// The view's channels. One channel (BC4): repeated in g and b, as the grey RGBA8 image it replaces read -
// no shader knows the difference. Two channels (BC5, a normal map's x and y): as they are - blue reads
// 0, which is how shaders/normal_map.glsl nm_unpack knows to rebuild z; alpha reads 1 as before.
VkComponentMapping packed_swizzle(uint32_t pformat) {
    VkComponentMapping m{ VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };
    if (pformat == texpack::kFormatBC4) { m.g = VK_COMPONENT_SWIZZLE_R; m.b = VK_COMPONENT_SWIZZLE_R; m.a = VK_COMPONENT_SWIZZLE_ONE; }
    if (pformat == texpack::kFormatBC5) { m.b = VK_COMPONENT_SWIZZLE_ZERO; m.a = VK_COMPONENT_SWIZZLE_ONE; }
    return m;
}
VkFormat stream_vk_format(const TextureStreamSource& s) { return packed_vk_format(s.pformat, s.format); }
} // namespace

void texture_stream_opt_in(const std::string& prefix, uint32_t tail_dim) {
    std::lock_guard<std::mutex> lk(g_stream_mu);
    for (auto& o : g_stream_opt) if (o.first == prefix) { o.second = tail_dim; return; }
    g_stream_opt.emplace_back(prefix, tail_dim);
}
void texture_stream_opt_clear() {
    std::lock_guard<std::mutex> lk(g_stream_mu);
    g_stream_opt.clear();
}
bool texture_stream_source(VkImage image, TextureStreamSource& out) {
    std::lock_guard<std::mutex> lk(g_stream_mu);
    const auto it = g_stream_src.find(image);
    if (it == g_stream_src.end()) return false;
    out = it->second;
    return true;
}
void texture_stream_forget(VkImage image) {
    std::lock_guard<std::mutex> lk(g_stream_mu);
    g_stream_src.erase(image);
}

// The levels from `top` down, read from the file straight into a staging buffer. Any thread
// (the allocator is thread-safe; nothing here touches a queue).
TextureStreamStaged texture_stream_read(VkDevice device, VmaAllocator alloc, const TextureStreamSource& s, uint32_t top) {
    TextureStreamStaged st{};
    if (top >= s.mips) return st;
    const size_t at = texpack::mip_offset(s.width, s.height, top, s.pformat);
    const size_t total = texpack::mip_offset(s.width, s.height, s.mips, s.pformat);
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = total - at; bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_CPU_ONLY;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(alloc, &bci, &aci, &st.buf, &st.alloc, &info) != VK_SUCCESS) return TextureStreamStaged{};
    bool ok = false;
    if (FILE* fp = std::fopen(s.path.c_str(), "rb")) {
        texpack::Header h{};
        ok = std::fread(&h, sizeof(h), 1, fp) == 1 && h.width == s.width && h.height == s.height && h.mips == s.mips && h.format == s.pformat &&
             _fseeki64(fp, static_cast<long long>(sizeof(h) + at), SEEK_SET) == 0 &&
             std::fread(info.pMappedData, 1, total - at, fp) == total - at;
        std::fclose(fp);
    }
    if (!ok) { vmaDestroyBuffer(alloc, st.buf, st.alloc); return TextureStreamStaged{}; }
    st.bytes = total - at; st.top = top;
    {
        const uint32_t w = (std::max)(1u, s.width >> top), h = (std::max)(1u, s.height >> top), mips = s.mips - top;
        const VkFormat vf = stream_vk_format(s);
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = vf;
        ici.extent = { w, h, 1 };
        ici.mipLevels = mips; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo iaci{};
        iaci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(alloc, &ici, &iaci, &st.image, &st.image_alloc, nullptr) != VK_SUCCESS) { vmaDestroyBuffer(alloc, st.buf, st.alloc); return TextureStreamStaged{}; }
        vmaSetAllocationName(alloc, st.image_alloc, s.label.c_str());
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = st.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = vf;
        vci.components = packed_swizzle(s.pformat);
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = mips;
        vci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device, &vci, nullptr, &st.view) != VK_SUCCESS) {
            vmaDestroyImage(alloc, st.image, st.image_alloc); vmaDestroyBuffer(alloc, st.buf, st.alloc); return TextureStreamStaged{};
        }
    }
    st.ok = true;
    return st;
}
void texture_stream_discard(VkDevice device, VmaAllocator alloc, TextureStreamStaged& st) {
    if (st.view) vkDestroyImageView(device, st.view, nullptr);
    if (st.image) vmaDestroyImage(alloc, st.image, st.image_alloc);
    if (st.buf) vmaDestroyBuffer(alloc, st.buf, st.alloc);
    st = TextureStreamStaged{};
}

// The image for those levels: made here, filled by a copy that is not waited for (gpu_async_submit,
// mesh.h); *done is set once the GPU has written it - only then may it be sampled. Main thread.
Texture2D texture_stream_upload(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t qf,
                                const TextureStreamSource& s, TextureStreamStaged st, std::shared_ptr<std::atomic<bool>> done) {
    Texture2D r{};
    if (!st.ok) return r;
    const uint32_t w = (std::max)(1u, s.width >> st.top), h = (std::max)(1u, s.height >> st.top), mips = s.mips - st.top;
    r.image = st.image; r.alloc = st.image_alloc; r.view = st.view;
    const VkImage image = r.image;
    const VkBuffer sbuf = st.buf;
    const uint32_t sw = s.width, sh = s.height, pf = s.pformat, top = st.top;
    gpu_async_submit(device, queue, qf,
        [&](VkCommandBuffer cb) {
            layout_transition(cb, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                              VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 0, mips);
            std::vector<VkBufferImageCopy> regions(mips);
            const size_t base = texpack::mip_offset(sw, sh, top, pf);
            for (uint32_t m = 0; m < mips; ++m) {
                VkBufferImageCopy& rg = regions[m];
                rg = {};
                rg.bufferOffset = texpack::mip_offset(sw, sh, top + m, pf) - base;
                rg.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                rg.imageSubresource.mipLevel = m;
                rg.imageSubresource.layerCount = 1;
                rg.imageExtent = { (std::max)(1u, w >> m), (std::max)(1u, h >> m), 1 };
            }
            vkCmdCopyBufferToImage(cb, sbuf, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(regions.size()), regions.data());
            layout_transition(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, 0, mips);
        },
        [alloc, st, done]() mutable {
            vmaDestroyBuffer(alloc, st.buf, st.alloc);
            if (done) done->store(true);
        });
    r.width = int(w); r.height = int(h);
    r.ok = true;
    TextureStreamSource reg = s;
    reg.top = st.top;
    {
        std::lock_guard<std::mutex> lk(g_stream_mu);
        g_stream_src[r.image] = std::move(reg);
    }
    return r;
}

void texture_upload_batch_begin() { g_upload_batch = true; }
void texture_upload_batch_sync(VkDevice device, VmaAllocator alloc, VkQueue queue) {
    flush_pending(device, alloc, queue);   // batch stays open
}
void texture_upload_batch_flush(VkDevice device, VmaAllocator alloc, VkQueue queue) {
    const auto t0 = std::chrono::steady_clock::now();
    const size_t n = g_pending_uploads.size();
    flush_pending(device, alloc, queue);
    g_upload_batch = false;
    log::infof("[texture] batch flush: %zu uploads, %.1f ms GPU wait", n,
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    static const bool log_mem = std::getenv("VIBE_LOG_TEX_MEM") != nullptr;
    if (log_mem)
        log::infof("[texture] textures so far: %.1f MB of video memory (%.1f MB of it block-compressed): BC7 %.1f, BC1 %.1f, BC4 %.1f, BC5 %.1f, RGBA8 levels %.1f, RGBA8 as uploaded %.1f MB",
                   double(g_tex_bytes.load()) / 1e6, double(g_tex_packed_bytes.load()) / 1e6,
                   double(g_tex_format_bytes[texpack::kFormatBC7].load()) / 1e6, double(g_tex_format_bytes[texpack::kFormatBC1].load()) / 1e6,
                   double(g_tex_format_bytes[texpack::kFormatBC4].load()) / 1e6, double(g_tex_format_bytes[texpack::kFormatBC5].load()) / 1e6,
                   double(g_tex_format_bytes[texpack::kFormatRGBA8].load()) / 1e6, double(g_tex_format_bytes[0].load()) / 1e6);
}

static Texture2D upload_packed_core(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t qf,
                                    const std::vector<uint8_t>& data, int w, int h, int mips, uint32_t pformat,
                                    VkFormat format, const char* label, const std::string* stream_path = nullptr);

// The VRAM budget guard for a texture about to be made (VK_EXT_memory_budget through VMA): the
// largest side it may keep, 0 = all of it. Past 85 % of the budget a big texture drops its largest
// mip, past 95 % two - the picture loses a little sharpness close up instead of the driver moving
// memory to system RAM (frames of hundreds of ms). VIBE_TEX_BUDGET_TEST=<0..1>: act as if the budget
// were filled that far (to see it work).
static uint32_t texture_budget_cap(VmaAllocator alloc, int w, int h) {
    const int big = (std::max)(w, h);
    if (big < 1024) return 0;
    static const float test_fill = [] { const char* e = std::getenv("VIBE_TEX_BUDGET_TEST"); return e ? float(std::atof(e)) : -1.0f; }();
    double fill = test_fill;
    if (fill < 0.0) {
        const VkPhysicalDeviceMemoryProperties* mp = nullptr;
        vmaGetMemoryProperties(alloc, &mp);
        VmaBudget bud[VK_MAX_MEMORY_HEAPS]{};
        vmaGetHeapBudgets(alloc, bud);
        double used = 0.0, budget = 0.0;
        for (uint32_t i = 0; i < mp->memoryHeapCount; ++i)
            if (mp->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) { used += double(bud[i].usage); budget += double(bud[i].budget); }
        if (budget <= 0.0) return 0;
        fill = (used + double(w) * double(h) * 4.0 * 1.34) / budget;
    }
    uint32_t cap = 0;
    if (fill > 0.95) cap = uint32_t(big / 4);
    else if (fill > 0.85) cap = uint32_t(big / 2);
    if (cap) {
        static int warned = 0;
        if (warned++ < 8) log::warnf("[vram] near the budget (%.0f %% full): textures lose their largest mip(s) (%d -> %u)", fill * 100.0, big, cap);
    }
    return cap;
}
static unsigned char* downsample_rgba8(const unsigned char* src, int sw, int sh, int dw, int dh);

static Texture2D upload_rgba8_core(VkDevice device, VmaAllocator alloc,
                                   VkQueue queue, uint32_t qf,
                                   const unsigned char* pixels,
                                   int w, int h, VkFormat format,
                                   const char* label, bool compress = true, bool from_file = false, const char* source = nullptr) {
    Texture2D r{};
    // (`source`: the file these pixels are, when the label is not its path - upload_texture_from_file_as; its packed copy goes next to it)
    const char* src_file = source ? source : (from_file ? label : nullptr);
    // BC7 from the run-time cache (engine/tex_cache.h) when these pixels were seen before;
    // else uploaded as they are and their BC7 copy made in the background for the next start.
    const bool bc_able = compress && (format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM);
    const uint32_t cap = texture_budget_cap(alloc, w, h);
    if (bc_able && texcache::enabled()) {
        int cw = w, ch = h, mips = 0;
        uint32_t pf = 0;
        std::vector<uint8_t> data;
        const bool srgb = format == VK_FORMAT_R8G8B8A8_SRGB;
        std::string found;
        const uint32_t tail = stream_tail_for(label);       // (a streamed texture: only its small levels now - tex_stream_gpu.cpp loads the rest by need)
        const uint32_t lim = cap && tail ? (std::min)(cap, tail) : (cap ? cap : tail);
        bool stale = false;
        if (texcache::find(label, pixels, cw, ch, srgb, data, mips, pf, lim, &found, &stale)) {
            if (stale) texcache::schedule(label, pixels, w, h, srgb, src_file);      // (an older cook's copy: shown this run, made again for the next)
            else if (src_file && cap == 0) { if (tail) texcache::keep_file_next_to(src_file, found); else texcache::keep_next_to(src_file, data, cw, ch, mips, srgb, pf); }
            r = upload_packed_core(device, alloc, queue, qf, data, cw, ch, mips, pf, format, label, &found);
            if (r.ok) return r;
        } else {
            texcache::schedule(label, pixels, w, h, srgb, src_file);   // (a file: its copy goes next to it, <file>.vtex)
        }
    }
    unsigned char* capped = nullptr;
    if (cap > 0 && (std::max)(w, h) > int(cap)) {
        const int dw = (std::max)(1, w * int(cap) / (std::max)(w, h)), dh = (std::max)(1, h * int(cap) / (std::max)(w, h));
        capped = downsample_rgba8(pixels, w, h, dw, dh);
        if (capped) { pixels = capped; w = dw; h = dh; }
    }
    struct FreeCapped { unsigned char* p; ~FreeCapped() { std::free(p); } } free_capped{ capped };
    const auto t_start = std::chrono::steady_clock::now();
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 4;

    VkBuffer stage_buf = VK_NULL_HANDLE;
    VmaAllocation stage_alloc = nullptr;
    {
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = bytes, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_CPU_ONLY;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vk_check(vmaCreateBuffer(alloc, &bci, &aci, &stage_buf, &stage_alloc, nullptr),
                 "tex staging");
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(alloc, stage_alloc, &info);
        std::memcpy(info.pMappedData, pixels, static_cast<size_t>(bytes));
    }
    // (caller owns `pixels` and frees it after we return)

    const uint32_t mip_count = mip_levels_for(w, h);

    {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = format;
        ici.extent = { static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1 };
        ici.mipLevels = mip_count; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        // TRANSFER_SRC needed for the blit chain that generates mip levels.
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(alloc, &ici, &aci, &r.image, &r.alloc, nullptr),
                 "tex image");
        vmaSetAllocationName(alloc, r.alloc, label);   // (VIBE_LOG_VRAM report)
        texture_stream_forget(r.image);                 // (a handle used again: not the packed image it was)
    }
    {
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = r.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = format;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.baseMipLevel = 0;
        vci.subresourceRange.levelCount = mip_count;
        vci.subresourceRange.baseArrayLayer = 0; vci.subresourceRange.layerCount = 1;
        vk_check(vkCreateImageView(device, &vci, nullptr, &r.view), "tex view");
    }

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci{
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex = qf,
    };
    vk_check(vkCreateCommandPool(device, &pci, nullptr, &pool), "tex pool");
    VkCommandBufferAllocateInfo cbai{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .pNext = nullptr, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VkCommandBuffer cb = VK_NULL_HANDLE;
    vk_check(vkAllocateCommandBuffers(device, &cbai, &cb), "tex cb");
    VkCommandBufferBeginInfo cbi{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    };
    vk_check(vkBeginCommandBuffer(cb, &cbi), "tex begin");

    // Upload mip 0 (the loaded pixels). All other mips stay UNDEFINED until
    // the blit chain below populates them.
    layout_transition(cb, r.image,
                      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      0, 1);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = { static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1 };
    vkCmdCopyBufferToImage(cb, stage_buf, r.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // Mip chain via vkCmdBlitImage with linear filter. Each level reads from
    // the (now TRANSFER_SRC) parent and writes a half-sized version.
    int32_t mip_w = w, mip_h = h;
    for (uint32_t lvl = 1; lvl < mip_count; ++lvl) {
        // Parent (lvl-1): TRANSFER_DST → TRANSFER_SRC.
        // Src-stage depends on what wrote the parent: lvl 0 was written by
        // vkCmdCopyBufferToImage (COPY_BIT), every other level was written by
        // vkCmdBlitImage (BLIT_BIT). Picking the wrong one is the
        // WRITE_AFTER_WRITE hazard sync validation flags.
        const VkPipelineStageFlags2 parent_writer_stage =
            (lvl == 1) ? VK_PIPELINE_STAGE_2_COPY_BIT
                       : VK_PIPELINE_STAGE_2_BLIT_BIT;
        layout_transition(cb, r.image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          parent_writer_stage, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                          lvl - 1, 1);
        // Child (lvl): UNDEFINED → TRANSFER_DST.
        layout_transition(cb, r.image,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                          VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          lvl, 1);

        int32_t child_w = (mip_w / 2 > 1) ? (mip_w / 2) : 1;
        int32_t child_h = (mip_h / 2 > 1) ? (mip_h / 2) : 1;
        VkImageBlit blit{};
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel = lvl - 1;
        blit.srcSubresource.layerCount = 1;
        blit.srcOffsets[1] = { mip_w, mip_h, 1 };
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.mipLevel = lvl;
        blit.dstSubresource.layerCount = 1;
        blit.dstOffsets[1] = { child_w, child_h, 1 };
        vkCmdBlitImage(cb, r.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       r.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);

        mip_w = child_w;
        mip_h = child_h;
    }

    // Move the parent levels (TRANSFER_SRC, last read by BLIT) and the last
    // child (TRANSFER_DST) into SHADER_READ_ONLY. Empty parent range when
    // mip_count==1 (single mip written by COPY) is skipped — Vulkan spec
    // forbids levelCount=0.
    if (mip_count > 1) {
        layout_transition(cb, r.image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_READ_BIT,
                          0, mip_count - 1);
    }
    // Last mip's writer is BLIT_BIT (mip_count > 1) or COPY_BIT (mip_count == 1).
    const VkPipelineStageFlags2 last_writer =
        (mip_count == 1) ? VK_PIPELINE_STAGE_2_COPY_BIT
                         : VK_PIPELINE_STAGE_2_BLIT_BIT;
    layout_transition(cb, r.image,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      last_writer, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_READ_BIT,
                      mip_count - 1, 1);

    vk_check(vkEndCommandBuffer(cb), "tex end");
    VkSubmitInfo si{ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = nullptr,
                     .waitSemaphoreCount = 0, .pWaitSemaphores = nullptr,
                     .pWaitDstStageMask = nullptr,
                     .commandBufferCount = 1, .pCommandBuffers = &cb,
                     .signalSemaphoreCount = 0, .pSignalSemaphores = nullptr };
    VkFence async_fence = VK_NULL_HANDLE;
    if (g_upload_async_done) {
        const VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
        vk_check(vkCreateFence(device, &fci, nullptr, &async_fence), "tex async fence");
    }
    vk_check(vkQueueSubmit(queue, 1, &si, async_fence), "tex submit");
    const auto t_sub = std::chrono::steady_clock::now();
    if (async_fence) {
        // (not waited for: mesh.h gpu_async_adopt frees the pool and the staging once the fence signals, and says so)
        auto done = g_upload_async_done;
        gpu_async_adopt(device, async_fence, pool, [alloc, stage_buf, stage_alloc, done]() { vmaDestroyBuffer(alloc, stage_buf, stage_alloc); done->store(true); });
    } else if (g_upload_batch) {
        g_pending_uploads.push_back({ pool, stage_buf, stage_alloc });
        g_pending_bytes += bytes;
        if (g_pending_bytes > (VkDeviceSize(768) << 20)) flush_pending(device, alloc, queue);   // cap staging RAM
    } else {
        vk_check(vkQueueWaitIdle(queue), "tex wait");
        vkDestroyCommandPool(device, pool, nullptr);
        vmaDestroyBuffer(alloc, stage_buf, stage_alloc);
    }

    const auto t_end = std::chrono::steady_clock::now();
    log::infof("[texture] uploaded %s: %dx%d (%.1f ms cpu, %.1f ms gpu wait)", label, w, h,
               std::chrono::duration<double, std::milli>(t_sub - t_start).count(),
               std::chrono::duration<double, std::milli>(t_end - t_sub).count());
    loader::pump();          // (start-up only, main thread only: the loading screen keeps moving)
    g_tex_bytes += mip_chain_bytes(w, h, 64, false);
    g_tex_format_bytes[0] += mip_chain_bytes(w, h, 64, false);
    r.ok = true;
    return r;
}

// A packed texture (engine/tex_pack.h): its BC7 mips copied as they are, nothing made on the GPU.
// `format` is what the caller would have sampled the RGBA8 image as; the block format follows it.
static Texture2D upload_packed_core(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t qf,
                                    const std::vector<uint8_t>& data, int w, int h, int mips, uint32_t pformat,
                                    VkFormat format, const char* label, const std::string* stream_path) {
    Texture2D r{};
    const bool rgba = pformat == texpack::kFormatRGBA8;
    const VkFormat bc = packed_vk_format(pformat, format);
    if (bc == VK_FORMAT_UNDEFINED) {
        log::warnf("[texture] %s: a packed %s copy cannot be sampled as format %d", label, texfmt::format_name(pformat), int(format));
        return r;
    }
    if (mips < 1 || data.size() != texpack::mip_offset(uint32_t(w), uint32_t(h), uint32_t(mips), pformat)) {
        log::warnf("[texture] %s: packed copy of the wrong size", label);
        return r;
    }
    const auto t_start = std::chrono::steady_clock::now();
    const VkDeviceSize bytes = data.size();
    VkBuffer stage_buf = VK_NULL_HANDLE;
    VmaAllocation stage_alloc = nullptr;
    {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = bytes; bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_CPU_ONLY;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vk_check(vmaCreateBuffer(alloc, &bci, &aci, &stage_buf, &stage_alloc, nullptr), "tex staging (packed)");
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(alloc, stage_alloc, &info);
        std::memcpy(info.pMappedData, data.data(), data.size());
    }
    {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = bc;
        ici.extent = { uint32_t(w), uint32_t(h), 1 };
        ici.mipLevels = uint32_t(mips); ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(alloc, &ici, &aci, &r.image, &r.alloc, nullptr), "tex image (packed)");
        vmaSetAllocationName(alloc, r.alloc, label);
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = r.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = bc;
        vci.components = packed_swizzle(pformat);
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = uint32_t(mips);
        vci.subresourceRange.layerCount = 1;
        vk_check(vkCreateImageView(device, &vci, nullptr, &r.view), "tex view (packed)");
    }
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pci.queueFamilyIndex = qf;
    vk_check(vkCreateCommandPool(device, &pci, nullptr, &pool), "tex pool (packed)");
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = pool; cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    vk_check(vkAllocateCommandBuffers(device, &cbai, &cb), "tex cb (packed)");
    VkCommandBufferBeginInfo cbi{};
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk_check(vkBeginCommandBuffer(cb, &cbi), "tex begin (packed)");
    layout_transition(cb, r.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 0, uint32_t(mips));
    std::vector<VkBufferImageCopy> regions(static_cast<size_t>(mips));
    for (int m = 0; m < mips; ++m) {
        VkBufferImageCopy& rg = regions[size_t(m)];
        rg = {};
        rg.bufferOffset = texpack::mip_offset(uint32_t(w), uint32_t(h), uint32_t(m), pformat);
        rg.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        rg.imageSubresource.mipLevel = uint32_t(m);
        rg.imageSubresource.layerCount = 1;
        rg.imageExtent = { uint32_t((std::max)(1, w >> m)), uint32_t((std::max)(1, h >> m)), 1 };
    }
    vkCmdCopyBufferToImage(cb, stage_buf, r.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           uint32_t(regions.size()), regions.data());
    layout_transition(cb, r.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, 0, uint32_t(mips));
    vk_check(vkEndCommandBuffer(cb), "tex end (packed)");
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    vk_check(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "tex submit (packed)");
    if (g_upload_batch) {
        g_pending_uploads.push_back({ pool, stage_buf, stage_alloc });
        g_pending_bytes += bytes;
        if (g_pending_bytes > (VkDeviceSize(768) << 20)) flush_pending(device, alloc, queue);
    } else {
        vk_check(vkQueueWaitIdle(queue), "tex wait (packed)");
        vkDestroyCommandPool(device, pool, nullptr);
        vmaDestroyBuffer(alloc, stage_buf, stage_alloc);
    }
    log::infof("[texture] uploaded %s: %dx%d packed %s, %d mips (%.1f ms)", label, w, h, texfmt::format_name(pformat), mips,
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_start).count());
    loader::pump();
    g_tex_bytes += bytes;
    if (!rgba) g_tex_packed_bytes += bytes;
    if (pformat < 8) g_tex_format_bytes[pformat] += bytes;
    r.width = w; r.height = h;
    r.ok = true;
    if (stream_path) stream_register(r, *stream_path, pformat, format, label);
    return r;
}

bool texture_file_exists(const std::string& path) { return texpack::source_or_packed_exists(path); }

// The packed copy of `path` when there is a usable one (max_dim > 0: its larger mips skipped).
static bool recook_decode(const std::string& path, int want_w, int want_h, std::vector<uint8_t>& px, int& w, int& h);
static bool load_packed(const std::string& path, uint32_t max_dim, TextureCpuPixels& out) {
    texpack::promote_next(path);
    std::string pp = texpack::usable_packed(path);
    if (pp.empty()) {
        // A copy made from this very file by an older cook (before engine/tex_format.h chose the format):
        // shown this run as what it is, and made again in the background from the file - no decode on
        // this thread, no run in RGBA8.
        if (!texcache::writes_next_to_source()) return false;      // (VIBE_NO_VTEX_WRITE: the file is read and its copy kept in the cache folder)
        pp = texpack::stale_packed(path);
        if (pp.empty()) return false;
        texpack::Header hd{};
        if (!texpack::read_header(pp, hd)) return false;
        texcache::recook_file(path, int(hd.width), int(hd.height), (hd.flags & texpack::kFlagSrgbMips) != 0, recook_decode);
    }
    if (const uint32_t tail = stream_tail_for(path.c_str())) max_dim = max_dim ? (std::min)(max_dim, tail) : tail;
    texpack::Image img;
    if (!texpack::read(pp, img, max_dim)) { log::warnf("[texture] %s is not understood - the source is read", pp.c_str()); return false; }
    out.width = int(img.width); out.height = int(img.height);
    out.packed_mips = int(img.mips);
    out.packed_format = img.format;
    out.packed = std::move(img.data);
    out.packed_path = pp;
    return true;
}

Texture2D upload_texture_from_file(VkDevice device, VmaAllocator alloc,
                                   VkQueue queue, uint32_t qf,
                                   const std::string& path, VkFormat format, bool compress) {
    {
        TextureCpuPixels pk;
        if (load_packed(path, 0, pk)) {
            Texture2D r = upload_packed_core(device, alloc, queue, qf, pk.packed, pk.width, pk.height,
                                             pk.packed_mips, pk.packed_format, format, path.c_str(), &pk.packed_path);
            if (r.ok) return r;
        }
    }
    int w = 0, h = 0;
    // Fast path: try the .qtc cache. Falls back to JPG decode on miss
    // / stale / corrupt. The cache stores raw RGBA8 mip-0 pixels;
    // mip generation still happens on the GPU much faster than CPU.
    unsigned char* pixels = try_load_cache(path, &w, &h);
    bool from_cache = pixels != nullptr;
    if (!pixels) {
        int comps = 0;
        pixels = stbi_load(path.c_str(), &w, &h, &comps, 4);
        if (!pixels) {
            // Caller probes multiple paths — only worth logging at the
            // call site when every probe fails.
            return {};
        }
        // Best-effort cache write so the next launch skips the decode.
        save_cache(path, pixels, w, h);
    }
    Texture2D r = upload_rgba8_core(device, alloc, queue, qf, pixels,
                                    w, h, format, path.c_str(), compress, /*from_file=*/true);
    r.width  = w;
    r.height = h;
    stbi_image_free(pixels);
    (void)from_cache;
    return r;
}

// A picture file uploaded under a LABEL of its own (the name the cache, the format rule and the memory report know it
// by). Its packed copy next to the file (<path>.vtex, written from the cache's copy the first time the cache has one)
// is read WITHOUT decoding the file; only without one is the file decoded, as before (2026-12-12, agent "perf4": the
// MetaHuman atlases - 8192 x 12288 PNGs - were decoded at every start to find their copy by the pixels' hash: 4.3 s).
Texture2D upload_texture_from_file_as(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t qf,
                                      const std::string& path, VkFormat format, const char* label) {
    {
        TextureCpuPixels pk;
        if (load_packed(path, 0, pk)) {
            Texture2D r = upload_packed_core(device, alloc, queue, qf, pk.packed, pk.width, pk.height,
                                             pk.packed_mips, pk.packed_format, format, label, &pk.packed_path);
            if (r.ok) { r.width = pk.width; r.height = pk.height; return r; }
        }
    }
    int w = 0, h = 0, comps = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &comps, 4);
    if (!pixels) return {};
    Texture2D r = upload_rgba8_core(device, alloc, queue, qf, pixels, w, h, format, label, /*compress=*/true, /*from_file=*/false, path.c_str());
    r.width = w; r.height = h;
    stbi_image_free(pixels);
    return r;
}

Texture2D upload_texture_from_pixels(VkDevice device, VmaAllocator alloc,
                                     VkQueue queue, uint32_t qf,
                                     const unsigned char* pixels,
                                     int w, int h, VkFormat format,
                                     const char* label, bool compress) {
    Texture2D r = upload_rgba8_core(device, alloc, queue, qf, pixels, w, h,
                                    format, label ? label : "<pixels>", compress);
    // Mirror upload_texture_from_file: callers (loader BG, procedural
    // splat) read .width / .height to drive blits and aspect-ratio
    // math, and upload_rgba8_core leaves them zero.
    r.width  = w;
    r.height = h;
    return r;
}

Texture2D upload_texture_from_pixels_async(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t qf,
                                           const unsigned char* pixels, int w, int h, VkFormat format,
                                           const char* label, std::shared_ptr<std::atomic<bool>> done) {
    g_upload_async_done = std::move(done);
    Texture2D r = upload_texture_from_pixels(device, alloc, queue, qf, pixels, w, h, format, label, /*compress=*/false);
    if (!r.ok && g_upload_async_done) g_upload_async_done->store(true);      // (nothing to wait for)
    g_upload_async_done.reset();
    return r;
}

void destroy_texture_2d(VkDevice device, VmaAllocator alloc, Texture2D& t) {
    if (t.image) texture_stream_forget(t.image);
    if (t.view)  vkDestroyImageView(device, t.view, nullptr);
    if (t.image) vmaDestroyImage(alloc, t.image, t.alloc);
    t = {};
}

// ---- Streaming / parallel texture loading -----------------------------
// CPU-only decode. Wraps the existing cache-then-stbi probe so worker
// threads can decode JPGs in parallel while the main thread sequences
// GPU uploads — total init time becomes max(decode) + sum(upload)
// instead of the previous sum(decode + upload). On an 8-core CPU with
// 8K JPG sources that's a ~5× wall-clock cut for the textures init.
// Texture streaming budget. 8K source assets are decoded at half
// resolution (4K) — drops JPG decode + GPU upload by 4× without a
// visible quality hit at typical viewing distance. Override via the
// VIBE_TEX_MAX_DIM env var (set to 0 to disable, 8192 to keep full
// resolution). 8K textures are overkill at 1280×720 anyway; mip-LOD
// already drops to 4K-equivalent for most pixels.
static int texture_max_dim() {
    static int cached = -1;
    if (cached >= 0) return cached;
    const char* e = std::getenv("VIBE_TEX_MAX_DIM");
    cached = e ? std::atoi(e) : 4096;
    if (cached < 0) cached = 0;
    return cached;
}

// Box-downsample RGBA8 to the given dimensions. In-place safe? No,
// allocates a fresh buffer. Caller must std::free() the input AND the
// returned buffer when done.
static unsigned char* downsample_rgba8(const unsigned char* src,
                                       int sw, int sh,
                                       int dw, int dh) {
    auto* dst = static_cast<unsigned char*>(std::malloc(
        static_cast<size_t>(dw) * dh * 4));
    if (!dst) return nullptr;
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            // Map dst pixel back to a tile in src; average the 4 corners.
            // Cheaper than a proper Lanczos but quality at 4K is fine.
            float sx0f = float(x)     * float(sw) / float(dw);
            float sx1f = float(x + 1) * float(sw) / float(dw);
            float sy0f = float(y)     * float(sh) / float(dh);
            float sy1f = float(y + 1) * float(sh) / float(dh);
            int sx0 = int(sx0f), sx1 = (std::min)(sw - 1, int(sx1f));
            int sy0 = int(sy0f), sy1 = (std::min)(sh - 1, int(sy1f));
            int n = 0; uint32_t r = 0, g = 0, b = 0, a = 0;
            for (int yy = sy0; yy <= sy1; ++yy) {
                for (int xx = sx0; xx <= sx1; ++xx) {
                    const unsigned char* s = src + (yy * sw + xx) * 4;
                    r += s[0]; g += s[1]; b += s[2]; a += s[3];
                    ++n;
                }
            }
            if (n == 0) n = 1;
            unsigned char* d = dst + (y * dw + x) * 4;
            d[0] = static_cast<unsigned char>(r / n);
            d[1] = static_cast<unsigned char>(g / n);
            d[2] = static_cast<unsigned char>(b / n);
            d[3] = static_cast<unsigned char>(a / n);
        }
    }
    return dst;
}

// The file's pixels at want_w x want_h (the size its packed copy has), for texcache::recook_file. Any thread.
static bool recook_decode(const std::string& path, int want_w, int want_h, std::vector<uint8_t>& px, int& w, int& h) {
    int comps = 0;
    unsigned char* p = stbi_load(path.c_str(), &w, &h, &comps, 4);
    if (!p) return false;
    if (want_w > 0 && want_h > 0 && (w > want_w || h > want_h)) {
        unsigned char* s = downsample_rgba8(p, w, h, want_w, want_h);
        stbi_image_free(p);
        if (!s) return false;
        p = s; w = want_w; h = want_h;
    }
    px.assign(p, p + size_t(w) * size_t(h) * 4);
    std::free(p);
    return true;
}

TextureCpuPixels decode_texture_pixels(const std::string& path) {
    TextureCpuPixels r{};
    r.debug_path = path;
    if (load_packed(path, uint32_t(texture_max_dim()), r)) return r;
    int w = 0, h = 0;
    unsigned char* px = try_load_cache(path, &w, &h);
    if (!px) {
        int comps = 0;
        px = stbi_load(path.c_str(), &w, &h, &comps, 4);
        if (!px) return r;
        save_cache(path, px, w, h);
    }
    // Cap to texture_max_dim — drops 8K → 4K for the heavy castle wall
    // textures. The mip chain already produces 4K-equivalent for typical
    // sample distances at 1280×720, so this is a free 4× bandwidth win.
    const int cap = texture_max_dim();
    if (cap > 0 && (w > cap || h > cap)) {
        int dw, dh;
        if (w >= h) { dw = cap; dh = (std::max)(1, h * cap / w); }
        else        { dh = cap; dw = (std::max)(1, w * cap / h); }
        unsigned char* small_px = downsample_rgba8(px, w, h, dw, dh);
        std::free(px);
        if (!small_px) return r;
        px = small_px;
        w = dw; h = dh;
    }
    r.pixels = px;
    r.width  = w;
    r.height = h;
    return r;
}

Texture2D upload_decoded_pixels(VkDevice device, VmaAllocator alloc,
                                 VkQueue queue, uint32_t queue_family,
                                 TextureCpuPixels&& cpu, VkFormat format) {
    if (!cpu.packed.empty()) {
        Texture2D r = upload_packed_core(device, alloc, queue, queue_family, cpu.packed, cpu.width, cpu.height,
                                         cpu.packed_mips, cpu.packed_format, format, cpu.debug_path.c_str(), &cpu.packed_path);
        cpu.packed.clear();
        cpu.packed.shrink_to_fit();
        return r;
    }
    if (!cpu.pixels || cpu.width <= 0 || cpu.height <= 0) {
        if (cpu.pixels) std::free(cpu.pixels);
        return {};
    }
    Texture2D r = upload_rgba8_core(device, alloc, queue, queue_family,
                                     cpu.pixels, cpu.width, cpu.height,
                                     format, cpu.debug_path.c_str(), /*compress=*/true, /*from_file=*/true);
    r.width  = cpu.width;
    r.height = cpu.height;
    // decode_texture_pixels owns either a stbi_load() buffer or a
    // malloc()'d cache buffer; both are released by stbi_image_free which
    // forwards to free() under the hood. Using free() directly here keeps
    // the API symmetric with malloc-from-cache.
    std::free(cpu.pixels);
    cpu.pixels = nullptr;
    return r;
}

// Background decode job — holds the future-vector that
// start_background_decode kicked off. Lives on the heap so the handle
// stays trivially copyable.
struct BackgroundDecodeJob {
    std::vector<std::future<TextureCpuPixels>> futures;
    std::vector<std::string> paths;            // for empty-path skipping
};

BackgroundDecodeHandle start_background_decode(
    const std::vector<std::string>& paths) {
    auto* job = new BackgroundDecodeJob();
    job->paths = paths;
    job->futures.resize(paths.size());
    for (size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty()) continue;       // skipped
        job->futures[i] = std::async(std::launch::async,
                                       decode_texture_pixels, paths[i]);
    }
    BackgroundDecodeHandle h{};
    h.job = job;
    return h;
}

std::vector<TextureCpuPixels> finish_background_decode(BackgroundDecodeHandle h) {
    std::vector<TextureCpuPixels> out;
    if (!h.job) return out;
    out.resize(h.job->paths.size());
    for (size_t i = 0; i < h.job->paths.size(); ++i) {
        if (h.job->paths[i].empty() || !h.job->futures[i].valid()) continue;
        out[i] = h.job->futures[i].get();
    }
    delete h.job;
    return out;
}

} // namespace vibe
