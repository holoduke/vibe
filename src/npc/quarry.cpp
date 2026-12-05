// The quarry's lorries (npc/quarry.h): their loop, their drives, the queue at the loader.
#include "npc/quarry.h"
#include "npc/vehicle_space.h"
#include "npc/hazard.h"
#include "npc/lane_shift.h"
#include "npc/manoeuvre.h"

#include <algorithm>
#include <chrono>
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
            const int w = int(std::min<size_t>({ size_t(1), i, q.size() - 1 - i }));      // (2026-12-01: was 3 - see npc/medic.cpp make_drive)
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
    // ROUND A HOLE (drive_step): where its middle goes beside its way, until where along the drive, and when it looks next
    float     pass_lat = 0.0f, pass_until = -1.0f, pass_look = 0.0f;
    std::vector<Drive> next;                     // (a three-point turn: the drives after this one)
    bool      waiting = false;                   // (pulled over on a one-lane road, letting one go by)
    bool      stranded = false;                  // (2026-12-01: no legal way to where it goes - it drove to the nearest road point it could reach and waits there; out of sight it is put back in the yard)
    float     taken = 0.0f;                      // taken by a player (Quarry::take): out of the fleet this long yet
    float     lat = 0.0f, lat_to = 0.0f;         // metres right of its way: making way for a siren (drive_step)
    float     lat_slope = 0.0f;                  // d lat / d s: it moves over by steering (npc/lane_shift.h), the tangent of its angle to its way
    float     back_m = 0.0f;                     // metres it still backs, straightening, to get room to pull out round a hole (drive_step)
    glm::vec2 axle{0.0f}; bool axle_ok = false;  // its rear axle on the ground plan: dragged after its middle - its heading follows (npc/lane_shift.h drag_rear)
    float     held = 0.0f;                       // seconds it has stood where it would drive
    // (round 5) PEOPLE FIRST while it drives (npc/manoeuvre.h people_cap); A LANE CLOSED FURTHER ON ITS DRIVE
    // (VehicleSpace::closures - what the commuters and the traffic found closed): it stops in good time and turns
    float     ppl_held = 0.0f, ppl_look = 0.0f, ppl_cap = 1e9f, cl_look = 0.0f; bool cl_ahead = false, turn_now = false;
    float     hole_t = 0.0f;                     // seconds it has stood at a hole with no way round (step: it turns away)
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
    int        turned_early = 0;             // ... those that turned before a lane the others found closed (drive_step)
    int        backed_out = 0;               // ... of them, those that first backed off a one-lane road to turn (step)
    int        turned_away = 0;              // lorries that turned round at a hole with no way round (step)
    std::string slow_log;                      // (2026-12-05: lorry steps over 2 ms - Quarry::take_log)
    static constexpr float kHoleWait = 30.0f;
    VehicleSpace* space = nullptr;             // (npc/vehicle_space.h: every vehicle's outline; null: none)
    bool       settled = false;                // (the first step in a space: lorries populate put on top of something are put on)
    // replica
    bool       replica = false;
    std::vector<Unit> snap_a, snap_b;
    float      since = 0.0f, gap = 0.25f;

    // (`partial`: no legal way to the goal - the way ends at the reachable road point nearest it: npc/medic.cpp by_road)
    std::vector<glm::vec3> by_road(glm::vec3 from, glm::vec3 to, bool* partial = nullptr) const {
        std::vector<glm::vec3> out;
        if (partial) *partial = false;
        if (roads.empty()) return out;
        const int a = roads.nearest(from), b = roads.nearest(to);
        std::vector<int> path;
        bool part = false;
        if (a < 0 || b < 0 || !roads.route_toward(a, b, path, part)) return out;
        if (partial) *partial = part;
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
        bool partial = false;
        const std::vector<glm::vec3> r = by_road(w.back(), site.in.front(), &partial);
        if (!r.empty()) append_road(w, r);
        L.stranded = partial;
        if (!partial) for (const glm::vec3& p : site.in) w.push_back(p);       // (stranded: it stops where the road it can reach ends)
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
        std::vector<glm::vec3> a, b, c;
        turn_legs(L, a, b, c);
        L.drv = drive(a, 2.5f);
        Lorry tmp = L;
        plan_in_from(tmp, c);
        L.next.clear();
        L.stranded = tmp.stranded;
        L.next.push_back(drive(b, 1.6f, true));
        L.next.push_back(tmp.drv);
    }
    // The same turn, then by road to its drop (an EMPTY lorry turned away from a closed road on its way in: step).
    void plan_turn_haul(Lorry& L) {
        std::vector<glm::vec3> a, b, c;
        turn_legs(L, a, b, c);
        L.drv = drive(a, 2.5f);
        Lorry tmp = L;
        plan_haul_from(tmp, c);
        L.next.clear();
        L.stranded = tmp.stranded;
        L.next.push_back(drive(b, 1.6f, true));
        L.next.push_back(tmp.drv);
    }
    void turn_legs(const Lorry& L, std::vector<glm::vec3>& a, std::vector<glm::vec3>& b, std::vector<glm::vec3>& c) const {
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
        a = leg(7.0f, 65.0f, false, 0.0f);
        b = leg(6.5f, 75.0f, true, 0.0f);
        c = leg(7.0f, 40.0f, false, 6.0f);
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
        plan_haul_from(L, w);
    }
    void plan_haul_from(Lorry& L, std::vector<glm::vec3> w) {
        const glm::vec3 to = site.drops.empty() ? site.exit.back() : site.drops[size_t(L.drop) % site.drops.size()];
        bool partial = false;
        const std::vector<glm::vec3> r = by_road(w.back(), to, &partial);
        if (!r.empty()) append_road(w, r);
        L.stranded = partial;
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
    // At the end of a way that could not reach its goal: it stands; once nobody sees it, it is out of the fleet a moment and
    // comes back at the yard's way in (the `taken` path: never on top of anything), empty.
    void strand_wait(Lorry& L) {
        L.speed = 0.0f;
        if (space && space->seen(L.pos, 350.0f)) return;
        L.stranded = false; L.load = 0.0f; L.tip = 0.0f; L.next.clear(); L.taken = 1.0f;
    }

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
    // AMONG THE OTHERS (2026-12-01, "no ghosting. Never."; npc/vehicle_space.h, when a space is given): a lorry
    // follows whatever is on its way ahead - the traffic, the commuters, the ambulances, the players' cars and
    // the other lorries - never closer than it can stop; makes way for a siren (to the right-hand shoulder and
    // slowly, stopped when it is close, then on again; not on a one-lane road or in the yard: there it only
    // stops); is never moved into anything (the guard); and, stood for a minute where nobody can see it, is put
    // on along its way where there is room (never in view).
    static constexpr float kHalfL = 3.20f, kHalfW = 1.02f;      // (car_kinds.h kTipper)
    // HOW IT MOVES OVER (2026-12-04, npc/lane_shift.h): by steering - a tipper's wheelbase (assets/tipper/car.json) and
    // the lock a lorry has; it stops kHoleShort before a hole, which is the room that takes for its widest way round.
    static constexpr float kWheelbase = 3.6f, kMaxSteer = 0.50f, kHoleShort = 13.0f;
    uint32_t key_of(const Lorry& L) const { return vs_key(VSys::Quarry, uint32_t(&L - fleet.data())); }
    VBox box_of(const Lorry& L) const { return vs_box(key_of(L), L.pos, L.yaw, kHalfL, kHalfW, L.speed); }
    void publish(const Lorry& L) {
        if (!space) return;
        if (L.taken > 0.0f || L.pos.y < -1000.0f) space->drop(key_of(L));
        else space->put(box_of(L));
    }
    bool in_yard(glm::vec3 P) const { return P.x > site.yard.x - 25.0f && P.x < site.yard.z + 25.0f && P.z > site.yard.y - 25.0f && P.z < site.yard.w + 25.0f; }
    static bool way_at(const Drive& D, float x, float lat, glm::vec2& c, float& yaw) {
        if (x > D.length() + 0.5f) return false;
        const glm::vec3 a = D.point(x - 2.0f), b = D.point(x + 2.0f);
        glm::vec2 f = xz(b) - xz(a);
        f = glm::length(f) > 1e-3f ? glm::normalize(f) : glm::vec2(0.0f, -1.0f);
        c = xz(D.point(x)) + glm::vec2(-f.y, f.x) * lat;
        yaw = D.reverse ? yaw_of(-f) : yaw_of(f);
        return true;
    }
    void drive_step(Lorry& L) {
        Drive& D = L.drv;
        if (D.p.size() < 2) { L.speed = 0.0f; return; }
        float vmax = std::min({ D.limit(D.at + std::abs(L.speed) * 0.5f), D.reverse ? 1e9f : follow_limit(L), meet_limit(L) });
        const float v0 = std::abs(L.speed);
        bool follows = false;
        if (space && !D.reverse) {
            vmax = std::min(vmax, people_step(L.ppl_look, L.ppl_cap, L.ppl_held, *space, box_of(L), fwd_of(L.yaw), v0, kDt));
            if ((L.cl_look -= kDt) <= 0.0f) {
                L.cl_look = 0.5f; L.cl_ahead = false;
                if (!space->closures().empty() && L.next.empty() && (L.phase == Phase::In || L.phase == Phase::Haul) && !in_yard(L.pos))
                    for (float x = D.at + 50.0f; x < std::min(D.at + 300.0f, D.length() - 2.0f); x += 4.0f) {
                        const glm::vec3 p = D.point(x), q = D.point(x + 2.0f);
                        const glm::vec2 d = xz(q) - xz(p);
                        if (glm::dot(d, d) > 1e-4f && space->closed_at(xz(p), glm::normalize(d))) { L.cl_ahead = true; break; }
                    }
            }
            if (L.cl_ahead) { vmax = 0.0f; L.turn_now = v0 < 0.3f; }
        }
        if (space) {
            const VBox me = box_of(L);
            auto skip_now = [&](const VBox& o) { return vs_gap(me, o) < 0.0f; };
            const float range = std::min(14.0f + v0 * 2.0f + v0 * v0 / (2.0f * kBrake), 120.0f);
            // ROUND A HOLE (2026-12-03, npc/hazard.h; the owner: "when the hole is really big let cars drive around it, even
            // through grass"). A bomb's crater in the road is in the space as something that stands for good (VSys::Hazard).
            // A lorry stops 10 m short of it - room to pull out - and looks twice a second whether a strip beside it is free
            // of everything (pass_round: the side that takes it least far over, as far as kOffRoad from its line, off the
            // asphalt if it must); then it moves over and crawls round, and comes back to its line beyond. Not on a
            // one-lane road or in the yard. The guard stays what it is: it is never moved into the hole or into anybody.
            const bool passing = !D.reverse && L.pass_until > D.at;
            if (!passing) L.pass_until = -1.0f;
            // (THE PASSAGE, 2026-12-04: a lorry on its way round holds its place in it as every vehicle does - TcPassages)
            //  ... and UNTIL IT IS BACK IN ITS LANE (traced with VIBE_TRACE_CAR: past the hole's end the lorry was "not passing"
            //  any more while its body was still 20 m of steering away from its own lane; its place in the passage ran out,
            //  the other side was let in and met it nose to nose in the strip - the plug of 37 cars)
            if ((passing || std::abs(L.lat) > 1.2f) && space->passages()) space->passages()->hold(key_of(L));
            auto skip_pass = [&](const VBox& o) { return vs_gap(me, o) < 0.0f || (passing && vs_sys(o.key) == VSys::Hazard); };
            const VehicleSpace::Hit h = space->sweep(me, [&](float d, glm::vec2& c, float& y) {
                                                         const float lat = passing ? L.lat + (L.pass_lat - L.lat) * std::clamp(d / kHoleShort, 0.0f, 1.0f)
                                                                         // (2026-12-04, traced: past the hole it looked ahead along the lane it was STILL IN - the other
                                                                         //  direction's, where that side's queue waits - and stopped behind the queue's head, nose to nose,
                                                                         //  holding the passage for good. It looks along the way it will drive: back to its own line.)
                                                                         : std::abs(L.lat) > 1.2f ? L.lat * (1.0f - std::clamp(d / kHoleShort, 0.0f, 1.0f)) : L.lat;
                                                         return way_at(D, D.at + d, lat, c, y); },
                                                     range, 1.0f, 0.0f, skip_pass, 0.5f);
            const bool hole = h.hit && vs_sys(h.key) == VSys::Hazard;
            // (stood at a hole and no way round begun: the time toward turning away - step)
            L.hole_t = hole && !passing && h.d < 45.0f ? (v0 < 0.3f ? L.hole_t + kDt : L.hole_t) : 0.0f;
            if (h.hit) { const float vf = follow_speed(h.d - (hole ? kHoleShort : 0.0f), h.v_along, 1.4f, kBrake, 1.5f); if (vf < vmax) { vmax = vf; follows = true; } }
            if (passing) vmax = std::min(vmax, std::abs(L.lat - L.pass_lat) > 0.5f ? 1.5f : kHoleSpeed);
            if (hole && !passing && !D.reverse && h.d < 45.0f && !D.narrow_at(D.at) && !in_yard(L.pos) && (L.pass_look -= kDt) <= 0.0f) {
                L.pass_look = 0.5f;
                if (const VBox* hb = space->get(h.key)) {
                    float best = 1e9f, bx = D.at;      // (where along the drive the hole lies)
                    for (float x = D.at; x < std::min(D.at + 90.0f, D.length()); x += 1.0f) {
                        const float d2 = glm::distance(xz(D.point(x)), hb->c);
                        if (d2 < best) { best = d2; bx = x; }
                    }
                    glm::vec2 c0, c1; float y0 = 0.0f;
                    if (way_at(D, bx, 0.0f, c0, y0) && way_at(D, bx, 1.0f, c1, y0)) {
                        const float lat_o = glm::dot(hb->c - c0, c1 - c0), hw_o = std::max(hb->hl, hb->hw);
                        const float end = bx + hw_o + kHalfL + 2.0f;
                        const PassRound pr = pass_round(0.0f, kHalfW, lat_o, hw_o, 3.6f, kOffRoad - 1.9f, kHoleClear, [&](float off) {
                            for (float x = std::max(bx - hw_o - kHalfL, D.at + 2.0f * kHalfL + 1.0f); x <= end + 26.0f; x += 3.0f) {      // (+26 m, 2026-12-04: the strip must be free as far as the lorry needs to steer BACK to its lane - with the other side's head waiting nearer than that it stood nose to nose with it, holding the passage: it "fits" only with that room)
                                glm::vec2 q; float y = 0.0f;
                                if (!way_at(D, x, off, q, y) || D.narrow_at(x)) return false;
                                if (!space->free(vs_box(key_of(L), glm::vec3(q.x, L.pos.y, q.y), y, kHalfL, kHalfW), 0.3f)) return false;
                            }
                            return true;
                        }, true);
                        // (THE PASSAGE, 2026-12-04 - "lorries cannot use the contraflow: let them when they fit". A lorry set out
                        //  round a hole whenever its strip was free, into the cars that came round it the other way in THEIR
                        //  turn; or it stood at the head of its queue, never asked, and its side was passed over. It asks as
                        //  every vehicle does - so the other side knows it waits - and goes in its side's turn when it fits;
                        //  it does not fit: it gives the turn up at once, and turns away after its wait as before.)
                        TcPassages* ps = space->passages();
                        const glm::vec2 fw = fwd_of(L.yaw);
                        const bool let = !ps || ps->ask(hb->c, fw, key_of(L), tc_both(lat_o + 1.9f, hw_o));
                        if (let && pr.ok && std::abs(pr.lat) > 0.05f) { L.pass_lat = pr.lat; L.pass_until = end; if (ps) ps->hold(key_of(L)); }
                        else if (let && ps && !pr.ok) ps->yield(key_of(L));
                    }
                }
            }
            // (a siren behind on its way, or coming toward it: to the shoulder, slowly; stopped when it is close)
            //  (not stopped while still in its way, nor for a siren that itself stands: npc/commute.cpp A SIREN)
            bool behind = false; float ss = 0.0f;
            const float sd = D.reverse ? -1.0f : space->siren_for(me, 120.0f, 6.0f, &behind, &ss);
            const bool narrow = D.narrow_at(D.at) || in_yard(L.pos);
            L.lat_to = sd > 0.0f && !narrow ? 1.1f : 0.0f;
            const bool stop = ss > 1.0f && !space->in_way(key_of(L)) && (narrow || std::abs(L.lat - L.lat_to) < 0.15f);
            if (sd > 0.0f) vmax = std::min(vmax, sd < 45.0f && stop ? 0.0f : 4.0f);
            if (L.pass_until > D.at) L.lat_to = L.pass_lat;      // (round a hole)
        } else L.lat_to = 0.0f;
        const float at0 = D.at, lat0 = L.lat, yaw0 = L.yaw;
        const glm::vec3 pos0 = L.pos;
        float v = v0;
        const float acc = L.load > 0.5f ? kAccelFull : kAccel;
        v = v < vmax ? std::min(vmax, v + acc * kDt) : std::max(vmax, v - kBrake * (follows ? 2.0f : 1.5f) * kDt);
        if (D.length() - D.at < 0.6f && vmax > 0.0f) v = std::max(std::min(v, 1.0f), 0.25f);
        // IT MOVES OVER BY STEERING (2026-12-04, npc/lane_shift.h - the why): `lat` changes with the way driven, the
        // body faces the way it really moves, the arc no tighter than a tipper steers; standing, it stays where it is.
        // Before: `lat` went over at up to 1.2 m/s whatever the lorry's speed (at a crawl round a hole: more across
        // than along) with the body facing along the road - "dump trucks are sliding sideways".
        const bool round_hole = space && L.pass_until > at0;
        const float curv = shift_curvature(kWheelbase, kMaxSteer);
        LaneShift sh{ L.lat, L.lat_slope };
        const float slope0 = L.lat_slope;
        const bool backing = L.back_m > 0.0f && !D.reverse;
        if (backing) {
            // (no room left to pull out - the guard, below: back a few metres along its own length, straightening)
            const float ds = std::min({ 0.8f * kDt, L.back_m, D.at });
            D.at -= ds; L.back_m = ds > 1e-4f ? L.back_m - ds : 0.0f;
            sh.lat -= sh.slope * ds;
            sh.slope -= std::clamp(sh.slope, -curv * ds, curv * ds);
            v = L.back_m > 0.0f ? ds / kDt : 0.0f;
        } else {
            D.at = std::min(D.at + v * kDt, D.length());
            lane_shift_step(sh, L.lat_to, D.at - at0, curv);
        }
        L.lat = sh.lat; L.lat_slope = sh.slope;
        glm::vec2 c; float want = L.yaw;
        way_at(D, D.at, L.lat, c, want);
        want += std::atan(L.lat_slope);              // (the way it moves: along its way and across it)
        const glm::vec2 axle0 = L.axle; const bool axle_ok0 = L.axle_ok;
        {
            // ITS HEADING FOLLOWS (drag_rear): driving forward the rear axle is pulled after the middle and the body points
            // along the two - no speed across it. Backing (a drive in reverse, the few metres above) the heading is the
            // way's own, eased: short and slow.
            const bool jumped = glm::distance(xz(L.pos), c) > 3.0f;
            L.pos = glm::vec3(c.x, D.point(D.at).y, c.y);
            if (D.reverse || backing) {
                const float dy = std::remainder(want - L.yaw, 6.2831853f);
                L.yaw = std::remainder(L.yaw + dy * std::min(1.0f, kDt * 8.0f), 6.2831853f);
                L.axle_ok = false;
            } else {
                if (jumped || !L.axle_ok) L.yaw = jumped ? want : L.yaw;
                L.yaw = drag_rear(c, L.axle, kWheelbase * 0.5f, L.yaw, jumped || !L.axle_ok);
                L.axle_ok = true;
            }
        }
        L.speed = D.done() ? 0.0f : ((D.reverse != backing) ? -v : v);
        if (space) {
            const VBox to = box_of(L);
            const bool ok = space->may_move(to);
            space->note_blocked(key_of(L), !ok, kDt);
            if (!ok) {
                D.at = at0; L.pos = pos0; L.yaw = yaw0; L.lat = lat0; L.lat_slope = slope0; L.speed = 0.0f; L.axle = axle0; L.axle_ok = axle_ok0;
                // (round a hole, its nose at the hole's edge and not over yet: it backs five metres and pulls out again -
                //  until 2026-12-04 it went sideways alone, standing. Stopped while backing: it waits where it is.)
                if (backing) L.back_m = 0.0f;
                else if (round_hole && std::abs(L.lat_to - lat0) > 0.3f) L.back_m = 5.0f;
            }
            publish(L);
            L.held = std::abs(L.speed) < 0.2f && !D.done() && !L.waiting ? L.held + kDt : 0.0f;
            if (L.held > 60.0f && !space->seen(L.pos, 350.0f)) {
                for (float x = D.at + 14.0f; x < std::min(D.length() - 2.0f, D.at + 800.0f); x += 4.0f) {      // (2026-12-05: at most 800 m on - a haul drive is 7.6 km: up to 1900 looks in one step)
                    glm::vec2 q; float y = 0.0f;
                    way_at(D, x, 0.0f, q, y);
                    const glm::vec3 p(q.x, D.point(x).y, q.y);
                    if (space->seen(p, 350.0f) || !space->free(vs_box(key_of(L), p, y, kHalfL, kHalfW), 0.6f)) continue;
                    D.at = x; L.pos = p; L.yaw = y; L.lat = L.lat_to = 0.0f; L.lat_slope = 0.0f; L.back_m = 0.0f; L.axle_ok = false; L.held = 0.0f;
                    publish(L);
                    break;
                }
                if (L.held > 60.0f) L.held = 55.0f;      // (no room found: it looks again in 5 s, not every step)
            }
        }
    }
    void step(Lorry& L) {
        if (L.taken > 0.0f) {           // (a players' tipper now: away, until a new one comes in by the yard)
            L.taken -= kDt; L.speed = 0.0f; L.pos = glm::vec3(9.0e5f, -20000.0f, 9.0e5f);
            if (L.taken <= 0.0f && space && !space->free(vs_box(key_of(L), site.in.front(), yaw_of(glm::normalize(xz(site.in[1]) - xz(site.in[0]) + glm::vec2(1e-6f, 0.0f))), kHalfL, kHalfW), 0.5f))
                L.taken = 2.0f;                 // (the yard's way in is not free: a little later - never on top of anything)
            if (L.taken <= 0.0f) { L.load = 0.0f; L.tip = 0.0f; L.pos = site.in.front(); L.yaw = yaw_of(glm::normalize(xz(site.in[1]) - xz(site.in[0]) + glm::vec2(1e-6f, 0.0f))); plan_in(L, false); set_phase(L, Phase::In); }
            return;
        }
        L.t += kDt;
        // TURNING AWAY FROM A CLOSED ROAD (2026-12-03): a lorry that has stood kHoleWait seconds at a hole it cannot go
        // round (wider than the road and its verges, or the strip never free) does not stand there for good. It makes
        // its three-point turn where it stands (the long vehicle's turn: plan_turn_home's three legs, the guard as
        // ever) and drives the other way: with a load back to the yard (it comes out again later), empty to its drop
        // and round again - by then the road may be open. Not on a one-lane road nor in the yard: there it waits (and
        // is put back in the yard once nobody sees it, as a stranded lorry is).
        if ((L.phase == Phase::In || L.phase == Phase::Haul) && (L.hole_t > kHoleWait || L.turn_now) && L.next.empty() && !L.drv.reverse && !L.drv.narrow_at(L.drv.at) && !in_yard(L.pos)) {
            if (L.turn_now) ++turned_early;
            L.hole_t = 0.0f; L.cl_ahead = false; L.turn_now = false; L.cl_look = 3.0f; L.pass_until = -1.0f; L.lat_to = 0.0f; ++turned_away;
            if (L.phase == Phase::Haul) { plan_turn_home(L); set_phase(L, Phase::In); }
            else { plan_turn_haul(L); set_phase(L, Phase::Haul); }
        }
        // ... AND ON A ONE-LANE ROAD (2026-12-03; the owner: "make sure cars can reverse and correct"): there is no room
        // to turn where it stands, so it BACKS along the way it came - the guard as ever: it waits for whoever stands
        // behind it - to the first stretch of two-lane road with 14 m of it to spare, makes its three-point turn
        // there and drives the other way. No such stretch within 600 m behind it on this drive: it waits, as before.
        if ((L.phase == Phase::In || L.phase == Phase::Haul) && (L.hole_t > kHoleWait || L.turn_now) && L.next.empty() && !L.drv.reverse && L.drv.narrow_at(L.drv.at) && !in_yard(L.pos)) {
            L.hole_t = 0.0f; L.cl_ahead = false; L.turn_now = false; L.cl_look = 3.0f;
            const Drive& D = L.drv;
            float xb = -1.0f;
            for (float x = D.at - 4.0f; x > std::max(22.0f, D.at - 600.0f); x -= 2.0f)
                if (!D.narrow_at(x) && !D.narrow_at(x - 14.0f) && !in_yard(D.point(x - 8.0f))) { xb = x - 8.0f; break; }
            if (xb > 0.0f) {
                std::vector<glm::vec3> back;
                for (float x = D.at; x > xb; x -= 2.0f) back.push_back(D.point(x));
                back.push_back(D.point(xb));
                glm::vec2 q; float yw = L.yaw;
                way_at(D, xb, 0.0f, q, yw);
                Lorry at = L; at.pos = D.point(xb); at.yaw = yw;
                std::vector<glm::vec3> a, b, c;
                turn_legs(at, a, b, c);
                Lorry tmp = at;
                if (L.phase == Phase::Haul) plan_in_from(tmp, c); else plan_haul_from(tmp, c);
                L.pass_until = -1.0f; L.lat_to = 0.0f; ++turned_away; ++backed_out;
                L.stranded = tmp.stranded;
                L.drv = drive(back, 2.2f, true);
                L.next.clear();
                L.next.push_back(drive(a, 2.5f));
                L.next.push_back(drive(b, 1.6f, true));
                L.next.push_back(tmp.drv);
                set_phase(L, L.phase == Phase::Haul ? Phase::In : Phase::Haul);
            }
        }
        switch (L.phase) {
        case Phase::In:
            drive_step(L);

            if (L.drv.done()) {
                if (L.next.empty() && L.stranded) { strand_wait(L); break; }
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
            if (L.drv.done()) {
                if (!L.next.empty()) { if (L.t > 1.0f) { L.drv = L.next.front(); L.next.erase(L.next.begin()); L.t = 0.0f; } break; }      // (the legs of a turn away)
                if (L.stranded) { strand_wait(L); break; }
                if (L.load < 0.05f) { plan_turn_home(L); set_phase(L, Phase::In); }      // (it came empty - turned away on its way in: nothing to tip)
                else set_phase(L, Phase::Tip);
            } else if (!L.next.empty()) L.t = 0.0f;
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
void Quarry::set_space(VehicleSpace* space) {
    if (d_->space && d_->space != space) d_->space->drop_system(VSys::Quarry);
    d_->space = space;
}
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
    w.replica = false; w.settled = false;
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
        for (const Lorry& L : d_->fleet) d_->publish(L);       // (where each stands now: npc/vehicle_space.h)
        if (d_->space && !d_->settled) {                       // (the first step in a space: one put on top of something is put on along its drive)
            d_->settled = true;
            for (Lorry& L : d_->fleet) {
                for (int t = 0; t < 60 && L.taken <= 0.0f && L.drv.p.size() > 1 && !d_->space->free(d_->box_of(L), 0.0f) && L.drv.at < L.drv.length() - 1.0f; ++t) {
                    L.drv.at = std::min(L.drv.at + 10.0f, L.drv.length() - 1.0f);
                    glm::vec2 c; float y = L.yaw;
                    Impl::way_at(L.drv, L.drv.at, 0.0f, c, y);
                    L.pos = glm::vec3(c.x, L.drv.point(L.drv.at).y, c.y); L.yaw = y;
                    d_->publish(L);
                }
            }
        }
        for (Lorry& L : d_->fleet) {
            const auto t0 = std::chrono::steady_clock::now();
            const Phase was = L.phase;
            d_->step(L);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (ms > 2.0 && d_->slow_log.size() < 4000) { char b[200]; std::snprintf(b, sizeof(b), "slow step: lorry %d %.2f ms, phase %d -> %d at (%.0f, %.0f)\n", int(&L - d_->fleet.data()), ms, int(was), int(L.phase), double(L.pos.x), double(L.pos.z)); d_->slow_log += b; }
        }
        for (const Lorry& L : d_->fleet) d_->publish(L);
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

// TAKEN BY A PLAYER (2026-12-01, "drive every car"): lorry k that stands or barely rolls (loading, on the
// weighbridge, tipping, queued) is a players' tipper now - with its load. Out of the fleet kTakenFor seconds,
// far under the world (its view hidden on every machine); then a new one comes in by the yard's in-lane.
bool Quarry::can_take(int k) const {
    if (d_->replica || k < 0 || size_t(k) >= d_->fleet.size()) return false;
    const Lorry& L = d_->fleet[size_t(k)];
    return L.taken <= 0.0f && std::abs(L.speed) <= 1.5f;
}
bool Quarry::take(int k) {
    if (!can_take(k)) return false;
    Lorry& L = d_->fleet[size_t(k)];
    L.taken = kTakenFor; L.speed = 0.0f; L.next.clear(); L.waiting = false;
    L.pos = glm::vec3(9.0e5f, -20000.0f, 9.0e5f);
    return true;
}
bool Quarry::replica() const { return d_->replica; }
const RoadGraph& Quarry::roads() const { return d_->roads; }
int Quarry::loads_out() const { return d_->tipped; }
int Quarry::turned_away() const { return d_->turned_away; }
float Quarry::drive_left(int k) const {
    if (k < 0 || size_t(k) >= d_->fleet.size()) return 0.0f;
    const Drive& D = d_->fleet[size_t(k)].drv;
    return D.length() - D.at;
}

std::string Quarry::take_log() { std::string s; s.swap(d_->slow_log); return s; }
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
