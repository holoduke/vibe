// The ambulance service (npc/medic.h): dispatcher, the ambulances' drives, the paramedics.
#include "npc/medic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vibe::npc {

namespace {

constexpr float kDt = 0.1f;
constexpr float kRear = 2.9f;          // the ambulance's back doors behind the middle of its wheelbase
constexpr float kCarry = 1.15f;        // a paramedic stands this far from the stretcher's middle
constexpr float kWalk = 1.55f;         // m/s carrying the stretcher
constexpr float kRun = 2.6f;           // m/s to somebody wounded
constexpr float kSirenV = 22.0f, kHomeV = 15.0f, kPlotV = 6.0f;
constexpr float kLatAcc = 3.2f, kBrake = 4.5f, kAccel = 2.6f;
constexpr float kWorkDead = 9.0f, kWorkWounded = 14.0f, kStow = 3.0f, kInside = 6.0f;

float yaw_of(glm::vec2 f) { return std::atan2(f.x, -f.y); }               // (forward (sin yaw, -cos yaw))
glm::vec2 fwd_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }

// A drive: a smoothed way, the speed planned along it, where along it the car is.
struct Drive {
    std::vector<glm::vec3> p;
    std::vector<float> s, vlim;
    bool  reverse = false;
    float at = 0.0f;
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
        if (vlim.empty()) return 0.0f;
        if (x >= s.back()) return 0.0f;
        const size_t i = size_t(std::upper_bound(s.begin(), s.end(), x) - s.begin());
        const float f = (x - s[i - 1]) / std::max(s[i] - s[i - 1], 1e-4f);
        return glm::mix(vlim[i - 1], vlim[i], f);
    }
};

// Points no further apart than `step`, the corners rounded (two passes of a running mean that leaves
// the ends where they are), the speed each point allows (the bend's radius, the plot, the cap) and
// a braking curve back from every slower point and from the end.
Drive make_drive(const std::vector<glm::vec3>& raw, float cap, bool reverse, const glm::vec4& plot) {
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
        const int W = 3;
        for (size_t i = 1; i + 1 < q.size(); ++i) {
            const int w = int(std::min<size_t>({ size_t(W), i, q.size() - 1 - i }));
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
            // (the radius through three points 2 x 5 m apart)
            const size_t a = i >= 2 ? i - 2 : 0, b = std::min(i + 2, q.size() - 1);
            const glm::vec2 A = xz(q[a]), B = xz(q[i]), C = xz(q[b]);
            const float ab = glm::distance(A, B), bc = glm::distance(B, C), ca = glm::distance(C, A);
            const float cross = std::abs((B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x));
            if (cross > 1e-4f) d.vlim[i] = std::min(d.vlim[i], std::sqrt(kLatAcc * (ab * bc * ca / (2.0f * cross))));
        }
        const glm::vec3 P = q[i];
        if (P.x > plot.x - 15.0f && P.x < plot.z + 15.0f && P.z > plot.y - 15.0f && P.z < plot.w + 15.0f) d.vlim[i] = std::min(d.vlim[i], kPlotV);
        if (reverse) d.vlim[i] = std::min(d.vlim[i], 2.2f);
        d.vlim[i] = std::max(d.vlim[i], 2.0f);
    }
    d.vlim.back() = 0.0f;
    for (size_t i = q.size() - 1; i-- > 0;)
        d.vlim[i] = std::min(d.vlim[i], std::sqrt(d.vlim[i + 1] * d.vlim[i + 1] + 2.0f * kBrake * (d.s[i + 1] - d.s[i])));
    return d;
}

struct Amb {
    Medic::Phase phase = Medic::Phase::Ready;
    int       bay = 0;
    glm::vec3 pos{0.0f};
    float     yaw = 0.0f, speed = 0.0f;
    Drive     drv;
    std::vector<Drive> next;                   // the drives after this one (forward, then backing)
    uint32_t  case_id = 0;
    Medic::CaseKind kind = Medic::CaseKind::Dead;
    bool      loaded = false;
    float     t = 0.0f;                        // seconds in this phase
    glm::vec3 c{0.0f}, c_from{0.0f}, c_to{0.0f};   // the stretcher's middle while carried, and its walk
    Medic::Person crew[2];
    Medic::Stretcher st;
};

struct Case {
    uint32_t id = 0;
    glm::vec3 pos{0.0f};
    Medic::CaseKind kind = Medic::CaseKind::Dead;
    int  amb = -1;                              // who has it
    bool open = true;
};

}  // namespace

struct Medic::Impl {
    MedicSite site;
    bool      site_ok = false;
    RoadGraph roads;
    std::function<float(float, float)> ground;
    std::vector<Amb> amb;
    std::vector<Case> cases;
    uint32_t  next_id = 1;
    float     acc = 0.0f;
    std::vector<Unit> before;                  // (the units as they were before the last step: what is drawn is blended from them - units())
    std::vector<Done> done, recent;            // (recent: the last few, sent to the others every time)
    std::vector<glm::vec3> last_way;
    // replica
    bool      replica = false;
    std::vector<Unit> snap_a, snap_b;          // the state before the last and the last
    float     since = 0.0f, gap = 0.25f;
    std::vector<uint32_t> seen;                // cases the replica has reported done already

    float gnd(glm::vec3 p) const { return ground ? ground(p.x, p.z) : p.y; }

    // ---------------------------------------------------------------- planning
    // Road points from where we are to where we go; empty when there is no way.
    std::vector<glm::vec3> by_road(glm::vec3 from, glm::vec3 to) {
        std::vector<glm::vec3> out;
        if (roads.empty()) return out;
        const int a = roads.nearest(from), b = roads.nearest(to);
        std::vector<int> path;
        if (a < 0 || b < 0 || !roads.route(a, b, path)) return out;
        return roads.lane_points(path);
    }
    // The way out of bay `k` (or from where the car is) to the case: ends pulled over on the verge.
    bool plan_out(Amb& A, glm::vec3 target) {
        std::vector<glm::vec3> w;
        if (A.phase == Phase::Ready) {
            const glm::vec4 b = site.bays[size_t(A.bay)];
            const glm::vec2 f = fwd_of(b.w);
            w.push_back(glm::vec3(b));
            w.push_back(glm::vec3(b) + glm::vec3(f.x, 0.0f, f.y) * 7.0f);
            // (onto the way out where it passes nearest the bay - not back to its start first)
            size_t seg = 0; float sd = 1e30f; glm::vec3 foot = site.out.front();
            for (size_t i = 0; i + 1 < site.out.size(); ++i) {
                const glm::vec2 a = xz(site.out[i]), ab = xz(site.out[i + 1]) - a;
                const float t = std::clamp(glm::dot(xz(w.back()) - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
                const glm::vec3 q = glm::mix(site.out[i], site.out[i + 1], t);
                const float d = glm::distance(xz(q), xz(w.back()));
                if (d < sd) { sd = d; seg = i; foot = q; }
            }
            if (site.out.size() < 2) seg = 0;
            else w.push_back(foot + (site.out[seg + 1] - foot) * std::min(1.0f, 4.0f / std::max(glm::distance(foot, site.out[seg + 1]), 4.0f)));
            for (size_t i = site.out.size() < 2 ? 0 : seg + 1; i < site.out.size(); ++i) w.push_back(site.out[i]);
        } else {
            const glm::vec2 f = fwd_of(A.yaw);
            w.push_back(A.pos);
            w.push_back(A.pos + glm::vec3(f.x, 0.0f, f.y) * 6.0f);
        }
        const std::vector<glm::vec3> r = by_road(w.back(), target);
        if (r.empty()) return false;
        // (the first road points behind where the out way ends are left out: no going back and forth)
        size_t k0 = 0;
        for (size_t i = 0; i + 1 < r.size() && i < 4; ++i)
            if (glm::distance(xz(r[i + 1]), xz(w.back())) < glm::distance(xz(r[i]), xz(w.back()))) k0 = i + 1;
        w.insert(w.end(), r.begin() + long(k0), r.end());
        // pull over: on along the way 6 m and 1.6 m to the right
        const glm::vec3 e = w.back(), e0 = w.size() > 1 ? w[w.size() - 2] : w.back() - glm::vec3(0.0f, 0.0f, 1.0f);
        glm::vec2 f = xz(e) - xz(e0);
        if (glm::length(f) < 1e-3f) f = glm::vec2(0.0f, -1.0f);
        f = glm::normalize(f);
        const glm::vec2 rt(-f.y, f.x);
        glm::vec3 stop = e + glm::vec3(f.x * 6.0f + rt.x * 1.6f, 0.0f, f.y * 6.0f + rt.y * 1.6f);
        // (another ambulance stands there already, or is on its way there: one length further on)
        for (int tries = 0; tries < 6; ++tries) {
            bool clash = false;
            for (const Amb& B : amb) {
                if (&B == &A || B.drv.p.empty()) continue;
                const bool there = B.phase == Phase::Out || B.phase == Phase::CrewOut || B.phase == Phase::Work || B.phase == Phase::CrewBack || B.phase == Phase::Stow;
                if (there && glm::distance(xz(B.drv.p.back()), xz(stop)) < 7.0f) clash = true;
            }
            if (!clash) break;
            w.push_back(stop);
            stop += glm::vec3(f.x, 0.0f, f.y) * 8.0f;
        }
        w.push_back(stop);
        A.drv = make_drive(w, kSirenV, false, site.plot);
        A.next.clear();
        last_way = A.drv.p;
        return true;
    }
    // Home: from where it is by road to the gate, in through it to the stop under the canopy.
    bool plan_home(Amb& A) {
        std::vector<glm::vec3> w;
        w.push_back(A.pos);
        const glm::vec2 f = fwd_of(A.yaw);
        w.push_back(A.pos + glm::vec3(f.x, 0.0f, f.y) * 5.0f);
        std::vector<glm::vec3> r = by_road(w.back(), site.in.front());
        size_t k0 = 0;
        for (size_t i = 0; i + 1 < r.size() && i < 4; ++i)
            if (glm::distance(xz(r[i + 1]), xz(w.back())) < glm::distance(xz(r[i]), xz(w.back()))) k0 = i + 1;
        if (!r.empty()) w.insert(w.end(), r.begin() + long(k0), r.end());
        for (const glm::vec3& p : site.in) w.push_back(p);
        w.push_back(glm::vec3(site.stop));
        A.drv = make_drive(w, A.loaded && A.kind == CaseKind::Wounded ? kSirenV : kHomeV, false, site.plot);      // (a patient on board: fast)
        A.next.clear();
        last_way = A.drv.p;
        return true;
    }
    // From the stop to the apron, abreast of the bay, then back into it.
    void plan_park(Amb& A) {
        const glm::vec4 b = site.bays[size_t(A.bay)];
        const glm::vec2 f = fwd_of(b.w), rt(-f.y, f.x);
        const glm::vec3 B(b);
        // (where it stops before backing in: 9.5 m in front of the bay and 6.5 m to the side the apron's way comes from)
        const glm::vec3 ap_dir = site.apron.empty() ? glm::vec3(0.0f) : site.apron.back() - glm::vec3(site.stop);
        const float side = glm::dot(glm::vec2(ap_dir.x, ap_dir.z), rt) >= 0.0f ? 1.0f : -1.0f;      // (+1: the way comes from the right of the bay, seen facing out)
        const glm::vec3 A0 = B + glm::vec3(f.x, 0.0f, f.y) * 9.5f - glm::vec3(rt.x, 0.0f, rt.y) * (6.5f * side);
        std::vector<glm::vec3> w;
        w.push_back(glm::vec3(site.stop));
        for (const glm::vec3& p : site.apron) {
            // (leave out apron points that lie beyond where it stops)
            if (glm::dot(xz(p) - xz(A0), glm::vec2(-rt.x, -rt.y) * side) > -3.0f) break;
            w.push_back(p);
        }
        w.push_back(A0 + glm::vec3(rt.x, 0.0f, rt.y) * (4.0f * side));
        w.push_back(A0);
        A.drv = make_drive(w, kPlotV, false, site.plot);
        std::vector<glm::vec3> rv{ A0, B + glm::vec3(f.x, 0.0f, f.y) * 6.5f - glm::vec3(rt.x, 0.0f, rt.y) * (2.2f * side),
                                   B + glm::vec3(f.x, 0.0f, f.y) * 3.5f, B };
        A.next.clear();
        A.next.push_back(make_drive(rv, 2.2f, true, site.plot));
    }

    // ---------------------------------------------------------------- the paramedics
    glm::vec3 rear_of(const Amb& A, float side = 0.0f) const {
        const glm::vec2 f = fwd_of(A.yaw), rt(-f.y, f.x);
        glm::vec3 p = A.pos - glm::vec3(f.x, 0.0f, f.y) * (kRear + 0.9f) + glm::vec3(rt.x, 0.0f, rt.y) * side;
        p.y = gnd(p);
        return p;
    }
    // The two carry the stretcher whose middle is at c, along `dir` (the way they walk).
    void carry(Amb& A, glm::vec3 c, glm::vec2 dir, float speed, bool loaded, bool lowered = false) {
        if (glm::length(dir) < 1e-4f) dir = fwd_of(A.crew[0].yaw);
        dir = glm::normalize(dir);
        const float yaw = yaw_of(dir);
        const glm::vec3 d3(dir.x, 0.0f, dir.y);
        for (int k = 0; k < 2; ++k) {
            Person& P = A.crew[k];
            P.shown = true;
            P.pos = c + d3 * (k == 0 ? kCarry : -kCarry);
            P.pos.y = gnd(P.pos);
            P.yaw = yaw; P.speed = speed;
            P.pose = speed > 0.05f ? (speed > 2.0f ? Pose::Run : Pose::Walk) : Pose::Stand;
        }
        A.st.shown = true; A.st.loaded = loaded;
        A.st.pos = c; A.st.pos.y = gnd(c) + (lowered ? 0.25f : 0.78f);
        A.st.yaw = yaw;
    }
    void hide_crew(Amb& A) { A.crew[0].shown = A.crew[1].shown = false; A.st.shown = false; }
    // Walks the stretcher's middle toward `to`; true when it is there.
    bool walk(Amb& A, glm::vec3 to, float speed, bool loaded) {
        glm::vec2 d = xz(to) - xz(A.c);
        const float L = glm::length(d);
        const float stepd = speed * kDt;
        if (L <= stepd) { A.c = to; carry(A, A.c, L > 1e-3f ? d : fwd_of(A.crew[0].yaw), 0.0f, loaded); return true; }
        d /= L;
        A.c += glm::vec3(d.x, 0.0f, d.y) * stepd;
        A.c.y = gnd(A.c);
        carry(A, A.c, d, speed, loaded);
        return false;
    }

    Case* case_of(uint32_t id) { for (Case& c : cases) if (c.id == id) return &c; return nullptr; }

    void close(Amb& A, bool fetched) {
        Case* c = case_of(A.case_id);
        if (c && c->open) {
            c->open = false;
            if (fetched) {
                const Done dn{ c->id, c->pos, c->kind };
                done.push_back(dn);
                recent.push_back(dn);
                if (recent.size() > 12) recent.erase(recent.begin());
            }
        }
    }

    // ---------------------------------------------------------------- a step
    void drive_step(Amb& A) {
        Drive& D = A.drv;
        if (D.p.size() < 2) { A.speed = 0.0f; return; }
        const float vmax = D.limit(D.at + std::max(A.speed, 0.0f) * 0.5f);
        float v = std::abs(A.speed);
        v = v < vmax ? std::min(vmax, v + kAccel * kDt) : std::max(vmax, v - kBrake * 1.4f * kDt);
        if (D.length() - D.at < 0.6f) v = std::min(v, 1.0f);
        D.at = std::min(D.at + std::max(v, 0.25f) * kDt, D.length());
        A.pos = D.point(D.at);
        const glm::vec3 a = D.point(D.at - 2.0f), b = D.point(D.at + 2.0f);
        glm::vec2 f = xz(b) - xz(a);
        if (glm::length(f) > 1e-3f) {
            f = glm::normalize(f);
            float want = D.reverse ? yaw_of(-f) : yaw_of(f);
            float dy = std::remainder(want - A.yaw, 6.2831853f);
            A.yaw = std::remainder(A.yaw + dy * std::min(1.0f, kDt * 6.0f), 6.2831853f);
        }
        A.speed = D.reverse ? -v : v;
        if (D.done()) A.speed = 0.0f;
    }

    void set_phase(Amb& A, Phase p) { A.phase = p; A.t = 0.0f; }

    void step_amb(Amb& A) {
        A.t += kDt;
        Case* C = A.case_id ? case_of(A.case_id) : nullptr;
        switch (A.phase) {
        case Phase::Ready:
            A.speed = 0.0f;
            hide_crew(A);
            break;
        case Phase::Out:
            if (C && !C->open) { A.case_id = 0; plan_home(A); set_phase(A, Phase::Home); break; }
            drive_step(A);
            if (A.drv.done()) {
                set_phase(A, Phase::CrewOut);
                A.c = rear_of(A);
                carry(A, A.c, fwd_of(A.yaw + 3.14159265f), 0.0f, false);
            }
            break;
        case Phase::CrewOut: {
            if (!C || !C->open) { set_phase(A, Phase::CrewBack); break; }
            if (A.t < 1.5f) break;                                    // (getting out, the stretcher out of the back)
            // the stretcher stops beside the body, 1.1 m short of it along the way they came
            glm::vec2 d = xz(C->pos) - xz(A.c);
            const float L = glm::length(d);
            glm::vec3 to = C->pos;
            if (L > 1e-3f) { d /= L; to -= glm::vec3(d.x, 0.0f, d.y) * 1.1f; }
            if (walk(A, to, C->kind == CaseKind::Wounded ? kRun : kWalk, false)) set_phase(A, Phase::Work);
            break;
        }
        case Phase::Work: {
            if (!C || !C->open) { set_phase(A, Phase::CrewBack); break; }
            // (kneeling over him either side, the stretcher on the ground beside him)
            const glm::vec2 d = glm::length(xz(C->pos) - xz(A.c)) > 1e-3f ? glm::normalize(xz(C->pos) - xz(A.c)) : glm::vec2(0.0f, 1.0f);
            const glm::vec2 side(-d.y, d.x);
            for (int k = 0; k < 2; ++k) {
                Person& P = A.crew[k];
                const float s = k == 0 ? 1.0f : -1.0f;
                P.pos = C->pos + glm::vec3(side.x, 0.0f, side.y) * (0.75f * s) - glm::vec3(d.x, 0.0f, d.y) * 0.2f;
                P.pos.y = gnd(P.pos);
                P.yaw = yaw_of(-side * s); P.speed = 0.0f; P.pose = Pose::Work; P.shown = true;
            }
            A.st.shown = true; A.st.pos = A.c; A.st.pos.y = gnd(A.c) + 0.25f; A.st.yaw = yaw_of(side);
            if (A.t >= (C->kind == CaseKind::Dead ? kWorkDead : kWorkWounded)) {
                A.loaded = true;                                     // (the dead under a sheet, the wounded treated and strapped in: both go to the hospital)
                A.kind = C->kind;
                close(A, true);
                set_phase(A, Phase::CrewBack);
            }
            break;
        }
        case Phase::CrewBack:
            if (walk(A, rear_of(A), kWalk, A.loaded)) set_phase(A, Phase::Stow);
            break;
        case Phase::Stow:
            carry(A, rear_of(A), fwd_of(A.yaw), 0.0f, A.loaded);
            if (A.t >= kStow) { hide_crew(A); A.case_id = 0; plan_home(A); set_phase(A, Phase::Home); }      // (the case is closed: empty, it is free again)
            break;
        case Phase::Home:
            drive_step(A);
            if (A.drv.done()) {
                if (A.loaded) { set_phase(A, Phase::Unload); A.c = rear_of(A); carry(A, A.c, fwd_of(A.yaw + 3.14159265f), 0.0f, true); }
                else { plan_park(A); set_phase(A, Phase::Apron); }
            }
            break;
        case Phase::Unload:
            if (A.t < 1.5f) break;
            if (walk(A, site.door, kWalk, true)) { hide_crew(A); set_phase(A, Phase::Inside); }
            break;
        case Phase::Inside:
            if (A.t >= kInside) { A.loaded = false; A.c = site.door; carry(A, A.c, xz(rear_of(A)) - xz(site.door), 0.0f, false); set_phase(A, Phase::OutDoor); }
            break;
        case Phase::OutDoor:
            if (walk(A, rear_of(A), kWalk, false)) set_phase(A, Phase::Stow2);
            break;
        case Phase::Stow2:
            carry(A, rear_of(A), fwd_of(A.yaw), 0.0f, false);
            if (A.t >= kStow) { hide_crew(A); plan_park(A); set_phase(A, Phase::Apron); A.case_id = 0; }
            break;
        case Phase::Apron:
            drive_step(A);
            if (A.drv.done()) {
                if (!A.next.empty()) { A.drv = A.next.front(); A.next.erase(A.next.begin()); set_phase(A, Phase::Reverse); }
                else set_phase(A, Phase::Ready);
            }
            break;
        case Phase::Reverse:
            drive_step(A);
            if (A.drv.done()) {
                const glm::vec4 b = site.bays[size_t(A.bay)];
                A.pos = glm::vec3(b); A.yaw = b.w; A.speed = 0.0f;
                A.case_id = 0; A.loaded = false;
                set_phase(A, Phase::Ready);
            }
            break;
        default: break;
        }
    }

    bool free_for_case(const Amb& A) const {
        return A.phase == Phase::Ready || (A.phase == Phase::Home && !A.loaded && A.case_id == 0);
    }

    void dispatch() {
        for (Case& c : cases) {
            if (!c.open || c.amb >= 0) continue;
            int best = -1; float bd = 1e30f;
            for (size_t k = 0; k < amb.size(); ++k) {
                if (!free_for_case(amb[k])) continue;
                const float d = glm::distance(xz(amb[k].pos), xz(c.pos));
                if (d < bd) { bd = d; best = int(k); }
            }
            if (best < 0) return;                           // (nobody free: it waits)
            Amb& A = amb[size_t(best)];
            if (!plan_out(A, c.pos)) { c.open = false; continue; }      // (no way there: given up)
            c.amb = best;
            A.case_id = c.id; A.kind = c.kind; A.loaded = false;
            set_phase(A, Phase::Out);
        }
        // (closed cases are forgotten after a while)
        cases.erase(std::remove_if(cases.begin(), cases.end(), [&](const Case& c) {
            if (c.open) return false;
            for (const Amb& A : amb) if (A.case_id == c.id) return false;
            return true;
        }), cases.end());
    }

    Unit unit_of(const Amb& A) const {
        Unit u;
        u.phase = A.phase; u.pos = A.pos; u.yaw = A.yaw; u.speed = A.speed;
        const bool patient = A.loaded && A.kind == CaseKind::Wounded && (A.phase == Phase::Home || A.phase == Phase::CrewBack || A.phase == Phase::Stow);
        u.siren = A.phase == Phase::Out || (patient && A.phase == Phase::Home);      // (somebody alive on board: back with the siren)
        u.lights = A.phase == Phase::Out || A.phase == Phase::CrewOut || A.phase == Phase::Work || A.phase == Phase::CrewBack || A.phase == Phase::Stow || patient;
        u.crew[0] = A.crew[0]; u.crew[1] = A.crew[1]; u.stretcher = A.st;
        return u;
    }
};

// ==================================================================== the wire
// 'M', 1, n units, n recent done; done: id u32, x z f32 (y f32); unit: phase u8, flags u8, pos 3 f32,
// yaw u16, speed i8 (x 0.5 m/s); 2 x person: pose u8 (255: not shown), pos 3 f32, yaw u16, speed u8 (x 0.05);
// stretcher: pos 3 f32, yaw u16.
namespace {
template <class T> void put(std::vector<uint8_t>& o, T v) { const size_t at = o.size(); o.resize(at + sizeof(T)); std::memcpy(o.data() + at, &v, sizeof(T)); }
template <class T> bool get(const uint8_t*& p, const uint8_t* e, T& v) { if (size_t(e - p) < sizeof(T)) return false; std::memcpy(&v, p, sizeof(T)); p += sizeof(T); return true; }
uint16_t pack_yaw(float y) { return uint16_t(int(std::lround(std::remainder(y, 6.2831853f) / 6.2831853f * 65536.0f)) & 0xFFFF); }
float unpack_yaw(uint16_t y) { return float(int16_t(y)) / 65536.0f * 6.2831853f; }
bool finite3(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::abs(v.x) < 1e6f && std::abs(v.z) < 1e6f; }
}

void Medic::serialize(std::vector<uint8_t>& out) const {
    out.clear();
    if (d_->replica) return;
    put<uint8_t>(out, 'M'); put<uint8_t>(out, 1);
    put<uint8_t>(out, uint8_t(d_->amb.size())); put<uint8_t>(out, uint8_t(d_->recent.size()));
    for (const Done& dn : d_->recent) { put<uint32_t>(out, dn.id); put<float>(out, dn.pos.x); put<float>(out, dn.pos.y); put<float>(out, dn.pos.z); put<uint8_t>(out, uint8_t(dn.kind)); }
    for (const Amb& A : d_->amb) {
        const Unit u = d_->unit_of(A);
        put<uint8_t>(out, uint8_t(u.phase));
        put<uint8_t>(out, uint8_t((u.siren ? 1 : 0) | (u.lights ? 2 : 0) | (u.stretcher.shown ? 4 : 0) | (u.stretcher.loaded ? 8 : 0)));
        put<float>(out, u.pos.x); put<float>(out, u.pos.y); put<float>(out, u.pos.z);
        put<uint16_t>(out, pack_yaw(u.yaw));
        put<int8_t>(out, int8_t(std::clamp(int(std::lround(u.speed * 2.0f)), -127, 127)));
        for (const Person& P : u.crew) {
            put<uint8_t>(out, P.shown ? uint8_t(P.pose) : uint8_t(255));
            put<float>(out, P.pos.x); put<float>(out, P.pos.y); put<float>(out, P.pos.z);
            put<uint16_t>(out, pack_yaw(P.yaw));
            put<uint8_t>(out, uint8_t(std::clamp(int(std::lround(P.speed * 20.0f)), 0, 255)));
        }
        put<float>(out, u.stretcher.pos.x); put<float>(out, u.stretcher.pos.y); put<float>(out, u.stretcher.pos.z);
        put<uint16_t>(out, pack_yaw(u.stretcher.yaw));
    }
}

bool Medic::apply(const uint8_t* data, size_t size) {
    const uint8_t* p = data; const uint8_t* e = data + size;
    uint8_t m = 0, ver = 0, n = 0, nd = 0;
    if (!get(p, e, m) || !get(p, e, ver) || !get(p, e, n) || !get(p, e, nd) || m != 'M' || ver != 1 || n > 64 || nd > 64) return false;
    std::vector<Done> dones;
    for (int i = 0; i < nd; ++i) {
        Done dn; uint8_t k = 0;
        if (!get(p, e, dn.id) || !get(p, e, dn.pos.x) || !get(p, e, dn.pos.y) || !get(p, e, dn.pos.z) || !get(p, e, k) || !finite3(dn.pos)) return false;
        dn.kind = k ? CaseKind::Wounded : CaseKind::Dead;
        dones.push_back(dn);
    }
    std::vector<Unit> us(n);
    for (Unit& u : us) {
        uint8_t ph = 0, fl = 0; uint16_t yw = 0; int8_t sp = 0;
        if (!get(p, e, ph) || !get(p, e, fl) || !get(p, e, u.pos.x) || !get(p, e, u.pos.y) || !get(p, e, u.pos.z) || !get(p, e, yw) || !get(p, e, sp)) return false;
        if (ph >= uint8_t(Phase::kCount) || !finite3(u.pos)) return false;
        u.phase = Phase(ph); u.siren = fl & 1; u.lights = (fl & 2) != 0; u.stretcher.shown = (fl & 4) != 0; u.stretcher.loaded = (fl & 8) != 0;
        u.yaw = unpack_yaw(yw); u.speed = float(sp) * 0.5f;
        for (Person& P : u.crew) {
            uint8_t pose = 0, spd = 0; uint16_t py = 0;
            if (!get(p, e, pose) || !get(p, e, P.pos.x) || !get(p, e, P.pos.y) || !get(p, e, P.pos.z) || !get(p, e, py) || !get(p, e, spd) || !finite3(P.pos)) return false;
            P.shown = pose != 255; P.pose = P.shown ? Pose(std::min<int>(pose, int(Pose::Run))) : Pose::Stand;
            P.yaw = unpack_yaw(py); P.speed = float(spd) * 0.05f;
        }
        uint16_t sy = 0;
        if (!get(p, e, u.stretcher.pos.x) || !get(p, e, u.stretcher.pos.y) || !get(p, e, u.stretcher.pos.z) || !get(p, e, sy) || !finite3(u.stretcher.pos)) return false;
        u.stretcher.yaw = unpack_yaw(sy);
    }
    d_->replica = true;
    d_->snap_a = d_->snap_b.empty() ? us : d_->snap_b;
    d_->snap_b = std::move(us);
    d_->gap = std::clamp(d_->since, 0.05f, 1.0f);
    d_->since = 0.0f;
    for (const Done& dn : dones) {
        if (std::find(d_->seen.begin(), d_->seen.end(), dn.id) != d_->seen.end()) continue;
        d_->seen.push_back(dn.id);
        if (d_->seen.size() > 64) d_->seen.erase(d_->seen.begin());
        d_->done.push_back(dn);
    }
    return true;
}

// ==================================================================== the public face
Medic::Medic() : d_(new Impl()) {}
Medic::~Medic() { delete d_; }

bool Medic::set_site(const MedicSite& s) {
    d_->site = s;
    d_->site_ok = !s.bays.empty() && !s.out.empty() && !s.in.empty();
    if (d_->site.bays.size() > size_t(kFleet)) d_->site.bays.resize(size_t(kFleet));
    return d_->site_ok;
}
void Medic::set_roads(const std::vector<RoadGraph::LineIn>& lines) { d_->roads.build(lines); }
void Medic::set_ground(std::function<float(float, float)> h) { d_->ground = std::move(h); }

void Medic::populate() {
    d_->amb.clear();
    if (!d_->site_ok) return;
    for (size_t k = 0; k < d_->site.bays.size(); ++k) {
        Amb A; A.bay = int(k);
        A.pos = glm::vec3(d_->site.bays[k]); A.yaw = d_->site.bays[k].w;
        d_->amb.push_back(A);
    }
    d_->replica = false;
}

uint32_t Medic::report(glm::vec3 pos, CaseKind kind) {
    if (d_->replica || d_->amb.empty() || !finite3(pos)) return 0;
    Case c; c.id = d_->next_id++; c.pos = pos; c.kind = kind;
    d_->cases.push_back(c);
    return c.id;
}
void Medic::move_case(uint32_t id, glm::vec3 pos) { if (Case* c = d_->case_of(id); c && finite3(pos)) c->pos = pos; }
void Medic::cancel(uint32_t id) { if (Case* c = d_->case_of(id)) c->open = false; }
bool Medic::open_case(uint32_t id) const { for (const Case& c : d_->cases) if (c.id == id) return c.open; return false; }

void Medic::update(float dt) {
    if (d_->replica) { d_->since += dt; return; }
    d_->acc += dt;
    while (d_->acc >= kDt) {
        d_->acc -= kDt;
        d_->before.clear();
        for (const Amb& A : d_->amb) d_->before.push_back(d_->unit_of(A));
        d_->dispatch();
        for (Amb& A : d_->amb) d_->step_amb(A);
    }
}

// From a (earlier) toward u (later) by t: where it is drawn between two states.
static void medic_blend(const Medic::Unit& a, Medic::Unit& u, float t) {
    auto lerp_yaw = [&](float y0, float y1) { return y0 + std::remainder(y1 - y0, 6.2831853f) * t; };
    if (glm::distance(a.pos, u.pos) < 30.0f) { u.pos = glm::mix(a.pos, u.pos, t); u.yaw = lerp_yaw(a.yaw, u.yaw); u.speed = a.speed + (u.speed - a.speed) * t; }
    for (int k = 0; k < 2; ++k)
        if (a.crew[k].shown && u.crew[k].shown && glm::distance(a.crew[k].pos, u.crew[k].pos) < 5.0f) { u.crew[k].pos = glm::mix(a.crew[k].pos, u.crew[k].pos, t); u.crew[k].yaw = lerp_yaw(a.crew[k].yaw, u.crew[k].yaw); }
    if (a.stretcher.shown && u.stretcher.shown && glm::distance(a.stretcher.pos, u.stretcher.pos) < 5.0f) { u.stretcher.pos = glm::mix(a.stretcher.pos, u.stretcher.pos, t); u.stretcher.yaw = lerp_yaw(a.stretcher.yaw, u.stretcher.yaw); }
}

// What is drawn (2026-12-01, "the ambulances move in steps while the game runs smoothly"): the service
// steps ten times a second; between two steps every frame is blended from the state before the last
// step to the last one by how far the next step has come (a tenth of a second behind, never ahead) -
// the way npc::World::views does. A replica blends between the host's last two states the same way.
void Medic::units(std::vector<Unit>& out) const {
    out.clear();
    if (!d_->replica) {
        const float t = std::clamp(d_->acc / kDt, 0.0f, 1.0f);
        const bool blend = d_->before.size() == d_->amb.size();
        for (size_t i = 0; i < d_->amb.size(); ++i) {
            Unit u = d_->unit_of(d_->amb[i]);
            if (blend) medic_blend(d_->before[i], u, t);
            out.push_back(u);
        }
        return;
    }
    const float t = std::clamp(d_->since / std::max(d_->gap, 0.05f), 0.0f, 1.0f);
    for (size_t i = 0; i < d_->snap_b.size(); ++i) {
        Unit u = d_->snap_b[i];
        if (i < d_->snap_a.size()) medic_blend(d_->snap_a[i], u, t);
        out.push_back(u);
    }
}

std::vector<Medic::Done> Medic::take_done() { std::vector<Done> o; o.swap(d_->done); return o; }
bool Medic::replica() const { return d_->replica; }
int  Medic::ready() const { int n = 0; for (const Amb& A : d_->amb) n += A.phase == Phase::Ready; return n; }
int  Medic::waiting() const { int n = 0; for (const Case& c : d_->cases) n += c.open && c.amb < 0; return n; }
const RoadGraph& Medic::roads() const { return d_->roads; }
const std::vector<glm::vec3>& Medic::last_way() const { return d_->last_way; }

std::string Medic::describe() const {
    std::string s;
    char b[256];
    for (size_t k = 0; k < d_->amb.size(); ++k) {
        const Amb& A = d_->amb[k];
        if (A.phase == Phase::Ready) continue;
        const float left = A.drv.length() - A.drv.at;
        std::snprintf(b, sizeof(b), "ambulance %zu: %s, case %u, at (%.1f, %.1f, %.1f) yaw %.2f, %.1f m/s, %.0f m of its drive left%s\n", k, medic_phase_name(A.phase), A.case_id,
                      A.pos.x, A.pos.y, A.pos.z, A.yaw, A.speed, left, A.loaded ? ", a body on board" : "");
        s += b;
    }
    return s;
}

const char* medic_phase_name(Medic::Phase p) {
    static const char* k[] = { "ready", "out to a case", "crew out", "at the body", "crew back", "stowing", "home", "unloading", "inside", "out of the doors", "stowing", "to the apron", "backing in" };
    const int i = int(p);
    return i >= 0 && i < int(sizeof(k) / sizeof(k[0])) ? k[i] : "?";
}

}  // namespace vibe::npc
