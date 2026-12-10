// The mesh parts' levels of detail (engine/mesh_lod.h): the halving chain and the pick.
#include "engine/mesh_lod.h"
#include "engine/vk_engine/part_lod.h"      // (kMeshLodPxDefault, kShadowLodScale)

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>

#include <cmath>
#include <string>
#include <vector>

using namespace vibe;

namespace {
// A UV sphere of radius 1: smooth (shared vertices) or flat-shaded (three vertices a face).
void sphere(int seg, bool flat, std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    std::vector<glm::vec3> p;
    for (int j = 0; j <= seg; ++j)
        for (int i = 0; i <= 2 * seg; ++i) {
            const float th = 3.14159265f * float(j) / float(seg), ph = 3.14159265f * float(i) / float(seg);
            p.push_back({ std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph) });
        }
    std::vector<uint32_t> t;
    const int row = 2 * seg + 1;
    for (int j = 0; j < seg; ++j)
        for (int i = 0; i < 2 * seg; ++i) {
            const uint32_t a = uint32_t(j * row + i), b = a + 1, c = a + uint32_t(row), d = c + 1;
            if (j > 0) t.insert(t.end(), { a, c, b });
            if (j < seg - 1) t.insert(t.end(), { b, c, d });
        }
    v.clear(); idx.clear();
    if (!flat) {
        for (const auto& q : p) v.push_back({ q, q, glm::vec2(0.0f) });
        idx = t;
        return;
    }
    for (size_t k = 0; k < t.size(); k += 3) {
        const glm::vec3 n = glm::normalize(glm::cross(p[t[k + 1]] - p[t[k]], p[t[k + 2]] - p[t[k]]));
        for (int m = 0; m < 3; ++m) { idx.push_back(uint32_t(v.size())); v.push_back({ p[t[k + m]], n, glm::vec2(0.0f) }); }
    }
}
}  // namespace

TEST_CASE("mesh_lod: a chain of halving levels, errors growing, down to a few dozen triangles", "[mesh_lod]") {
    for (bool flat : { false, true }) {
        std::vector<Vertex> v; std::vector<uint32_t> idx;
        sphere(48, flat, v, idx);                       // ~9000 triangles
        const MeshLods L = build_mesh_lods(v.data(), v.size(), idx.data(), idx.size());
        INFO("flat " << flat << ", levels " << L.levels);
        REQUIRE(L.levels >= 5);
        uint32_t prev = uint32_t(idx.size());
        float prev_err = 0.0f;
        for (int k = 0; k < L.levels; ++k) {
            REQUIRE(L.count[k] % 3 == 0);
            REQUIRE(L.count[k] <= prev - prev / 5);         // at least a fifth fewer each time
            REQUIRE(L.error[k] >= prev_err);                // the errors only grow
            REQUIRE(L.error[k] < 1.0f);                     // (radius 1: never the whole thing)
            prev = L.count[k]; prev_err = L.error[k];
            for (uint32_t i = 0; i < L.count[k]; ++i) REQUIRE(L.indices[L.first[k] + i] < v.size());
        }
        REQUIRE(prev / 3 <= 400);                           // the last level is small
    }
}

TEST_CASE("mesh_lod: the pick - whole when near, coarser with distance, error bounded on the screen", "[mesh_lod]") {
    std::vector<Vertex> v; std::vector<uint32_t> idx;
    sphere(48, false, v, idx);
    const MeshLods L = build_mesh_lods(v.data(), v.size(), idx.data(), idx.size());
    REQUIRE(L.levels >= 4);
    const float px_m = 0.5f * 1080.0f / std::tan(0.5f * 1.2f), half_h = 540.0f;      // 1080 lines, ~69 degrees
    const float diag = std::sqrt(12.0f);
    int prev = -1;
    for (float d : { 1.0f, 5.0f, 20.0f, 80.0f, 300.0f, 1200.0f, 5000.0f }) {
        const int lod = pick_mesh_lod(L.error, L.count, L.levels, uint32_t(idx.size()), diag, d, px_m, half_h, 1.0f, 1.0f);
        REQUIRE(lod >= prev);                               // never finer further off
        if (lod >= 0) REQUIRE(L.error[lod] * px_m / d <= kMaxErrPx + 1e-3f);
        prev = lod;
    }
    REQUIRE(pick_mesh_lod(L.error, L.count, L.levels, uint32_t(idx.size()), diag, 1.0f, px_m, half_h, 1.0f, 1.0f) == -1);
    REQUIRE(pick_mesh_lod(L.error, L.count, L.levels, uint32_t(idx.size()), diag, 5000.0f, px_m, half_h, 1.0f, 1.0f) == L.levels - 1);
}

TEST_CASE("mesh_lod: a looser tolerance never picks a finer level, and its error stays within the cap", "[mesh_lod][lod_px]") {
    // (the setting mesh_lod_px and the sun map's multiple of it: part_lod.h)
    std::vector<Vertex> v; std::vector<uint32_t> idx;
    sphere(48, false, v, idx);
    const MeshLods L = build_mesh_lods(v.data(), v.size(), idx.data(), idx.size());
    REQUIRE(L.levels >= 4);
    const float px_m = 0.5f * 720.0f / std::tan(0.5f * 1.2f), half_h = 360.0f;
    const float diag = std::sqrt(12.0f);
    bool coarser_somewhere = false;
    for (float d : { 1.0f, 3.0f, 8.0f, 20.0f, 50.0f, 120.0f, 300.0f, 800.0f, 2000.0f }) {
        int prev = -2;
        for (float px : { 1.0f, 2.0f, 4.0f, 8.0f }) {
            const int lod = pick_mesh_lod(L.error, L.count, L.levels, uint32_t(idx.size()), diag, d, px_m, half_h, px, 1.0f);
            if (prev != -2) { REQUIRE(lod >= prev); coarser_somewhere = coarser_somewhere || lod > prev; }
            if (lod >= 0) REQUIRE(L.error[lod] * px_m / d <= kMaxErrPx * px + 1e-3f);
            prev = lod;
        }
    }
    REQUIRE(coarser_somewhere);
    // the default: a pixel (what showed no difference), and the sun map looser than the camera
    REQUIRE(kMeshLodPxDefault >= 1.0f);
    REQUIRE(kShadowLodScale >= 1.0f);
}

TEST_CASE("mesh_lod: a rough surface still gets levels (a step that will not go is tried with a larger error)", "[mesh_lod]") {
    // a boulder: every vertex stands off the sphere by up to a tenth of the radius - half the
    // triangles cannot go within the first steps' small errors (it got NO level before 2026-12-01)
    std::vector<Vertex> v; std::vector<uint32_t> idx;
    sphere(48, false, v, idx);
    uint32_t s = 12345u;
    for (Vertex& q : v) {
        s = s * 1664525u + 1013904223u;
        q.position *= 1.0f + 0.2f * (float((s >> 8) & 0xFFFFu) / 65535.0f - 0.5f);
    }
    const MeshLods L = build_mesh_lods(v.data(), v.size(), idx.data(), idx.size());
    REQUIRE(L.levels >= 3);
    uint32_t prev = uint32_t(idx.size());
    float perr = 0.0f;
    for (int k = 0; k < L.levels; ++k) {
        REQUIRE(L.count[k] < prev);                     // fewer triangles each level
        REQUIRE(L.error[k] >= perr);                    // and the error it makes is told, growing
        prev = L.count[k]; perr = L.error[k];
    }
    REQUIRE(L.count[L.levels - 1] <= idx.size() / 8);
}

TEST_CASE("mesh_lod: levels prepared beforehand are taken once, by the same arrays only", "[mesh_lod]") {
    std::vector<Vertex> v; std::vector<uint32_t> idx;
    sphere(32, false, v, idx);
    const MeshLods made = build_mesh_lods(v.data(), v.size(), idx.data(), idx.size());
    REQUIRE(made.levels >= 1);
    prepare_mesh_lods(v.data(), v.size(), idx.data(), idx.size());          // (a worker's part)
    // a copy of the same mesh is other arrays: it does not take what waits for the first
    std::vector<Vertex> v2 = v; std::vector<uint32_t> idx2 = idx;
    const MeshLods other = build_mesh_lods_cached(v2.data(), v2.size(), idx2.data(), idx2.size());
    REQUIRE(other.levels == made.levels);
    // the one it was prepared for gets the same levels ...
    const MeshLods got = build_mesh_lods_cached(v.data(), v.size(), idx.data(), idx.size());
    REQUIRE(got.levels == made.levels);
    REQUIRE(got.indices == made.indices);
    // ... and many prepared, never taken, do not pile up without end (the next call still answers)
    for (int k = 1; k <= 20; ++k) prepare_mesh_lods(v.data(), v.size(), idx.data(), idx.size() - size_t(3 * k));      // (other counts: other meshes)
    const MeshLods again = build_mesh_lods_cached(v.data(), v.size(), idx.data(), idx.size());
    REQUIRE(again.levels == made.levels);
}

// Fine detail (LevelMesh::show_m - e.g. the launch site's bolts, labels and gratings,
// tools/rocket/pad_kit.py zones d<metres>_*): not drawn beyond its distance, whatever its size.
#include "engine/vk_engine/part_lod.h"
namespace {
struct ShowPart { glm::vec3 bmin{0.0f}, bmax{1.0f}; glm::vec4 emissive{0.0f}; float show_m = 0.0f; };
}
TEST_CASE("a part marked as fine detail is cut beyond its distance", "[mesh_lod][show]") {
    ShowPart p;
    p.bmin = glm::vec3(-4.0f, 0.0f, -4.0f); p.bmax = glm::vec3(4.0f, 2.0f, 4.0f);
    // no mark: only the far small-object rule (beyond 1024 m)
    CHECK_FALSE(vibe::part_far_cut(p, glm::vec3(300.0f, 1.0f, 0.0f)));
    p.show_m = 70.0f;
    CHECK_FALSE(vibe::part_far_cut(p, glm::vec3(0.0f, 1.0f, 0.0f)));        // inside its box
    CHECK_FALSE(vibe::part_far_cut(p, glm::vec3(60.0f, 1.0f, 0.0f)));       // 56 m from the box
    CHECK(vibe::part_far_cut(p, glm::vec3(80.0f, 1.0f, 0.0f)));             // 76 m from the box
    // the distance is to the box, not to its middle: a long part seen from its end stays
    p.bmax.x = 200.0f;
    CHECK_FALSE(vibe::part_far_cut(p, glm::vec3(260.0f, 1.0f, 0.0f)));
    // a lamp is never cut
    p.bmax.x = 4.0f; p.emissive.a = 1.0f;
    CHECK_FALSE(vibe::part_far_cut(p, glm::vec3(500.0f, 1.0f, 0.0f)));
}

// A part's FAR SHAPE (2026-12-10; a package group's `@-<m>`: the mall's oak slat walls, a flat panel in their mean tone)
// is drawn only beyond its distance - exactly where the fine detail of the same name stops: never both, never neither.
TEST_CASE("a part's far shape is cut within its distance, the fine detail beside it beyond", "[mesh_lod][show]") {
    ShowPart near_p, far_p;
    near_p.bmin = far_p.bmin = glm::vec3(-5.5f, 5.4f, -5.0f); near_p.bmax = far_p.bmax = glm::vec3(5.5f, 7.4f, 5.0f);
    near_p.show_m = 14.0f; far_p.show_m = -14.0f;
    for (float x = 0.0f; x < 120.0f; x += 0.25f) {
        const glm::vec3 eye(x, 1.7f, 0.0f);
        CHECK(vibe::part_far_cut(near_p, eye) != vibe::part_far_cut(far_p, eye));
    }
    CHECK(vibe::part_far_cut(far_p, glm::vec3(0.0f, 1.7f, 0.0f)));          // inside: the slats, not the panel
    CHECK_FALSE(vibe::part_far_cut(far_p, glm::vec3(40.0f, 1.7f, 0.0f)));   // 34 m off: the panel
}

// BUILDINGS' LEVELS AND FAR CARDS (2026-12-04; docs/ARCHITECTURE.md "Buildings' levels and far cards").
// A displaced (SSDM) part is whole only where ssdm.cpp may draw it again; beyond, it takes its levels.
TEST_CASE("a displaced part takes its levels beyond the displacement's reach", "[mesh_lod][part_imp]") {
    CHECK_FALSE(vibe::part_ssdm_whole(0.0f, 5.0f));                         // not displaced: never forced whole
    CHECK(vibe::part_ssdm_whole(0.02f, 5.0f));                              // near: whole (the height feed draws the whole mesh)
    CHECK(vibe::part_ssdm_whole(0.02f, vibe::kSsdmWholeWithin));
    CHECK_FALSE(vibe::part_ssdm_whole(0.02f, vibe::kSsdmWholeWithin + 1.0f));      // beyond: its levels
    CHECK_FALSE(vibe::part_ssdm_whole(0.16f, 400.0f));
}

#include "engine/vk_engine/part_imp_rules.h"
// Which parts may stand on a far card: static buildings yes, whatever their list; glass, swaying, moving,
// rock kit pieces, roads and aprons no.
TEST_CASE("far cards take every static building part, not what moves, glass, rocks or ground", "[mesh_lod][part_imp]") {
    using vibe::ImpSkip; using vibe::imp_skip_reason;
    const glm::vec3 house(12.0f, 9.0f, 10.0f);
    CHECK(imp_skip_reason(5, false, false, -1, false, house) == ImpSkip::None);
    CHECK(imp_skip_reason(-7, false, false, -1, false, house) == ImpSkip::None);         // the tower's windows are baked
    CHECK(imp_skip_reason(-3, false, false, -1, false, house) == ImpSkip::Glass);
    CHECK(imp_skip_reason(5, true, false, -1, false, house) == ImpSkip::Sway);
    CHECK(imp_skip_reason(5, false, true, -1, false, house) == ImpSkip::Moving);         // a car, the bus, a door
    CHECK(imp_skip_reason(5, false, false, 3, false, house) == ImpSkip::Rock);
    CHECK(imp_skip_reason(5, false, false, -1, true, house) == ImpSkip::Empty);
    CHECK(imp_skip_reason(5, false, false, -1, false, glm::vec3(160.0f, 30.0f, 20.0f)) == ImpSkip::Wide);
    CHECK(imp_skip_reason(5, false, false, -1, false, glm::vec3(60.0f, 0.4f, 40.0f)) == ImpSkip::Flat);     // an apron
    CHECK(imp_skip_reason(5, false, false, -1, false, glm::vec3(60.0f, 12.0f, 40.0f)) == ImpSkip::None);   // a hangar
    CHECK(imp_skip_reason(5, false, false, -1, false, glm::vec3(80.0f, 6.0f, 36.0f)) == ImpSkip::None);    // a row of houses (under a tenth of its length, but a storey high)
    CHECK(imp_skip_reason(5, false, false, -1, false, glm::vec3(30.0f, 1.2f, 18.0f)) == ImpSkip::Flat);    // a canopy's roof slab
    CHECK(std::string(vibe::imp_skip_name(ImpSkip::Flat)) == "flat");
}

// THE BEACH'S PARASOLS (2026-12-10): their white gores (`beds<n>.f_white`, one group of a few parasols) vanished
// close up - a coarser level was picked within metres. A gore is a TWO-SIDED sheet (tools/beach/beach_lib.py sheet:
// each triangle twice, back to back). Welded by position the two sides close every edge, so the simplifier finds no
// border: it folds a gore onto itself along its own plane and reports almost no error. A level must not lose a
// sheet and still call its error small.
namespace {
float tri_area(const std::vector<Vertex>& v, const uint32_t* t, size_t n) {
    float a = 0.0f;
    for (size_t k = 0; k + 2 < n; k += 3) a += 0.5f * glm::length(glm::cross(v[t[k + 1]].position - v[t[k]].position, v[t[k + 2]].position - v[t[k]].position));
    return a;
}
// The white half of a few parasols: 8 gores each, every other one white, a 4 x 2 grid of quads a gore, two-sided.
void parasol_gores(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    v.clear(); idx.clear();
    const float r = 1.55f;
    for (int p = 0; p < 3; ++p) {
        const glm::vec3 c(float(p) * 6.5f, 2.25f, 0.0f);
        for (int g = 0; g < 8; g += 2) {
            const float a0 = 6.2831853f * float(g) / 8.0f, a1 = 6.2831853f * float(g + 1) / 8.0f;
            auto P = [&](int t, int s) {
                const float a = a0 + (a1 - a0) * float(s) / 2.0f, tt = float(t) / 4.0f;
                return c + glm::vec3(r * tt * std::cos(a), 0.1f - 0.52f * tt + 0.06f * std::sin(3.14159f * tt), r * tt * std::sin(a));
            };
            for (int t = 0; t < 4; ++t)
                for (int s = 0; s < 2; ++s) {
                    const glm::vec3 q[4] = { P(t, s), P(t, s + 1), P(t + 1, s + 1), P(t + 1, s) };
                    const glm::vec3 n = glm::normalize(glm::cross(q[1] - q[0], q[3] - q[0]));
                    for (int side = 0; side < 2; ++side)
                        for (int k : { 0, 1, 2, 0, 2, 3 }) {
                            const int kk = side ? (k == 1 ? 3 : k == 3 ? 1 : k) : k;
                            idx.push_back(uint32_t(v.size()));
                            v.push_back({ q[kk], side ? -n : n, glm::vec2(0.0f) });
                        }
                }
        }
    }
}
}  // namespace

TEST_CASE("mesh_lod: a two-sided sheet (cloth) never loses its area at a level that claims a small error", "[mesh_lod]") {
    std::vector<Vertex> v; std::vector<uint32_t> idx;
    parasol_gores(v, idx);                              // 3 x 4 gores x 32 triangles = 384
    const MeshLods L = build_mesh_lods(v.data(), v.size(), idx.data(), idx.size());
    const float whole = tri_area(v, idx.data(), idx.size());
    for (int k = 0; k < L.levels; ++k) {
        const float kept = tri_area(v, L.indices.data() + L.first[k], L.count[k]) / whole;
        INFO("level " << k << ": " << L.count[k] / 3 << " triangles, error " << L.error[k] << " m, area kept " << kept);
        if (L.error[k] < 0.3f) REQUIRE(kept > 0.85f);    // (a gore is 1.5 m long: an error of a fifth of it would show)
    }
    // ... and so the parasol is whole at the distance the owner stood (5 m, a 1280 x 720 picture)
    const float diag = 14.0f;
    REQUIRE(pick_mesh_lod(L.error, L.count, L.levels, uint32_t(idx.size()), diag, 5.0f, 624.0f, 360.0f, kMeshLodPxDefault, 1.0f) == -1);
}
