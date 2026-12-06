// How much memory the process holds (the periodic "[mem]" line: VIBE_LOG_MEM=1, vk_engine.cpp),
// and the one-off breakdown of video memory by kind and of the process's address space
// (`vram_report`, VIBE_LOG_VRAM=<frame>).
// In a file of its own: <windows.h> stays out of the engine's other sources.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

#include <vk_mem_alloc.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "engine/log.h"

namespace vibe {

// Megabytes: what is in RAM now (working set) and what is committed to the process (private).
void process_memory_mb(double& working, double& committed) {
    working = committed = 0.0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        working = double(pmc.WorkingSetSize) / 1048576.0;
        committed = double(pmc.PrivateUsage) / 1048576.0;
    }
#endif
}

namespace {

struct VAlloc {
    std::string type;    // VMA's suballocation type: BUFFER, IMAGE_OPTIMAL, IMAGE_LINEAR, UNKNOWN
    uint64_t size = 0;
    uint64_t usage = 0;  // VkBufferUsageFlags or VkImageUsageFlags
    std::string name;    // vmaSetAllocationName, if the creator gave one
    uint32_t mem_type = 0;
};

// The kind of an allocation, from what Vulkan was told it is for.
const char* vram_kind(const VAlloc& a) {
    const bool image = a.type.rfind("IMAGE", 0) == 0;
    if (image) {
        if (a.usage & (0x10u | 0x20u | 0x80u)) return "render targets";      // colour / depth / input attachment
        if (a.usage & 0x8u) return "storage images (caches, compute)";
        return "textures (sampled only)";
    }
    if (a.type == "BUFFER") {
        if (a.usage & 0x100000u) return "acceleration structures";
        if (a.usage & (0x40u | 0x80u | 0x80000u)) return "geometry (vertex/index/AS input)";
        if (a.usage & (0x20u | 0x8u)) return "storage buffers (pools, scratch, arenas)";
        if (a.usage & (0x10u | 0x4u)) return "uniform buffers";
        if (a.usage & 0x1u) return "staging";
        return "other buffers";
    }
    return "unknown";
}

// Every allocation in VMA's detailed JSON map (each object with "Type": "<kind>" and a "Size"),
// with the memory type it is in (the "Type N" key that holds it).
std::vector<VAlloc> parse_vma_map(const char* js) {
    std::vector<VAlloc> out;
    uint32_t cur_type = 0;
    const char* p = js;
    auto read_str = [](const char*& q) -> std::string {   // q at the opening quote
        std::string s;
        ++q;
        while (*q && *q != '"') { if (*q == '\\' && q[1]) ++q; s += *q++; }
        if (*q) ++q;
        return s;
    };
    auto skip_ws_colon = [](const char*& q) { while (*q == ' ' || *q == '\n' || *q == '\r' || *q == '\t' || *q == ':') ++q; };
    while (*p) {
        if (*p != '"') { ++p; continue; }
        std::string key = read_str(p);
        if (key.size() > 5 && key.compare(0, 5, "Type ") == 0 && key[5] >= '0' && key[5] <= '9') {
            cur_type = uint32_t(std::atoi(key.c_str() + 5));
            continue;
        }
        if (key != "Type") continue;
        skip_ws_colon(p);
        if (*p != '"') continue;
        VAlloc a;
        a.type = read_str(p);
        a.mem_type = cur_type;
        if (a.type == "FREE") continue;
        // the rest of this object: Size, Usage, CustomData, Name
        while (*p && *p != '}') {
            if (*p != '"') { ++p; continue; }
            std::string k = read_str(p);
            skip_ws_colon(p);
            if (k == "Size") a.size = std::strtoull(p, nullptr, 10);
            else if (k == "Usage") a.usage = std::strtoull(p, nullptr, 10);
            else if (k == "Name" && *p == '"') { a.name = read_str(p); continue; }
            else if (*p == '"') { read_str(p); continue; }
            while (*p && *p != ',' && *p != '}') ++p;
        }
        if (a.size) out.push_back(std::move(a));
    }
    return out;
}

// ---- The images the allocator makes, with their shape (VIBE_LOG_VRAM's render-target list) ----
struct ImgInfo { VkExtent3D ext; VkFormat fmt; VkImageUsageFlags usage; uint32_t layers, mips; VkDeviceSize bytes; };
std::mutex g_img_mx;
std::unordered_map<VkImage, ImgInfo> g_imgs;
VkDevice g_track_dev = VK_NULL_HANDLE;

VKAPI_ATTR VkResult VKAPI_CALL track_create_image(VkDevice d, const VkImageCreateInfo* ci, const VkAllocationCallbacks* ac, VkImage* out) {
    const VkResult r = vkCreateImage(d, ci, ac, out);
    if (r == VK_SUCCESS) {
        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(d, *out, &mr);
        std::lock_guard<std::mutex> lk(g_img_mx);
        g_imgs[*out] = { ci->extent, ci->format, ci->usage, ci->arrayLayers, ci->mipLevels, mr.size };
    }
    return r;
}
VKAPI_ATTR void VKAPI_CALL track_destroy_image(VkDevice d, VkImage img, const VkAllocationCallbacks* ac) {
    {
        std::lock_guard<std::mutex> lk(g_img_mx);
        g_imgs.erase(img);
    }
    vkDestroyImage(d, img, ac);
}

// ---- Where a GPU address is (the device-fault dump, vk_engine.cpp dump_device_fault) ----
// A page fault names an address and nothing else. Every buffer, image and memory block the
// allocator makes goes through the wrappers below (setup.cpp hands them to vmaCreateAllocator): what
// is alive is kept, and the last kGmFreed that were destroyed, with the frame. A memory block's
// address is known from the first buffer in it that has a device address (address - offset), so an
// image or a plain buffer in the same block is found too. `gpu_map_explain` then says what the
// address is in - or WAS in, and how many frames ago it was let go.
// Cost: a lock and a table entry per create / destroy. VIBE_NO_GPU_MAP=1 switches it off.
struct GmRes {
    bool image = false;
    uint64_t handle = 0;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    uint64_t off = 0, size = 0, usage = 0, addr = 0, born = 0, died = 0, base = 0;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    VkExtent3D ext{};
};
struct GmMem { uint64_t size = 0, base = 0, born = 0, died = 0; uint32_t type = 0; };
constexpr size_t kGmFreed = 8192, kGmFreedMem = 512;
std::mutex g_gm_mx;
std::unordered_map<uint64_t, GmRes> g_gm_buf, g_gm_img;
std::unordered_map<uint64_t, GmMem> g_gm_mem;
std::vector<GmRes> g_gm_freed;      // (a ring)
size_t g_gm_freed_at = 0;
std::vector<GmMem> g_gm_freed_mem;  // (a ring)
size_t g_gm_freed_mem_at = 0;
std::atomic<uint64_t> g_gm_frame{0};
bool g_gm_vram = false;             // (VIBE_LOG_VRAM's image list is kept too)

void gm_retire(std::unordered_map<uint64_t, GmRes>& m, uint64_t h) {
    std::lock_guard<std::mutex> lk(g_gm_mx);
    auto it = m.find(h);
    if (it == m.end()) return;
    GmRes r = it->second;
    m.erase(it);
    r.died = g_gm_frame.load(std::memory_order_relaxed);
    if (auto mm = g_gm_mem.find(uint64_t(r.mem)); mm != g_gm_mem.end()) r.base = mm->second.base;
    if (g_gm_freed.size() < kGmFreed) g_gm_freed.push_back(r);
    else { g_gm_freed[g_gm_freed_at] = r; g_gm_freed_at = (g_gm_freed_at + 1) % kGmFreed; }
}
VKAPI_ATTR VkResult VKAPI_CALL gm_alloc(VkDevice d, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* ac, VkDeviceMemory* out) {
    const VkResult r = vkAllocateMemory(d, ai, ac, out);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> lk(g_gm_mx);
        g_gm_mem[uint64_t(*out)] = { ai->allocationSize, 0, g_gm_frame.load(std::memory_order_relaxed), 0, ai->memoryTypeIndex };
    }
    return r;
}
VKAPI_ATTR void VKAPI_CALL gm_free(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks* ac) {
    {
        std::lock_guard<std::mutex> lk(g_gm_mx);
        if (auto it = g_gm_mem.find(uint64_t(m)); it != g_gm_mem.end()) {
            GmMem g = it->second;
            g_gm_mem.erase(it);
            g.died = g_gm_frame.load(std::memory_order_relaxed);
            if (g_gm_freed_mem.size() < kGmFreedMem) g_gm_freed_mem.push_back(g);
            else { g_gm_freed_mem[g_gm_freed_mem_at] = g; g_gm_freed_mem_at = (g_gm_freed_mem_at + 1) % kGmFreedMem; }
        }
    }
    vkFreeMemory(d, m, ac);
}
VKAPI_ATTR VkResult VKAPI_CALL gm_create_buffer(VkDevice d, const VkBufferCreateInfo* ci, const VkAllocationCallbacks* ac, VkBuffer* out) {
    const VkResult r = vkCreateBuffer(d, ci, ac, out);
    if (r == VK_SUCCESS) {
        GmRes g;
        g.handle = uint64_t(*out); g.size = ci->size; g.usage = ci->usage; g.born = g_gm_frame.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lk(g_gm_mx);
        g_gm_buf[g.handle] = g;
    }
    return r;
}
VKAPI_ATTR void VKAPI_CALL gm_destroy_buffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks* ac) {
    gm_retire(g_gm_buf, uint64_t(b));
    vkDestroyBuffer(d, b, ac);
}
void gm_bound_buffer(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize off) {
    uint64_t usage = 0;
    {
        std::lock_guard<std::mutex> lk(g_gm_mx);
        auto it = g_gm_buf.find(uint64_t(b));
        if (it == g_gm_buf.end()) return;
        it->second.mem = m; it->second.off = off;
        usage = it->second.usage;
    }
    if (!(usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)) return;
    VkBufferDeviceAddressInfo i{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, b };
    const uint64_t a = vkGetBufferDeviceAddress(d, &i);
    std::lock_guard<std::mutex> lk(g_gm_mx);
    if (auto it = g_gm_buf.find(uint64_t(b)); it != g_gm_buf.end()) it->second.addr = a;
    if (auto mm = g_gm_mem.find(uint64_t(m)); mm != g_gm_mem.end() && a >= off) mm->second.base = a - off;
}
VKAPI_ATTR VkResult VKAPI_CALL gm_bind_buffer(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize off) {
    const VkResult r = vkBindBufferMemory(d, b, m, off);
    if (r == VK_SUCCESS) gm_bound_buffer(d, b, m, off);
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL gm_bind_buffer2(VkDevice d, uint32_t n, const VkBindBufferMemoryInfo* bi) {
    const VkResult r = vkBindBufferMemory2(d, n, bi);
    if (r == VK_SUCCESS) for (uint32_t i = 0; i < n; ++i) gm_bound_buffer(d, bi[i].buffer, bi[i].memory, bi[i].memoryOffset);
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL gm_create_image(VkDevice d, const VkImageCreateInfo* ci, const VkAllocationCallbacks* ac, VkImage* out) {
    const VkResult r = g_gm_vram ? track_create_image(d, ci, ac, out) : vkCreateImage(d, ci, ac, out);
    if (r == VK_SUCCESS) {
        GmRes g;
        g.image = true; g.handle = uint64_t(*out); g.usage = ci->usage; g.fmt = ci->format; g.ext = ci->extent;
        g.born = g_gm_frame.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lk(g_gm_mx);
        g_gm_img[g.handle] = g;
    }
    return r;
}
VKAPI_ATTR void VKAPI_CALL gm_destroy_image(VkDevice d, VkImage img, const VkAllocationCallbacks* ac) {
    gm_retire(g_gm_img, uint64_t(img));
    if (g_gm_vram) track_destroy_image(d, img, ac); else vkDestroyImage(d, img, ac);
}
void gm_bound_image(VkDevice d, VkImage img, VkDeviceMemory m, VkDeviceSize off) {
    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(d, img, &mr);
    std::lock_guard<std::mutex> lk(g_gm_mx);
    if (auto it = g_gm_img.find(uint64_t(img)); it != g_gm_img.end()) { it->second.mem = m; it->second.off = off; it->second.size = mr.size; }
}
VKAPI_ATTR VkResult VKAPI_CALL gm_bind_image(VkDevice d, VkImage img, VkDeviceMemory m, VkDeviceSize off) {
    const VkResult r = vkBindImageMemory(d, img, m, off);
    if (r == VK_SUCCESS) gm_bound_image(d, img, m, off);
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL gm_bind_image2(VkDevice d, uint32_t n, const VkBindImageMemoryInfo* bi) {
    const VkResult r = vkBindImageMemory2(d, n, bi);
    if (r == VK_SUCCESS) for (uint32_t i = 0; i < n; ++i) gm_bound_image(d, bi[i].image, bi[i].memory, bi[i].memoryOffset);
    return r;
}
// One line for a buffer or an image: what it is by size, use and (an image) format and extent.
std::string gm_text(const GmRes& r) {
    char b[256];
    if (r.image)
        std::snprintf(b, sizeof(b), "image %ux%ux%u format %d usage 0x%llx, %.2f MB, made in frame %llu", r.ext.width, r.ext.height, r.ext.depth,
                      int(r.fmt), static_cast<unsigned long long>(r.usage), double(r.size) / 1048576.0, static_cast<unsigned long long>(r.born));
    else
        std::snprintf(b, sizeof(b), "buffer of %llu bytes (%.2f MB) usage 0x%llx (%s), made in frame %llu", static_cast<unsigned long long>(r.size),
                      double(r.size) / 1048576.0, static_cast<unsigned long long>(r.usage),
                      (r.usage & 0x100000u) ? "acceleration structure" : (r.usage & 0x80000u) ? "acceleration structure input: geometry / instances"
                      : (r.usage & 0xC0u) ? "vertex / index" : (r.usage & 0x100u) ? "indirect draws" : (r.usage & 0x20u) ? "storage" : (r.usage & 0x10u) ? "uniform" : "other",
                      static_cast<unsigned long long>(r.born));
    return b;
}

}  // namespace

// With VIBE_LOG_VRAM: the allocator's image creation goes through a wrapper that remembers each
// image's size, format and use (setup.cpp passes these to vmaCreateAllocator).
void vram_track_functions(VmaVulkanFunctions& f) {
    g_gm_vram = std::getenv("VIBE_LOG_VRAM") != nullptr;
    if (std::getenv("VIBE_NO_GPU_MAP")) {      // VIBE_NO_GPU_MAP=1: no table of what is where in video memory (the device-fault dump then names nothing)
        if (!g_gm_vram) return;
        f.vkCreateImage = &track_create_image;
        f.vkDestroyImage = &track_destroy_image;
        return;
    }
    // (the map of GPU addresses, above: every buffer, image and block the allocator makes)
    f.vkAllocateMemory = &gm_alloc;
    f.vkFreeMemory = &gm_free;
    f.vkCreateBuffer = &gm_create_buffer;
    f.vkDestroyBuffer = &gm_destroy_buffer;
    f.vkBindBufferMemory = &gm_bind_buffer;
    f.vkBindBufferMemory2KHR = &gm_bind_buffer2;
    f.vkCreateImage = &gm_create_image;
    f.vkDestroyImage = &gm_destroy_image;
    f.vkBindImageMemory = &gm_bind_image;
    f.vkBindImageMemory2KHR = &gm_bind_image2;
}

// The frame's number, for "made in frame" / "let go n frames ago" (run(), once a frame).
// Is this buffer (a handle) one that lives? True when the map is off or never saw it: only a buffer known to be
// let go says no (VIBE_CHECK_TLAS: helpers.cpp).
bool gpu_map_buffer_live(uint64_t buffer) {
    std::lock_guard<std::mutex> lk(g_gm_mx);
    if (g_gm_buf.count(buffer)) return true;
    for (const GmRes& r : g_gm_freed) if (r.handle == buffer) return false;
    return true;
}

void gpu_map_frame(uint64_t frame) { g_gm_frame.store(frame, std::memory_order_relaxed); }

// What the GPU address `addr` (known to `precision` bytes) is in, into the log: a live buffer or
// image, free room in a live block and what was there before, a block that was given back - or
// nothing the allocator made (an SDK's or the driver's own memory, or a block without a buffer that
// has an address). Then what was let go in the last frames, newest first.
void gpu_map_explain(uint64_t addr, uint64_t precision) {
    std::lock_guard<std::mutex> lk(g_gm_mx);
    const uint64_t now = g_gm_frame.load(std::memory_order_relaxed);
    const uint64_t lo = precision > 1 ? addr & ~(precision - 1) : addr, hi = lo + (precision > 1 ? precision : 1);
    auto ago = [&](uint64_t f) { return static_cast<unsigned long long>(now >= f ? now - f : 0); };
    size_t known = 0;
    uint64_t below = 0, above = ~0ull;
    bool found = false;
    auto freed_in = [&](uint64_t base, uint64_t b_lo, uint64_t b_hi, VkDeviceMemory mem, bool any_mem) {
        // (the newest first: the ring's order is by time)
        int shown = 0;
        for (size_t k = 0; k < g_gm_freed.size() && shown < 8; ++k) {
            const size_t i = (g_gm_freed_at + g_gm_freed.size() - 1 - k) % g_gm_freed.size();
            const GmRes& r = g_gm_freed[i];
            if (!r.base || r.base != base || (!any_mem && r.mem != mem)) continue;
            if (r.off >= b_hi || r.off + r.size <= b_lo) continue;
            log::errorf("[devfault]     WAS there: %s, at offset 0x%llx, LET GO %llu frames ago (frame %llu)", gm_text(r).c_str(),
                        static_cast<unsigned long long>(r.off), ago(r.died), static_cast<unsigned long long>(r.died));
            ++shown;
        }
        if (!shown) log::errorf("[devfault]     nothing of the last %zu destroyed buffers and images was there", g_gm_freed.size());
    };
    for (const auto& e : g_gm_mem) {
        const GmMem& m = e.second;
        if (!m.base) continue;
        ++known;
        if (m.base + m.size <= lo) below = (std::max)(below, m.base + m.size);
        if (m.base >= hi) above = (std::min)(above, m.base);
        if (hi <= m.base || lo >= m.base + m.size) continue;
        found = true;
        const uint64_t o_lo = lo > m.base ? lo - m.base : 0, o_hi = hi - m.base;
        log::errorf("[devfault]   0x%llx is in a LIVE memory block: base 0x%llx, %.1f MB, memory type %u, made in frame %llu; offset 0x%llx",
                    static_cast<unsigned long long>(addr), static_cast<unsigned long long>(m.base), double(m.size) / 1048576.0, m.type,
                    static_cast<unsigned long long>(m.born), static_cast<unsigned long long>(o_lo));
        int live = 0;
        for (const auto* tab : { &g_gm_buf, &g_gm_img })
            for (const auto& re : *tab) {
                const GmRes& r = re.second;
                if (uint64_t(r.mem) != e.first || r.off >= o_hi || r.off + r.size <= o_lo) continue;
                log::errorf("[devfault]     LIVE there: %s, at offset 0x%llx (the address is %lld bytes into it)", gm_text(r).c_str(),
                            static_cast<unsigned long long>(r.off), static_cast<long long>(addr - m.base) - static_cast<long long>(r.off));
                ++live;
            }
        if (!live) log::errorf("[devfault]     nothing lives there now (free room in the block)");
        freed_in(m.base, o_lo, o_hi, VkDeviceMemory(e.first), false);
    }
    for (const GmMem& m : g_gm_freed_mem) {
        if (!m.base || hi <= m.base || lo >= m.base + m.size) continue;
        found = true;
        log::errorf("[devfault]   0x%llx is in a memory block GIVEN BACK %llu frames ago (frame %llu): base 0x%llx, %.1f MB, memory type %u",
                    static_cast<unsigned long long>(addr), ago(m.died), static_cast<unsigned long long>(m.died),
                    static_cast<unsigned long long>(m.base), double(m.size) / 1048576.0, m.type);
        freed_in(m.base, lo > m.base ? lo - m.base : 0, hi - m.base, VK_NULL_HANDLE, true);
    }
    if (!found) {
        // (a destroyed buffer whose own address is known, in a block that is not)
        for (const GmRes& r : g_gm_freed)
            if (r.addr && r.addr < hi && r.addr + r.size > lo) {
                found = true;
                log::errorf("[devfault]   0x%llx WAS in: %s, LET GO %llu frames ago", static_cast<unsigned long long>(addr), gm_text(r).c_str(), ago(r.died));
            }
    }
    if (!found) {
        log::errorf("[devfault]   0x%llx is in nothing the game's allocator made and knows the address of (%zu of %zu live blocks known; the nearest known block ends at 0x%llx below it, the next starts at 0x%llx): an SDK's or the driver's own memory, a block with no addressable buffer in it, or a wild address",
                    static_cast<unsigned long long>(addr), known, g_gm_mem.size(), static_cast<unsigned long long>(below),
                    static_cast<unsigned long long>(above == ~0ull ? 0 : above));
    }
    // What was let go lately - a page fault is most often a read of one of these.
    int shown = 0;
    for (size_t k = 0; k < g_gm_freed.size() && shown < 24; ++k) {
        const size_t i = (g_gm_freed_at + g_gm_freed.size() - 1 - k) % g_gm_freed.size();
        const GmRes& r = g_gm_freed[i];
        if (now > r.died + 600) break;
        log::errorf("[devfault]   let go %4llu frames ago: %s%s", ago(r.died), gm_text(r).c_str(), r.base ? "" : " (address not known)");
        ++shown;
    }
    if (!shown) log::errorf("[devfault]   no buffer or image was destroyed in the last 600 frames (now frame %llu)", static_cast<unsigned long long>(now));
}

// The attachments (render targets) alive now, the largest first: extent, format, layers, size.
void vram_report_targets() {
    std::vector<std::pair<VkImage, ImgInfo>> v;
    {
        std::lock_guard<std::mutex> lk(g_img_mx);
        for (const auto& e : g_imgs)
            if (e.second.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT))
                v.push_back(e);
    }
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.bytes > b.second.bytes; });
    double tot = 0.0;
    for (const auto& e : v) tot += double(e.second.bytes);
    log::infof("[vram-report] render targets and storage images: %zu, %.1f MB", v.size(), tot / 1048576.0);
    for (size_t i = 0; i < v.size() && i < 60; ++i) {
        const ImgInfo& m = v[i].second;
        log::infof("[vram-report]   rt %6.1f MB  %5ux%-5u x%-3u layers %-3u mips %-2u format %-4d usage 0x%03x", double(m.bytes) / 1048576.0,
                   m.ext.width, m.ext.height, m.ext.depth, m.layers, m.mips, int(m.fmt), unsigned(m.usage));
    }
}

// Once: video memory by kind (from what each allocation was created for), the biggest
// allocations by name, what the driver counts beyond the engine's own allocations, and the
// process's address space by kind. `where` is written into each line.
void vram_report(VmaAllocator allocator, const char* where) {
    const VkPhysicalDeviceMemoryProperties* mp = nullptr;
    vmaGetMemoryProperties(allocator, &mp);
    VmaBudget bud[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(allocator, bud);
    double used = 0.0, budget = 0.0, ours = 0.0, blocks = 0.0;
    for (uint32_t h = 0; h < mp->memoryHeapCount; ++h) {
        if (!(mp->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
        used += double(bud[h].usage); budget += double(bud[h].budget);
        ours += double(bud[h].statistics.allocationBytes); blocks += double(bud[h].statistics.blockBytes);
    }
    constexpr double MB = 1048576.0;
    log::infof("[vram-report] %s: driver says %.0f MB used of a %.0f MB budget; engine allocations %.0f MB in %.0f MB of blocks (%.0f MB unused in blocks); %.0f MB not from the engine's allocator (SDKs, swapchain, driver)",
               where, used / MB, budget / MB, ours / MB, blocks / MB, (blocks - ours) / MB, (used - blocks) / MB);

    char* js = nullptr;
    vmaBuildStatsString(allocator, &js, VK_TRUE);
    std::vector<VAlloc> all = js ? parse_vma_map(js) : std::vector<VAlloc>{};
    if (js) vmaFreeStatsString(allocator, js);

    struct Cat { std::string name; double dev = 0.0, host = 0.0; int n = 0; };
    std::vector<Cat> cats;
    std::vector<const VAlloc*> dev;
    for (const VAlloc& a : all) {
        const bool dl = a.mem_type < mp->memoryTypeCount &&
                        (mp->memoryTypes[a.mem_type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        const char* k = vram_kind(a);
        auto it = std::find_if(cats.begin(), cats.end(), [&](const Cat& c) { return c.name == k; });
        if (it == cats.end()) { cats.push_back({k}); it = cats.end() - 1; }
        (dl ? it->dev : it->host) += double(a.size);
        ++it->n;
        if (dl) dev.push_back(&a);
    }
    std::sort(cats.begin(), cats.end(), [](const Cat& a, const Cat& b) { return a.dev > b.dev; });
    for (const Cat& c : cats)
        log::infof("[vram-report]   %-42s %7.1f MB video  %7.1f MB host-visible system  (%d allocations)",
                   c.name.c_str(), c.dev / MB, c.host / MB, c.n);
    std::sort(dev.begin(), dev.end(), [](const VAlloc* a, const VAlloc* b) { return a->size > b->size; });
    static const int top_n = [] { const char* e = std::getenv("VIBE_LOG_VRAM_TOP"); return e ? std::max(1, std::atoi(e)) : 40; }();
    for (int i = 0; i < int(dev.size()) && i < top_n; ++i)
        log::infof("[vram-report]   #%-2d %7.1f MB  %-14s usage 0x%06llx  %-34s %s", i + 1, double(dev[size_t(i)]->size) / MB,
                   dev[size_t(i)]->type.c_str(), static_cast<unsigned long long>(dev[size_t(i)]->usage), vram_kind(*dev[size_t(i)]),
                   dev[size_t(i)]->name.empty() ? "(no name)" : dev[size_t(i)]->name.c_str());

#ifdef _WIN32
    // The address space: private committed (heaps, our arrays, the drivers' own), mapped files
    // (and mapped GPU memory), loaded modules.
    double priv = 0.0, mapped = 0.0, image = 0.0;
    MEMORY_BASIC_INFORMATION mbi{};
    for (const char* a = nullptr; VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi);
         a = static_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize) {
        if (mbi.State != MEM_COMMIT) continue;
        if (mbi.Type == MEM_PRIVATE) priv += double(mbi.RegionSize);
        else if (mbi.Type == MEM_MAPPED) mapped += double(mbi.RegionSize);
        else if (mbi.Type == MEM_IMAGE) image += double(mbi.RegionSize);
    }
    double ws = 0.0, pv = 0.0;
    process_memory_mb(ws, pv);
    log::infof("[ram-report] %s: working set %.0f MB, private committed %.0f MB; address space committed: private %.0f MB, mapped %.0f MB, modules %.0f MB",
               where, ws, pv, priv / MB, mapped / MB, image / MB);
    // The heaps (new / malloc of the game and of the libraries) against the rest of the private
    // memory (the GPU driver's own, thread stacks, VirtualAlloc'd blocks).
    {
        HANDLE heaps[64];
        const DWORD nh = GetProcessHeaps(64, heaps);
        double committed = 0.0, allocated = 0.0;
        for (DWORD i = 0; i < nh && i < 64; ++i) {
            HEAP_SUMMARY hs{};
            hs.cb = sizeof(hs);
            if (HeapSummary(heaps[i], 0, &hs)) { committed += double(hs.cbCommitted); allocated += double(hs.cbAllocated); }
        }
        log::infof("[ram-report]   heaps: %lu, %.0f MB committed, %.0f MB in blocks in use; private memory outside the heaps %.0f MB",
                   static_cast<unsigned long>(nh), committed / MB, allocated / MB, (priv - committed) / MB);
    }
    // The largest private regions by allocation (a driver's or a library's big blocks show here).
    {
        struct Reg { const void* base; double commit; DWORD protect; };
        std::vector<Reg> regs;
        for (const char* a = nullptr; VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi);
             a = static_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize) {
            if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) continue;
            if (!regs.empty() && regs.back().base == mbi.AllocationBase) regs.back().commit += double(mbi.RegionSize);
            else regs.push_back({ mbi.AllocationBase, double(mbi.RegionSize), mbi.Protect });
        }
        std::sort(regs.begin(), regs.end(), [](const Reg& x, const Reg& y) { return x.commit > y.commit; });
        std::string line;
        for (size_t i = 0; i < regs.size() && i < 12; ++i) {
            char b[48];
            std::snprintf(b, sizeof(b), "%s%.0f", i ? ", " : "", regs[i].commit / MB);
            line += b;
        }
        log::infof("[ram-report]   largest private allocations (MB): %s (%zu allocations)", line.c_str(), regs.size());
        // each: where, how it is protected (0x204 / 0x404: write-combined or uncached - memory the GPU
        // driver maps), and how much of it is in RAM now (pages sampled)
        double wc_total = 0.0;
        for (const Reg& r : regs) if (r.protect & (PAGE_WRITECOMBINE | PAGE_NOCACHE)) wc_total += r.commit;
        log::infof("[ram-report]   write-combined / uncached private memory (GPU-mapped): %.0f MB", wc_total / MB);
        for (size_t i = 0; i < regs.size() && i < 10; ++i) {
            const size_t pages = size_t(regs[i].commit / 4096.0), step = (std::max)(size_t(1), pages / 256);
            size_t in = 0, n = 0;
            for (size_t pg = 0; pg < pages; pg += step, ++n) {
                PSAPI_WORKING_SET_EX_INFORMATION wi{};
                wi.VirtualAddress = const_cast<char*>(static_cast<const char*>(regs[i].base)) + pg * 4096;
                if (QueryWorkingSetEx(GetCurrentProcess(), &wi, sizeof(wi)) && wi.VirtualAttributes.Valid) ++in;
            }
            log::infof("[ram-report]     %7.0f MB at %p protect 0x%03lx, %3.0f %% in RAM", regs[i].commit / MB, regs[i].base,
                       static_cast<unsigned long>(regs[i].protect), n ? 100.0 * double(in) / double(n) : 0.0);
        }
    }
#endif
}

}  // namespace vibe

namespace vibe {
// The two largest private read-write (not GPU-mapped) allocations now, MB - VIBE_LOG_MEM's start-up
// lines show in which step a big block appears.
void largest_private_rw_mb(double& first, double& second) {
    first = second = 0.0;
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION mbi{};
    const void* cur = nullptr;
    double acc = 0.0;
    bool rw = false;
    auto close = [&]() {
        if (!rw) return;
        if (acc > first) { second = first; first = acc; }
        else if (acc > second) second = acc;
    };
    for (const char* a = nullptr; VirtualQuery(a, &mbi, sizeof(mbi)) == sizeof(mbi);
         a = static_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize) {
        if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) continue;
        if (mbi.AllocationBase != cur) {
            close();
            cur = mbi.AllocationBase; acc = 0.0;
            rw = (mbi.Protect & (PAGE_WRITECOMBINE | PAGE_NOCACHE)) == 0;
        }
        acc += double(mbi.RegionSize);
    }
    close();
    first /= 1048576.0; second /= 1048576.0;
#endif
}
}  // namespace vibe

namespace vibe {
// VIBE_TEST_GPU_MAP=<frame>: the fault dump's lookup tried on two addresses the map must know - the
// middle of the largest live buffer that has an address, and the newest destroyed one's.
void gpu_map_selftest() {
    uint64_t live = 0, dead = 0, best = 0;
    {
        std::lock_guard<std::mutex> lk(g_gm_mx);
        for (const auto& e : g_gm_buf)
            if (e.second.addr && e.second.size > best) { best = e.second.size; live = e.second.addr + e.second.size / 2; }
        for (size_t k = 0; k < g_gm_freed.size() && !dead; ++k) {
            const GmRes& r = g_gm_freed[(g_gm_freed_at + g_gm_freed.size() - 1 - k) % g_gm_freed.size()];
            if (r.base) dead = r.base + r.off;
        }
        size_t known = 0;
        for (const auto& e : g_gm_mem) known += e.second.base ? 1 : 0;
        log::infof("[gpu-map] %zu buffers, %zu images, %zu memory blocks (%zu with a known address), %zu destroyed kept",
                   g_gm_buf.size(), g_gm_img.size(), g_gm_mem.size(), known, g_gm_freed.size());
    }
    if (live) gpu_map_explain(live, 0x1000);
    if (dead) gpu_map_explain(dead, 0x1000);
}
}  // namespace vibe
