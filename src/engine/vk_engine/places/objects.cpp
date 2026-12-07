// Object fields: lots of objects of a few shared kinds, streamed by map cell
// (engine/object_field.h; docs/ARCHITECTURE.md "Object fields").
//
// Every other mesh part in the engine is one CastleMeshGpu of its own: 500 bytes, its own box,
// its place in the flat list every pass walks. That is right for a castle's hundred pieces; it is
// not a way to stand fifty thousand crates, posts, stones or huts in a landscape.
//
// Here an object is 24 bytes (place, turn, size, kind). A KIND holds the meshes - made once by
// make_mesh_part, so they have the levels of detail every part gets and ONE ray-tracing structure
// however many of them stand. Objects live in map cells that a worker thread fills from a rule
// (a pure function of the cell's coordinates) when the eye comes within reach, and that are let
// go beyond it.
//
//   DRAW     objects_visible, once a frame from cull_mesh_parts: cell by cell (box against the
//            view), then run by run (all of one kind in the cell: too small from here? beyond the
//            far cut?), and only then object by object (sphere against the view, size, level). What
//            passes goes into the batched mesh-part draws (mesh_part_cull.cpp): the GPU tests each
//            against last frame's depth and every one of them is drawn by the pass's ONE indirect
//            draw, from ONE copy of the kind's geometry in the shared buffers.
//   TRACE    objects_near_rt: the objects that look biggest from the eye (radius / distance), a few
//            thousand at most, as instances of their kind's structure (rt.cpp) - so they cast and
//            take ray-traced shadows.
//   COLLIDE  obj_cols_: boxes of the solid kinds within 60 m (props.cpp's near set, the cars' set).
//
// Not here: the sun's shadow MAP (read by grass and water only; the objects' own shadows are rays),
// far cards for groups of objects (a kind's coarsest level is a few dozen triangles and the cuts
// above drop what is under a pixel and a half), other charts than home's.
//
// VIBE_TEST_OBJECTS=<n>: a test field - n objects per 64 m cell of four made-up kinds (crate,
// barrel, boulder, post), out to VIBE_TEST_OBJECTS_R metres (default 1500). VIBE_LOG_OBJECTS=1:
// every 2 s what is loaded, what was drawn and what it cost. VIBE_NO_OBJECTS=1: none.

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/jobs.h"
#include "engine/vk_engine/part_lod.h"
#include "engine/object_field.h"
#include "engine/frustum.h"
#include "engine/globe.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "engine/terrain.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <string>

namespace vibe {

struct VulkanEngine::ObjectsState {
    struct Part { glm::vec3 lo{0.0f}, hi{0.0f}; int levels = 0; glm::vec4 consts[4]{}; };
    struct Kind {
        std::string name;
        std::vector<CastleMeshGpu> parts;      // the model, round its own origin (foot at y = 0)
        std::vector<Part> info;
        glm::vec3 lo{0.0f}, hi{0.0f};
        bool collide = false;
    };
    std::vector<Kind> kinds;
    std::vector<objf::Kind> kinfo;                // the same, as the field's table
    struct Layer {
        objf::Field field;
        ObjFill fill;
        std::future<std::vector<objf::Cell>> job;
        std::vector<glm::ivec2> pending;
    };
    std::vector<Layer> layers;
    std::vector<ObjDraw> draw;                    // this frame's (objects_visible)
    uint64_t draw_frame = ~0ull;
    std::vector<ObjDraw> near_rt;                 // the ray-traced ones (objects_poll)
    glm::vec3 near_eye{1e9f};
    uint64_t changed = 0, near_changed = ~0ull;   // the fields' contents changed / what the near lists were made from
    // VIBE_LOG_OBJECTS
    double vis_us = 0.0;
    uint32_t vis_frames = 0;
    uint64_t st_cells = 0, st_cells_in = 0, st_runs = 0, st_inst = 0, st_drawn = 0;
    bool test_tried = false;
};

namespace {

const bool kOff = std::getenv("VIBE_NO_OBJECTS") != nullptr;
const bool kLog = std::getenv("VIBE_LOG_OBJECTS") != nullptr;

// model = translate(pos) x turn(yaw) x scale
glm::mat4 inst_matrix(const objf::Inst& I) {
    const float c = std::cos(I.yaw) * I.scale, s = std::sin(I.yaw) * I.scale;
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(c, 0.0f, -s, 0.0f);
    m[1] = glm::vec4(0.0f, I.scale, 0.0f, 0.0f);
    m[2] = glm::vec4(s, 0.0f, c, 0.0f);
    m[3] = glm::vec4(I.pos, 1.0f);
    return m;
}

// The box lo .. hi of the model, where the instance stands (the box round the turned box).
void inst_box(const objf::Inst& I, const glm::vec3& lo, const glm::vec3& hi, glm::vec3& wlo, glm::vec3& whi) {
    const float c = std::cos(I.yaw), s = std::sin(I.yaw);
    const glm::vec3 m = 0.5f * (lo + hi), e = 0.5f * (hi - lo);
    const glm::vec3 wc = I.pos + I.scale * glm::vec3(c * m.x + s * m.z, m.y, -s * m.x + c * m.z);
    const glm::vec3 we = I.scale * glm::vec3(std::abs(c) * e.x + std::abs(s) * e.z, e.y, std::abs(s) * e.x + std::abs(c) * e.z);
    wlo = wc - we; whi = wc + we;
}

// ---- the test field's made-up models ----
void quad(game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {      // a b c d round the outward normal
    const glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
    const uint32_t base = uint32_t(m.verts.size());
    const glm::vec3 p[4] = { a, b, c, d };
    const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int k = 0; k < 4; ++k) { m.verts.push_back({ p[k], n, uv[k][0], uv[k][1] }); m.bmin = glm::min(m.bmin, p[k]); m.bmax = glm::max(m.bmax, p[k]); }
    for (uint32_t i : { 0u, 1u, 2u, 0u, 2u, 3u }) m.idx.push_back(base + i);
}
void box(game::LevelMesh& m, glm::vec3 lo, glm::vec3 hi) {
    const glm::vec3 a(lo.x, lo.y, lo.z), b(hi.x, lo.y, lo.z), c(hi.x, lo.y, hi.z), d(lo.x, lo.y, hi.z);
    const glm::vec3 e(lo.x, hi.y, lo.z), f(hi.x, hi.y, lo.z), g(hi.x, hi.y, hi.z), h(lo.x, hi.y, hi.z);
    quad(m, e, h, g, f);      // top
    quad(m, a, b, c, d);      // bottom
    quad(m, d, c, g, h);      // +z
    quad(m, b, a, e, f);      // -z
    quad(m, c, b, f, g);      // +x
    quad(m, a, d, h, e);      // -x
}
// A surface of revolution round the y axis: rings (radius, height), `seg` sides, smooth; closed at the top.
void lathe(game::LevelMesh& m, const std::vector<glm::vec2>& prof, int seg, float bump = 0.0f, uint32_t seed = 0) {
    const uint32_t base = uint32_t(m.verts.size());
    const int rings = int(prof.size());
    auto noise = [&](int r, int s) {
        uint32_t h = uint32_t(r) * 73856093u ^ uint32_t(s % seg) * 19349663u ^ seed * 83492791u;
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
        return float(h & 0xFFFFu) / 65535.0f - 0.5f;
    };
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s <= seg; ++s) {
            const float a = 6.2831853f * float(s) / float(seg);
            const float rad = prof[size_t(r)].x * (1.0f + bump * noise(r, s));
            const glm::vec3 p(std::cos(a) * rad, prof[size_t(r)].y * (1.0f + 0.4f * bump * noise(r + 97, s)), std::sin(a) * rad);
            m.verts.push_back({ p, glm::vec3(0.0f, 1.0f, 0.0f), float(s) / float(seg), float(r) / float(rings - 1) });
            m.bmin = glm::min(m.bmin, p); m.bmax = glm::max(m.bmax, p);
        }
    for (int r = 0; r + 1 < rings; ++r)
        for (int s = 0; s < seg; ++s) {
            const uint32_t i0 = base + uint32_t(r * (seg + 1) + s), i1 = i0 + 1, i2 = i0 + uint32_t(seg + 1), i3 = i2 + 1;
            for (uint32_t i : { i0, i2, i1, i1, i2, i3 }) m.idx.push_back(i);
        }
    // normals from the faces
    std::vector<glm::vec3> nn(m.verts.size() - base, glm::vec3(0.0f));
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        const uint32_t a = m.idx[i], b = m.idx[i + 1], c = m.idx[i + 2];
        if (a < base) continue;
        const glm::vec3 n = glm::cross(m.verts[b].p - m.verts[a].p, m.verts[c].p - m.verts[a].p);
        nn[a - base] += n; nn[b - base] += n; nn[c - base] += n;
    }
    for (int r = 0; r < rings; ++r) { nn[size_t(r * (seg + 1) + seg)] += nn[size_t(r * (seg + 1))]; nn[size_t(r * (seg + 1))] = nn[size_t(r * (seg + 1) + seg)]; }      // (the seam)
    for (size_t i = 0; i < nn.size(); ++i) m.verts[base + i].n = glm::length(nn[i]) > 1e-12f ? glm::normalize(nn[i]) : glm::vec3(0.0f, 1.0f, 0.0f);
}

uint32_t hash2(int x, int z, uint32_t k) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(z) * 0xd8163841u ^ k * 0xcb1ab31fu;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}
float rnd(uint32_t& s) { s = s * 1664525u + 1013904223u; return float((s >> 8) & 0xFFFFFFu) / 16777216.0f; }

}  // namespace

// A kind from its meshes (round the model's own origin, its foot at y = 0). Returns its number.
int VulkanEngine::objects_add_kind(const char* name, std::vector<game::LevelMesh>& meshes, bool collide) {
    if (!objects_) objects_ = new ObjectsState();
    ObjectsState& O = *objects_;
    ObjectsState::Kind K;
    K.name = name;
    K.collide = collide;
    K.lo = glm::vec3(1e30f); K.hi = glm::vec3(-1e30f);
    for (const game::LevelMesh& lm : meshes) {
        if (lm.verts.empty() || lm.idx.empty()) continue;
        K.parts.push_back(make_mesh_part(lm));
        ObjectsState::Part P;
        P.lo = lm.bmin; P.hi = lm.bmax;
        P.levels = part_lod_levels(K.parts.back());
        K.info.push_back(P);
        K.lo = glm::min(K.lo, lm.bmin); K.hi = glm::max(K.hi, lm.bmax);
    }
    if (K.parts.empty()) return -1;
    build_mesh_part_blas(K.parts);
    objf::Kind I;
    I.centre = 0.5f * (K.lo + K.hi);
    I.radius = 0.5f * glm::length(K.hi - K.lo);
    const glm::vec3 e = 0.5f * (K.hi - K.lo);
    I.half_sum = e.x + e.y + e.z;
    size_t tris = 0;
    int levels = 0;
    for (const CastleMeshGpu& g : K.parts) { tris += g.mesh.index_count / 3; levels = std::max(levels, g.lod_levels); }
    log::infof("[objects] kind %zu '%s': %zu parts, %zu triangles, up to %d coarser levels, %.1f m across%s", O.kinds.size(), name, K.parts.size(), tris,
               levels, double(2.0f * I.radius), collide ? ", solid" : "");
    O.kinds.push_back(std::move(K));
    O.kinfo.push_back(I);
    return int(O.kinds.size()) - 1;
}

// A layer: what stands in a cell is what `fill` says (called on a worker thread: it may read the
// ground and the roads, nothing that changes). Cells of cell_m metres, loaded within load_r of the eye.
int VulkanEngine::objects_add_layer(float cell_m, float load_r, ObjFill fill) {
    if (!objects_) objects_ = new ObjectsState();
    objects_->layers.emplace_back();
    ObjectsState::Layer& L = objects_->layers.back();
    L.field.cell_m = cell_m;
    L.field.load_r = load_r;
    L.field.free_margin = 1.5f * cell_m;
    L.fill = std::move(fill);
    return int(objects_->layers.size()) - 1;
}

// VIBE_TEST_OBJECTS=<n>: four kinds, n to a 64 m cell, on the land and off the roads.
void VulkanEngine::objects_test_setup() {
    const char* e = std::getenv("VIBE_TEST_OBJECTS");
    if (!e) return;
    const int per_cell = std::clamp(std::atoi(e), 1, 2000);
    const float reach = std::getenv("VIBE_TEST_OBJECTS_R") ? std::clamp(float(std::atof(std::getenv("VIBE_TEST_OBJECTS_R"))), 100.0f, 8000.0f) : 1500.0f;
    auto base = [](glm::vec3 tint) { game::LevelMesh m; m.tex_albedo = m.tex_normal = -1; m.relief = 0.0f; m.tint = m.fallback = tint; return m; };
    int kind[4];
    {   // a crate with battens
        std::vector<game::LevelMesh> ms;
        game::LevelMesh m = base(glm::vec3(0.52f, 0.38f, 0.22f));
        box(m, glm::vec3(-0.5f, 0.0f, -0.5f), glm::vec3(0.5f, 1.0f, 0.5f));
        game::LevelMesh b = base(glm::vec3(0.34f, 0.24f, 0.13f));
        for (int k = 0; k < 4; ++k) {
            const float sx = (k & 1) ? 0.44f : -0.52f, sz = (k & 2) ? 0.44f : -0.52f;
            box(b, glm::vec3(sx, 0.0f, sz), glm::vec3(sx + 0.08f, 1.02f, sz + 0.08f));
        }
        ms.push_back(std::move(m)); ms.push_back(std::move(b));
        kind[0] = objects_add_kind("crate", ms, true);
    }
    {   // a barrel
        std::vector<game::LevelMesh> ms;
        game::LevelMesh m = base(glm::vec3(0.16f, 0.30f, 0.48f));
        std::vector<glm::vec2> p;
        p.push_back({ 0.0f, 0.0f }); p.push_back({ 0.30f, 0.0f });
        for (int i = 0; i <= 16; ++i) { const float t = float(i) / 16.0f; p.push_back({ 0.30f + 0.045f * std::sin(t * 3.14159f) + ((i % 5 == 0) ? 0.012f : 0.0f), 0.02f + 0.86f * t }); }
        p.push_back({ 0.27f, 0.90f }); p.push_back({ 0.27f, 0.86f }); p.push_back({ 0.0f, 0.86f });
        lathe(m, p, 40);
        ms.push_back(std::move(m));
        kind[1] = objects_add_kind("barrel", ms, true);
    }
    {   // a boulder (detailed on purpose: the levels of detail have work to do)
        std::vector<game::LevelMesh> ms;
        game::LevelMesh m = base(glm::vec3(0.42f, 0.40f, 0.37f));
        std::vector<glm::vec2> p;
        for (int i = 0; i <= 40; ++i) { const float t = float(i) / 40.0f; p.push_back({ std::max(0.0f, std::sin(t * 3.14159f)) * 0.9f * (0.75f + 0.25f * t), -0.15f + 1.25f * t * (1.4f - 0.4f * t) }); }
        lathe(m, p, 96, 0.22f, 7u);
        ms.push_back(std::move(m));
        kind[2] = objects_add_kind("boulder", ms, true);
    }
    {   // a post with a head
        std::vector<game::LevelMesh> ms;
        game::LevelMesh m = base(glm::vec3(0.30f, 0.31f, 0.33f));
        lathe(m, { { 0.0f, 0.0f }, { 0.12f, 0.0f }, { 0.10f, 0.3f }, { 0.06f, 0.5f }, { 0.05f, 4.2f }, { 0.0f, 4.2f } }, 12);
        box(m, glm::vec3(-0.35f, 4.1f, -0.12f), glm::vec3(0.35f, 4.25f, 0.12f));
        ms.push_back(std::move(m));
        kind[3] = objects_add_kind("post", ms, false);
    }
    for (int k : kind) if (k < 0) return;
    const float wl = rt_.water_level;
    objects_add_layer(64.0f, reach, [per_cell, wl, kind](glm::ivec2 c, float cell_m, std::vector<objf::Inst>& out) {
        uint32_t s = hash2(c.x, c.y, 1u);
        for (int i = 0; i < per_cell; ++i) {
            const float x = (float(c.x) + rnd(s)) * cell_m, z = (float(c.y) + rnd(s)) * cell_m;
            const float pick = rnd(s), size = rnd(s), yaw = rnd(s) * 6.2831853f;
            const float y = world_ground_height(x, z, wl, 9);
            if (y < wl + 0.3f || highway::distance(x, z) < 9.0f) continue;
            objf::Inst I;
            I.pos = glm::vec3(x, y, z);
            I.yaw = yaw;
            if (pick < 0.50f)      { I.kind = uint32_t(kind[0]); I.scale = 0.7f + 0.7f * size; }
            else if (pick < 0.75f) { I.kind = uint32_t(kind[1]); I.scale = 0.9f + 0.3f * size; }
            else if (pick < 0.95f) { I.kind = uint32_t(kind[2]); I.scale = 0.5f + 2.5f * size * size; }
            else                   { I.kind = uint32_t(kind[3]); I.scale = 1.0f; }
            out.push_back(I);
        }
    });
    log::infof("[objects] test field: %d objects to a 64 m cell, loaded within %.0f m", per_cell, double(reach));
}

// Once a frame in the update (game_loop.cpp): cells in and out, and the near lists.
void VulkanEngine::objects_poll() {
    if (kOff) return;
    if (!objects_ || !objects_->test_tried) {
        if (!objects_) { if (!std::getenv("VIBE_TEST_OBJECTS")) return; objects_ = new ObjectsState(); }
        objects_->test_tried = true;
        objects_test_setup();
    }
    ObjectsState& O = *objects_;
    if (O.layers.empty() || !globe::current().home) { obj_cols_.clear(); O.near_rt.clear(); O.near_changed = ~0ull; return; }
    const glm::vec3 eye = player_.eye_position();
    const glm::vec2 e2(eye.x, eye.z);
    for (ObjectsState::Layer& L : O.layers) {
        if (L.job.valid() && L.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            for (objf::Cell& C : L.job.get()) if (L.field.add(std::move(C), e2)) ++O.changed;
            L.pending.clear();
        }
        if (L.field.drop_far(e2) > 0) ++O.changed;
        if (!L.job.valid()) {
            L.pending = L.field.missing(e2, 48);
            if (!L.pending.empty()) {
                // (the worker: fill is a pure function of the cell; the kinds' table by value)
                L.job = std::async(std::launch::async, [cells = L.pending, fill = L.fill, kinds = O.kinfo, cm = L.field.cell_m]() { jobs::Background bg;
                    std::vector<objf::Cell> out(cells.size());
                    for (size_t i = 0; i < cells.size(); ++i) {
                        out[i].c = cells[i];
                        fill(cells[i], cm, out[i].inst);
                        objf::finish_cell(out[i], kinds);
                    }
                    return out;
                });
            }
        }
    }
    // The near lists, when the eye has moved 6 m or the cells changed: the ray-traced set by how big
    // each looks (radius / distance), the solid ones' boxes within 60 m.
    if (O.near_changed == O.changed && glm::distance(eye, O.near_eye) < 6.0f) return;
    O.near_changed = O.changed;
    O.near_eye = eye;
    constexpr float kRtReach = 320.0f, kRtLook = 0.018f, kColReach = 60.0f;
    constexpr size_t kRtMax = 3000;
    struct Cand { float pr; const objf::Inst* I; };
    static std::vector<Cand> cand;
    cand.clear();
    obj_cols_.clear();
    for (const ObjectsState::Layer& L : O.layers)
        for (const objf::Cell& C : L.field.cells()) {
            const float dc = glm::distance(eye, glm::clamp(eye, C.bmin, C.bmax));
            if (dc > kRtReach) continue;
            for (const objf::Inst& I : C.inst) {
                const objf::Kind& K = O.kinfo[I.kind];
                const float d = std::max(glm::distance(eye, I.pos + K.centre * I.scale), 1.0f);
                const float pr = K.radius * I.scale / d;
                if (pr > kRtLook || d < 25.0f) cand.push_back({ pr, &I });
                if (d < kColReach && O.kinds[I.kind].collide) {
                    collision::AABB a;
                    inst_box(I, O.kinds[I.kind].lo, O.kinds[I.kind].hi, a.min, a.max);
                    obj_cols_.push_back(a);
                }
            }
        }
    if (cand.size() > kRtMax) {
        std::nth_element(cand.begin(), cand.begin() + ptrdiff_t(kRtMax), cand.end(), [](const Cand& a, const Cand& b) { return a.pr > b.pr; });
        cand.resize(kRtMax);
    }
    O.near_rt.clear();
    for (const Cand& c : cand) {
        const ObjectsState::Kind& K = O.kinds[c.I->kind];
        const glm::mat4 xf = inst_matrix(*c.I);
        for (size_t p = 0; p < K.parts.size(); ++p) {
            if (K.parts[p].show_m < 0.0f) continue;       // (a far shape is not what casts the shadow near)
            ObjDraw d;
            d.proto = &K.parts[p];
            d.consts = nullptr;
            d.xf = xf;
            inst_box(*c.I, K.info[p].lo, K.info[p].hi, d.lo, d.hi);
            d.lod = -1;
            O.near_rt.push_back(d);
        }
    }
}

const std::vector<VulkanEngine::ObjDraw>& VulkanEngine::objects_near_rt() const {
    static const std::vector<ObjDraw> none;
    return objects_ && globe::current().home ? objects_->near_rt : none;
}

// The objects the camera may see this frame, each part with its level (once a frame: cull_mesh_parts).
// lod_scale: pixels a metre covers at 1 m; half_h: half the view height (px); lod_px: the error allowed.
const std::vector<VulkanEngine::ObjDraw>& VulkanEngine::objects_visible(float lod_scale, float half_h, float lod_px) {
    static const std::vector<ObjDraw> none;
    if (kOff || !objects_ || objects_->layers.empty() || !globe::current().home) return none;
    ObjectsState& O = *objects_;
    if (O.draw_frame == frame_number_) return O.draw;
    O.draw_frame = frame_number_;
    O.draw.clear();
    const auto t0 = std::chrono::steady_clock::now();
    const FrameView& fv = current_frame_view_;
    const glm::vec3 eye = fv.eye_pos;
    const PartLodParams& LP = part_lod_params();
    for (ObjectsState::Kind& K : O.kinds)
        for (size_t p = 0; p < K.parts.size(); ++p) mesh_part_consts(&K.parts[p], K.info[p].consts);
    struct Vis { const objf::Inst* I; float d; };
    static std::vector<Vis> vis;
    for (const ObjectsState::Layer& L : O.layers)
        for (const objf::Cell& C : L.field.cells()) {
            ++O.st_cells;
            if (C.inst.empty() || !aabb_visible(fv.frustum, C.bmin, C.bmax)) continue;
            ++O.st_cells_in;
            const float dc = glm::distance(eye, glm::clamp(eye, C.bmin, C.bmax));
            for (const objf::Run& R : C.runs) {
                const objf::Kind& KI = O.kinfo[R.kind];
                // (nothing of this kind in the cell can be bigger or nearer than this)
                if (!LP.off && objf::sphere_px(KI.radius * R.max_scale, dc, lod_scale) < 1.5f * lod_px) continue;
                if (objf::far_cut(KI.half_sum * R.max_scale, dc)) continue;
                ++O.st_runs;
                vis.clear();
                for (uint32_t i = R.first; i < R.first + R.count; ++i) {
                    const objf::Inst& I = C.inst[i];
                    const glm::vec3 m = I.pos + KI.centre * I.scale;
                    const float r = KI.radius * I.scale;
                    bool out = false;
                    for (int pl = 0; pl < 6 && !out; ++pl) out = glm::dot(glm::vec3(fv.frustum.planes[pl]), m) + fv.frustum.planes[pl].w < -r;
                    if (out) continue;
                    const float d = std::max(glm::distance(eye, m) - r, 0.0f);
                    if (!LP.off && objf::sphere_px(r, d, lod_scale) < 1.5f * lod_px) continue;
                    if (objf::far_cut(KI.half_sum * I.scale, d)) continue;
                    vis.push_back({ &I, d });
                }
                if (vis.empty()) continue;
                O.st_inst += vis.size();
                const ObjectsState::Kind& K = O.kinds[R.kind];
                for (size_t p = 0; p < K.parts.size(); ++p) {
                    const CastleMeshGpu& g = K.parts[p];
                    const ObjectsState::Part& P = K.info[p];
                    const float diag0 = glm::length(P.hi - P.lo);
                    for (const Vis& v : vis) {
                        // (a part's own distances, 2026-12-06: show_m > 0 = fine detail, drawn only within it; < 0 = a far
                        //  shape - a lattice tower's silhouette -, drawn only beyond it. Times the object's size.)
                        // ... and the change from one to the other is a dithered cross-fade over 0.85 .. 1.15 of that distance
                        //  (2026-12-07: a lattice tower popped to its silhouette): the near part thins out, the far one fills
                        //  in - ObjDraw::fade, the batched parts' own screen-door dither (part_batch.glsl part_lod_dither_drop).
                        float fade = 0.0f;
                        if (g.show_m != 0.0f) {
                            const float lim = std::abs(g.show_m) * v.I->scale;
                            const float t = glm::smoothstep(0.85f * lim, 1.15f * lim, v.d);
                            const float cover = g.show_m > 0.0f ? 1.0f - t : t;
                            if (cover <= 0.01f) continue;
                            if (cover < 0.99f) fade = cover;
                        }
                        ObjDraw d;
                        d.fade = fade;
                        d.proto = &g;
                        d.consts = P.consts;
                        inst_box(*v.I, P.lo, P.hi, d.lo, d.hi);
                        d.lod = -1;
                        if (!LP.off && P.levels > 0) {
                            const float sc = v.I->scale;
                            const float dist = glm::distance(eye, glm::clamp(eye, d.lo, d.hi));
                            float err[kMeshLods];
                            for (int k = 0; k < P.levels; ++k) err[k] = g.lod_error[k] * sc;
                            if (LP.error_only) {
                                const float px = lod_scale / std::max(dist, 0.5f);
                                for (int k = 0; k < P.levels; ++k) if (err[k] * px < LP.lod_px) d.lod = k;
                            } else
                                d.lod = pick_mesh_lod(err, g.lod_count, P.levels, g.mesh.index_count, diag0 * sc, dist, lod_scale, half_h, LP.lod_px, LP.quality);
                        }
                        d.xf = inst_matrix(*v.I);
                        O.draw.push_back(d);
                    }
                }
            }
        }
    O.st_drawn += O.draw.size();
    O.vis_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    if (++O.vis_frames >= 120) {
        if (kLog) {
            size_t cells = 0, inst = 0;
            for (const ObjectsState::Layer& L : O.layers) { cells += L.field.cells().size(); inst += L.field.instances(); }
            const double f = 1.0 / double(O.vis_frames);
            log::infof("[objects] loaded: %zu cells, %zu objects (%.1f MB); a frame: %.0f of %.0f cells in view, %.0f runs walked, %.0f objects, %.0f parts sent to the GPU cull; picking them %.0f us; %zu ray-traced parts, %zu solid boxes near",
                       cells, inst, double(inst * sizeof(objf::Inst)) / 1048576.0, double(O.st_cells_in) * f, double(O.st_cells) * f, double(O.st_runs) * f,
                       double(O.st_inst) * f, double(O.st_drawn) * f, O.vis_us * f, O.near_rt.size(), obj_cols_.size());
        }
        O.vis_us = 0.0; O.vis_frames = 0;
        O.st_cells = O.st_cells_in = O.st_runs = O.st_inst = O.st_drawn = 0;
    }
    return O.draw;
}

void VulkanEngine::objects_destroy() {
    if (!objects_) return;
    for (ObjectsState::Layer& L : objects_->layers) if (L.job.valid()) L.job.wait();
    for (ObjectsState::Kind& K : objects_->kinds) destroy_mesh_parts(K.parts);
    delete objects_;
    objects_ = nullptr;
    obj_cols_.clear();
}

}  // namespace vibe
