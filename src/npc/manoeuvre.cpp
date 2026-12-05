// THE MANOEUVRE PLANNER: see manoeuvre.h. Inside the search a heading is the mathematical one in the (x, z)
// plane - direction (cos phi, sin phi), phi = yaw - pi/2 - so that "to the right" (yaw grows) is phi growing.
#include "npc/manoeuvre.h"

#include "npc/vehicle_space.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace vibe::npc {
namespace {

constexpr float kPi = 3.14159265f;
constexpr int   kTh = 64;                 // headings
constexpr float kStepLen = 0.9f;          // one move of the search (m)
constexpr float kSample = 0.3f;           // the plan's points
constexpr float kBig = 1e9f;
constexpr float kRevCost = 2.2f, kGearCost = 3.0f, kWeight = 1.3f;

float wrap(float a) { while (a > kPi) a -= 2.0f * kPi; while (a < -kPi) a += 2.0f * kPi; return a; }
float mod2pi(float a) { a = std::fmod(a, 2.0f * kPi); return a < 0.0f ? a + 2.0f * kPi : a; }

// (x, z, phi) moved d metres (signed) along an arc of curvature k
void arc(float& x, float& z, float& phi, float k, float d) {
    if (std::abs(k) < 1e-5f) { x += d * std::cos(phi); z += d * std::sin(phi); return; }
    const float p1 = phi + k * d;
    x += (std::sin(p1) - std::sin(phi)) / k;
    z += (std::cos(phi) - std::cos(p1)) / k;
    phi = p1;
}

// Felzenszwalb's squared distance transform of one row
void edt1d(const double* f, double* d, int n, int* v, double* z) {
    int k = 0; v[0] = 0; z[0] = -1e30; z[1] = 1e30;
    for (int q = 1; q < n; ++q) {
        double s;
        for (;;) {
            const int p = v[k];
            s = ((f[q] + double(q) * q) - (f[p] + double(p) * p)) / (2.0 * q - 2.0 * p);
            if (s <= z[k] && k > 0) --k; else break;
        }
        ++k; v[k] = q; z[k] = s; z[k + 1] = 1e30;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < double(q)) ++k;
        const int p = v[k];
        d[q] = double(q - p) * double(q - p) + f[p];
    }
}

// the row of circles that stands for a vehicle's outline: their middles along the body (from its middle), their radius
float circles(const CarGeom& car, std::vector<float>& off) {
    const int n = std::max(2, int(std::ceil(car.hl / (0.62f * car.hw))));
    off.clear();
    for (int i = 0; i < n; ++i) off.push_back(-car.hl + (2.0f * float(i) + 1.0f) * car.hl / float(n));
    const float seg = car.hl / float(n);
    return std::sqrt(car.hw * car.hw + seg * seg);
}

}  // namespace

// ================================================================ the ground
void PlanGrid::reset(glm::vec2 centre, float half, float cell, uint8_t all) {
    cell_ = cell; n_ = std::max(8, int(std::ceil(2.0f * half / cell)));
    org_ = centre - glm::vec2(float(n_) * cell_ * 0.5f);
    surf_.assign(size_t(n_) * size_t(n_), all);
    dist_.clear(); sdist_.clear(); freed_.clear(); held_.clear(); holding_ = false; done_ = false;
}
int PlanGrid::idx(glm::vec2 p) const {
    const int x = int(std::floor((p.x - org_.x) / cell_)), z = int(std::floor((p.y - org_.y) / cell_));
    if (x < 0 || z < 0 || x >= n_ || z >= n_) return -1;
    return z * n_ + x;
}
bool PlanGrid::inside(glm::vec2 p) const { return idx(p) >= 0; }
uint8_t PlanGrid::surface(glm::vec2 p) const { const int i = idx(p); return i < 0 ? kSurfNoGo : surf_[size_t(i)]; }

void PlanGrid::fill(const std::function<uint8_t(glm::vec2)>& surface, int every) {
    every = std::max(1, every);
    for (int z = 0; z < n_; z += every)
        for (int x = 0; x < n_; x += every) {
            const int x1 = std::min(x + every, n_), z1 = std::min(z + every, n_);
            const glm::vec2 p = org_ + glm::vec2(0.5f * float(x + x1), 0.5f * float(z + z1)) * cell_;
            const uint8_t s = surface(p);
            for (int zz = z; zz < z1; ++zz) for (int xx = x; xx < x1; ++xx) surf_[size_t(zz) * size_t(n_) + size_t(xx)] = s;
        }
    done_ = false;
}

namespace {
template <class F>
void each_in_box(glm::vec2 org, float cell, int n, glm::vec2 c, float yaw, float hl, float hw, F&& f) {
    const glm::vec2 fw(std::sin(yaw), -std::cos(yaw)), rt(std::cos(yaw), std::sin(yaw));
    const float ex = std::abs(fw.x) * hl + std::abs(rt.x) * hw, ez = std::abs(fw.y) * hl + std::abs(rt.y) * hw;
    const int x0 = std::max(0, int(std::floor((c.x - ex - org.x) / cell))), x1 = std::min(n - 1, int(std::floor((c.x + ex - org.x) / cell)));
    const int z0 = std::max(0, int(std::floor((c.y - ez - org.y) / cell))), z1 = std::min(n - 1, int(std::floor((c.y + ez - org.y) / cell)));
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const glm::vec2 q = org + glm::vec2(float(x) + 0.5f, float(z) + 0.5f) * cell - c;
            if (std::abs(glm::dot(q, fw)) <= hl && std::abs(glm::dot(q, rt)) <= hw) f(z * n + x);
        }
}
template <class F>
void each_in_disc(glm::vec2 org, float cell, int n, glm::vec2 c, float r, F&& f) {
    const int x0 = std::max(0, int(std::floor((c.x - r - org.x) / cell))), x1 = std::min(n - 1, int(std::floor((c.x + r - org.x) / cell)));
    const int z0 = std::max(0, int(std::floor((c.y - r - org.y) / cell))), z1 = std::min(n - 1, int(std::floor((c.y + r - org.y) / cell)));
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const glm::vec2 q = org + glm::vec2(float(x) + 0.5f, float(z) + 0.5f) * cell - c;
            if (glm::dot(q, q) <= r * r) f(z * n + x);
        }
}
}  // namespace

void PlanGrid::block_box(glm::vec2 c, float yaw, float hl, float hw, float margin) {
    // (half a cell more: a cell is no-go when the box reaches into it, not only when it covers its middle)
    each_in_box(org_, cell_, n_, c, yaw, hl + margin + 0.5f * cell_, hw + margin + 0.5f * cell_, [&](int i) { surf_[size_t(i)] = kSurfNoGo; if (holding_) held_[size_t(i)] = 1; });
    done_ = false;
}
void PlanGrid::block_disc(glm::vec2 c, float r) {
    each_in_disc(org_, cell_, n_, c, r + 0.5f * cell_, [&](int i) { surf_[size_t(i)] = kSurfNoGo; if (holding_) held_[size_t(i)] = 1; });
    done_ = false;
}
void PlanGrid::lay_disc(glm::vec2 c, float r, uint8_t s) {
    each_in_disc(org_, cell_, n_, c, r, [&](int i) { if (surf_[size_t(i)] > s) surf_[size_t(i)] = s; });
    done_ = false;
}
void PlanGrid::cost_disc(glm::vec2 c, float r, uint8_t s) {
    each_in_disc(org_, cell_, n_, c, r, [&](int i) { if (surf_[size_t(i)] < s) surf_[size_t(i)] = s; });
}
void PlanGrid::cost_box(glm::vec2 c, float yaw, float hl, float hw, uint8_t s) {
    each_in_box(org_, cell_, n_, c, yaw, hl, hw, [&](int i) { if (surf_[size_t(i)] < s) surf_[size_t(i)] = s; });
}
void PlanGrid::free_box(glm::vec2 c, float yaw, float hl, float hw) {
    each_in_box(org_, cell_, n_, c, yaw, hl, hw, [&](int i) { if (surf_[size_t(i)] == kSurfNoGo && (held_.empty() || !held_[size_t(i)])) { surf_[size_t(i)] = kSurfRough; freed_.push_back(i); } });
    done_ = false;
}

void PlanGrid::block_space(const VehicleSpace& space, uint32_t self, float y, float still) {
    std::vector<const VBox*> at;
    space.around(centre(), half() * 1.42f + kVsMaxHalf, at);
    for (const VBox* v : at) {
        if (v->key == self || std::abs(v->y - y) > kVsHeight) continue;
        const VSys sys = vs_sys(v->key);
        if (sys == VSys::None) continue;                      // (a red light's bar, a boom: the driving waits at it - nobody plans round a red light)
        if (v->flags & kVsPerson) {
            if (v->owner == self && self != 0) continue;      // (its own driver at its door)
            // (somebody on foot: a metre clear of him all round - and of where he will be in a second and a half)
            block_disc(v->c, std::max(v->hl, v->hw) + 0.7f);
            if (glm::length(v->vel) > 0.3f) { block_disc(v->c + v->vel * 0.75f, std::max(v->hl, v->hw) + 0.7f); block_disc(v->c + v->vel * 1.5f, std::max(v->hl, v->hw) + 0.7f); }
            continue;
        }
        if (sys == VSys::Hazard && vs_index(v->key) < 0x800000u) {      // (a hole: a disc out to the foot of its raised rim; rough ground round it)
            // (as the guard knows it - a square - and out to the foot of its raised rim)
            cost_disc(v->c, v->hl * 1.7f, kSurfRough);
            block_box(v->c, v->yaw, std::min(v->hl * 1.15f, v->hl + 1.0f), std::min(v->hw * 1.15f, v->hw + 1.0f));
            continue;
        }
        if (!(v->flags & kVsParked) && glm::length(v->vel) > still) continue;      // (it moves: the look ahead's and the guard's)
        // (a vehicle: free_box leaves its cells - the header; not somebody on foot, whose disc is a metre wider than he is, nor a hole)
        if (held_.empty()) held_.assign(surf_.size(), 0);
        holding_ = true; block_box(v->c, v->yaw, v->hl, v->hw, 0.1f); holding_ = false;
    }
}

void PlanGrid::finish() {
    const int n = n_;
    dist_.assign(size_t(n) * size_t(n), 0.0f);
    const size_t sn = size_t(n);
    std::vector<double> f(sn, 0.0), d(sn, 0.0), z(sn + 1, 0.0), col(sn * sn, 0.0);
    std::vector<int> v(sn, 0);
    // columns, then rows
    for (int x = 0; x < n; ++x) {
        for (int y = 0; y < n; ++y) f[size_t(y)] = surf_[size_t(y) * size_t(n) + size_t(x)] == kSurfNoGo ? 0.0 : 1e12;
        edt1d(f.data(), d.data(), n, v.data(), z.data());
        for (int y = 0; y < n; ++y) col[size_t(y) * size_t(n) + size_t(x)] = d[size_t(y)];
    }
    for (int y = 0; y < n; ++y) {
        edt1d(&col[size_t(y) * size_t(n)], d.data(), n, v.data(), z.data());
        for (int x = 0; x < n; ++x) dist_[size_t(y) * size_t(n) + size_t(x)] = float(std::min(std::sqrt(d[size_t(x)]) * double(cell_), 1000.0));
    }
    // (THE DEPTH, 2026-12-05: the same field with free_box's pockets as no-go again, and inside every no-go the distance to
    //  the nearest free cell, negative - the search's measure of getting OUT of what it stands in: PlanSearch::step)
    {
        std::vector<uint8_t> nogo(sn * sn, 0);
        for (size_t i = 0; i < sn * sn; ++i) nogo[i] = surf_[i] == kSurfNoGo ? 1 : 0;
        for (int i : freed_) nogo[size_t(i)] = 1;
        auto edt2 = [&](bool to_nogo, std::vector<double>& out) {
            out.assign(sn * sn, 0.0);
            for (int x = 0; x < n; ++x) {
                for (int y = 0; y < n; ++y) f[size_t(y)] = (nogo[size_t(y) * sn + size_t(x)] != 0) == to_nogo ? 0.0 : 1e12;
                edt1d(f.data(), d.data(), n, v.data(), z.data());
                for (int y = 0; y < n; ++y) col[size_t(y) * sn + size_t(x)] = d[size_t(y)];
            }
            for (int y = 0; y < n; ++y) { edt1d(&col[size_t(y) * sn], d.data(), n, v.data(), z.data()); for (int x = 0; x < n; ++x) out[size_t(y) * sn + size_t(x)] = std::sqrt(d[size_t(x)]) * double(cell_); }
        };
        std::vector<double> to_ng, to_free;
        edt2(true, to_ng); edt2(false, to_free);
        sdist_.assign(sn * sn, 0.0f);
        for (size_t i = 0; i < sn * sn; ++i) sdist_[i] = float(std::min(nogo[i] ? -to_free[i] : to_ng[i], 1000.0));
    }
    // (the square's edge is the end of what is known: nobody plans out of it)
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float e = (float(std::min(std::min(x, y), std::min(n - 1 - x, n - 1 - y))) + 0.5f) * cell_;
            float& dd = dist_[size_t(y) * size_t(n) + size_t(x)];
            dd = std::min(dd, e);
        }
    done_ = true;
}

void paint_land(PlanGrid& G, const PlanLand& L, float y) {
    const int n = G.n();
    if (L.ground) {
        // (heights on a lattice of four cells; a cell's slope from its lattice square)
        const int st = 4, m = n / st + 2;
        std::vector<float> h(size_t(m) * size_t(m), y);
        std::vector<uint8_t> need(size_t(m) * size_t(m), 0);
        for (int z = 0; z < n; ++z) for (int x = 0; x < n; ++x) { const uint8_t s = G.cell(x, z); if (s != kSurfNoGo && s > kSurfRoad) { const int lx = x / st, lz = z / st; need[size_t(lz) * size_t(m) + size_t(lx)] = need[size_t(lz) * size_t(m) + size_t(lx + 1)] = need[size_t(lz + 1) * size_t(m) + size_t(lx)] = need[size_t(lz + 1) * size_t(m) + size_t(lx + 1)] = 1; } }
        const glm::vec2 o = G.cell_at(0, 0) - glm::vec2(0.5f * G.cell());
        const float sp = float(st) * G.cell();
        for (int z = 0; z < m; ++z) for (int x = 0; x < m; ++x) if (need[size_t(z) * size_t(m) + size_t(x)]) h[size_t(z) * size_t(m) + size_t(x)] = L.ground(o.x + float(x) * sp, o.y + float(z) * sp);
        for (int z = 0; z < n; ++z) for (int x = 0; x < n; ++x) {
            const uint8_t s = G.cell(x, z);
            if (s == kSurfNoGo || s <= kSurfRoad) continue;
            const int lx = x / st, lz = z / st;
            const float a = h[size_t(lz) * size_t(m) + size_t(lx)], b = h[size_t(lz) * size_t(m) + size_t(lx + 1)], c = h[size_t(lz + 1) * size_t(m) + size_t(lx)], d = h[size_t(lz + 1) * size_t(m) + size_t(lx + 1)];
            const float lo = std::min(std::min(a, b), std::min(c, d)), hi = std::max(std::max(a, b), std::max(c, d));
            const float slope = (hi - lo) / sp;
            if (lo < L.water_y + 0.3f || slope > 0.45f) G.set_cell(x, z, kSurfNoGo);
            else if (slope > 0.22f && s < kSurfRough) G.set_cell(x, z, kSurfRough);
        }
    }
    if (L.boxes) {
        std::vector<LandBox> bx;
        const glm::vec2 c = G.centre();
        L.boxes(glm::vec3(c.x, y, c.y), G.half(), bx);
        for (const LandBox& b : bx) G.block_box(b.c, b.yaw, b.hl, b.hw, 0.2f);
    } else if (L.solid) {
        const int st = 5;
        for (int z = st / 2; z < n; z += st) for (int x = st / 2; x < n; x += st) {
            const uint8_t s = G.cell(x, z);
            if (s == kSurfNoGo || s <= kSurfRoad) continue;
            const glm::vec2 p = G.cell_at(x, z);
            if (L.solid(glm::vec3(p.x, L.ground ? L.ground(p.x, p.y) : y, p.y), 1.2f)) G.block_disc(p, 1.3f);
        }
    }
}

float PlanGrid::clearance(glm::vec2 p) const {
    if (dist_.empty()) return 0.0f;
    const float u = (p.x - org_.x) / cell_ - 0.5f, w = (p.y - org_.y) / cell_ - 0.5f;
    if (u < 0.0f || w < 0.0f || u > float(n_ - 1) || w > float(n_ - 1)) return 0.0f;
    const int x0 = std::min(int(u), n_ - 2), z0 = std::min(int(w), n_ - 2);
    const float fx = u - float(x0), fz = w - float(z0);
    const float* r0 = &dist_[size_t(z0) * size_t(n_) + size_t(x0)];
    const float* r1 = r0 + n_;
    return (r0[0] * (1.0f - fx) + r0[1] * fx) * (1.0f - fz) + (r1[0] * (1.0f - fx) + r1[1] * fx) * fz;
}

float PlanGrid::depth(glm::vec2 p) const {
    if (sdist_.empty()) return clearance(p);
    const float u = (p.x - org_.x) / cell_ - 0.5f, w = (p.y - org_.y) / cell_ - 0.5f;
    if (u < 0.0f || w < 0.0f || u > float(n_ - 1) || w > float(n_ - 1)) return -1.0f;
    const int x0 = std::min(int(u), n_ - 2), z0 = std::min(int(w), n_ - 2);
    const float fx = u - float(x0), fz = w - float(z0);
    const float* r0 = &sdist_[size_t(z0) * size_t(n_) + size_t(x0)];
    const float* r1 = r0 + n_;
    return (r0[0] * (1.0f - fx) + r0[1] * fx) * (1.0f - fz) + (r1[0] * (1.0f - fx) + r1[1] * fx) * fz;
}

bool PlanGrid::free(const CarPose& at, const CarGeom& car, float margin) const {
    std::vector<float> off;
    const float r = circles(car, off);
    const glm::vec2 fw(std::sin(at.yaw), -std::cos(at.yaw));
    for (float o : off) if (clearance(at.p + fw * o) < r + 0.6f * cell_ + margin) return false;
    return true;
}

// ================================================================ the search
static float room_at(const PlanGrid& G, float x, float z, float phi, float wb, const std::vector<float>& off, float r);      // (below)
static float deep_at(const PlanGrid& G, float x, float z, float phi, float wb, const std::vector<float>& off, float r);
void PlanSearch::begin(std::shared_ptr<const PlanGrid> grid, const PlanRequest& rq) {
    grid_ = std::move(grid); rq_ = rq;
    plan_ = Plan(); plan_.car = rq.car; plan_.goal = rq.goal;
    nodes_.clear(); open_ = decltype(open_)(); expanded_ = 0; done_ = false;
    if (!grid_ || grid_->n() <= 0 || grid_->field().empty()) { done_ = true; return; }
    kmax_ = 0.88f / rq.car.min_radius();          // (a little wider than its tightest circle: room for the driving to follow it)
    circ_r_ = circles(rq.car, circ_o_);
    const glm::vec2 gf(std::sin(rq.goal.yaw), -std::cos(rq.goal.yaw));
    gx_ = rq.goal.p.x - gf.x * rq.car.wheelbase * 0.5f; gz_ = rq.goal.p.y - gf.y * rq.car.wheelbase * 0.5f; gphi_ = rq.goal.yaw - 0.5f * kPi;
    ax_[0] = gx_; az_[0] = gz_; aphi_[0] = gphi_; ng_ = 1;
    for (int i = 0; i < std::min(rq.n_alt, 3); ++i) {
        const glm::vec2 af(std::sin(rq.alt[i].yaw), -std::cos(rq.alt[i].yaw));
        ax_[ng_] = rq.alt[i].p.x - af.x * rq.car.wheelbase * 0.5f; az_[ng_] = rq.alt[i].p.y - af.y * rq.car.wheelbase * 0.5f; aphi_[ng_] = rq.alt[i].yaw - 0.5f * kPi; ++ng_;
    }
    nb_ = int(std::ceil(2.0f * grid_->half() / bin_));
    slot_.assign(size_t(nb_) * size_t(nb_) * size_t(kTh) * 2u, -1);
    flood();
    const glm::vec2 sf(std::sin(rq.start.yaw), -std::cos(rq.start.yaw));
    Node s{};
    s.x = rq.start.p.x - sf.x * rq.car.wheelbase * 0.5f; s.z = rq.start.p.y - sf.y * rq.car.wheelbase * 0.5f; s.phi = rq.start.yaw - 0.5f * kPi;
    s.g = 0.0f; s.parent = -1; s.kappa = 0.0f; s.d = 0.0f; s.rev = false; s.closed = false;
    if (key(s.x, s.z, s.phi, false) < 0) { done_ = true; return; }      // (it does not stand in the square)
    start_room_ = room_at(*grid_, s.x, s.z, s.phi, rq.car.wheelbase, circ_o_, circ_r_);
    start_deep_ = deep_at(*grid_, s.x, s.z, s.phi, rq.car.wheelbase, circ_o_, circ_r_);
    nodes_.push_back(s);
    open_.push({ kWeight * h(s.x, s.z, s.phi), 0 });
}

int PlanSearch::key(float x, float z, float phi, bool rev) const {
    const glm::vec2 c = grid_->centre(); const float hf = grid_->half();
    const int ix = int(std::floor((x - (c.x - hf)) / bin_)), iz = int(std::floor((z - (c.y - hf)) / bin_));
    if (ix < 0 || iz < 0 || ix >= nb_ || iz >= nb_) return -1;
    int it = int(std::floor(mod2pi(phi) / (2.0f * kPi) * float(kTh)));
    it = std::clamp(it, 0, kTh - 1);
    return ((iz * nb_ + ix) * kTh + it) * 2 + (rev ? 1 : 0);
}

// How far it is from every place to the goal ROUND what stands (a flood over cells twice the grid's, each open
// when a vehicle's width fits there): the search's sense of which way round a hole is the short one.
void PlanSearch::flood() {
    const int n = grid_->n();
    hn_ = (n + 1) / 2; hcell_ = grid_->cell() * 2.0f;
    h2d_.assign(size_t(hn_) * size_t(hn_), kBig);
    const std::vector<float>& D = grid_->field();
    const float need = rq_.car.hw + 0.15f;
    auto open_cell = [&](int cx, int cz) {
        float m = kBig;
        for (int dz = 0; dz < 2; ++dz) for (int dx = 0; dx < 2; ++dx) { const int x = std::min(cx * 2 + dx, n - 1), z = std::min(cz * 2 + dz, n - 1); m = std::min(m, D[size_t(z) * size_t(n) + size_t(x)]); }
        return m >= need;
    };
    // (and what the ground there costs to drive on - the cheapest of its four cells: with the surface in the flood
    //  the search knows that the way over the field is the long one BEFORE it has tried every pose on the asphalt)
    const std::vector<uint8_t>& S = grid_->cells();
    auto cost_cell = [&](int cx, int cz) {
        uint8_t m = 255;
        for (int dz = 0; dz < 2; ++dz) for (int dx = 0; dx < 2; ++dx) { const int x = std::min(cx * 2 + dx, n - 1), z = std::min(cz * 2 + dz, n - 1); m = std::min(m, S[size_t(z) * size_t(n) + size_t(x)]); }
        return float(std::max<uint8_t>(m, 16)) / 16.0f;
    };
    const glm::vec2 c = grid_->centre(); const float hf = grid_->half();
    const int gx = std::clamp(int((rq_.goal.p.x - (c.x - hf)) / hcell_), 0, hn_ - 1), gz = std::clamp(int((rq_.goal.p.y - (c.y - hf)) / hcell_), 0, hn_ - 1);
    std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<std::pair<float, int>>> q;
    h2d_[size_t(gz) * size_t(hn_) + size_t(gx)] = 0.0f; q.push({ 0.0f, gz * hn_ + gx });
    while (!q.empty()) {
        const auto [d, i] = q.top(); q.pop();
        if (d > h2d_[size_t(i)]) continue;
        const int x = i % hn_, z = i / hn_;
        for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dz) continue;
            const int nx = x + dx, nz = z + dz;
            if (nx < 0 || nz < 0 || nx >= hn_ || nz >= hn_ || !open_cell(nx, nz)) continue;
            const float nd = d + hcell_ * (dx && dz ? 1.41421f : 1.0f) * cost_cell(nx, nz);
            float& cur = h2d_[size_t(nz) * size_t(hn_) + size_t(nx)];
            if (nd < cur) { cur = nd; q.push({ nd, nz * hn_ + nx }); }
        }
    }
}

float PlanSearch::h(float x, float z, float phi) const {
    const float e = std::sqrt((x - gx_) * (x - gx_) + (z - gz_) * (z - gz_));
    float best = std::max(e, std::abs(wrap(gphi_ - phi)) / kmax_ * 0.9f);
    const glm::vec2 c = grid_->centre(); const float hf = grid_->half();
    const float mx = x + std::cos(phi) * rq_.car.wheelbase * 0.5f, mz = z + std::sin(phi) * rq_.car.wheelbase * 0.5f;
    const int cx = int((mx - (c.x - hf)) / hcell_), cz = int((mz - (c.y - hf)) / hcell_);
    if (cx >= 0 && cz >= 0 && cx < hn_ && cz < hn_) {
        const float f = h2d_[size_t(cz) * size_t(hn_) + size_t(cx)];
        if (f < kBig * 0.5f) best = std::max(best, f - 2.0f * hcell_);
    }
    return best;
}

// The least room its outline has there beyond what it needs (< 0: it touches, or may).
static float room_at(const PlanGrid& G, float x, float z, float phi, float wb, const std::vector<float>& off, float r) {
    const float cs = std::cos(phi), sn = std::sin(phi);
    float m = kBig;
    for (float o : off) {
        const float a = wb * 0.5f + o;
        m = std::min(m, G.clearance(glm::vec2(x + cs * a, z + sn * a)) - r - 0.6f * G.cell());
    }
    return m;
}
// (2026-12-05) The least depth of its outline's circles (PlanGrid::depth): < 0 some part of it stands in what stands.
static float deep_at(const PlanGrid& G, float x, float z, float phi, float wb, const std::vector<float>& off, float r) {
    const float cs = std::cos(phi), sn = std::sin(phi);
    float m = kBig;
    for (float o : off) { const float a = wb * 0.5f + o; m = std::min(m, G.depth(glm::vec2(x + cs * a, z + sn * a)) - r - 0.6f * G.cell()); }
    return m;
}
bool PlanSearch::free_at(float x, float z, float phi) const { return room_at(*grid_, x, z, phi, rq_.car.wheelbase, circ_o_, circ_r_) >= 0.0f; }

// The exact way from one pose to another: arc, straight, arc on the planning circle, driven forward (the four
// ways; the shortest that touches nothing). (x, z, phi): rear axles and mathematical headings.
namespace {
bool dubins(const PlanGrid& G, float wb, const std::vector<float>& off, float r, float kmax, float x0, float z0, float phi0, float gx, float gz, float gphi, std::pair<float, float> seg_out[3]) {
    const float R = 1.0f / kmax;
    const float dx = gx - x0, dz = gz - z0;
    const float D = std::sqrt(dx * dx + dz * dz), d = D / R;
    const float th = std::atan2(dz, dx), a = mod2pi(phi0 - th), b = mod2pi(gphi - th);
    const float sa = std::sin(a), sb = std::sin(b), ca = std::cos(a), cb = std::cos(b), cab = std::cos(a - b);
    struct Cand { float t, p, q; float k1, k3; float len; };
    Cand cands[4]; int nc = 0;
    {   // left straight left
        const float tmp = 2.0f + d * d - 2.0f * cab + 2.0f * d * (sa - sb);
        if (tmp >= 0.0f) { const float t0 = std::atan2(cb - ca, d + sa - sb); cands[nc++] = { mod2pi(-a + t0), std::sqrt(tmp), mod2pi(b - t0), 1.0f, 1.0f, 0.0f }; }
    }
    {   // right straight right
        const float tmp = 2.0f + d * d - 2.0f * cab + 2.0f * d * (sb - sa);
        if (tmp >= 0.0f) { const float t0 = std::atan2(ca - cb, d - sa + sb); cands[nc++] = { mod2pi(a - t0), std::sqrt(tmp), mod2pi(-b + t0), -1.0f, -1.0f, 0.0f }; }
    }
    {   // left straight right
        const float tmp = -2.0f + d * d + 2.0f * cab + 2.0f * d * (sa + sb);
        if (tmp >= 0.0f) { const float p = std::sqrt(tmp); const float t0 = std::atan2(-ca - cb, d + sa + sb) - std::atan2(-2.0f, p); cands[nc++] = { mod2pi(-a + t0), p, mod2pi(-mod2pi(b) + t0), 1.0f, -1.0f, 0.0f }; }
    }
    {   // right straight left
        const float tmp = d * d - 2.0f + 2.0f * cab - 2.0f * d * (sa + sb);
        if (tmp >= 0.0f) { const float p = std::sqrt(tmp); const float t0 = std::atan2(ca + cb, d - sa - sb) - std::atan2(2.0f, p); cands[nc++] = { mod2pi(a - t0), p, mod2pi(b - t0), -1.0f, 1.0f, 0.0f }; }
    }
    // (in the mathematical plane "left" is phi growing - which is this file's kappa > 0)
    for (int i = 0; i < nc; ++i) cands[i].len = (cands[i].t + cands[i].p + cands[i].q) * R;
    std::sort(cands, cands + nc, [](const Cand& x, const Cand& y) { return x.len < y.len; });
    for (int i = 0; i < nc; ++i) {
        const Cand& c = cands[i];
        if (c.len > 1.6f * D + 6.0f) break;                    // (a loop round and back: the search finds better)
        const std::pair<float, float> seg[3] = { { c.k1 * kmax, c.t * R }, { 0.0f, c.p * R }, { c.k3 * kmax, c.q * R } };
        float x = x0, z = z0, phi = phi0; bool ok = true;
        for (int s = 0; s < 3 && ok; ++s) {
            float left = seg[s].second;
            while (left > 1e-4f && ok) {
                const float st = std::min(left, kSample);
                arc(x, z, phi, seg[s].first, st); left -= st;
                ok = room_at(G, x, z, phi, wb, off, r) >= 0.0f;
            }
        }
        if (!ok) continue;
        if (std::abs(x - gx) > 0.2f || std::abs(z - gz) > 0.2f || std::abs(wrap(phi - gphi)) > 0.06f) continue;      // (the formulas' own check)
        seg_out[0] = seg[0]; seg_out[1] = seg[1]; seg_out[2] = seg[2];
        return true;
    }
    return false;
}
}  // namespace

// ... from a node to the goal - or, near it, to one of the request's further goals (PlanRequest::alt: the way round
// a hole comes back onto its line where its circle lets it, not at the first free metre). True: the plan is made.
bool PlanSearch::shot(int from) {
    const Node n = nodes_[size_t(from)];
    const float e = std::sqrt((n.x - gx_) * (n.x - gx_) + (n.z - gz_) * (n.z - gz_));
    for (int gi = 0; gi < ng_; ++gi) {
        if (gi > 0 && e > 16.0f) break;
        std::pair<float, float> seg[3];
        if (!dubins(*grid_, rq_.car.wheelbase, circ_o_, circ_r_, kmax_, n.x, n.z, n.phi, ax_[gi], az_[gi], aphi_[gi], seg)) continue;
        if (gi > 0) { plan_.goal = rq_.alt[gi - 1]; plan_.goal_i = gi; }
        finish_plan(from, { seg[0], seg[1], seg[2] });
        return true;
    }
    return false;
}

void PlanSearch::finish_plan(int last, const std::vector<std::pair<float, float>>& tail) {
    std::vector<int> chain;
    for (int i = last; i >= 0; i = nodes_[size_t(i)].parent) chain.push_back(i);
    std::reverse(chain.begin(), chain.end());
    const Node& s = nodes_[size_t(chain[0])];
    float x = s.x, z = s.z, phi = s.phi, along = 0.0f;
    const float wb = rq_.car.wheelbase;
    plan_.pts.clear(); plan_.backed = 0.0f; plan_.cusps = 0;
    auto put = [&](float kappa, bool rev) {
        PlanPt p; p.rear = glm::vec2(x, z); p.mid = glm::vec2(x + std::cos(phi) * wb * 0.5f, z + std::sin(phi) * wb * 0.5f);
        p.yaw = wrap(phi + 0.5f * kPi); p.kappa = kappa; p.s = along; p.rev = rev; p.surface = grid_->surface(p.mid);
        plan_.pts.push_back(p);
    };
    auto run = [&](float kappa, float d) {
        const bool rev = d < 0.0f;
        if (plan_.pts.empty()) put(kappa, rev);
        else if (plan_.pts.back().rev != rev) ++plan_.cusps;
        float left = std::abs(d);
        while (left > 1e-4f) {
            const float st = std::min(left, kSample);
            arc(x, z, phi, kappa, rev ? -st : st); left -= st; along += st;
            if (rev) plan_.backed += st;
            put(kappa, rev);
        }
    };
    for (size_t i = 1; i < chain.size(); ++i) { const Node& n = nodes_[size_t(chain[i])]; run(n.kappa, n.d); }
    for (const auto& sg : tail) if (sg.second > 1e-4f) run(sg.first, sg.second);
    if (plan_.pts.empty()) put(0.0f, false);
    if (plan_.pts.size() >= 2 && plan_.pts[0].rev != plan_.pts[1].rev) plan_.pts[0].rev = plan_.pts[1].rev;
    plan_.length = along; plan_.ok = true; plan_.expanded = expanded_;
    done_ = true;
}

bool PlanSearch::step(int budget) {
    if (done_) return true;
    const float ks[5] = { 0.0f, kmax_ * 0.5f, -kmax_ * 0.5f, kmax_, -kmax_ };
    const float wb = rq_.car.wheelbase;
    while (budget-- > 0) {
        if (open_.empty() || expanded_ >= rq_.max_nodes) { done_ = true; plan_.ok = false; plan_.expanded = expanded_; return true; }
        const int ni = open_.top().second; open_.pop();
        if (nodes_[size_t(ni)].closed) { ++budget; continue; }
        const Node n = nodes_[size_t(ni)];
        // (a better way to the same place and heading was found since: this one is not looked at)
        if (n.parent >= 0) { const int k0 = key(n.x, n.z, n.phi, n.rev); if (k0 >= 0 && slot_[size_t(k0)] != ni) { nodes_[size_t(ni)].closed = true; ++budget; continue; } }
        nodes_[size_t(ni)].closed = true; ++expanded_;
        const float e = std::sqrt((n.x - gx_) * (n.x - gx_) + (n.z - gz_) * (n.z - gz_));
        if (e < rq_.tol_pos && std::abs(wrap(n.phi - gphi_)) < rq_.tol_yaw && (rq_.end_any_gear || !n.rev || n.parent < 0)) { finish_plan(ni, {}); return true; }
        if (e < 22.0f && (expanded_ % 3 == 1 || e < 5.0f) && shot(ni)) return true;
        const float room_n = room_at(*grid_, n.x, n.z, n.phi, wb, circ_o_, circ_r_);
        const bool deep_n = start_deep_ < -0.35f && room_n < 0.0f;      // (it began deep in what stands: out by the depth)
        const float dn = deep_n ? deep_at(*grid_, n.x, n.z, n.phi, wb, circ_o_, circ_r_) : 0.0f;
        for (int gear = 0; gear < (rq_.reverse_ok ? 2 : 1); ++gear) {
            const bool rev = gear == 1;
            const float d = rev ? -kStepLen : kStepLen;
            for (float k : ks) {
                float x = n.x, z = n.z, phi = n.phi;
                arc(x, z, phi, k, d * 0.5f);
                const float room_m = room_at(*grid_, x, z, phi, wb, circ_o_, circ_r_);
                const float dm = deep_n ? deep_at(*grid_, x, z, phi, wb, circ_o_, circ_r_) : 0.0f;
                arc(x, z, phi, k, d * 0.5f);
                const float room = room_at(*grid_, x, z, phi, wb, circ_o_, circ_r_);
                // (free - or GETTING free: from where it already stands closer to something than a plan would
                //  bring it, a move that gives it more room is a move; never one that takes room away)
                //  (2026-12-05, the car the bomb fell beside: its nose deep in the crater's edge began more than 0.35 m in,
                //   so no move at all was taken - every search ended at its first node and the car was left in the lane
                //   as a wreck. The floor is now where it BEGAN, if that is deeper: it may only ever get freer than that.)
                const float floor_ = std::min(-0.35f, start_room_ - 0.05f);
                bool ok = (room >= 0.0f && room_m >= 0.0f) || (room_n < 0.0f && room > floor_ && room_m > floor_ && room >= room_n + 0.02f && room_m >= room_n - 0.02f);
                //  (and when it began DEEP in a no-go - the car at a crater's rim with the hole's box over half of it: free_box's
                //   pocket round it makes every move look worse, so no move at all was taken and the car was left in the lane.
                //   By the depth (PlanGrid::depth: the pocket counted as no-go, inside it the way to the nearest free cell) a
                //   move OUT is a move: deeper never, out of the hole's box a little more with every move.)
                if (!ok && deep_n) { const float de = deep_at(*grid_, x, z, phi, wb, circ_o_, circ_r_); ok = de >= dn + 0.02f && dm >= dn - 0.02f; }
                if (!ok) continue;
                const int kk = key(x, z, phi, rev);
                if (kk < 0) continue;
                const float surf = float(grid_->surface(glm::vec2(x + std::cos(phi) * wb * 0.5f, z + std::sin(phi) * wb * 0.5f))) / 16.0f;
                float g = n.g + kStepLen * surf * (rev ? kRevCost : 1.0f);
                if (n.parent >= 0 && n.rev != rev) g += kGearCost;
                if (n.parent < 0 && rev) g += 0.5f * kGearCost;
                g += 0.07f * std::abs(k) / kmax_ + 0.15f * std::abs(k - n.kappa) / kmax_;
                if (room < 0.4f) g += 0.6f * (0.4f - std::max(room, 0.0f));
                const int32_t old = slot_[size_t(kk)];
                if (old >= 0 && nodes_[size_t(old)].g <= g) continue;
                Node m{}; m.x = x; m.z = z; m.phi = phi; m.g = g; m.parent = ni; m.kappa = k; m.d = d; m.rev = rev; m.closed = false;
                slot_[size_t(kk)] = int32_t(nodes_.size());
                nodes_.push_back(m);
                open_.push({ g + kWeight * h(x, z, phi), int(nodes_.size()) - 1 });
            }
        }
    }
    return false;
}

Plan plan_now(const PlanGrid& grid, const PlanRequest& rq) {
    const auto t0 = std::chrono::steady_clock::now();
    PlanSearch s;
    s.begin(std::shared_ptr<const PlanGrid>(&grid, [](const PlanGrid*) {}), rq);
    while (!s.step(4096)) {}
    Plan p = s.plan();
    p.expanded = s.expanded();
    p.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return p;
}

// ================================================================ the budget
bool Manoeuvre::may_build() {
    if (grids_left_ <= 0) return false;
    --grids_left_; ++st_.grids;
    return true;
}
int Manoeuvre::ask(std::shared_ptr<const PlanGrid> grid, const PlanRequest& rq) {
    auto j = std::make_unique<Job>();
    j->ticket = next_++;
    const auto t0 = std::chrono::steady_clock::now();
    j->search.begin(std::move(grid), rq);
    j->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const int t = j->ticket;
    jobs_.push_back(std::move(j));
    ++st_.asked; st_.waiting = int(jobs_.size()); st_.most_waiting = std::max(st_.most_waiting, st_.waiting);
    return t;
}
Manoeuvre::St Manoeuvre::poll(int ticket, std::shared_ptr<const Plan>& out) {
    auto it = ready_.find(ticket);
    if (it != ready_.end()) { out = it->second; ready_.erase(it); return out ? St::Done : St::Failed; }
    for (const auto& j : jobs_) if (j->ticket == ticket) return St::Wait;
    return St::Unknown;
}
void Manoeuvre::cancel(int ticket) {
    ready_.erase(ticket);
    for (size_t i = 0; i < jobs_.size(); ++i) if (jobs_[i]->ticket == ticket) { jobs_.erase(jobs_.begin() + long(i)); break; }
}
void Manoeuvre::tick() {
    grids_left_ = grids_tick_;
    ++now_;
    pass_.tick(0.1f);                                 // (a tick is a step of the world: npc.h kStep)
    if (log_on_) { pass_.set_log(true); log_ += pass_.take_log(); }
    for (auto it = proven_.begin(); it != proven_.end();) { if (++it->second.age > 1200) it = proven_.erase(it); else ++it; }
    for (auto it = none_.begin(); it != none_.end();) { if (--it->second <= 0) it = none_.erase(it); else ++it; }
    for (auto it = claims_.begin(); it != claims_.end();) {
        if (++it->second > 450) { if (space_) space_->drop(vs_key(VSys::None, 0xE00000u | ((it->first >> 24) & 0xFu) << 16 | (it->first & 0xFFFFu))); it = claims_.erase(it); } else ++it;
    }
    if (jobs_.empty()) return;
    const auto t0 = std::chrono::steady_clock::now();
    int budget = nodes_tick_;
    while (budget > 0 && !jobs_.empty()) {
        if (turn_ >= jobs_.size()) turn_ = 0;
        Job& j = *jobs_[turn_];
        const int before = j.search.expanded();
        const auto j0 = std::chrono::steady_clock::now();
        const bool fin = j.search.step(std::min(budget, 800));
        j.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - j0).count();
        const int used = j.search.expanded() - before;
        budget -= std::max(used, 1); st_.nodes += used;
        if (fin) {
            std::shared_ptr<Plan> p;
            if (j.search.plan().ok) { p = std::make_shared<Plan>(j.search.plan()); p->ms = j.ms; p->grid = j.search.grid(); ++st_.found; } else ++st_.failed;
            st_.ms += j.ms; st_.worst_plan_ms = std::max(st_.worst_plan_ms, j.ms);
            if (log_on_) {
                char b[200];
                if (p) std::snprintf(b, sizeof(b), "[plan] ticket %d: a way of %.1f m (%.1f m backing, %d changes of gear), %d nodes, %.2f ms", j.ticket, double(p->length), double(p->backed), p->cusps, j.search.expanded(), j.ms);
                else std::snprintf(b, sizeof(b), "[plan] ticket %d: no way (%d nodes, %.2f ms)", j.ticket, j.search.expanded(), j.ms);
                say(b);
            }
            ready_[j.ticket] = p;
            jobs_.erase(jobs_.begin() + long(turn_));
        } else ++turn_;
    }
    st_.waiting = int(jobs_.size());
    st_.worst_tick_ms = std::max(st_.worst_tick_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void Manoeuvre::set_space(VehicleSpace* space) { space_ = space; if (space_) space_->set_passages(&pass_); }
void Manoeuvre::prove(uint64_t key, std::shared_ptr<const Plan> plan) { if (plan && plan->ok) proven_[key] = { std::move(plan), 0 }; }
void Manoeuvre::forget(uint64_t key) { proven_.erase(key); }
std::shared_ptr<const Plan> Manoeuvre::proven(uint64_t key, const CarPose& me, const CarGeom& car, int* join) {
    auto it = proven_.find(key);
    if (it == proven_.end()) return nullptr;
    const Plan& P = *it->second.plan;
    if (car.hl > P.car.hl + 0.08f || car.hw > P.car.hw + 0.05f || car.min_radius() > P.car.min_radius() + 0.1f) return nullptr;
    int best = -1;
    for (size_t i = 0; i < P.pts.size() && P.pts[i].s < 18.0f; ++i) {
        const PlanPt& q = P.pts[i];
        if (q.rev) continue;
        // (it must be able to drive on from there: the stretch it joins goes forward for a while yet)
        if (i + 6 >= P.pts.size() || P.pts[i + 6].rev) continue;
        if (glm::distance(q.mid, me.p) < 0.9f && std::abs(wrap(q.yaw - me.yaw)) < 0.3f) best = int(i);
    }
    if (best < 0) return nullptr;
    if (join) *join = best;
    it->second.age = 0; ++st_.reused;
    return it->second.plan;
}
std::string Manoeuvre::report() const {
    char b[260];
    const int n = st_.found + st_.failed;
    std::snprintf(b, sizeof(b), "[plan] asked %d: %d found, %d no way, %d taken from a proven way; %lld nodes; %.2f ms a plan (worst %.2f), worst tick %.2f ms; most waiting at once %d; squares painted %d (%.2f ms each, worst %.2f)",
                  st_.asked, st_.found, st_.failed, st_.reused, st_.nodes, n ? st_.ms / double(n) : 0.0, st_.worst_plan_ms, st_.worst_tick_ms, st_.most_waiting, st_.grids, st_.grids ? st_.paint_ms / double(st_.grids) : 0.0, st_.worst_paint_ms);
    return b;
}

// ================================================================ driving a plan
namespace {
int stretch_end(const Plan& P, int i) {
    int e = i;
    while (e + 1 < int(P.pts.size()) && P.pts[size_t(e + 1)].rev == P.pts[size_t(i)].rev) ++e;
    return e;
}
}  // namespace

ManCmd man_step(ManFollow& F, glm::vec2 mid, float yaw, float v, const CarGeom& car, bool blocked, float dt) {
    ManCmd c;
    if (!F.on || !F.plan || F.plan->pts.empty()) { c.done = true; return c; }
    const Plan& P = *F.plan;
    const int last = int(P.pts.size()) - 1;
    F.i = std::clamp(F.i, 0, last);
    const glm::vec2 fw(std::sin(yaw), -std::cos(yaw)), rt(std::cos(yaw), std::sin(yaw));
    const glm::vec2 rear = mid - fw * (car.wheelbase * 0.5f);
    int e = stretch_end(P, F.i);
    for (int it = 0; it < 60 && F.i < e; ++it) {
        const glm::vec2 a = P.pts[size_t(F.i)].rear - rear, b = P.pts[size_t(F.i + 1)].rear - rear;
        if (glm::dot(b, b) <= glm::dot(a, a)) ++F.i; else break;
    }
    bool rev = P.pts[size_t(F.i)].rev;
    // at the stretch's end: the plan's end, or a change of gear
    {
        const glm::vec2 to_e = P.pts[size_t(e)].rear - rear;
        const glm::vec2 md = rev ? -fw : fw;
        const bool at = F.i >= e - 1 && (glm::length(to_e) < 0.3f || glm::dot(to_e, md) < 0.05f);
        if (at) {
            if (e >= last) { F.on = false; c.done = true; c.reverse = rev; c.v = rev ? 0.0f : std::min(v, 3.0f); return c; }
            if (v > 0.15f) { c.v = 0.0f; c.reverse = rev; c.braking = true; c.steer = 0.0f; return c; }      // (it stops first)
            F.i = e + 1; F.pause = 0.6f; F.stuck = 0.0f;
            e = stretch_end(P, F.i); rev = P.pts[size_t(F.i)].rev;
        }
    }
    c.reverse = rev;
    if (F.pause > 0.0f) {
        // (standing, the wheel turned to where the next move begins)
        F.pause -= dt; c.v = 0.0f; c.braking = true;
        c.steer = std::clamp(std::atan(car.wheelbase * P.pts[size_t(std::min(F.i + 1, last))].kappa), -car.max_steer, car.max_steer);
        return c;
    }
    if (glm::distance(P.pts[size_t(F.i)].rear, rear) > 1.8f) { c.failed = true; F.on = false; return c; }
    F.stuck = blocked ? F.stuck + dt : std::max(0.0f, F.stuck - 2.0f * dt);
    if (F.stuck > 3.0f) { c.failed = true; F.on = false; return c; }
    // pure pursuit from the rear axle
    const float look = std::clamp(1.1f + 0.6f * v, 1.5f, 3.6f);
    int j = F.i; float kmax = std::abs(P.pts[size_t(F.i)].kappa); uint8_t surf = P.pts[size_t(F.i)].surface;
    while (j < e && P.pts[size_t(j)].s - P.pts[size_t(F.i)].s < look) { ++j; kmax = std::max(kmax, std::abs(P.pts[size_t(j)].kappa)); surf = std::max(surf, P.pts[size_t(j)].surface); }
    for (int q = j; q < e && P.pts[size_t(q)].s - P.pts[size_t(F.i)].s < look + 0.4f * v * v; ++q) kmax = std::max(kmax, std::abs(P.pts[size_t(q)].kappa));      // (the curve it must have slowed for)
    glm::vec2 tgt = P.pts[size_t(j)].rear;
    const float have = P.pts[size_t(j)].s - P.pts[size_t(F.i)].s;
    if (have < look) {
        const float yw = P.pts[size_t(e)].yaw;
        const glm::vec2 ed(std::sin(yw), -std::cos(yw));
        tgt += (rev ? -ed : ed) * (look - have);
    }
    const glm::vec2 to = tgt - rear;
    const float kappa = 2.0f * glm::dot(to, rt) / std::max(glm::dot(to, to), 0.3f);
    c.steer = std::clamp(std::atan(car.wheelbase * kappa), -car.max_steer, car.max_steer);
    // how fast: the gear, the ground, the curve, the stretch's end
    // (2026-12-03, round 4: a manoeuvre is driven slowly - backing at walking pace, a tight arc at a brisk walk, the
    //  straight way round over the other lane no faster than a car park's lane)
    // (2026-12-04: a way WITHOUT a change of gear is no manoeuvre but a swerve - on asphalt at 6.5 m/s: a file through a
    //  contraflow at 4.5 m/s let two cars a minute by)
    float vw = rev ? 1.3f : (surf <= kSurfRoad ? (P.cusps == 0 ? 6.5f : 4.5f) : surf <= kSurfVerge ? 3.5f : surf <= kSurfGrass ? 3.0f : 2.0f);
    if (kmax > 1e-3f) vw = std::min(vw, std::max(std::sqrt(1.2f / kmax), 1.2f));
    const float left = P.pts[size_t(e)].s - P.pts[size_t(F.i)].s;
    const float v_end = (e >= last && !rev) ? 3.0f : 0.0f;                 // (the plan's end is driven through - its way goes on; a change of gear is a stop)
    vw = std::min(vw, std::sqrt(v_end * v_end + 2.0f * 1.6f * std::max(left - 0.15f, 0.0f)) + (v_end > 0.0f ? 0.0f : 0.3f));
    c.v = std::max(vw, 0.0f);
    c.braking = c.v < v - 0.25f;
    return c;
}

bool man_ahead(const ManFollow& F, float d, glm::vec2& mid, float& yaw) {
    if (!F.on || !F.plan || F.plan->pts.empty()) return false;
    const Plan& P = *F.plan;
    const int i = std::clamp(F.i, 0, int(P.pts.size()) - 1);
    const int e = stretch_end(P, i);
    int j = i;
    while (j < e && P.pts[size_t(j)].s - P.pts[size_t(i)].s < d) ++j;
    if (P.pts[size_t(j)].s - P.pts[size_t(i)].s < d - 0.31f) return false;
    mid = P.pts[size_t(j)].mid; yaw = P.pts[size_t(j)].yaw;
    return true;
}

ManLook man_look(const VehicleSpace& space, const VBox& me, const ManFollow& F, float v) {
    ManLook r;
    const float range = std::min(5.0f + v * 2.0f + v * v / 4.8f, 30.0f);
    const VehicleSpace::Hit h = space.sweep(me, [&](float d, glm::vec2& q, float& yaw) { return man_ahead(F, d, q, yaw); }, range, 0.9f, 1.5f,
                                            [&](const VBox& o) { return vs_gap(me, o) < 0.0f; }, 0.6f);
    if (h.hit) {
        const VBox* o = space.get(h.key);
        r.key = h.key;
        r.person = o && (o->flags & kVsPerson);
        r.cap = follow_speed(std::max(h.d - (r.person ? 1.6f : 0.6f), 0.0f), std::max(h.v_along, 0.0f), 1.0f, 2.4f, 1.0f);
        if (r.person && h.d < 2.2f) r.cap = 0.0f;
        r.held_still = h.d < 6.0f && o && vs_sys(o->key) != VSys::None && glm::length(o->vel) < 0.3f;
    }
    // people near: walking pace; one who walks toward the way: it waits for him
    std::vector<const VBox*> at;
    space.around(me.c, std::max(me.hl, me.hw) + 6.0f, at);
    for (const VBox* p : at) {
        if (!(p->flags & kVsPerson) || p->key == me.key || (p->owner && p->owner == me.key) || std::abs(p->y - me.y) > kVsHeight) continue;
        r.cap = std::min(r.cap, 1.4f);
        const float pr = std::max(p->hl, p->hw);
        for (float d = 0.5f; d <= 6.0f; d += 0.9f) {
            glm::vec2 q; float yaw = 0.0f;
            if (!man_ahead(F, d, q, yaw)) break;
            // (one who walks gets half a metre more than the body; one who STANDS beside the way is passed at a walk - he waits for
            //  the car as it would for him, and two who wait for each other stand for good)
            const float need = me.hw + pr + (glm::length(p->vel) > 0.3f ? 0.5f : 0.1f);
            const glm::vec2 then = p->c + p->vel * 2.0f, seg = then - p->c;
            const float l2 = glm::dot(seg, seg), t = l2 > 1e-6f ? std::clamp(glm::dot(q - p->c, seg) / l2, 0.0f, 1.0f) : 0.0f;
            if (glm::distance(q, p->c + seg * t) < need) { r.cap = 0.0f; r.person = true; r.key = p->key; if (glm::length(p->vel) < 0.3f) r.held_still = true; break; }
        }
    }
    return r;
}

float people_cap(const VehicleSpace& space, const VBox& me, glm::vec2 f, float v) {
    float cap = 1e9f;
    const float range = me.hl + std::max(8.0f, std::min(v * 1.5f + v * v / 6.0f, 70.0f));
    std::vector<const VBox*> at;
    space.around(me.c, range + 1.0f, at);
    const glm::vec2 r(-f.y, f.x);
    for (const VBox* p : at) {
        if (!(p->flags & kVsPerson) || p->key == me.key || (p->owner && p->owner == me.key) || std::abs(p->y - me.y) > kVsHeight) continue;
        const glm::vec2 d = p->c - me.c;
        const float a = glm::dot(d, f), l = glm::dot(d, r);
        // (2026-12-04: one who RUNS is looked at from as far off as he gets in the time it needs to reach him)
        const float pv = glm::length(p->vel), side = 7.0f + (pv > 2.0f ? pv * std::clamp(std::max(a - me.hl, 0.0f) / std::max(v, 1.0f), 0.0f, 4.0f) : 0.0f);
        if (a < -1.0f || a > range || std::abs(l) > side) continue;      // (beside it up to 4 m; one who walks toward its strip from 7 m)
        const float gap = std::max(a - me.hl, 0.0f);
        if (std::abs(l) <= 4.0f) {
        // (beside him: a walk within 1.2 m of its flank, 4 m/s more for every metre further off - a car on the road is not
        //  brought to a crawl by people who wait at a bus stop three metres from its lane)
        const float clear = std::abs(l) - me.hw, near_v = clear < 1.2f ? 2.0f : 2.0f + (clear - 1.2f) * 4.0f;
        cap = std::min(cap, std::sqrt(near_v * near_v + 6.0f * std::max(gap - 8.0f, 0.0f)));
        }
        // (where he will be when it gets to him: in two seconds at least, in six at most)
        const glm::vec2 d2 = d + p->vel * std::clamp(gap / std::max(v, 1.0f), 2.0f, 6.0f);
        const float a2 = glm::dot(d2, f), l2 = glm::dot(d2, r), w = me.hw + 0.9f;
        const bool moving = glm::length(p->vel) > 0.3f;
        // (his walk over the next two seconds against the strip it drives: does it cross it ahead of the nose?)
        const bool cross = moving && (std::abs(l) < me.hw + 0.5f || (l < -w) != (l2 < -w) || (l > w) != (l2 > w) || std::abs(l2) < w);
        if (cross && std::max(a, a2) > me.hl - 0.3f) {
            const float sg = std::min(a, a2) - me.hl;
            cap = std::min(cap, sg < 7.0f ? 0.0f : std::sqrt(7.0f * (sg - 7.0f)));
        }
        if (!moving && std::abs(l) < me.hw + 0.5f && gap < 8.0f) cap = std::min(cap, 1.2f);
    }
    return cap;
}

float people_step(float& look, float& cap, float& held, const VehicleSpace& space, const VBox& me, glm::vec2 fwd, float v, float dt) {
    static const int kOff = std::getenv("VIBE_NO_PEOPLE_FIRST") ? std::atoi(std::getenv("VIBE_NO_PEOPLE_FIRST")) : 0;      // (1: off for all; 2: off for all but the commuters - a count of strikes without the rule)
    if (kOff == 1 || (kOff == 2 && vs_sys(me.key) != VSys::Commute)) return 1e9f;
    if ((look -= dt) <= 0.0f) { look = 0.2f; cap = people_cap(space, me, fwd, v); }
    held = (cap < 0.1f && v < 0.2f) ? held + dt : std::max(0.0f, held - 2.0f * dt);
    return cap < 0.1f && held > 8.0f ? 0.6f : cap;
}

void Manoeuvre::show(uint32_t vehicle, std::shared_ptr<const Plan> plan, bool claim) {
    const uint32_t bar = vs_key(VSys::None, 0xE00000u | ((vehicle >> 24) & 0xFu) << 16 | (vehicle & 0xFFFFu));
    if (space_ && claims_.erase(vehicle)) space_->drop(bar);
    if (!plan) { shown_.erase(vehicle); return; }
    if (claim && space_ && plan->pts.size() >= 2) {
        // (does the way go over the lane to the LEFT of where it ends - more than 1.6 m left of the line it ends on?)
        const PlanPt& e = plan->pts.back();
        const glm::vec2 f(std::sin(e.yaw), -std::cos(e.yaw)), lf(f.y, -f.x);
        bool over = false;
        for (const PlanPt& q : plan->pts) if (glm::dot(q.mid - e.mid, lf) > 1.6f) { over = true; break; }
        if (over) {
            const glm::vec2 at = e.mid + lf * 3.7f + f * 7.0f;
            const VBox* me = space_->get(vehicle);
            VBox b = vs_box(bar, glm::vec3(at.x, me ? me->y : 0.0f, at.y), e.yaw, 0.25f, 1.5f, 0.0f, kVsParked);
            // (never put INTO somebody already there - nor in front of one who is still coming back from his own way round:
            //  round 5, traced in a test - the car before it stood at this car's bar, this car behind that car, for good.
            //  Any vehicle within 14 m of the place: no bar this time.)
            std::vector<const VBox*> nb;
            space_->around(at, 14.0f, nb);
            bool busy = false;
            for (const VBox* o : nb) if (o->key != vehicle && !(o->flags & kVsPerson) && vs_sys(o->key) != VSys::None && vs_sys(o->key) != VSys::Hazard) { busy = true; break; }
            if (!busy && space_->free(b, 0.0f)) { space_->put(b); claims_[vehicle] = 0; }
        }
    }
    shown_[vehicle] = std::move(plan);
}

bool plan_direct(const std::shared_ptr<const PlanGrid>& grid, const CarGeom& car, const CarPose& from, const CarPose& to, Plan& out) {
    if (!grid || grid->n() <= 0 || grid->field().empty()) return false;
    std::vector<float> off;
    const float r = circles(car, off), kmax = 0.88f / car.min_radius(), wb = car.wheelbase;
    const glm::vec2 ff(std::sin(from.yaw), -std::cos(from.yaw)), tf(std::sin(to.yaw), -std::cos(to.yaw));
    float x = from.p.x - ff.x * wb * 0.5f, z = from.p.y - ff.y * wb * 0.5f, phi = from.yaw - 0.5f * kPi;
    const float gx = to.p.x - tf.x * wb * 0.5f, gz = to.p.y - tf.y * wb * 0.5f, gphi = to.yaw - 0.5f * kPi;
    std::pair<float, float> seg[3];
    if (!dubins(*grid, wb, off, r, kmax, x, z, phi, gx, gz, gphi, seg)) return false;
    out = Plan(); out.car = car; out.goal = to; out.grid = grid;
    float along = 0.0f;
    auto put = [&](float kappa) {
        PlanPt p; p.rear = glm::vec2(x, z); p.mid = glm::vec2(x + std::cos(phi) * wb * 0.5f, z + std::sin(phi) * wb * 0.5f);
        p.yaw = wrap(phi + 0.5f * kPi); p.kappa = kappa; p.s = along; p.rev = false; p.surface = grid->surface(p.mid);
        out.pts.push_back(p);
    };
    put(seg[0].first);
    for (const auto& sg : seg) {
        float left = sg.second;
        while (left > 1e-4f) { const float st = std::min(left, kSample); arc(x, z, phi, sg.first, st); left -= st; along += st; put(sg.first); }
    }
    out.length = along; out.ok = out.pts.size() >= 2;
    return out.ok;
}

bool man_cusp_ahead(const ManFollow& F) {
    if (!F.on || !F.plan) return false;
    const std::vector<PlanPt>& p = F.plan->pts;
    for (size_t i = size_t(std::clamp(F.i, 0, int(p.size()) - 1)); i < p.size(); ++i) if (p[i].rev) return true;
    return false;
}

bool man_reassess(ManFollow& F, glm::vec2 mid, float yaw, float v, const std::function<bool(const Plan&)>& clear, const std::shared_ptr<const PlanGrid>& fresh) {
    if (!man_cusp_ahead(F)) return false;
    const Plan& P = *F.plan;
    const PlanPt& at = P.pts[size_t(std::clamp(F.i, 0, int(P.pts.size()) - 1))];
    if (at.rev && v > 0.2f) return false;                    // (rolling backward: it stops first)
    const std::shared_ptr<const PlanGrid>& G = fresh ? fresh : P.grid;
    const PlanPt& end = P.pts.back();
    if (end.rev) return false;                               // (a plan that ENDS backing - to a junction - is what was asked)
    Plan np;
    if (!plan_direct(G, P.car, CarPose{ mid, yaw }, CarPose{ end.mid, end.yaw }, np)) return false;
    if (np.length > (P.length - at.s) + 4.0f) return false;  // (not a longer way than what is left)
    np.goal = P.goal; np.goal_i = P.goal_i;
    if (clear && !clear(np)) return false;
    const bool stood = at.rev || F.pause > 0.0f;
    F.begin(std::make_shared<const Plan>(std::move(np)));
    if (stood) F.pause = 0.3f;                               // (the gear, and the wheel turned to where it goes now)
    return true;
}

float man_left(const ManFollow& F) {
    if (!F.on || !F.plan || F.plan->pts.empty()) return 0.0f;
    return F.plan->length - F.plan->pts[size_t(std::clamp(F.i, 0, int(F.plan->pts.size()) - 1))].s;
}

// ================================================================ why a vehicle stands
const char* stuck_name(StuckWhy w) {
    static const char* k[] = { "moving", "waiting by the rules", "a queue ahead", "blocked ahead for good", "boxed in", "off its way", "wedged against something", "in a hole" };
    return k[std::min<int>(int(w), 7)];
}
StuckOut stuck_decide(const StuckIn& in) {
    StuckOut o;
    if (in.stood < 4.0f) return o;
    if (in.in_hole) { o.why = StuckWhy::InHole; o.act = StuckDo::BackAndCorrect; return o; }
    if (in.waits_by_rule) { o.why = StuckWhy::Waiting; o.act = StuckDo::Wait; return o; }
    if (in.ahead_for_good) { o.why = StuckWhy::BlockedAhead; o.act = StuckDo::PlanRound; return o; }
    if (in.ahead) {
        // (a queue: polite while it moves; stood tens of seconds with the road known closed ahead, or a couple of
        //  minutes without knowing why - it turns round and goes another way)
        o.why = in.behind && !in.ahead_moved && in.guard_s > 3.0f ? StuckWhy::BoxedIn : StuckWhy::QueueAhead;
        if (in.ahead_moved) { o.act = StuckDo::Wait; return o; }
        o.act = in.stood > (in.closed_ahead ? 30.0f : 120.0f) ? StuckDo::TurnRound : StuckDo::Wait;
        return o;
    }
    if (in.guard_s > 3.0f || in.off_path > 2.5f) {
        o.why = in.off_path > 1.0f ? StuckWhy::OffPath : StuckWhy::Wedged;
        o.act = StuckDo::BackAndCorrect;
        return o;
    }
    return o;
}

}  // namespace vibe::npc
