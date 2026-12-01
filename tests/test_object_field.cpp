#include "engine/object_field.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace vibe::objf;

namespace {
Cell make(glm::ivec2 c, float cell_m, int n) {
    Cell C;
    C.c = c;
    for (int i = 0; i < n; ++i)
        C.inst.push_back({ glm::vec3((float(c.x) + 0.5f) * cell_m, 0.0f, (float(c.y) + 0.5f) * cell_m), 0.0f, 1.0f, uint32_t(i % 2) });
    return C;
}
}  // namespace

TEST_CASE("object field: a cell is sorted into runs with a box round everything", "[object_field]") {
    const std::vector<Kind> kinds = { { 1.0f, glm::vec3(0.0f, 1.0f, 0.0f), 3.0f }, { 4.0f, glm::vec3(0.0f, 4.0f, 0.0f), 12.0f } };
    Cell C;
    C.inst = { { glm::vec3(10.0f, 0.0f, 10.0f), 0.0f, 1.0f, 1u },
               { glm::vec3(20.0f, 0.0f, 10.0f), 0.0f, 2.0f, 0u },
               { glm::vec3(30.0f, 5.0f, 10.0f), 0.0f, 0.5f, 1u },
               { glm::vec3(40.0f, 0.0f, 10.0f), 0.0f, 1.0f, 7u } };       // unknown kind: dropped
    finish_cell(C, kinds);
    REQUIRE(C.inst.size() == 3);
    REQUIRE(C.runs.size() == 2);
    REQUIRE(C.runs[0].kind == 0);
    REQUIRE(C.runs[0].count == 1);
    REQUIRE(C.runs[0].max_scale == Catch::Approx(2.0f));
    REQUIRE(C.runs[1].kind == 1);
    REQUIRE(C.runs[1].first == 1);
    REQUIRE(C.runs[1].count == 2);
    REQUIRE(C.runs[1].max_scale == Catch::Approx(1.0f));
    // every instance's sphere lies inside the cell's box
    for (const Inst& I : C.inst) {
        const Kind& K = kinds[I.kind];
        const glm::vec3 m = I.pos + K.centre * I.scale;
        const float r = K.radius * I.scale;
        for (int a = 0; a < 3; ++a) {
            REQUIRE(m[a] - r >= C.bmin[a] - 1e-4f);
            REQUIRE(m[a] + r <= C.bmax[a] + 1e-4f);
        }
    }
}

TEST_CASE("object field: missing cells come nearest first and only within reach", "[object_field]") {
    Field F;
    F.cell_m = 64.0f; F.load_r = 200.0f; F.free_margin = 64.0f;
    const glm::vec2 eye(10.0f, 10.0f);
    const auto all = F.missing(eye, 10000);
    REQUIRE(!all.empty());
    REQUIRE(all[0] == glm::ivec2(0, 0));                      // the eye's own cell first
    float last = -1.0f;
    for (const glm::ivec2& c : all) {
        const float d = F.cell_dist(c, eye);
        REQUIRE(d <= F.load_r);
        REQUIRE(d >= last);
        last = d;
    }
    // a budget is honoured, and what is loaded or pending is not asked for again
    REQUIRE(F.missing(eye, 3).size() == 3);
    REQUIRE(F.add(make({ 0, 0 }, 64.0f, 4), eye));
    const std::vector<glm::ivec2> pending = { all[1] };
    for (const glm::ivec2& c : F.missing(eye, 10000, &pending)) {
        REQUIRE(c != glm::ivec2(0, 0));
        REQUIRE(c != all[1]);
    }
}

TEST_CASE("object field: cells are let go beyond the margin, not at the edge", "[object_field]") {
    Field F;
    F.cell_m = 64.0f; F.load_r = 200.0f; F.free_margin = 64.0f;
    glm::vec2 eye(32.0f, 32.0f);
    for (const glm::ivec2& c : F.missing(eye, 10000)) REQUIRE(F.add(make(c, 64.0f, 2), eye));
    const size_t n0 = F.cells().size();
    REQUIRE(F.instances() == n0 * 2);
    REQUIRE(!F.add(make({ 0, 0 }, 64.0f, 2), eye));           // already there
    REQUIRE(!F.add(make({ 100, 0 }, 64.0f, 2), eye));         // out of reach: dropped
    // a small step: nothing is freed (the margin), though new cells are wanted
    eye.x += 40.0f;
    REQUIRE(F.drop_far(eye) == 0);
    REQUIRE(!F.missing(eye, 10000).empty());
    // far away: everything goes, the index stays consistent
    eye.x += 5000.0f;
    REQUIRE(F.drop_far(eye) == n0);
    REQUIRE(F.cells().empty());
    REQUIRE(F.instances() == 0);
    REQUIRE(!F.has({ 0, 0 }));
}

TEST_CASE("object field: dropping some cells keeps the others findable", "[object_field]") {
    Field F;
    F.cell_m = 10.0f; F.load_r = 100.0f; F.free_margin = 5.0f;
    glm::vec2 eye(0.0f, 0.0f);
    for (const glm::ivec2& c : F.missing(eye, 10000)) F.add(make(c, 10.0f, 1), eye);
    eye = glm::vec2(60.0f, 0.0f);
    F.drop_far(eye);
    size_t n = 0;
    for (const Cell& C : F.cells()) {
        REQUIRE(F.has(C.c));
        REQUIRE(F.cell_dist(C.c, eye) <= F.load_r + F.free_margin);
        n += C.inst.size();
    }
    REQUIRE(n == F.instances());
}

TEST_CASE("object field: size on screen and the far cut", "[object_field]") {
    REQUIRE(sphere_px(1.0f, 100.0f, 600.0f) == Catch::Approx(6.0f));
    REQUIRE(sphere_px(1.0f, 0.0f, 600.0f) == Catch::Approx(1200.0f));      // never divided by zero
    REQUIRE(!far_cut(0.5f, 1000.0f));                // nothing is cut within 1024 m
    REQUIRE(far_cut(0.5f, 1536.0f));                 // under 1 m at 1.5 km
    REQUIRE(!far_cut(1.5f, 1536.0f));
    REQUIRE(far_cut(1.9f, 4000.0f));                 // under 2 m beyond 2 km
    REQUIRE(!far_cut(2.5f, 4000.0f));
}
