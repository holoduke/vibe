// World bring-up: init_world() builds the level brushes + cube/cylinder
// meshes, loads the heightmap, places grass, and spawns the Jolt static
// bodies. The subsystems that used to share this file were split out:
//   - terrain_resources.cpp  (sculpt/height/CLOD/shadow-bake/aux textures)
//   - world_textures.cpp     (texture array, skybox, material baking)
//   - props.cpp              (viewmodel, spacejet, doors, box spawning)
//   - world_render.cpp       (compute_frame_view + the raster render passes)

#include "engine/vk_engine/internal.h"
#include "engine/place_package.h"      // (the chapel: a place package)
#include "engine/world_places.h"
#include "engine/loader.h"
#include "engine/world_props.h"
#include "engine/grass.h"
#include "engine/terrain.h"
#include "engine/water_course.h"
#include "engine/highway.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/texture.h"
#include "engine/static_cells.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <fstream>
#include <iterator>
#include <vector>

namespace vibe {
void process_memory_mb(double& working, double& committed);   // (mem_log.cpp)
extern size_t g_hw_bridge_col_begin, g_hw_bridge_col_end;      // (bridges.cpp)
extern std::vector<glm::vec3> g_hw_deck_tris;      // (bridges.cpp: the road bridges' decks and parapets as triangles)

void VulkanEngine::init_world() {
    // VIBE_LOG_INIT=1: how long each top-level block of this function took ("[world-step] line ...", over 30 ms).
    auto wtm_ = [t_prev = std::chrono::steady_clock::now()](int line) mutable {
        static const bool li = std::getenv("VIBE_LOG_INIT") != nullptr;
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - t_prev).count();
        t_prev = now;
        if (li && ms > 30.0) log::infof("[world-step] up to line %d: %.0f ms", line, ms);
        loader::pump();          // (the loading screen keeps moving between the blocks: engine/loader.h)
        // VIBE_LOG_MEM=1: the steps that commit 40 MB or more of RAM
        static const bool lm = std::getenv("VIBE_LOG_MEM") != nullptr;
        static double prev_pv = -1.0;
        if (lm) {
            double ws = 0.0, pv = 0.0;
            process_memory_mb(ws, pv);
            if (prev_pv >= 0.0 && std::abs(pv - prev_pv) >= 40.0)
                log::infof("[world-step] up to line %d: ram committed %+.0f MB (now %.0f MB, %.0f MB in use)", line, pv - prev_pv, pv, ws);
            prev_pv = pv;
        }
    };
#define WTM() wtm_(__LINE__)
    // load_settings() runs AFTER init_world, but world generation (road
    // levelling, vegetation / rock / scatter placement) depends on the
    // water level and terrain bands. Peek those keys from the cfg now -
    // with the defaults (water 2 m vs the saved 20.9 m) trees were placed
    // in the lake.
    {
        std::ifstream sf(kSettingsPath);
        std::string line;
        while (std::getline(sf, line)) {
            auto eq = line.find(" = ");
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            float v = 0.0f;
            try { v = std::stof(line.substr(eq + 3)); } catch (...) { continue; }
            if (k == "water_level") rt_.water_level = v;
            else if (k == "terrain_h_dirt_rock_start") rt_.terrain_h_dirt_rock_start = v;
            else if (k == "terrain_h_rock_snow_start") rt_.terrain_h_rock_snow_start = v;
            else if (k == "terrain_heightmap_scale") rt_.terrain_heightmap_scale = int(v);
        }
    } WTM();
    cube_mesh_ = create_cube_mesh(device_, allocator_, graphics_queue_, graphics_queue_family_);
    cylinder_mesh_ = create_cylinder_mesh(device_, allocator_,
                                          graphics_queue_, graphics_queue_family_);
    world_ = game::make_arena();
    log::infof("world: %u brushes", static_cast<unsigned>(world_.brushes.size()));
    // Brush model matrices are baked later, AFTER the plateau y-lift
    // below — building them here would cache un-lifted centers and the
    // castle would render 22 m under the terrain (invisible).

    // Procedural terrain: generated first so the castle can be lifted to
    // sit on the plateau height. Phase 1 is non-streaming — one big mesh
    // (~1km²). See docs/terrain_plan.md for streaming/LOD/sculpt phases.
    {
        HeightmapParams hp{};
        // Two constraints that fight each other:
        //   1. chunk_cells must be divisible by every LOD stride (1, 2, 4, 8)
        //      so the stride-N index loop covers every cell — otherwise the
        //      lower-LOD index buffers leave a strip of cells uncovered at
        //      the chunk's right/bottom edge → visible square seams.
        //   2. Jolt's HeightFieldShape needs sample_count divisible by
        //      block_size in [2, 8].
        //
        // chunk_cells / 8 means dim is divisible by 8 → sample_count = dim+1
        // is odd → Jolt fails. Resolution: pick dim = 2048 cells (=32×64),
        // chunk_cells = 64 (divisible by all four strides), and feed Jolt a
        // 2048×2048 sub-grid by truncating the last row/col of the 2049²
        // heightmap. The visual mesh uses the full 2049² so the world edge
        // stays continuous. Jolt loses one cell-width at the world edge —
        // invisible since the player can't reach the world boundary.
        // Heightmap resolution scale — the user can pick higher density
        // via the Terrain settings menu. Defaults to 1× = the baseline
        // 2048-cell grid. Higher values keep the world extent the same
        // (cell shrinks proportionally) so castle/grass/spawn positions
        // are unaffected.
        const int hres = std::max(1, std::min(4, rt_.terrain_heightmap_scale));
        hp.dim = 2048 * hres;
        hp.cell_size = 1.0f / static_cast<float>(hres);
        hp.height_scale = 140.0f;
        // Plateau: tight extent (just past castle outer wall) + a
        // generous blend zone so the FBM ramps in smoothly. Without
        // the long blend the procedural mountains (±60 m peaks)
        // popped up immediately past the wall and looked super-spiky
        // — the blend gives the player a "settled-into-the-hills"
        // approach instead.
        hp.plateau_extent = glm::vec2(11.5f, 11.5f);
        hp.plateau_height = 22.0f;
        init_sites(); WTM();                    // (sites.cpp: needs the water level, and must be known before any ground height is asked for)
        highway::build(rt_.water_level); WTM();           // (engine/highway.h: the coast road; the ground's height includes its shelf from here on)
        { const glm::vec4 tb = highway::tightest_bend(); log::infof("highway: tightest bend: radius %.0f m at (%.1f, %.1f, %.1f)", double(tb.w), double(tb.x), double(tb.y), double(tb.z)); }
        log::infof("highway: the course is %.0f m round", double(highway::course_length()));
        {
            float sl = 0.0f, slo = 0.0f, shi = 0.0f, sst = 0.0f; int sli = 0;
            if (highway::south_highway(sl, slo, shi, sst, sli))
                log::infof("highway: the south highway (line %d): %.0f m, heights %.1f .. %.1f m, steepest %.1f %%", sli, double(sl), double(slo), double(shi), double(sst) * 100.0);
        }
        if (const highway::Junction& jn = highway::junction(); jn.on)
            log::infof("highway: junction at (%.1f, %.1f, %.1f), the lane leaves (%.3f, %.3f); its heights 0..56 m: %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f", double(jn.j.x), double(jn.hs[0]), double(jn.j.y), double(jn.w.x), double(jn.w.y),
                       double(jn.hs[0]), double(jn.hs[1]), double(jn.hs[2]), double(jn.hs[3]), double(jn.hs[4]), double(jn.hs[5]), double(jn.hs[6]), double(jn.hs[7]));
        for (const highway::Junction& jn : highway::junctions())
            if (jn.kind == highway::Junction::kMouth)
                log::infof(jn.tag == highway::Junction::kTagLaunch ? "highway: a mouth (the launch site's road) at (%.1f, %.1f, %.1f), leaving (%.3f, %.3f)" : "highway: a mouth (the airfield's road) at (%.1f, %.1f, %.1f), leaving (%.3f, %.3f)", double(jn.j.x), double(jn.hs[0]), double(jn.j.y), double(jn.w.x), double(jn.w.y));
        for (float m : { 0.0f, 1500.0f, 3000.0f, 4500.0f, 6000.0f, 7500.0f, 9000.0f, 10500.0f, 12000.0f }) {
            glm::vec3 hp; glm::vec2 hd;
            if (highway::point_along(m, hp, hd)) log::infof("highway: %+.0f m along: (%.1f, %.1f, %.1f) heading (%.2f, %.2f)", double(m), double(hp.x), double(hp.y), double(hp.z), double(hd.x), double(hd.y));
        } WTM();
        hp.water_level    = rt_.water_level;
        hp.plateau_blend  = 20.0f;
        hp.frequency      = 0.0014f;
        // ALWAYS use the value-noise FBM (generate_heightmap_raymarch),
        // regardless of whether the game starts in mesh or raymarch
        // mode. Rationale:
        //   * The raymarch shader evaluates this same FBM in-shader and
        //     adds sampleHeightDelta = (current в€’ baseline). The
        //     baseline MUST be this FBM or, after a runtime mesh→
        //     raymarch toggle, the delta becomes a difference of two
        //     unrelated noise fields layered on the shader FBM →
        //     "way too spikey" terrain (the exact reported bug).
        //   * mesh / physics / grass / BLAS now all share ONE surface,
        //     so toggling modes is seamless and the world is
        //     consistent — and the planned near-distance displacement-
        //     LOD work needs the mesh to be this same FBM anyway.
        // (The FastNoiseLite generator was removed.)
        Heightmap hm = generate_heightmap_raymarch(hp);
        bool sculpt_loaded = false;
        // Capture procedural baseline NOW (before any disk-overlay
        // load). The raymarch shader's heightmap-delta texture is
        // computed as `current - baseline` so sculpt edits + disk
        // overlays show up in raymarch as well as in the rasterised
        // mesh. If we captured baseline after the load, delta would
        // always be 0 for the loaded slice and raymarch would still
        // show the procedural surface.
        terrain_baseline_heights_ = hm.heights;
        // If the user has saved a sculpt-edited heightmap (via the
        // Terrain → Save heightmap button), load it now and overwrite
        // the procedurally-generated one. Validates dim+cell match
        // so a heightmap saved at 2048×1m doesn't mis-load on a
        // 4096×0.5m level.
        {
            std::ifstream hf("assets/level1_heights.bin", std::ios::binary);
            if (hf.is_open()) {
                int32_t fdim = 0;
                float fcell = 0.0f, fox = 0.0f, foz = 0.0f;
                hf.read(reinterpret_cast<char*>(&fdim), sizeof(fdim));
                hf.read(reinterpret_cast<char*>(&fcell), sizeof(fcell));
                hf.read(reinterpret_cast<char*>(&fox), sizeof(fox));
                hf.read(reinterpret_cast<char*>(&foz), sizeof(foz));
                if (fdim == hm.dim &&
                    std::abs(fcell - hm.cell) < 1e-4f &&
                    std::abs(fox - hm.origin_x) < 1e-2f &&
                    std::abs(foz - hm.origin_z) < 1e-2f) {
                    size_t n = static_cast<size_t>(hm.width()) *
                               static_cast<size_t>(hm.height());
                    hf.read(reinterpret_cast<char*>(hm.heights.data()),
                            n * sizeof(float));
                    log::infof("[terrain] loaded sculpted heightmap "
                               "(%zu cells)", n);
                    sculpt_loaded = true;
                } else if (fdim > 0 && fcell > 0.0f &&
                           std::abs(float(fdim) * fcell - float(hm.dim) * hm.cell) < 1e-2f &&
                           std::abs(fox - hm.origin_x) < 1e-2f &&
                           std::abs(foz - hm.origin_z) < 1e-2f &&
                           (fdim % hm.dim == 0 || hm.dim % fdim == 0)) {
                    // Same world square, different heightmap scale. Keep
                    // the sculpt as an EDIT: delta = saved - procedural
                    // baseline at the saved grid, resampled onto the
                    // current grid and added to this grid's baseline. The
                    // FBM is evaluated at world positions, so the coarse
                    // grid's samples coincide with every r-th fine sample
                    // and the fine procedural detail survives an upscale.
                    const int SW = fdim + 1, DW = hm.dim + 1;
                    std::vector<float> saved(size_t(SW) * SW);
                    hf.read(reinterpret_cast<char*>(saved.data()), saved.size() * sizeof(float));
                    if (hf) {
                        if (fdim < hm.dim) {
                            const int r = hm.dim / fdim;
                            std::vector<float> delta(saved.size());
                            for (int z = 0; z < SW; ++z)
                                for (int x = 0; x < SW; ++x)
                                    delta[size_t(z) * SW + x] = saved[size_t(z) * SW + x] -
                                        hm.heights[size_t(z * r) * DW + size_t(x * r)];
                            // Catmull-Rom (bicubic, interpolating, C1): a bilinear
                            // upsample kept a crease along every old 1 m cell edge -
                            // visible as hard lines in the shading and RT shadows.
                            const float inv = 1.0f / float(r);
                            auto cr = [](float t, float w[4]) {
                                const float t2 = t * t, t3 = t2 * t;
                                w[0] = -0.5f * t3 + t2 - 0.5f * t;
                                w[1] =  1.5f * t3 - 2.5f * t2 + 1.0f;
                                w[2] = -1.5f * t3 + 2.0f * t2 + 0.5f * t;
                                w[3] =  0.5f * t3 - 0.5f * t2;
                            };
                            std::vector<float> rowbuf(size_t(SW) * DW);   // x-upsampled rows
                            for (int z = 0; z < SW; ++z) {
                                for (int x = 0; x < DW; ++x) {
                                    const int x0 = std::min(x / r, fdim - 1);
                                    float w[4]; cr(float(x - x0 * r) * inv, w);
                                    float s = 0.0f;
                                    for (int k = 0; k < 4; ++k)
                                        s += w[k] * delta[size_t(z) * SW + std::clamp(x0 - 1 + k, 0, SW - 1)];
                                    rowbuf[size_t(z) * DW + x] = s;
                                }
                            }
                            for (int z = 0; z < DW; ++z) {
                                const int z0 = std::min(z / r, fdim - 1);
                                float w[4]; cr(float(z - z0 * r) * inv, w);
                                const float* rows[4];
                                for (int k = 0; k < 4; ++k)
                                    rows[k] = &rowbuf[size_t(std::clamp(z0 - 1 + k, 0, SW - 1)) * DW];
                                for (int x = 0; x < DW; ++x)
                                    hm.heights[size_t(z) * DW + x] +=
                                        w[0] * rows[0][x] + w[1] * rows[1][x] + w[2] * rows[2][x] + w[3] * rows[3][x];
                            }
                        } else {
                            const int r = fdim / hm.dim;
                            for (int z = 0; z < DW; ++z)
                                for (int x = 0; x < DW; ++x)
                                    hm.heights[size_t(z) * DW + x] = saved[size_t(z * r) * SW + size_t(x * r)];
                        }
                        log::infof("[terrain] loaded sculpted heightmap %dx -> %dx (resampled)",
                                   fdim, hm.dim);
                        sculpt_loaded = true;
                    } else {
                        log::warnf("[terrain] saved heightmap truncated - ignoring");
                    }
                } else {
                    log::warnf("[terrain] saved heightmap dim/cell mismatch "
                               "— ignoring (saved %dx %.3fm, want %dx %.3fm)",
                               fdim, fcell, hm.dim, hm.cell);
                }
            }
        } WTM();
        // A saved sculpt holds whole heights: where the river now runs it would put the old
        // ground back. Cut the river into what was loaded (it leaves alone what is already
        // at or under its bed and banks).
        if (sculpt_loaded) {
            const int DW = hm.dim + 1;
            const int x0 = std::clamp(int((-90.0f - hm.origin_x) / hm.cell), 0, DW - 1);
            const int z0 = std::clamp(int((-115.0f - hm.origin_z) / hm.cell), 0, DW - 1);
            const int z1 = std::clamp(int((785.0f - hm.origin_z) / hm.cell) + 1, 0, DW - 1);
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x < DW; ++x) {
                    float& h = hm.heights[size_t(z) * DW + x];
                    h = world_river_cut(h, hm.origin_x + float(x) * hm.cell, hm.origin_z + float(z) * hm.cell, rt_.water_level);
                }
        } WTM();
        // The stream (engine/water_course.h): laid out over the ground as it now is (a saved
        // sculpt included - laid out over the bare formula it floated metres above sculpted
        // ground), then its channel cut into these heights AND into the baseline by the same
        // rule: the shader carves the formula (rm_world_h) and adds (ground - baseline).
        {
            const int DW = hm.dim + 1;
            // (the courses are the level's data: assets/world/home.streams)
            std::vector<wc::CourseDef> courses;
            {
                std::ifstream sf("assets/world/home.streams", std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
                std::string err;
                courses = wc::parse_courses(text, &err);
                if (!err.empty()) log::infof("[stream] assets/world/home.streams - lines not read:\n%s", err.c_str());
                if (!sf.is_open()) log::infof("[stream] assets/world/home.streams not found: no streams");
            }
            wc::build_streams(courses, rt_.water_level, [&](float x, float z) {
                return (std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? hm.sample_world(x, z) : world_ground_height_natural(x, z, rt_.water_level, 9);
            }, [wl = rt_.water_level](float x, float z) { return wl + water_level_off(x, z); });      // (it ends at the river's level where it meets it: the river falls - water_fx.cpp)
            const wc::Course& st = wc::stream(rt_.water_level);
            const bool base_ok = terrain_baseline_heights_.size() == hm.heights.size();
            // VIBE_LOG_CUT=x0,z0,x1,z1: the ground along that line every 2 m - before the stream's
            // carve, after it, and the stream there (distance, surface) - to find which term of the
            // ground makes a step (the 2026-11-27 wall in the mountain north of the stream).
            std::vector<float> pre_stream;
            if (std::getenv("VIBE_LOG_CUT")) pre_stream = hm.heights;
            // EVERY CELL ONCE. The carve is not idempotent (the rounding where the bank meets the
            // land takes a little off each time), and the padded boxes overlap - most where the
            // course bends back on itself: a cell in three boxes was carved three times, and the
            // grid (the grass's roots, physics) lay up to 0.9 m under the drawn ground, which the
            // shader carves once (2026-11-27, the owner's "the grass is inside the terrain").
            if (!st.box.empty()) {
                glm::vec4 U(1e9f, 1e9f, -1e9f, -1e9f);
                for (const glm::vec4& B : st.box) U = glm::vec4(std::min(U.x, B.x), std::min(U.y, B.y), std::max(U.z, B.z), std::max(U.w, B.w));
                const int bx0 = std::clamp(int((U.x - hm.origin_x) / hm.cell), 0, DW - 1), bx1 = std::clamp(int((U.z - hm.origin_x) / hm.cell) + 1, 0, DW - 1);
                const int bz0 = std::clamp(int((U.y - hm.origin_z) / hm.cell), 0, DW - 1), bz1 = std::clamp(int((U.w - hm.origin_z) / hm.cell) + 1, 0, DW - 1);
                for (int z = bz0; z <= bz1; ++z)
                    for (int x = bx0; x <= bx1; ++x) {
                        const glm::vec2 p(hm.origin_x + float(x) * hm.cell, hm.origin_z + float(z) * hm.cell);
                        bool in = false;
                        for (const glm::vec4& B : st.box)
                            if (p.x >= B.x - hm.cell && p.x <= B.z + hm.cell && p.y >= B.y - hm.cell && p.y <= B.w + hm.cell) { in = true; break; }
                        if (!in) continue;
                        const size_t i = size_t(z) * DW + x;
                        hm.heights[i] = wc::carve(st, hm.heights[i], p);
                        if (base_ok) terrain_baseline_heights_[i] = wc::carve(st, terrain_baseline_heights_[i], p);
                    }
            }
            if (const char* lc = std::getenv("VIBE_LOG_CUT")) {
                float x0 = 530.0f, z0 = 40.0f, x1 = 530.0f, z1 = 160.0f;
                std::sscanf(lc, "%f,%f,%f,%f", &x0, &z0, &x1, &z1);
                std::swap(hm.heights, pre_stream);
                std::vector<float> before;
                const float len = std::hypot(x1 - x0, z1 - z0);
                for (float s = 0.0f; s <= len; s += 2.0f) { const float u = s / std::max(len, 1e-3f); before.push_back(hm.sample_world(x0 + (x1 - x0) * u, z0 + (z1 - z0) * u)); }
                // (with a 5th number, a grid step: the ground before the stream over the box x0..x1, z0..z1 too)
                float gs = 0.0f;
                if (std::sscanf(lc, "%*f,%*f,%*f,%*f,%f", &gs) == 1 && gs > 0.5f)
                    for (float z = z0; z <= z1 + 0.1f; z += gs) {
                        std::string row; char b[16];
                        for (float x = x0; x <= x1 + 0.1f; x += gs) { std::snprintf(b, sizeof(b), "%6.1f", double(hm.sample_world(x, z))); row += b; }
                        log::infof("[cut] grid z %5.0f:%s", double(z), row.c_str());
                    }
                std::swap(hm.heights, pre_stream);
                size_t j = 0;
                for (float s = 0.0f; s <= len; s += 2.0f, ++j) {
                    const float u = s / std::max(len, 1e-3f);
                    const glm::vec2 p(x0 + (x1 - x0) * u, z0 + (z1 - z0) * u);
                    const wc::At A = wc::at(st, p);
                    log::infof("[cut] (%.0f, %.0f): ground before the stream %.2f, after %.2f, formula %.2f; stream %s dist %.1f surface %.2f",
                               double(p.x), double(p.y), double(before[j]), double(hm.sample_world(p.x, p.y)), double(world_ground_height_natural(p.x, p.y, rt_.water_level, 9)),
                               A.on ? "on" : "off", double(A.dist), double(A.surf));
                }
                pre_stream.clear();
            }
            // VIBE_LOG_STREAM_BANKS=1: walk the course every 2 m and look at both edges of the water's
            // footprint (wet_reach): the ground there must stand at or above the surface, else the water
            // ends in the footprint's straight line instead of on a bank. Logs each violation.
            if (std::getenv("VIBE_LOG_STREAM_BANKS") && st.ok) {
                int bad = 0, n = 0;
                for (size_t k = 0; k + 1 < st.pts.size(); ++k) {
                    if (!wc::joined(st, int(k))) continue;
                    const glm::vec2 a(st.pts[k]), b(st.pts[k + 1]);
                    const float L = glm::distance(a, b);
                    for (float s = 0.0f; s < L; s += 2.0f) {
                        const glm::vec2 c = a + (b - a) * (s / std::max(L, 1e-3f));
                        const wc::At A0 = wc::at(st, c);
                        if (!A0.on) continue;
                        const glm::vec2 nrm(-A0.dir.y, A0.dir.x);
                        for (float side : { -1.0f, 1.0f }) {
                            const glm::vec2 p = c + nrm * (side * (wc::wet_reach(A0) - 0.05f));
                            const wc::At A = wc::at(st, p);
                            if (!A.on || A.dist > wc::wet_reach(A)) continue;
                            if (std::abs(p.x) >= 1020.0f || std::abs(p.y) >= 1020.0f) continue;
                            const float g = hm.sample_world(p.x, p.y);
                            ++n;
                            if (g < A.surf - 0.01f) {
                                ++bad;
                                if (bad <= 40) log::infof("[stream banks] seg %zu at (%.1f, %.1f) side %+.0f: ground %.2f under the surface %.2f by %.2f m (reach %.2f m, dist %.2f; carve of it %.2f; mouth %.2f)",
                                                          k, double(p.x), double(p.y), double(side), double(g), double(A.surf), double(A.surf - g), double(wc::wet_reach(A)),
                                                          double(A.dist), double(wc::carve(st, g, p)), double(st.pts[size_t(A.last)].z));
                            }
                        }
                    }
                }
                log::infof("[stream banks] %d of %d footprint-edge samples have ground under the water", bad, n);
                // ... and over the ground grid itself: cells in the last 0.3 m of the footprint (the bank rises out of the water 0.35 m before it) with ground
                // under the surface (an edge that is the footprint's line), and SEAMS - two neighbouring wet
                // cells whose nearest course segments are not neighbours and whose surfaces differ (a bend's
                // two arms meeting: the water steps along the line between them).
                int edge_bad = 0, seam = 0;
                for (const glm::vec4& B : st.box) {
                    const int bx0 = std::clamp(int((B.x - hm.origin_x) / hm.cell), 0, DW - 2), bx1 = std::clamp(int((B.z - hm.origin_x) / hm.cell), 0, DW - 2);
                    const int bz0 = std::clamp(int((B.y - hm.origin_z) / hm.cell), 0, DW - 1), bz1 = std::clamp(int((B.w - hm.origin_z) / hm.cell), 0, DW - 1);
                    for (int z = bz0; z <= bz1; ++z)
                        for (int x = bx0; x <= bx1; ++x) {
                            const glm::vec2 p(hm.origin_x + float(x) * hm.cell, hm.origin_z + float(z) * hm.cell), q = p + glm::vec2(hm.cell, 0.0f);
                            const wc::At A = wc::at(st, p), Q = wc::at(st, q);
                            if (!A.on) continue;
                            const float g = hm.heights[size_t(z) * DW + x], gq = hm.heights[size_t(z) * DW + x + 1];
                            const bool wet = A.dist < wc::wet_reach(A) && g < A.surf, wetq = Q.on && Q.dist < wc::wet_reach(Q) && gq < Q.surf;
                            if (wet && A.dist > wc::wet_reach(A) - 0.3f) { if (++edge_bad <= 10) log::infof("[stream banks] footprint edge in the water at (%.1f, %.1f) seg %.1f: ground %.2f surface %.2f", double(p.x), double(p.y), double(A.seg), double(g), double(A.surf)); }
                            if (wet && wetq && std::abs(A.seg - Q.seg) > 1.5f && std::abs(A.surf - Q.surf) > 0.05f) { if (++seam <= 10) log::infof("[stream banks] seam at (%.1f, %.1f): segs %.1f / %.1f, surfaces %.2f / %.2f", double(p.x), double(p.y), double(A.seg), double(Q.seg), double(A.surf), double(Q.surf)); }
                        }
                }
                log::infof("[stream banks] grid: %d footprint-edge cells in the water, %d seam cells", edge_bad, seam);
            }
        } WTM();
        // The airfield's terrace inside the home tile (engine/airfield.h): the shader makes it
        // from the formula (wm_airfield) and adds (ground - baseline) from the bake, so it is cut
        // into both, by the same rule - as a road's shelf below. (Before the shelf: the formula
        // has the terrace inside the road.)
        {
            const int Wv = hm.width();
            const bool base_ok = terrain_baseline_heights_.size() == hm.heights.size();
            size_t cut = 0;
            const places::Registry& PL = places::home();
            const uint32_t af_tag = PL.tag("airfield");
            const int x0 = std::max(0, int((airfield::kBox[0] - hm.origin_x) / hm.cell)), x1 = std::min(Wv - 1, int((airfield::kBox[2] - hm.origin_x) / hm.cell) + 1);
            const int z0 = std::max(0, int((airfield::kBox[1] - hm.origin_z) / hm.cell)), z1 = std::min(Wv - 1, int((airfield::kBox[3] - hm.origin_z) / hm.cell) + 1);
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const size_t k = size_t(z) * Wv + x;
                    const float wx = hm.origin_x + float(x) * hm.cell, wz = hm.origin_z + float(z) * hm.cell;
                    // (the airfield's ground shapes: assets/world/home.places, tag `airfield` - engine/world_places.h)
                    const float nh = PL.ground(hm.heights[k], wx, wz, 0u, af_tag);
                    if (nh != hm.heights[k]) { hm.heights[k] = nh; ++cut; }
                    if (base_ok) terrain_baseline_heights_[k] = PL.ground(terrain_baseline_heights_[k], wx, wz, 0u, af_tag);
                }
            log::infof("[airfield] its terrace cut into %zu cells of the home tile", cut);
        } WTM();
        // The sandstone quarry (engine/quarry.h): its pit, benches, ramp and yard, the same way.
        {
            const int Wv = hm.width();
            const bool base_ok = terrain_baseline_heights_.size() == hm.heights.size();
            size_t cut = 0;
            const uint32_t qr_tag = places::home().tag("quarry");
            const int x0 = std::max(0, int((quarry::kBox[0] - hm.origin_x) / hm.cell)), x1 = std::min(Wv - 1, int((quarry::kBox[2] - hm.origin_x) / hm.cell) + 1);
            const int z0 = std::max(0, int((quarry::kBox[1] - hm.origin_z) / hm.cell)), z1 = std::min(Wv - 1, int((quarry::kBox[3] - hm.origin_z) / hm.cell) + 1);
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const size_t k = size_t(z) * Wv + x;
                    const float wx = hm.origin_x + float(x) * hm.cell, wz = hm.origin_z + float(z) * hm.cell;
                    // (the quarry's ground: assets/world/home.places, tag `quarry` - a `ground feature`)
                    const float nh = places::home().ground(hm.heights[k], wx, wz, 0u, qr_tag);
                    if (nh != hm.heights[k]) { hm.heights[k] = nh; ++cut; }
                    if (base_ok) terrain_baseline_heights_[k] = places::home().ground(terrain_baseline_heights_[k], wx, wz, 0u, qr_tag);
                }
            log::infof("[quarry] its pit and yard cut into %zu cells of the home tile (%.2f m a cell)", cut, double(hm.cell));
        } WTM();
        // A road's shelf inside the home tile (the castle lane: engine/highway.h). The tile's
        // ground is these baked heights, so the shelf is cut into them - and into the BASELINE
        // by the same rule: the shader makes the shelf itself from the road's field
        // (rm_highway) and adds (ground - baseline) from the bake. Cut into the ground only,
        // the shelf would be there twice.
        // It is done HERE, after a saved sculpt has been taken in. (First it was done before
        // the baseline was taken, ahead of the load: the saved heights - the land as it was
        // sculpted, with no road in it - then came back as a difference from a baseline that
        // had the road, and took the shelf out again: the lane was level outside the home
        // tile and followed the bare hillside inside it, with its stones in the air.)
        {
            const int Wv = hm.width();
            size_t cut = 0;
            const bool base_ok = terrain_baseline_heights_.size() == hm.heights.size();
            for (int li = 0; li < highway::line_count(); ++li) {
                const std::vector<glm::vec3>& P = highway::line_points(li);
                // (a cut track's banks reach as far as the field: cut_track.h carve)
                const float reach = (std::abs(highway::line_width(li) - highway::kCutK) < 0.005f ? highway::kFieldMaxD : highway::kBlend) * highway::line_width(li) + 2.0f;
                glm::vec2 lo(1e9f), hi(-1e9f);
                for (const glm::vec3& p : P) if (std::abs(p.x) < 1040.0f && std::abs(p.z) < 1040.0f) { lo = glm::min(lo, glm::vec2(p.x, p.z)); hi = glm::max(hi, glm::vec2(p.x, p.z)); }
                if (hi.x < lo.x) continue;
                const int x0 = std::max(0, int((lo.x - reach - hm.origin_x) / hm.cell)), x1 = std::min(Wv - 1, int((hi.x + reach - hm.origin_x) / hm.cell) + 1);
                const int z0 = std::max(0, int((lo.y - reach - hm.origin_z) / hm.cell)), z1 = std::min(Wv - 1, int((hi.y + reach - hm.origin_z) / hm.cell) + 1);
                // (each cell by itself: the rows side by side on the workers - it was half a second of start-up)
                std::atomic<size_t> cut_n{0};
                jobs::parallel_for(z1 - z0 + 1, 16, [&](int r0, int r1) {
                    size_t c = 0;
                    for (int z = z0 + r0; z < z0 + r1; ++z)
                        for (int x = x0; x <= x1; ++x) {
                            const size_t k = size_t(z) * Wv + x;
                            const float wx = hm.origin_x + float(x) * hm.cell, wz = hm.origin_z + float(z) * hm.cell;
                            const float nh = highway::ground(hm.heights[k], wx, wz);
                            if (nh != hm.heights[k]) { hm.heights[k] = nh; ++c; }
                            if (base_ok) terrain_baseline_heights_[k] = highway::ground(terrain_baseline_heights_[k], wx, wz);
                        }
                    cut_n += c;
                });
                cut += cut_n.load();
            }
            if (cut) log::infof("[road] a road's shelf cut into %zu cells of the home tile", cut);
        } WTM();
        // Castle-courtyard visual sink. The physics path already clamps
        // its own copy (see init_physics' kCastleSink), but the VISUAL
        // heights kept sculpt residue — with the CLOD terrain sampling
        // the height texture directly, raised ground inside the castle
        // rendered THROUGH the courtyard floor slab (grass-weave over
        // the tiles, buried stair bases, ground bulging at wall feet
        // that read as see-through walls at grazing angles). Clamp the
        // SOURCE heights inside the courtyard so raster, BLAS, physics
        // and every height texture agree.
        {
            const float kSinkR = 10.5f, kSinkH = 22.0f - 0.6f;
            const int Wv = hm.width();
            for (int z = 0; z < Wv; ++z) {
                float wz = hm.origin_z + float(z) * hm.cell;
                if (std::abs(wz) >= kSinkR) continue;
                for (int x = 0; x < Wv; ++x) {
                    float wx = hm.origin_x + float(x) * hm.cell;
                    if (std::abs(wx) >= kSinkR) continue;
                    float& hv = hm.heights[size_t(z) * Wv + x];
                    hv = (std::min)(hv, kSinkH);
                }
            }
        } WTM();
        // Castle road: levelled spline from the gate into the valley.
        // Carved into the SOURCE heights here so raster, BLAS, Jolt, the
        // shadow/aux bakes and grass all agree with the shader paving.
        // (with a side road to the chapel door: the chapel stands at
        // (42.7, 118.8), its door faces -x)
        const glm::vec2 chapel_door(35.2f, 118.8f);
        castle_road_ = make_castle_road(hm, rt_.water_level, hp.plateau_height + 0.05f, &chapel_door);
        carve_heights(castle_road_, hm); WTM();
        castle_road_.paved_bb_min = castle_road_.bb_min; castle_road_.paved_bb_max = castle_road_.bb_max;
        castle_road_.with_highways = true;        // (from here on: what is scattered keeps off the castle lane too)
        for (int li = 0; li < highway::line_count(); ++li)
            for (const glm::vec3& p : highway::line_points(li)) {
                if (std::abs(p.x) > 1040.0f || std::abs(p.z) > 1040.0f) continue;
                castle_road_.bb_min = glm::min(castle_road_.bb_min, glm::vec2(p.x, p.z) - glm::vec2(26.0f));
                castle_road_.bb_max = glm::max(castle_road_.bb_max, glm::vec2(p.x, p.z) + glm::vec2(26.0f));
            }
        // The car park at the castle lane's end (terrain.h kCastlePark): a terrace at the
        // height the lane arrives at, eased into the knoll over 8 m. (After the baseline: the
        // shader gets it as the bake's difference.)
        if (glm::vec3 le, ld; highway::lane_end(le, ld)) {
            const glm::vec2 c(0.5f * (kCastlePark[0] + kCastlePark[2]), 0.5f * (kCastlePark[1] + kCastlePark[3]));
            const glm::vec2 half(0.5f * (kCastlePark[2] - kCastlePark[0]) + 1.5f, 0.5f * (kCastlePark[3] - kCastlePark[1]) + 1.5f);
            // (The ground lies 45 cm under the slab's top: drawn close by, the ground carries
            //  its own relief and grass, and level with the slab it stood up through the asphalt.
            //  Not under the lane where it comes in: there the road's own shelf stays.)
            const float blend = 8.0f, pad = le.y - 0.45f;
            const int Wv = hm.width();
            for (int z = 0; z < Wv; ++z) {
                const float wz = hm.origin_z + float(z) * hm.cell;
                const float ez = std::abs(wz - c.y) - half.y;
                if (ez > blend) continue;
                for (int x = 0; x < Wv; ++x) {
                    const float wx = hm.origin_x + float(x) * hm.cell;
                    const float ex = std::abs(wx - c.x) - half.x;
                    if (ex > blend) continue;
                    const float d = glm::length(glm::vec2(std::max(ex, 0.0f), std::max(ez, 0.0f)));
                    float& hv = hm.heights[size_t(z) * Wv + x];
                    const float on_lane = 1.0f - glm::smoothstep(highway::kVerge, highway::kVerge + 7.0f, highway::distance(wx, wz));
                    // (inside the car park the terrace is the ground, whatever the lane's banks say;
                    //  round it, the lane's own shelf is left alone)
                    hv = glm::mix(hv, pad, d <= 0.0f ? 1.0f : (1.0f - glm::smoothstep(0.0f, blend, d)) * (1.0f - on_lane));
                    // (2026-12-10: the lane's BELL MOUTH - highway.h kEnd, end_mouth_out - lies at the road's own level, and
                    //  so does the strip under the slab's edge the ground's road runs on under (1.6 m); the ground round
                    //  the mouth eases to it over 3 m. Else its corners were paving on the knoll's slope, or 45 cm down
                    //  where the terrace reached them.)
                    {
                        const float u = kCastlePark[2] - wx, v = wz - le.z;
                        if (u > -highway::kLaneMouthR - 4.0f && u < 2.6f && std::abs(v) < 12.0f) {
                            const float hwl = highway::kPaved * highway::line_width(highway::road_line("castle_lane"));
                            const float out = u >= 0.0f ? (u < 1.6f ? std::abs(v) - (hwl + highway::kLaneMouthR) : 1e9f)
                                                        : highway::end_mouth_out(u, v, hwl, highway::kLaneMouthR);
                            const float w = 1.0f - glm::smoothstep(0.3f, 3.0f, out);
                            if (w > 0.0f) hv = glm::mix(hv, le.y, w);
                        }
                    }
                }
            }
            log::infof("[lane] the car park's terrace at %.2f m (%.0f..%.0f, %.0f..%.0f); the lane ends at (%.1f, %.1f)", pad, kCastlePark[0], kCastlePark[2], kCastlePark[1], kCastlePark[3], le.x, le.z);
        } WTM();
        log::infof("[road] %zu centreline points carved", castle_road_.pts.size());
        // VIBE_SCAN_CUTS=1: look for walls in the GROUND (not meshes): every 2 m over the home tile
        // (the baked grid) and every 4 m out to 3 km beyond it (the formula), a step between two
        // neighbouring samples of more than 5 m (home) / 8 m (beyond) - steeper than about 68 / 63
        // degrees over more than 5 m. Logged per 50 m square: the largest step, how many, and
        // whether the stream's carve or the river's reaches there.
        if (std::getenv("VIBE_SCAN_CUTS")) {
            struct Bin { float dh = 0.0f; int n = 0; float x = 0.0f, z = 0.0f; };
            std::vector<std::pair<long long, Bin>> bins;
            auto add = [&](float x, float z, float dh) {
                const long long key = (long long)std::floor(x / 50.0f) * 100000LL + (long long)std::floor(z / 50.0f);
                for (auto& b : bins) if (b.first == key) { ++b.second.n; if (dh > b.second.dh) b.second = Bin{ dh, b.second.n, x, z }; return; }
                bins.push_back({ key, Bin{ dh, 1, x, z } });
            };
            const auto t0 = std::chrono::steady_clock::now();
            for (float z = -1018.0f; z < 1018.0f; z += 2.0f)
                for (float x = -1018.0f; x < 1018.0f; x += 2.0f) {
                    const float h = hm.sample_world(x, z), dx = std::abs(hm.sample_world(x + 2.0f, z) - h), dz = std::abs(hm.sample_world(x, z + 2.0f) - h);
                    if (std::max(dx, dz) > 5.0f) add(x, z, std::max(dx, dz));
                }
            const size_t home_bins = bins.size();
            for (float z = -4020.0f; z < 4020.0f; z += 4.0f)
                for (float x = -4020.0f; x < 4020.0f; x += 4.0f) {
                    if (std::abs(x) < 1024.0f && std::abs(z) < 1024.0f) continue;
                    const float h = world_ground_height(x, z, rt_.water_level, 9);
                    const float dx = std::abs(world_ground_height(x + 4.0f, z, rt_.water_level, 9) - h), dz = std::abs(world_ground_height(x, z + 4.0f, rt_.water_level, 9) - h);
                    if (std::max(dx, dz) > 8.0f) add(x, z, std::max(dx, dz));
                }
            log::infof("[cuts] scanned in %.1f s: %zu squares of 50 m with a wall in the ground (%zu on the home tile)", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), bins.size(), home_bins);
            for (size_t i = 0; i < bins.size() && i < 200; ++i) {
                const Bin& b = bins[i].second;
                const wc::At A = wc::at(wc::stream(rt_.water_level), glm::vec2(b.x, b.z));
                log::infof("[cuts] (%.0f, %.0f): step %.1f m, %d samples; stream %s (dist %.0f), river edge %.0f m", double(b.x), double(b.z), double(b.dh), b.n,
                           A.on ? "near" : "-", double(A.dist), double(world_river_distance(b.x, b.z)));
            }
        } WTM();
        // The streams keep off the roads (assets/world/home.streams has no crossings: no bridge or culvert is
        // made for one). A course that comes within its carve of a road's middle is named in the log.
        {
            const wc::Course& st = wc::stream(rt_.water_level);
            for (size_t ri = 0; ri < st.runs.size(); ++ri) {
                const wc::Run& R = st.runs[ri];
                int near_n = 0; glm::vec2 first_at(0.0f); float closest = 1e9f;
                for (int k = R.first; k < R.last; ++k) {
                    const glm::vec2 a(st.pts[size_t(k)]), b(st.pts[size_t(k) + 1]);
                    const float L = glm::distance(a, b), reach = std::abs(st.pts[size_t(k)].w) + 6.0f;
                    for (float s = 0.0f; s < L; s += 2.0f) {
                        const glm::vec2 p = glm::mix(a, b, s / std::max(L, 1e-3f));
                        float hd = 1e9f, hh, hs;
                        if (!highway::nearest(p.x, p.y, 40.0f, hd, hh, hs)) hd = 1e9f;
                        const float cd = castle_road_.empty() ? 1e9f : castle_road_.distance(p.x, p.y);
                        const float d = std::min(std::abs(hd) - 4.0f, cd - 3.0f);
                        closest = std::min(closest, d);
                        if (d < reach) { if (near_n++ == 0) first_at = p; }
                    }
                }
                if (near_n > 0) log::infof("[stream] course %zu comes within its banks of a road %d times, first at (%.0f, %.0f) - move its line in assets/world/home.streams", ri, near_n, double(first_at.x), double(first_at.y));
                else if (closest < 30.0f) log::infof("[stream] course %zu: no road nearer than %.0f m to its banks", ri, double(closest));
                else log::infof("[stream] course %zu: no road within 40 m", ri);
            }
        }
        // VIBE_DUMP_MAP=<file.ppm>[,x0,z0,x1,z1[,metres per pixel]]: a plan of the land as it is
        // now - heights shaded, 10 m contours, water, the highways' lines (red), the castle road
        // (yellow) - for laying out what is built on it. Default: from the castle to the river's mouth.
        if (const char* dm = std::getenv("VIBE_DUMP_MAP")) {
            char file[512] = "map.ppm";
            float x0 = -200.0f, z0 = -150.0f, x1 = 2100.0f, z1 = 1000.0f, mpp = 2.0f;
            std::sscanf(dm, "%511[^,],%f,%f,%f,%f,%f", file, &x0, &z0, &x1, &z1, &mpp);
            const int W = int((x1 - x0) / mpp), H = int((z1 - z0) / mpp);
            std::vector<uint8_t> img(size_t(W) * H * 3);
            auto ground = [&](float x, float z) {
                return (std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? hm.sample_world(x, z) : world_ground_height(x, z, rt_.water_level, 9);
            };
            for (int j = 0; j < H; ++j)
                for (int i = 0; i < W; ++i) {
                    const float x = x0 + (float(i) + 0.5f) * mpp, z = z0 + (float(j) + 0.5f) * mpp;
                    const float h = ground(x, z), hx = ground(x + mpp, z), hz = ground(x, z + mpp);
                    const float slope = glm::length(glm::vec2(hx - h, hz - h)) / mpp;
                    float shade = glm::clamp(0.75f + 0.9f * ((h - hx) + (h - hz)) / mpp, 0.25f, 1.25f);
                    glm::vec3 c = glm::mix(glm::vec3(0.35f, 0.55f, 0.28f), glm::vec3(0.75f, 0.70f, 0.60f), glm::clamp((h - rt_.water_level) / 90.0f, 0.0f, 1.0f)) * shade;
                    if (slope > 0.7f) c = glm::mix(c, glm::vec3(0.45f, 0.30f, 0.25f), 0.6f);          // steep: over 35 degrees
                    c = glm::mix(c, glm::vec3(0.08f, 0.22f, 0.10f) * shade, 0.75f * glm::clamp(world_forest(x, z, h, 1.0f / std::sqrt(1.0f + slope * slope), rt_.water_level), 0.0f, 1.0f));      // woods: dark green
                    if (int(std::floor(h / 10.0f)) != int(std::floor(hx / 10.0f)) || int(std::floor(h / 10.0f)) != int(std::floor(hz / 10.0f))) c *= 0.7f;
                    if (h < rt_.water_level) c = glm::vec3(0.20f, 0.38f, 0.70f);
                    float hd, hh, hs;
                    if (highway::nearest(x, z, 40.0f, hd, hh, hs) && std::abs(hd) < 5.5f) c = glm::vec3(0.9f, 0.1f, 0.1f);
                    if (!castle_road_.empty() && castle_road_.distance(x, z) < 2.0f) c = glm::vec3(0.95f, 0.85f, 0.1f);
                    if (std::abs(std::fmod(x + 10000.0f, 100.0f)) < mpp || std::abs(std::fmod(z + 10000.0f, 100.0f)) < mpp) c *= (std::abs(std::fmod(x + 10000.0f, 500.0f)) < mpp || std::abs(std::fmod(z + 10000.0f, 500.0f)) < mpp) ? 0.55f : 0.88f;
                    uint8_t* p = &img[(size_t(j) * W + i) * 3];
                    for (int k = 0; k < 3; ++k) p[k] = uint8_t(glm::clamp(c[k], 0.0f, 1.0f) * 255.0f);
                }
            if (x1 - x0 <= 800.0f) {                      // (a small plan: the heights as numbers too, every 25 m)
                const float gstep = std::clamp(std::max(x1 - x0, z1 - z0) / 24.0f, 1.0f, 25.0f);      // (25 columns or rows at most; 25 m apart on a plan up to 600 m)
                for (float z = z0; z <= z1 + 0.1f; z += gstep) {
                    std::string row;
                    char b[32];
                    for (float x = x0; x <= x1 + 0.1f; x += gstep) { std::snprintf(b, sizeof(b), "%5.1f", double(ground(x, z))); row += b; }
                    log::infof("[map] z %5.0f:%s", double(z), row.c_str());
                }
                for (float z = z0; z <= z1 + 0.1f; z += gstep) {        // (the water's level there: the datum + water_level_off - the sea stands 1 m under it)
                    std::string row;
                    char b[32];
                    for (float x = x0; x <= x1 + 0.1f; x += gstep) { std::snprintf(b, sizeof(b), "%5.1f", double(rt_.water_level + water_level_off(x, z))); row += b; }
                    log::infof("[map] level z %5.0f:%s", double(z), row.c_str());
                }
            }
            if (FILE* f = std::fopen(file, "wb")) { std::fprintf(f, "P6\n%d %d\n255\n", W, H); std::fwrite(img.data(), 1, img.size(), f); std::fclose(f); }
            log::infof("[map] %s: %d x %d px, x %.0f..%.0f, z %.0f..%.0f, %.1f m a pixel; water %.2f; castle road ends at (%.1f, %.1f, %.1f)", file, W, H, x0, x1, z0, z1, mpp,
                       rt_.water_level, castle_road_.empty() ? 0.0f : castle_road_.pts.back().x, castle_road_.empty() ? 0.0f : castle_road_.pts.back().y, castle_road_.empty() ? 0.0f : castle_road_.pts.back().z);
            for (int b = 0; b < highway::span_count(); ++b) {
                int li; float s0, s1; highway::span(b, li, s0, s1);
                glm::vec3 pa, pb; glm::vec2 d;
                if (highway::point_on(li, s0, pa, d) && highway::point_on(li, s1, pb, d))
                    log::infof("[map] bridge %d on line %d: from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f), s %.0f..%.0f", b, li, pa.x, pa.y, pa.z, pb.x, pb.y, pb.z, s0, s1);
            }
            for (int li = 1; li < highway::line_count(); ++li) {
                const std::vector<glm::vec3>& P = highway::line_points(li);
                float len = 0.0f, steep = 0.0f, lowest = 1e9f, highest = -1e9f; int wet = 0; size_t steep_at = 0;
                for (size_t i = 1; i < P.size(); ++i) {
                    const float dl = glm::distance(glm::vec2(P[i].x, P[i].z), glm::vec2(P[i - 1].x, P[i - 1].z));
                    len += dl; if (dl > 0.1f && std::abs(P[i].y - P[i - 1].y) / dl > steep) { steep = std::abs(P[i].y - P[i - 1].y) / dl; steep_at = i; }
                    lowest = std::min(lowest, P[i].y); highest = std::max(highest, P[i].y);
                    if (world_ground_height_natural(P[i].x, P[i].z, rt_.water_level, 9) < rt_.water_level) ++wet;
                }
                log::infof("[map] line %d: %zu points, %.0f m, heights %.1f..%.1f, steepest %.1f %%, %d points over water; from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f)", li, P.size(), len, lowest, highest,
                           steep * 100.0f, wet, P.front().x, P.front().y, P.front().z, P.back().x, P.back().y, P.back().z);
                log::infof("[map]   steepest at point %zu (%.1f, %.1f, %.1f)", steep_at, P[steep_at].x, P[steep_at].y, P[steep_at].z);
                for (size_t i = (steep_at > 12 ? steep_at - 12 : 0); i < std::min(P.size(), steep_at + 12); i += 3) log::infof("[map]     %zu: (%.1f, %.2f, %.1f)", i, P[i].x, P[i].y, P[i].z);
                for (size_t i = 0; i < P.size(); i += 100)
                    log::infof("[map]   %4zu: (%.1f, %.1f, %.1f) ground %.1f", i, P[i].x, P[i].y, P[i].z, world_ground_height_natural(P[i].x, P[i].z, rt_.water_level, 9));
            }
        } WTM();
        if (std::getenv("VIBE_AIRFIELD_SEARCH"))          // (where the airfield could go: vk_engine/airfield.cpp)
            airfield_site_search([&](float x, float z) { return (std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? hm.sample_world(x, z) : world_ground_height(x, z, rt_.water_level, 9); }, rt_.water_level);
        // THE PLACES THAT STAND ON THE STORED HEIGHTS (`ground stored blend <m>` in a places file - engine/world_places.h;
        // 2026-12-10: the chapel is a place package, assets/places/chapel, and this was its own block with its numbers
        // typed in): a level pad cut into the SOURCE heights (so the drawn ground, physics and plants all agree) on the
        // place's outline, at the mean height under its middle, easing back into the slope over the blend.
        for (const places::Place& spl : places::home().all()) {
            if (!(spl.stored_blend > 0.0f) || spl.shape != places::Shape::Rect) continue;
            const glm::vec2 c(0.5f * (spl.a.x + spl.a.z), 0.5f * (spl.a.y + spl.a.w));
            const glm::vec2 half(0.5f * (spl.a.z - spl.a.x), 0.5f * (spl.a.w - spl.a.y));      // the level area (the chapel: the church + a walk round it)
            if (std::abs(c.x) + half.x > 1020.0f || std::abs(c.y) + half.y > 1020.0f) { log::warnf("[places] %s: `ground stored` outside the home tile's heights - not levelled", spl.id.c_str()); continue; }
            const float blend = spl.stored_blend;
            // (the mean over the inner half of the outline, a sample every 1.5 m)
            const int sx = int(std::lround(0.5f * half.x / 1.5f)), sz = int(std::lround(0.5f * half.y / 1.5f));
            float sum = 0.0f; int cnt = 0;
            for (int j = -sz; j <= sz; ++j)
                for (int i = -sx; i <= sx; ++i) { sum += hm.sample_world(c.x + float(i) * 1.5f, c.y + float(j) * 1.5f); ++cnt; }
            const float pad = sum / float(cnt);
            const int Wv = hm.width();
            for (int z = 0; z < Wv; ++z) {
                const float wz = hm.origin_z + float(z) * hm.cell;
                const float ez = std::abs(wz - c.y) - half.y;
                if (ez > blend) continue;
                for (int x = 0; x < Wv; ++x) {
                    const float wx = hm.origin_x + float(x) * hm.cell;
                    const float ex = std::abs(wx - c.x) - half.x;
                    if (ex > blend) continue;
                    const float d = glm::length(glm::vec2(std::max(ex, 0.0f), std::max(ez, 0.0f)));
                    const float w = 1.0f - glm::smoothstep(0.0f, blend, d);
                    float& hv = hm.heights[size_t(z) * Wv + x];
                    hv = glm::mix(hv, pad, w);
                }
            }
            log::infof("[places] %s: its pad levelled in the stored heights at (%.1f, %.2f, %.1f), %.0f x %.0f m, blend %.0f m", spl.id.c_str(), c.x, pad, c.y, 2.0f * half.x, 2.0f * half.y, blend);
            if (spl.id == "chapel") {      // (behaviour by the place's id: its graveyard, candles, lantern, door ask where it stands)
                church_pos_ = glm::vec3(c.x, pad, c.y);
                log::infof("[church] pad at (%.1f, %.2f, %.1f), road %.1f m away", c.x, pad, c.y,
                           castle_road_.empty() ? -1.0f : castle_road_.distance(c.x, c.y));
            }
        } WTM();
        // Cache for collision + Phase 4 sculpt access.
        terrain_data_.dim = hm.dim;
        terrain_data_.cell = hm.cell;
        terrain_data_.origin_x = hm.origin_x;
        terrain_data_.origin_z = hm.origin_z;
        terrain_data_.heights = hm.heights;
        ++terrain_rev_;
        // Bake the 32×32 hi-Z max-cell grid from the (post sculpt-
        // overlay) heightmap. Each grid cell holds the MAX terrain
        // height over its 64 m × 64 m footprint + a 15 m safety
        // margin. The margin covers (a) the stride-free exact max so
        // no real peak is under-reported, and (b) moderate runtime
        // sculpt brush raises before a rebake. The marcher only uses
        // this to SKIP empty cells (never to declare sky), so a
        // too-LOW value would clip terrain — hence the generous
        // margin. A too-HIGH value just costs a few extra FBM steps.
        {
            const int W = hm.dim + 1;                  // 2049 (row pitch)
            const int G = 32;                          // grid side
            // Cell boundaries MUST use `dim` (2048), NOT W (2049), so
            // they line up exactly with the shader's cellMaxHeight():
            //   shader c = floor((wp/2048 + 0.5) * 32) = floor(hm_x/64)
            // Using W here gave (gx*2049)/32 в‰€ gx*64.03 — an off-by-
            // fraction that made the shader sample a NEIGHBOURING grid
            // cell at distance. If that neighbour's max was lower, the
            // marcher skipped a cell that actually held terrain the
            // ray would hit → distant low terrain showed as SKY.
            const int D = hm.dim;                      // 2048
            // 40 m safety (was 15). The coarse heightmap-derived max
            // under-represents the shader FBM's sub-texel spikes; on
            // rugged distant terrain a 15 m margin let the skip jump
            // over real peaks. 40 m is still far below any open-sky
            // gap so the perf benefit (skipping genuine air) is kept.
            for (int gz = 0; gz < G; ++gz) {
                int z0 = (gz * D) / G;
                int z1 = ((gz + 1) * D) / G;
                for (int gx = 0; gx < G; ++gx) {
                    int x0 = (gx * D) / G;
                    int x1 = ((gx + 1) * D) / G;
                    float mx = -1e9f;
                    for (int z = z0; z < z1; ++z) {
                        const float* row = hm.heights.data() +
                            static_cast<size_t>(z) * static_cast<size_t>(W);
                        for (int x = x0; x < x1; ++x) {
                            if (row[x] > mx) mx = row[x];
                        }
                    }
                    terrain_max_grid_[static_cast<size_t>(gz) * G + gx] =
                        mx + 40.0f;
                }
            }
            terrain_max_grid_ready_ = true;
        } WTM();
        // Skip the rasterised terrain (BLAS source mesh + CLOD patch)
        // when the procedural raymarch is the active terrain. Caveat:
        // toggling raymarch OFF at runtime lazy-builds via
        // ensure_terrain_raster_built.
        if (!rt_.terrain_raymarch_enabled) {
            terrain_mesh_ = build_terrain_mesh(device_, allocator_,
                                               graphics_queue_, graphics_queue_family_, hm);
            // Quadtree CLOD raster: shared instanced patch + min/max
            // pyramid. The vertex shader fetches heights from the
            // heightmap texture, so there is no per-chunk geometry to
            // bake — startup cost is a single 4.5 k-vertex mesh upload.
            init_terrain_clod();
        } else {
            log::info("[terrain] raymarch enabled — deferring mesh/CLOD "
                      "build (will lazy-build if raymarch is toggled off)");
        } WTM();
        loader::stage(loader::kPlaces);
        // Lift every level brush by plateau_height so the castle's y=0
        // baseline lands on the plateau surface. Cheaper than rewriting
        // level.cpp — the brush AABBs / world matrices update through the
        // same vector.
        for (auto& b : world_.brushes) b.center.y += hp.plateau_height;
        for (auto& a : world_.aabbs)   { a.min.y += hp.plateau_height;
                                          a.max.y += hp.plateau_height; }
        // render_aabbs are the same shape as aabbs (some SPOM walls are
        // inflated by kShellInflation -- see level.cpp::to_render_aabb)
        // so they need the SAME plateau lift. Skipping this would leave
        // SPOM wall frustum culls at y=0 while the geometry sits at
        // y=plateau_height -> all walls culled out at most camera angles.
        for (auto& a : world_.render_aabbs) { a.min.y += hp.plateau_height;
                                              a.max.y += hp.plateau_height; }
        // Castle mesh parts (round towers, roofs, arch): same lift, then upload.
        for (auto& m : world_.meshes) {
            for (auto& v : m.verts) v.p.y += hp.plateau_height;
            m.bmin.y += hp.plateau_height;
            m.bmax.y += hp.plateau_height;
        } WTM();
        animlab_build_world();                  // (the animation lab's floor, with --animlab only: player/animlab.cpp)
        // The castle's own lamp posts (gate and keep door).
        for (size_t i = 0; i < world_.lamp_spots.size(); ++i) {
            const auto& ls = world_.lamp_spots[i];
            const glm::vec3 base = ls.base + glm::vec3(0.0f, hp.plateau_height, 0.0f);
            lamp_lights_.push_back(game::append_lamp_post(world_, base, ls.arm, 0xCA571Eu + uint32_t(i) * 197u));
            log::infof("[lamp] castle post at (%.1f, %.1f, %.1f)", base.x, base.y, base.z);
        } WTM();
        // Outpost towers on prominent spots in the foothills toward the
        // mountains (world-space meshes, appended after the castle lift).
        {
            uint32_t rng = 0x70E125u;
            struct Cand { glm::vec3 p; float score; };
            std::vector<Cand> cands;
            for (int i = 0; i < 9000; ++i) {
                float a = frand_range(rng, 0.0f, 6.2831853f), d = frand_range(rng, 210.0f, 560.0f);
                float x = std::cos(a) * d, z = std::sin(a) * d;
                float h = hm.sample_world(x, z);
                if (h < rt_.water_level + 5.0f || h > 84.0f) continue;
                if (!castle_road_.empty() && castle_road_.distance(x, z) < 16.0f) continue;
                float lo = h, hi = h, ring = 0.0f;
                for (int k = 0; k < 8; ++k) {
                    float aa = float(k) * 0.785f;
                    float hh = hm.sample_world(x + std::cos(aa) * 5.0f, z + std::sin(aa) * 5.0f);
                    lo = std::min(lo, hh); hi = std::max(hi, hh);
                    ring += hm.sample_world(x + std::cos(aa) * 40.0f, z + std::sin(aa) * 40.0f);
                }
                if (hi - lo > 3.0f) continue;
                // Prominence over the surroundings + a preference for high ground.
                cands.push_back({ glm::vec3(x, lo, z), (h - ring / 8.0f) + (h - 30.0f) * 0.12f });
            }
            std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
            const int styles[7] = { 0, 3, 1, 2, 0, 1, 2 };
            for (const auto& cd : cands) {
                if (outposts_.size() >= 7) break;
                bool clash = false;
                for (const auto& o : outposts_) if (glm::distance(glm::vec2(o.x, o.z), glm::vec2(cd.p.x, cd.p.z)) < 150.0f) clash = true;
                if (clash) continue;
                const int st = styles[outposts_.size()];
                game::append_outpost_tower(world_, cd.p, st, 0xBEEF00u + uint32_t(outposts_.size()) * 977u);
                outposts_.push_back(cd.p);
                log::infof("[outpost] tower style %d at (%.0f, %.1f, %.0f)", st, cd.p.x, cd.p.y, cd.p.z);
            }
        } WTM();
        // (the chapel is a place package since 2026-12-10 - assets/places/chapel, streamed by the one loader; it is "placed"
        //  when its package is of this run and its pad was cut above)
        church_placed_ = church_pos_ != glm::vec3(0.0f) && place_package::record("chapel") != nullptr && !std::getenv("VIBE_NO_PLACE_PACKAGES");
        place_launch_site(); WTM();             // the rocket's pad, tower and control house (rocket.cpp)
        // The stone bridge over the river: from the end of the castle road (which was led up to
        // it, road.cpp) straight across to the far bank, where the ground comes back up to the
        // road's height. Laid out from where the player stood and looked when asking for it.
        if (!castle_road_.empty()) {
            const glm::vec2 o(19.7038f, 274.479f), dir(std::sin(8.62199f), -std::cos(8.62199f));
            const glm::vec2 a2 = o + dir * 3.0f, b2 = o + dir * 76.0f;
            float ya = hm.sample_world(a2.x, a2.y), best = 1e9f;
            for (const auto& p : castle_road_.pts) {
                const float d2 = (p.x - a2.x) * (p.x - a2.x) + (p.z - a2.y) * (p.z - a2.y);
                if (d2 < best) { best = d2; ya = p.y; }
            }
            bridge_a_ = glm::vec3(a2.x, ya + 0.02f, a2.y);
            bridge_b_ = glm::vec3(b2.x, hm.sample_world(b2.x, b2.y) + 0.12f, b2.y);
            bridge_col_begin_ = world_.aabbs.size();
            game::append_stone_bridge(world_, bridge_a_, bridge_b_, 2.0f * castle_road_.half_width,
                                      [&](float x, float z) { return hm.sample_world(x, z); });
            bridge_col_end_ = world_.aabbs.size();
            river_piers_stone_bridge(bridge_a_, bridge_b_, [&](float x, float z) { return hm.sample_world(x, z); }, rt_.water_level);     // (its piers in the river: the foam behind them, water_fx.cpp)
            bridge_placed_ = true;
            // A lantern post at each end, beside the parapet, its arm over the road.
            {
                const glm::vec2 nrm(-dir.y, dir.x);
                const float off = castle_road_.half_width + 1.5f;
                const glm::vec2 l0 = a2 - dir * 1.2f + nrm * off, l1 = b2 + dir * 1.2f - nrm * off;
                lamp_lights_.push_back(game::append_lamp_post(world_, glm::vec3(l0.x, hm.sample_world(l0.x, l0.y), l0.y),
                                                              glm::vec3(-nrm.x, 0.0f, -nrm.y), 0xB21D6E1u));
                lamp_lights_.push_back(game::append_lamp_post(world_, glm::vec3(l1.x, hm.sample_world(l1.x, l1.y), l1.y),
                                                              glm::vec3(nrm.x, 0.0f, nrm.y), 0xB21D6E2u));
            }
            log::infof("[bridge] stone bridge (%.1f, %.1f, %.1f) -> (%.1f, %.1f, %.1f)", bridge_a_.x, bridge_a_.y, bridge_a_.z,
                       bridge_b_.x, bridge_b_.y, bridge_b_.z);
        } WTM();
        if (!church_placed_) log::warnf("[church] the place package `chapel` (assets/places/chapel) is not there - no chapel");
        // Lamp posts along the castle road: one about every 50 m, on a
        // random side, arm over the verge toward the paving.
        if (!castle_road_.empty()) {
            uint32_t lr = 0x1A4E7u;
            const auto& P = castle_road_.pts;
            float acc = 0.0f, next = 26.0f;
            for (size_t i = 1; i + 1 < P.size(); ++i) {
                // (the side road to the chapel doubles back on itself: no posts along it)
                if (castle_road_.spur_a >= 0 && int(i) > castle_road_.spur_a && int(i) <= castle_road_.spur_b) continue;
                acc += glm::length(glm::vec2(P[i].x - P[i - 1].x, P[i].z - P[i - 1].z));
                if (acc < next) continue;
                next = acc + frand_range(lr, 42.0f, 58.0f);
                glm::vec2 t = glm::normalize(glm::vec2(P[i + 1].x - P[i - 1].x, P[i + 1].z - P[i - 1].z));
                const float side = frand_range(lr, 0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
                const glm::vec2 n(-t.y * side, t.x * side);
                const float off = castle_road_.half_width + 0.75f;
                const float x = P[i].x + n.x * off, z = P[i].z + n.y * off;
                const float y = hm.sample_world(x, z);
                if (y < rt_.water_level + 0.2f) continue;
                lamp_lights_.push_back(game::append_lamp_post(world_, glm::vec3(x, y, z), glm::vec3(-n.x, 0.0f, -n.y),
                                                              0xC0FFEEu + uint32_t(i) * 131u));
                log::infof("[lamp] post at (%.1f, %.1f, %.1f)", x, y, z);
            }
        } WTM();
        if (church_placed_) {
            const int n = game::append_graveyard(world_, church_pos_, [&](float x, float z) { return hm.sample_world(x, z); });
            log::infof("[church] %d gravestones", n);
        } WTM();
        // One lantern by the chapel door, its arm over the path.
        if (church_placed_) {
            const float x = church_pos_.x - 6.4f, z = church_pos_.z + 3.2f;
            lamp_lights_.push_back(game::append_lamp_post(world_, glm::vec3(x, hm.sample_world(x, z), z), glm::vec3(0.0f, 0.0f, -1.0f), 0xC4A9E1u));
        } WTM();
        // Procedural trees, bushes, rock formations: GPU-instanced with LOD

        // over the whole map (vegetation.cpp). Adds trunk / rock colliders.
        place_aa_vehicles(hm); WTM();           // before vegetation (keep-out)
        init_aa_meshes(); WTM();
        init_rocket_meshes(); WTM();
        loader::note("Loading vehicles");
        init_jeep(); WTM();                     // (jeep.cpp)
        loader::stage(loader::kForests);
        {
            auto t0 = std::chrono::steady_clock::now();
            init_vegetation_data(hm);
            auto t1 = std::chrono::steady_clock::now();
            init_castle_meshes();
            auto t2 = std::chrono::steady_clock::now();
            log::infof("[init] vegetation %.0f ms, castle meshes %.0f ms",
                       std::chrono::duration<double, std::milli>(t1 - t0).count(),
                       std::chrono::duration<double, std::milli>(t2 - t1).count());
        } WTM();
        // Where a game starts that has no saved place (vibe_settings.cfg restores the player's
        // own after this): at the service station, by the mart's north end, looking south
        // along the building - where the user stood on 2026-11-25 when asking for this.
        // (Until then: by the castle, at (0, 1.5 + plateau, 12).)
        player_.position = glm::vec3(1610.13f, 43.1f, 521.11f);
        player_.yaw = 3.33548f;
        player_.pitch = -0.264327f;

        // Now that brushes are at their final positions, pre-bake the
        // static model matrices used every frame by the depth pre-pass,
        // color pass and sun-shadow pass. Static brushes don't move
        // after this; rebuilding (translate*scale) ~190 × 3 passes per
        // frame was ~25 µs/frame and a perfect cache target. (Perf P3.)
        static_brush_models_.resize(world_.brushes.size()); WTM();
        for (size_t i = 0; i < world_.brushes.size(); ++i) {
            const auto& b = world_.brushes[i];
            static_brush_models_[i] =
                glm::translate(glm::mat4(1.0f), b.center) *
                glm::scale    (glm::mat4(1.0f), b.size);
        } WTM();

        // Grass: scatter blades on the heightmap. Acceptance band +
        // slope test mean only the grass-coloured layer of the
        // terrain (low altitude, gentle slope) gets covered. Cap at
        // 200k blades for a healthy density without bloating VRAM.
        GrassParams gp{};
        // Cover the plateau too — slopes, valleys, and the plateau
        // courtyard around the castle. Castle stones are excluded by
        // the keep-out rectangle below so blades never poke through
        // the brushes themselves.
        // Placement bounds are GENEROUS — the runtime altitude
        // sliders (rt_.grass_alt_min/max) shape the visible band
        // without re-baking. Cover most reasonable terrain heights.
        gp.height_min = -20.0f;
        gp.height_max = 200.0f;
        // Concentrate blades in a 200m square around the castle so the
        // density is high (~12 blades/m²) where the player actually
        // sees grass. Spreading them across the full 1km map gave
        // ~0.5/m² (about a metre between blades — looks bald).
        gp.half_extent = 200.0f;
        // Inner keep is ~6m square at origin. Keep blades out of the
        // keep interior only; the outer courtyard between keep and
        // perimeter walls gets grass too. Blades whose footprint
        // overlaps a brush stay invisible — the wall geometry occludes
        // them from outside views.
        gp.keep_out_xz = glm::vec2(12.0f, 12.0f);  // full castle footprint
        gp.road = &castle_road_;
        // 800k placed blades: density slider 0..4 maps to render
        // fraction (density / 4) × placed, so density=1.0 → 200k,
        // density=4.0 → 800k. Earlier 2M cap meant density=4 fired
        // ~10M sun shadow rays/frame (5 verts each) and pushed the
        // GPU into TDR. 800k keeps the worst case at ~4M rays which
        // the 4080 handles comfortably even with the rest of the
        // RT load (terrain shadows, AO, GI).
        gp.max_blades  = 800000;
        // Skip 800k-blade placement when raymarch grass will be drawn —
        // the rasterised grass buffer would never get sampled. Toggling
        // raymarch grass OFF at runtime requires a restart.
        if (!rt_.grass_raymarch_enabled) {
            grass_ = build_grass(device_, allocator_,
                                 graphics_queue_, graphics_queue_family_,
                                 hm, gp);
        } else {
            log::info("[grass] raymarch grass enabled — deferring placement "
                      "build (will lazy-build if raymarch grass is toggled off)");
        } WTM();

        // Ground clutter (AAA Phase 3): rocks + pebbles scattered by
        // splat rules. Rendered regardless of which grass path is on.
        terrain_hp_ = hp;
        build_scatter_from(hm); WTM();          // veg_zones.cpp (also used when grass is repainted)
    } WTM();

    physics_ = std::make_unique<PhysicsWorld>();
    const size_t veg_begin = std::min(veg_col_begin_, world_.aabbs.size());
    // THE STATIC WORLD BY CELL (2026-12-01; physics_world.h static_set_group, static_cells.h): every box
    // here - the level's brushes, the castle's towers, the buildings, both kinds of bridge, the rails,
    // the trunks - goes into 128 m cells, a cell ONE body only while something is near it
    // (phys_stream_tick, game_loop.cpp). Was a body per box for most of them (1160 bodies of Jolt's 2048
    // at start-up; the interchange's flyovers overran it). (The old way, a body per box
    // behind VIBE_STATIC_BODIES_OLD, was taken out 2026-12-05: it had lost the road bridges' decks - nothing to drive on.)
    {
        std::vector<PhysicsWorld::StaticBox> wb;
        wb.reserve(veg_begin);
        for (const auto& b : world_.brushes) wb.push_back({b.center, b.size * 0.5f});
        for (size_t i = world_.brushes.size(); i < veg_begin; ++i) {
            const auto& a = world_.aabbs[i];
            wb.push_back({(a.min + a.max) * 0.5f, (a.max - a.min) * 0.5f});
        }
        physics_->static_set_group(PhysicsWorld::kStaticWorld, wb.data(), wb.size());
        std::vector<PhysicsWorld::StaticBox> vb;
        vb.reserve(world_.aabbs.size() - veg_begin);
        for (size_t i = veg_begin; i < world_.aabbs.size(); ++i) {
            const auto& a = world_.aabbs[i];
            vb.push_back({(a.min + a.max) * 0.5f, (a.max - a.min) * 0.5f});
        }
        physics_->static_set_group(PhysicsWorld::kStaticVegetation, vb.data(), vb.size());
        // THE STONE BRIDGE'S DECK (2026-12-01): it had no collider at all - level.cpp append_stone_bridge gives the walker a
        // smooth floor (stone_bridge_deck_height) and the physics only the parapets and the abutments' columns, 0.45 m under
        // the road. A car stood on those at the ends and fell through over the arches at (64, 317); a bolt, a crate or a body
        // went through the road. Now the deck is triangles, from the same height function, 0.5 m apart along it and a
        // hand's width wider than the road each side (into the parapets' columns: no slot along the kerb).
        std::vector<glm::vec3> deck;
        if (bridge_placed_) {
            const float width = 2.0f * castle_road_.half_width, hw = 0.5f * width + 0.08f;
            const glm::vec2 a2(bridge_a_.x, bridge_a_.z), b2(bridge_b_.x, bridge_b_.z);
            const float L = glm::length(b2 - a2);
            const glm::vec2 d = (b2 - a2) / std::max(L, 1e-3f), n(-d.y, d.x);
            auto at = [&](float s, float u) {
                const glm::vec2 p = a2 + d * s + n * u;
                const float sc = std::clamp(s, 0.0f, L);
                const glm::vec2 q = a2 + d * sc;      // (the height across is the centre line's: the function is flat across)
                return glm::vec3(p.x, game::stone_bridge_deck_height(bridge_a_, bridge_b_, width, q.x, q.y), p.y);
            };
            const int ns = int(std::ceil((L + 1.0f) / 0.5f));
            for (int k = 0; k < ns; ++k) {
                const float s0 = -0.5f + float(k) * 0.5f, s1 = std::min(s0 + 0.5f, L + 0.5f);
                const glm::vec3 p00 = at(s0, -hw), p01 = at(s0, hw), p10 = at(s1, -hw), p11 = at(s1, hw);
                auto push = [&](glm::vec3 x, glm::vec3 y, glm::vec3 z) {      // (wound so the face looks up)
                    if (glm::cross(y - x, z - x).y < 0.0f) std::swap(y, z);
                    deck.push_back(x); deck.push_back(y); deck.push_back(z);
                };
                push(p00, p10, p11);
                push(p00, p11, p01);
            }
        }
        // (and the road bridges' and flyovers' decks and parapets as drawn: bridges.cpp g_hw_deck_tris)
        const size_t stone_tris = deck.size() / 3;
        deck.insert(deck.end(), g_hw_deck_tris.begin(), g_hw_deck_tris.end());
        if (!deck.empty()) physics_->static_set_triangles(PhysicsWorld::kStaticWorld, deck.data(), deck.size());
        log::infof("[phys] static world by cell: %zu boxes of the level and its buildings, %zu of vegetation, %zu triangles of the stone bridge's deck, %zu of the road bridges'",
                   wb.size(), vb.size(), stone_tris, deck.size() / 3 - stone_tris);
    }
    // Heightfield collision for terrain. Player + crates collide cleanly
    // against the bumpy ground. Jolt requires the sample-count side to be
    // divisible by some block_size in [2, 8]; with dim=2048 (sample_count
    // = 2049, odd) we'd violate that, so we copy the first 2048×2048 sub-
    // grid into a packed buffer and pass that with dim=2047 (sample_count
    // = 2048, block_size 8 ✓). Player can't reach the world edge so the
    // single-cell shrinkage is invisible.
    if (!terrain_data_.heights.empty()) {
        const int W = terrain_data_.dim + 1;        // 2049
        const int physics_samples = (W % 2 == 0) ? W : (W - 1);  // 2048
        // Build the physics-only height buffer (a copy — visual raymarch
        // keeps terrain_data_.heights as-is). Inside the castle plateau
        // we depress the floor by kCastleSink so it sits well below the
        // 5 cm castle-floor brush at Y=22.05. Without this, any FBM
        // residue or loaded sculpt deltas inside the plateau become
        // physics-only "invisible hills" (visible terrain is discarded
        // inside the castle, but Jolt still collides against them) and
        // bounce the player up and down on what looks like flat tile.
        // 0.6 m drop > kStepDown (0.45) so the heightmap-clamp branches
        // never fire when the player is on the brush floor.
        // Hard-coded to match the hp.* values used at heightmap-gen
        // time (line ~1363) — hp itself is out of scope here.
        const float kCastleSink   = 0.6f;
        const float kPlateauH     = 22.0f;
        // 10.5 m so the depressed zone stays strictly UNDER the courtyard
        // brush floor (which extends to cr-wt/2 в‰€ 10.70 m on each axis).
        // Previously 11.5 m — wider than the brush — left a ~50 cm
        // ring where the depressed Jolt heightfield was the only collider
        // and the brush didn't cover it. Boxes landing or rolling into
        // that ring dropped to y=21.4 while the visible mesh terrain was
        // rendered at yв‰€22, reading as "box inside terrain".
        const float kSinkRadius   = 10.5f;
        const float kSinkLimit    = kPlateauH - kCastleSink;
        const glm::vec2 plateau_c(0.0f, 0.0f);
        std::vector<float> jolt_heights(static_cast<size_t>(physics_samples) *
                                         static_cast<size_t>(physics_samples));
        for (int z = 0; z < physics_samples; ++z) {
            float wz = terrain_data_.origin_z +
                       static_cast<float>(z) * terrain_data_.cell;
            for (int x = 0; x < physics_samples; ++x) {
                float wx = terrain_data_.origin_x +
                           static_cast<float>(x) * terrain_data_.cell;
                float h = terrain_data_.heights[
                    static_cast<size_t>(z) * static_cast<size_t>(W) +
                    static_cast<size_t>(x)];
                if (std::abs(wx - plateau_c.x) < kSinkRadius &&
                    std::abs(wz - plateau_c.y) < kSinkRadius) {
                    h = std::min(h, kSinkLimit);
                }
                jolt_heights[static_cast<size_t>(z) *
                              static_cast<size_t>(physics_samples) +
                              static_cast<size_t>(x)] = h;
            }
        }
        // (on a worker: its 0.7 s overlaps the texture loading that follows; joined in init)
        physics_->add_static_heightfield_async(
            std::move(jolt_heights), physics_samples - 1,
            glm::vec2(terrain_data_.origin_x, terrain_data_.origin_z),
            terrain_data_.cell);
    } WTM();

    log::infof("Jolt: %d static bodies; dynamic boxes will spawn over time "
               "(max %d, every %.2fs)",
               physics_->body_count(),
               kMaxDynProps, kSpawnInterval);
}

// The static world's cells (physics_world.h static_stream): where the player is - 512 m, for a bolt is
// aimed 400 m (game_loop.cpp) and a shot's impact is cast along it; what the physics has that moves
// it adds itself (crates, bolts, bodies, the car). The cells round the player's feet are there
// before anything this frame asks; the rest come from a worker, nearest first.
void VulkanEngine::phys_stream_tick() {
    if (!physics_) return;
    PhysicsWorld::StreamPlace pl;
    pl.pos = player_.position;
    pl.want = 512.0f;
    pl.urgent = std::min(64.0f + glm::length(player_.velocity) * 0.25f, 512.0f);
    // THE SLOPING PAVED PADS (2026-12-01; a level pad is collider boxes: rocket.cpp paved_colliders): a ramp to a road, a
    // drive's end, the airfield road - their tops as triangles in the static cells (group kStaticPaving), in pieces of at
    // most 8 m (a triangle goes to the cell of its middle). Sent again whenever the pads change (the airfield's come later).
    if (static uint64_t sent = ~0ull; pkg_lists_gen() * 65536u + drive_pads_.size() != sent) {      // (the pads are the chart's: a change of chart writes them again - pkg_lists_gen)
        sent = pkg_lists_gen() * 65536u + drive_pads_.size();
        std::vector<glm::vec3> tri;
        for (const DrivePad& p : drive_pads_) {
            if (std::abs(p.h1 - p.h0) <= 1e-3f) continue;
            const int nx = std::max(1, int(std::ceil((p.x1 - p.x0) / 8.0f))), nz = std::max(1, int(std::ceil((p.z1 - p.z0) / 8.0f)));
            auto at = [&](int i, int j) {
                const float t = float(i) / float(nx);
                return glm::vec3(p.x0 + (p.x1 - p.x0) * t, p.h0 + (p.h1 - p.h0) * t, p.z0 + (p.z1 - p.z0) * float(j) / float(nz));
            };
            auto push = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c) {      // (wound so the face looks up)
                if (glm::cross(b - a, c - a).y < 0.0f) std::swap(b, c);
                tri.push_back(a); tri.push_back(b); tri.push_back(c);
            };
            for (int j = 0; j < nz; ++j)
                for (int i = 0; i < nx; ++i) { push(at(i, j), at(i + 1, j), at(i + 1, j + 1)); push(at(i, j), at(i + 1, j + 1), at(i, j + 1)); }
        }
        physics_->static_set_triangles(PhysicsWorld::kStaticPaving, tri.data(), tri.size());
        static const bool lp = std::getenv("VIBE_LOG_FEET") != nullptr;
        if (lp) log::infof("[feet] the sloping pads: %zu triangles in the static cells (of %zu pads)", tri.size() / 3, drive_pads_.size());
    }
    physics_->static_stream(&pl, 1);
    // VIBE_LOG_PHYS: the simulated car twice a second - where, its wheels' contact, its origin (the ground line under
    // mid-wheelbase) over car_ground (what it should stand on: the land, a pad, a deck).
    static const bool lg = std::getenv("VIBE_LOG_PHYS") != nullptr;
    if (lg && physics_->vehicle_exists() && frame_number_ % 30 == 0) {
        PhysicsWorld::VehicleState st;
        if (physics_->vehicle_state(st)) {
            const glm::vec3 p(st.body[3]);
            log::infof("[phys] car at (%.1f, %.1f, %.1f) %.1f m/s, wheels on the ground %d%d%d%d, %.2f m over car_ground",
                       p.x, p.y, p.z, double(glm::length(st.velocity)), int(st.wheel_contact[0]), int(st.wheel_contact[1]), int(st.wheel_contact[2]),
                       int(st.wheel_contact[3]), double(p.y - car_ground(p.x, p.z)));
        }
    }
}




} // namespace vibe



