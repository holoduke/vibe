#pragma once

// [ruts 2026-12-05] THE SOIL'S RUTS ON THE CPU - the one field the ground is drawn with and the wheels feel (the owner: "the
// car feels them"; docs/ARCHITECTURE.md "Ruts that are felt"). engine/soil_tracks.h has the rules (kinds, depth, the berm).
//
// WHY THE CPU OWNS IT (and not a read-back of the GPU's picture): the wheels need the rut under them in the physics step
// that runs now, not two frames late; a read-back of a 64 m window also knows nothing of a place the window has left. And
// computing the same thing twice (GPU stamps + a CPU twin) could not agree exactly - the GPU writes half floats and rounds
// on every write, the CPU does not. So the CPU stamps the wear (float, world-anchored chunks of 8 m at the fine window's
// 6.25 cm) and copies the texels of the window round the player into a buffer (half floats) that track_stamp.comp reads;
// track_stamp.comp / track_rim.comp make the berm from those very halves, and relief_texel() below makes it from the same
// halves by the same sums. The drawn and the felt height differ by float rounding only (tested: tests/test_soil_ruts.cpp).
//
// THE SAME ON EVERY MACHINE: nothing is sent. Every machine stamps the cars it knows - its own car, the other players'
// (from their replicated poses, at any distance) and the NPC traffic (host-authoritative, replicated) - with a rule that
// adds a pass's wear ONCE, as the wheel's middle passes a texel, whatever the frame rate (stamp()): two machines that saw
// the same paths have the same field. What differs is only what their views of a path differ by (a remote car is drawn
// from snapshots; tested within 1 cm: "replication").
//
// No engine types here (glm only): the tests use it as it is.

#include "engine/soil_tracks.h"

#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace vibe::soil_tracks {

constexpr float kFineTexel = 0.0625f;     // = PostFxState::kTrkTexel (the window track_stamp.comp draws)
constexpr int   kChunkN    = 128;         // texels a chunk's side: 8 m, 64 KB
constexpr int   kChunkMax  = 768;         // at most 48 MB; the one stamped longest ago goes first
constexpr double kChunkLife = 2400.0;     // s after its last stamp (as kTileLife: even wear 12 has faded to a faint mark)

// The half float the GPU reads (glm: round to nearest).
inline float half_round(float v) { return glm::unpackHalf1x16(glm::packHalf1x16(v)); }

// The berm's Gaussian (soil_tracks.h kBermSigma), normalised over its 2 kBermR + 1 taps - track_stamp.comp / track_rim.comp
// work out the same weights.
inline const float* berm_weights() {
    static const auto w = [] {
        std::vector<float> k(size_t(2 * kBermR + 1));
        float s = 0.0f;
        for (int u = -kBermR; u <= kBermR; ++u) {
            const float x = float(u) * kFineTexel / kBermSigma;
            k[size_t(u + kBermR)] = std::exp(-0.5f * x * x);
            s += k[size_t(u + kBermR)];
        }
        for (float& v : k) v /= s;
        return k;
    }();
    return w.data();
}

// One stamp as grass_trail.cpp makes them (the two vec4 the GPU gets): seg = (x, z of the wheel now, how far it went back
// this frame), par = (half width, the snow's depth, the soil's wear a pass, the most wear).
struct StampIn { glm::vec4 seg, par; };

class Field {
public:
    struct Rect { int i0, j0, i1, j1; };              // world texels, inclusive

    // A frame's stamps (only those that wear the soil: par.z > 0). `now` the game's time (s).
    void stamp(const StampIn* s, size_t n, double now) {
        std::lock_guard<std::mutex> lk(mu_);
        now_ = now;
        // (a frame's capsule ends where the next frame's begins; the texels at that joint go to the one or the other by ONE
        // line through it - across the earlier frame's way - or a bend would leave a wedge unpressed on its outside and press
        // one twice on its inside: two machines' paths bend differently. The joints of last frame, to find each one's start.)
        ends_next_.clear();
        for (size_t k = 0; k < n; ++k) stamp_one(s[k]);
        ends_.swap(ends_next_);
        trim();
    }
    // The fade's step (soil_tracks.h fade_step: the factor this frame, 1 between steps).
    void fade(float factor, double now) {
        std::lock_guard<std::mutex> lk(mu_);
        now_ = now;
        if (factor == 1.0f) return;
        fold_ += -std::log(double(std::max(factor, 1e-6f)));
        fade_dirty_ = true;
        ++rev_;
        std::vector<uint64_t> gone;
        for (auto& kv : chunks_) if (now_ - kv.second.last > kChunkLife) gone.push_back(kv.first);
        for (uint64_t k : gone) drop(k);
    }

    // The wear at world texel (i, j) (its centre at ((i + 0.5) t, (j + 0.5) t), t = kFineTexel).
    float wear(int i, int j) { std::lock_guard<std::mutex> lk(mu_); return wear_at(i, j); }

    // THE RELIEF at a texel, as track_rim.comp writes it (m, >= 0: the berm; 0 on a rut's floor and on untouched ground)
    // - from the halves the GPU reads, by the same sums, rounded where the GPU stores a half.
    float relief_texel(int i, int j) {
        std::lock_guard<std::mutex> lk(mu_);
        Patch P; if (!patch(i, j, i, j, P)) return 0.0f;
        return P.relief(i, j);
    }
    // THE HEIGHT A WHEEL FEELS at (x, z): the relief between the four texels round it, as the ground shader samples it
    // (linear filter: terrain_rm_pebbles.glsl track_soil), and its slope (dh/dx, dh/dz). False: no rut within reach (h 0).
    bool height(float x, float z, float& h, glm::vec2& slope) {
        h = 0.0f; slope = glm::vec2(0.0f);
        const float fx = x / kFineTexel - 0.5f, fz = z / kFineTexel - 0.5f;
        const int i0 = int(std::floor(fx)), j0 = int(std::floor(fz));
        const float ax = fx - float(i0), az = fz - float(j0);
        std::lock_guard<std::mutex> lk(mu_);
        Patch P; if (!patch(i0, j0, i0 + 1, j0 + 1, P)) return false;
        const float r00 = P.relief(i0, j0), r10 = P.relief(i0 + 1, j0), r01 = P.relief(i0, j0 + 1), r11 = P.relief(i0 + 1, j0 + 1);
        const float a = r00 + (r10 - r00) * ax, b = r01 + (r11 - r01) * ax;
        h = a + (b - a) * az;
        slope.x = ((r10 - r00) * (1.0f - az) + (r11 - r01) * az) / kFineTexel;
        slope.y = (b - a) / kFineTexel;
        return true;
    }

    // THE WINDOW: writes into `dst` (N x N half floats, stored by world texel mod N - a ring, so a moving window rewrites only
    // what entered it) the texels of the window whose first texel is (wi, wj) that changed since the last call: all of it the
    // first time or after a jump, the strips that entered, the stamps' boxes, every chunk in it after a fade step. Returns
    // how many texels were written.
    size_t sync_window(uint16_t* dst, int N, int wi, int wj) {
        std::lock_guard<std::mutex> lk(mu_);
        size_t n = 0;
        auto put = [&](int i0, int j0, int i1, int j1) {        // (clipped to the window)
            i0 = std::max(i0, wi); j0 = std::max(j0, wj); i1 = std::min(i1, wi + N - 1); j1 = std::min(j1, wj + N - 1);
            for (int j = j0; j <= j1; ++j) {
                uint16_t* row = dst + size_t(j & (N - 1)) * size_t(N);
                int i = i0;
                while (i <= i1) {      // (chunk by chunk along the row)
                    const int ce = std::min(i1, (floor_div(i, kChunkN) + 1) * kChunkN - 1);
                    Chunk* c = find(floor_div(i, kChunkN), floor_div(j, kChunkN));
                    if (c) touch(*c);
                    for (; i <= ce; ++i, ++n) row[i & (N - 1)] = c ? glm::packHalf1x16(c->w[idx(i, j)]) : uint16_t(0);
                }
            }
        };
        const bool whole = !win_ok_ || win_n_ != N || std::abs(wi - win_i_) >= N || std::abs(wj - win_j_) >= N;
        if (whole) put(wi, wj, wi + N - 1, wj + N - 1);
        else {
            if (wi > win_i_) put(win_i_ + N, wj, wi + N - 1, wj + N - 1);         // (the strips that came in)
            if (wi < win_i_) put(wi, wj, win_i_ - 1, wj + N - 1);
            if (wj > win_j_) put(wi, win_j_ + N, wi + N - 1, wj + N - 1);
            if (wj < win_j_) put(wi, wj, wi + N - 1, win_j_ - 1);
            for (const Rect& r : dirty_) put(r.i0, r.j0, r.i1, r.j1);
            if (fade_dirty_)
                for (auto& kv : chunks_) {
                    const int cx = int(int32_t(uint32_t(kv.first >> 32))), cz = int(int32_t(uint32_t(kv.first)));
                    put(cx * kChunkN, cz * kChunkN, cx * kChunkN + kChunkN - 1, cz * kChunkN + kChunkN - 1);
                }
            // (a chunk dropped by trim() inside the window: written as 0 by the strips? no - its texels stay as they were
            //  on the GPU until a stamp or a step rewrites them; trim only drops chunks stamped longest ago, far away)
        }
        dirty_.clear(); fade_dirty_ = false;
        win_ok_ = true; win_n_ = N; win_i_ = wi; win_j_ = wj;
        return n;
    }

    // The window's buffer was made again (empty): the next sync writes it whole.
    void forget_window() { std::lock_guard<std::mutex> lk(mu_); win_ok_ = false; }

    size_t chunks() const { return chunks_.size(); }
    size_t bytes() const { return chunks_.size() * (sizeof(Chunk) + sizeof(float) * kChunkN * kChunkN + 32); }
    uint64_t rev() const { return rev_; }

private:
    struct Chunk { std::vector<float> w; double fold = 0.0; double last = 0.0; };
    std::unordered_map<uint64_t, Chunk> chunks_;
    std::vector<Rect> dirty_;
    std::mutex mu_;
    double fold_ = 0.0, now_ = 0.0;
    bool fade_dirty_ = false, win_ok_ = false;
    int win_n_ = 0, win_i_ = 0, win_j_ = 0;
    uint64_t rev_ = 0;
    struct End { glm::vec2 p, dir; };
    std::vector<End> ends_, ends_next_;               // where last frame's capsules ended, and their way (stamp())

    static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
    static uint64_t key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }
    static size_t idx(int i, int j) { return size_t(i - floor_div(i, kChunkN) * kChunkN) + size_t(kChunkN) * size_t(j - floor_div(j, kChunkN) * kChunkN); }
    Chunk* find(int cx, int cz) { auto it = chunks_.find(key(cx, cz)); return it == chunks_.end() ? nullptr : &it->second; }
    // (the fade is applied to a chunk when it is next used: the steps' sum of -ln f since it was last brought up to date)
    void touch(Chunk& c) {
        if (c.fold == fold_) return;
        const float f = float(std::exp(-(fold_ - c.fold)));
        for (float& v : c.w) v *= f;
        c.fold = fold_;
    }
    float wear_at(int i, int j) {
        Chunk* c = find(floor_div(i, kChunkN), floor_div(j, kChunkN));
        if (!c) return 0.0f;
        touch(*c);
        return c->w[idx(i, j)];
    }
    void stamp_one(const StampIn& s) {
        const float press = s.par.z, cap = std::min(s.par.w > 0.0f ? s.par.w : kWearMax, kWearMax), r = s.par.x;
        if (press <= 0.0f || r <= 0.0f) return;
        const glm::vec2 a(s.seg.x, s.seg.y), b = a - glm::vec2(s.seg.z, s.seg.w), ab = a - b;
        const float L2 = glm::dot(ab, ab);
        if (L2 < 1e-8f) return;                         // (a wheel that stands presses nothing more)
        const glm::vec2 dir = ab / std::sqrt(L2);
        glm::vec2 d0 = dir;                             // the line at the start: the way of the capsule that ended here
        for (const End& e : ends_)
            if (glm::dot(e.p - b, e.p - b) < 1e-6f && glm::dot(e.dir, dir) > 0.5f) { d0 = e.dir; break; }
        ends_next_.push_back({ a, dir });
        const glm::vec2 lo = glm::min(a, b) - r, hi = glm::max(a, b) + r;
        const int i0 = int(std::ceil(lo.x / kFineTexel - 0.5f)), i1 = int(std::floor(hi.x / kFineTexel - 0.5f));
        const int j0 = int(std::ceil(lo.y / kFineTexel - 0.5f)), j1 = int(std::floor(hi.y / kFineTexel - 0.5f));
        if (i1 < i0 || j1 < j0) return;
        bool any = false;
        for (int j = j0; j <= j1; ++j) {
            // [2026-12-06] the row's texels the capsule can reach, not the whole box round it: the part of the line within r of
            // this row, and r either side. The box of a long slanted stamp is its length SQUARED in texels - a frame's move at
            // a few km/s (free flight, when the flier still pressed "footprints") was 10^8 texels: frames of seconds.
            const float pz = (float(j) + 0.5f) * kFineTexel;
            float u0 = 0.0f, u1 = 1.0f;
            if (std::abs(ab.y) > 1e-6f) {
                const float ua = (pz - r - b.y) / ab.y, ub = (pz + r - b.y) / ab.y;
                u0 = std::max(u0, std::min(ua, ub)); u1 = std::min(u1, std::max(ua, ub));
                if (u0 > u1) continue;
            }
            const float xa = b.x + ab.x * u0, xb = b.x + ab.x * u1;
            const int ri0 = std::max(i0, int(std::ceil((std::min(xa, xb) - r) / kFineTexel - 0.5f)) - 1);
            const int ri1 = std::min(i1, int(std::floor((std::max(xa, xb) + r) / kFineTexel - 0.5f)) + 1);
            for (int i = ri0; i <= ri1; ++i) {
                const glm::vec2 p((float(i) + 0.5f) * kFineTexel, (float(j) + 0.5f) * kFineTexel);
                // once a pass: as the wheel's middle goes by - between the line through b (the joint's) and the one through a
                if (glm::dot(p - b, d0) < 0.0f || glm::dot(p - a, dir) >= 0.0f) continue;
                const float u = std::clamp(glm::dot(p - b, ab) / L2, 0.0f, 1.0f);
                const float d = glm::length(p - (b + ab * u));
                if (d >= r) continue;
                const int cx = floor_div(i, kChunkN), cz = floor_div(j, kChunkN);
                Chunk* c = find(cx, cz);
                if (!c) { c = &chunks_[key(cx, cz)]; c->w.assign(size_t(kChunkN) * kChunkN, 0.0f); c->fold = fold_; }
                touch(*c);
                c->last = now_;
                float& w = c->w[idx(i, j)];
                w = wear_add(w, press, cap, cover(d, r));
                any = true;
            }
        }
        if (any) { dirty_.push_back({ i0, j0, i1, j1 }); ++rev_; }
    }
    void drop(uint64_t k) {      // (its texels are written as 0 into the window, if it is in it)
        const int cx = int(int32_t(uint32_t(k >> 32))), cz = int(int32_t(uint32_t(k)));
        dirty_.push_back({ cx * kChunkN, cz * kChunkN, cx * kChunkN + kChunkN - 1, cz * kChunkN + kChunkN - 1 });
        chunks_.erase(k);
        ++rev_;
    }
    void trim() {
        while (chunks_.size() > size_t(kChunkMax)) {
            auto old = chunks_.begin();
            for (auto it = chunks_.begin(); it != chunks_.end(); ++it) if (it->second.last < old->second.last) old = it;
            drop(old->first);
        }
    }

    // The texels round a box, for the berm's sums: the halves the GPU reads, their depths, the blur across (track_stamp.comp
    // stores it as a half) - then relief() is track_rim.comp's sum along and its formula.
    struct Patch {
        int ci0 = 0, pj0 = 0, w = 0, h = 0;      // (the box's columns; its rows widened by kBermR either way)
        std::vector<float> dep, bx;
        float relief(int i, int j) const {
            const float* g = berm_weights();
            float blur = 0.0f;
            for (int v = -kBermR; v <= kBermR; ++v) blur += g[v + kBermR] * bx[size_t(j + v - pj0) * size_t(w) + size_t(i - ci0)];
            const float d = dep[size_t(j - pj0) * size_t(w) + size_t(i - ci0)];
            return half_round(kBermGain * std::max(blur - d, 0.0f));
        }
    };
    bool patch(int i0, int j0, int i1, int j1, Patch& P) {
        const int R = kBermR;
        P.ci0 = i0; P.pj0 = j0 - R; P.w = i1 - i0 + 1; P.h = (j1 - j0 + 1) + 2 * R;
        // (nothing to sum where no chunk is near: most of the land)
        bool any = false;
        for (int cz = floor_div(P.pj0, kChunkN); cz <= floor_div(P.pj0 + P.h, kChunkN) && !any; ++cz)
            for (int cx = floor_div(i0 - R, kChunkN); cx <= floor_div(i1 + R, kChunkN); ++cx)
                if (find(cx, cz)) { any = true; break; }
        if (!any) return false;
        // (depths over the box's columns widened by R, for the blur across)
        const int W2 = P.w + 2 * R;
        std::vector<float> dw(size_t(W2) * size_t(P.h));
        for (int j = 0; j < P.h; ++j)
            for (int i = 0; i < W2; ++i) dw[size_t(j) * W2 + i] = soil_depth(half_round(wear_at(i0 - R + i, P.pj0 + j)));
        const float* g = berm_weights();
        P.dep.assign(size_t(P.w) * P.h, 0.0f); P.bx.assign(size_t(P.w) * P.h, 0.0f);
        for (int j = 0; j < P.h; ++j)
            for (int i = 0; i < P.w; ++i) {
                float s = 0.0f;
                for (int u = -R; u <= R; ++u) s += g[u + R] * dw[size_t(j) * W2 + size_t(i + R + u)];
                P.bx[size_t(j) * P.w + i] = half_round(s);
                P.dep[size_t(j) * P.w + i] = dw[size_t(j) * W2 + size_t(i + R)];
            }
        return true;
    }
};

}  // namespace vibe::soil_tracks
