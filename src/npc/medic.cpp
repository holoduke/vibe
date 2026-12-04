// The ambulance service (npc/medic.h): dispatcher, the ambulances' drives, the paramedics.
#include "npc/medic.h"
#include "npc/manoeuvre.h"
#include "npc/lane_shift.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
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
        const int W = 1;              // (2026-12-01: was 3 - three passes of +-7.5 m cut a T's corner over the verge; the road graph's turns are curves now)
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
    float cl_look = 0.0f; bool cl_ahead = false;     // (a closed lane further on its drive, not on a call: drive_step)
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
    float     taken = 0.0f;                    // taken by a player (Medic::take): out of the service this long yet, then a new one stands in its bay
    bool      stranded = false;                // (no legal way home: it drove to the nearest road point it could reach - when nobody sees it, it is put back in its bay)
    float     lat = 0.0f, lat_to = 0.0f;       // metres right of its way (< 0: out to pass - drive_step), and where it steers to
    float     lat_slope = 0.0f;                // d lat / d s: it moves over by steering (npc/lane_shift.h)
    glm::vec2 axle{0.0f}; bool axle_ok = false;  // its rear axle on the ground plan: dragged after its middle - its heading follows (npc/lane_shift.h drag_rear)
    float     back_m = 0.0f, shift_stall = 0.0f; // metres it still backs to get room to pull out; seconds it has stood wanting over with no room (drive_step)
    float     held = 0.0f;                     // seconds it has stood where it would drive (something on its way)
    float     verge_t = 0.0f;                  // seconds until the verge is looked at again (drive_step, THE VERGE)
    float     jam_t = 0.0f;                    // seconds something has STOOD on its way with no room to pass on the road
    // THE WAY ROUND WHAT STANDS, AS A PLAN (plan_step): the plan it drives, the one it asked for, its own steering
    ManFollow man; int man_ticket = 0, man_fail = 0; float man_cool = 0.0f, man_wait = 0.0f, steer = 0.0f; bool man_blocked = false; glm::vec3 rear{0.0f};
    bool      verge_end = false;               // on the verge, and it does not go on: it stands until its lane is free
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
    std::function<bool(glm::vec3, float)> solid;
    std::vector<Amb> amb;
    std::vector<Case> cases;
    uint32_t  next_id = 1;
    float     acc = 0.0f;
    std::vector<Unit> before;                  // (the units as they were before the last step: what is drawn is blended from them - units())
    std::vector<Done> done, recent;            // (recent: the last few, sent to the others every time)
    std::vector<glm::vec3> last_way;
    Manoeuvre* man = nullptr; int n_planned = 0;      // (npc/manoeuvre.h: the planner of every vehicle system; null: none)
    VehicleSpace* space = nullptr;             // (npc/vehicle_space.h: every vehicle's outline; null: none)
    // replica
    bool      replica = false;
    std::vector<Unit> snap_a, snap_b;          // the state before the last and the last
    float     since = 0.0f, gap = 0.25f;
    std::vector<uint32_t> seen;                // cases the replica has reported done already

    float gnd(glm::vec3 p) const { return ground ? ground(p.x, p.z) : p.y; }

    // ---------------------------------------------------------------- planning
    // Road points from where we are to where we go; empty when there are no roads. `partial` (2026-12-01): the goal's
    // road point cannot be reached by legal roads (one-way ramps) - the way ends at the reachable road point nearest
    // to it instead (RoadGraph::route_toward): never a drive across the land.
    std::vector<glm::vec3> by_road(glm::vec3 from, glm::vec3 to, bool* partial = nullptr) {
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
        bool partial = false;
        const std::vector<glm::vec3> r = by_road(w.back(), target, &partial);
        if (r.empty() || partial) return false;          // (no legal way there from here: the dispatcher hands the case on)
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
        // (2026-12-01: only where the road is - the route may end at a road's open end, a gate, and 6 m on from there
        //  was grass. The stop must keep the van's middle 1 m inside the asphalt's edge: else less far on, less far
        //  over, else where the route ends. A further place for a second ambulance likewise.)
        auto fits = [&](glm::vec3 p) { return roads.empty() || roads.off_road_at(p) < -1.0f; };
        glm::vec3 stop = e;
        for (const glm::vec2 fo : { glm::vec2(6.0f, 1.6f), glm::vec2(6.0f, 0.8f), glm::vec2(0.0f, 1.6f), glm::vec2(0.0f, 0.8f) }) {
            const glm::vec3 c = e + glm::vec3(f.x * fo.x + rt.x * fo.y, 0.0f, f.y * fo.x + rt.y * fo.y);
            if (fits(c)) { stop = c; break; }
        }
        // (another ambulance stands there already, or is on its way there: one length further on)
        for (int tries = 0; tries < 6; ++tries) {
            bool clash = false;
            for (const Amb& B : amb) {
                if (&B == &A || B.drv.p.empty()) continue;
                const bool there = B.phase == Phase::Out || B.phase == Phase::CrewOut || B.phase == Phase::Work || B.phase == Phase::CrewBack || B.phase == Phase::Stow;
                if (there && glm::distance(xz(B.drv.p.back()), xz(stop)) < 7.0f) clash = true;
            }
            if (!clash) break;
            const glm::vec3 next = stop + glm::vec3(f.x, 0.0f, f.y) * 8.0f;
            if (!fits(next)) break;                       // (the road ends: it stands behind the other)
            w.push_back(stop);
            stop = next;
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
        bool partial = false;
        std::vector<glm::vec3> r = by_road(w.back(), site.in.front(), &partial);
        size_t k0 = 0;
        for (size_t i = 0; i + 1 < r.size() && i < 4; ++i)
            if (glm::distance(xz(r[i + 1]), xz(w.back())) < glm::distance(xz(r[i]), xz(w.back()))) k0 = i + 1;
        if (!r.empty()) w.insert(w.end(), r.begin() + long(k0), r.end());
        A.stranded = partial;
        if (partial) {                                   // (no legal way home: it stops at the end of the road it can reach and waits - step_amb)
            A.drv = make_drive(w, kHomeV, false, site.plot);
            A.next.clear();
            last_way = A.drv.p;
            return true;
        }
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
    // THE AMBULANCE AMONG THE OTHERS (2026-12-01, the owner: "Ambulances can drive through cars. Let other
    // cars move out of the way. And no ghosting. Never."). Until then it slid along its way through
    // everything. Now (npc/vehicle_space.h, when a space is given):
    //   * it FOLLOWS whatever is on its way ahead - the traffic, commuters, lorries, the players' cars, a
    //     player on foot - never closer than it can stop (the look along its way: sweep);
    //   * with the siren on, held up by something slower or standing, it GOES PAST: down the middle when
    //     that strip is free for as long as passing takes (the cars ahead make way to their shoulder for the
    //     siren: npc.cpp, commute.cpp, quarry.cpp), else in the other lane when nothing comes within that
    //     time - and back in once its own lane is clear beside and ahead of it. Neither free: it waits
    //     behind, siren on, until the others have made way;
    //   * it is NEVER MOVED INTO ANYTHING (the guard: may_move) - blocked, it stands;
    //   * stood for half a minute where nobody can see it, it is put on along its way where there is room
    //     (also out of sight) - never in view.
    static constexpr float kHalfL = 2.70f, kHalfW = 1.02f;      // (car_kinds.h kAmbulance)
    uint32_t key_of(const Amb& A) const { return vs_key(VSys::Medic, uint32_t(&A - amb.data())); }
    VBox box_of(const Amb& A) const { return vs_box(key_of(A), A.pos, A.yaw, kHalfL, kHalfW, A.speed, unit_of(A).siren ? kVsSiren : uint8_t(0)); }
    void publish(const Amb& A) {
        if (!space) return;
        if (A.taken > 0.0f || A.pos.y < -1000.0f) space->drop(key_of(A));
        else space->put(box_of(A));
        for (int j = 0; j < 2; ++j) {                // (the paramedics on foot: counted by the check, kept out of by the vehicles)
            const uint32_t pk = vs_key(VSys::People, 200000u + uint32_t(&A - amb.data()) * 2u + uint32_t(j));
            if (A.crew[j].shown && A.taken <= 0.0f) { VBox b = vs_box(pk, A.crew[j].pos, A.crew[j].yaw, 0.22f, 0.22f, A.crew[j].speed, kVsPerson); b.owner = key_of(A); space->put(b); }
            else space->drop(pk);
        }
    }
    bool in_plot(glm::vec3 p) const { return p.x > site.plot.x - 15.0f && p.x < site.plot.z + 15.0f && p.z > site.plot.y - 15.0f && p.z < site.plot.w + 15.0f; }
    // Where its middle is `x` metres along its drive and `lat` right of it, and the way it faces.
    static bool way_at(const Drive& D, float x, float lat, glm::vec2& c, float& yaw) {
        if (x > D.length() + 0.5f) return false;
        const glm::vec3 a = D.point(x - 2.0f), b = D.point(x + 2.0f);
        glm::vec2 f = xz(b) - xz(a);
        f = glm::length(f) > 1e-3f ? glm::normalize(f) : glm::vec2(0.0f, -1.0f);
        c = xz(D.point(x)) + glm::vec2(-f.y, f.x) * lat;
        yaw = D.reverse ? yaw_of(-f) : yaw_of(f);
        return true;
    }
    // THE VERGE (2026-12-01, the owner: "when an ambulance is driving to an exploded car and there is a
    // queue of cars already waiting, the ambulance waits forever. It should drive around the cars -
    // through the terrain or the other side of the road"). A queue that STANDS cannot make way: a car
    // does not move sideways without moving on, and the cars the other way stand at the wreck too - so
    // neither the middle nor the other lane ever came free, and it waited behind for good. Held up for
    // a second and a half with both of those taken, it goes OFF THE ROAD: along the verge on its own side
    // (kVergeR), else along the far one (kVergeL) - where the ground is level with the road (within
    // kVergeStep: not off a bridge, down a bank or up a cutting), nothing stands (`solid`: trees,
    // rocks, rails, walls) and no vehicle or person is. It stays out there while its own lane is
    // taken beside it - to the end of its way if need be: it stops on the verge beside the wreck - and
    // comes back in where the lane is free. Where the verge does not go on it stands (verge_end) and
    // looks again twice a second. It is still never moved into anything (the guard).
    static constexpr float kVergeR = 4.85f, kVergeL = -8.65f;      // (a road 5.5 m to its edge, its lane 1.9 m right of the middle: the 2.5 m of shelf beyond the asphalt)
    static constexpr float kVergeStep = 0.6f, kVergeOut = 3.0f;
    // The strip `lat` right of its way, from x0 on for len metres: level with the road, nothing standing.
    bool verge_open(const Drive& D, float x0, float len, float lat, bool ramp) const {
        for (float d = ramp ? 4.0f : 0.0f; d <= len; d += 3.0f) {
            glm::vec2 c; float y = 0.0f;
            const float l = ramp ? lat * std::clamp(d / 10.0f, 0.3f, 1.0f) : lat;
            if (!way_at(D, x0 + d, l, c, y)) break;                 // (the end of its way: as far as it goes)
            if (std::abs(l) < kVergeOut) continue;                  // (still on the asphalt)
            const float road_y = D.point(x0 + d).y;
            const glm::vec2 r(std::cos(y), std::sin(y));
            for (float s : { -1.0f, 0.0f, 1.0f }) {
                const glm::vec2 q = c + r * (s * kHalfW);
                if (std::abs(gnd(glm::vec3(q.x, road_y, q.y)) - road_y) > kVergeStep) return false;
            }
            if (solid && solid(glm::vec3(c.x, road_y, c.y), kHalfW + 0.5f)) return false;
        }
        return true;
    }

    // THE WAY ROUND WHAT STANDS, AS A PLAN (2026-12-03, round 4; npc/manoeuvre.h - the planner every vehicle system
    // asks). An ambulance follows its drive like a rail: the other lane, the verge - and when neither is free it stood
    // (and was put on along its way once nobody saw it). Now, stood six seconds where it would drive, out on the road,
    // it asks for a way from its pose to a pose on its own drive beyond what holds it - 18 m on, or the first free
    // place after that -, drives it with a bicycle model of its own size (wheelbase 3.3 m: backing, turning, over the
    // grass where the land lets it), people first (man_look), the guard as ever, and is on its drive again at the end.
    // The same on its way home from a scene. True: this step was the plan's.
    static inline const bool kNoPlan = std::getenv("VIBE_NO_PLAN") != nullptr;
    static constexpr float kPlanWb = 3.3f;
    bool plan_step(Amb& A) {
        if (!man || !space || kNoPlan) return false;
        Drive& D = A.drv;
        CarGeom g; g.wheelbase = kPlanWb; g.max_steer = 0.60f; g.hl = kHalfL; g.hw = kHalfW;
        const uint32_t key = key_of(A);
        if (A.man_ticket) {
            std::shared_ptr<const Plan> pl;
            const Manoeuvre::St st = man->poll(A.man_ticket, pl);
            A.speed = 0.0f; publish(A);
            if (st == Manoeuvre::St::Wait) return true;
            A.man_ticket = 0;
            if (st == Manoeuvre::St::Done && pl) {
                const glm::vec2 f = fwd_of(A.yaw);
                A.rear = A.pos - glm::vec3(f.x, 0.0f, f.y) * (kPlanWb * 0.5f); A.steer = 0.0f;
                A.man.begin(pl); A.man_blocked = false; A.man_wait = 0.0f; man->show(key, pl, true); ++n_planned;
            } else { A.man_cool = 20.0f; ++A.man_fail; }
            return true;
        }
        if (A.man.on) {
            const float sp0 = std::abs(A.speed);
            const ManLook lk = man_look(*space, box_of(A), A.man, sp0);
            A.man_wait = (lk.held_still && sp0 < 0.2f) ? A.man_wait + kDt : std::max(0.0f, A.man_wait - kDt);
            const ManCmd m = man_step(A.man, xz(A.pos), A.yaw, sp0, g, A.man_blocked, kDt);
            if (m.done || m.failed || A.man_wait > 4.0f) {
                man->show(key, nullptr); A.man.end(); A.speed = 0.0f; A.man_blocked = false;
                if (m.done) {
                    // (on its drive again: the place on it nearest where it is, from where it left it on)
                    float best = 1e9f, bx = D.at;
                    for (float x = D.at; x < std::min(D.at + 90.0f, D.length()); x += 0.5f) { const float d2 = glm::distance(xz(D.point(x)), xz(A.pos)); if (d2 < best) { best = d2; bx = x; } }
                    D.at = bx; A.lat = A.lat_to = 0.0f; A.lat_slope = 0.0f; A.held = 0.0f; A.man_fail = 0; A.man_cool = 2.0f;
                } else { A.man_cool = 2.0f; ++A.man_fail; A.held = 6.1f; }      // (asked again from where it is)
                publish(A);
                return true;
            }
            const glm::vec3 p0 = A.pos, r0 = A.rear; const float y0 = A.yaw, s0 = A.steer;
            const float vw = std::min(m.v, lk.cap);
            float sp = m.reverse != (A.speed < 0.0f) && sp0 > 0.05f ? 0.0f : sp0;
            sp = std::max(0.0f, sp + std::clamp(vw - sp, -kBrake * kDt, kAccel * kDt));
            A.steer += std::clamp(m.steer - A.steer, -1.5f * kDt, 1.5f * kDt);
            const float v = m.reverse ? -sp : sp;
            A.yaw = std::remainder(A.yaw + v / kPlanWb * std::tan(A.steer) * kDt, 6.2831853f);
            const glm::vec2 f = fwd_of(A.yaw);
            A.rear.x += f.x * v * kDt; A.rear.z += f.y * v * kDt;
            A.pos.x = A.rear.x + f.x * kPlanWb * 0.5f; A.pos.z = A.rear.z + f.y * kPlanWb * 0.5f;
            A.pos.y = gnd(A.pos); A.speed = v;
            const bool ok = space->may_move(box_of(A));
            space->note_blocked(key, !ok, kDt);
            if (!ok) { A.pos = p0; A.rear = r0; A.yaw = y0; A.steer = s0; A.speed = 0.0f; }
            A.man_blocked = !ok;
            publish(A);
            return true;
        }
        A.man_cool -= kDt;
        if (A.held <= 6.0f || A.man_cool > 0.0f || D.reverse || in_plot(A.pos) || D.length() - D.at < 30.0f || A.man_fail >= 4 || !man->may_build()) { if (A.held < 1.0f) A.man_fail = 0; return false; }
        A.man_cool = 5.0f;
        auto G = std::make_shared<PlanGrid>();
        const glm::vec3 mp = D.point(D.at + 14.0f);
        G->reset(xz(mp), 40.0f, 0.4f, kSurfNoGo);
        int nth = 0;
        for (float x = std::max(D.at - 50.0f, 0.0f); x <= std::min(D.at + 80.0f, D.length()); x += 1.2f, ++nth) {
            glm::vec2 q; float y = 0.0f;
            if (!way_at(D, x, -1.9f, q, y)) continue;      // (its drive is its lane: the road's middle is a lane's half to its left)
            if (nth % 5 == 0) { G->lay_disc(q, 26.5f, kSurfRough); G->lay_disc(q, 15.5f, kSurfGrass); }
            G->lay_disc(q, 6.9f, kSurfVerge);
            G->lay_disc(q, 5.5f, kSurfRoad);
        }
        paint_land(*G, man->land(), A.pos.y);
        G->block_space(*space, key, A.pos.y);
        G->free_box(xz(A.pos), A.yaw, kHalfL + 0.2f, kHalfW + 0.1f);
        G->finish();
        for (float more : { 18.0f, 24.0f, 32.0f, 42.0f, 55.0f }) {
            glm::vec2 q; float y = 0.0f;
            if (D.at + more > D.length() - 2.0f || !way_at(D, D.at + more, 0.0f, q, y)) break;
            const CarPose goal{ q, y };
            if (!G->free(goal, g, 0.25f)) continue;
            PlanRequest rq; rq.car = g; rq.start = CarPose{ xz(A.pos), A.yaw }; rq.goal = goal; rq.max_nodes = 16000;
            A.man_ticket = man->ask(G, rq);
            if (man->logging()) { char b[200]; std::snprintf(b, sizeof(b), "[plan] %s at (%.1f, %.1f) asks a way round what stands to (%.1f, %.1f), %.0f m on: ticket %d", VehicleSpace::name(key).c_str(), double(A.pos.x), double(A.pos.z), double(q.x), double(q.y), double(more), A.man_ticket); man->say(b); }
            return true;
        }
        A.man_cool = 20.0f;
        return false;
    }

    void drive_step(Amb& A) {
        Drive& D = A.drv;
        if (D.p.size() < 2) { A.speed = 0.0f; return; }
        if (plan_step(A)) return;
        float vmax = D.limit(D.at + std::max(A.speed, 0.0f) * 0.5f);
        const float v0 = std::abs(A.speed);
        // (round 6: NOT ON A CALL it reads the one list of closed lanes - VehicleSpace::closures - as everybody: a lane
        //  closed 40-250 m on its drive, it stops there in good time and waits for the road to open, instead of driving
        //  up to the queue. With its siren on it drives up to whatever it is.)
        if (space && !D.reverse && !unit_of(A).siren) {
            if ((A.cl_look -= kDt) <= 0.0f) {
                A.cl_look = 0.5f; A.cl_ahead = false;
                if (!space->closures().empty() && !in_plot(A.pos))
                    for (float x = D.at + 40.0f; x < std::min(D.at + 250.0f, D.length() - 2.0f); x += 4.0f) {
                        const glm::vec3 p = D.point(x), q = D.point(x + 2.0f);
                        const glm::vec2 d = xz(q) - xz(p);
                        if (glm::dot(d, d) > 1e-4f && space->closed_at(xz(p), glm::normalize(d))) { A.cl_ahead = true; break; }
                    }
            }
            if (A.cl_ahead) vmax = 0.0f;
        } else A.cl_ahead = false;
        bool follows = false;
        if (space) {
            const VBox me = box_of(A);
            auto skip_now = [&](const VBox& o) { return vs_gap(me, o) < 0.0f; };      // (what it is in already: the guard lets it out of that)
            const float range = std::min(14.0f + v0 * 2.0f + v0 * v0 / (2.0f * kBrake), 150.0f);
            const VehicleSpace::Hit h = space->sweep(me, [&](float d, glm::vec2& c, float& y) {
                return way_at(D, D.at + d, A.lat + (A.lat_to - A.lat) * std::clamp(d / 12.0f, 0.0f, 1.0f), c, y); }, range, 1.0f, 0.0f, skip_now, 0.5f);
            if (h.hit) {
                if (unit_of(A).siren) space->mark_in_way(h.key);      // (it clears out instead of holding for the siren)
                const float vf = follow_speed(h.d, h.v_along, 0.9f, kBrake, 1.2f);
                if (vf < vmax) { vmax = vf; follows = true; }
            }
            const bool may_pass = unit_of(A).siren && !D.reverse && !in_plot(A.pos) && D.length() - D.at > 50.0f;
            if (may_pass && A.lat_to == 0.0f && h.hit && h.d < 70.0f && h.v_along < 0.6f * std::max(D.limit(D.at), 8.0f)) {
                const float pass_len = h.d + 2.0f * kHalfL + 25.0f;
                const float secs = pass_len / std::max(v0 + 4.0f, 9.0f) + 2.0f;          // (what comes the other way, swept over the time passing takes)
                for (float lat : { -1.25f, -3.8f }) {
                    const VehicleSpace::Hit hp = space->sweep(me, [&](float d, glm::vec2& c, float& y) {
                        return way_at(D, D.at + d, lat * std::clamp(d / 10.0f, 0.3f, 1.0f), c, y); }, pass_len, 1.0f, secs, skip_now, 0.0f);
                    if (!hp.hit) { A.lat_to = lat; break; }
                }
            }
            // THE VERGE: held up by something that stands, the middle and the other lane taken.
            A.verge_t -= kDt;
            const bool may_verge = unit_of(A).siren && !D.reverse && !in_plot(A.pos);
            // (decided while it still rolls up to the queue - a second and a half of "it stands, and there is no
            //  room on the road" - so that it swings out with way on, not from a standstill a metre behind the last car)
            const bool jam = may_verge && A.lat_to == 0.0f && h.hit && h.d < 70.0f && std::abs(h.v_along) < 0.5f;
            A.jam_t = jam ? A.jam_t + kDt : 0.0f;
            if (jam && A.jam_t > 1.5f && A.verge_t <= 0.0f) {
                A.verge_t = 0.5f;
                const float len = h.d + 2.0f * kHalfL + 25.0f;
                for (float lat : { kVergeR, kVergeL }) {
                    if (!verge_open(D, D.at, 160.0f, lat, true)) continue;      // (well past a long queue: it does not start along a verge that ends in a wall)
                    const VehicleSpace::Hit hp = space->sweep(me, [&](float d, glm::vec2& c, float& y) {
                        return way_at(D, D.at + d, lat * std::clamp(d / 10.0f, 0.3f, 1.0f), c, y); }, len, 1.0f, 0.0f, skip_now, 0.0f);
                    if (!hp.hit) { A.lat_to = lat; A.verge_end = false; break; }
                }
            }
            if (A.lat_to != 0.0f) {
                // (back in once its own lane is clear from beside it to well ahead)
                const VehicleSpace::Hit hb = space->sweep(me, [&](float d, glm::vec2& c, float& y) { return way_at(D, D.at + d, 0.0f, c, y); },
                                                          10.0f + v0 * 1.2f, 1.0f, 0.0f, nullptr, -kHalfL);
                if (std::abs(A.lat_to) > kVergeOut) {
                    // on the verge: out there while its lane is taken beside it, siren or not - and only where the verge goes on
                    if (!hb.hit) { A.lat_to = 0.0f; A.verge_end = false; }
                    else if (A.verge_t <= 0.0f) { A.verge_t = 0.5f; A.verge_end = !verge_open(D, D.at + kHalfL, 14.0f + v0 * 1.5f, A.lat_to, false); }
                } else if (!hb.hit || !may_pass) A.lat_to = 0.0f;
            }
            if (A.verge_end && std::abs(A.lat_to) > kVergeOut) { vmax = 0.0f; follows = true; }
        } else A.lat_to = 0.0f;
        const float at0 = D.at, lat0 = A.lat, yaw0 = A.yaw;
        const glm::vec3 pos0 = A.pos;
        float v = v0;
        v = v < vmax ? std::min(vmax, v + kAccel * kDt) : std::max(vmax, v - kBrake * (follows ? 2.0f : 1.4f) * kDt);
        if (D.length() - D.at < 0.6f) v = std::min(v, 1.0f);
        // IT MOVES OVER BY STEERING (2026-12-04, npc/lane_shift.h - the why; until then `lat` went over at 0.4 .. 2 m/s
        // whatever its speed, the body turned at most 0.25 rad toward it: across the road faster than a van steers).
        // Standing close behind what it wants to pass, with no room to steer out: it backs four metres, straightening,
        // and pulls out from there (before, it went out sideways where it stood).
        const float slope0 = A.lat_slope;
        const float curv = shift_curvature(kPlanWb, 0.60f);
        A.shift_stall = (!D.reverse && v0 < 0.1f && vmax < 0.05f && std::abs(A.lat_to - A.lat) > 0.3f && A.back_m <= 0.0f) ? A.shift_stall + kDt : std::min(A.shift_stall, 0.0f) + (A.shift_stall < 0.0f ? kDt : 0.0f);
        if (A.shift_stall > 1.0f) { A.back_m = 4.0f; A.shift_stall = 0.0f; }
        const bool backing = A.back_m > 0.0f && !D.reverse;
        {
            LaneShift sh{ A.lat, A.lat_slope };
            if (backing) {
                const float ds = std::min({ 1.0f * kDt, A.back_m, D.at });
                D.at -= ds; A.back_m = ds > 1e-4f ? A.back_m - ds : 0.0f;
                sh.lat -= sh.slope * ds;
                sh.slope -= std::clamp(sh.slope, -curv * ds, curv * ds);
                v = A.back_m > 0.0f ? ds / kDt : 0.0f;
            } else {
                D.at = std::min(D.at + std::max(v, follows ? 0.0f : 0.25f) * kDt, D.length());
                lane_shift_step(sh, A.lat_to, D.at - at0, curv);
            }
            A.lat = sh.lat; A.lat_slope = sh.slope;
        }
        glm::vec2 c; float want = A.yaw;
        way_at(D, D.at, A.lat, c, want);
        const bool jumped = glm::distance(xz(A.pos), c) > 3.0f;
        const glm::vec2 axle0 = A.axle; const bool axle_ok0 = A.axle_ok;
        A.pos = glm::vec3(c.x, D.point(D.at).y, c.y);
        if (std::abs(A.lat) > 2.6f) {            // (off the asphalt: on the ground there is)
            const float k = std::clamp((std::abs(A.lat) - 2.6f) / 1.5f, 0.0f, 1.0f);
            A.pos.y += (gnd(A.pos) - A.pos.y) * k;
        }
        {
            // (turned a little toward where it moves across: out to pass, back in)
            // ITS HEADING FOLLOWS (npc/lane_shift.h drag_rear): driving forward the rear axle is pulled after the middle
            // and the body points along the two - no speed across it; backing, the way's own heading, eased.
            want += std::atan(A.lat_slope);          // (the way it really moves: along its way and across it)
            if (D.reverse || backing) {
                const float dy = std::remainder(want - A.yaw, 6.2831853f);
                A.yaw = std::remainder(A.yaw + dy * std::min(1.0f, kDt * 8.0f), 6.2831853f);
                A.axle_ok = false;
            } else {
                if (jumped) A.yaw = want;
                A.yaw = drag_rear(c, A.axle, kPlanWb * 0.5f, A.yaw, jumped || !A.axle_ok);
                A.axle_ok = true;
            }
        }
        A.speed = (D.reverse != backing) ? -v : v;
        if (D.done()) A.speed = 0.0f;
        if (space) {
            const VBox to = box_of(A);
            const bool ok = space->may_move(to);
            space->note_blocked(key_of(A), !ok, kDt);
            if (!ok) { D.at = at0; A.pos = pos0; A.yaw = yaw0; A.lat = lat0; A.lat_slope = slope0; A.speed = 0.0f; A.axle = axle0; A.axle_ok = axle_ok0; if (backing) { A.back_m = 0.0f; A.shift_stall = -3.0f; } }
            publish(A);
            // (stood for long where it would drive, and nobody can see it: on along its way where there is room)
            A.held = std::abs(A.speed) < 0.2f && !D.done() ? A.held + kDt : 0.0f;
            if (A.held > 30.0f && !space->seen(A.pos, 350.0f)) {
                for (float x = D.at + 12.0f; x < D.length() - 2.0f; x += 4.0f) {
                    glm::vec2 q; float y = 0.0f;
                    way_at(D, x, 0.0f, q, y);
                    const glm::vec3 p(q.x, D.point(x).y, q.y);
                    if (space->seen(p, 350.0f) || !space->free(vs_box(key_of(A), p, y, kHalfL, kHalfW), 0.6f)) continue;
                    D.at = x; A.pos = p; A.yaw = y; A.lat = A.lat_to = 0.0f; A.lat_slope = 0.0f; A.held = 0.0f;
                    publish(A);
                    break;
                }
            }
        }
    }

    void set_phase(Amb& A, Phase p) { A.phase = p; A.t = 0.0f; }

    void step_amb(Amb& A) {
        if (A.taken > 0.0f) {           // (a players' car now - Medic::take: out of the world until a new one stands in the bay)
            A.taken -= kDt; A.speed = 0.0f; hide_crew(A);
            A.pos = glm::vec3(9.0e5f, -20000.0f, 9.0e5f);
            if (A.taken <= 0.0f && space && !space->free(vs_box(key_of(A), glm::vec3(site.bays[size_t(A.bay)]), site.bays[size_t(A.bay)].w, kHalfL, kHalfW), 0.3f)) A.taken = 2.0f;      // (its bay not free just now: a little later)
            if (A.taken <= 0.0f) { const glm::vec4 b = site.bays[size_t(A.bay)]; A.pos = glm::vec3(b); A.yaw = b.w; A.case_id = 0; A.loaded = false; A.next.clear(); set_phase(A, Phase::Ready); }
            return;
        }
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
                if (A.stranded) {                    // (no legal way home: it stands at the end of the road it could reach until nobody sees it, then is back in its bay)
                    A.speed = 0.0f;
                    if (!space || !space->seen(A.pos, 350.0f)) {
                        const glm::vec4 b = site.bays[size_t(A.bay)];
                        A.pos = glm::vec3(b); A.yaw = b.w; A.loaded = false; A.case_id = 0; A.stranded = false; A.next.clear();
                        hide_crew(A); set_phase(A, Phase::Ready);
                    }
                    break;
                }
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
        return A.taken <= 0.0f && (A.phase == Phase::Ready || (A.phase == Phase::Home && !A.loaded && A.case_id == 0));
    }

    void dispatch() {
        for (Case& c : cases) {
            if (!c.open || c.amb >= 0) continue;
            // (the free ones nearest first; one with no legal way there hands the case on to the next - 2026-12-01)
            std::vector<std::pair<float, int>> cand;
            for (size_t k = 0; k < amb.size(); ++k)
                if (free_for_case(amb[k])) cand.push_back({ glm::distance(xz(amb[k].pos), xz(c.pos)), int(k) });
            if (cand.empty()) return;                       // (nobody free: it waits)
            std::sort(cand.begin(), cand.end());
            int best = -1;
            for (const auto& [d, k] : cand) if (plan_out(amb[size_t(k)], c.pos)) { best = k; break; }
            if (best < 0) { c.open = false; continue; }     // (no legal way there for any of them: given up - the road graph logged it)
            Amb& A = amb[size_t(best)];
            A.stranded = false;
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
void Medic::set_solid(std::function<bool(glm::vec3, float)> s) { d_->solid = std::move(s); }
void Medic::set_planner(Manoeuvre* planner) { d_->man = planner; }
int  Medic::planned() const { return d_->man ? d_->n_planned : 0; }
void Medic::set_space(VehicleSpace* space) {
    if (d_->space && d_->space != space) d_->space->drop_system(VSys::Medic);
    d_->space = space;
}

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

// TAKEN BY A PLAYER (2026-12-01, "drive every car"): ambulance k that stands or barely rolls (in its bay, at
// a case, under the canopy) is a players' car now. Its case, if it had one, goes back to the dispatcher (the
// nearest free ambulance takes it); the crew is gone with it. Out of the service kTakenFor seconds, then a
// new one stands ready in its bay. While out it is far under the world (its view hidden on every machine).
bool Medic::can_take(int k) const {
    if (d_->replica || k < 0 || size_t(k) >= d_->amb.size()) return false;
    const Amb& A = d_->amb[size_t(k)];
    return A.taken <= 0.0f && std::abs(A.speed) <= kTakeSpeed;
}
bool Medic::take(int k) {
    if (!can_take(k)) return false;
    Amb& A = d_->amb[size_t(k)];
    if (A.case_id) if (Case* c = d_->case_of(A.case_id)) { if (c->open) c->amb = -1; }
    A.case_id = 0; A.loaded = false; A.next.clear(); A.drv = Drive();
    d_->hide_crew(A);
    d_->set_phase(A, Phase::Ready);
    A.taken = kTakenFor; A.speed = 0.0f;
    A.pos = glm::vec3(9.0e5f, -20000.0f, 9.0e5f);
    return true;
}

void Medic::update(float dt) {
    if (d_->replica) { d_->since += dt; return; }
    d_->acc += dt;
    while (d_->acc >= kDt) {
        d_->acc -= kDt;
        d_->before.clear();
        for (const Amb& A : d_->amb) d_->before.push_back(d_->unit_of(A));
        d_->dispatch();
        for (const Amb& A : d_->amb) d_->publish(A);          // (where each stands now: npc/vehicle_space.h)
        if (d_->space) { d_->space->clear_marks(); std::vector<std::pair<uint32_t, uint32_t>> as; d_->space->take_asides(200000u, 300000u, as); }      // (the paramedics are not asked to step aside: they work)             // (what is in a siren's way: marked anew this step - drive_step)
        for (Amb& A : d_->amb) d_->step_amb(A);
        for (const Amb& A : d_->amb) d_->publish(A);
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
int  Medic::ready() const { int n = 0; for (const Amb& A : d_->amb) n += A.phase == Phase::Ready && A.taken <= 0.0f; return n; }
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
