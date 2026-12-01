// Many lights (2026-11-30; docs/ARCHITECTURE.md "Many lights"): every local light near the
// player - the scene block's lamp slots (lanterns, rooms, candles, the control house, the
// rocket's flame), the street lamps and rooms beyond them, the glow lights (gun flashes, laser
// bolts, tracers, the aircraft's flames), the cars' head and tail lights, the launch site's
// floodlights and red obstruction lights - in one storage buffer with a grid of cell lists
// (layout: state/lights.h, shaders/light_list.glsl). The shaders pick per pixel the strongest
// few exactly and ONE of the rest by weight (weighted reservoir sampling), one shadow ray each:
// the cost does not grow with the number of lights.
//
// VIBE_OLD_LIGHTS=1: off (the old loop over the 24 slots). VIBE_LOG_LIGHTS=1: the list's size,
// refs, the fullest cell and the build time every 2 s. VIBE_LIGHTS_EXACT=n: lights shaded
// exactly per pixel before the picked one (default: the shader's - 1 with Ray Reconstruction,
// 2 without). VIBE_LIGHTS_NO_CARS=1 / VIBE_LIGHTS_NO_PAD=1: leave those sources out.

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/globe.h"
#include "engine/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

namespace vibe {

namespace {

VkBuffer      g_buf = VK_NULL_HANDLE;
VmaAllocation g_alloc = nullptr;
VlRegion*     g_map = nullptr;          // kFrameOverlap regions
std::vector<LightIn>   g_in;            // this frame's lights from light_list_add
std::vector<glm::vec4> g_extra;         // lamps beyond the scene block's 24 slots (position, intensity)
std::vector<uint8_t>   g_extra_white;   // ... which of them are ceiling lamps of rooms
uint32_t               g_white_slots = 0u;

bool env_on(const char* n) { const char* e = std::getenv(n); return e && *e && e[0] != '0'; }

// A lamp of the old kind (position, intensity; < 0 a candle) as a light: a lantern's warm glass
// (a room's ceiling panel: neutral white) out to 34 m with (1 - d / r)^5, a candle's 3.2 m with ^2.
LightIn lamp_light(const glm::vec4& a, bool white, int slot) {
    LightIn L;
    const bool candle = a.w < 0.0f;
    const float li = std::abs(a.w);
    L.pos = glm::vec3(a);
    L.reach = candle ? 3.2f : 34.0f;
    L.falloff = candle ? 2.0f : 5.0f;
    L.size = candle ? 0.025f : 0.17f;
    L.col = (white ? glm::vec3(1.0f, 0.90f, 0.76f) : glm::vec3(1.0f, 0.62f, 0.28f)) * li;
    L.slot = slot;
    L.flags = kVlShadow;
    return L;
}

// The most a light can give anywhere in a cell (its strength at the cell's nearest point; the
// cell's list keeps the strongest kVlCellCap).
float falloff_at(const VlLight& l, float d) {
    const float r = l.pos_reach.w;
    if (d >= r) return 0.0f;
    const float k = l.info.x;
    if (k > 0.0f) return std::pow(1.0f - d / r, k);
    const float q = d / r, w = 1.0f - q * q * q * q;
    return w * w / (1.0f + (d / -k) * (d / -k));
}

} // namespace

void light_list_add(const LightIn& l) { g_in.push_back(l); }
bool light_list_old() { static const bool o = env_on("VIBE_OLD_LIGHTS"); return o; }

VkBuffer light_list_buffer(VmaAllocator a) {
    if (!g_buf && a) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = sizeof(VlRegion) * kFrameOverlap;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(a, &bci, &aci, &g_buf, &g_alloc, &info) == VK_SUCCESS) {
            g_map = static_cast<VlRegion*>(info.pMappedData);
            std::memset(g_map, 0, size_t(bci.size));
        } else {
            g_buf = VK_NULL_HANDLE;
            log::info("[lights] light list buffer: allocation failed");
        }
    }
    return g_buf;
}

void light_list_destroy(VmaAllocator a) {
    if (g_buf) vmaDestroyBuffer(a, g_buf, g_alloc);
    g_buf = VK_NULL_HANDLE; g_alloc = nullptr; g_map = nullptr;
}

// The lighting ports' names for the same list (internal.h; descriptors.cpp, deferred_lighting.cpp).
void light_port_extra_lamps(const glm::vec4* lamps, size_t n) { g_extra.assign(lamps, lamps + n); g_extra_white.assign(n, 0); }
void light_port_add_lamps(const glm::vec4* lamps, size_t n, bool white) {
    g_extra_white.resize(g_extra.size(), 0);
    g_extra.insert(g_extra.end(), lamps, lamps + n);
    g_extra_white.insert(g_extra_white.end(), n, white ? 1 : 0);
}
void light_port_white_slots(uint32_t mask) { g_white_slots = mask; }
bool light_port_pick_on(bool setting) {
    if (light_list_old()) return false;
    const char* v = std::getenv("VIBE_LP_LAMP_PICK");
    if (!v || !*v) return setting;
    return v[0] != '0';
}
VkBuffer light_port_lamp_buffer(VmaAllocator a) { return light_list_buffer(a); }

// The cars' lights and the launch site's (sources that have no slot in the scene block).
void VulkanEngine::light_list_gather(const SceneUBO& d, glm::vec3 eye) {
    const float night = env_ && env_->night >= 0.0f ? env_->night
                                                    : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
    if (night <= 0.01f) return;
    static const bool no_cars = env_on("VIBE_LIGHTS_NO_CARS"), no_pad = env_on("VIBE_LIGHTS_NO_PAD");
    if (!no_cars && globe::current().home) {
        // (the car whose beam is in the flashlight slot - descriptors.cpp jeep_headlights - is lit
        //  there, with its full pattern: not twice)
        const bool beam_in_slot = d.flash_pos.w > 0.0f && d.flash_col.w > 1.5f;
        auto car = [&](const JeepState* c) {
            if (!c || !c->posed) return;
            const glm::mat4& B = c->st.body;
            if (glm::distance(glm::vec3(B[3]), eye) > 700.0f) return;
            const glm::vec3 f = -glm::normalize(glm::vec3(B[2])), up = glm::normalize(glm::vec3(B[1]));
            if (c->lights_on) {
                const glm::vec3 p = glm::vec3(B * glm::vec4(0.5f * (c->head[0] + c->head[1]), 1.0f)) + f * 0.12f;
                if (!(beam_in_slot && glm::distance(p, glm::vec3(d.flash_pos)) < 0.6f)) {
                    // A dipped beam (as scene_ubo.glsl car_beam_pattern, simpler): 40 degrees round
                    // the axis, full within 14, nothing above the axis; the flashlight slot's law
                    // 1 / (1 + 0.0025 d^2) (d0 = 20 m), cut at 64 m.
                    LightIn L;
                    L.pos = p; L.reach = 64.0f; L.col = glm::vec3(1.0f, 0.96f, 0.88f) * (52.0f * night);
                    L.size = 0.12f; L.dir = glm::normalize(f - up * 0.030f);
                    L.cos_outer = std::cos(glm::radians(40.0f)); L.cos_inner = std::cos(glm::radians(14.0f));
                    L.falloff = -20.0f; L.flags = kVlShadow | kVlDipped;
                    light_list_add(L);
                }
            }
            if (c->lights_on || c->braking()) {
                LightIn L;
                L.pos = glm::vec3(B * glm::vec4(0.5f * (c->tail[0] + c->tail[1]), 1.0f)) - f * 0.08f;
                L.reach = 6.0f; L.falloff = 2.0f; L.size = 0.10f;
                L.col = glm::vec3(1.0f, 0.05f, 0.02f) * ((c->braking() ? 2.4f : 0.8f) * night);
                L.dir = -f; L.cos_outer = -0.3f; L.cos_inner = 0.3f;     // (behind the car, not into its boot)
                light_list_add(L);
            }
        };
        for (const JeepState* c : jeep_all_) car(c);
        for (const NpcCar& nc : npc_cars_)
            if (nc.agent >= 0 && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) car(nc.car);
    }
    // The launch site: floodlights on the masts (spots toward the pad), red obstruction lights.
    if (!no_pad && launch_site_placed_ && globe::current().home && glm::distance(eye, launch_pad_) < 1300.0f) {
        for (const PadLight& P : pad_lights_) {
            LightIn L;
            L.pos = P.pos;
            if (P.kind == 0) {
                L.reach = 64.0f; L.falloff = -14.0f; L.size = 0.4f;
                L.col = glm::vec3(1.0f, 0.93f, 0.78f) * (60.0f * night);
                L.dir = P.dir; L.cos_outer = std::cos(glm::radians(38.0f)); L.cos_inner = std::cos(glm::radians(18.0f));
            } else {
                L.reach = 7.0f; L.falloff = 2.0f; L.size = 0.12f;
                L.col = glm::vec3(1.0f, 0.06f, 0.03f) * ((P.kind == 2 ? 2.0f : 1.2f) * night);
            }
            light_list_add(L);
        }
    }
}

void VulkanEngine::light_list_fill(SceneUBO& d) {
    const bool on = (d.lp_flags.x & 16) != 0;
    const auto t0 = std::chrono::steady_clock::now();
    if (!on || !light_list_buffer(allocator_) || !g_map) {
        d.lp_flags.x &= ~16;
        g_in.clear(); g_extra.clear(); g_extra_white.clear(); g_white_slots = 0u;
        return;
    }
    const glm::vec3 eye = player_.eye_position();
    light_list_gather(d, eye);

    // 1. Every light: the scene block's slots, the lamps beyond them, the glow lights, the rest.
    static std::vector<LightIn> all;
    all.clear();
    const int used = int(d.lamp_info.y + 0.5f);
    for (int k = 0; k < used && k < int(std::size(d.lamp_lights)); ++k)
        if (d.lamp_lights[k].w != 0.0f) all.push_back(lamp_light(d.lamp_lights[k], ((g_white_slots >> k) & 1u) != 0u, k));
    g_extra_white.resize(g_extra.size(), 0);
    for (size_t i = 0; i < g_extra.size(); ++i)
        if (g_extra[i].w != 0.0f) all.push_back(lamp_light(g_extra[i], g_extra_white[i] != 0, -1));
    // (the glow lights: gun flashes, laser bolts, the aircraft's flames - fx_light_col.a 1, with a
    //  shadow ray; tracers without. As the old loops: (1 - d / r)^2, wrapped N.L, no highlight.)
    const int fxn = int(d.ripple_info.w + 0.5f);
    for (int i = 0; i < fxn && i < 8; ++i) {
        LightIn L;
        L.pos = glm::vec3(d.fx_lights[i]); L.reach = std::min(d.fx_lights[i].w, 64.0f);
        L.col = glm::vec3(d.fx_light_col[i]); L.size = 0.15f; L.falloff = 2.0f;
        L.flags = kVlGlow | (d.fx_light_col[i].a > 0.5f ? kVlShadow : 0u);
        all.push_back(L);
    }
    all.insert(all.end(), g_in.begin(), g_in.end());
    g_in.clear(); g_extra.clear(); g_extra_white.clear(); g_white_slots = 0u;

    // 2. Inside the grid, strongest-near first, at most kVlMaxLights.
    VlRegion& R = g_map[frame_number_ % kFrameOverlap];
    const float cs = kVlCell;
    const int G = int(kVlGrid);
    const glm::vec2 corner((std::floor(eye.x / cs) - float(G / 2)) * cs, (std::floor(eye.z / cs) - float(G / 2)) * cs);
    const glm::vec2 gmax = corner + glm::vec2(float(G) * cs);
    static std::vector<std::pair<float, uint32_t>> order;
    order.clear();
    for (uint32_t i = 0; i < all.size(); ++i) {
        const LightIn& L = all[i];
        const float r = std::min(L.reach, 64.0f);
        if (r <= 0.0f || glm::dot(L.col, L.col) <= 1e-8f) continue;
        if (L.pos.x + r < corner.x || L.pos.z + r < corner.y || L.pos.x - r > gmax.x || L.pos.z - r > gmax.y) continue;
        order.push_back({ glm::distance(eye, L.pos), i });
    }
    std::sort(order.begin(), order.end());
    const uint32_t n = uint32_t(std::min<size_t>(order.size(), kVlMaxLights));
    // (built in CPU memory and copied: the region is write-combined memory - reading it back, as
    //  the cell pass below does, cost 2.8 ms for 177 lights)
    static std::vector<VlLight> lit;
    lit.resize(n);
    for (uint32_t k = 0; k < n; ++k) {
        const LightIn& L = all[order[k].second];
        VlLight& o = lit[k];
        o.pos_reach = glm::vec4(L.pos, std::min(L.reach, 64.0f));
        o.col_size = glm::vec4(L.col, L.size);
        o.dir_cos = glm::vec4(L.cos_outer < -1.0f ? glm::vec3(0.0f) : L.dir, L.cos_outer);
        o.info = glm::vec4(L.falloff, float(L.slot), float(L.flags), L.cos_inner);
    }

    // 3. The cells: each light into every cell its reach touches (x / z), then per cell the
    //    strongest at the cell first, cut at kVlCellCap.
    struct Ent { uint32_t cell; float imp; uint32_t light; };
    static std::vector<Ent> ents;
    ents.clear();
    for (uint32_t k = 0; k < n; ++k) {
        const VlLight& l = lit[k];
        const glm::vec2 p(l.pos_reach.x, l.pos_reach.z);
        const float r = l.pos_reach.w;
        const float lum = glm::dot(glm::vec3(l.col_size), glm::vec3(0.2126f, 0.7152f, 0.0722f));
        const int x0 = std::max(0, int(std::floor((p.x - r - corner.x) / cs))), x1 = std::min(G - 1, int(std::floor((p.x + r - corner.x) / cs)));
        const int z0 = std::max(0, int(std::floor((p.y - r - corner.y) / cs))), z1 = std::min(G - 1, int(std::floor((p.y + r - corner.y) / cs)));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                const glm::vec2 lo = corner + glm::vec2(float(x), float(z)) * cs;
                const glm::vec2 q = glm::clamp(p, lo, lo + glm::vec2(cs));
                const float dd = glm::distance(p, q);
                if (dd >= r) continue;
                ents.push_back({ uint32_t(z * G + x), lum * falloff_at(l, dd), k });
            }
    }
    static std::vector<uint32_t> cnt;
    cnt.assign(size_t(G) * size_t(G) + 1, 0u);
    for (const Ent& e : ents) ++cnt[e.cell + 1];
    for (size_t c = 1; c < cnt.size(); ++c) cnt[c] += cnt[c - 1];
    static std::vector<Ent> sorted;
    sorted.resize(ents.size());
    {
        static std::vector<uint32_t> fill;
        fill.assign(cnt.begin(), cnt.end() - 1);
        for (const Ent& e : ents) sorted[fill[e.cell]++] = e;
    }
    static std::vector<glm::uvec2> cells;
    static std::vector<uint32_t> rl;
    cells.assign(size_t(G) * size_t(G), glm::uvec2(0u));
    rl.clear();
    uint32_t refs = 0, fullest = 0, over = 0;
    for (int c = 0; c < G * G; ++c) {
        Ent* b = sorted.data() + cnt[size_t(c)];
        Ent* e = sorted.data() + cnt[size_t(c) + 1];
        uint32_t m = uint32_t(e - b);
        fullest = std::max(fullest, m);
        if (m > 1) std::sort(b, e, [](const Ent& u, const Ent& v) { return u.imp > v.imp; });
        if (m > kVlCellCap) { m = kVlCellCap; ++over; }
        if (refs + m > kVlMaxRefs) m = kVlMaxRefs - refs;
        cells[size_t(c)] = glm::uvec2(refs, m);
        for (uint32_t i = 0; i < m; ++i) rl.push_back(b[i].light);
        refs += m;
    }
    if (n) std::memcpy(R.light, lit.data(), sizeof(VlLight) * n);
    std::memcpy(R.cell, cells.data(), sizeof(glm::uvec2) * cells.size());
    if (refs) std::memcpy(R.ref, rl.data(), sizeof(uint32_t) * refs);
    R.head = glm::vec4(corner.x, corner.y, cs, 0.0f);
    R.head2 = glm::ivec4(int(n), G, int(refs), int(kVlCellCap));
    const VkDeviceSize off = VkDeviceSize(frame_number_ % kFrameOverlap) * sizeof(VlRegion);
    vmaFlushAllocation(allocator_, g_alloc, off, sizeof(VlRegion));

    d.lp_flags.y = int(n);
    d.lp_flags.w = int(frame_number_ % kFrameOverlap);
    static const int exact = [] { const char* e = std::getenv("VIBE_LIGHTS_EXACT"); return e && *e ? std::clamp(std::atoi(e), 0, 3) : -1; }();
    // VIBE_TEST_LAMP_STILL=1 (tests: is a flicker the lamps' soft-shadow jitter?): every lamp's
    // shadow ray aims at the lamp's centre, no random point - lp_params.w + 1000 (light_list.glsl vl_K).
    static const bool lamp_still = env_on("VIBE_TEST_LAMP_STILL");
    d.lp_params.w = float(exact) + (lamp_still ? 1000.0f : 0.0f);

    static const bool lg = env_on("VIBE_LOG_LIGHTS");
    if (lg && frame_number_ % 120 == 0) {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        log::infof("[lights] %u lights in the list (%zu offered), %u cell refs, fullest cell %u (%u over the cap), built in %.3f ms",
                   n, all.size(), refs, fullest, over, ms);
    }
}

} // namespace vibe
