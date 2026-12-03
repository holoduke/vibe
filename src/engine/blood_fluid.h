#pragma once
// BLOOD AS A FLUID ON THE GROUND (2026-12-03; no engine types: tests/test_blood_fluid.cpp, tag
// [bloodfluid]; the game's side: vk_engine/blood_fluid_gpu.cpp, npc_hits.cpp; docs/ARCHITECTURE.md
// "Blood: a fluid on the ground").
//
// A pool is a HEIGHT FIELD on a small grid laid on the floor where the blood fell (96 x 96 cells of
// 3 cm: 2.9 m square): per cell the floor's height and the liquid's depth. Blood on a floor creeps -
// it is a thin, viscous film, its inertia does not count - so the flow across each cell face is the
// thin-film (lubrication) flow down the SURFACE's slope (floor + depth):
//       q = g h^3 / (3 nu) x slope          (m^2/s a metre of face)
// taken from the upstream cell's depth, in flux form: what leaves one cell enters its neighbour, so
// the volume is kept exactly. This is the "virtual pipes" height-field method with the pipes'
// momentum left out (the viscous limit); three things make it blood and keep it stable:
//   * a CONTACT LINE: liquid enters a dry cell only when its surface stands more than the wetting
//     depth (1.6 mm) above that cell's floor. On a level floor a pool therefore has a thick rounded
//     edge and a depth of a few millimetres, instead of spreading for ever; down a slope the drop in
//     the floor itself carries it over the edge and it runs as a rivulet;
//   * a FILM stays behind: a cell that was wet never drains under 0.12 mm - the trail a rivulet leaves;
//   * the flux is limited so that no cell gives more than it has above the film in one step, and the
//     mobility so that the step is stable at any frame time (it is an explicit diffusion of the
//     surface: D dt / dx^2 <= 0.2).
// Sinks, all counted (injected = in the grid + soaked + dried + lost over the edge): the ground
// drinks it by its porosity (earth fast, asphalt slowly, a sealed floor not at all), the film dries.
// Each cell also keeps a STAIN (0..1: how much blood it has had; it never goes down) and how DRY its
// surface is (0 wet and glossy .. 1 dull dark brown) - the renderer's two other channels.
//
// A Store holds the grids: a few are stepped (those blood still moves in), a grid in which nothing
// has moved for a while sleeps (drawn, not stepped; a new drop wakes it), the oldest is given up when
// a new one is needed and the store is full (the game leaves a dried-blood decal in its place).
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace vibe::blood_fluid {

constexpr int   kN = 96;                // cells a side
constexpr float kCell = 0.03f;          // m
constexpr float kSize = kN * kCell;     // 2.88 m
constexpr float kWetting = 0.0016f;     // m: the head it takes to wet a dry cell
constexpr float kFilm = 0.00012f;       // m: what stays on a cell once wet
constexpr float kNu = 6.0e-6f;          // m^2/s: blood, thickening as it clots (see step)
constexpr float kG = 9.81f;
constexpr float kDeepest = 0.02f;       // m: no cell is asked to hold more (a jet into one cell spreads at once)

struct Grid {
    glm::vec3 origin{0.0f};             // world: the corner of cell (0, 0); y the height the floor values are measured from
    std::vector<float> floor;           // m above origin.y
    std::vector<float> h;               // m of liquid
    std::vector<float> stain;           // 0..1
    std::vector<float> dry;             // 0..1
    float porosity = 0.3f;              // 0 sealed .. 1 loose earth
    float age = 0.0f;                   // s since made
    float calm_t = 0.0f;                // s since anything moved
    bool  asleep = false;
    float pend_dt = 0.0f;               // (time not stepped yet: a calm grid is stepped every eighth frame)
    bool  dirty = true;                 // changed since the renderer last took it
    uint32_t id = 0;                    // (the store's: which texture layer)
    double injected = 0.0, soaked = 0.0, dried = 0.0, lost = 0.0;       // m^3
    int x0 = kN, x1 = -1, z0 = kN, z1 = -1;                              // the wet cells' bounds (inclusive)

    static int at(int x, int z) { return z * kN + x; }

    // floor_y(x, z): the floor's world height there. Sampled every sixth cell and interpolated (289
    // samples: the physics and the ground formula are too dear for 9216).
    void init(glm::vec3 centre, const std::function<float(float, float)>& floor_y, float porosity_) {
        origin = glm::vec3(centre.x - 0.5f * kSize, centre.y, centre.z - 0.5f * kSize);
        porosity = porosity_;
        floor.assign(size_t(kN) * kN, 0.0f); h.assign(size_t(kN) * kN, 0.0f); stain.assign(size_t(kN) * kN, 0.0f); dry.assign(size_t(kN) * kN, 0.0f);
        constexpr int kStep = 6, kS = kN / kStep + 1;
        std::vector<float> s(size_t(kS) * kS);
        for (int j = 0; j < kS; ++j)
            for (int i = 0; i < kS; ++i)
                s[size_t(j) * kS + i] = floor_y(origin.x + (float(i * kStep) + 0.5f) * kCell, origin.z + (float(j * kStep) + 0.5f) * kCell) - origin.y;
        for (int z = 0; z < kN; ++z)
            for (int x = 0; x < kN; ++x) {
                const int i = x / kStep, j = z / kStep;
                const float fx = float(x % kStep) / float(kStep), fz = float(z % kStep) / float(kStep);
                const float a = glm::mix(s[size_t(j) * kS + i], s[size_t(j) * kS + i + 1], fx), b = glm::mix(s[size_t(j + 1) * kS + i], s[size_t(j + 1) * kS + i + 1], fx);
                floor[size_t(at(x, z))] = glm::mix(a, b, fz);
            }
        age = calm_t = 0.0f; asleep = false; dirty = true;
        injected = soaked = dried = lost = 0.0;
        x0 = kN; x1 = -1; z0 = kN; z1 = -1;
    }

    bool contains(float wx, float wz, float margin) const {
        return wx > origin.x + margin && wx < origin.x + kSize - margin && wz > origin.z + margin && wz < origin.z + kSize - margin;
    }
    float floor_at(float wx, float wz) const {
        const int x = std::clamp(int((wx - origin.x) / kCell), 0, kN - 1), z = std::clamp(int((wz - origin.z) / kCell), 0, kN - 1);
        return origin.y + floor[size_t(at(x, z))];
    }
    float depth_at(float wx, float wz) const {
        const int x = int(std::floor((wx - origin.x) / kCell)), z = int(std::floor((wz - origin.z) / kCell));
        if (x < 0 || z < 0 || x >= kN || z >= kN || h.empty()) return 0.0f;
        return h[size_t(at(x, z))];
    }
    double volume() const { double v = 0.0; for (float d : h) v += d; return v * double(kCell) * double(kCell); }

    // `volume` m^3 of blood at (wx, wz), spread over a disc of `radius` (a drop: its own size; a jet: a few cm).
    void add(float wx, float wz, float volume_m3, float radius) {
        if (h.empty() || !(volume_m3 > 0.0f)) return;
        const float cx = (wx - origin.x) / kCell - 0.5f, cz = (wz - origin.z) / kCell - 0.5f;
        const float rc = std::max(radius / kCell, 0.75f);
        const int xa = std::max(0, int(std::floor(cx - rc))), xb = std::min(kN - 1, int(std::ceil(cx + rc)));
        const int za = std::max(0, int(std::floor(cz - rc))), zb = std::min(kN - 1, int(std::ceil(cz + rc)));
        float wsum = 0.0f;
        for (int z = za; z <= zb; ++z)
            for (int x = xa; x <= xb; ++x) {
                const float d2 = ((float(x) - cx) * (float(x) - cx) + (float(z) - cz) * (float(z) - cz)) / (rc * rc);
                wsum += std::max(0.0f, 1.0f - d2);
            }
        if (wsum <= 0.0f) return;                    // (outside the grid)
        const float per = volume_m3 / (kCell * kCell) / wsum;
        for (int z = za; z <= zb; ++z)
            for (int x = xa; x <= xb; ++x) {
                const float d2 = ((float(x) - cx) * (float(x) - cx) + (float(z) - cz) * (float(z) - cz)) / (rc * rc);
                const float w = std::max(0.0f, 1.0f - d2);
                if (w <= 0.0f) continue;
                const size_t i = size_t(at(x, z));
                h[i] += per * w;
                dry[i] *= 0.3f;                       // (fresh blood on a dried patch: wet again)
                x0 = std::min(x0, x); x1 = std::max(x1, x); z0 = std::min(z0, z); z1 = std::max(z1, z);
            }
        injected += double(volume_m3);
        asleep = false; calm_t = 0.0f; dirty = true;
    }

    // One step. Returns how much liquid moved (m^3) - the store puts a grid to sleep when it is none.
    float step(float dt) {
        if (h.empty() || dt <= 0.0f) return 0.0f;
        age += dt;
        if (x1 < x0) return 0.0f;                    // (never wet)
        const int xa = std::max(0, x0 - 1), xb = std::min(kN - 1, x1 + 1), za = std::max(0, z0 - 1), zb = std::min(kN - 1, z1 + 1);
        // blood clots: it flows three times less freely after a minute and a half
        const float nu = kNu * (1.0f + 2.0f * glm::clamp(age / 90.0f, 0.0f, 1.0f));
        const float mob_k = kG / (3.0f * nu);                          // q = mob_k h^3 slope
        const float d_max = 0.2f * kCell * kCell / dt;                 // the surface's diffusion may not pass this
        static thread_local std::vector<float> qx, qz, out;
        qx.assign(size_t(kN + 1) * kN, 0.0f); qz.assign(size_t(kN) * (kN + 1), 0.0f); out.assign(size_t(kN) * kN, 0.0f);
        // the flux across each face from its two cells (volume a second / face width = m^2/s)
        auto face = [&](size_t a, size_t b) -> float {
            const float sa = floor[a] + h[a], sb = floor[b] + h[b];
            const bool down = sa > sb;                                   // (flows a -> b)
            const size_t u = down ? a : b, d = down ? b : a;
            float head = std::abs(sa - sb);
            const float avail = h[u] - kFilm;
            if (avail <= 0.0f) return 0.0f;
            // the contact line: into a cell that was never wet, only over the wetting depth
            if (stain[d] <= 0.0f && h[d] <= 0.0f) { head -= kWetting; if (head <= 0.0f) return 0.0f; }
            const float hu = std::min(avail, 0.006f);
            const float diff = std::min(mob_k * hu * hu * hu, d_max);    // m^2/s
            const float q = diff * head / kCell;
            return down ? q : -q;
        };
        for (int z = za; z <= zb; ++z)
            for (int x = xa; x <= xb; ++x) {
                const size_t i = size_t(at(x, z));
                if (x + 1 < kN) qx[size_t(z) * (kN + 1) + x + 1] = face(i, i + 1);
                if (z + 1 < kN) qz[size_t(z + 1) * kN + x] = face(i, i + kN);
            }
        // over the grid's edge: gone (counted) - the open rim takes what reaches it
        // each cell's outflow, limited to what it has above the film
        const float k = dt / kCell;                                     // depth = q dt / cell
        for (int z = za; z <= zb; ++z)
            for (int x = xa; x <= xb; ++x) {
                const size_t i = size_t(at(x, z));
                const float o = std::max(qx[size_t(z) * (kN + 1) + x + 1], 0.0f) + std::max(-qx[size_t(z) * (kN + 1) + x], 0.0f) +
                                std::max(qz[size_t(z + 1) * kN + x], 0.0f) + std::max(-qz[size_t(z) * kN + x], 0.0f);
                const float avail = std::max(h[i] - kFilm, 0.0f);
                out[i] = o * k > avail && o > 0.0f ? avail / (o * k) : 1.0f;
            }
        float moved = 0.0f;
        int nx0 = kN, nx1 = -1, nz0 = kN, nz1 = -1;
        auto scaled_x = [&](int x, int z) {          // the flux across the face between (x - 1, z) and (x, z)
            const float q = qx[size_t(z) * (kN + 1) + x];
            if (q == 0.0f) return 0.0f;
            return q * (q > 0.0f ? out[size_t(at(x - 1, z))] : out[size_t(at(x, z))]);
        };
        auto scaled_z = [&](int x, int z) {
            const float q = qz[size_t(z) * kN + x];
            if (q == 0.0f) return 0.0f;
            return q * (q > 0.0f ? out[size_t(at(x, z - 1))] : out[size_t(at(x, z))]);
        };
        const float soak = porosity * 2.5e-5f * dt;                     // m a step on loose earth
        for (int z = za; z <= zb; ++z)
            for (int x = xa; x <= xb; ++x) {
                const size_t i = size_t(at(x, z));
                const float in_x = x > 0 ? scaled_x(x, z) : 0.0f, out_x = x + 1 < kN ? scaled_x(x + 1, z) : 0.0f;
                const float in_z = z > 0 ? scaled_z(x, z) : 0.0f, out_z = z + 1 < kN ? scaled_z(x, z + 1) : 0.0f;
                float nh = h[i] + (in_x - out_x + in_z - out_z) * k;
                moved += std::abs(in_x - out_x) + std::abs(in_z - out_z);
                if (nh < 0.0f) nh = 0.0f;             // (rounding only: the limiter keeps it above the film)
                if (nh > 0.0f) {
                    // a rim cell gives what it has above the film to the outside
                    if (x == 0 || z == 0 || x == kN - 1 || z == kN - 1) {
                        const float g = std::max(nh - kFilm, 0.0f) * std::min(1.0f, 4.0f * dt);
                        nh -= g; lost += double(g) * double(kCell) * double(kCell);
                    }
                    // the ground drinks it
                    const float s = std::min(nh, soak);
                    nh -= s; soaked += double(s) * double(kCell) * double(kCell);
                    // the surface dries: slowly while there is depth, in a minute or two once only the film is left
                    const float thin = 1.0f - glm::clamp((nh - kFilm) / 0.001f, 0.0f, 1.0f);
                    dry[i] = std::min(1.0f, dry[i] + dt * (0.0018f + 0.011f * thin + 0.012f * porosity * thin));
                    if (dry[i] >= 1.0f && nh <= kFilm * 1.5f) { dried += double(nh) * double(kCell) * double(kCell); nh = 0.0f; }
                    stain[i] = std::max(stain[i], glm::clamp(nh / 0.0012f, 0.15f, 1.0f));
                    nx0 = std::min(nx0, x); nx1 = std::max(nx1, x); nz0 = std::min(nz0, z); nz1 = std::max(nz1, z);
                } else if (stain[i] > 0.0f) {
                    dry[i] = std::min(1.0f, dry[i] + dt * 0.03f);
                    nx0 = std::min(nx0, x); nx1 = std::max(nx1, x); nz0 = std::min(nz0, z); nz1 = std::max(nz1, z);
                }
                h[i] = std::min(nh, kDeepest * 4.0f);
            }
        x0 = std::min(x0, nx0); x1 = std::max(x1, nx1); z0 = std::min(z0, nz0); z1 = std::max(z1, nz1);
        dirty = true;
        return moved * dt * kCell;                    // m^3
    }

    bool fully_dry() const {
        if (x1 < x0) return age > 5.0f;
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) { const size_t i = size_t(at(x, z)); if (stain[i] > 0.0f && dry[i] < 1.0f) return false; }
        return true;
    }
    // The stain's middle and half extents (world), for the decal left when the grid is given up.
    bool stain_bounds(glm::vec3& centre, glm::vec2& half) const {
        int a = kN, b = -1, c = kN, d = -1;
        for (int z = std::max(z0, 0); z <= z1; ++z)
            for (int x = std::max(x0, 0); x <= x1; ++x)
                if (stain[size_t(at(x, z))] > 0.3f) { a = std::min(a, x); b = std::max(b, x); c = std::min(c, z); d = std::max(d, z); }
        if (b < a) return false;
        const float mx = 0.5f * float(a + b + 1) * kCell, mz = 0.5f * float(c + d + 1) * kCell;
        centre = glm::vec3(origin.x + mx, floor_at(origin.x + mx, origin.z + mz), origin.z + mz);
        half = glm::vec2(0.5f * float(b - a + 1) * kCell, 0.5f * float(d - c + 1) * kCell);
        return true;
    }
};

// The grids of the world: at most `max_grids` kept (each has a texture layer: `id`), the ones blood
// moves in stepped.
struct Store {
    size_t max_grids = 12;
    std::vector<Grid> grids;
    uint32_t tick = 0;
    std::function<void(const Grid&)> on_drop;     // a grid is given up (the game leaves a decal)

    Grid* find(float wx, float wy, float wz, float margin = 0.25f) {
        Grid* best = nullptr;
        for (Grid& g : grids)
            if (g.contains(wx, wz, margin) && std::abs(g.floor_at(wx, wz) - wy) < 0.35f && (!best || g.age < best->age)) best = &g;
        return best;
    }
    // The grid for blood landing at p: one that holds it, or a new one centred there.
    Grid& grid_for(glm::vec3 p, const std::function<float(float, float)>& floor_y, float porosity) {
        if (Grid* g = find(p.x, p.y, p.z)) return *g;
        uint32_t id = 0;
        if (grids.size() >= max_grids) {
            // the oldest dry one, else the oldest
            size_t w = 0;
            for (size_t i = 1; i < grids.size(); ++i) {
                const bool di = grids[i].asleep, dw = grids[w].asleep;
                if ((di && !dw) || (di == dw && grids[i].age > grids[w].age)) w = i;
            }
            if (on_drop) on_drop(grids[w]);
            id = grids[w].id;
            grids.erase(grids.begin() + ptrdiff_t(w));
        } else {
            std::vector<bool> used(max_grids, false);
            for (const Grid& g : grids) if (g.id < max_grids) used[g.id] = true;
            while (id < max_grids && used[id]) ++id;
        }
        grids.emplace_back();
        Grid& g = grids.back();
        g.id = id;
        // (snapped to whole cells: a grid made beside another lines up with nothing, but its own cells stay put)
        g.init(glm::vec3(std::round(p.x / kCell) * kCell, p.y, std::round(p.z / kCell) * kCell), floor_y, porosity);
        return g;
    }
    // Steps what is awake; returns how many were stepped. `substeps` at most per grid.
    int step(float dt) {
        int n = 0;
        ++tick;
        for (Grid& g : grids) {
            if (g.asleep) { g.age += dt; continue; }
            g.pend_dt += dt;
            // (a calm grid - it only dries - is stepped every eighth frame, with the time that passed)
            if (g.calm_t > 4.0f && ((tick + g.id) & 7u) != 0u) continue;
            const float d = std::min(g.pend_dt, 0.25f);
            g.pend_dt = 0.0f;
            ++n;
            const int sub = d > 1.0f / 50.0f ? 2 : 1;
            float moved = 0.0f;
            for (int s = 0; s < sub; ++s) moved += g.step(d / float(sub));
            // (calm: under a hundredth of a millilitre a second moves, and it has dried or holds only pools)
            if (moved < 2.0e-10f * d * 60.0f) g.calm_t += d; else g.calm_t = 0.0f;
            if (g.calm_t > 4.0f && g.fully_dry()) g.asleep = true;
        }
        return n;
    }
};

}  // namespace vibe::blood_fluid
