// The quarry's lorries (npc/quarry.h): their loop, their drives, the queue at the loader.
#include "npc/quarry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace vibe::npc {

namespace {

constexpr float kDt = 0.1f;
constexpr float kRoadEmpty = 14.0f, kRoadFull = 12.0f, kYardV = 4.5f;      // m/s
constexpr float kLatAcc = 2.2f, kBrake = 3.0f, kAccel = 1.0f, kAccelFull = 0.6f;
constexpr float kLoadT = 44.0f;        // at the loading bay: four buckets, the first after 6 s, then every 10 s
constexpr float kWeighT = 8.0f;        // stopped on the weighbridge
constexpr float kTipT = 22.0f;         // the body up (6 s), the load out (8 s), the body down (8 s)
constexpr float kGap = 9.5f;           // middle to middle, the least a lorry keeps behind another (6.4 m long)

float yaw_of(glm::vec2 f) { return std::atan2(f.x, -f.y); }               // (forward (sin yaw, -cos yaw))
glm::vec2 fwd_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }

struct Drive {
    std::vector<glm::vec3> p;
    std::vector<float> s, vlim;
    std::vector<uint8_t> nar;                  // (on a one-lane road: QuarrySite::narrow)
    bool  reverse = false;
    float at = 0.0f;
    bool  narrow_at(float x) const {
        if (nar.empty() || s.empty()) return false;
        const size_t i = std::min(size_t(std::upper_bound(s.begin(), s.end(), x) - s.begin()), nar.size() - 1);
        return nar[i] != 0;
    }
    bool  done() const { return p.size() < 2 || at >= s.back() - 0.05f; }
    float length() const { return s.empty() ? 0.0f : s.back(); }
    glm::vec3 point(float x) const {
        if (p.empty()) return glm::vec3(0.0f);
        if (x <= 0.0f) return p.front();
        if (x >= s.back()) return p.back();
        const size_t i = size_t(std::upper_bound(s.begin(), s.end(), x) - s.begin());
        const float f = (x - s[i - 1]) / std::max(s[i] - s[i - 1], 1e-4f);
        return glm::mix(p[i - 1], p[i], f);
    }
    float limit(float x) const {
        if (vlim.empty() || x >= s.back()) return 0.0f;
        const size_t i = size_t(std::upper_bound(s.begin(), s.end(), x) - s.begin());
        const float f = (x - s[i - 1]) / std::max(s[i] - s[i - 1], 1e-4f);
        return glm::mix(vlim[i - 1], vlim[i], f);
    }
};

// Points no further apart than 2.5 m, the corners rounded, the speed each point allows (the bend's
// radius, the yard, the cap) and a braking curve back from every slower point and from the end
// (npc/medic.cpp make_drive, with a lorry's numbers).
Drive make_drive(const std::vector<glm::vec3>& raw, float cap, const glm::vec4& yard, bool reverse = false) {
    Drive d; d.reverse = reverse;
    if (raw.size() < 2) { d.p = raw; d.s.assign(raw.size(), 0.0f); d.vlim.assign(raw.size(), 0.0f); return d; }
    std::vector<glm::vec3> q;
    q.push_back(raw.front());
    for (size_t i = 1; i < raw.size(); ++i) {
        const glm::vec3 a = raw[i - 1], b = raw[i];
        const float L = glm::length(glm::vec2(b.x - a.x, b.z - a.z));
        if (L < 0.05f) continue;
        const int n = std::max(1, int(std::ceil(L / 2.5f)));
        for (int k = 1; k <= n; ++k) q.push_back(glm::mix(a, b, float(k) / float(n)));
    }
    if (q.size() < 2) q.push_back(raw.back() + glm::vec3(0.01f, 0.0f, 0.0f));
    for (int pass = 0; pass < 3; ++pass) {
        std::vector<glm::vec3> r = q;
        for (size_t i = 1; i + 1 < q.size(); ++i) {
            const int w = int(std::min<size_t>({ size_t(3), i, q.size() - 1 - i }));
            glm::vec3 sum(0.0f);
            for (int k = -w; k <= w; ++k) sum += q[size_t(int(i) + k)];
            r[i] = sum / float(2 * w + 1);
        }
        q.swap(r);
    }
    d.p = q;
    d.s.assign(q.size(), 0.0f);
    for (size_t i = 1; i < q.size(); ++i) d.s[i] = d.s[i - 1] + std::max(glm::distance(q[i], q[i - 1]), 1e-3f);
    d.vlim.assign(q.size(), cap);
    for (size_t i = 0; i < q.size(); ++i) {
        if (i > 0 && i + 1 < q.size()) {
            const size_t a = i >= 2 ? i - 2 : 0, b = std::min(i + 2, q.size() - 1);
            const glm::vec2 A = xz(q[a]), B = xz(q[i]), C = xz(q[b]);
            const float ab = glm::distance(A, B), bc = glm::distance(B, C), ca = glm::distance(C, A);
            const float cross = std::abs((B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x));
            if (cross > 1e-4f) d.vlim[i] = std::min(d.vlim[i], std::sqrt(kLatAcc * (ab * bc * ca / (2.0f * cross))));
        }
        const glm::vec3 P = q[i];
        if (P.x > yard.x - 25.0f && P.x < yard.z + 25.0f && P.z > yard.y - 25.0f && P.z < yard.w + 25.0f) d.vlim[i] = std::min(d.vlim[i], kYardV);
        d.vlim[i] = std::max(d.vlim[i], 1.8f);
    }
    d.vlim.back() = 0.0f;
    for (size_t i = q.size() - 1; i-- > 0;)
        d.vlim[i] = std::min(d.vlim[i], std::sqrt(d.vlim[i + 1] * d.vlim[i + 1] + 2.0f * kBrake * (d.s[i + 1] - d.s[i])));
    return d;
}

struct Lorry {
    Quarry::Phase phase = Quarry::Phase::In;
    glm::vec3 pos{0.0f};
    float     yaw = 0.0f, speed = 0.0f;
    Drive     drv;
    float     t = 0.0f;                          // seconds in this phase (Weigh, Tip: since it stopped)
    float     load = 0.0f, tip = 0.0f;
    int       drop = 0;
    std::vector<Drive> next;                     // (a three-point turn: the drives after this one)
    bool      waiting = false;                   // (pulled over on a one-lane road, letting one go by)
};

struct Rng {
    uint32_t s = 1u;
    float uni() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
};

}  // namespace

struct Quarry::Impl {
    QuarrySite site;
    bool       site_ok = false;
    RoadGraph  roads;
    std::vector<Lorry> fleet;
    float      acc = 0.0f;
    std::vector<Unit> before;                  // (the lorries as they were before the last step: what is drawn is blended from them - units())
    int        tipped = 0;
    // replica
    bool       replica = false;
    std::vector<Unit> snap_a, snap_b;
    float      since = 0.0f, gap = 0.25f;

    std::vector<glm::vec3> by_road(glm::vec3 from, glm::vec3 to) const {
        std::vector<glm::vec3> out;
        if (roads.empty()) return out;
        const int a = roads.nearest(from), b = roads.nearest(to);
        std::vector<int> path;
        if (a < 0 || b < 0 || !roads.route(a, b, path)) return out;
        return roads.lane_points(path);
    }
    // (road points whose first few lie behind where the way already is are left out: no going back and forth)
    static void append_road(std::vector<glm::vec3>& w, const std::vector<glm::vec3>& r) {
        size_t k0 = 0;
        for (size_t i = 0; i + 1 < r.size() && i < 4; ++i)
            if (glm::distance(xz(r[i + 1]), xz(w.back())) < glm::distance(xz(r[i]), xz(w.back()))) k0 = i + 1;
        w.insert(w.end(), r.begin() + long(k0), r.end());
    }
    // The one-lane roads, for asking "is this point on one" quickly: their points by 16 m cells.
    std::unordered_map<int64_t, std::vector<glm::vec2>> narrow_cells;
    std::function<float(float, float)> ground;
    static int64_t cell_of(glm::vec2 p) { return (int64_t(std::floor(p.x / 16.0f)) << 32) ^ int64_t(uint32_t(int32_t(std::floor(p.y / 16.0f)))); }
    void index_narrow() {
        narrow_cells.clear();
        for (const auto& line : site.narrow)
            for (size_t i = 0; i < line.size(); ++i) {
                const glm::vec2 a = xz(line[i]), b = i + 1 < line.size() ? xz(line[i + 1]) : a;
                const int n = std::max(1, int(glm::distance(a, b) / 2.0f));
                for (int k = 0; k < n; ++k) { const glm::vec2 p = glm::mix(a, b, float(k) / float(n)); narrow_cells[cell_of(p)].push_back(p); }
            }
    }
    bool on_narrow(glm::vec2 p) const {
        if (narrow_cells.empty()) return false;
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz) {
                auto it = narrow_cells.find(cell_of(p + glm::vec2(float(dx) * 16.0f, float(dz) * 16.0f)));
                if (it == narrow_cells.end()) continue;
                for (const glm::vec2& q : it->second) if (glm::dot(q - p, q - p) < 4.0f * 4.0f) return true;
            }
        return false;
    }
    Drive drive(const std::vector<glm::vec3>& w, float cap, bool reverse = false) {
        Drive d = make_drive(w, cap, site.yard, reverse);
        d.nar.resize(d.p.size());
        for (size_t i = 0; i < d.p.size(); ++i) d.nar[i] = on_narrow(xz(d.p[i])) ? 1 : 0;
        return d;
    }
    float gnd(glm::vec2 p, float fallback) const { return ground ? ground(p.x, p.y) : fallback; }
    // In: from the polyline `w` (where it is, and maybe its first metres), by road to the gate, then the yard's way.
    void plan_in_from(Lorry& L, std::vector<glm::vec3> w) {
        const std::vector<glm::vec3> r = by_road(w.back(), site.in.front());
        if (!r.empty()) append_road(w, r);
        for (const glm::vec3& p : site.in) w.push_back(p);
        L.drv = drive(w, kRoadEmpty);
        L.next.clear();
    }
    void plan_in(Lorry& L, bool turn_first) {
        std::vector<glm::vec3> w{ L.pos };
        if (turn_first) { const glm::vec2 f = fwd_of(L.yaw); w.push_back(L.pos + glm::vec3(f.x, 0.0f, f.y) * 4.0f); }
        plan_in_from(L, w);
    }
    // A THREE-POINT TURN where it tipped (it stands on the right-hand verge): forward with full left lock
    // through 65 degrees, back with full right lock (the front swings on round to the left) through 75, forward
    // with left lock through the last 40 and straight on - then home by road. Each leg stops at its end.
    void plan_turn_home(Lorry& L) {
        glm::vec2 p = xz(L.pos), h = fwd_of(L.yaw);
        auto left = [](glm::vec2 v) { return glm::vec2(v.y, -v.x); };
        auto leg = [&](float R, float deg, bool back, float straight) {
            std::vector<glm::vec3> pts{ glm::vec3(p.x, gnd(p, L.pos.y), p.y) };
            const float ds = 0.5f;
            float turned = 0.0f, run = 0.0f;
            while (turned < glm::radians(deg) || run < straight) {
                if (turned < glm::radians(deg)) { h = glm::normalize(h + left(h) * (ds / R)); turned += ds / R; }
                else run += ds;
                p += h * (back ? -ds : ds);
                pts.push_back(glm::vec3(p.x, gnd(p, L.pos.y), p.y));
            }
            return pts;
        };
        const std::vector<glm::vec3> a = leg(7.0f, 65.0f, false, 0.0f);
        const std::vector<glm::vec3> b = leg(6.5f, 75.0f, true, 0.0f);
        std::vector<glm::vec3> c = leg(7.0f, 40.0f, false, 6.0f);
        L.drv = drive(a, 2.5f);
        Lorry tmp = L;
        plan_in_from(tmp, c);
        L.next.clear();
        L.next.push_back(drive(b, 1.6f, true));
        L.next.push_back(tmp.drv);
    }
    // Weigh: from the loading bay to the weighbridge.
    void plan_weigh(Lorry& L) {
        std::vector<glm::vec3> w{ L.pos };
        for (const glm::vec3& p : site.out) w.push_back(p);
        L.drv = drive(w, kYardV);
        L.next.clear();
    }
    // Haul: out of the gate, by road to the drop, pulled over on the verge.
    void plan_haul(Lorry& L) {
        std::vector<glm::vec3> w{ L.pos };
        for (const glm::vec3& p : site.exit) w.push_back(p);
        const glm::vec3 to = site.drops.empty() ? site.exit.back() : site.drops[size_t(L.drop) % site.drops.size()];
        const std::vector<glm::vec3> r = by_road(w.back(), to);
        if (!r.empty()) append_road(w, r);
        // (pulled over: on along the way 6 m and 2.4 m to the right - on a one-lane road, whose lane is its shoulder
        //  already, only 0.4 m: its edge has a wall in places)
        const glm::vec3 e = w.back(), e0 = w.size() > 1 ? w[w.size() - 2] : w.back() - glm::vec3(0.0f, 0.0f, 1.0f);
        glm::vec2 f = xz(e) - xz(e0);
        f = glm::length(f) < 1e-3f ? glm::vec2(0.0f, -1.0f) : glm::normalize(f);
        const glm::vec2 rt(-f.y, f.x);
        const float po = on_narrow(xz(e)) ? 0.4f : 2.4f;
        w.push_back(e + glm::vec3(f.x * 6.0f + rt.x * po, 0.0f, f.y * 6.0f + rt.y * po));
        L.drv = drive(w, kRoadFull);
        L.next.clear();
    }
    void set_phase(Lorry& L, Phase p) { L.phase = p; L.t = 0.0f; }

    // The speed the lorry ahead allows: the nearest other lorry in front of it, on its way (within
    // 2.3 m of its line) and going the same way or standing - kept kGap behind.
    float follow_limit(const Lorry& A) const {
        const glm::vec2 f = fwd_of(A.yaw);
        float lim = 1e9f;
        for (const Lorry& B : fleet) {
            if (&B == &A) continue;
            const glm::vec2 rel = xz(B.pos) - xz(A.pos);
            const float ahead = glm::dot(rel, f);
            if (ahead <= 0.0f || ahead > 45.0f) continue;
            const float lat = std::abs(rel.x * f.y - rel.y * f.x);
            if (lat > 2.3f) continue;
            if (glm::dot(fwd_of(B.yaw), f) < 0.2f && std::abs(B.speed) > 0.3f) continue;          // (coming the other way: met below)
            const float room = ahead - kGap;
            lim = std::min(lim, room <= 0.3f ? 0.0f : std::sqrt(2.0f * kBrake * room));
        }
        return lim;
    }
    // MEETING ON A ONE-LANE ROAD: two lorries on one, coming at each other within 90 m. The empty one (or, both
    // alike, the one with the higher number) stops where it is - on its own shoulder - until the other is past;
    // the other goes by at walking pace once they are within 35 m.
    float meet_limit(Lorry& A) const {
        A.waiting = false;
        if (!A.drv.narrow_at(A.drv.at)) return 1e9f;
        const glm::vec2 fa = fwd_of(A.yaw);
        float lim = 1e9f;
        for (const Lorry& B : fleet) {
            if (&B == &A || !B.drv.narrow_at(B.drv.at)) continue;
            const glm::vec2 rel = xz(B.pos) - xz(A.pos);
            const float d = glm::length(rel);
            if (d > 90.0f) continue;
            const glm::vec2 fb = fwd_of(B.yaw);
            if (glm::dot(fa, fb) > -0.3f) continue;                                  // (not head on)
            if (glm::dot(rel, fa) <= 1.0f || glm::dot(-rel, fb) <= 1.0f) continue;  // (past each other already)
            const bool a_yields = A.load < B.load - 0.25f || (std::abs(A.load - B.load) <= 0.25f && &A > &B);
            if (a_yields) { A.waiting = true; return 0.0f; }
            if (d < 35.0f) lim = std::min(lim, 2.5f);
        }
        return lim;
    }
    void drive_step(Lorry& L) {
        Drive& D = L.drv;
        if (D.p.size() < 2) { L.speed = 0.0f; return; }
        const float vmax = std::min({ D.limit(D.at + std::abs(L.speed) * 0.5f), D.reverse ? 1e9f : follow_limit(L), meet_limit(L) });
        float v = std::abs(L.speed);
        const float acc = L.load > 0.5f ? kAccelFull : kAccel;
        v = v < vmax ? std::min(vmax, v + acc * kDt) : std::max(vmax, v - kBrake * 1.5f * kDt);
        if (D.length() - D.at < 0.6f && vmax > 0.0f) v = std::max(std::min(v, 1.0f), 0.25f);
        D.at = std::min(D.at + v * kDt, D.length());
        L.pos = D.point(D.at);
        const glm::vec3 a = D.point(D.at - 2.0f), b = D.point(D.at + 2.0f);
        glm::vec2 f = xz(b) - xz(a);
        if (glm::length(f) > 1e-3f) {
            const float want = yaw_of(glm::normalize(D.reverse ? -f : f));
            const float dy = std::remainder(want - L.yaw, 6.2831853f);
            L.yaw = std::remainder(L.yaw + dy * std::min(1.0f, kDt * 5.0f), 6.2831853f);
        }
        L.speed = D.done() ? 0.0f : (D.reverse ? -v : v);
    }
    void step(Lorry& L) {
        L.t += kDt;
        switch (L.phase) {
        case Phase::In:
            drive_step(L);
            if (L.drv.done()) {
                if (!L.next.empty()) { if (L.t > 1.0f) { L.drv = L.next.front(); L.next.erase(L.next.begin()); L.t = 0.0f; } }      // (a second's pause at each leg's end)
                else set_phase(L, Phase::Load);
            } else L.t = 0.0f;
            break;
        case Phase::Load: {
            L.speed = 0.0f;
            // four buckets: each pours over 2 s, the first at 6 s, then every 10 s
            float ld = 0.0f;
            for (int k = 0; k < 4; ++k) ld += 0.25f * std::clamp((L.t - 6.0f - 10.0f * float(k)) / 2.0f, 0.0f, 1.0f);
            L.load = std::max(L.load, ld);
            if (L.t >= kLoadT) { L.load = 1.0f; plan_weigh(L); set_phase(L, Phase::Weigh); }
            break; }
        case Phase::Weigh:
            if (!L.drv.done()) { drive_step(L); L.t = 0.0f; break; }
            L.speed = 0.0f;
            if (L.t >= kWeighT) { plan_haul(L); set_phase(L, Phase::Haul); }
            break;
        case Phase::Haul:
            drive_step(L);
            if (L.drv.done()) set_phase(L, Phase::Tip);
            break;
        case Phase::Tip:
            L.speed = 0.0f;
            L.tip = L.t < 6.0f ? L.t / 6.0f : L.t < 14.0f ? 1.0f : std::max(0.0f, 1.0f - (L.t - 14.0f) / 8.0f);
            if (L.t > 6.0f) L.load = std::max(0.0f, 1.0f - (L.t - 6.0f) / 8.0f);
            if (L.t >= kTipT) {
                L.tip = 0.0f; L.load = 0.0f; ++tipped;
                L.drop = (L.drop + 1) % int(std::max<size_t>(site.drops.size(), 1));
                plan_turn_home(L); set_phase(L, Phase::In);
            }
            break;
        default: break;
        }
    }
    Unit unit_of(const Lorry& L) const {
        Unit u; u.phase = L.phase; u.pos = L.pos; u.yaw = L.yaw; u.speed = L.speed; u.load = L.load; u.tip = L.tip; u.drop = uint8_t(L.drop);
        return u;
    }
};

// ==================================================================== the wire
// 'Q', 1, n; a lorry: phase u8, pos 3 f32, yaw u16, speed i8 (x 0.5 m/s), load u8, tip u8, drop u8.
namespace {
template <class T> void put(std::vector<uint8_t>& o, T v) { const size_t at = o.size(); o.resize(at + sizeof(T)); std::memcpy(o.data() + at, &v, sizeof(T)); }
template <class T> bool get(const uint8_t*& p, const uint8_t* e, T& v) { if (size_t(e - p) < sizeof(T)) return false; std::memcpy(&v, p, sizeof(T)); p += sizeof(T); return true; }
uint16_t pack_yaw(float y) { return uint16_t(int(std::lround(std::remainder(y, 6.2831853f) / 6.2831853f * 65536.0f)) & 0xFFFF); }
float unpack_yaw(uint16_t y) { return float(int16_t(y)) / 65536.0f * 6.2831853f; }
bool finite3(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::abs(v.x) < 1e6f && std::abs(v.z) < 1e6f; }
}

void Quarry::serialize(std::vector<uint8_t>& out) const {
    out.clear();
    if (d_->replica) return;
    put<uint8_t>(out, 'Q'); put<uint8_t>(out, 1); put<uint8_t>(out, uint8_t(d_->fleet.size()));
    for (const Lorry& L : d_->fleet) {
        put<uint8_t>(out, uint8_t(L.phase));
        put<float>(out, L.pos.x); put<float>(out, L.pos.y); put<float>(out, L.pos.z);
        put<uint16_t>(out, pack_yaw(L.yaw));
        put<int8_t>(out, int8_t(std::clamp(int(std::lround(L.speed * 2.0f)), -127, 127)));
        put<uint8_t>(out, uint8_t(std::lround(std::clamp(L.load, 0.0f, 1.0f) * 255.0f)));
        put<uint8_t>(out, uint8_t(std::lround(std::clamp(L.tip, 0.0f, 1.0f) * 255.0f)));
        put<uint8_t>(out, uint8_t(L.drop));
    }
}

bool Quarry::apply(const uint8_t* data, size_t size) {
    const uint8_t* p = data; const uint8_t* e = data + size;
    uint8_t m = 0, ver = 0, n = 0;
    if (!get(p, e, m) || !get(p, e, ver) || !get(p, e, n) || m != 'Q' || ver != 1 || n > 64) return false;
    std::vector<Unit> us(n);
    for (Unit& u : us) {
        uint8_t ph = 0, ld = 0, tp = 0, dr = 0; uint16_t yw = 0; int8_t sp = 0;
        if (!get(p, e, ph) || !get(p, e, u.pos.x) || !get(p, e, u.pos.y) || !get(p, e, u.pos.z) || !get(p, e, yw) || !get(p, e, sp) || !get(p, e, ld) || !get(p, e, tp) || !get(p, e, dr)) return false;
        if (ph >= uint8_t(Phase::kCount) || !finite3(u.pos)) return false;
        u.phase = Phase(ph); u.yaw = unpack_yaw(yw); u.speed = float(sp) * 0.5f; u.load = float(ld) / 255.0f; u.tip = float(tp) / 255.0f; u.drop = dr;
    }
    d_->replica = true;
    d_->snap_a = d_->snap_b.empty() ? us : d_->snap_b;
    d_->snap_b = std::move(us);
    d_->gap = std::clamp(d_->since, 0.05f, 1.0f);
    d_->since = 0.0f;
    return true;
}

// ==================================================================== the public face
Quarry::Quarry() : d_(new Impl()) {}
Quarry::~Quarry() { delete d_; }

bool Quarry::set_site(const QuarrySite& s) {
    d_->site = s;
    d_->site_ok = s.in.size() >= 2 && s.out.size() >= 1 && s.exit.size() >= 1 && !s.drops.empty();
    d_->index_narrow();
    return d_->site_ok;
}
void Quarry::set_roads(const std::vector<RoadGraph::LineIn>& lines) { d_->roads.build(lines); }
void Quarry::set_ground(std::function<float(float, float)> h) { d_->ground = std::move(h); }
void Quarry::test_near_drop(int k, float metres) {
    if (k < 0 || size_t(k) >= d_->fleet.size()) return;
    Lorry& L = d_->fleet[size_t(k)];
    if (L.phase != Phase::Haul) { L.load = 1.0f; L.pos = d_->site.out.back(); d_->plan_haul(L); L.phase = Phase::Haul; }
    L.drv.at = std::max(0.0f, L.drv.length() - metres);
    L.pos = L.drv.point(L.drv.at);
    const glm::vec3 a = L.drv.point(L.drv.at - 2.0f), b = L.drv.point(L.drv.at + 2.0f);
    L.yaw = yaw_of(glm::normalize(xz(b) - xz(a) + glm::vec2(1e-6f, 0.0f)));
}

void Quarry::populate(uint32_t seed, int n) {
    Impl& w = *d_;
    w.fleet.clear();
    w.replica = false;
    if (!w.site_ok) return;
    n = std::clamp(n, 0, kFleet);
    Rng r; r.s = seed ? seed : 1u;
    for (int k = 0; k < n; ++k) {
        Lorry L;
        L.drop = k % int(w.site.drops.size());
        if (k == 0) {                                        // loading
            L.pos = w.site.in.back(); L.phase = Phase::Load; L.t = 14.0f;
            const glm::vec3 a = w.site.in[w.site.in.size() - 2];
            L.yaw = yaw_of(glm::normalize(xz(L.pos) - xz(a)));
        } else if (k <= 2) {                                 // queued behind it
            L.pos = w.site.in.front(); L.phase = Phase::In;
            w.plan_in(L, false);
            L.drv.at = std::max(0.0f, L.drv.length() - kGap * float(k) - 0.5f);
            L.pos = L.drv.point(L.drv.at);
            const glm::vec3 a = L.drv.point(L.drv.at - 2.0f), b = L.drv.point(L.drv.at + 2.0f);
            L.yaw = yaw_of(glm::normalize(xz(b) - xz(a) + glm::vec2(1e-6f, 0.0f)));
        } else if (k == 3) {                                 // on the weighbridge
            L.pos = w.site.in.back(); L.load = 1.0f;
            w.plan_weigh(L);
            L.drv.at = L.drv.length();
            L.pos = L.drv.point(L.drv.at); L.phase = Phase::Weigh; L.t = 3.0f;
            const glm::vec3 a = L.drv.point(L.drv.at - 3.0f);
            L.yaw = yaw_of(glm::normalize(xz(L.pos) - xz(a) + glm::vec2(1e-6f, 0.0f)));
        } else if (k % 2 == 0) {                             // out on the road, loaded
            L.pos = w.site.out.back(); L.load = 1.0f;
            w.plan_haul(L);
            L.drv.at = L.drv.length() * (0.08f + 0.84f * r.uni());
            L.pos = L.drv.point(L.drv.at); L.phase = Phase::Haul;
        } else {                                             // coming back empty
            L.pos = w.site.drops[size_t(L.drop) % w.site.drops.size()];
            w.plan_in(L, false);
            L.drv.at = L.drv.length() * (0.05f + 0.80f * r.uni());
            L.pos = L.drv.point(L.drv.at); L.phase = Phase::In;
        }
        if (L.phase == Phase::Haul || (L.phase == Phase::In && k > 2)) {
            const glm::vec3 a = L.drv.point(L.drv.at - 2.0f), b = L.drv.point(L.drv.at + 2.0f);
            L.yaw = yaw_of(glm::normalize(xz(b) - xz(a) + glm::vec2(1e-6f, 0.0f)));
            L.speed = 8.0f;
        }
        w.fleet.push_back(L);
    }
}

void Quarry::update(float dt) {
    if (d_->replica) { d_->since += dt; return; }
    d_->acc += dt;
    int steps = 0;
    while (d_->acc >= kDt && steps < 50) {
        d_->acc -= kDt; ++steps;
        d_->before.clear();
        for (const Lorry& L : d_->fleet) d_->before.push_back(d_->unit_of(L));
        for (Lorry& L : d_->fleet) d_->step(L);
    }
    if (steps >= 50) d_->acc = 0.0f;
}

// From a (earlier) toward u (later) by t: where it is drawn between two states.
static void quarry_blend(const Quarry::Unit& a, Quarry::Unit& u, float t) {
    if (glm::distance(a.pos, u.pos) < 30.0f) { u.pos = glm::mix(a.pos, u.pos, t); u.yaw = a.yaw + std::remainder(u.yaw - a.yaw, 6.2831853f) * t; u.speed = a.speed + (u.speed - a.speed) * t; }
    u.load = glm::mix(a.load, u.load, t); u.tip = glm::mix(a.tip, u.tip, t);
}

// What is drawn (2026-12-01, "the lorries move in steps while the game runs smoothly"): the lorries step
// ten times a second; between two steps every frame is blended from the state before the last step to
// the last one by how far the next step has come (a tenth of a second behind, never ahead) - the way
// npc::World::views does. A replica blends between the host's last two states the same way.
void Quarry::units(std::vector<Unit>& out) const {
    out.clear();
    if (!d_->replica) {
        const float t = std::clamp(d_->acc / kDt, 0.0f, 1.0f);
        const bool blend = d_->before.size() == d_->fleet.size();
        for (size_t i = 0; i < d_->fleet.size(); ++i) {
            Unit u = d_->unit_of(d_->fleet[i]);
            if (blend) quarry_blend(d_->before[i], u, t);
            out.push_back(u);
        }
        return;
    }
    const float t = std::clamp(d_->since / std::max(d_->gap, 0.05f), 0.0f, 1.0f);
    for (size_t i = 0; i < d_->snap_b.size(); ++i) {
        Unit u = d_->snap_b[i];
        if (i < d_->snap_a.size()) quarry_blend(d_->snap_a[i], u, t);
        out.push_back(u);
    }
}

bool Quarry::replica() const { return d_->replica; }
const RoadGraph& Quarry::roads() const { return d_->roads; }
int Quarry::loads_out() const { return d_->tipped; }
float Quarry::drive_left(int k) const {
    if (k < 0 || size_t(k) >= d_->fleet.size()) return 0.0f;
    const Drive& D = d_->fleet[size_t(k)].drv;
    return D.length() - D.at;
}

std::string Quarry::describe() const {
    std::string s;
    char b[256];
    for (size_t k = 0; k < d_->fleet.size(); ++k) {
        const Lorry& L = d_->fleet[k];
        std::snprintf(b, sizeof(b), "lorry %zu: %s, at (%.1f, %.1f, %.1f) yaw %.2f, %.1f m/s, load %.2f, tip %.2f, %.0f of %.0f m of its drive left, drop %d\n", k, quarry_phase_name(L.phase),
                      L.pos.x, L.pos.y, L.pos.z, L.yaw, L.speed, L.load, L.tip, L.drv.length() - L.drv.at, L.drv.length(), L.drop, L.waiting ? ", WAITING for one to pass" : "", L.drv.reverse ? ", backing" : "");
        s += b;
    }
    return s;
}

const char* quarry_phase_name(Quarry::Phase p) {
    static const char* k[] = { "in to the quarry", "loading", "to / on the weighbridge", "out with a load", "tipping" };
    const int i = int(p);
    return i >= 0 && i < int(sizeof(k) / sizeof(k[0])) ? k[i] : "?";
}

}  // namespace vibe::npc
