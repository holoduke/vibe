// A place's far stand-in made by the pipeline (engine/far_model.h): merged by material, coarse, without what is small,
// fine detail, glass or what sways.
#include "engine/far_model.h"

#include <catch2/catch_test_macros.hpp>
#include <glm/glm.hpp>

#include <cmath>

using namespace vibe;

namespace {
// A sphere-ish blob of n x n quads (enough triangles for the levels of detail to be made) at `c`, radius r.
game::LevelMesh blob(glm::vec3 c, float r, int tex, int n = 24) {
    game::LevelMesh m;
    m.tex_albedo = m.tex_normal = tex;
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            const float th = 3.14159265f * float(j) / float(n), ph = 6.2831853f * float(i) / float(n);
            const glm::vec3 d(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph));
            m.verts.push_back({ c + r * d, d, float(i) / float(n), float(j) / float(n) });
        }
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const uint32_t a = uint32_t(j * (n + 1) + i), b = a + 1, d = a + uint32_t(n + 1), e = d + 1;
            m.idx.insert(m.idx.end(), { a, d, b, b, d, e });
        }
    for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
    return m;
}
}  // namespace

TEST_CASE("far model: merged by material, coarser, the small and the fine left out", "[farmodel]") {
    std::vector<game::LevelMesh> parts;
    parts.push_back(blob({ 0, 0, 0 }, 10.0f, 24));          // concrete
    parts.push_back(blob({ 40, 0, 0 }, 10.0f, 24));         // concrete: the same part as the first
    parts.push_back(blob({ 0, 0, 40 }, 10.0f, -1));         // paint
    parts.push_back(blob({ 80, 0, 0 }, 0.3f, 24));          // a bollard: too small to be seen from far
    game::LevelMesh fine = blob({ 0, 30, 0 }, 10.0f, 24); fine.show_m = 200.0f; parts.push_back(fine);
    game::LevelMesh glass = blob({ 0, -30, 0 }, 10.0f, -3); parts.push_back(glass);
    far_model::Stats st;
    const auto fm = far_model::build(parts, 2.0f, 3.0f, &st);
    REQUIRE(fm.size() == 2);                                 // one part a material
    CHECK(st.groups_in == 6);
    CHECK(st.groups_kept == 3);
    CHECK(st.tris_out < st.tris_in / 2);                      // coarse levels, and the left-out parts
    size_t tris = 0;
    for (const auto& m : fm) {
        tris += m.idx.size() / 3;
        for (uint32_t i : m.idx) REQUIRE(i < m.verts.size());
        CHECK(m.show_m == 0.0f);
        if (m.tex_albedo == 24) { CHECK(m.bmin.x <= -9.0f); CHECK(m.bmax.x >= 49.0f); }      // both blobs in one part
    }
    CHECK(tris == st.tris_out);
    CHECK(tris < 3 * 24 * 24 * 2);
}
