// CAR DAMAGE: the cage, the skin bound to it, marks, pieces, the wire (car_damage.h).
#include "engine/car_damage.h"
#include "engine/car_crashfx.h"

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vibe::car_damage {

namespace {
float smooth01(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// The point of triangle abc nearest p (Ericson, Real-Time Collision Detection 5.1.5).
glm::vec3 closest_on_tri(glm::vec3 p, glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float den = 1.0f / (va + vb + vc);
    return a + ab * (vb * den) + ac * (vc * den);
}
int8_t q8(float v) { return int8_t(std::clamp(int(std::lround(v)), -127, 127)); }
uint8_t u8(float v) { return uint8_t(std::clamp(int(std::lround(v)), 0, 255)); }
}  // namespace

const char* piece_name(int p) {
    static const char* n[kPieces] = { "body", "left door", "right door", "front bumper", "rear bumper", "bonnet", "left mirror", "right mirror", "boot lid", "left wing", "right wing" };
    return p >= 0 && p < kPieces ? n[p] : "?";
}
const char* window_name(int w) {
    static const char* n[kWindows] = { "windscreen", "rear window", "left door's window", "right door's window", "left rear side window", "right rear side window" };
    return w >= 0 && w < kWindows ? n[w] : "?";
}
// (the windscreen is laminated: it takes a few; the others are toughened: one good blow or one shot)
float window_hp(int w) { return crashfx::pane_hp(w); }      // (2026-12-05, crash spectacle: 90 laminated / 30 toughened - they crack first; 60 / 12 before)

int window_of(glm::vec3 c, glm::vec3 n, int piece) {
    if (piece == kDoorL) return kWinDoorL;
    if (piece == kDoorR) return kWinDoorR;
    if (piece == kBoot) return kWinRear;                   // (a tailgate's glass)
    if (piece != kFixed) return -1;                        // (a mirror's, a lamp's)
    const float l = glm::length(n);
    if (l > 1e-6f && std::abs(n.x) > 0.6f * l) return c.x < 0.0f ? kWinSideL : kWinSideR;
    return c.z < 0.0f ? kWinFront : kWinRear;              // (the origin is under mid-wheelbase: the windscreen is ahead of it)
}

float piece_hp(int p) {
    switch (p) {
        case kDoorL: case kDoorR: return 150.0f;
        case kBumperF: case kBumperR: return 90.0f;
        case kBonnet: return 110.0f;
        case kBoot: return 120.0f;
        case kWingL: case kWingR: return 120.0f;
        case kMirrorL: case kMirrorR: return 22.0f;
        default: return 1e9f;
    }
}

// ---- PIECES: which part of the skin is which. A rule on the triangle's middle, from the car's
// own numbers (its wheels, its seat, its hull), so it holds for every kind of car without the
// models having to name their parts. The models are one skin with the panel gaps drawn on it.
int piece_of(const Shape& s, glm::vec3 c) {
    const float sx = std::abs(s.seat.x);
    // mirrors: beside the hull, about the driver's eye, ahead of the seat
    if (std::abs(c.x) > s.hull_x + 0.03f && c.y > s.seat.y - 0.45f && c.y < s.seat.y + 0.25f && c.z > s.seat.z - 1.30f && c.z < s.seat.z + 0.10f)
        return c.x < 0.0f ? kMirrorL : kMirrorR;
    // doors: beside the front seat, sill to roof (the old rule: jeep.cpp "THE FRONT DOORS")
    if (s.doors && !(c.y < 0.30f || c.y > 2.4f || c.z < s.seat.z - 1.05f || c.z > s.seat.z + 0.50f)) {
        if (c.x < -(sx + 0.30f)) return kDoorL;
        if (c.x > sx + 0.30f) return kDoorR;
    }
    const float zf = 0.5f * (s.wheel[0].z + s.wheel[1].z), zr = 0.5f * (s.wheel[2].z + s.wheel[3].z);
    const float yb = 0.5f * (s.wheel[0].y + s.wheel[2].y) + 0.55f * s.wheel_r;
    if (c.z < zf - s.wheel_r - 0.12f && c.y < yb) return kBumperF;
    if (c.z > zr + s.wheel_r + 0.12f && c.y < yb) return kBumperR;
    if (s.bonnet_y > 0.0f && c.z > zf - s.wheel_r - 0.12f && c.z < s.steering_hub.z - 0.45f && c.y > s.bonnet_y - 0.10f &&
        std::abs(c.x) < s.hull_x - 0.04f)
        return kBonnet;
    // the boot: a lid on a deck (its top, and the face behind the rear wheels above the bumper), or a
    // tailgate (the last 0.3 m of the car above the bumper), inside the rear wings' edges
    if (s.boot == 1 && s.boot_y > 0.0f && std::abs(c.x) < s.hull_x - 0.06f && c.y > yb && c.y < s.boot_y + 0.05f &&
        ((c.z > zr + 0.15f && c.y > s.boot_y - 0.10f) || c.z > s.hi.z - 0.18f))
        return kBoot;
    if (s.boot == 2 && std::abs(c.x) < s.hull_x - 0.06f && c.y > yb && c.z > s.hi.z - 0.30f && c.z > zr + s.wheel_r)
        return kBoot;
    // the front wings: the outer side ahead of the doors, over the bumper, under the bonnet's edge
    {
        const float top = s.bonnet_y > 0.0f ? s.bonnet_y - 0.10f : yb + 0.45f;
        if (c.z > zf - s.wheel_r - 0.12f && c.z < s.seat.z - 1.05f && c.y > yb && c.y < top && std::abs(c.x) > s.hull_x - 0.28f)
            return c.x < 0.0f ? kWingL : kWingR;
    }
    return kFixed;
}

float bonnet_top(const Shape& s, const glm::vec3* p, size_t n) {
    const float zf = 0.5f * (s.wheel[0].z + s.wheel[1].z);
    float top = -1.0f;
    for (size_t i = 0; i < n; ++i)
        if (std::abs(p[i].x) < 0.45f && p[i].z > zf - 0.10f && p[i].z < s.steering_hub.z - 0.50f) top = std::max(top, p[i].y);
    // (a bonnet is no higher than a little over the steering wheel; a flat front's "top" here is its windscreen or roof)
    return (top > 0.0f && top < s.steering_hub.y + 0.30f) ? top : -1.0f;
}

float boot_top(const Shape& s, const glm::vec3* p, size_t n) {
    const float zr = 0.5f * (s.wheel[2].z + s.wheel[3].z);
    float top = -1.0f;
    for (size_t i = 0; i < n; ++i)
        if (std::abs(p[i].x) < 0.45f && p[i].z > zr + 0.15f) top = std::max(top, p[i].y);
    return top;
}

int anchors(const Pieces& pc, int k, glm::vec3 o[4]) {
    if (k <= 0 || k >= kPieces || !pc.has[k]) return 0;
    const glm::vec3 c = pc.c[k], h = pc.h[k], lo = c - h, hi = c + h;
    switch (k) {
        case kDoorL: case kDoorR:          // two hinges down the front edge, the latch half way up the back edge
            o[0] = { c.x, c.y + 0.3f * h.y, lo.z }; o[1] = { c.x, c.y - 0.5f * h.y, lo.z }; o[2] = { c.x, c.y - 0.1f * h.y, hi.z }; return 3;
        case kBumperF: case kBumperR:      // the crash beam's mounts and the middle clip, across it half way back
            o[0] = { -0.6f * h.x, c.y, c.z }; o[1] = { 0.0f, c.y, c.z }; o[2] = { 0.6f * h.x, c.y, c.z }; return 3;
        case kBonnet:                      // two hinges at the windscreen, the latch at the front in the middle
            o[0] = { -0.7f * h.x, c.y, hi.z }; o[1] = { 0.7f * h.x, c.y, hi.z }; o[2] = { 0.0f, lo.y, lo.z + 0.05f }; return 3;
        case kBoot:                        // two hinges at the top front edge, the latch low at the back
            o[0] = { -0.7f * h.x, hi.y, lo.z }; o[1] = { 0.7f * h.x, hi.y, lo.z }; o[2] = { 0.0f, lo.y + 0.05f, hi.z }; return 3;
        case kWingL: case kWingR: {        // bolted along its top edge (inside) and to the front panel
            const float xi = k == kWingL ? hi.x : lo.x;
            o[0] = { xi, hi.y, hi.z - 0.10f }; o[1] = { xi, hi.y, lo.z + 0.15f }; o[2] = { c.x, c.y, lo.z + 0.05f }; return 3;
        }
        case kMirrorL: o[0] = { hi.x, c.y, c.z }; return 1;
        case kMirrorR: o[0] = { lo.x, c.y, c.z }; return 1;
        default: return 0;
    }
}

// ---- THE CAGE
Cage build_cage(const glm::vec3* p, size_t n, glm::vec3 lo, glm::vec3 hi) {
    Cage c;
    const int S = kStations;
    c.stations = S;
    const float len = std::max(hi.z - lo.z, 0.5f);
    const float half = 0.55f * len / float(S - 1) + 0.03f;
    for (int s = 0; s < S; ++s) {
        const float z = lo.z + 0.05f + (len - 0.10f) * float(s) / float(S - 1);
        float y0 = 1e9f, y1 = -1e9f;
        for (size_t i = 0; i < n; ++i) if (std::abs(p[i].z - z) < half) { y0 = std::min(y0, p[i].y); y1 = std::max(y1, p[i].y); }
        if (y0 > y1) { y0 = lo.y; y1 = hi.y; }
        const float H = std::max(y1 - y0, 0.2f);
        float wl = 0.0f, wu = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            if (std::abs(p[i].z - z) >= half) continue;
            const float ax = std::abs(p[i].x);
            if (p[i].y < y0 + 0.5f * H) wl = std::max(wl, ax);
            else if (p[i].y > y1 - 0.35f * H) wu = std::max(wu, ax);
        }
        if (wl <= 0.0f) wl = std::max(std::abs(lo.x), std::abs(hi.x)) * 0.9f;
        wu = std::clamp(wu, 0.3f * wl, wl);
        const float yl = y0 + 0.15f * H, yu = y1 - 0.04f;
        c.rest.push_back({ -wl, yl, z }); c.rest.push_back({ wl, yl, z });
        c.rest.push_back({ -wu, yu, z }); c.rest.push_back({ wu, yu, z });
    }
    c.pos = c.rest;
    auto beam = [&](int a, int b) {
        Beam bm; bm.a = uint8_t(a); bm.b = uint8_t(b);
        bm.rest0 = bm.rest = std::max(glm::distance(c.rest[size_t(a)], c.rest[size_t(b)]), 0.01f);
        c.beams.push_back(bm);
    };
    for (int s = 0; s < S; ++s) {
        for (int i = 0; i < 4; ++i) for (int j = i + 1; j < 4; ++j) beam(4 * s + i, 4 * s + j);
        if (s + 1 < S) for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) beam(4 * s + i, 4 * (s + 1) + j);
    }
    auto quad = [&](int a, int b, int d, int e) {       // a b at one station, d e the same corners at the next
        c.tris.push_back({ uint8_t(a), uint8_t(b), uint8_t(e) });
        c.tris.push_back({ uint8_t(a), uint8_t(e), uint8_t(d) });
    };
    for (int s = 0; s + 1 < S; ++s) {
        const int k = 4 * s, m = 4 * (s + 1);
        quad(k + 0, k + 2, m + 0, m + 2);     // left side
        quad(k + 1, k + 3, m + 1, m + 3);     // right side
        quad(k + 2, k + 3, m + 2, m + 3);     // top
        quad(k + 0, k + 1, m + 0, m + 1);     // bottom
    }
    for (int s : { 0, S - 1 }) {
        const int k = 4 * s;
        c.tris.push_back({ uint8_t(k + 0), uint8_t(k + 1), uint8_t(k + 3) });
        c.tris.push_back({ uint8_t(k + 0), uint8_t(k + 3), uint8_t(k + 2) });
    }
    return c;
}

void push(Cage& c, glm::vec3 at, glm::vec3 dir, float depth, float radius) {
    if (!c.valid() || depth <= 0.0f || radius <= 0.0f) return;
    // (the distance across the blow counts 0.4: a blow spreads over the face it lands on - a bumper's beam,
    //  a door's skin - and the cage has no points in the middle of a face, only at its corners. Into the
    //  car it counts whole: the far side is not moved by it)
    for (glm::vec3& q : c.pos) {
        const glm::vec3 v = q - at;
        const float al = glm::dot(v, dir);
        const glm::vec3 ac = v - dir * al;
        const float d = std::sqrt(al * al + 0.16f * glm::dot(ac, ac));
        if (d >= radius) continue;
        const float w = 1.0f - d / radius;
        q += dir * (depth * w * w);
    }
}

void settle(Cage& c, glm::vec3 at, float radius, int iterations) {
    if (!c.valid()) return;
    const size_t N = c.pos.size();
    std::vector<uint8_t> pin(N);
    for (size_t i = 0; i < N; ++i) pin[i] = glm::distance(c.pos[i], at) > 1.6f * radius ? 1 : 0;
    // the yield: what is strained past it stays so
    for (Beam& b : c.beams) {
        const float L = glm::distance(c.pos[b.a], c.pos[b.b]);
        const float e = (L - b.rest) / b.rest0;
        if (std::abs(e) > kYield) b.rest = L - (e > 0.0f ? 1.0f : -1.0f) * kYield * b.rest0;
        b.rest = std::clamp(b.rest, 0.5f * b.rest0, 1.5f * b.rest0);
    }
    // ... and the rest springs back
    for (int it = 0; it < iterations; ++it)
        for (const Beam& b : c.beams) {
            const float wa = pin[b.a] ? 0.0f : 1.0f, wb = pin[b.b] ? 0.0f : 1.0f;
            if (wa + wb <= 0.0f) continue;
            const glm::vec3 d = c.pos[b.b] - c.pos[b.a];
            const float L = glm::length(d);
            if (L < 1e-5f) continue;
            const glm::vec3 corr = d * ((L - b.rest) / L * 0.5f);
            c.pos[b.a] += corr * (wa / (wa + wb));
            c.pos[b.b] -= corr * (wb / (wa + wb));
        }
    for (size_t i = 0; i < N; ++i) {
        const glm::vec3 d = c.pos[i] - c.rest[i];
        const float l = glm::length(d);
        if (l > kMaxDisp) c.pos[i] = c.rest[i] + d * (kMaxDisp / l);
    }
}

float max_displacement(const Cage& c) {
    float m = 0.0f;
    for (size_t i = 0; i < c.pos.size() && i < c.rest.size(); ++i) m = std::max(m, glm::distance(c.pos[i], c.rest[i]));
    return m;
}

// ---- THE SKIN
void frames(const Cage& c, bool rest, std::vector<Frame>& out) {
    const std::vector<glm::vec3>& P = rest ? c.rest : c.pos;
    out.resize(c.tris.size());
    for (size_t t = 0; t < c.tris.size(); ++t) {
        const glm::vec3 a = P[c.tris[t][0]], b = P[c.tris[t][1]], d = P[c.tris[t][2]];
        glm::vec3 e1 = b - a;
        e1 = glm::length(e1) > 1e-6f ? glm::normalize(e1) : glm::vec3(1.0f, 0.0f, 0.0f);
        glm::vec3 nn = glm::cross(b - a, d - a);
        nn = glm::length(nn) > 1e-9f ? glm::normalize(nn) : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 e2 = glm::cross(nn, e1);
        out[t].o = a;
        out[t].R = glm::mat3(e1, e2, nn);
    }
}

Bind bind_vertex(const Cage& c, const std::vector<Frame>& rf, glm::vec3 p) {
    // The three nearest triangles, weighted so that a weight reaches nothing exactly where its
    // triangle stops being one of the three (1/(d^2+e) less the fourth's): two vertices side by
    // side never jump between different sets of triangles - the bend has no seam, a dent is a
    // rounded crease, not a torn edge (2026-11-27: with plain 1/(d^2+e) the set changed under
    // a vertex and a dented wing showed jagged triangles along those lines).
    Bind b;
    float best[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
    int bi[4] = { 0, 0, 0, 0 };
    for (size_t t = 0; t < c.tris.size(); ++t) {
        const glm::vec3 q = closest_on_tri(p, c.rest[c.tris[t][0]], c.rest[c.tris[t][1]], c.rest[c.tris[t][2]]);
        const float d2 = glm::dot(q - p, q - p);
        if (d2 >= best[3]) continue;
        int k = 3;
        while (k > 0 && d2 < best[k - 1]) { best[k] = best[k - 1]; bi[k] = bi[k - 1]; --k; }
        best[k] = d2; bi[k] = int(t);
    }
    constexpr float kE = 0.05f;
    const float w4 = best[3] < 1e29f ? 1.0f / (best[3] + kE) : 0.0f;
    float ws = 0.0f;
    for (int k = 0; k < 3; ++k) {
        b.t[k] = uint8_t(bi[k]);
        b.w[k] = std::max(0.0f, 1.0f / (best[k] + kE) - w4);
        ws += b.w[k];
        b.l[k] = glm::transpose(rf[size_t(bi[k])].R) * (p - rf[size_t(bi[k])].o);
    }
    if (ws <= 1e-9f) { b.w[0] = 1.0f; b.w[1] = b.w[2] = 0.0f; ws = 1.0f; }      // (all at one distance: the first)
    for (float& w : b.w) w /= ws;
    return b;
}

void deform(const State& s, const std::vector<Frame>& rf, const std::vector<Frame>& nf, const Bind& b,
            glm::vec3 p, glm::vec3 n, glm::vec3& out_p, glm::vec3& out_n, float& scratch) {
    glm::vec3 dp(0.0f), tilt(0.0f);
    scratch = 0.0f;
    for (const Mark& m : s.marks) {
        const glm::vec3 v = p - m.p;
        const float d = glm::length(v);
        if (d >= m.r) continue;
        const float q = d / m.r, f = (1.0f - q * q) * (1.0f - q * q);
        if (m.dent > 0.0f) {
            // (the blow's own dent with its folds: car_deform.h - until 2026-12-03 a smooth dimple, m.dir x dent x f)
            dp += car_deform::displace(car_deform::Impact{ m.p, m.dir, m.dent, m.r, m.seed }, p);
            const glm::vec3 rad = v - glm::dot(v, n) * n;
            const float rl = glm::length(rad);
            if (rl > 1e-4f) tilt += rad * (m.dent * (-4.0f * q * (1.0f - q * q) / m.r) / rl);
        }
        const float rs = std::min(m.r, 0.5f);      // (the paint is scratched where it was touched, not over the whole crumple)
        scratch = std::max(scratch, m.scratch * smooth01(rs, 0.4f * rs, d));
    }
    dp = car_deform::hold(s.cell, p, dp);          // (the cabin keeps its shape; a crumple zone gives kMaxCrush at most)
    const glm::vec3 p2 = p + dp;
    const glm::vec3 n2 = glm::normalize(n + tilt);
    if (rf.empty() || nf.size() != rf.size()) { out_p = p2; out_n = n2; return; }
    glm::vec3 op(0.0f), on(0.0f);
    for (int k = 0; k < 3; ++k) {
        const Frame& R0 = rf[b.t[k]];
        const Frame& R1 = nf[b.t[k]];
        const glm::vec3 l = b.l[k] + glm::transpose(R0.R) * dp;
        op += b.w[k] * (R1.o + R1.R * l);
        on += b.w[k] * (R1.R * (glm::transpose(R0.R) * n2));
    }
    out_p = op;
    out_n = glm::length(on) > 1e-6f ? glm::normalize(on) : n2;
}

float toe(const Cage& c, glm::vec3 wheel) {
    if (!c.valid() || c.stations < 2) return 0.0f;
    int best = 0;
    for (int s = 1; s < c.stations; ++s)
        if (std::abs(c.rest[size_t(4 * s)].z - wheel.z) < std::abs(c.rest[size_t(4 * best)].z - wheel.z)) best = s;
    const int side = wheel.x < 0.0f ? 0 : 1;
    const int other = best > 0 ? best - 1 : best + 1;             // (toward the car's end it is nearer to)
    const size_t i0 = size_t(4 * best + side), i1 = size_t(4 * other + side);
    const float dx = (c.pos[i1].x - c.rest[i1].x) - (c.pos[i0].x - c.rest[i0].x);
    const float dz = c.rest[i1].z - c.rest[i0].z;
    if (std::abs(dz) < 1e-3f) return 0.0f;
    // (the end ahead of the wheel pushed right: the wheel's nose points right)
    const float a = std::atan2(dx, std::abs(dz)) * (dz < 0.0f ? 1.0f : -1.0f);
    return std::clamp(0.3f * a, -0.035f, 0.035f);
}

// ---- A CAR'S DAMAGE
void State::reset(const Cage& built) {
    cage = built;
    cage.pos = cage.rest;
    for (Beam& b : cage.beams) b.rest = b.rest0;
    marks.clear();
    for (int p = 0; p < kPieces; ++p) hp[p] = piece_hp(p);
    lost = 0;
    windows = 0;
    for (int w = 0; w < kWindows; ++w) win_hp[w] = window_hp(w);
    for (float& h : wheel_hp) h = kWheelHp;
    flat = 0; burn = 0.0f; exploded = false;
    for (int w = 0; w < kWindows; ++w) { crack[w] = 0; crack_uv[w][0] = crack_uv[w][1] = 0; crack_seed[w] = 0; }
    fire = 0; fire_age = 0.0f; fire_total = false; tumble = 0.0f;
    for (car_deform::Align& a : align) a = car_deform::Align{};      // (the cell is the car's own: kept)
    given.assign(cage.pos.size(), 0.0f);
    given_beam.assign(cage.beams.size(), 0.0f);
    gen = 0;
}

uint16_t hit(State& s, const Pieces& pc, glm::vec3 p, glm::vec3 n_in, float closing, float slide, float toughness, bool bend) {
    if (!s.cage.valid()) return 0;
    closing = std::max(closing, 0.0f); slide = std::max(slide, 0.0f);
    toughness = std::max(toughness, 0.2f);
    if (glm::length(n_in) < 1e-4f) return 0;
    n_in = glm::normalize(n_in);
    bool changed = false;
    // the cage: from a blow at more than 9 km/h
    // A BLOW FROM ABOVE ON THE ROOF (landing on it, 2026-11-28): the roof is held only by its pillars, thin
    // beside the floor pan and the sills, and they give - it comes down kRoofCrush times as far as a blow
    // elsewhere would push in (a 3 m drop: ~0.35 m, was ~0.15). Still a dent of the cage, settled like any.
    float roof_top = -1e9f;
    for (size_t i = 2; i < s.cage.rest.size(); i += 4) roof_top = std::max({ roof_top, s.cage.rest[i].y, s.cage.rest[i + 1 < s.cage.rest.size() ? i + 1 : i].y });
    const bool roof_blow = n_in.y < -0.6f && p.y > roof_top - 0.35f;
    float roof_depth = 0.0f;
    if (closing > 2.5f && bend) {
        const float depth = std::min(roof_blow ? 0.55f : 0.50f, (closing - 2.5f) * 0.04f * (roof_blow ? kRoofCrush : 1.0f) / toughness);
        if (roof_blow) roof_depth = depth;
        // (2026-11-27, late: 1 + 0.05 x closing up to 1.8 m reached half the car - a blow at the nose moved
        //  the doors' points. Now 0.75 + 0.035 x closing, at most 1.5 m: the cage's points are 0.6 m apart)
        const float r = std::clamp(0.75f + 0.035f * closing, 0.75f, 1.5f);
        if (roof_blow) {
            // (the roof comes down as a panel on its pillars: its points - the upper two of every station - by
            //  how near they are across it, counted 0.4 as any blow across its face, reaching 2 m; the sills not)
            for (size_t i = 2; i < s.cage.pos.size(); i += ((i % 4) == 2 ? 1 : 3)) {
                const glm::vec3 v = s.cage.pos[i] - p;
                const float d = 0.4f * glm::length(v - n_in * glm::dot(v, n_in)) / 2.0f;
                if (d < 1.0f) s.cage.pos[i] += n_in * (depth * (1.0f - d) * (1.0f - d));
            }
        } else push(s.cage, p, n_in, depth, r);
        settle(s.cage, p, r);
        // THE CABIN KEEPS ITS SHAPE (2026-12-03): the cage's points round the people give kCabinCage level at
        // most - a T-bone at 60 km/h pushed the door half a metre into the seat. The roof may still come down.
        if (s.cell.valid)
            for (size_t i = 0; i < s.cage.pos.size(); ++i) {
                const glm::vec3 r0 = s.cage.rest[i];
                if (r0.z < s.cell.lo.z || r0.z > s.cell.hi.z) continue;
                glm::vec3 d = s.cage.pos[i] - r0;
                const float l = std::sqrt(d.x * d.x + d.z * d.z);
                if (l > kCabinCage) { d.x *= kCabinCage / l; d.z *= kCabinCage / l; s.cage.pos[i] = r0 + d; }
            }
        changed = true;
    }
    // a mark: its own dent and the paint scratched
    const float scr = std::min(1.0f, (slide > 1.2f ? 0.18f + 0.05f * slide : 0.0f) + (closing > 1.5f ? 0.06f * closing : 0.0f));
    // (2026-12-03, the crumple field: the blow's own dent is car_deform's - by the speed, reaching further the
    //  harder it is, with folds - where it was 7 cm at most in a dimple of half a metre)
    const float dent = kDentShare * car_deform::crush_depth(closing, toughness);
    if (scr > 0.02f || dent > 0.002f) {
        const float mr = std::max(std::clamp(0.14f + 0.012f * slide + 0.02f * closing, 0.14f, 0.5f), dent > 0.02f ? car_deform::crush_radius(closing) : 0.0f);
        Mark* near = nullptr;
        float nd = 1e9f;
        for (Mark& m : s.marks) {
            const float d = glm::distance(m.p, p);
            if (d < 0.6f * std::max(m.r, mr) && d < nd) { nd = d; near = &m; }
        }
        if (near) {
            near->p = glm::mix(near->p, p, 0.3f);
            near->r = std::min(1.2f, std::max(near->r, mr) + 0.01f);
            near->scratch = std::min(1.0f, near->scratch + 0.6f * scr);
            near->dent = std::min(kMaxDent, near->dent + 0.7f * dent);
            near->dir = glm::normalize(near->dir + n_in);
        } else {
            Mark m; m.p = p; m.dir = n_in; m.r = mr; m.scratch = scr; m.dent = std::min(dent, kMaxDent);
            m.seed = uint8_t((int(std::lround(p.x * 37.0f)) * 73 + int(std::lround(p.y * 41.0f)) * 19 + int(std::lround(p.z * 29.0f)) * 131 + int(s.marks.size()) * 7) & 0xFF);      // (from where it landed: the same on every machine)
            if (int(s.marks.size()) < kMaxMarks) s.marks.push_back(m);
            else {
                size_t weak = 0;
                for (size_t i = 1; i < s.marks.size(); ++i)
                    if (s.marks[i].scratch + 10.0f * s.marks[i].dent < s.marks[weak].scratch + 10.0f * s.marks[weak].dent) weak = i;
                s.marks[weak] = m;
            }
        }
        changed = true;
    }
    // THE WINDOWS near the blow lose their strength (within 0.4 m of the glass's box); a crushed roof bursts the
    // glass under it - the windscreen and the side windows (the rear one too when it comes down far)
    auto box_d = [](glm::vec3 q, glm::vec3 c, glm::vec3 h) { return glm::length(glm::max(glm::abs(q - c) - h, glm::vec3(0.0f))); };
    if (roof_blow && closing > 2.5f && !bend) roof_depth = std::min(0.55f, (closing - 2.5f) * 0.04f * kRoofCrush / toughness);      // (a simulated cage: as hard on the glass)
    // (2026-12-05, CRASH SPECTACLE - engine/car_crashfx.h pane_cost: a pane CRACKS first - the laminated windscreen into a
    //  web that stays in, a toughened window crazed - and goes when its strength is gone; a door or pillar pushed in
    //  cracks the glass in it from further away; a blow while the car tumbles costs 2.5 times. Where it was first struck
    //  is kept (crack_uv, crack_seed): the web is drawn round it - glass.frag "A CRACKED CAR WINDOW")
    float zmid = 0.0f;
    if (!s.cage.rest.empty()) { float z0 = 1e9f, z1 = -1e9f; for (const glm::vec3& q : s.cage.rest) { z0 = std::min(z0, q.z); z1 = std::max(z1, q.z); } zmid = 0.5f * (z0 + z1); }
    const bool rolled = s.tumble > 0.5f;
    for (int w = 0; w < kWindows; ++w) {
        if (!pc.whas[w] || (s.windows & (1u << w))) continue;
        const float d = box_d(p, pc.wc[w], pc.wh[w]);
        const bool same_side = w >= kWinDoorL && (p.x < 0.0f) == (pc.wc[w].x < 0.0f) && std::abs(p.z - pc.wc[w].z) < pc.wh[w].z + 0.6f;
        float cost = crashfx::pane_cost(w, closing, d, same_side, p.z < zmid, rolled);
        // (a crushed roof: the toughened glass under it bursts; the windscreen cracks right across and is pushed out only
        //  when the roof comes down far; the rear window holds a little longer)
        if (roof_depth > (w == kWinRear ? 0.22f : 0.10f)) cost = w == kWinFront && roof_depth < 0.30f ? std::max(cost, 0.85f * s.win_hp[w]) : 1e6f;
        if (cost <= 0.0f) continue;
        if (s.crack[w] == 0) {      // (the first blow: where on the pane - its box's long axes - and the web's seed)
            const glm::vec3 lo = pc.wc[w] - pc.wh[w], ext = glm::max(2.0f * pc.wh[w], glm::vec3(1e-3f));
            const glm::vec3 q = glm::clamp((p - lo) / ext, glm::vec3(0.0f), glm::vec3(1.0f));
            s.crack_uv[w][0] = u8(255.0f * (w >= kWinDoorL ? q.z : q.x));
            s.crack_uv[w][1] = u8(255.0f * q.y);
            s.crack_seed[w] = uint8_t(crashfx::hash(uint32_t(std::lround(p.x * 97.0f) * 131 + std::lround(p.y * 89.0f) * 31 + std::lround(p.z * 83.0f)) + uint32_t(w)) & 0xFFu);
        }
        s.win_hp[w] -= cost;
        changed = true;
        if (s.win_hp[w] <= 0.0f) { s.win_hp[w] = 0.0f; s.windows |= uint8_t(1u << w); }
        s.crack[w] = std::max(s.crack[w], crashfx::crack_level(w, s.win_hp[w]));
    }
    // THE ENGINE CATCHES FIRE (2026-12-05, crashfx): a front hit this hard always does (a dead engine sometimes: the
    // engine's side, vk_engine/car_crashfx.cpp - it knows the engine's health)
    if (closing >= crashfx::kFireFrontHit && s.fire == crashfx::kNoFire && s.cage.valid()) {
        float z0 = 1e9f, z1 = -1e9f;
        for (const glm::vec3& q : s.cage.rest) { z0 = std::min(z0, q.z); z1 = std::max(z1, q.z); }
        if (p.z < z0 + 0.33f * (z1 - z0) && n_in.z > 0.5f) start_fire(s, crashfx::ignite_delay(uint32_t(s.gen) * 7u + uint32_t(closing * 10.0f)));
    }
    // THE WHEELS: a blow over 8 m/s within 0.45 m of a wheel's tyre takes its strength (as the square of how
    // near); at none it is torn off its suspension
    uint16_t wheels_off = 0;
    if (pc.wheel_r > 0.0f && closing > 8.0f)
        for (int w = 0; w < 4; ++w) {
            const uint16_t bit = uint16_t(1u << (kWheelBit + w));
            if (s.lost & bit) continue;
            const float d = std::max(0.0f, glm::distance(p, pc.wheel[w]) - pc.wheel_r) / 0.45f;
            if (d >= 1.0f) continue;
            s.wheel_hp[w] -= (closing - 8.0f) * 14.0f * (1.0f - d * d) / toughness * crashfx::wheel_blow_factor(n_in);      // (on its face, along the axle: 1.6 x - crashfx)
            changed = true;
            if (s.wheel_hp[w] <= 0.0f) { s.wheel_hp[w] = 0.0f; s.lost |= bit; wheels_off |= bit; }
        }
    // THE WHEELS' ALIGNMENT (2026-12-03, car_deform.h knock): a blow over 18 km/h near a wheel bends what holds it
    if (pc.wheel_r > 0.0f)
        for (int w = 0; w < 4; ++w)
            if (!(s.lost & (1u << (kWheelBit + w))) && car_deform::knock(s.align[w], pc.wheel[w], pc.wheel_r, p, n_in, closing, toughness)) changed = true;
    // THE PIECES WHOSE HINGES, LATCH OR MOUNTS ARE NEAR IT lose hit points; at none they come off. (Until
    // 2026-11-27, late, a blow within 0.7 m of a piece's BOX cost it - and a door's box runs from the
    // wheel arch to behind the seat, sill to roof, so blows almost anywhere on the car took the doors'
    // points. A blow on the panel itself dents it where it is; only what holds it lets go.)
    uint16_t off = 0;
    // (the blow reaches as far in as it crushes the car: what holds a piece within kAnchorReach of the line
    //  from where it landed to where the crush stopped takes it)
    const float crush = closing > 2.5f ? std::min(0.50f, (closing - 2.5f) * 0.04f / toughness) : 0.0f;
    auto reach = [&](glm::vec3 a) { const float t = std::clamp(glm::dot(a - p, n_in), 0.0f, crush); return glm::distance(a, p + n_in * t); };
    const float dmg = (10.0f * std::max(closing - 2.0f, 0.0f) + 0.05f * std::max(slide - 4.0f, 0.0f)) / toughness;
    if (dmg > 0.0f)
        for (int k = 1; k < kPieces; ++k) {
            if (!pc.has[k] || (s.lost & (1u << k))) continue;
            glm::vec3 a[4];
            const int na = anchors(pc, k, a);
            float w = 0.0f;
            for (int i = 0; i < na; ++i) { const float q = reach(a[i]) / kAnchorReach; w = std::max(w, 1.0f - q * q); }
            if (w <= 0.0f) continue;
            s.hp[k] -= dmg * w;
            changed = true;
            if (s.hp[k] <= 0.0f) { s.hp[k] = 0.0f; s.lost |= uint16_t(1u << k); off |= uint16_t(1u << k); }
        }
    off |= wheels_off;
    if (changed) ++s.gen;
    return off;
}

// ---- THE WIRE: [3 format][car][gen lo, hi][lost lo, hi][windows][hp x 10][points][3 x int8 cm each][marks][11 bytes each]
std::vector<uint8_t> encode(const State& s, uint8_t car) {
    std::vector<uint8_t> o;
    o.reserve(19 + 3 * s.cage.pos.size() + 11 * s.marks.size());
    o.push_back(6); o.push_back(car);
    o.push_back(uint8_t(s.gen & 0xFF)); o.push_back(uint8_t(s.gen >> 8));
    o.push_back(uint8_t(s.lost & 0xFF)); o.push_back(uint8_t(s.lost >> 8));
    o.push_back(s.windows);
    for (int k = 1; k < kPieces; ++k) o.push_back(u8(s.hp[k] / piece_hp(k) * 255.0f));
    o.push_back(uint8_t(std::min<size_t>(s.cage.pos.size(), 255)));
    for (size_t i = 0; i < s.cage.pos.size() && i < 255; ++i) {
        const glm::vec3 d = (s.cage.pos[i] - s.cage.rest[i]) * 100.0f;
        o.push_back(uint8_t(q8(d.x))); o.push_back(uint8_t(q8(d.y))); o.push_back(uint8_t(q8(d.z)));
    }
    o.push_back(uint8_t(s.marks.size()));
    for (const Mark& m : s.marks) {
        o.push_back(uint8_t(q8(m.p.x / 0.025f))); o.push_back(uint8_t(q8(m.p.y / 0.025f))); o.push_back(uint8_t(q8(m.p.z / 0.025f)));
        o.push_back(uint8_t(q8(m.dir.x * 127.0f))); o.push_back(uint8_t(q8(m.dir.y * 127.0f))); o.push_back(uint8_t(q8(m.dir.z * 127.0f)));
        o.push_back(u8(m.r * 100.0f)); o.push_back(u8(m.scratch * 255.0f)); o.push_back(u8(m.dent * 500.0f));      // (format 5: 2 mm steps - to 0.51 m)
        o.push_back(m.seed); o.push_back(0);      // (the folds' seed; one spare)
    }
    // (format 4: the shots' - the flat tyres, the burn, blown up)
    o.push_back(s.flat); o.push_back(u8(s.burn * 255.0f)); o.push_back(s.exploded ? 1 : 0);
    // (format 5: the wheels' alignment)
    for (const car_deform::Align& a : s.align) { o.push_back(uint8_t(q8(a.toe / car_deform::kMaxToe * 127.0f))); o.push_back(uint8_t(q8(a.camber / car_deform::kMaxCamber * 127.0f))); }
    // (format 6, 2026-12-05: the panes' cracks, where each was first struck and its seed; the fire's stage, its age in quarter
    //  seconds from -60 s, whether it spreads - engine/car_crashfx.h)
    for (int w = 0; w < kWindows; ++w) { o.push_back(s.crack[w]); o.push_back(s.crack_uv[w][0]); o.push_back(s.crack_uv[w][1]); o.push_back(s.crack_seed[w]); }
    {
        const int q = std::clamp(int(std::lround((s.fire_age + 60.0f) * 4.0f)), 0, 65535);
        o.push_back(s.fire); o.push_back(uint8_t(q & 0xFF)); o.push_back(uint8_t(q >> 8)); o.push_back(s.fire_total ? 1 : 0);
    }
    return o;
}

bool decode(const uint8_t* d, size_t n, uint8_t& car, State& s) {
    if (!d || n < 7 + size_t(kPieces) || (d[0] < 2 || d[0] > 6)) return false;      // (format 2: eleven pieces, two bytes of them lost; 3: and the windows, the wheels in `lost`; 4: and the shots')
    const size_t tail = d[0] >= 6 ? 11 + 4 * size_t(kWindows) + 4 : d[0] >= 5 ? 11 : d[0] >= 4 ? 3 : 0;
    size_t at = 1;
    car = d[at++];
    const uint16_t gen = uint16_t(d[at] | (d[at + 1] << 8)); at += 2;
    const uint16_t lost = uint16_t(d[at] | (d[at + 1] << 8)); at += 2;
    const uint8_t windows = d[0] >= 3 ? d[at++] : 0;
    float hp[kPieces]{};
    for (int k = 1; k < kPieces; ++k) hp[k] = float(d[at++]) / 255.0f * piece_hp(k);
    const size_t np = d[at++];
    if (np != s.cage.rest.size() || n < at + 3 * np + 1) return false;
    std::vector<glm::vec3> pos(np);
    for (size_t i = 0; i < np; ++i, at += 3)
        pos[i] = s.cage.rest[i] + glm::vec3(float(int8_t(d[at])), float(int8_t(d[at + 1])), float(int8_t(d[at + 2]))) * 0.01f;
    const size_t nm = d[at++];
    if (nm > size_t(kMaxMarks) || n != at + 11 * nm + tail) return false;
    s.marks.clear();
    for (size_t i = 0; i < nm; ++i, at += 11) {
        Mark m;
        m.p = glm::vec3(float(int8_t(d[at])), float(int8_t(d[at + 1])), float(int8_t(d[at + 2]))) * 0.025f;
        const glm::vec3 dir = glm::vec3(float(int8_t(d[at + 3])), float(int8_t(d[at + 4])), float(int8_t(d[at + 5])));
        m.dir = glm::length(dir) > 1.0f ? glm::normalize(dir) : glm::vec3(0.0f, 0.0f, 1.0f);
        m.r = std::max(0.02f, float(d[at + 6]) * 0.01f); m.scratch = float(d[at + 7]) / 255.0f; m.dent = float(d[at + 8]) * (d[0] >= 5 ? 0.002f : 0.001f);
        m.seed = d[0] >= 5 ? d[at + 9] : 0;
        s.marks.push_back(m);
    }
    if (tail) { s.flat = d[at]; s.burn = float(d[at + 1]) / 255.0f; s.exploded = d[at + 2] != 0; }
    if (tail >= 11)
        for (int w = 0; w < 4; ++w) {
            s.align[w].toe = float(int8_t(d[at + 3 + 2 * size_t(w)])) / 127.0f * car_deform::kMaxToe;
            s.align[w].camber = float(int8_t(d[at + 4 + 2 * size_t(w)])) / 127.0f * car_deform::kMaxCamber;
        }
    uint8_t crack[kWindows]{}, cuv[kWindows][2]{}, cseed[kWindows]{};
    uint8_t fire = 0; float fire_age = 0.0f; bool fire_total = false;
    if (d[0] >= 6) {      // (format 6: the cracks and the fire)
        size_t k = at + 11;
        for (int w = 0; w < kWindows; ++w, k += 4) { crack[w] = d[k]; cuv[w][0] = d[k + 1]; cuv[w][1] = d[k + 2]; cseed[w] = d[k + 3]; }
        fire = d[k] <= 3 ? d[k] : 0; fire_age = float(int(d[k + 1]) | (int(d[k + 2]) << 8)) * 0.25f - 60.0f; fire_total = d[k + 3] != 0;
    }
    s.cage.pos = pos;
    // (the beams take the shape as it is: if this machine gets the car and strikes it again,
    //  it bends on from here)
    for (Beam& b : s.cage.beams) b.rest = std::clamp(glm::distance(pos[b.a], pos[b.b]), 0.5f * b.rest0, 1.5f * b.rest0);
    s.lost = lost;
    s.hp[0] = piece_hp(0);
    s.windows = windows;
    for (int w = 0; w < kWindows; ++w) s.win_hp[w] = (windows & (1u << w)) ? 0.0f : crashfx::hp_of_crack(w, crack[w]);
    for (int w = 0; w < kWindows; ++w) { s.crack[w] = crack[w]; s.crack_uv[w][0] = cuv[w][0]; s.crack_uv[w][1] = cuv[w][1]; s.crack_seed[w] = cseed[w]; }
    if (d[0] >= 6) { s.fire = fire; s.fire_age = fire_age; s.fire_total = fire_total; }
    for (int w = 0; w < 4; ++w) s.wheel_hp[w] = (lost & (1u << (kWheelBit + w))) ? 0.0f : kWheelHp;
    for (int k = 1; k < kPieces; ++k) s.hp[k] = (lost & (1u << k)) ? 0.0f : std::max(hp[k], 0.01f);
    s.gen = gen;
    return true;
}

}  // namespace vibe::car_damage

namespace vibe::car_damage {

uint16_t overload(State& s, const Pieces& pc, const std::vector<glm::vec3>& points, const std::vector<float>& over, float hp_per_m, const std::vector<float>* per_beam) {
    uint16_t off = 0;
    bool changed = false;
    // BY THE BEAMS A PIECE IS BOLTED TO (2026-12-04, round 5). By points, a mount took the yield of every cage point
    // within 0.6 m - all the beams that meet there, whichever way they run. The cage is coarse (its stations 0.7 m
    // apart, four corners each), so a hinge took the yield of a corner it is not fixed to: the bonnet's hinge at the
    // cowl that of the struck side's A-pillar corner (0.36 m off) in a side hit, a short car's door hinges that of
    // its crushed nose. A mount sits on the structure: it takes a beam's yield only where the beam passes it - within
    // kMountReach of the beam's line - and each beam's first kBeamGive of yield, in all, costs nothing.
    if (per_beam && per_beam->size() == s.cage.beams.size() && points.size() == s.cage.pos.size()) {
        if (s.given_beam.size() != per_beam->size()) s.given_beam.assign(per_beam->size(), 0.0f);
        for (size_t b = 0; b < per_beam->size(); ++b) {
            const float yb = (*per_beam)[b];
            if (yb <= 0.0f) continue;
            const float was = s.given_beam[b];
            s.given_beam[b] += yb;
            // (counted at both its ends, as by points: the same metres, the same hp_per_m)
            const float counted = 2.0f * (std::max(0.0f, s.given_beam[b] - kBeamGive) - std::max(0.0f, was - kBeamGive));
            if (counted <= 0.0f) continue;
            // (a beam across the inside - corner to opposite corner of the box - is not one a piece can be bolted to:
            //  it stands for the cage's stiffness against shear, and passes the cowl in a side hit)
            const int ca = s.cage.beams[b].a, cb = s.cage.beams[b].b;
            const bool end_face = ca / 4 == cb / 4 && (ca / 4 == 0 || ca / 4 == s.cage.stations - 1);
            if (((ca % 4) ^ (cb % 4)) == 3 && !end_face) continue;
            const glm::vec3 p0 = points[size_t(ca)], p1 = points[size_t(cb)];
            const glm::vec3 d = p1 - p0;
            const float dd = std::max(glm::dot(d, d), 1e-8f);
            // (a beam crumples where it was struck: at the end that was pushed in. Across the car the cowl's beam is
            //  shortened by a side hit at the struck end - the far side's door hinges, at its other end, keep theirs.
            //  e0, e1: each end's share by the square of how far it moved from where it was built, 1 each when they
            //  moved alike. Round 6: by the joints' yield, until then, the far end took a third - the cross beams'
            //  own yield is counted at both their ends - and the far side's door and wing lost 26 - 30 % in a 60 km/h
            //  side hit; by the distance moved, linearly, still 15 - 20 %: the car's frame is fitted to all its
            //  points, so the far side, which did not move, shows the crush's drift - 1.5 cm against 9)
            const glm::vec3 m0 = p0 - s.cage.rest[size_t(ca)], m1 = p1 - s.cage.rest[size_t(cb)];
            const float o0 = glm::dot(m0, m0), o1 = glm::dot(m1, m1);
            const float e0 = o0 + o1 > 1e-6f ? 2.0f * o0 / (o0 + o1) : 1.0f, e1 = 2.0f - e0;
            for (int k = 1; k < kPieces; ++k) {
                if (!pc.has[k] || (s.lost & (1u << k))) continue;
                glm::vec3 a[4];
                const int na = anchors(pc, k, a);
                float w = 0.0f;
                for (int j = 0; j < na; ++j) {
                    const float t = std::clamp(glm::dot(a[j] - p0, d) / dd, 0.0f, 1.0f);
                    w = std::max(w, (1.0f - glm::distance(a[j], p0 + d * t) / kMountReach) * (e0 + (e1 - e0) * t));
                }
                if (w <= 0.0f) continue;
                // (a hinged piece - a door, the bonnet, the boot lid - hangs from a pillar or the cowl by hinges and
                //  a latch: pushed through it, across its face, it tears off; crushed along its face it jams, which
                //  the hinges carry. So it counts as far as the beam's crushed end was pushed across its face (from
                //  where it was built, cos squared): not a short car's doors next to its crushed nose, nor a bonnet
                //  over a cowl shortened by a side hit. A bolted panel - bumper, wing - takes it whichever way)
                const bool door = k == kDoorL || k == kDoorR, lid = k == kBonnet || k == kBoot;
                if (door || lid) {
                    const glm::vec3 m = e0 * (p0 - s.cage.rest[size_t(ca)]) + e1 * (p1 - s.cage.rest[size_t(cb)]);
                    const float mm = glm::dot(m, m);
                    const float c = mm > 1e-8f ? (door ? m.x : m.y) / std::sqrt(mm) : 0.0f;
                    w *= c * c;
                }
                s.hp[k] -= hp_per_m * counted * w;
                changed = true;
                if (s.hp[k] <= 0.0f) { s.hp[k] = 0.0f; s.lost |= uint16_t(1u << k); off |= uint16_t(1u << k); }
            }
        }
        if (changed) ++s.gen;
        return off;
    }
    // (only the yield round a piece's hinges, latch or mounts costs it - falling off as 1 - d / 0.6 m. Until
    //  2026-11-27, late, every point within 0.3 m of a piece's box did: the doors' boxes held half the
    //  cage's points, and a hard crash anywhere strains the long beams the whole length of the car)
    // THE GIVE (2026-12-04, round 4): a piece's mounts take some bend before they let go. A 60 km/h hit side-on into a
    // wall yields every beam of the cage a little - the far side's and the far ends' mass is pulled along through
    // them - 0.3 - 0.8 at each of the 32 points; all of it was counted, and every piece came off, the bumpers and the
    // bonnet at the far ends with the struck side's doors. Where the car was struck the yield is 2 - 3 and more. So the
    // first kMountGive of each point's yield, in all its hits, costs nothing.
    if (s.given.size() != points.size()) s.given.assign(points.size(), 0.0f);
    for (size_t i = 0; i < points.size() && i < over.size(); ++i) {
        if (over[i] <= 0.0f) continue;
        const float was = s.given[i];
        s.given[i] += over[i];
        const float counted = std::max(0.0f, s.given[i] - kMountGive) - std::max(0.0f, was - kMountGive);
        if (counted <= 0.0f) continue;
        for (int k = 1; k < kPieces; ++k) {
            if (!pc.has[k] || (s.lost & (1u << k))) continue;
            glm::vec3 a[4];
            const int na = anchors(pc, k, a);
            float w = 0.0f;
            for (int j = 0; j < na; ++j) w = std::max(w, 1.0f - glm::distance(a[j], points[i]) / 0.6f);
            if (w <= 0.0f) continue;
            s.hp[k] -= hp_per_m * counted * w;
            changed = true;
            if (s.hp[k] <= 0.0f) { s.hp[k] = 0.0f; s.lost |= uint16_t(1u << k); off |= uint16_t(1u << k); }
        }
    }
    if (changed) ++s.gen;
    return off;
}

}  // namespace vibe::car_damage

namespace vibe::car_damage {

bool window_shot(State& s, int w) {
    if (w < 0 || w >= kWindows || (s.windows & (1u << w))) return false;
    s.win_hp[w] -= w == kWinFront ? 31.0f : 1e6f;          // (the windscreen holds two, the third goes through; the others burst)
    if (s.crack[w] == 0) { s.crack_uv[w][0] = s.crack_uv[w][1] = 128; s.crack_seed[w] = uint8_t(crashfx::hash(uint32_t(s.gen) + uint32_t(w) * 977u) & 0xFFu); }
    s.crack[w] = std::max(s.crack[w], crashfx::crack_level(w, std::max(s.win_hp[w], 0.0f)));
    ++s.gen;
    if (s.win_hp[w] > 0.0f) return false;
    s.win_hp[w] = 0.0f;
    s.windows |= uint8_t(1u << w);
    return true;
}

uint16_t explode(State& s, const Pieces& pc) {
    if (s.exploded) return 0;
    s.exploded = true;
    s.burn = 1.0f;
    uint16_t off = 0;
    for (int k = 1; k < kPieces; ++k)
        if (pc.has[k] && !(s.lost & (1u << k))) { s.hp[k] = 0.0f; s.lost |= uint16_t(1u << k); off |= uint16_t(1u << k); }
    // (two wheels go - the front left and the rear right: the wreck sits down crooked; the tyres all burn flat)
    for (int w : { 0, 3 }) {
        const uint16_t bit = uint16_t(1u << (kWheelBit + w));
        if (pc.wheel_r > 0.0f && !(s.lost & bit)) { s.wheel_hp[w] = 0.0f; s.lost |= bit; off |= bit; }
    }
    s.flat = 0x0F;
    for (int w = 0; w < kWindows; ++w) { s.win_hp[w] = 0.0f; s.crack[w] = 255; }
    s.windows = uint8_t((1u << kWindows) - 1u);
    // the cage blown out from inside: the roof up, the sides out (a push from the middle, outward everywhere)
    if (s.cage.valid()) {
        glm::vec3 c(0.0f);
        for (const glm::vec3& p : s.cage.rest) c += p;
        c /= float(s.cage.rest.size());
        for (size_t i = 0; i < s.cage.pos.size(); ++i) {
            glm::vec3 d = s.cage.rest[i] - c;
            d.y = std::max(d.y, 0.0f) * 1.5f;
            const float l = glm::length(d);
            if (l > 1e-3f) s.cage.pos[i] += d / l * (0.10f + 0.06f * float(i % 3));
        }
        for (Beam& b : s.cage.beams) b.rest = glm::distance(s.cage.pos[b.a], s.cage.pos[b.b]);
    }
    ++s.gen;
    return off;
}

ShotOut shot(State& s, const Pieces& pc, glm::vec3 p, glm::vec3 dir, float toughness) {
    ShotOut out;
    if (!s.cage.valid() || s.exploded) return out;
    toughness = std::max(toughness, 0.2f);
    dir = glm::length(dir) > 1e-4f ? glm::normalize(dir) : glm::vec3(0.0f, 0.0f, 1.0f);
    // a scorch with a small dent of its own (the mark's scratch is the burnt paint, its dent the softened panel)
    {
        const float mr = 0.12f;
        Mark* close_by = nullptr;
        float nd = 1e9f;
        for (Mark& m : s.marks) {
            const float d = glm::distance(m.p, p);
            if (d < 0.6f * std::max(m.r, mr) && d < nd) { nd = d; close_by = &m; }
        }
        if (close_by) {
            close_by->r = std::min(0.35f, close_by->r + 0.015f);
            close_by->scratch = std::min(1.0f, close_by->scratch + 0.35f);
            close_by->dent = std::min(0.06f, close_by->dent + 0.006f / toughness);
        } else {
            Mark m; m.p = p; m.dir = dir; m.r = mr; m.scratch = 0.55f; m.dent = 0.008f / toughness;
            if (int(s.marks.size()) < kMaxMarks) s.marks.push_back(m);
            else {
                size_t weak = 0;
                for (size_t i = 1; i < s.marks.size(); ++i)
                    if (s.marks[i].scratch + 10.0f * s.marks[i].dent < s.marks[weak].scratch + 10.0f * s.marks[weak].dent) weak = i;
                s.marks[weak] = m;
            }
        }
    }
    // a tyre: within the wheel's radius of its centre, across the tyre's width (no heat: it is not the bay or the tank)
    bool on_wheel = false;
    if (pc.wheel_r > 0.0f)
        for (int w = 0; w < 4; ++w) {
            if (s.lost & (1u << (kWheelBit + w))) continue;
            const glm::vec3 d = p - pc.wheel[w];
            if (std::abs(d.x) < 0.30f && glm::length(glm::vec2(d.y, d.z)) < pc.wheel_r * 1.05f) {
                on_wheel = true;
                if (!(s.flat & (1u << w))) { s.flat |= uint8_t(1u << w); out.tyre = w; }
                break;
            }
        }
    // a piece whose hinge, latch or mount the shot lands next to (a mirror goes at once, a door takes several)
    for (int k = 1; k < kPieces; ++k) {
        if (!pc.has[k] || (s.lost & (1u << k))) continue;
        glm::vec3 a[4];
        const int na = anchors(pc, k, a);
        float w = 0.0f;
        for (int i = 0; i < na; ++i) w = std::max(w, 1.0f - glm::distance(a[i], p) / 0.25f);
        if (w <= 0.0f) continue;
        s.hp[k] -= 14.0f * w / toughness;
        if (s.hp[k] <= 0.0f) { s.hp[k] = 0.0f; s.lost |= uint16_t(1u << k); out.off |= uint16_t(1u << k); }
    }
    // the engine bay (the front third), the fuel tank (the rear third, low down), elsewhere the body
    float z0 = 1e9f, z1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (const glm::vec3& q : s.cage.rest) { z0 = std::min(z0, q.z); z1 = std::max(z1, q.z); y0 = std::min(y0, q.y); y1 = std::max(y1, q.y); }
    const float lz = std::max(z1 - z0, 0.5f);
    out.bay = !on_wheel && p.z < z0 + 0.33f * lz;
    out.tank = !on_wheel && !out.bay && p.z > z0 + 0.62f * lz && p.y < y0 + 0.45f * (y1 - y0);
    s.burn = std::min(1.0f, s.burn + (out.bay ? kShotBay : out.tank ? kShotTank : kShotBody) / toughness);
    if (s.burn >= 1.0f) { out.off |= explode(s, pc); out.blew_up = true; return out; }
    ++s.gen;
    return out;
}

}  // namespace vibe::car_damage

namespace vibe::car_damage {

uint16_t corner_landing(State& s, float vn, unsigned mask, float toughness) {
    int down = 0;
    for (int w = 0; w < 4; ++w) if (mask & (1u << w)) ++down;
    const float cost = crashfx::corner_landing_cost(vn, down, toughness);
    if (cost <= 0.0f) return 0;
    uint16_t off = 0;
    for (int w = 0; w < 4; ++w) {
        const uint16_t bit = uint16_t(1u << (kWheelBit + w));
        if (!(mask & (1u << w)) || (s.lost & bit)) continue;
        s.wheel_hp[w] -= cost;
        if (s.wheel_hp[w] <= 0.0f) { s.wheel_hp[w] = 0.0f; s.lost |= bit; off |= bit; }
    }
    ++s.gen;
    return off;
}

bool start_fire(State& s, float delay) {
    if (s.fire != crashfx::kNoFire) return false;
    s.fire = crashfx::kSmoulder;
    s.fire_age = -std::max(delay, 0.0f);
    ++s.gen;
    return true;
}

bool landing(State& s, float dv, unsigned mask, float toughness, float hp_per_ms) {
    bool changed = false;
    for (int w = 0; w < 4; ++w)
        if ((mask & (1u << w)) && !(s.lost & (1u << (kWheelBit + w))) &&
            car_deform::knock_landing(s.align[w], (w & 1) == 0, dv, toughness, uint8_t(s.gen * 31u + unsigned(w)))) {
            changed = true;
            // (2026-12-05, car_landing.h: the wheel loses strength by the knock too - never to nothing in one landing)
            if (hp_per_ms > 0.0f) s.wheel_hp[w] = std::max(std::min(s.wheel_hp[w], 0.25f * kWheelHp), s.wheel_hp[w] - (dv - car_deform::kLandingKnock) * hp_per_ms / std::max(toughness, 0.2f));
        }
    if (changed) ++s.gen;
    return changed;
}

}  // namespace vibe::car_damage
