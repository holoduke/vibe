// WHITE SANDSTONE: the rule that stands the sandstone kit in the landscape, and its streaming
// (see rock_sandstone.h).
//
// THE RULE, per 96 m cell, from the ground as it is drawn and hashes of place (the same on every
// PC, whatever order the cells are made in):
//   1. CANDIDATES on a 12 m grid over the world, each moved by a hash within its square; one is
//      ACTIVE with a chance of 0.45 w^2, w = sand_ground there (the country's core: one in three
//      squares; its frayed edge and the river's stretches: fewer);
//   2. its PIECE by hash: in the core (w > 0.7) one in ten a mesa, one in eight a butte; else
//      domes, low slickrock spreads, the wave ridge, fins, hoodoos, a tall hoodoo, the arch, the
//      honeycombed block; size 0.75 - 1.25 (the mesa and butte 0.7 - 1.05), turned at random;
//   3. its SITE: not where the caller says no (roads' corridors, buildings, the castle, the
//      station, the airfield, the launch site: Env::blocked), not within 5 m of the river's
//      waterline or 4 m of the stream, no part of its footprint in the water, not on ground
//      steeper than 37 degrees or so uneven under it (0.6 x its height + 3 m) that it would be mostly buried, not through a
//      fixed formation; it stands on the LOWEST ground under its footprint, its root below;
//   4. two active candidates that would stand in each other (centres nearer than 0.62 x the two
//      radii): the one of higher PRIORITY stands (a hash, plus 1 for a mesa / butte, plus 0.5
//      for a medium piece) - decided from the candidates alone, so a cell's answer does not
//      depend on its neighbours having been made;
//   5. last, the keep-clear test of every rock placer (clear_of_roads).
// STREAMED, OFF THE MAIN THREAD, as the cliff walls (rock_cliffs.cpp): cells within 1.4 km made on
// a worker one at a time, nearest first - a cell with no sandstone in it is passed on the main
// thread at once - and given back beyond 1.65 km.
// Hooks: VIBE_NO_SANDSTONE=1 (no kit, no formations - the ground keeps its sandy colour),
// VIBE_LOG_SANDSTONE=1 (per cell: candidates, formations, why not, ms; each formation's place).
#include "engine/vk_engine/rock_sandstone.h"
#include "engine/water_course.h"
#include "engine/log.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <string>
#include <unordered_map>

#include "engine/river_channel.h"
namespace vibe { int world_river_course(const glm::vec2*& pts); }

namespace vibe::rockf {

namespace {

constexpr float kCell = 96.0f, kGrid = 12.0f, kMargin = 36.0f;
constexpr float kLoad = 1400.0f, kFree = 1650.0f;

int g_base = -1;
enum Tier { kBig = 0, kMid = 1, kSmall = 2 };
struct Kind { int piece = -1; int tier = kMid; float weight = 0.0f; };
std::vector<Kind> g_kinds;                         // the common pieces with their chance
int g_mesa = -1, g_butte = -1;
std::vector<Inst> g_slots;
std::vector<uint32_t> g_gen;
std::vector<uint32_t> g_free;
std::unordered_map<uint64_t, std::vector<uint32_t>> g_cells;
size_t g_live = 0;

struct CellOut { std::vector<Inst> rocks; int cand = 0, why[6] = {}; double ms = 0.0; };
struct Job { bool live = false; int cx = 0, cz = 0; std::future<CellOut> fut; };
Job g_job;

uint32_t hash_u(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (c + 0x165667B1u) * 0xC2B2AE35u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
float h01(uint32_t h) { return float(h >> 8) / 16777216.0f; }

// (shaders/sandstone_region.glsl sg_h21 / sg_vn - the same arithmetic)
float sg_fract(float x) { return x - std::floor(x); }
float sg_h21(glm::vec2 p) {
    glm::vec3 p3(sg_fract(p.x * 0.1031f), sg_fract(p.y * 0.1031f), sg_fract(p.x * 0.1031f));
    const float d = p3.x * (p3.y + 33.33f) + p3.y * (p3.z + 33.33f) + p3.z * (p3.x + 33.33f);
    p3 += glm::vec3(d);
    return sg_fract((p3.x + p3.y) * p3.z);
}
float sg_vn(glm::vec2 p) {
    const glm::vec2 i(std::floor(p.x), std::floor(p.y));
    glm::vec2 f = p - i;
    f = f * f * (3.0f - 2.0f * f);
    const float a = sg_h21(i), b = sg_h21(i + glm::vec2(1, 0)), c = sg_h21(i + glm::vec2(0, 1)), d = sg_h21(i + glm::vec2(1, 1));
    return glm::mix(glm::mix(a, b, f.x), glm::mix(c, d, f.x), f.y);
}
float sstep(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

uint64_t cell_key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }
float cell_dist(int cx, int cz, glm::vec3 eye) {
    return glm::distance(glm::vec2((float(cx) + 0.5f) * kCell, (float(cz) + 0.5f) * kCell), glm::vec2(eye.x, eye.z));
}
float radius_of(const Piece& P, float s) { return 0.5f * s * std::max(P.bmax.x - P.bmin.x, P.bmax.z - P.bmin.z); }

// One candidate of the 12 m grid: where, whether active, which piece, how big, how turned, its priority.
struct Cand { glm::vec2 c; int piece = -1; float scale = 1.0f, yaw = 0.0f, prio = 0.0f, r = 0.0f; };
bool candidate(int ix, int iz, Cand& k) {
    const uint32_t h = hash_u(uint32_t(ix + 1000000), uint32_t(iz + 1000000), 0x5A2Du);
    k.c = glm::vec2((float(ix) + 0.15f + 0.7f * h01(h)) * kGrid, (float(iz) + 0.15f + 0.7f * h01(hash_u(h, 1u, 0u))) * kGrid);
    const float w = sand_ground(k.c.x, k.c.y);
    if (w < 0.15f || h01(hash_u(h, 2u, 0u)) >= 0.45f * w * w) return false;
    const float pk = h01(hash_u(h, 3u, 0u)), ps = h01(hash_u(h, 4u, 0u));
    int tier = kMid;
    if (w > 0.7f && pk < 0.10f && g_mesa >= 0) { k.piece = g_mesa; tier = kBig; }
    else if (w > 0.7f && pk < 0.225f && g_butte >= 0) { k.piece = g_butte; tier = kBig; }
    else {
        float tot = 0.0f;
        for (const Kind& K : g_kinds) tot += K.weight;
        float x = h01(hash_u(h, 5u, 0u)) * tot;
        for (const Kind& K : g_kinds) { if (x < K.weight) { k.piece = K.piece; tier = K.tier; break; } x -= K.weight; }
        if (k.piece < 0 && !g_kinds.empty()) { k.piece = g_kinds.back().piece; tier = g_kinds.back().tier; }
    }
    if (k.piece < 0) return false;
    k.scale = tier == kBig ? 0.7f + 0.35f * ps : 0.75f + 0.5f * ps;
    k.yaw = h01(hash_u(h, 6u, 0u)) * 6.2831853f;
    k.prio = h01(hash_u(h, 7u, 0u)) + (tier == kBig ? 1.0f : tier == kMid ? 0.5f : 0.0f);
    k.r = radius_of(kit()[size_t(k.piece)], k.scale);
    return true;
}

// Whether a candidate may stand where it is (everything but the roads' keep-clear test), and
// the formation it would be. why: 0 kept out, 1 water, 2 steep / uneven, 3 a formation there.
bool site(const Env& env, const Cand& k, Inst& in, int& why) {
    const Piece& P = kit()[size_t(k.piece)];
    if (env.blocked && env.blocked(k.c.x, k.c.y, k.r)) { why = 0; return false; }
    RiverChannel ch;
    if (world_river_channel(k.c.x, k.c.y, ch) && std::abs(ch.y) < ch.W + 5.0f + 0.8f * k.r) { why = 1; return false; }
    const float wl0 = env.water;
    if (wc::stream_distance(k.c, wl0) < k.r + 4.0f) { why = 1; return false; }
    const glm::vec2 ax(std::cos(k.yaw), -std::sin(k.yaw)), az(std::sin(k.yaw), std::cos(k.yaw));
    float low = 1e9f, high = -1e9f;
    for (int j = 0; j < 5; ++j)
        for (int i = 0; i < 5; ++i) {
            const float u = k.scale * glm::mix(P.bmin.x, P.bmax.x, float(i) * 0.25f) * 0.85f, v = k.scale * glm::mix(P.bmin.z, P.bmax.z, float(j) * 0.25f) * 0.85f;
            const glm::vec2 q = k.c + ax * u + az * v;
            const float g = env.ground(q.x, q.y);
            const float wl = env.level ? env.level(q.x, q.y) : env.water;
            if (g < wl + 0.4f) { why = 1; return false; }
            low = std::min(low, g); high = std::max(high, g);
        }
    const float e = 4.0f;
    const float gx = env.ground(k.c.x + e, k.c.y) - env.ground(k.c.x - e, k.c.y), gz = env.ground(k.c.x, k.c.y + e) - env.ground(k.c.x, k.c.y - e);
    const float slope = std::sqrt(gx * gx + gz * gz) / (2.0f * e);
    const float tall = std::max(P.bmax.y, 1.0f) * k.scale;
    // (2026-12-01, first look: the country is hilly - "steep" turned away half the candidates and the
    //  formations stood thin; a sandstone piece may stand well into a slope, the rock growing out of it)
    if (slope > 0.75f || high - low > 0.6f * tall + 3.0f) { why = 2; return false; }
    for (const Inst& o : instances()) {
        const float ro = radius_of(kit()[size_t(o.piece)], o.scale);
        if (glm::distance(glm::vec2(o.pos.x, o.pos.z), k.c) < 0.62f * (k.r + ro)) { why = 3; return false; }
    }
    in = Inst{};
    in.piece = k.piece; in.yaw = k.yaw; in.scale = k.scale; in.why = 12; in.look = 2;
    in.pos = glm::vec3(k.c.x, low - 0.3f * k.scale, k.c.y);
    const glm::mat4 M = transform(in);
    in.lo = glm::vec3(1e9f); in.hi = glm::vec3(-1e9f);
    for (int c = 0; c < 8; ++c) {
        const glm::vec3 l((c & 1) ? P.bmax.x : P.bmin.x, (c & 2) ? P.bmax.y : P.bmin.y, (c & 4) ? P.bmax.z : P.bmin.z);
        const glm::vec3 w = glm::vec3(M * glm::vec4(l, 1.0f));
        in.lo = glm::min(in.lo, w); in.hi = glm::max(in.hi, w);
    }
    in.reach = glm::clamp((in.hi.y - in.lo.y) / 18.0f, 1.0f, 3.0f);
    return true;
}

CellOut make_cell(const Env& env, int cx, int cz) {
    const auto t0 = std::chrono::steady_clock::now();
    CellOut out;
    const float x0 = float(cx) * kCell, z0 = float(cz) * kCell;
    const int i0 = int(std::floor((x0 - kMargin) / kGrid)), i1 = int(std::floor((x0 + kCell + kMargin) / kGrid));
    const int j0 = int(std::floor((z0 - kMargin) / kGrid)), j1 = int(std::floor((z0 + kCell + kMargin) / kGrid));
    struct Ok { Cand k; Inst in; bool mine; };
    std::vector<Ok> ok;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            Cand k;
            if (!candidate(i, j, k)) continue;
            const bool mine = k.c.x >= x0 && k.c.x < x0 + kCell && k.c.y >= z0 && k.c.y < z0 + kCell;
            if (mine) ++out.cand;
            Inst in; int why = 0;
            if (!site(env, k, in, why)) { if (mine) ++out.why[why]; continue; }
            ok.push_back({ k, in, mine });
        }
    for (const Ok& a : ok) {
        if (!a.mine) continue;
        bool beaten = false;
        for (const Ok& b : ok)
            if (&b != &a && b.k.prio > a.k.prio && glm::distance(a.k.c, b.k.c) < 0.62f * (a.k.r + b.k.r)) { beaten = true; break; }
        if (beaten) { ++out.why[4]; continue; }
        if (!clear_of_roads(a.in)) { ++out.why[5]; continue; }
        out.rocks.push_back(a.in);
    }
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

// Is there sandstone anywhere in the cell (and its margin)? On the main thread, cheap.
bool cell_has_sand(int cx, int cz) {
    for (int j = 0; j <= 6; ++j)
        for (int i = 0; i <= 6; ++i)
            if (sand_ground(float(cx) * kCell - kMargin + (kCell + 2.0f * kMargin) * float(i) / 6.0f,
                            float(cz) * kCell - kMargin + (kCell + 2.0f * kMargin) * float(j) / 6.0f) > 0.12f) return true;
    return false;
}

uint32_t take_slot(const Inst& in) {
    const uint32_t s = g_free.back();
    g_free.pop_back();
    g_slots[s] = in;
    ++g_gen[s];
    ++g_live;
    return s;
}

}  // namespace

float sand_ground(float x, float z) {
    if (x < -120.0f || x > 2150.0f || z < -150.0f || z > 800.0f) return 0.0f;
    const glm::vec2 p(x, z);
    const float r = glm::distance(p, glm::vec2(830.0f, 240.0f));
    const float e = 230.0f + 140.0f * (sg_vn(p * (1.0f / 150.0f) + glm::vec2(5.3f, 1.7f)) - 0.5f);
    const float A = 1.0f - sstep(e - 60.0f, e, r);
    // (the river's course and the metres down it to each point - river_line.glsl kRivCum; made once, thread-safe)
    struct Course { const glm::vec2* p = nullptr; int n = 0; float cum[64] = {}; };
    static const Course C = [] {
        Course c;
        c.n = std::min(world_river_course(c.p), 64);
        for (int i = 1; i < c.n; ++i) c.cum[i] = c.cum[i - 1] + glm::distance(c.p[i - 1], c.p[i]);
        return c;
    }();
    const glm::vec2* R = C.p;
    const int n = C.n;
    const float* cum = C.cum;
    float best = 1e9f, s = 0.0f;
    for (int i = 0; i + 1 < n; ++i) {
        const glm::vec2 a = R[i], ab = R[i + 1] - a;
        const float t = std::clamp(glm::dot(p - a, ab) / glm::dot(ab, ab), 0.0f, 1.0f);
        const float d = glm::length(p - a - ab * t);
        if (d < best) { best = d; s = cum[i] + t * (cum[i + 1] - cum[i]); }
    }
    const float dr = best + 20.0f * (sg_vn(p * (1.0f / 40.0f) + glm::vec2(2.2f, 8.1f)) - 0.5f);
    const float band = sstep(14.0f, 22.0f, best) * (1.0f - sstep(50.0f, 75.0f, dr));
    const float stretch = sstep(0.42f, 0.58f, sg_vn(glm::vec2(s * (1.0f / 260.0f), 3.7f))) * sstep(400.0f, 500.0f, s) * (1.0f - sstep(1950.0f, 2050.0f, s));
    const float w = std::max(A, band * stretch);
    return std::clamp(w * glm::mix(0.62f, 1.0f, sg_vn(p * (1.0f / 28.0f) + glm::vec2(11.1f, 4.2f))), 0.0f, 1.0f);
}

bool load_sand_kit(const char* path) {
    if (!load_kit(path, true, &g_base) || g_base < 0) { g_base = -1; return false; }
    // (name, tier, chance among the common pieces)
    static const struct { const char* name; int tier; float w; } kCommon[] = {
        { "sand_dome", kMid, 0.18f }, { "sand_pavement", kMid, 0.16f }, { "sand_wave", kMid, 0.12f }, { "sand_fins", kMid, 0.10f },
        { "sand_arch", kMid, 0.06f }, { "sand_hoodoos", kSmall, 0.14f }, { "sand_hoodoo_tall", kSmall, 0.08f }, { "sand_tafoni", kSmall, 0.16f },
    };
    g_kinds.clear(); g_mesa = g_butte = -1;
    for (size_t p = size_t(g_base); p < kit().size(); ++p) {
        const std::string& nm = kit()[p].name;
        if (nm == "sand_mesa") g_mesa = int(p);
        else if (nm == "sand_butte") g_butte = int(p);
        else for (const auto& c : kCommon) if (nm == c.name) g_kinds.push_back({ int(p), c.tier, c.w });
    }
    if (g_kinds.empty() && g_mesa < 0 && g_butte < 0) { g_base = -1; return false; }
    g_slots.assign(kSandSlots, Inst{});
    for (Inst& s : g_slots) s.piece = -1;
    g_gen.assign(kSandSlots, 0u);
    g_free.clear();
    for (size_t s = kSandSlots; s-- > 0;) g_free.push_back(uint32_t(s));
    g_live = 0;
    log::infof("[sandstone] the sandstone kit: %zu common pieces%s%s from piece %d", g_kinds.size(), g_mesa >= 0 ? " + mesa" : "", g_butte >= 0 ? " + butte" : "", g_base);
    return true;
}

int sand_base() { return g_base; }

bool sand_stream(const CliffEnvFor& env_for, glm::vec3 eye) {
    static const bool off = std::getenv("VIBE_NO_SANDSTONE") != nullptr;
    if (off || g_base < 0 || !env_for || g_slots.empty()) return false;
    static const bool verbose = std::getenv("VIBE_LOG_SANDSTONE") != nullptr || std::getenv("VIBE_LOG_ROCKS") != nullptr;
    bool changed = false;
    for (auto it = g_cells.begin(); it != g_cells.end();) {
        const int cx = int(int32_t(uint32_t(it->first >> 32))), cz = int(int32_t(uint32_t(it->first & 0xFFFFFFFFu)));
        if (cell_dist(cx, cz, eye) <= kFree) { ++it; continue; }
        for (uint32_t s : it->second) { g_slots[s].piece = -1; ++g_gen[s]; g_free.push_back(s); --g_live; }
        changed = changed || !it->second.empty();
        it = g_cells.erase(it);
    }
    if (g_job.live) {
        if (g_job.fut.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return changed;
        g_job.live = false;
        CellOut res = g_job.fut.get();
        if (cell_dist(g_job.cx, g_job.cz, eye) <= kFree && !g_cells.count(cell_key(g_job.cx, g_job.cz))) {
            // (slots full: the farthest cells give theirs up first)
            const float d_new = cell_dist(g_job.cx, g_job.cz, eye);
            while (g_free.size() < res.rocks.size()) {
                auto far_it = g_cells.end(); float far_d = d_new;
                for (auto it = g_cells.begin(); it != g_cells.end(); ++it) {
                    const int cx = int(int32_t(uint32_t(it->first >> 32))), cz = int(int32_t(uint32_t(it->first & 0xFFFFFFFFu)));
                    const float d = cell_dist(cx, cz, eye);
                    if (d > far_d && !it->second.empty()) { far_d = d; far_it = it; }
                }
                if (far_it == g_cells.end()) break;
                for (uint32_t s : far_it->second) { g_slots[s].piece = -1; ++g_gen[s]; g_free.push_back(s); --g_live; }
                g_cells.erase(far_it);
                changed = true;
            }
            std::vector<uint32_t>& cell = g_cells[cell_key(g_job.cx, g_job.cz)];
            for (const Inst& in : res.rocks) {
                if (g_free.empty()) break;
                cell.push_back(take_slot(in));
            }
            changed = changed || !cell.empty();
            if (verbose && res.cand > 0) {
                log::infof("[sandstone] cell (%d, %d): %d candidates, %zu formations, made in %.2f ms on the worker; %zu stand; not: kept out %d, water %d, steep %d, formation %d, beaten %d, road %d",
                           g_job.cx, g_job.cz, res.cand, cell.size(), res.ms, g_live, res.why[0], res.why[1], res.why[2], res.why[3], res.why[4], res.why[5]);
                for (uint32_t s : cell) {
                    const Inst& in = g_slots[s];
                    log::infof("[sandstone]   %s at (%.1f, %.1f, %.1f) size %.2f, %.0f m tall", kit()[size_t(in.piece)].name.c_str(),
                               double(in.pos.x), double(in.pos.y), double(in.pos.z), double(in.scale), double(in.hi.y - in.lo.y));
                }
            }
        }
    }
    // the next: the nearest cell within kLoad not made yet (cells without sandstone are passed at once, a few a frame)
    const int ex = int(std::floor(eye.x / kCell)), ez = int(std::floor(eye.z / kCell));
    const int R = int(std::ceil(kLoad / kCell)) + 1;
    for (int tries = 0; tries < 24; ++tries) {
        float best = 1e30f; int bx = 0, bz = 0;
        for (int dz = -R; dz <= R; ++dz)
            for (int dx = -R; dx <= R; ++dx) {
                const int cx = ex + dx, cz = ez + dz;
                const float d = cell_dist(cx, cz, eye);
                if (d > kLoad || d >= best || g_cells.count(cell_key(cx, cz))) continue;
                best = d; bx = cx; bz = cz;
            }
        if (best > 1e29f) return changed;
        if (!cell_has_sand(bx, bz)) { g_cells[cell_key(bx, bz)]; continue; }      // (nothing there: done)
        const float pad = kMargin + 30.0f;
        Env env = env_for(glm::vec2(float(bx) * kCell - pad, float(bz) * kCell - pad), glm::vec2(float(bx + 1) * kCell + pad, float(bz + 1) * kCell + pad));
        if (!env.ground) return changed;
        g_job.live = true; g_job.cx = bx; g_job.cz = bz;
        g_job.fut = std::async(std::launch::async, [env = std::move(env), bx, bz] { return make_cell(env, bx, bz); });
        return changed;
    }
    return changed;
}

void sand_wait() {
    if (g_job.live) { g_job.fut.wait(); g_job.live = false; g_job.fut = {}; }
}

const std::vector<Inst>& sand_slots() { return g_slots; }
const std::vector<uint32_t>& sand_slot_gen() { return g_gen; }

}  // namespace vibe::rockf
