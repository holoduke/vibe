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

}  // namespace

// With VIBE_LOG_VRAM: the allocator's image creation goes through a wrapper that remembers each
// image's size, format and use (setup.cpp passes these to vmaCreateAllocator).
void vram_track_functions(VmaVulkanFunctions& f) {
    if (!std::getenv("VIBE_LOG_VRAM")) return;
    f.vkCreateImage = &track_create_image;
    f.vkDestroyImage = &track_destroy_image;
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
