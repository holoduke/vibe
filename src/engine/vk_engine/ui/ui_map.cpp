// THE MAP (2026-12-07, the owner: "add a minimap. also an interactive map with M. make that really nice. with
// panning, zooming and POIs."). Its rules - the view, the minimap's reach, what a point of interest is, the colours -
// are game/world_map.h (tests [map]); this file makes the picture, draws both maps and takes the keys.
//
//   THE PICTURE  baked from the world's own data, never drawn by hand: the ground formula's heights (soft relief
//                lit from the north-west, a height tint, sand by the water), the woods' rule, the sea and the river,
//                the level's paved places and the airfield's runway and aprons. Two layers, each on long jobs in the
//                background (jobs::run_long, bands of rows): BASE - the whole map at ~2-3 m a pixel, once at the
//                start and again when the world's data change (a new road, a place moved: world_sig below, looked
//                at every two seconds); DETAIL - 1 m a pixel over ~0.9 km round where one looks (the player for the
//                minimap, the view's middle on the full map), made when one is close in and moved on as one goes.
//   ON TOP       drawn per frame as vectors (crisp at any zoom): every road of engine/highway.h by its class (a
//                casing and a fill), the stream, the points of interest (the level's places by game/world_map.h
//                poi_for_place, the travel spots of assets/world/home.travel, the mini game's circle), the players,
//                the waypoint. Labels are kept apart (worldmap::declutter).
//   THE MINIMAP  bottom left, over the health panel: round, turning with the view (a north mark on its rim), its
//                reach by speed (worldmap::minimap_reach); the waypoint and the mini game on its rim when beyond.
//                Hidden in menus, on the full map, in the rocket's view, away from home's country, and with the
//                setting "Minimap" (Game tab) off.
//   THE FULL MAP M (or the pause menu's MAP): full screen. Mouse: drag to pan, the wheel zooms to the cursor
//                (smooth), right click sets / clears the waypoint, a click on a travel spot travels there (as the
//                pause menu's Location page does: not at an aircraft's controls). Keys: W A S D / arrows pan, Q E or
//                - + zoom, Space to the player, Delete clears the waypoint, M or Esc closes. Controller: left stick
//                pans, right stick or the triggers zoom, A travels to the spot under the cross, X the waypoint,
//                Y to the player, B closes. Alone the world stands still while it is open; with others it goes on.
//
// Cost: the minimap ~0.1 ms of the frame's CPU (a 64-sided textured disc, the roads near the player); the full
// map ~0.3 ms (the roads thinned to a point every 2 px). The bakes: see the [map] lines in the log.
// Hooks: VIBE_TEST_MAP=<metres a pixel>[,x,z] opens the full map at frame 5 (there; the player's place without x, z);
// VIBE_LOG_MAP=1 logs the bakes and the gathering.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/ui/hud_style.h"

#include "engine/airfield.h"
#include "engine/cpu_prof.h"
#include "engine/globe.h"
#include "engine/highway.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/terrain.h"
#include "engine/texture.h"
#include "engine/water_course.h"
#include "engine/window.h"
#include "engine/world_places.h"
#include "game/travel_spots.h"
#include "game/world_map.h"

#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace vibe {

const std::vector<game::travel::Resolved>& pause_spots();                          // ui_pause.cpp
bool minigame_circle(glm::vec2& xz, std::string& name, bool& open_now);           // places/race_game.cpp

namespace {

namespace wm = game::worldmap;

bool log_on() { static const bool on = std::getenv("VIBE_LOG_MAP") != nullptr; return on; }      // VIBE_LOG_MAP=1: the map's bakes (how long, how large) and what it gathered from the world

// ---- the world's data, gathered on the main thread ----------------------------------------------------------
struct MapRoad { std::vector<glm::vec2> p; glm::vec4 box{0.0f}; wm::RoadClass cls = wm::RoadClass::Highway; float width_m = 11.0f; };
struct PoiPt { wm::Poi kind = wm::Poi::Travel; std::string name, note; glm::vec2 xz{0.0f}; int rank = 3; int spot = -1; };
struct Area { bool disc = false; glm::vec4 a{0.0f}; int kind = 0; };          // kind 0 paving, 1 sand, 2 runway

// ---- a baked layer ------------------------------------------------------------------------------------------
struct Bake {
    std::vector<uint8_t> px;          // RGBA8
    std::atomic<int> left{0};          // bands still to do
    int w = 0, h = 0;
    glm::vec4 b{0.0f};
    std::chrono::steady_clock::time_point t0;
};
struct Layer {
    const char* name = "";
    glm::vec4 b{0.0f};                 // the picture's bounds (min x, min z, max x, max z)
    int w = 0, h = 0;
    std::vector<uint8_t> px;           // the finished picture (kept: an HDR switch uploads it again)
    Texture2D tex{};
    uint64_t id = 0;                   // ImTextureID
    bool hdr = false;                  // uploaded PQ-coded
    // the next picture on its way to the card (not waited for - 2026-12-08): shown once the GPU has written it
    Texture2D next_tex{};
    std::shared_ptr<std::atomic<bool>> next_done;
    bool next_hdr = false;
    std::shared_ptr<Bake> job;
    jobs::Group grp;
    bool ready() const { return id != 0; }
    bool busy() const { return job != nullptr || next_done != nullptr; }
};

struct MapState {
    // full map
    bool open = false;
    float fade = 0.0f;
    wm::View view;
    float want_mpp = 4.0f;
    ImVec2 anchor{0.0f, 0.0f};         // the zoom's point (relative to the screen's middle)
    bool view_set = false;
    bool dragging = false, pressed = false;
    ImVec2 press_at{0.0f, 0.0f};
    float open_t = 0.0f;
    // the pictures
    Layer overview, base, detail;      // (overview: the whole world, coarse - 2026-12-08)
    struct Retired { int frames; Texture2D tex; uint64_t id; };
    std::vector<Retired> retired;      // (pictures replaced: freed once the frames that may draw them are done)
    VkSampler sampler = VK_NULL_HANDLE;
    glm::vec2 detail_focus{1e9f};
    // the world's data
    uint64_t world_sig = 0;
    float sig_t = 1e9f;
    glm::vec4 bounds{-1000.0f, -1000.0f, 1000.0f, 1000.0f};      // the content and 700 m round it: the base picture
    glm::vec4 world{-13000.0f, -13000.0f, 13000.0f, 13000.0f};    // the world the full map shows and is clamped to: the overview picture
    std::vector<MapRoad> roads;
    std::vector<PoiPt> pois;
    std::vector<Area> areas;
    std::vector<std::vector<glm::vec2>> stream;      // the streams, a line each (assets/world/home.streams)
    std::vector<float> stream_w;
    // the waypoint
    bool wp_on = false;
    glm::vec2 wp{0.0f};
    // the minimap
    float reach = 110.0f;
    glm::vec3 last_eye{0.0f};
    bool have_eye = false;
    float speed = 0.0f;
    bool prev_map_key = false;
};
MapState g_map;

ImU32 col_a(ImU32 c, float a) {
    const int al = int(float((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.0f, 1.0f) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | (ImU32(al) << IM_COL32_A_SHIFT);
}

// The world's signature: what the map is made from. A new road, a place moved or added, a spot more: it changes.
uint64_t world_signature(float sea) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    auto mixf = [&](float f) { uint32_t u; std::memcpy(&u, &f, 4); mix(u); };
    mixf(sea);
    const int n = highway::ready() ? int(highway::line_count()) : -1;
    mix(uint64_t(n + 7));
    int loop = -1, access = -1;
    highway::track_lines(loop, access);
    mix(uint64_t(loop + 3)); mix(uint64_t(access + 3));
    if (n > 0) for (int li = 0; li < std::max({ n, loop + 1, access + 1, highway::track_pit_line() + 1 }); ++li) {
        const auto& P = highway::line_points(li);
        mix(P.size());
        if (!P.empty()) { mixf(P.front().x); mixf(P.back().z); }
    }
    for (const places::Place& p : places::home().all()) { mix(p.id.size()); mixf(p.a.x); mixf(p.a.y); mixf(p.a.z); mixf(p.a.w); }
    mix(pause_spots().size());
    return h;
}

void gather(MapState& M, float sea) {
    M.roads.clear(); M.pois.clear(); M.areas.clear(); M.stream.clear(); M.stream_w.clear();
    std::vector<glm::vec2> extent;
    // roads: every line of the table, the race track's after them
    if (highway::ready()) {
        int loop = -1, access = -1;
        highway::track_lines(loop, access);
        const int n = highway::line_count();
        const int all = std::max({ n, loop + 1, access + 1, highway::track_pit_line() + 1 });      // (and the pit lane)
        for (int li = 0; li < all; ++li) {
            const auto& P = highway::line_points(li);
            if (P.size() < 2) continue;
            MapRoad r;
            const float k = highway::line_width(li);
            r.cls = wm::road_class(k, highway::line_is_ramp(li), li == loop || li == access || li == highway::track_pit_line());
            r.width_m = 2.0f * highway::kPaved * k;
            r.p.reserve(P.size());
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (const glm::vec3& q : P) { const glm::vec2 v(q.x, q.z); r.p.push_back(v); lo = glm::min(lo, v); hi = glm::max(hi, v); }
            r.box = glm::vec4(lo, hi);
            extent.push_back(lo); extent.push_back(hi);
            M.roads.push_back(std::move(r));
        }
        // highways drawn last (on top at a junction)
        std::stable_sort(M.roads.begin(), M.roads.end(), [](const MapRoad& a, const MapRoad& b) { return int(a.cls) > int(b.cls); });
    }
    // the level's places: points of interest, paved ground, sand
    for (const places::Place& p : places::home().all()) {
        if (p.id == "home_tile") continue;
        glm::vec2 c(0.0f);
        if (p.shape == places::Shape::Rect) c = glm::vec2(0.5f * (p.a.x + p.a.z), 0.5f * (p.a.y + p.a.w));
        else if (p.shape == places::Shape::Disc) c = glm::vec2(p.a.x, p.a.y);
        else if (!p.has_at) continue;
        if (p.has_at) c = glm::vec2(p.at.x, p.at.z);
        extent.push_back(c);
        wm::PoiInfo info;
        if (wm::poi_for_place(p.id, info)) { PoiPt q; q.kind = info.kind; q.name = info.name; q.xz = c; q.rank = info.rank; M.pois.push_back(q); }
        const bool paving = p.id.find("paving") != std::string::npos || p.id.find("car_park") != std::string::npos ||
                            p.id == "track_paddock" || p.id == "track_grid" || p.id == "service_station";
        const bool sand = p.id == "beach";
        if (paving || sand) {
            auto add = [&](places::Shape s, glm::vec4 a) {
                if (s == places::Shape::Rect) M.areas.push_back({ false, a, sand ? 1 : 0 });
                else if (s == places::Shape::Disc) M.areas.push_back({ true, a, sand ? 1 : 0 });
            };
            add(p.shape, p.a);
            for (const auto& m : p.more) add(m.first, m.second);
        }
    }
    // the airfield: aprons and the runway
    for (int i = 0; i < airfield::kPavedN; ++i) M.areas.push_back({ false, glm::vec4(airfield::kPaved[i][0], airfield::kPaved[i][1], airfield::kPaved[i][2], airfield::kPaved[i][3]), 0 });
    M.areas.push_back({ false, glm::vec4(airfield::kRwyX0, airfield::kRwyZ - airfield::kRwyHalfW, airfield::kRwyX1, airfield::kRwyZ + airfield::kRwyHalfW), 2 });
    // the travel spots
    const auto& spots = pause_spots();
    for (size_t i = 0; i < spots.size(); ++i) {
        PoiPt q; q.kind = wm::Poi::Travel; q.name = spots[i].name; q.note = spots[i].note; q.xz = spots[i].xz; q.rank = 4; q.spot = int(i);
        M.pois.push_back(q);
        extent.push_back(q.xz);
    }
    // the stream
    const wc::Course& C = wc::stream(sea);
    for (int k = 0; C.ok && k < int(C.pts.size()); ++k) {
        const glm::vec4& p = C.pts[size_t(k)];
        if (k == 0 || !wc::joined(C, k - 1)) M.stream.emplace_back();      // (a course's spring: a line of its own)
        M.stream.back().push_back(glm::vec2(p.x, p.y)); M.stream_w.push_back(2.0f * p.w);
    }
    // the map's bounds: everything above and 700 m round it (the coast, the sea beyond)
    M.bounds = wm::bounds_of(extent, 700.0f);
    // the world beyond: 12 km of the country and the sea round all of it (the full map's limit)
    M.world = wm::world_bounds(M.bounds);
    if (log_on()) log::infof("[map] gathered: %zu roads, %zu points of interest, %zu paved areas, stream %zu points; bounds x %.0f..%.0f z %.0f..%.0f; world x %.0f..%.0f z %.0f..%.0f",
                             M.roads.size(), M.pois.size(), M.areas.size(), M.stream.size(), double(M.bounds.x), double(M.bounds.z), double(M.bounds.y), double(M.bounds.w),
                             double(M.world.x), double(M.world.z), double(M.world.y), double(M.world.w));
}

// One band of rows of a layer's picture (a long job). The heights of the rows and one row each side; then a colour
// a cell (game/world_map.h land_colour) and the areas laid over it.
void bake_rows(Bake& B, int r0, int r1, float sea, int octaves, const std::vector<Area>& areas) {
    const int W = B.w;
    const float cx = (B.b.z - B.b.x) / float(B.w), cz = (B.b.w - B.b.y) / float(B.h);
    const int rows = r1 - r0 + 2;
    std::vector<float> H(size_t(W + 2) * size_t(rows + 1));
    auto at = [&](int i, int j) -> float& { return H[size_t(j - (r0 - 1)) * size_t(W + 2) + size_t(i + 1)]; };
    for (int j = r0 - 1; j <= r1; ++j)
        for (int i = -1; i <= W; ++i) {
            const float x = B.b.x + (float(i) + 0.5f) * cx, z = B.b.y + (float(j) + 0.5f) * cz;
            at(i, j) = world_ground_height_natural(x, z, sea, octaves);
        }
    const places::Registry& reg = places::home();
    for (int j = r0; j < r1; ++j)
        for (int i = 0; i < W; ++i) {
            const float x = B.b.x + (float(i) + 0.5f) * cx, z = B.b.y + (float(j) + 0.5f) * cz;
            const float h = at(i, j);
            const float sx = (at(i + 1, j) - at(i - 1, j)) / (2.0f * cx), sz = (at(i, j + 1) - at(i, j - 1)) / (2.0f * cz);
            const float ny = 1.0f / std::sqrt(1.0f + sx * sx + sz * sz);
            const bool river = world_river_distance(x, z) < 3.0f;
            const float woods = h > sea ? world_forest(x, z, h, ny, sea) * reg.woods(x, z) : 0.0f;
            glm::vec3 c = wm::land_colour(h, sx, sz, sea, woods, river);
            for (const Area& a : areas) {
                const bool in = a.disc ? glm::distance(glm::vec2(x, z), glm::vec2(a.a.x, a.a.y)) < a.a.z
                                       : (x > a.a.x && x < a.a.z && z > a.a.y && z < a.a.w);
                if (!in) continue;
                if (a.kind == 0) c = glm::mix(c, glm::vec3(0.78f, 0.77f, 0.75f), 0.85f);
                else if (a.kind == 1) { if (h > sea) c = glm::vec3(0.94f, 0.89f, 0.72f); }
                else c = glm::vec3(0.42f, 0.43f, 0.45f);
            }
            uint8_t* p = &B.px[(size_t(j) * size_t(W) + size_t(i)) * 4];
            p[0] = uint8_t(c.r * 255.0f + 0.5f); p[1] = uint8_t(c.g * 255.0f + 0.5f); p[2] = uint8_t(c.b * 255.0f + 0.5f); p[3] = 255;
        }
}

void start_bake(Layer& L, glm::vec4 b, int w, int h, float sea, int octaves, const std::vector<Area>& areas) {
    auto job = std::make_shared<Bake>();
    job->w = w; job->h = h; job->b = b;
    job->px.assign(size_t(w) * size_t(h) * 4, 0);
    job->t0 = std::chrono::steady_clock::now();
    const int bands = std::max(4, jobs::long_worker_count() * 2);
    job->left.store(bands);
    L.job = job;
    for (int k = 0; k < bands; ++k) {
        const int r0 = h * k / bands, r1 = h * (k + 1) / bands;
        jobs::run_long(L.grp, [job, r0, r1, sea, octaves, areas] {
            bake_rows(*job, r0, r1, sea, octaves, areas);
            job->left.fetch_sub(1, std::memory_order_acq_rel);
        });
    }
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// THE PICTURES: started when needed, uploaded when done (main thread)
// ---------------------------------------------------------------------------------------------------------------
// An HDR10 screen: the UI pass codes every vertex colour as PQ at paper white (frame.cpp), the white tint the
// picture is drawn with too - so the picture holds PQ(c) / PQ(white): tint x texel = PQ(c).
static void pq_code(std::vector<uint8_t>& px, float paper) {
    uint8_t lut[256];
    float pq[256];
    for (int i = 0; i < 256; ++i) {
        const float c = float(i) / 255.0f;
        const float lin = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        const float lp = std::pow(lin * paper / 10000.0f, 0.1593017578125f);
        const float v = std::pow((0.8359375f + 18.8515625f * lp) / (1.0f + 18.6875f * lp), 78.84375f);
        pq[i] = v;
    }
    const float white = std::max(1e-4f, std::round(std::clamp(pq[255], 0.0f, 1.0f) * 255.0f) / 255.0f);
    for (int i = 0; i < 256; ++i) lut[i] = uint8_t(std::clamp(pq[i] / white, 0.0f, 1.0f) * 255.0f + 0.5f);
    for (size_t k = 0; k + 3 < px.size(); k += 4) { px[k] = lut[px[k]]; px[k + 1] = lut[px[k + 1]]; px[k + 2] = lut[px[k + 2]]; }
}

void VulkanEngine::map_destroy() {
    MapState& M = g_map;
    for (Layer* L : { &M.overview, &M.base, &M.detail }) {
        jobs::wait(L->grp);
        L->job.reset();
        if (L->id) { L->id = 0; }                    // (its descriptor set goes with ImGui's pool)
        if (L->tex.ok) destroy_texture_2d(device_, allocator_, L->tex);
        if (L->next_tex.ok) destroy_texture_2d(device_, allocator_, L->next_tex);      // (shutdown: the device is idle)
        L->next_done.reset();
    }
    for (auto& r : M.retired) if (r.tex.ok) destroy_texture_2d(device_, allocator_, r.tex);
    M.retired.clear();
    if (M.sampler) { vkDestroySampler(device_, M.sampler, nullptr); M.sampler = VK_NULL_HANDLE; }
}

// (2026-12-08, agent fps1) NOT WAITED FOR. It drained the whole GPU twice (vkDeviceWaitIdle for the old picture,
// a queue wait for the new one's upload): 8 - 10 ms of the frame thread each time the detail layer moved on - every
// second or so in flight, every few seconds driving (the `imgui` share of the [hitch] lines). Now the new picture is
// uploaded without waiting and shown once the GPU has written it (map_swap_in); the old one is freed when the frames
// that may still draw it are done. A layer is busy() - no new bake - while its picture is on its way.
static void map_upload(VulkanEngine& E, Layer& L, VkDevice dev, VmaAllocator alloc, VkQueue q, uint32_t qf, VkSampler smp, bool hdr, float paper) {
    (void)E;
    std::vector<uint8_t> px;
    if (hdr) { px = L.px; pq_code(px, paper); }      // (SDR: uploaded from the layer's own pixels, no 4 MB copy)
    const uint8_t* src = hdr ? px.data() : L.px.data();
    static const bool wait_old = std::getenv("VIBE_MAP_UPLOAD_WAIT") != nullptr;      // VIBE_MAP_UPLOAD_WAIT=1: the old upload - the GPU drained, waited for (to compare)
    if (wait_old) {
        if (L.id || L.tex.ok) {
            vkDeviceWaitIdle(dev);
            if (L.id) ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(static_cast<uintptr_t>(L.id)));
            L.id = 0;
            if (L.tex.ok) destroy_texture_2d(dev, alloc, L.tex);
        }
        L.tex = upload_texture_from_pixels(dev, alloc, q, qf, src, L.w, L.h, VK_FORMAT_R8G8B8A8_UNORM, L.name, /*compress=*/false);
        if (L.tex.ok) L.id = uint64_t(reinterpret_cast<uintptr_t>(ImGui_ImplVulkan_AddTexture(smp, L.tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)));
        L.hdr = hdr;
        return;
    }
    L.next_done = std::make_shared<std::atomic<bool>>(false);
    L.next_hdr = hdr;
    L.next_tex = upload_texture_from_pixels_async(dev, alloc, q, qf, src, L.w, L.h, VK_FORMAT_R8G8B8A8_UNORM, L.name, L.next_done);
}
// The picture on its way, once written: in the layer's place; the old one retired.
static void map_swap_in(MapState& M, Layer& L, VkSampler smp) {
    if (!L.next_done || !L.next_done->load(std::memory_order_acquire)) return;
    L.next_done.reset();
    if (L.id || L.tex.ok) M.retired.push_back({ 8, L.tex, L.id });       // (the frames in flight and more: upkeep may run twice a frame with the full map open)
    L.tex = L.next_tex; L.next_tex = Texture2D{};
    L.id = L.tex.ok ? uint64_t(reinterpret_cast<uintptr_t>(ImGui_ImplVulkan_AddTexture(smp, L.tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))) : 0;
    L.hdr = L.next_hdr;
}

// Once a frame from both maps: the world's data looked at, bakes started and finished.
static void map_upkeep(VulkanEngine& E, MapState& M, float dt, float sea, glm::vec2 focus, bool want_detail,
                       VkDevice dev, VmaAllocator alloc, VkQueue q, uint32_t qf, bool hdr, float paper) {
    if (!M.sampler) {
        VkSamplerCreateInfo sci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        sci.anisotropyEnable = VK_FALSE;
        if (vkCreateSampler(dev, &sci, nullptr, &M.sampler) != VK_SUCCESS) { M.sampler = VK_NULL_HANDLE; return; }
        M.base.name = "map/base"; M.detail.name = "map/detail"; M.overview.name = "map/overview";
    }
    if (!highway::ready()) return;
    // the world's data: every two seconds, is it still what the map was made from?
    M.sig_t += dt;
    if (M.sig_t > 2.0f && !M.base.busy() && !M.overview.busy()) {
        CPU_SCOPE("+map-sig");
        M.sig_t = 0.0f;
        const uint64_t sig = world_signature(sea);
        if (sig != M.world_sig) {
            M.world_sig = sig;
            gather(M, sea);
            const float side = M.bounds.z - M.bounds.x;
            const float mpp = std::max(2.0f, side / 2048.0f);
            const int n = std::min(2048, int(std::ceil(side / mpp)));
            M.base.b = M.bounds; M.base.w = M.base.h = n;
            start_bake(M.base, M.bounds, n, n, sea, 7, M.areas);
            M.detail_focus = glm::vec2(1e9f);           // (the detail is made again too)
            if (log_on()) log::infof("[map] base picture: %d x %d px, %.2f m a pixel - baking", n, n, double(mpp));
            // the overview: the whole world (the content and 12 km round it) at ~20 m a pixel, 1536 px a side
            // (9 MB here, 12 MB with its mips on the card); five octaves are what that scale resolves
            {
                constexpr int kOv = 1536;
                M.overview.b = M.world; M.overview.w = M.overview.h = kOv;
                start_bake(M.overview, M.world, kOv, kOv, sea, 5, M.areas);
                if (log_on()) log::infof("[map] overview picture: %d x %d px, %.1f m a pixel - baking", kOv, kOv, double((M.world.z - M.world.x) / float(kOv)));
            }
        }
    }
    // the detail round the focus: 1024 px at 0.9 m
    if (want_detail && !M.detail.busy() && M.world_sig != 0 && glm::distance(focus, M.detail_focus) > 230.0f) {
        M.detail_focus = focus;
        const float half = 0.5f * 1024.0f * 0.9f;
        const glm::vec4 b(focus.x - half, focus.y - half, focus.x + half, focus.y + half);
        M.detail.b = b; M.detail.w = M.detail.h = 1024;
        start_bake(M.detail, b, 1024, 1024, sea, 9, M.areas);
    }
    CPU_SCOPE("+map-swap");
    // pictures written on the card: shown; replaced ones freed when no frame in flight can draw them
    for (Layer* L : { &M.overview, &M.base, &M.detail }) map_swap_in(M, *L, M.sampler);
    for (size_t i = 0; i < M.retired.size();) {
        if (--M.retired[i].frames > 0) { ++i; continue; }
        if (M.retired[i].id) ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(static_cast<uintptr_t>(M.retired[i].id)));
        if (M.retired[i].tex.ok) destroy_texture_2d(dev, alloc, M.retired[i].tex);
        M.retired[i] = M.retired.back(); M.retired.pop_back();
    }
    // finished bakes: uploaded
    for (Layer* L : { &M.overview, &M.base, &M.detail }) {
        if (L->job && L->job->left.load(std::memory_order_acquire) == 0) {
            jobs::wait(L->grp);
            L->px = std::move(L->job->px);
            L->b = L->job->b; L->w = L->job->w; L->h = L->job->h;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - L->job->t0).count();
            L->job.reset();
            CPU_SCOPE("+map-upload");
            map_upload(E, *L, dev, alloc, q, qf, M.sampler, hdr, paper);
            log::infof("[map] %s: %d x %d px baked in %.0f ms (background)", L->name, L->w, L->h, ms);
        } else if (L->ready() && !L->next_done && L->hdr != hdr && !L->px.empty()) {
            map_upload(E, *L, dev, alloc, q, qf, M.sampler, hdr, paper);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// DRAWING: shared by both maps
// ---------------------------------------------------------------------------------------------------------------
namespace {

struct Style { ImU32 fill, casing; float min_px, max_px; };
Style road_style(wm::RoadClass c) {
    switch (c) {
    case wm::RoadClass::Highway:   return { IM_COL32(250, 206, 96, 255), IM_COL32(120, 78, 30, 255), 2.6f, 16.0f };
    case wm::RoadClass::Ramp:      return { IM_COL32(250, 206, 96, 255), IM_COL32(120, 78, 30, 255), 2.0f, 12.0f };
    case wm::RoadClass::Lane:      return { IM_COL32(255, 255, 255, 255), IM_COL32(100, 100, 104, 255), 1.8f, 10.0f };
    case wm::RoadClass::Dirt:      return { IM_COL32(214, 184, 136, 255), IM_COL32(110, 86, 52, 255), 1.6f, 9.0f };
    case wm::RoadClass::Track:     return { IM_COL32(204, 172, 124, 255), IM_COL32(110, 86, 52, 255), 1.4f, 7.0f };
    case wm::RoadClass::RaceTrack: return { IM_COL32(190, 118, 62, 255), IM_COL32(88, 50, 22, 255), 2.2f, 14.0f };
    }
    return { IM_COL32_WHITE, IM_COL32_BLACK, 1.5f, 8.0f };
}
ImU32 poi_colour(wm::Poi k) {
    switch (k) {
    case wm::Poi::Castle:    return IM_COL32(124, 92, 64, 255);
    case wm::Poi::Fuel:      return IM_COL32(222, 74, 52, 255);
    case wm::Poi::BeachBar:  return IM_COL32(236, 150, 32, 255);
    case wm::Poi::DirtTrack: return IM_COL32(170, 88, 36, 255);
    case wm::Poi::Power:     return IM_COL32(232, 190, 20, 255);
    case wm::Poi::Launch:    return IM_COL32(70, 92, 140, 255);
    case wm::Poi::Airfield:  return IM_COL32(46, 120, 190, 255);
    case wm::Poi::Hospital:  return IM_COL32(214, 40, 48, 255);
    case wm::Poi::Quarry:    return IM_COL32(128, 118, 104, 255);
    case wm::Poi::Town:      return IM_COL32(96, 104, 120, 255);
    case wm::Poi::Depot:     return IM_COL32(234, 120, 24, 255);
    case wm::Poi::Tower:     return IM_COL32(90, 70, 150, 255);
    case wm::Poi::Parking:   return IM_COL32(40, 96, 200, 255);
    case wm::Poi::Travel:    return IM_COL32(30, 34, 42, 255);
    case wm::Poi::Mission:   return hud::kMission;      // (ui/hud_style.h: the label over the circle wears it too)
    case wm::Poi::Waypoint:  return IM_COL32(236, 52, 140, 255);
    default:                 return IM_COL32(80, 80, 80, 255);
    }
}

// An icon: a round badge in the kind's colour with a white glyph. r: the badge's radius.
void draw_icon(ImDrawList* dl, wm::Poi k, ImVec2 c, float r, float a, ImFont* font) {
    const ImU32 W = col_a(IM_COL32(255, 255, 255, 255), a), B = col_a(poi_colour(k), a);
    auto P = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
    if (k == wm::Poi::Travel) {          // a small diamond: a spot to travel to
        dl->AddQuadFilled(P(0, -0.75f), P(0.75f, 0), P(0, 0.75f), P(-0.75f, 0), col_a(IM_COL32(20, 22, 28, 235), a));
        dl->AddQuad(P(0, -0.75f), P(0.75f, 0), P(0, 0.75f), P(-0.75f, 0), W, std::max(1.2f, r * 0.16f));
        dl->AddCircleFilled(c, r * 0.18f, W, 10);
        return;
    }
    if (k == wm::Poi::Waypoint) {        // a pin
        dl->AddTriangleFilled(P(-0.55f, -0.55f), P(0.55f, -0.55f), P(0, 0.95f), B);
        dl->AddCircleFilled(P(0, -0.75f), r * 0.62f, B, 20);
        dl->AddCircleFilled(P(0, -0.75f), r * 0.26f, W, 12);
        return;
    }
    dl->AddCircleFilled(ImVec2(c.x + 0.08f * r, c.y + 0.12f * r), r * 1.04f, col_a(IM_COL32(0, 0, 0, 90), a), 24);
    dl->AddCircleFilled(c, r, B, 24);
    dl->AddCircle(c, r, W, 24, std::max(1.0f, r * 0.13f));
    const float t = std::max(1.2f, r * 0.14f);
    switch (k) {
    case wm::Poi::Castle:            // a tower with three merlons
        dl->AddRectFilled(P(-0.38f, -0.15f), P(0.38f, 0.55f), W);
        for (int i = 0; i < 3; ++i) dl->AddRectFilled(P(-0.38f + 0.3f * float(i), -0.45f), P(-0.2f + 0.3f * float(i), -0.12f), W);
        dl->AddRectFilled(P(-0.1f, 0.2f), P(0.1f, 0.55f), B);
        break;
    case wm::Poi::Fuel:              // a pump and its hose
        dl->AddRectFilled(P(-0.42f, -0.5f), P(0.12f, 0.55f), W);
        dl->AddRectFilled(P(-0.32f, -0.38f), P(0.02f, -0.1f), B);
        dl->AddLine(P(0.12f, -0.2f), P(0.42f, -0.05f), W, t); dl->AddLine(P(0.42f, -0.05f), P(0.42f, 0.35f), W, t);
        break;
    case wm::Poi::BeachBar:          // a glass on a stem
        dl->AddTriangleFilled(P(-0.5f, -0.45f), P(0.5f, -0.45f), P(0, 0.12f), W);
        dl->AddLine(P(0, 0.1f), P(0, 0.5f), W, t); dl->AddLine(P(-0.28f, 0.52f), P(0.28f, 0.52f), W, t);
        break;
    case wm::Poi::DirtTrack:         // a chequered flag
        dl->AddLine(P(-0.45f, -0.55f), P(-0.45f, 0.6f), W, t);
        for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x)
            dl->AddRectFilled(P(-0.42f + 0.29f * float(x), -0.52f + 0.22f * float(y)), P(-0.13f + 0.29f * float(x), -0.30f + 0.22f * float(y)), ((x + y) & 1) ? B : W);
        break;
    case wm::Poi::Power: {           // a bolt
        const ImVec2 pts[6] = { P(0.12f, -0.62f), P(-0.36f, 0.08f), P(-0.02f, 0.08f), P(-0.14f, 0.62f), P(0.36f, -0.1f), P(0.02f, -0.1f) };
        dl->AddConvexPolyFilled(pts, 3, W);
        const ImVec2 a2[3] = { pts[3], pts[4], pts[5] };
        dl->AddConvexPolyFilled(a2, 3, W);
        dl->AddQuadFilled(pts[1], pts[2], pts[4], pts[5], W);
        break;
    }
    case wm::Poi::Launch:            // a rocket
        dl->AddTriangleFilled(P(0, -0.65f), P(0.22f, -0.25f), P(-0.22f, -0.25f), W);
        dl->AddRectFilled(P(-0.22f, -0.27f), P(0.22f, 0.42f), W);
        dl->AddTriangleFilled(P(-0.22f, 0.12f), P(-0.45f, 0.55f), P(-0.22f, 0.42f), W);
        dl->AddTriangleFilled(P(0.22f, 0.12f), P(0.45f, 0.55f), P(0.22f, 0.42f), W);
        break;
    case wm::Poi::Airfield:          // an aircraft seen from above
        dl->AddLine(P(0, -0.62f), P(0, 0.6f), W, t * 1.5f);
        dl->AddTriangleFilled(P(-0.62f, 0.12f), P(0.62f, 0.12f), P(0, -0.22f), W);
        dl->AddLine(P(-0.28f, 0.52f), P(0.28f, 0.52f), W, t);
        break;
    case wm::Poi::Hospital:          // a cross
        dl->AddRectFilled(P(-0.16f, -0.52f), P(0.16f, 0.52f), W); dl->AddRectFilled(P(-0.52f, -0.16f), P(0.52f, 0.16f), W);
        break;
    case wm::Poi::Quarry:            // a pit: a stepped hollow
        dl->AddTriangleFilled(P(-0.6f, 0.4f), P(0.6f, 0.4f), P(0, -0.45f), W);
        dl->AddLine(P(-0.25f, 0.05f), P(0.25f, 0.05f), B, t);
        break;
    case wm::Poi::Town:              // a house
        dl->AddTriangleFilled(P(-0.55f, -0.02f), P(0.55f, -0.02f), P(0, -0.55f), W);
        dl->AddRectFilled(P(-0.38f, -0.04f), P(0.38f, 0.5f), W);
        dl->AddRectFilled(P(-0.09f, 0.18f), P(0.09f, 0.5f), B);
        break;
    case wm::Poi::Depot:             // a cone
        dl->AddTriangleFilled(P(-0.35f, 0.45f), P(0.35f, 0.45f), P(0, -0.55f), W);
        dl->AddLine(P(-0.2f, 0.05f), P(0.2f, 0.05f), B, t);
        dl->AddLine(P(-0.5f, 0.5f), P(0.5f, 0.5f), W, t);
        break;
    case wm::Poi::Tower:             // a tall block with a mast
        dl->AddRectFilled(P(-0.22f, -0.35f), P(0.22f, 0.58f), W);
        dl->AddLine(P(0, -0.35f), P(0, -0.65f), W, t);
        break;
    case wm::Poi::Parking: {         // P
        const float px = r * 1.35f;
        const ImVec2 ts = font->CalcTextSizeA(px, 1e9f, 0.0f, "P");
        dl->AddText(font, px, ImVec2(c.x - 0.5f * ts.x, c.y - 0.5f * ts.y), W, "P");
        break;
    }
    case wm::Poi::Mission: {         // a star
        ImVec2 s[10];
        for (int i = 0; i < 10; ++i) {
            const float ang = -1.5707963f + float(i) * 0.6283185f, rr = (i & 1) ? 0.26f : 0.62f;
            s[i] = P(std::cos(ang) * rr, std::sin(ang) * rr);
        }
        for (int i = 0; i < 10; i += 2) dl->AddTriangleFilled(s[i], s[(i + 1) % 10], s[(i + 9) % 10], W);
        dl->AddCircleFilled(c, r * 0.27f, W, 10);
        break;
    }
    default: break;
    }
}

// A segment clipped to a circle (centre o, radius R): false when nothing of it is inside; t0, t1 the part inside.
bool clip_circle(ImVec2 a, ImVec2 b, ImVec2 o, float R, float& t0, float& t1) {
    const float dx = b.x - a.x, dy = b.y - a.y, fx = a.x - o.x, fy = a.y - o.y;
    const float A = dx * dx + dy * dy, Bq = 2.0f * (fx * dx + fy * dy), C = fx * fx + fy * fy - R * R;
    if (A < 1e-9f) { t0 = 0.0f; t1 = 1.0f; return C <= 0.0f; }
    const float D = Bq * Bq - 4.0f * A * C;
    if (D <= 0.0f) return false;
    const float sq = std::sqrt(D);
    t0 = std::max(0.0f, (-Bq - sq) / (2.0f * A)); t1 = std::min(1.0f, (-Bq + sq) / (2.0f * A));
    return t1 > t0;
}

// The roads, the stream: polylines through `to` (world -> screen), thinned to a point every `min_step` px, clipped
// to the circle (o, R) when R > 0. Casing pass (casing = true) and fill pass.
template <class To>
void draw_lines(ImDrawList* dl, const std::vector<glm::vec2>& pts, glm::vec4 box, To to, ImU32 col, float th, float min_step,
                ImVec2 o, float R, glm::vec4 view_box) {
    if (pts.size() < 2) return;
    if (box.z < view_box.x || box.x > view_box.z || box.w < view_box.y || box.y > view_box.w) return;
    std::vector<ImVec2> run;
    run.reserve(64);
    auto flush = [&] { if (run.size() >= 2) dl->AddPolyline(run.data(), int(run.size()), col, ImDrawFlags_None, th); run.clear(); };
    ImVec2 prev = to(pts[0]);
    bool prev_in = R <= 0.0f || (prev.x - o.x) * (prev.x - o.x) + (prev.y - o.y) * (prev.y - o.y) <= R * R;
    if (prev_in) run.push_back(prev);
    for (size_t i = 1; i < pts.size(); ++i) {
        const ImVec2 cur = to(pts[i]);
        const bool last = i + 1 == pts.size();
        if (R <= 0.0f) {
            const float dd = (cur.x - run.back().x) * (cur.x - run.back().x) + (cur.y - run.back().y) * (cur.y - run.back().y);
            if (dd >= min_step * min_step || last) run.push_back(cur);
            if (run.size() > 2000) { const ImVec2 k = run.back(); flush(); run.push_back(k); }
            prev = cur;
            continue;
        }
        float t0, t1;
        if (!clip_circle(prev, cur, o, R, t0, t1)) { flush(); prev = cur; continue; }
        const ImVec2 a(prev.x + (cur.x - prev.x) * t0, prev.y + (cur.y - prev.y) * t0), b(prev.x + (cur.x - prev.x) * t1, prev.y + (cur.y - prev.y) * t1);
        if (t0 > 0.0f || run.empty()) { flush(); run.push_back(a); }
        const float dd = (b.x - run.back().x) * (b.x - run.back().x) + (b.y - run.back().y) * (b.y - run.back().y);
        if (dd >= min_step * min_step || t1 < 1.0f || last) run.push_back(b);
        if (t1 < 1.0f) flush();
        prev = cur;
    }
    flush();
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// OPEN / CLOSE, the keys
// ---------------------------------------------------------------------------------------------------------------
bool VulkanEngine::map_is_open() const { return g_map.open; }

void VulkanEngine::map_set_open(bool on) {
    MapState& M = g_map;
    if (on == M.open) return;
    M.open = on;
    if (on) {
        state_ = State::Paused;              // (alone: the world stands still; with others it goes on - vk_engine.cpp world_runs)
        window_->set_cursor_captured(false);
        M.open_t = 0.0f;
        M.dragging = M.pressed = false;
        if (globe::current().home) M.view.centre = glm::vec2(player_.position.x, player_.position.z);
        else M.view.centre = 0.5f * glm::vec2(M.bounds.x + M.bounds.z, M.bounds.y + M.bounds.w);
        if (!M.view_set) { M.view.mpp = M.want_mpp = 3.0f; M.view_set = true; }
        M.want_mpp = M.view.mpp;
        log::info("[map] open");
    } else {
        state_ = State::Playing;
        window_->set_cursor_captured(true);
        log::info("[map] closed");
    }
}

void VulkanEngine::map_keys(InputFrame& in, bool& menu_edge, float /*dt*/) {
    MapState& M = g_map;
    const bool m_edge = in.map_key && !M.prev_map_key;
    M.prev_map_key = in.map_key;
    if (M.open) {
        if (m_edge || menu_edge) { map_set_open(false); menu_edge = false; }
        return;
    }
    if (m_edge && state_ == State::Playing) map_set_open(true);
    // VIBE_TEST_MAP=<metres a pixel>[,x,z]: the full map open at frame 5 (at x, z; else where the player is)
    static const char* test = std::getenv("VIBE_TEST_MAP");
    if (test && frame_number_ == 5) {
        float mpp = 3.0f, x = 1e9f, z = 1e9f;
        std::sscanf(test, "%f,%f,%f", &mpp, &x, &z);
        map_set_open(true);
        M.view.mpp = M.want_mpp = std::clamp(mpp, wm::kMinMpp, wm::kMaxMpp);
        if (x < 1e8f) M.view.centre = glm::vec2(x, z);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// THE MINIMAP
// ---------------------------------------------------------------------------------------------------------------
void VulkanEngine::draw_minimap() {
    MapState& M = g_map;
    ImGuiIO& io = ImGui::GetIO();
    const float dt = std::clamp(io.DeltaTime, 0.0f, 0.1f);
    // the speed (of the view: on foot, in a car, in the air alike) and the reach it asks for
    const glm::vec3 eye = current_frame_view_.eye_pos;
    if (M.have_eye && dt > 0.0f) {
        const float v = glm::length(glm::vec2(eye.x - M.last_eye.x, eye.z - M.last_eye.z)) / dt;
        if (v < 400.0f) M.speed += (v - M.speed) * std::min(1.0f, dt * 2.0f);      // (a jump - travel, a teleport - is not a speed)
    }
    M.last_eye = eye; M.have_eye = true;
    const wm::Moving mv = (pilot_flying() || fly_mode_) ? wm::Moving::Air : (jeep_driving() || jeep_ride_ >= 0) ? wm::Moving::Car : wm::Moving::Foot;
    M.reach = wm::ease_reach(M.reach, wm::minimap_reach(mv, M.speed), dt);

    const bool home = globe::current().home;
    CPU_SCOPE("+map-upkeep");
    map_upkeep(*this, M, dt, rt_.water_level, glm::vec2(eye.x, eye.z), home && M.reach < 260.0f, device_, allocator_, graphics_queue_, graphics_queue_family_,
               hdr_active_, std::max(80.0f, rt_.hdr_paper_nits));
    if (!game_.minimap || state_ != State::Playing || M.open || !home) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    (void)W;
    const float s = std::clamp(H / 1080.0f, 0.6f, 2.5f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    const float R = 104.0f * s;
    const ImVec2 o(hud::kHealthLeft * s + R + 4.0f * s, H - (hud::kHealthBottom + hud::kHealthH) * s - 18.0f * s - R - 4.0f * s);      // (over the health panel: ui/hud_style.h)
    const float k = R / M.reach;                    // px a metre
    // the view's heading: up on the minimap
    glm::vec3 f3 = -glm::vec3(current_frame_view_.inv_view[2]);
    glm::vec2 f(f3.x, f3.z);
    if (glm::length(f) < 1e-3f) f = glm::vec2(std::sin(player_.yaw), -std::cos(player_.yaw));
    f = glm::normalize(f);
    const glm::vec2 rgt(-f.y, f.x);
    const glm::vec2 me(eye.x, eye.z);
    auto to = [&](glm::vec2 w) { const glm::vec2 d = w - me; return ImVec2(o.x + glm::dot(d, rgt) * k, o.y - glm::dot(d, f) * k); };
    auto from = [&](float px, float py) { return me + (rgt * px - f * py) / k; };

    // frame and the picture: a disc of 64 sides, its corners' texture coordinates from the world
    dl->AddCircleFilled(ImVec2(o.x + 1.5f * s, o.y + 2.5f * s), R + 4.0f * s, IM_COL32(0, 0, 0, 70), 64);
    dl->AddCircleFilled(o, R + 3.0f * s, IM_COL32(12, 14, 18, 170), 64);
    auto disc = [&](const Layer& L, ImU32 tint) {
        if (!L.ready()) return;
        constexpr int N = 64;
        dl->PushTexture(ImTextureRef(static_cast<ImTextureID>(L.id)));
        dl->PrimReserve(N * 3, N + 1);
        const ImDrawIdx base = ImDrawIdx(dl->_VtxCurrentIdx);
        auto uv = [&](glm::vec2 w) { return ImVec2((w.x - L.b.x) / (L.b.z - L.b.x), (w.y - L.b.y) / (L.b.w - L.b.y)); };
        dl->PrimWriteVtx(o, uv(me), tint);
        for (int i = 0; i < N; ++i) {
            const float a = 6.2831853f * float(i) / float(N);
            const float px = std::cos(a) * R, py = std::sin(a) * R;
            dl->PrimWriteVtx(ImVec2(o.x + px, o.y + py), uv(from(px, py)), tint);
        }
        for (int i = 0; i < N; ++i) { dl->PrimWriteIdx(base); dl->PrimWriteIdx(ImDrawIdx(base + 1 + i)); dl->PrimWriteIdx(ImDrawIdx(base + 1 + (i + 1) % N)); }
        dl->PopTexture();
    };
    disc(M.overview, IM_COL32(255, 255, 255, 240));      // (under the base: flying far out, the minimap's reach leaves the base's box)
    // (the base and the detail only where they cover the whole disc: their edge texels would be smeared beyond them)
    auto covers = [&](const Layer& L) {
        return L.ready() && me.x - M.reach * 1.5f > L.b.x && me.x + M.reach * 1.5f < L.b.z && me.y - M.reach * 1.5f > L.b.y && me.y + M.reach * 1.5f < L.b.w;
    };
    if (covers(M.base) || !M.overview.ready()) disc(M.base, IM_COL32(255, 255, 255, 240));
    if (covers(M.detail)) disc(M.detail, IM_COL32(255, 255, 255, 240));
    if (!M.base.ready()) {
        const char* t = "MAPPING...";
        const ImVec2 ts = fs->CalcTextSizeA(15.0f * s, 1e9f, 0.0f, t);
        dl->AddText(fs, 15.0f * s, ImVec2(o.x - 0.5f * ts.x, o.y - 0.5f * ts.y), IM_COL32(200, 205, 215, 200), t);
    }
    // the roads
    const float reach_box = M.reach * 1.5f;
    const glm::vec4 vb(me.x - reach_box, me.y - reach_box, me.x + reach_box, me.y + reach_box);
    for (const std::vector<glm::vec2>& line : M.stream) {
        if (line.size() < 2) continue;
        glm::vec2 lo(1e9f), hi(-1e9f); for (const glm::vec2& p : line) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        draw_lines(dl, line, glm::vec4(lo, hi), to, IM_COL32(110, 160, 205, 255), std::max(1.5f, 3.0f * k), 2.0f, o, R, vb);
    }
    for (int pass = 0; pass < 2; ++pass)
        for (const MapRoad& r : M.roads) {
            const Style st = road_style(r.cls);
            const float w = wm::road_px(r.width_m, 1.0f / k, st.min_px * s * 0.8f, st.max_px * s * 0.8f);
            draw_lines(dl, r.p, r.box, to, pass == 0 ? st.casing : st.fill, pass == 0 ? w + 2.0f * s : w, 2.0f, o, R, vb);
        }
    // points of interest inside, the mission and the waypoint pinned to the rim when beyond
    for (const PoiPt& p : M.pois) {
        if (p.kind == wm::Poi::Travel) continue;
        const ImVec2 q = to(p.xz);
        if ((q.x - o.x) * (q.x - o.x) + (q.y - o.y) * (q.y - o.y) > (R - 10.0f * s) * (R - 10.0f * s)) continue;
        draw_icon(dl, p.kind, q, 8.5f * s, 1.0f, fs);
    }
    auto pinned = [&](glm::vec2 w, wm::Poi kind) {
        ImVec2 q = to(w);
        const glm::vec2 rel(q.x - o.x, q.y - o.y);
        const bool beyond = glm::length(rel) > R - 9.0f * s;
        const glm::vec2 e = wm::edge_point(rel, R - 9.0f * s);
        q = ImVec2(o.x + e.x, o.y + e.y);
        draw_icon(dl, kind, q, (kind == wm::Poi::Waypoint ? 7.5f : 8.5f) * s, beyond ? 0.85f : 1.0f, fs);
    };
    {
        glm::vec2 c; std::string nm; bool open_now = false;
        if (minigame_circle(c, nm, open_now) && open_now) pinned(c, wm::Poi::Mission);
    }
    if (M.wp_on) {
        if (glm::distance(M.wp, me) < wm::kWaypointReached) { M.wp_on = false; log::info("[map] waypoint reached"); }
        else pinned(M.wp, wm::Poi::Waypoint);
    }
    // other players
    if (net_) for (const net::RemotePlayer& rp : net_->players()) {
        if (!rp.fresh) continue;
        const ImVec2 q = to(glm::vec2(rp.state.px, rp.state.pz));
        if ((q.x - o.x) * (q.x - o.x) + (q.y - o.y) * (q.y - o.y) > R * R) continue;
        dl->AddCircleFilled(q, 5.5f * s, IM_COL32(10, 12, 16, 230), 16);
        dl->AddCircleFilled(q, 4.0f * s, IM_COL32(90, 220, 140, 255), 16);
    }
    // the player: an arrow up the middle
    {
        const float u = 9.0f * s;
        const ImVec2 a(o.x, o.y - u * 1.1f), b(o.x + u * 0.75f, o.y + u * 0.8f), c(o.x, o.y + u * 0.35f), d(o.x - u * 0.75f, o.y + u * 0.8f);
        dl->AddQuadFilled(ImVec2(a.x, a.y - 1.5f * s), ImVec2(b.x + 1.8f * s, b.y + 1.5f * s), ImVec2(c.x, c.y + 1.8f * s), ImVec2(d.x - 1.8f * s, d.y + 1.5f * s), IM_COL32(10, 12, 16, 230));
        dl->AddQuadFilled(a, b, c, d, IM_COL32(120, 210, 255, 255));      // (blue: no road or icon has it)
    }
    // rim, north
    dl->AddCircle(o, R + 0.5f * s, IM_COL32(255, 255, 255, 110), 64, 1.2f * s);
    {
        const glm::vec2 n = glm::normalize(glm::vec2(glm::dot(glm::vec2(0.0f, -1.0f), rgt), -glm::dot(glm::vec2(0.0f, -1.0f), f)));
        const ImVec2 q(o.x + n.x * (R + 1.0f * s), o.y + n.y * (R + 1.0f * s));
        dl->AddCircleFilled(q, 9.0f * s, IM_COL32(12, 14, 18, 225), 20);
        dl->AddCircle(q, 9.0f * s, IM_COL32(255, 255, 255, 150), 20, 1.0f * s);
        const ImVec2 ts = fs->CalcTextSizeA(13.0f * s, 1e9f, 0.0f, "N");
        dl->AddText(fs, 13.0f * s, ImVec2(q.x - 0.5f * ts.x, q.y - 0.5f * ts.y), hud::kText, "N");
    }
    // the waypoint's distance, under the rim
    if (M.wp_on) {
        char b[48];
        const float d = glm::distance(M.wp, me);
        if (d >= 1000.0f) std::snprintf(b, sizeof(b), "WAYPOINT  %.1f KM", double(d / 1000.0f)); else std::snprintf(b, sizeof(b), "WAYPOINT  %.0f M", double(d));
        const ImVec2 ts = fs->CalcTextSizeA(14.0f * s, 1e9f, 0.0f, b);
        const ImVec2 p(o.x - 0.5f * ts.x, o.y - R - 28.0f * s);
        hud::panel(dl, ImVec2(p.x - 9.0f * s, p.y - 3.0f * s), ImVec2(p.x + ts.x + 9.0f * s, p.y + ts.y + 3.0f * s), s);
        hud::text(dl, fs, 14.0f * s, p, IM_COL32(255, 170, 214, 255), b);      // (the waypoint's pink)
    }
}

// ---------------------------------------------------------------------------------------------------------------
// THE FULL MAP
// ---------------------------------------------------------------------------------------------------------------
void VulkanEngine::build_map_ui() {
    MapState& M = g_map;
    ImGuiIO& io = ImGui::GetIO();
    const float dt = std::clamp(io.DeltaTime, 0.0f, 0.1f);
    M.fade = std::clamp(M.fade + (M.open ? dt / 0.15f : -dt / 0.10f), 0.0f, 1.0f);
    if (M.open) map_upkeep(*this, M, dt, rt_.water_level, M.view.centre, M.view.mpp < 2.0f, device_, allocator_, graphics_queue_, graphics_queue_family_,
                           hdr_active_, std::max(80.0f, rt_.hdr_paper_nits));
    if (M.fade <= 0.0f) return;
    const float A = M.fade;
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = std::clamp(H / 1080.0f, 0.6f, 2.5f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* fb = font_hud_big_ ? font_hud_big_ : fs;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 mid(0.5f * W, 0.5f * H);
    const bool home = globe::current().home;
    const glm::vec2 me(player_.position.x, player_.position.z);
    // (the farthest zoom: the world - the overview's box - still fills the screen; until 2026-12-08 it was the content's
    //  box at 80 % of the screen's height, a square of land in an empty blue)
    const float max_mpp = wm::max_mpp(M.world, W, H);
    M.open_t += dt;

    // ---- input (only while open) ----
    const auto& spots = pause_spots();
    int hover_poi = -1;
    const bool pad = in_using_pad_;
    const ImVec2 cursor = pad ? mid : io.MousePos;
    if (M.open) {
        const glm::vec2 rel(cursor.x - mid.x, cursor.y - mid.y);
        // wheel: zoom to the cursor, smooth
        if (io.MouseWheel != 0.0f) { M.want_mpp = std::clamp(M.want_mpp * std::pow(0.8f, io.MouseWheel), wm::kMinMpp, max_mpp); M.anchor = ImVec2(rel.x, rel.y); }
        // keys
        auto down = [&](ImGuiKey k) { return ImGui::IsKeyDown(k); };
        const float pan = 700.0f * dt * M.view.mpp;
        glm::vec2 mv(0.0f);
        if (down(ImGuiKey_W) || down(ImGuiKey_UpArrow)) mv.y -= 1.0f;
        if (down(ImGuiKey_S) || down(ImGuiKey_DownArrow)) mv.y += 1.0f;
        if (down(ImGuiKey_A) || down(ImGuiKey_LeftArrow)) mv.x -= 1.0f;
        if (down(ImGuiKey_D) || down(ImGuiKey_RightArrow)) mv.x += 1.0f;
        // the controller (ImGui's gamepad keys: the menu turns its pad navigation on while the game is not in play)
        auto an = [&](ImGuiKey k) { return io.KeysData[k - ImGuiKey_NamedKey_BEGIN].AnalogValue; };
        mv.x += an(ImGuiKey_GamepadLStickRight) - an(ImGuiKey_GamepadLStickLeft);
        mv.y += an(ImGuiKey_GamepadLStickDown) - an(ImGuiKey_GamepadLStickUp);
        if (glm::length(mv) > 1.0f) mv = glm::normalize(mv);
        M.view.centre += mv * pan;
        float zin = 0.0f;
        if (down(ImGuiKey_E) || down(ImGuiKey_Equal) || down(ImGuiKey_KeypadAdd) || down(ImGuiKey_PageUp)) zin += 1.0f;
        if (down(ImGuiKey_Q) || down(ImGuiKey_Minus) || down(ImGuiKey_KeypadSubtract) || down(ImGuiKey_PageDown)) zin -= 1.0f;
        zin += an(ImGuiKey_GamepadRStickUp) - an(ImGuiKey_GamepadRStickDown) + an(ImGuiKey_GamepadR2) - an(ImGuiKey_GamepadL2);
        if (zin != 0.0f) { M.want_mpp = std::clamp(M.want_mpp * std::exp(-1.8f * zin * dt), wm::kMinMpp, max_mpp); M.anchor = pad ? ImVec2(0, 0) : ImVec2(rel.x, rel.y); }
        if ((ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) && home) M.view.centre = me;
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) M.wp_on = false;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadBack, false)) { map_set_open(false); }
        // mouse: drag pans
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { M.pressed = true; M.dragging = false; M.press_at = io.MousePos; }
        if (M.pressed && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!M.dragging && (std::abs(io.MousePos.x - M.press_at.x) + std::abs(io.MousePos.y - M.press_at.y)) > 5.0f) M.dragging = true;
            if (M.dragging) M.view.centre -= glm::vec2(io.MouseDelta.x, io.MouseDelta.y) * M.view.mpp;
        }
        // the smooth zoom, about its anchor
        const float shown = wm::ease_mpp(M.view.mpp, M.want_mpp, dt);
        if (shown != M.view.mpp) wm::zoom_about(M.view, glm::vec2(M.anchor.x, M.anchor.y), shown / M.view.mpp, wm::kMinMpp, max_mpp);
        M.view.mpp = std::min(M.view.mpp, max_mpp); M.want_mpp = std::min(M.want_mpp, max_mpp);
        wm::clamp_view(M.view, M.world, glm::vec2(mid.x, mid.y));      // (the screen's edges stop at the world's)
    }
    const wm::View V = M.view;
    auto to = [&](glm::vec2 w) { const glm::vec2 p = wm::to_screen(V, w); return ImVec2(mid.x + p.x, mid.y + p.y); };
    const glm::vec2 w0 = wm::to_world(V, glm::vec2(-mid.x, -mid.y)), w1 = wm::to_world(V, glm::vec2(mid.x, mid.y));
    const glm::vec4 vb(w0.x - 50.0f * V.mpp, w0.y - 50.0f * V.mpp, w1.x + 50.0f * V.mpp, w1.y + 50.0f * V.mpp);

    // ---- the picture ----
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), col_a(IM_COL32(56, 102, 148, 255), A));      // (beyond the picture: the deep sea of land_colour)
    auto layer = [&](const Layer& L) {
        if (!L.ready()) return;
        const glm::vec2 a = glm::max(glm::vec2(L.b.x, L.b.y), w0), b = glm::min(glm::vec2(L.b.z, L.b.w), w1);
        if (a.x >= b.x || a.y >= b.y) return;
        const ImVec2 uv0((a.x - L.b.x) / (L.b.z - L.b.x), (a.y - L.b.y) / (L.b.w - L.b.y)), uv1((b.x - L.b.x) / (L.b.z - L.b.x), (b.y - L.b.y) / (L.b.w - L.b.y));
        dl->AddImage(ImTextureRef(static_cast<ImTextureID>(L.id)), to(a), to(b), uv0, uv1, col_a(IM_COL32_WHITE, A));
    };
    layer(M.overview);
    layer(M.base);
    if (V.mpp < 2.5f) layer(M.detail);
    if (!M.base.ready()) {
        const char* t = "MAPPING THE COUNTRY...";
        const ImVec2 ts = fb->CalcTextSizeA(40.0f * s, 1e9f, 0.0f, t);
        dl->AddText(fb, 40.0f * s, ImVec2(mid.x - 0.5f * ts.x, mid.y - 0.5f * ts.y), col_a(IM_COL32(245, 247, 250, 230), A), t);
    }
    // a faint kilometre grid
    {
        const float step = V.mpp > 8.0f ? 2000.0f : V.mpp > 1.5f ? 1000.0f : 250.0f;
        const ImU32 gc = col_a(IM_COL32(40, 50, 60, 34), A);
        for (float x = std::floor(w0.x / step) * step; x < w1.x; x += step) dl->AddLine(ImVec2(to(glm::vec2(x, 0)).x, 0), ImVec2(to(glm::vec2(x, 0)).x, H), gc, 1.0f);
        for (float z = std::floor(w0.y / step) * step; z < w1.y; z += step) dl->AddLine(ImVec2(0, to(glm::vec2(0, z)).y), ImVec2(W, to(glm::vec2(0, z)).y), gc, 1.0f);
    }
    // the stream and the roads
    for (const std::vector<glm::vec2>& line : M.stream) {
        if (line.size() < 2) continue;
        glm::vec2 lo(1e9f), hi(-1e9f); for (const glm::vec2& p : line) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        draw_lines(dl, line, glm::vec4(lo, hi), to, col_a(IM_COL32(110, 160, 205, 255), A), std::max(1.5f, 3.0f / V.mpp), 2.0f, ImVec2(0, 0), 0.0f, vb);
    }
    for (int pass = 0; pass < 2; ++pass)
        for (const MapRoad& r : M.roads) {
            const Style st = road_style(r.cls);
            const float w = wm::road_px(r.width_m, V.mpp, st.min_px * s, st.max_px * s);
            draw_lines(dl, r.p, r.box, to, col_a(pass == 0 ? st.casing : st.fill, A), pass == 0 ? w + 2.2f * s : w, 2.0f, ImVec2(0, 0), 0.0f, vb);
        }

    // ---- points of interest, labels ----
    std::vector<PoiPt> pts = M.pois;
    {
        glm::vec2 c; std::string nm; bool open_now = false;
        if (minigame_circle(c, nm, open_now)) {
            PoiPt q; q.kind = wm::Poi::Mission; q.name = nm; q.note = open_now ? "Step into the circle to race" : "A race is on"; q.xz = c; q.rank = 0;
            pts.push_back(q);
        }
    }
    if (M.wp_on) { PoiPt q; q.kind = wm::Poi::Waypoint; q.name = "Waypoint"; q.xz = M.wp; q.rank = 0; pts.push_back(q); }
    const int show_rank = V.mpp > 10.0f ? 0 : V.mpp > 5.0f ? 1 : V.mpp > 2.5f ? 3 : 9;
    const float ir = 11.0f * s;
    // hover: the nearest within reach of the cursor
    {
        float best = (pad ? 26.0f : 18.0f) * s;
        for (size_t i = 0; i < pts.size(); ++i) {
            if (pts[i].kind == wm::Poi::Travel && V.mpp > 8.0f) continue;
            const ImVec2 q = to(pts[i].xz);
            const float d = std::hypot(q.x - cursor.x, q.y - cursor.y);
            if (d < best) { best = d; hover_poi = int(i); }
        }
    }
    std::vector<wm::Label> labels;
    std::vector<int> label_of;
    const float lpx = 17.0f * s;
    for (size_t i = 0; i < pts.size(); ++i) {
        const PoiPt& p = pts[i];
        const ImVec2 q = to(p.xz);
        if (q.x < -40 || q.y < -40 || q.x > W + 40 || q.y > H + 40) continue;
        if (p.kind == wm::Poi::Travel) {
            if (V.mpp > 8.0f) continue;
            draw_icon(dl, p.kind, q, ir * 0.62f, A, fs);
        } else {
            draw_icon(dl, p.kind, q, p.kind == wm::Poi::Waypoint ? ir * 0.9f : ir, A, fs);
        }
        if (p.rank > show_rank && int(i) != hover_poi) continue;
        std::string up = p.name; for (char& ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        const ImVec2 ts = fs->CalcTextSizeA(lpx, 1e9f, 0.0f, up.c_str());
        const float lx = q.x + ir + 5.0f * s, ly = q.y - 0.5f * ts.y;
        labels.push_back({ glm::vec2(lx - 4.0f * s, ly - 2.0f * s), glm::vec2(lx + ts.x + 4.0f * s, ly + ts.y + 2.0f * s), int(i) == hover_poi ? -1 : p.rank });
        label_of.push_back(int(i));
    }
    wm::declutter(labels, 3.0f * s);
    for (size_t j = 0; j < labels.size(); ++j) {
        if (!labels[j].keep) continue;
        const PoiPt& p = pts[size_t(label_of[j])];
        std::string up = p.name; for (char& ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        const ImVec2 pa(labels[j].lo.x + 4.0f * s, labels[j].lo.y + 2.0f * s);
        // a halo: the text stays readable on any ground
        const ImU32 halo = col_a(IM_COL32(255, 255, 255, 200), A), ink = col_a(p.kind == wm::Poi::Travel ? IM_COL32(40, 44, 52, 255) : IM_COL32(24, 26, 32, 255), A);
        for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) if (dx || dy) dl->AddText(fs, lpx, ImVec2(pa.x + float(dx) * 1.3f * s, pa.y + float(dy) * 1.3f * s), halo, up.c_str());
        dl->AddText(fs, lpx, pa, ink, up.c_str());
    }
    // other players
    if (net_) for (const net::RemotePlayer& rp : net_->players()) {
        if (!rp.fresh) continue;
        const ImVec2 q = to(glm::vec2(rp.state.px, rp.state.pz));
        dl->AddCircleFilled(q, 7.0f * s, col_a(IM_COL32(10, 12, 16, 230), A), 16);
        dl->AddCircleFilled(q, 5.0f * s, col_a(IM_COL32(90, 220, 140, 255), A), 16);
        if (!rp.name.empty()) dl->AddText(fs, 15.0f * s, ImVec2(q.x + 9.0f * s, q.y - 8.0f * s), col_a(IM_COL32(20, 90, 50, 255), A), rp.name.c_str());
    }
    // the player: an arrow the way he looks
    if (home) {
        const ImVec2 q = to(me);
        const glm::vec2 fw(std::sin(player_.yaw), -std::cos(player_.yaw)), rr(-fw.y, fw.x);
        const float u = 12.0f * s;
        auto P = [&](float a, float b) { return ImVec2(q.x + fw.x * u * a + rr.x * u * b, q.y + fw.y * u * a + rr.y * u * b); };
        const float pulse = 0.5f + 0.5f * std::sin(M.open_t * 3.0f);
        dl->AddCircle(q, u * (1.6f + 0.5f * pulse), col_a(IM_COL32(120, 210, 255, 255), A * (0.7f - 0.5f * pulse)), 32, 2.0f * s);
        dl->AddQuadFilled(P(1.35f, 0), P(-0.9f, 0.95f), P(-0.45f, 0), P(-0.9f, -0.95f), col_a(IM_COL32(10, 12, 16, 240), A));
        dl->AddQuadFilled(P(1.1f, 0), P(-0.7f, 0.75f), P(-0.3f, 0), P(-0.7f, -0.75f), col_a(IM_COL32(120, 210, 255, 255), A));
    }

    // ---- what the cursor is on: a card; a click / A on a travel spot travels ----
    const bool can_travel = !pilot_flying();
    if (hover_poi >= 0) {
        const PoiPt& p = pts[size_t(hover_poi)];
        std::string up = p.name; for (char& ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        char line2[160] = "";
        if (home) {
            const float d = glm::distance(p.xz, me);
            if (d >= 1000.0f) std::snprintf(line2, sizeof(line2), "%.1f km away", double(d / 1000.0f)); else std::snprintf(line2, sizeof(line2), "%.0f m away", double(d));
        }
        std::string l3 = p.note;
        if (p.spot >= 0) l3 = can_travel ? (pad ? "A: TRAVEL HERE" : "CLICK: TRAVEL HERE") : "TRAVEL: LAND AND GET OUT FIRST";
        const ImVec2 q = to(p.xz);
        const ImVec2 t1 = fb->CalcTextSizeA(26.0f * s, 1e9f, 0.0f, up.c_str()), t2 = fs->CalcTextSizeA(17.0f * s, 1e9f, 0.0f, line2), t3 = fs->CalcTextSizeA(17.0f * s, 1e9f, 0.0f, l3.c_str());
        const float cw = std::max({ t1.x, t2.x, t3.x }) + 28.0f * s, ch = t1.y + t2.y + (l3.empty() ? 0.0f : t3.y + 4.0f * s) + 22.0f * s;
        ImVec2 c0(q.x + 18.0f * s, q.y - ch - 12.0f * s);
        if (c0.x + cw > W - 10.0f * s) c0.x = q.x - 18.0f * s - cw;
        if (c0.y < 10.0f * s) c0.y = q.y + 18.0f * s;
        dl->AddRectFilled(c0, ImVec2(c0.x + cw, c0.y + ch), col_a(IM_COL32(12, 14, 19, 235), A), 4.0f * s);
        dl->AddRectFilled(c0, ImVec2(c0.x + 4.0f * s, c0.y + ch), col_a(poi_colour(p.kind), A));
        dl->AddText(fb, 26.0f * s, ImVec2(c0.x + 16.0f * s, c0.y + 8.0f * s), col_a(IM_COL32(245, 247, 250, 255), A), up.c_str());
        dl->AddText(fs, 17.0f * s, ImVec2(c0.x + 16.0f * s, c0.y + 10.0f * s + t1.y), col_a(IM_COL32(176, 182, 192, 255), A), line2);
        if (!l3.empty()) dl->AddText(fs, 17.0f * s, ImVec2(c0.x + 16.0f * s, c0.y + 14.0f * s + t1.y + t2.y), col_a(p.spot >= 0 ? hud::kGood : IM_COL32(176, 182, 192, 255), A), l3.c_str());
    }
    if (M.open) {
        const bool click = !pad && M.pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !M.dragging;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) { M.pressed = false; M.dragging = false; }
        const bool press_a = pad && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false);
        const bool press_enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        if ((click || press_a || press_enter) && hover_poi >= 0 && pts[size_t(hover_poi)].spot >= 0 && can_travel) {
            const int sp = pts[size_t(hover_poi)].spot;
            map_set_open(false);
            if (menu_travel_to(sp)) log::infof("[map] travel to %s", spots[size_t(sp)].name.c_str());
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || (pad && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))) {
            const glm::vec2 w = wm::to_world(V, glm::vec2(cursor.x - mid.x, cursor.y - mid.y));
            if (M.wp_on && glm::length(glm::vec2(to(M.wp).x - cursor.x, to(M.wp).y - cursor.y)) < 18.0f * s) M.wp_on = false;
            else { M.wp_on = true; M.wp = w; log::infof("[map] waypoint at (%.0f, %.0f)", double(w.x), double(w.y)); }
        }
    }
    if (pad) {        // the controller's cross in the middle
        const ImU32 c = col_a(IM_COL32(20, 22, 28, 220), A);
        dl->AddLine(ImVec2(mid.x - 14.0f * s, mid.y), ImVec2(mid.x - 4.0f * s, mid.y), c, 2.0f * s); dl->AddLine(ImVec2(mid.x + 4.0f * s, mid.y), ImVec2(mid.x + 14.0f * s, mid.y), c, 2.0f * s);
        dl->AddLine(ImVec2(mid.x, mid.y - 14.0f * s), ImVec2(mid.x, mid.y - 4.0f * s), c, 2.0f * s); dl->AddLine(ImVec2(mid.x, mid.y + 4.0f * s), ImVec2(mid.x, mid.y + 14.0f * s), c, 2.0f * s);
    }

    // ---- the frame: title, compass and scale, legend, keys ----
    const ImU32 panel = col_a(IM_COL32(12, 14, 19, 220), A), white = col_a(IM_COL32(245, 247, 250, 255), A), dim = col_a(IM_COL32(176, 182, 192, 255), A);      // (the chrome: ui/hud_style.h; the map's own colours - roads, icons - stay)
    auto chrome = [&](ImVec2 p0, ImVec2 p1) { hud::panel(dl, p0, p1, s, A, IM_COL32(12, 14, 19, 210)); };
    {
        const ImVec2 p0(40.0f * s, 36.0f * s);
        const ImVec2 t = fb->CalcTextSizeA(44.0f * s, 1e9f, 0.0f, "MAP");
        chrome(ImVec2(p0.x - 16.0f * s, p0.y - 10.0f * s), ImVec2(p0.x + std::max(t.x, 300.0f * s) + 20.0f * s, p0.y + t.y + (home ? 40.0f : 60.0f) * s));
        dl->AddText(fb, 44.0f * s, p0, white, "MAP");
        char b[96];
        const glm::vec2 cw = wm::to_world(V, glm::vec2(cursor.x - mid.x, cursor.y - mid.y));
        std::snprintf(b, sizeof(b), "%s   %.0f E  %.0f S", net_ && !net_->players().empty() ? "THE WORLD GOES ON" : "GAME PAUSED", double(cw.x), double(cw.y));
        dl->AddText(fs, 16.0f * s, ImVec2(p0.x + 2.0f * s, p0.y + t.y + 8.0f * s), dim, b);
        if (!home) dl->AddText(fs, 16.0f * s, ImVec2(p0.x + 2.0f * s, p0.y + t.y + 30.0f * s), white, "YOU ARE FAR FROM THIS COUNTRY");
    }
    {   // the scale: a round number of metres about 160 px long, and north
        const float want = 160.0f * s * V.mpp;
        const float steps[] = { 10, 20, 50, 100, 200, 250, 500, 1000, 2000, 5000, 10000 };
        float m = steps[0]; for (float st : steps) if (st <= want) m = st;
        const float len = m / V.mpp;
        const ImVec2 q(W - 60.0f * s - len, H - 150.0f * s);
        chrome(ImVec2(q.x - 14.0f * s, q.y - 30.0f * s), ImVec2(W - 46.0f * s, q.y + 16.0f * s));
        dl->AddRectFilled(q, ImVec2(q.x + len, q.y + 3.0f * s), white);
        dl->AddRectFilled(q, ImVec2(q.x + 0.5f * len, q.y + 3.0f * s), col_a(IM_COL32(110, 116, 126, 255), A));
        char b[32];
        if (m >= 1000.0f) std::snprintf(b, sizeof(b), "%.0f KM", double(m / 1000.0f)); else std::snprintf(b, sizeof(b), "%.0f M", double(m));
        dl->AddText(fs, 16.0f * s, ImVec2(q.x, q.y - 24.0f * s), white, b);
        const ImVec2 n(W - 80.0f * s, 70.0f * s);
        dl->AddCircleFilled(n, 26.0f * s, panel, 32);
        dl->AddCircle(n, 26.0f * s, col_a(hud::kLine, A), 32, 1.0f * s);
        dl->AddTriangleFilled(ImVec2(n.x, n.y - 20.0f * s), ImVec2(n.x + 8.0f * s, n.y + 2.0f * s), ImVec2(n.x - 8.0f * s, n.y + 2.0f * s), white);
        dl->AddTriangleFilled(ImVec2(n.x, n.y + 20.0f * s), ImVec2(n.x + 8.0f * s, n.y - 2.0f * s), ImVec2(n.x - 8.0f * s, n.y - 2.0f * s), col_a(IM_COL32(110, 116, 126, 255), A));
        const ImVec2 ts = fs->CalcTextSizeA(16.0f * s, 1e9f, 0.0f, "N");
        dl->AddText(fs, 16.0f * s, ImVec2(n.x - 0.5f * ts.x, n.y - 46.0f * s), white, "N");
    }
    {   // the legend: what is on the map
        static const wm::Poi kinds[] = { wm::Poi::Castle, wm::Poi::Town, wm::Poi::Fuel, wm::Poi::BeachBar, wm::Poi::DirtTrack, wm::Poi::Airfield,
                                         wm::Poi::Launch, wm::Poi::Power, wm::Poi::Hospital, wm::Poi::Quarry, wm::Poi::Depot, wm::Poi::Tower,
                                         wm::Poi::Parking, wm::Poi::Travel, wm::Poi::Mission, wm::Poi::Waypoint };
        static const std::pair<wm::RoadClass, const char*> roads[] = { { wm::RoadClass::Highway, "Highway" }, { wm::RoadClass::Lane, "Lane" },
                                                                        { wm::RoadClass::Dirt, "Dirt road" }, { wm::RoadClass::RaceTrack, "Race track" } };
        const float row = 25.0f * s, x0 = 40.0f * s;
        const int n = int(sizeof(kinds) / sizeof(kinds[0])), nr = int(sizeof(roads) / sizeof(roads[0]));
        const float h = row * float(n / 2 + nr / 2 + 1) + 40.0f * s, w = 380.0f * s;
        const float y0 = H - 40.0f * s - h;
        chrome(ImVec2(x0 - 16.0f * s, y0), ImVec2(x0 + w, y0 + h));
        hud::spaced(dl, fs, 15.0f * s, ImVec2(x0, y0 + 11.0f * s), dim, "LEGEND", A);
        for (int i = 0; i < n; ++i) {
            const float x = x0 + float(i % 2) * 190.0f * s, y = y0 + 40.0f * s + row * float(i / 2);
            draw_icon(dl, kinds[i], ImVec2(x + 10.0f * s, y + 9.0f * s), (kinds[i] == wm::Poi::Travel ? 6.5f : 9.0f) * s, A, fs);
            dl->AddText(fs, 16.0f * s, ImVec2(x + 28.0f * s, y), white, wm::poi_legend(kinds[i]));
        }
        for (int i = 0; i < nr; ++i) {
            const float x = x0 + float(i % 2) * 190.0f * s, y = y0 + 40.0f * s + row * float(n / 2 + i / 2);
            const Style st = road_style(roads[i].first);
            dl->AddLine(ImVec2(x, y + 9.0f * s), ImVec2(x + 22.0f * s, y + 9.0f * s), col_a(st.casing, A), 7.0f * s);
            dl->AddLine(ImVec2(x + 1.0f * s, y + 9.0f * s), ImVec2(x + 21.0f * s, y + 9.0f * s), col_a(st.fill, A), 4.5f * s);
            dl->AddText(fs, 16.0f * s, ImVec2(x + 28.0f * s, y), white, roads[i].second);
        }
    }
    {   // the keys of the device last touched
        const char* t = pad ? "LEFT STICK  MOVE     RIGHT STICK / TRIGGERS  ZOOM     A  TRAVEL     X  WAYPOINT     Y  YOU     B  CLOSE"
                            : "DRAG  MOVE     WHEEL  ZOOM     CLICK A SPOT  TRAVEL     RIGHT CLICK  WAYPOINT     SPACE  YOU     M / ESC  CLOSE";
        const ImVec2 ts = fs->CalcTextSizeA(15.0f * s, 1e9f, 0.0f, t);
        const ImVec2 p(0.5f * (W - ts.x), H - 34.0f * s);
        chrome(ImVec2(p.x - 16.0f * s, p.y - 8.0f * s), ImVec2(p.x + ts.x + 16.0f * s, p.y + ts.y + 8.0f * s));
        dl->AddText(fs, 15.0f * s, p, dim, t);
    }
}

}  // namespace vibe
