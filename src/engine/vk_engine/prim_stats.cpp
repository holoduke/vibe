// prim_stats.cpp - see prim_stats.h.
#include "engine/vk_engine/prim_stats.h"

#include "engine/log.h"

#include <cstdlib>
#include <cstdio>
#include <string>

namespace vibe::prims {

namespace {
constexpr uint32_t kSlots = 2, kPerSlot = 96;
const bool kOn = std::getenv("VIBE_LOG_PRIMS") != nullptr;
VkQueryPool g_pool = VK_NULL_HANDLE;
bool g_failed = false;
uint32_t g_slot = 0;
uint32_t g_used[kSlots] = {};
int8_t g_kind[kSlots][kPerSlot] = {};
int g_active = -1;                          // the query running now (index in the slot), -1 none
double g_sum[kKinds] = {};                  // since the last line
uint32_t g_frames = 0;
const char* kName[kKinds] = { "terrain_patches", "sun_map", "prepass", "c_terrain_mesh", "c_grass_scatter", "c_brushes",
                              "c_mesh_parts", "c_veg", "c_rock_clusters", "c_chars", "prepass_veg", "c_grass_gpu", "c_plants", "c_viewmodel" };
}  // namespace

bool on() { return kOn && g_pool != VK_NULL_HANDLE; }

void frame_begin(VkDevice dev, VkCommandBuffer cmd, uint32_t slot) {
    if (!kOn || g_failed) return;
    if (!g_pool) {
        VkQueryPoolCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        ci.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
        ci.queryCount = kSlots * kPerSlot;
        ci.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT;
        if (vkCreateQueryPool(dev, &ci, nullptr, &g_pool) != VK_SUCCESS) { g_failed = true; g_pool = VK_NULL_HANDLE; log::warnf("[prims] no pipeline-statistics queries"); return; }
    }
    g_slot = slot % kSlots;
    g_used[g_slot] = 0;
    g_active = -1;
    vkCmdResetQueryPool(cmd, g_pool, g_slot * kPerSlot, kPerSlot);
}

void prim_switch(VkCommandBuffer cmd, Kind k) {
    if (!on()) return;
    prim_stop(cmd);
    if (g_used[g_slot] >= kPerSlot) return;
    const uint32_t i = g_used[g_slot]++;
    g_kind[g_slot][i] = int8_t(k);
    vkCmdBeginQuery(cmd, g_pool, g_slot * kPerSlot + i, 0);
    g_active = int(i);
}

void prim_stop(VkCommandBuffer cmd) {
    if (!on() || g_active < 0) return;
    vkCmdEndQuery(cmd, g_pool, g_slot * kPerSlot + uint32_t(g_active));
    g_active = -1;
}

int active_kind() { return on() && g_active >= 0 ? int(g_kind[g_slot][g_active]) : -1; }

void read(VkDevice dev, uint32_t slot) {
    if (!on()) return;
    slot %= kSlots;
    const uint32_t n = g_used[slot];
    if (n == 0) return;
    uint64_t v[kPerSlot] = {};
    if (vkGetQueryPoolResults(dev, g_pool, slot * kPerSlot, n, sizeof(v), v, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    for (uint32_t i = 0; i < n; ++i) g_sum[g_kind[slot][i]] += double(v[i]);
    g_used[slot] = 0;
    ++g_frames;
}

void log_line() {
    if (!on() || g_frames == 0) return;
    std::string s = "[prims] triangles a frame:";
    double camera = 0.0;
    char buf[64];
    for (int k = 0; k < kKinds; ++k) {
        const double t = g_sum[k] / g_frames;
        if (k >= kTerrainMesh && k != kPrepassVeg) camera += t;
        std::snprintf(buf, sizeof(buf), " %s=%.0fk", kName[k], t / 1000.0);
        s += buf;
        g_sum[k] = 0.0;
    }
    std::snprintf(buf, sizeof(buf), " | colour pass %.0fk (%u frames)", camera / 1000.0, g_frames);
    s += buf;
    g_frames = 0;
    log::info(s.c_str());
}

void destroy(VkDevice dev) {
    if (g_pool) vkDestroyQueryPool(dev, g_pool, nullptr);
    g_pool = VK_NULL_HANDLE;
}

}  // namespace vibe::prims
