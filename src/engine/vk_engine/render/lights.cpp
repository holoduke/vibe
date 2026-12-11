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
#include "engine/vk_engine/scene_ubo.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/car_traffic.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/residential.h"
#include "game/level.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <map>
#include <tuple>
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
    // IN A HOUSE OF TWO STOREYS A CEILING LAMP DOES NOT SHINE UP THROUGH ITS CEILING (2026-12-03; Shoreside). All
    // round, the lamp of the room BELOW was the strongest light by weight for the lower metre of an upstairs wall
    // (it hangs 70 cm under that floor, nearer than the room's own lamp): it took the one or two places of the
    // lights shaded exactly, its shadow ray found the floor, and the room's own lamp was left to the one pick
    // among sixty with its weight capped - a dark band along the foot of every upstairs wall, sharp on a wardrobe.
    // Here: full up to level, nothing from 14 degrees above it (the ceiling is lit by what comes back from the
    // room). Only inside Shoreside's box - the other buildings' rooms are as they were.
    // VIBE_ROOM_LAMPS_ROUND=1: all round, as before.
    static const bool round_rooms = env_on("VIBE_ROOM_LAMPS_ROUND");
    if (white && !candle && !round_rooms && a.x > resi::kBox[0] && a.x < resi::kBox[2] && a.z > resi::kBox[1] && a.z < resi::kBox[3]) {
        L.dir = glm::vec3(0.0f, -1.0f, 0.0f); L.cos_outer = -0.25f; L.cos_inner = 0.0f;
    }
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

// ---- the light tree (state/lights.h VlNode; light_list.glsl vl_tree_*) ----
std::vector<int> g_static_owner;       // ... and whose each is: -1 home's (home coordinates), else a place package's slot (its model's terms)
std::vector<LightIn> g_static;          // lights of the buildings' models (light_static_from_mesh): at night intensity 1
VkBuffer      g_reuse = VK_NULL_HANDLE; // the neighbour reuse's per-pixel picks (light_reuse_buffer)
VmaAllocation g_reuse_alloc = nullptr;
VkDeviceSize  g_reuse_bytes = 0;
int           g_reuse_w = 0, g_reuse_h = 0;
std::vector<std::pair<VkBuffer, VmaAllocation>> g_reuse_old;     // (outgrown: freed at the end - a frame may still use them)

float luma(glm::vec3 c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }

// 21 bits a coordinate over 80 km (3.8 cm), interleaved: the order the lights are kept in.
uint64_t morton_part(uint32_t v) {
    uint64_t x = v & 0x1FFFFFu;
    x = (x | x << 32) & 0x1F00000000FFFFull;
    x = (x | x << 16) & 0x1F0000FF0000FFull;
    x = (x | x << 8)  & 0x100F00F00F00F00Full;
    x = (x | x << 4)  & 0x10C30C30C30C30C3ull;
    x = (x | x << 2)  & 0x1249249249249249ull;
    return x;
}
uint64_t morton(glm::vec3 p) {
    auto q = [](float v) { return uint32_t(std::clamp((v + 40000.0f) * (2097151.0f / 80000.0f), 0.0f, 2097151.0f)); };
    return morton_part(q(p.x)) | morton_part(q(p.y)) << 1 | morton_part(q(p.z)) << 2;
}

// A subtree's summary (a node's fields before packing).
struct Agg {
    glm::vec3 lo, hi;
    float lum, reach;
    glm::vec3 axis;
    float cosw;                 // < -1: all round
    int count;
};
Agg agg_light(const VlLight& l) {
    Agg a;
    a.lo = a.hi = glm::vec3(l.pos_reach);
    a.lum = luma(glm::vec3(l.col_size));
    a.reach = l.pos_reach.w;
    a.axis = glm::vec3(l.dir_cos);
    a.cosw = l.dir_cos.w < -1.0f ? -2.0f : l.dir_cos.w;
    a.count = 1;
    return a;
}
// Two cones in one (the light-tree papers' union of bounding cones).
void cone_union(const Agg& a0, const Agg& b0, glm::vec3& axis, float& cosw) {
    if (a0.cosw < -1.0f || b0.cosw < -1.0f) { axis = glm::vec3(0.0f); cosw = -2.0f; return; }
    Agg a = a0, b = b0;
    float ta = std::acos(std::clamp(a.cosw, -1.0f, 1.0f)), tb = std::acos(std::clamp(b.cosw, -1.0f, 1.0f));
    if (tb > ta) { std::swap(a, b); std::swap(ta, tb); }
    const float td = std::acos(std::clamp(glm::dot(a.axis, b.axis), -1.0f, 1.0f));
    if (std::min(td + tb, 3.14159265f) <= ta) { axis = a.axis; cosw = a.cosw; return; }
    const float to = 0.5f * (ta + td + tb);
    if (to >= 3.14159265f) { axis = glm::vec3(0.0f); cosw = -2.0f; return; }
    const float tr = to - ta;
    const glm::vec3 c = glm::cross(a.axis, b.axis);
    if (glm::dot(c, c) < 1e-10f) { axis = a.axis; cosw = std::cos(to); return; }
    const glm::vec3 k = glm::normalize(c);
    // (a.axis turned by tr toward b.axis about k: Rodrigues)
    axis = glm::normalize(a.axis * std::cos(tr) + glm::cross(k, a.axis) * std::sin(tr) + k * glm::dot(k, a.axis) * (1.0f - std::cos(tr)));
    cosw = std::cos(to);
}
Agg agg_merge(const Agg& a, const Agg& b) {
    Agg m;
    m.lo = glm::min(a.lo, b.lo); m.hi = glm::max(a.hi, b.hi);
    m.lum = a.lum + b.lum; m.reach = std::max(a.reach, b.reach);
    cone_union(a, b, m.axis, m.cosw);
    m.count = a.count + b.count;
    return m;
}

struct TreeBuild {
    const std::vector<uint64_t>* mc = nullptr;
    const std::vector<VlLight>*  lit = nullptr;
    std::vector<VlNode> nodes;
    std::vector<Agg>    aggs;
    int depth = 0;
    // [lo, hi): returns the child code (>= 0 a node, < 0 the light -(c + 1)) and its summary
    int build(int lo, int hi, int dep, Agg& out) {
        depth = std::max(depth, dep);
        if (hi - lo == 1) { out = agg_light((*lit)[size_t(lo)]); return -(lo + 1); }
        const std::vector<uint64_t>& m = *mc;
        int split;
        const uint64_t a = m[size_t(lo)], b = m[size_t(hi - 1)];
        if (a == b) split = (lo + hi) / 2 - 1;
        else {
            // (the highest bit in which the range's first and last codes differ: Karras' split)
            const int common = std::countl_zero(a ^ b);
            split = lo;
            int step = hi - 1 - lo;
            do {
                step = (step + 1) >> 1;
                const int ns = split + step;
                if (ns < hi - 1 && std::countl_zero(a ^ m[size_t(ns)]) > common) split = ns;
            } while (step > 1);
        }
        const int me = int(nodes.size());
        nodes.emplace_back();
        Agg al, ar;
        const int cl = build(lo, split + 1, dep + 1, al);
        const int cr = build(split + 1, hi, dep + 1, ar);
        out = agg_merge(al, ar);
        VlNode& n = nodes[size_t(me)];
        n.bmin_lum = glm::vec4(out.lo, out.lum);
        n.bmax_reach = glm::vec4(out.hi, out.reach);
        n.cone = glm::vec4(out.axis, out.cosw);
        n.kids = glm::ivec4(cl, cr, out.count, 0);
        return me;
    }
};

// The room shader's hash (interior_window.glsl iw_hash), in single precision as the GPU has it.
float iw_hash(glm::vec2 p) {
    glm::vec3 q = glm::fract(glm::vec3(p.x, p.y, p.x) * glm::vec3(0.1031f, 0.1030f, 0.0973f));
    q += glm::dot(q, glm::vec3(q.y, q.z, q.x) + 33.33f);
    return glm::fract((q.x + q.y) * q.z);
}

} // namespace

// LIGHTS OF THE BUILDINGS' MODELS (2026-12-01): registered once as a model is placed (rocket.cpp).
//   g_t_window (the tower's and the hospital's interior-mapped panes): each room (uv: x half a room
//     a unit... floor(uv) is the room, as interior_window.glsl) is lit at night when iw_hash(room)
//     < 0.52, warm or cool and dimmed by its hash as the shader draws it; the lit rooms are summed
//     into sections of about 14 x 12 m of one face (a few rooms, three floors) - one light sprite
//     each, 1.2 m outside the glass, shining outward (a half-space spot).
//   g_neon_* (signs): one sprite per 4 m of tube, its colour x its glowing area.
//   o_glass (the office's glazing): one sprite per 6 m of glass, the hall's warm light.
void light_static_from_mesh(const game::LevelMesh& m, const std::string& name, glm::vec3 off, int owner) {
    const bool win = name == "g_t_window", neon = name.rfind("g_neon_", 0) == 0, glass = name == "o_glass";
    if (!win && !neon && !glass) return;
    if (m.verts.empty() || m.idx.empty()) return;
    {   // (a model placed again - a return home - is not counted twice)
        static std::vector<std::pair<std::string, glm::ivec3>> seen;
        const std::pair<std::string, glm::ivec3> key{ owner >= 0 ? name + "#" + std::to_string(owner) : name, glm::ivec3(glm::floor((m.verts[0].p + off) * 10.0f)) };
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) return;
        seen.push_back(key);
    }
    struct Acc { glm::vec3 p{ 0.0f }; glm::vec3 n{ 0.0f }; glm::vec3 c{ 0.0f }; float w = 0.0f; };
    std::map<std::tuple<int, int, int>, Acc> rooms;       // (window: per room)
    std::map<std::tuple<int, int, int, int>, Acc> cells;
    auto cell_of = [](glm::vec3 p, float sh, float sv) { return std::make_tuple(int(std::floor(p.x / sh)), int(std::floor(p.y / sv)), int(std::floor(p.z / sh))); };
    auto sector = [](glm::vec3 n) { return int(std::floor((std::atan2(n.z, n.x) + 3.14159265f) / (6.2831853f / 8.0f) + 0.5f)) & 7; };
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        const game::LevelVertex& a = m.verts[m.idx[t]];
        const game::LevelVertex& b = m.verts[m.idx[t + 1]];
        const game::LevelVertex& c = m.verts[m.idx[t + 2]];
        const glm::vec3 cr = glm::cross(b.p - a.p, c.p - a.p);
        const float area = 0.5f * glm::length(cr);
        if (area < 1e-5f) continue;
        const glm::vec3 ctr = (a.p + b.p + c.p) / 3.0f + off;
        const glm::vec3 nn = glm::normalize(a.n + b.n + c.n);
        if (win) {
            const glm::vec2 uv((a.u + b.u + c.u) / 3.0f, (a.v + b.v + c.v) / 3.0f);
            const glm::vec2 id = glm::floor(uv);
            Acc& r = rooms[{ int(id.x), int(id.y), sector(nn) }];      // (by face too: the hospital numbers each face's rooms apart, not always far apart)
            r.p += ctr * area; r.n += nn * area; r.w += area;
        } else {
            const float sh = neon ? 4.0f : 6.0f;
            auto k = cell_of(ctr, sh, sh);
            Acc& r = cells[{ std::get<0>(k), std::get<1>(k), std::get<2>(k), 0 }];
            r.p += ctr * area; r.n += nn * area; r.w += area;
        }
    }
    int added = 0, lit_rooms = 0;
    if (win) {
        // the lit rooms, into sections of one face
        for (const auto& [key, r] : rooms) {
            const glm::vec2 id(float(std::get<0>(key)), float(std::get<1>(key)));
            if (iw_hash(id) >= 0.52f) continue;                                   // (dark tonight)
            ++lit_rooms;
            const float h1 = iw_hash(id + 17.3f), h2 = iw_hash(id + 41.9f);
            const glm::vec3 tone = h1 >= 0.6f ? glm::vec3(0.80f, 0.90f, 1.0f) : glm::vec3(1.0f, 0.86f, 0.66f);
            const float level = 0.35f + 0.65f * h2;
            const glm::vec3 p = r.p / r.w, n = glm::normalize(glm::vec3(r.n.x, 0.0f, r.n.z) + glm::vec3(1e-6f, 0.0f, 0.0f));
            auto k = cell_of(p, 14.0f, 12.0f);
            Acc& s = cells[{ std::get<0>(k), std::get<1>(k), std::get<2>(k), sector(n) }];
            const float w = level * std::min(r.w / 14.0f, 1.2f);       // (a room's glass is some 13 - 16 m^2; part of one on a rounded corner counts in part)
            s.p += p * w; s.n += n * w; s.c += tone * w; s.w += w;
        }
    }
    glm::vec3 glass_mid(0.0f);
    { float tw = 0.0f; for (const auto& [key, s] : cells) { glass_mid += s.p; tw += s.w; } if (tw > 0.0f) glass_mid /= tw; }
    for (const auto& [key, s] : cells) {
        if (s.w <= 0.0f) continue;
        LightIn L;
        const glm::vec3 n = glm::length(s.n) > 1e-4f ? glm::normalize(s.n) : glm::vec3(0.0f, 1.0f, 0.0f);
        L.flags = kVlSprite;
        if (win) {
            // (a lit section's light on the pavement below: a soft warm wash about a fifth of a street
            //  lamp's pool at 8 m - a section of ~6 lit rooms gives ~6 x 1.5 here, x 1 / (1 + (d / 6)^2):
            //  ~1 at 15 m against the lamp's ~4 at 8 m. Tuned 2026-12-01 by one look at the tower's
            //  plaza; 0.25 at d0 4 m was a physical value and nothing showed.)
            L.pos = s.p / s.w + n * 1.2f;
            L.col = s.c * 1.5f;
            L.reach = 40.0f; L.falloff = -6.0f; L.size = 2.0f;
            L.dir = n; L.cos_outer = -0.15f; L.cos_inner = 0.35f;
        } else if (neon) {
            L.pos = s.p / s.w + n * 0.3f;
            // (x 8 until 2026-12-02: the line of white tube round the station's canopy - 28 sprites - bleached
            //  the forecourt, the pumps and the columns to plain white at night and filled the air with glow.
            //  A sign colours what is near it; it is the lamps that light the place. VIBE_NEON_LIGHT=<x>.)
            static const float kNeon = std::getenv("VIBE_NEON_LIGHT") ? float(std::atof(std::getenv("VIBE_NEON_LIGHT"))) : 0.22f;      // (at 1 the diner's red tube still turned its whole room red at night)
            L.col = m.emissive * (s.w * kNeon);
            L.reach = 20.0f; L.falloff = -2.0f; L.size = 0.4f;
        } else {
            // (the hall's light through its glass: 0.15 an m^2, warm)
            // It shines OUTWARD only (a half-space spot 1.2 m outside the glass, as the windows above):
            // as a light all round, unshadowed, it lit the hall itself - at night the office was
            // bleached white (2026-12-01). Outward: away from the middle of all the glass, where that
            // tells (a pane more than 1 m from it along its normal), else the pane's own normal.
            glm::vec3 o(n.x, 0.0f, n.z);
            o = glm::length(o) > 1e-3f ? glm::normalize(o) : n;
            const float side = glm::dot(s.p / s.w - glass_mid, o);
            if (side < -1.0f) o = -o;
            L.pos = s.p / s.w + o * 1.2f;
            L.col = glm::vec3(1.0f, 0.88f, 0.72f) * (s.w * 0.15f);
            L.reach = 24.0f; L.falloff = -4.0f; L.size = 1.5f;
            L.dir = o; L.cos_outer = -0.15f; L.cos_inner = 0.35f;
        }
        if (luma(L.col) < 1e-4f) continue;
        g_static_owner.resize(g_static.size(), -1); g_static_owner.push_back(owner);
        g_static.push_back(L);
        ++added;
    }
    log::infof("[lights] %s: %d light sprite(s)%s", name.c_str(), added,
               win ? (std::string(" from ") + std::to_string(lit_rooms) + " lit rooms of " + std::to_string(rooms.size())).c_str() : "");
}

VkBuffer light_reuse_buffer(VmaAllocator a, VkExtent2D render) {
    if (!a || render.width == 0 || render.height == 0) return g_reuse;
    const int w = int(render.width + 1) / 2, h = int(render.height + 1) / 2;
    const VkDeviceSize need = VkDeviceSize(w) * VkDeviceSize(h) * 16u * 3u;      // uvec4 a half-pixel, three frames
    if (!g_reuse || need > g_reuse_bytes) {
        if (g_reuse) g_reuse_old.push_back({ g_reuse, g_reuse_alloc });
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = need;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateBuffer(a, &bci, &aci, &g_reuse, &g_reuse_alloc, nullptr) != VK_SUCCESS) {
            g_reuse = VK_NULL_HANDLE; g_reuse_alloc = nullptr; g_reuse_bytes = 0;
            log::info("[lights] neighbour reuse buffer: allocation failed");
            return VK_NULL_HANDLE;
        }
        g_reuse_bytes = need;
        log::infof("[lights] neighbour reuse buffer %d x %d (%.1f MB)", w, h, double(need) / 1048576.0);
    }
    g_reuse_w = w; g_reuse_h = h;
    return g_reuse;
}

void light_reuse_destroy(VmaAllocator a) {
    if (g_reuse) vmaDestroyBuffer(a, g_reuse, g_reuse_alloc);
    for (auto& [b, al] : g_reuse_old) vmaDestroyBuffer(a, b, al);
    g_reuse_old.clear();
    g_reuse = VK_NULL_HANDLE; g_reuse_alloc = nullptr; g_reuse_bytes = 0; g_reuse_w = g_reuse_h = 0;
}

void light_list_add(const LightIn& l) { g_in.push_back(l); }
void light_list_add_room_spot(glm::vec3 pos, float power, glm::vec3 dir, float cos_inner, float cos_outer) {
    if (power <= 0.0f) return;
    LightIn L = lamp_light(glm::vec4(pos, power), true, -1);
    L.dir = dir; L.cos_outer = cos_outer; L.cos_inner = std::max(cos_inner, cos_outer + 1e-3f);
    // A SPOT'S REACH (2026-12-10, mallnight round 2): 12 m, not the room lamp's 34. The light tree is a range query by
    // reach (light_list.glsl): at 34 m every pixel of the shopping centre's concourse met all of its 72 spots - +0.8 to
    // 1.0 ms. A spot lights what it is aimed at a few metres off; the law is the windowed inverse square from 8 m
    // (falloff < 0: 1 / (1 + (d / 8)^2) x (1 - (d / 12)^4)^2) - at a ceiling's 7 m about what (1 - d / 34)^5 gave.
    L.reach = kRoomSpotReach; L.falloff = -8.0f; L.size = 0.08f;
    g_in.push_back(L);
}
bool light_list_old() { static const bool o = env_on("VIBE_OLD_LIGHTS"); return o; }
bool light_tree_on() { static const bool t = !env_on("VIBE_NO_LIGHT_TREE"); return t && !light_list_old(); }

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
    light_reuse_destroy(a);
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
    // (2026-12-11: these two had slid inside the reversing lamps' block of the cars below - a talk's key and fill and the
    //  beach bar's lamps were added only while some car backed. A talk's lights and a story scene's fill are lit by day too)
    { void talk_lights_add(); talk_lights_add(); }      // (a talk: a soft key and fill on the face talked to - people/talk.cpp)
    { void story_lights_add(); story_lights_add(); }    // (a story scene: a soft fill on what the lens looks at - story/story.cpp)
    if (night <= 0.01f) return;
    { void beach_lights_add(glm::vec3 eye, float night); if (globe::current().home) beach_lights_add(eye, night); }      // (the beach bar's own lamps: places/beach.cpp)
    static const bool no_cars = env_on("VIBE_LIGHTS_NO_CARS"), no_pad = env_on("VIBE_LIGHTS_NO_PAD");
    // (with the tree a car's lamps light the road as far as the car is drawn, the launch site's from
    //  across the bay; with the grid, only what the grid holds)
    const bool tree = light_tree_on();
    const float car_far = tree ? 1600.0f : 700.0f, pad_far = tree ? 6000.0f : 1300.0f;
    if (!no_cars && globe::current().home) {
        // (the car whose beam is in the flashlight slot - descriptors.cpp jeep_headlights - is lit
        //  there, with its full pattern: not twice)
        const bool beam_in_slot = d.flash_pos.w > 0.0f && d.flash_col.w > 1.5f;
        auto car = [&](const JeepState* c) {
            if (!c || !c->posed) return;
            const glm::mat4& B = c->st.body;
            if (glm::distance(glm::vec3(B[3]), eye) > car_far) return;
            const glm::vec3 f = -glm::normalize(glm::vec3(B[2])), up = glm::normalize(glm::vec3(B[1]));
            if (c->lights_on) {
                const glm::vec3 p = glm::vec3(B * glm::vec4(0.5f * (c->head[0] + c->head[1]), 1.0f)) + f * 0.12f;
                if (!(beam_in_slot && glm::distance(p, glm::vec3(d.flash_pos)) < 0.6f)) {
                    // A dipped beam (as scene_ubo.glsl car_beam_pattern, simpler): 40 degrees round
                    // the axis, full within 14, nothing above the axis; the flashlight slot's law
                    // 1 / (1 + 0.0025 d^2) (d0 = 20 m), cut at 64 m.
                    LightIn L;
                    // HOW BRIGHT (2026-12-05, "a 10 m pure-white bar along the kerb at night"): 16, the station's
                    // street lamp's power. At 52 (the flashlight slot's strength, set for the road far ahead of
                    // the player's own car, which it grazes) a kerb face square to a car coming round the bend
                    // 30 m off took 52 x 0.28 = 14.5, three and a half times the 4.2 the street lamps put on
                    // the ground under them - the exposure is set to those, so the face was white whatever the
                    // tone mapping did. A real dipped beam puts some 15 lux on a face 30 m ahead, a street
                    // lamp about as much under it: 16 x 0.28 = 4.5. (The player's car is in the slot, not here.)
                    L.pos = p; L.reach = 64.0f; L.col = glm::vec3(1.0f, 0.96f, 0.88f) * (16.0f * night);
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
            if (c->lamp_rev) {      // (2026-12-03: the reverse lamps' white on the ground behind a car that backs)
                LightIn L;
                L.pos = glm::vec3(B * glm::vec4(0.5f * (c->tail[0] + c->tail[1]), 1.0f)) - f * 0.10f;
                L.reach = 9.0f; L.falloff = 2.0f; L.size = 0.10f;
                L.col = glm::vec3(1.0f, 0.97f, 0.88f) * (1.6f * night);
                L.dir = -f; L.cos_outer = -0.2f; L.cos_inner = 0.4f;
                light_list_add(L);
            }
        };
        for (const JeepState* c : jeep_all_) car(c);
        for (const NpcCar& nc : npc_cars_)
            if (nc.agent >= 0 && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) car(nc.car);
        // THE LIGHT BARS' FLASHES (2026-12-10, the police cars' livery): a police car's (an ambulance's) lamp that is lit now
        // (jeep.cpp police_place: in turn, a double flash each) lights the road, the walls and the people round it in its
        // colour - a light of the list, 16 m, no shadow ray (it is up on the roof; at most a few cars flash at once).
        if (cars_x_)
            for (const CarTrafficState::Bar& b : cars_x_->bars) {
                if (b.agent < 0) continue;
                for (int s = 0; s < 2; ++s) {
                    if (!b.lit[s] || glm::distance(b.lamp[s], eye) > car_far) continue;
                    LightIn L;
                    L.pos = b.lamp[s] + glm::vec3(0.0f, 0.10f, 0.0f);
                    L.reach = 16.0f; L.falloff = 2.0f; L.size = 0.10f;
                    L.col = (s == 0 || b.blue ? glm::vec3(0.10f, 0.28f, 1.0f) : glm::vec3(1.0f, 0.06f, 0.05f)) * (6.0f * night);
                    L.flags = 0u;
                    light_list_add(L);
                }
            }
    }
    // The launch site: floodlights on the masts (spots toward the pad), red obstruction lights.
    if (!no_pad && launch_site_placed_ && globe::current().home && glm::distance(eye, launch_pad_) < pad_far) {
        for (const PadLight& P : pad_lights_) {
            LightIn L;
            L.pos = P.pos;
            if (P.kind == 0) {
                L.reach = 64.0f; L.falloff = -14.0f; L.size = 0.4f;
                L.col = glm::vec3(1.0f, 0.93f, 0.78f) * (60.0f * night);
                L.dir = P.dir; L.cos_outer = std::cos(glm::radians(38.0f)); L.cos_inner = std::cos(glm::radians(18.0f));
            } else if (P.kind == 3) {       // a work lamp over a vessel's instruments: a wide cone down the shell
                L.reach = 12.0f; L.falloff = 2.0f; L.size = 0.15f;
                L.col = glm::vec3(1.0f, 0.94f, 0.82f) * (5.0f * night);
                L.dir = P.dir; L.cos_outer = std::cos(glm::radians(66.0f)); L.cos_inner = std::cos(glm::radians(36.0f));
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
    // (the buildings' lit windows and signs, at night: light_static_from_mesh)
    static const bool no_static = env_on("VIBE_LIGHTS_NO_WINDOWS");
    const size_t n_static0 = all.size();
    if (!no_static && light_tree_on()) {      // (sprites: the grid's shaders have no such class)
        const float night = env_ && env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
        // (home's own are home coordinates: in home's chart only. A place package's are in its model's terms: carried by its
        //  frame into whatever chart the engine is in, while the package is within reach - 2026-12-10)
        g_static_owner.resize(g_static.size(), -1);
        const bool home = globe::current().home;
        int fo = -2; glm::mat4 FX(1.0f); bool f_ok = false;
        if (night > 0.01f)
            for (size_t si = 0; si < g_static.size(); ++si) {
                const int o = g_static_owner[si];
                if (o < 0) { if (!home) continue; LightIn L = g_static[si]; L.col *= night; all.push_back(L); continue; }
                if (o != fo) { fo = o; f_ok = pkg_frame(o, FX); }
                if (!f_ok) continue;
                LightIn L = g_static[si];
                L.pos = glm::vec3(FX * glm::vec4(L.pos, 1.0f)); L.dir = glm::mat3(FX) * L.dir; L.col *= night;
                all.push_back(L);
            }
    }
    const size_t n_static = all.size() - n_static0;

    VlRegion& R = g_map[frame_number_ % kFrameOverlap];
    R.head3 = glm::ivec4(0);
    if (light_tree_on()) {
        // THE TREE (2026-12-01): every light, wherever it is - the nearest kVlMaxLights if more -,
        // kept in Morton order along the curve through their positions, and a binary tree over
        // them (Karras' split at the highest differing bit of the codes). The shaders walk it
        // (light_list.glsl vl_tree_*): a range query by reach, far clusters by importance.
        static std::vector<std::pair<float, uint32_t>> ord;
        ord.clear();
        for (uint32_t i = 0; i < all.size(); ++i) {
            const LightIn& L = all[i];
            if (std::min(L.reach, 64.0f) <= 0.0f || glm::dot(L.col, L.col) <= 1e-8f) continue;
            ord.push_back({ glm::distance(eye, L.pos), i });
        }
        if (ord.size() > kVlMaxLights) {
            std::nth_element(ord.begin(), ord.begin() + kVlMaxLights, ord.end());
            ord.resize(kVlMaxLights);
        }
        const uint32_t n = uint32_t(ord.size());
        static std::vector<std::pair<uint64_t, uint32_t>> mk;
        mk.clear();
        for (const auto& o : ord) mk.push_back({ morton(all[o.second].pos), o.second });
        std::sort(mk.begin(), mk.end(), [&](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first < b.first;
            const glm::vec3 &p = all[a.second].pos, &q = all[b.second].pos;      // (same code: by place, then by kind - a fixed order)
            if (p.x != q.x) return p.x < q.x;
            if (p.z != q.z) return p.z < q.z;
            if (p.y != q.y) return p.y < q.y;
            return all[a.second].flags < all[b.second].flags;
        });
        static std::vector<VlLight> lit;
        static std::vector<uint64_t> mc;
        lit.resize(n); mc.resize(n);
        static const bool no_lamp_shadow = env_on("VIBE_TEST_NO_LAMP_SHADOW");      // 1: no light of the list casts a shadow ray (to measure what the lamps' shadow rays cost)
        for (uint32_t k = 0; k < n; ++k) {
            const LightIn& L = all[mk[k].second];
            VlLight& o = lit[k];
            o.pos_reach = glm::vec4(L.pos, std::min(L.reach, 64.0f));
            o.col_size = glm::vec4(L.col, L.size);
            o.dir_cos = glm::vec4(L.cos_outer < -1.0f ? glm::vec3(0.0f) : L.dir, L.cos_outer);
            o.info = glm::vec4(L.falloff, float(L.slot), float(no_lamp_shadow ? (L.flags & ~kVlShadow) : L.flags), L.cos_inner);
            mc[k] = mk[k].first;
        }
        static TreeBuild tb;
        tb.nodes.clear(); tb.depth = 0; tb.mc = &mc; tb.lit = &lit;
        int root = 0;
        if (n > 0) { Agg ra; root = tb.build(0, int(n), 0, ra); }
        if (n) std::memcpy(R.light, lit.data(), sizeof(VlLight) * n);
        if (!tb.nodes.empty()) std::memcpy(R.node, tb.nodes.data(), sizeof(VlNode) * tb.nodes.size());
        R.head = glm::vec4(0.0f);
        R.head2 = glm::ivec4(int(n), 0, 0, 0);                 // (no grid)
        static const bool no_reuse = env_on("VIBE_NO_LIGHT_REUSE");
        const bool reuse = !no_reuse && g_reuse && g_reuse_w > 0;
        R.head3 = glm::ivec4(n > 0 ? std::max<int>(int(tb.nodes.size()), 1) : 0, root, reuse ? g_reuse_w : 0, reuse ? g_reuse_h : 0);
        // the band where a light turns into a sprite as seen from the eye (VIBE_LIGHT_SPRITE_FAR=m: its far edge)
        static const float far_m = [] { const char* e = std::getenv("VIBE_LIGHT_SPRITE_FAR"); return e && *e ? std::max(20.0f, float(std::atof(e))) : 250.0f; }();
        R.head4 = glm::vec4(far_m * 0.6f, far_m, reuse ? 32.0f : 0.0f, 0.0f);
        const VkDeviceSize off = VkDeviceSize(frame_number_ % kFrameOverlap) * sizeof(VlRegion);
        vmaFlushAllocation(allocator_, g_alloc, off, sizeof(VlRegion));
        d.lp_flags.y = int(n);
        d.lp_flags.w = int(frame_number_ % kFrameOverlap);
        static const int exact = [] { const char* e = std::getenv("VIBE_LIGHTS_EXACT"); return e && *e ? std::clamp(std::atoi(e), 0, 3) : -1; }();
        static const bool lamp_still = env_on("VIBE_TEST_LAMP_STILL");
        d.lp_params.w = float(exact) + (lamp_still ? 1000.0f : 0.0f);
        static const bool lg = env_on("VIBE_LOG_LIGHTS");
        if (lg && frame_number_ % 120 == 0) {
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            size_t n_far = 0, spr = 0;
            for (uint32_t k = 0; k < n; ++k) {
                if (glm::distance(glm::vec3(lit[k].pos_reach), eye) > 575.0f) ++n_far;
                if ((uint32_t(lit[k].info.z + 0.5f) & kVlSprite) != 0u) ++spr;
            }
            log::infof("[lights] tree: %u lights (%zu offered, %zu of the buildings' windows / signs, %u sprites, %zu beyond 575 m), %zu nodes, depth %d, reuse %s, built in %.3f ms",
                       n, all.size(), n_static, unsigned(spr), n_far, tb.nodes.size(), tb.depth, reuse ? "on" : "off", ms);
        }
        return;
    }

    // 2. Inside the grid, strongest-near first, at most kVlMaxLights.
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
