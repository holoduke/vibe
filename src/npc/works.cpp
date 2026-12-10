// The road works (npc/works.h): the job queue, the teams' story, their drives.
#include "npc/works.h"
#include "npc/lane_shift.h"
#include "npc/manoeuvre.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace vibe::npc {

// ====================================================================================================
// THE JOB QUEUE
// ====================================================================================================
uint32_t WorksQueue::report(glm::vec3 pos, float radius, int road_class, uint32_t hole) {
    for (WorksJob& j : jobs_)
        if ((j.state == WorksJob::Waiting || j.state == WorksJob::Assigned) && glm::distance(glm::vec2(j.pos.x, j.pos.z), glm::vec2(pos.x, pos.z)) < kMerge + std::max(j.radius, radius)) {
            // (a second hole beside one being dealt with: one job, big enough for both - while nobody works on it yet)
            if (j.state == WorksJob::Waiting && radius > j.radius) { j.radius = radius; j.pos = pos; if (hole) j.hole = hole; }
            j.road_class = uint8_t(std::max(int(j.road_class), road_class));
            return j.id;
        }
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const WorksJob& j) { return j.state == WorksJob::Done || j.state == WorksJob::Dropped; }), jobs_.end());
    if (int(jobs_.size()) >= kMax) return 0;
    WorksJob j;
    j.id = next_id_++; j.hole = hole; j.pos = pos; j.radius = radius; j.road_class = uint8_t(std::clamp(road_class, 1, 3));
    jobs_.push_back(j);
    return j.id;
}
void WorksQueue::set_queue(uint32_t id, int vehicles) { if (WorksJob* j = find(id)) j->queue = uint16_t(std::clamp(vehicles, 0, 60000)); }
void WorksQueue::tick(float dt) {
    for (WorksJob& j : jobs_) if (j.state == WorksJob::Waiting || j.state == WorksJob::Assigned) { j.age += dt; j.hold = std::max(0.0f, j.hold - dt); }
}
WorksJob* WorksQueue::next(glm::vec3 from) {
    WorksJob* best = nullptr; float bw = -1.0f, bd = 0.0f;
    for (WorksJob& j : jobs_) {
        if (j.state != WorksJob::Waiting || j.hold > 0.0f) continue;
        const float w = works_priority(j), d = glm::distance(glm::vec2(j.pos.x, j.pos.z), glm::vec2(from.x, from.z));
        if (!best || w > bw + 1e-3f || (std::abs(w - bw) <= 1e-3f && d < bd)) { best = &j; bw = w; bd = d; }
    }
    return best;
}
WorksJob* WorksQueue::find(uint32_t id) { for (WorksJob& j : jobs_) if (j.id == id) return &j; return nullptr; }
const WorksJob* WorksQueue::find(uint32_t id) const { for (const WorksJob& j : jobs_) if (j.id == id) return &j; return nullptr; }
void WorksQueue::assign(uint32_t id, int team) { if (WorksJob* j = find(id)) { j->state = WorksJob::Assigned; j->team = team; } }
void WorksQueue::done(uint32_t id) { if (WorksJob* j = find(id)) { j->state = WorksJob::Done; j->team = -1; } }
void WorksQueue::put_back(uint32_t id, float hold) { if (WorksJob* j = find(id)) { j->state = WorksJob::Waiting; j->team = -1; j->hold = hold; } }
void WorksQueue::drop(uint32_t id) { if (WorksJob* j = find(id)) { j->state = WorksJob::Dropped; j->team = -1; } }
int WorksQueue::waiting() const { int n = 0; for (const WorksJob& j : jobs_) n += j.state == WorksJob::Waiting; return n; }
int WorksQueue::open() const { int n = 0; for (const WorksJob& j : jobs_) n += j.state == WorksJob::Waiting || j.state == WorksJob::Assigned; return n; }

// ====================================================================================================
// THE TEAMS
// ====================================================================================================
namespace {

constexpr float kDt = 0.1f;
constexpr float kBrake = 3.0f, kLatAcc = 2.2f, kYardV = 3.5f;
constexpr float kStuck = 90.0f, kStuckSeen = 240.0f;
constexpr float kTwoPi = 6.2831853f;
// (half length, half width, wheelbase, the most on the road, speeding up, the turning circle's radius)
struct Dim { float hl, hw, wb, vmax, acc, turn_r; };
constexpr int kTowV = Works::kVehicles;            // (2026-12-05: the recovery truck's row - its own vehicles are not a team's)
constexpr Dim kDim[Works::kVehicles + 1] = {
    { 3.20f, 1.02f, 3.6f, 13.0f, 0.9f, 7.0f },     // the tipper (car_kinds.h kTipper)
    { 2.25f, 0.92f, 2.9f, 6.0f, 0.6f, 4.6f },      // the roller: 22 km/h at most
    { 2.70f, 1.02f, 3.1f, 14.0f, 1.6f, 5.6f },     // the crew's pickup
    { 4.40f, 1.18f, 3.6f, 14.0f, 1.1f, 8.0f },     // the recovery truck (car_kinds.h kTow): from its bumper (3.0 m before its middle) to its bed's tail (5.8 m behind)
};
// (the outline's middle that far behind the vehicle's: the recovery truck's bed overhangs its tail)
constexpr float kBack[Works::kVehicles + 1] = { 0.0f, 0.0f, 0.0f, 1.40f };
constexpr float kTowFront = 3.0f;                   // (its bumper before its middle)
// Where each stops before the hole: metres from the foot of its rim, back along the lane.
constexpr float kStopBack[Works::kVehicles] = { 24.0f, 38.0f, 50.0f };

float yaw_of(glm::vec2 f) { return std::atan2(f.x, -f.y); }
glm::vec2 fwd_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
glm::vec2 norm_or(glm::vec2 v, glm::vec2 d) { const float l = glm::length(v); return l > 1e-4f ? v / l : d; }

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
        return glm::mix(p[i - 1], p[i], (x - s[i - 1]) / std::max(s[i] - s[i - 1], 1e-4f));
    }
    float limit(float x) const {
        if (vlim.empty() || x >= s.back()) return 0.0f;
        const size_t i = size_t(std::upper_bound(s.begin(), s.end(), x) - s.begin());
        if (i == 0) return vlim.front();
        return glm::mix(vlim[i - 1], vlim[i], (x - s[i - 1]) / std::max(s[i] - s[i - 1], 1e-4f));
    }
    glm::vec2 dir(float x) const { return norm_or(xz(point(x + 1.5f)) - xz(point(x - 1.5f)), glm::vec2(0.0f, -1.0f)); }
};

// The drive's point x metres on, `lat` metres right of it, and the way the vehicle faces there.
void way_at(const Drive& D, float x, float lat, glm::vec2& c, float& yaw) {
    const glm::vec2 f = D.dir(x);
    c = xz(D.point(x)) + glm::vec2(-f.y, f.x) * lat;
    yaw = D.reverse ? yaw_of(-f) : yaw_of(f);
}

// Every corner of a polyline rounded to a radius (as far as the two legs allow).
std::vector<glm::vec3> fillet(const std::vector<glm::vec3>& in, float r) {
    if (in.size() < 3) return in;
    std::vector<glm::vec3> out{ in.front() };
    for (size_t i = 1; i + 1 < in.size(); ++i) {
        const glm::vec3 a = out.back(), b = in[i], c = in[i + 1];
        const glm::vec2 u = xz(b) - xz(a), v = xz(c) - xz(b);
        const float lu = glm::length(u), lv = glm::length(v);
        if (lu < 0.3f || lv < 0.3f) { out.push_back(b); continue; }
        const float cs = std::clamp(glm::dot(u, v) / (lu * lv), -1.0f, 1.0f), th = std::acos(cs);
        if (th < 0.12f) { out.push_back(b); continue; }
        const float d = std::min({ r * std::tan(0.5f * th), 0.9f * lu, 0.48f * lv });
        const glm::vec3 p0 = b + (a - b) * (d / lu), p2 = b + (c - b) * (d / lv);
        const int n = std::max(3, int(th / 0.2f));
        for (int k = 0; k <= n; ++k) { const float t = float(k) / float(n); out.push_back((1.0f - t) * (1.0f - t) * p0 + 2.0f * t * (1.0f - t) * b + t * t * p2); }
    }
    out.push_back(in.back());
    return out;
}

// Points no further apart than 2.5 m, a little smoothing, the speed each point allows (the bend, the yard, the cap)
// and a braking curve back from every slower point and from the end (npc/quarry.cpp make_drive).
Drive make_drive(const std::vector<glm::vec3>& raw, float cap, const glm::vec4& yard, bool reverse = false) {
    Drive d; d.reverse = reverse;
    if (raw.size() < 2) { d.p = raw; d.s.assign(raw.size(), 0.0f); d.vlim.assign(raw.size(), 0.0f); return d; }
    std::vector<glm::vec3> q{ raw.front() };
    for (size_t i = 1; i < raw.size(); ++i) {
        const glm::vec3 a = raw[i - 1], b = raw[i];
        const float L = glm::distance(xz(a), xz(b));
        if (L < 0.05f) continue;
        const int n = std::max(1, int(std::ceil(L / 2.5f)));
        for (int k = 1; k <= n; ++k) q.push_back(glm::mix(a, b, float(k) / float(n)));
    }
    if (q.size() < 2) q.push_back(raw.back() + glm::vec3(0.01f, 0.0f, 0.0f));
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<glm::vec3> r = q;
        for (size_t i = 1; i + 1 < q.size(); ++i) r[i] = (q[i - 1] + q[i] + q[i + 1]) / 3.0f;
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
        if (P.x > yard.x - 8.0f && P.x < yard.z + 8.0f && P.z > yard.y - 8.0f && P.z < yard.w + 8.0f) d.vlim[i] = std::min(d.vlim[i], kYardV);
        d.vlim[i] = std::max(d.vlim[i], reverse ? 1.0f : 1.6f);
    }
    d.vlim.back() = 0.0f;
    for (size_t i = q.size() - 1; i-- > 0;)
        d.vlim[i] = std::min(d.vlim[i], std::sqrt(d.vlim[i + 1] * d.vlim[i + 1] + 2.0f * kBrake * (d.s[i + 1] - d.s[i])));
    return d;
}

struct Veh {
    glm::vec3 pos{0.0f};
    float yaw = 0.0f, speed = 0.0f;
    // (2026-12-05) BESIDE ITS WAY: metres right of its drive (npc/lane_shift.h - by steering), where it is going
    // (passing a queue with its siren on: the other lane), the siren itself (the others make way); its stop
    float lat = 0.0f, lat_to = 0.0f, lat_slope = 0.0f;
    bool  siren = false;
    glm::vec3 goal{0.0f}; bool has_goal = false;
    float gone = 0.0f;            // (taken by a player: seconds until a new one stands in its bay)
    int   replans = 0;            // (its way to its place at a job planned again, since the job was given)
    Drive drv;
    std::vector<Drive> next;
    glm::vec2 axle{0.0f}; bool axle_ok = false;
    float held = 0.0f, pause = 0.0f;
    float ppl_held = 0.0f, ppl_look = 0.0f, ppl_cap = 1e9f;
    float load = 0.0f, tip = 0.0f, bend = 0.0f;
    bool  beacon = false, parked = true;
    int   bay = 0;
    bool  arrived = false;        // at its place at the job
    bool  homing = false;         // on its way to its bay
    float wait = 0.0f;            // (the depot: seconds before it sets out; loading)
    bool  idle() const { return drv.done() && next.empty(); }
};

struct Walker {
    bool shown = false;
    glm::vec3 pos{0.0f};
    float yaw = 0.0f, speed = 0.0f;
    Pose pose = Pose::Stand;
    uint8_t tool = 0;
    std::vector<glm::vec3> way;      // points still to walk to
    int   task = 0;                  // (the team's script: what he does at the end of his way)
    float t = 0.0f;
    int   k = 0;
    bool  there() const { return way.empty(); }
};

struct Team {
    Works::Phase phase = Works::Phase::Ready;
    uint32_t job = 0, hole_id = 0;
    glm::vec3 hole{0.0f}; float radius = 0.0f;
    float fill = 0.0f; int fill_said = 0;
    float t = 0.0f;                  // seconds in this phase
    Veh   car[Works::kVehicles];
    Walker crew[Works::kCrew];
    uint16_t cones = 0;
    glm::vec3 cone[Works::kCones];
    int   n_cones = 0;
    // the job's frame: the lane's middle abreast of the hole, the way the lane runs, its right
    glm::vec2 L{0.0f}, a{0.0f, -1.0f}, r{1.0f, 0.0f};
    float lh = 0.0f;                 // the hole's middle, metres right of the lane's middle
    int   sub = 0;
    int   roll_k = 0;
};

// THE RECOVERY TRUCKS (2026-12-05): a wreck to take away, and a truck's own story (npc/works.h Tow).
struct TowJob {
    enum State : uint8_t { Waiting = 0, Assigned = 1, Done = 2, Dropped = 3 };
    uint32_t id = 0, wreck = 0;
    glm::vec3 pos{0.0f}; float yaw = 0.0f, hl = 2.35f, hw = 1.0f; uint8_t look = 0;
    State state = Waiting; int truck = -1;
    float age = 0.0f, hold = 0.0f, since = 0.0f;      // (since: seconds since it was last reported - a wreck no longer told of is gone)
};
struct TowT {
    Works::TowPhase phase = Works::TowPhase::Ready;
    uint32_t job = 0, wreck = 0;
    Veh   v;
    float bed = 0.0f, t = 0.0f;
    bool  carrying = false, flip = false, beyond = true, taken_said = false;
    uint8_t look = 0; float whl = 2.35f;
    glm::vec3 w0{0.0f}; float wyaw0 = 0.0f;           // the wreck where it stood
    glm::vec3 wpos{0.0f}; float wyaw = 0.0f, wpitch = 0.0f;
    float winch = 0.0f;                               // 0 .. 1: dragged to the bed's foot (0 .. kFoot), then up it
    glm::vec2 a{0.0f, -1.0f};                         // the lane's way at the wreck (the truck drives it)
    glm::vec3 back_to{0.0f};                          // where its middle stands to take the wreck
    glm::vec4 bay{0.0f}; int set = 0; float set_held = 0.0f;      // (the tow yard: the bay its wreck goes to, the unloading's step, how long the roll has been held up)
};
constexpr float kFoot = 0.3f;

}  // namespace

struct Works::Impl {
    WorksSite site; bool site_ok = false;
    RoadGraph roads;
    std::function<float(float, float)> ground;
    VehicleSpace* space = nullptr;
    WorksQueue queue;
    std::vector<Team> teams;
    std::vector<Patch> patch;
    std::vector<Event> events;
    std::string log;
    float pace = 1.0f, acc = 0.0f;
    int   n_repaired = 0, n_gave_up = 0;
    std::vector<Unit> before;
    // replica
    bool  replica = false;
    std::vector<Unit> snap_a, snap_b;
    std::vector<Tow> tows_before, tsnap_a, tsnap_b;      // (the recovery trucks, as the units)
    float since = 0.0f, gap = 0.25f;

    void say(const char* fmt, ...) {
        char b[400];
        va_list ap; va_start(ap, fmt); std::vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
        log += "[works] "; log += b; log += '\n';
    }
    float gnd(glm::vec2 p, float fallback) const { return ground ? ground(p.x, p.y) : fallback; }
    glm::vec3 on_ground(glm::vec2 p, float fallback) const { return glm::vec3(p.x, gnd(p, fallback), p.y); }

    // ---- keys in the one space
    uint32_t key_of(int t, int v) const { return v == kTowV ? vs_key(VSys::Works, 100u + uint32_t(t)) : vs_key(VSys::Works, uint32_t(t * 4 + v)); }
    uint32_t wreck_key(int i) const { return vs_key(VSys::Works, 120u + uint32_t(i)); }      // (the wreck on recovery truck i's winch)
    uint32_t cone_key(int t, int c) const { return vs_key(VSys::Works, 1000u + uint32_t(t * 16 + c)); }
    uint32_t man_key(int t, int c) const { return vs_key(VSys::People, 210000u + uint32_t(t * 4 + c)); }
    VBox box_of(int t, int v, const Veh& V) const {
        float hl = kDim[v].hl, back = kBack[v];
        if (v == kTowV) {      // (its bed slid back toward the wreck)
            const float rear = std::max(kDim[kTowV].hl * 2.0f - kTowFront, -Works::tow_bed(tows[size_t(t)].bed).tail_along + 0.1f);
            hl = 0.5f * (kTowFront + rear); back = 0.5f * (rear - kTowFront);
        }
        const glm::vec2 f = fwd_of(V.yaw);
        return vs_box(key_of(t, v), V.pos - glm::vec3(f.x, 0.0f, f.y) * back, V.yaw, hl, kDim[v].hw, V.speed, uint8_t((V.parked ? kVsParked : 0) | (V.siren && !V.parked ? kVsSiren : 0)));
    }
    void publish(int t) {
        if (!space) return;
        const Team& T = teams[size_t(t)];
        for (int v = 0; v < kVehicles; ++v) { if (T.car[v].gone > 0.0f) space->drop(key_of(t, v)); else space->put(box_of(t, v, T.car[v])); }
        for (int c = 0; c < kCrew; ++c) {
            const Walker& W = T.crew[c];
            if (W.shown) { VBox b = vs_box(man_key(t, c), W.pos, W.yaw, 0.22f, 0.22f, W.speed, kVsPerson); b.owner = key_of(t, Van); space->put(b); }
            else space->drop(man_key(t, c));
        }
        for (int c = 0; c < kCones; ++c) {
            if (T.cones & (1u << c)) space->put(vs_box(cone_key(t, c), T.cone[c], 0.0f, 0.2f, 0.2f, 0.0f, kVsParked));
            else space->drop(cone_key(t, c));
        }
    }

    // ---- ways
    std::vector<glm::vec3> by_road(glm::vec3 from, glm::vec3 to, bool* partial = nullptr) const {
        std::vector<glm::vec3> out;
        if (partial) *partial = false;
        if (roads.empty()) return out;
        const int a = roads.nearest(from), b = roads.nearest(to);
        std::vector<int> path; bool part = false;
        if (a < 0 || b < 0 || !roads.route_toward(a, b, path, part)) return out;
        if (partial) *partial = part;
        return roads.lane_points(path);
    }
    static void append_road(std::vector<glm::vec3>& w, const std::vector<glm::vec3>& r) {
        size_t k0 = 0;
        for (size_t i = 0; i + 1 < r.size() && i < 4; ++i)
            if (glm::distance(xz(r[i + 1]), xz(w.back())) < glm::distance(xz(r[i]), xz(w.back()))) k0 = i + 1;
        w.insert(w.end(), r.begin() + long(k0), r.end());
    }
    // the way into the yard from the gate (unit), and the driveway's point abreast of a bay
    glm::vec2 inward() const { return norm_or(glm::vec2(0.5f * (site.yard.x + site.yard.z), site.gate.z) - xz(site.gate), glm::vec2(1.0f, 0.0f)); }
    glm::vec3 abreast(const glm::vec4& bay) const {
        const glm::vec2 i = inward(), g = xz(site.gate), q = g + i * glm::dot(glm::vec2(bay.x, bay.z) - g, i);
        return glm::vec3(q.x, site.gate.y, q.y);
    }
    // out of its bay to the road outside the gate
    const glm::vec4& bay_of(const Veh& V) const { return V.bay >= 100 && !site.tow_bays.empty() ? site.tow_bays[size_t(V.bay - 100) % site.tow_bays.size()] : site.bays[size_t(V.bay) % site.bays.size()]; }      // (bay 100 + i: recovery truck i's)
    std::vector<glm::vec3> way_out(const Veh& V) const {
        const glm::vec4 b = bay_of(V);
        const glm::vec2 i = inward();
        const glm::vec3 d = abreast(b), in3(i.x, 0.0f, i.y);
        std::vector<glm::vec3> w{ V.pos, d, site.gate + in3 * 2.0f, site.gate, site.road };
        // (the corner onto the driveway is only rounded when the bay lies off it)
        return fillet(w, 5.5f);
    }
    // from the road in through the gate, past its bay; then (second) backing into it
    void way_in(const Veh& V, std::vector<glm::vec3>& fwd, std::vector<glm::vec3>& back) const {
        const glm::vec4 b = bay_of(V);
        const glm::vec2 i = inward();
        const glm::vec3 d = abreast(b), in3(i.x, 0.0f, i.y), bay(b.x, b.y, b.z);
        fwd = { site.road, site.gate, site.gate + in3 * 2.0f, d + in3 * 7.5f };
        back = fillet({ d + in3 * 7.5f, d, bay }, 5.0f);
    }
    Drive drive(const std::vector<glm::vec3>& w, float cap, bool reverse = false) const { return make_drive(w, cap, site.yard, reverse); }

    // A three-point turn where it stands (npc/quarry.cpp turn_legs, with the vehicle's own circle): forward with left
    // lock, back with right lock, forward with left lock - then it faces the other way.
    void turn_legs(int v, glm::vec3 pos, float yaw, std::vector<glm::vec3>& a, std::vector<glm::vec3>& b, std::vector<glm::vec3>& c) const {
        glm::vec2 p = xz(pos), h = fwd_of(yaw);
        auto left = [](glm::vec2 q) { return glm::vec2(q.y, -q.x); };
        const float R = kDim[v].turn_r;
        auto leg = [&](float deg, bool back, float straight) {
            std::vector<glm::vec3> pts{ on_ground(p, pos.y) };
            const float ds = 0.5f;
            float turned = 0.0f, run = 0.0f;
            while (turned < glm::radians(deg) || run < straight) {
                if (turned < glm::radians(deg)) { h = glm::normalize(h + left(h) * (ds / R)); turned += ds / R; }
                else run += ds;
                p += h * (back ? -ds : ds);
                pts.push_back(on_ground(p, pos.y));
            }
            return pts;
        };
        a = leg(65.0f, false, 0.0f);
        b = leg(75.0f, true, 0.0f);
        c = leg(40.0f, false, 2.0f);
    }
    // By road from where it is to `to` (then `tail`): straight on when the road's way there runs the way it faces, else
    // after a turn in the road. False: no way at all.
    bool plan_road(int v, Veh& V, glm::vec3 to, const std::vector<glm::vec3>& tail, bool* partial_out = nullptr) {
        bool partial = false;
        std::vector<glm::vec3> r = by_road(V.pos, to, &partial);
        if (partial_out) *partial_out = partial;
        if (r.size() < 2) return false;
        const glm::vec2 f = fwd_of(V.yaw);
        // (the road's first points that lie behind it are not driven back to: from the first one ahead of it)
        size_t i0 = 0;
        while (i0 + 1 < r.size() && i0 < 6 && glm::dot(xz(r[i0]) - xz(V.pos), f) < 2.0f) ++i0;
        const bool ahead = glm::dot(xz(r[i0]) - xz(V.pos), f) >= 2.0f && glm::dot(norm_or(xz(r[i0]) - xz(r[i0 > 0 ? i0 - 1 : 0]) + (i0 == 0 ? xz(r[1]) - xz(r[0]) : glm::vec2(0.0f)), f), f) > 0.2f;
        if (ahead) r.erase(r.begin(), r.begin() + long(i0));
        V.next.clear();
        if (ahead) {
            std::vector<glm::vec3> w{ V.pos };
            append_road(w, r);
            w.insert(w.end(), tail.begin(), tail.end());
            V.drv = drive(w, kDim[v].vmax);
        } else {
            std::vector<glm::vec3> a, b, c;
            turn_legs(v, V.pos, V.yaw, a, b, c);
            std::vector<glm::vec3> r2 = by_road(c.back(), to, &partial);
            if (r2.size() < 2) return false;
            append_road(c, r2);
            c.insert(c.end(), tail.begin(), tail.end());
            V.drv = drive(a, 2.2f);
            V.next.push_back(drive(b, 1.5f, true));
            V.next.push_back(drive(c, kDim[v].vmax));
        }
        V.parked = false; V.beacon = true; V.held = 0.0f; V.axle_ok = false;
        V.lat = V.lat_to = V.lat_slope = 0.0f; V.siren = false;      // (its new way begins where it stands; the siren is its caller's to give)
        return true;
    }
    void plan_home(int v, Veh& V) {
        std::vector<glm::vec3> fwd, back;
        way_in(V, fwd, back);
        std::vector<glm::vec3> tail(fwd.begin() + 1, fwd.end());
        if (!plan_road(v, V, site.road, tail)) {
            // (no way home from here: it waits where it is, and is put in its bay once nobody sees it - step_car)
            V.drv = Drive(); V.next.clear();
        } else V.next.push_back(drive(back, 1.5f, true));
        V.homing = true; V.arrived = false;
    }

    // THE TEAM'S OWN HOLE, FILLED LEVEL: it stays a hazard to everybody else until the roller is done and the cones are
    // in (the game keeps its record: nobody drives over fresh fill, or through the crew) - the team's vehicles go over it.
    bool own_hole(int t, const VBox& o) const {
        const Team& T = teams[size_t(t)];
        return vs_sys(o.key) == VSys::Hazard && T.job != 0 && T.fill >= 0.999f && glm::distance(o.c, xz(T.hole)) < T.radius + 2.0f;
    }
    // ---- one vehicle's step along its drive: the look ahead, people first, the guard
    // (2026-12-05, the owner: "there is no team fixing the road. saw dumptruck stuck in traffic". THE ROOT: a works
    //  vehicle on its way to a job followed whatever stood on its lane - the queue at the very hole it was sent to -
    //  and after four minutes gave that leg up and counted itself there, a hundred metres back in the queue; its beacon
    //  was never told to the one space of all vehicles, so nobody made way. Now a vehicle on its way to a job (and a
    //  recovery truck to a wreck) has its SIREN on in the space - the others move over and stop as for an ambulance -
    //  and PASSES what stands, as the ambulance does (medic.cpp drive_step): what it met is marked "in its way" (that
    //  one clears out instead of holding), and held up by something slow within 70 m it moves over by steering
    //  (npc/lane_shift.h) into the other lane - only where nothing comes down it for as long as passing takes - and
    //  back into its own once that is clear from beside it on. Never through anything: the guard as ever.)
    void drive_step(int t, int v, Veh& V) {
        Drive& D = V.drv;
        if (D.p.size() < 2) { V.speed = 0.0f; return; }
        const Dim& dm = kDim[v];
        const float v0 = std::abs(V.speed);
        float cap = D.reverse ? 1.5f : dm.vmax;
        // (the roller: 22 km/h is all it does - where nobody can see it, it is carried as fast as a lorry goes)
        float vmax = std::min(cap, D.limit(D.at + v0 * 0.5f));
        if (v == Roller && !D.reverse && D.limit(D.at + v0 * 0.5f) > 6.0f && space && !space->seen(V.pos, 450.0f)) vmax = std::min(12.0f, std::sqrt(2.0f * kBrake * std::max(D.length() - D.at, 0.0f)));
        bool follows = false;
        const VBox me = box_of(t, v, V);
        const bool siren = V.siren && !V.parked && !D.reverse;
        auto at_lat = [&](float lat_end, float ramp) {
            return [&, lat_end, ramp](float d, glm::vec2& c, float& y) {
                const float x = D.at + d;
                if (x > D.length() + 0.5f) return false;
                way_at(D, x, V.lat + (lat_end - V.lat) * std::clamp(d / ramp, 0.0f, 1.0f), c, y);
                c -= fwd_of(y) * kBack[v];
                return true; };
        };
        if (space) {
            if (!D.reverse) vmax = std::min(vmax, people_step(V.ppl_look, V.ppl_cap, V.ppl_held, *space, me, fwd_of(V.yaw), v0, kDt));
            const float range = std::min(10.0f + v0 * 2.0f + v0 * v0 / (2.0f * kBrake), 90.0f);
            auto skip = [&](const VBox& o) { return vs_gap(me, o) < 0.0f || (vs_sys(o.key) == VSys::Works && vs_index(o.key) >= 1000u) || (v != kTowV && own_hole(t, o)) || (v == kTowV && o.key == wreck_key(t)); };
            const VehicleSpace::Hit h = space->sweep(me, at_lat(V.lat_to, 12.0f), range, 1.0f, 0.0f, skip, 0.5f);
            if (h.hit) {
                if (siren) space->mark_in_way(h.key);
                const float vf = follow_speed(h.d, h.v_along, 1.4f, kBrake, 1.5f);
                if (vf < vmax) { vmax = vf; follows = true; }
            }
            // (a siren: one without its own slows to a crawl while one is near on its way - it has no shoulder to give in a coned lane)
            if (!D.reverse && !siren && space->siren_for(me, 100.0f, 6.0f) > 0.0f) vmax = std::min(vmax, 3.0f);
            // PASSING (the siren on): the other lane, where nothing comes down it for the time passing takes
            const bool may_pass = siren && D.length() - D.at > 25.0f;
            if (may_pass && V.lat_to == 0.0f && h.hit && h.d < 70.0f && h.v_along < 0.6f * std::max(D.limit(D.at), 8.0f)) {
                const float pass_len = h.d + 2.0f * dm.hl + 25.0f;
                const float secs = pass_len / std::max(v0 + 4.0f, 9.0f) + 2.0f;
                for (float lat : { -3.8f, -2.9f }) {
                    const VehicleSpace::Hit hp = space->sweep(me, at_lat(lat, 10.0f), pass_len, 1.0f, secs, skip, 0.0f);
                    if (!hp.hit) { V.lat_to = lat; break; }
                }
            }
            if (V.lat_to != 0.0f) {
                // (back in once its own lane is clear from beside it to well ahead)
                const VehicleSpace::Hit hb = space->sweep(me, at_lat(0.0f, 0.01f), 10.0f + v0 * 1.2f, 1.0f, 0.0f, skip, -dm.hl);
                if (!hb.hit) V.lat_to = 0.0f;
            }
        } else V.lat_to = 0.0f;
        if (D.reverse) V.lat_to = 0.0f;
        const float at0 = D.at, yaw0 = V.yaw, lat0 = V.lat, slope0 = V.lat_slope;
        const glm::vec3 pos0 = V.pos;
        const glm::vec2 axle0 = V.axle; const bool axle_ok0 = V.axle_ok;
        float sp = v0;
        sp = sp < vmax ? std::min(vmax, sp + dm.acc * kDt) : std::max(vmax, sp - kBrake * (follows ? 2.0f : 1.5f) * kDt);
        if (D.length() - D.at < 0.6f && vmax > 0.0f) sp = std::max(std::min(sp, 1.0f), 0.25f);
        D.at = std::min(D.at + sp * kDt, D.length());
        {
            LaneShift sh{ V.lat, V.lat_slope };
            lane_shift_step(sh, V.lat_to, D.at - at0, shift_curvature(dm.wb, 0.55f));
            V.lat = sh.lat; V.lat_slope = sh.slope;
        }
        glm::vec2 c; float want = V.yaw;
        way_at(D, D.at, V.lat, c, want);
        const glm::vec2 f = D.dir(D.at);
        const bool jumped = glm::distance(xz(V.pos), c) > 3.0f;
        V.pos = glm::vec3(c.x, D.point(D.at).y, c.y);
        if (std::abs(V.lat) > 2.6f && ground) { const float k = std::clamp((std::abs(V.lat) - 2.6f) / 1.5f, 0.0f, 1.0f); V.pos.y += (gnd(c, V.pos.y) - V.pos.y) * k; }      // (off the asphalt: on the ground there is)
        if (D.reverse) {
            const float wy = yaw_of(-f), dy = std::remainder(wy - V.yaw, kTwoPi);
            V.yaw = std::remainder(V.yaw + dy * std::min(1.0f, kDt * 6.0f), kTwoPi);
            V.axle_ok = false;
        } else {
            if (jumped) V.yaw = yaw_of(f);
            V.yaw = drag_rear(c, V.axle, dm.wb * 0.5f, V.yaw, jumped || !V.axle_ok);
            V.axle_ok = true;
        }
        V.speed = D.done() ? 0.0f : (D.reverse ? -sp : sp);
        if (space) {
            uint32_t blocker = 0;
            // what it may overlap - a cone of the works' own (the crew moves it), its own hole filled level (the roller goes
            // over it), the wreck on its own winch - is the guard's to skip: checked on the first blocker only, anything
            // else in the same outline (a queued car, somebody) was let through whenever the exempt box came first
            const bool ok = space->may_move(box_of(t, v, V), &blocker, [&](const VBox& o) {
                return (vs_sys(o.key) == VSys::Works && vs_index(o.key) >= 1000u) || (v != kTowV && own_hole(t, o)) || (v == kTowV && o.key == wreck_key(t));
            });
            space->note_blocked(key_of(t, v), !ok, kDt);
            if (!ok) { D.at = at0; V.pos = pos0; V.yaw = yaw0; V.speed = 0.0f; V.axle = axle0; V.axle_ok = axle_ok0; V.lat = lat0; V.lat_slope = slope0; }
        }
        // (the roller bends in its middle by what it turns)
        if (v == Roller) {
            const float rate = std::remainder(V.yaw - yaw0, kTwoPi) / kDt;
            const float wantb = std::abs(V.speed) > 0.2f ? std::clamp(std::atan(rate * dm.wb / V.speed), -0.55f, 0.55f) : V.bend;
            V.bend += (wantb - V.bend) * std::min(1.0f, kDt * 4.0f);
        }
        V.held = std::abs(V.speed) < 0.15f && !D.done() ? V.held + kDt : 0.0f;
    }
    // A drive that is to begin where the vehicle stands: from its place now (beside its way after a pass) - never a jump.
    static void start_from(Drive& D, const Veh& V, const glm::vec4& yard) {
        if (D.p.size() < 2 || glm::distance(xz(D.p.front()), xz(V.pos)) < 0.4f) return;
        std::vector<glm::vec3> w{ V.pos };
        size_t i0 = 0;
        while (i0 + 1 < D.p.size() && glm::distance(xz(D.p[i0]), xz(D.p.front())) < 2.0f) ++i0;
        w.insert(w.end(), D.p.begin() + long(i0), D.p.end());
        float cap = 0.0f; for (float x : D.vlim) cap = std::max(cap, x);
        D = make_drive(w, std::max(cap, 1.0f), yard, D.reverse);
    }
    // A vehicle's step: its drive, the next leg after a moment's pause; stuck for long, it gives the drive up (where
    // nobody sees it, it is put at the drive's end when that is free).
    void step_car(int t, int v, Veh& V) {
        if (V.parked) { V.speed = 0.0f; return; }
        if (V.drv.done()) {
            V.speed = 0.0f;
            if (!V.next.empty()) { if ((V.pause += kDt) > 0.8f) { V.drv = V.next.front(); V.next.erase(V.next.begin()); V.pause = 0.0f; V.axle_ok = false; start_from(V.drv, V, site.yard); V.lat = V.lat_to = V.lat_slope = 0.0f; } }
            else if (V.homing && V.drv.p.empty() && space && !space->seen(V.pos, 400.0f)) park_in_bay(t, v, V);
            return;
        }
        drive_step(t, v, V);
        const bool seen = !space || space->seen(V.pos, 400.0f);
        if (V.held > (seen ? kStuckSeen : kStuck)) {
            ++n_gave_up; V.held = 0.0f;
            if (!seen) {
                // (out of sight: on to where the whole way ends, when that is free)
                const Drive& E = V.next.empty() ? V.drv : V.next.back();
                Veh at = V; at.pos = E.p.back(); at.yaw = E.reverse ? yaw_of(-E.dir(E.length() - 1.0f)) : yaw_of(E.dir(E.length() - 1.0f));
                if (space->free(box_of(t, v, at), 0.3f)) { V.pos = at.pos; V.yaw = at.yaw; V.axle_ok = false; V.lat = V.lat_to = V.lat_slope = 0.0f; V.drv = Drive(); V.drv.p = { V.pos }; V.drv.s = { 0.0f }; V.drv.vlim = { 0.0f }; V.next.clear(); say("%s %d: its %s could not go on - put at its way's end, unseen", v == kTowV ? "recovery truck" : "team", t, v == Tipper ? "tipper" : v == Roller ? "roller" : v == Van ? "van" : "truck"); return; }
            }
            say("%s %d: its %s stood %s at (%.0f, %.0f) - it gives this leg up", v == kTowV ? "recovery truck" : "team", t, v == Tipper ? "tipper" : v == Roller ? "roller" : v == Van ? "van" : "truck", seen ? "four minutes" : "ninety seconds", double(V.pos.x), double(V.pos.z));
            V.drv.at = V.drv.length(); V.speed = 0.0f;
            if (V.homing) { V.next.clear(); V.drv = Drive(); }
        }
    }
    void park_in_bay(int t, int v, Veh& V) {
        const glm::vec4 b = bay_of(V);
        Veh at = V; at.pos = glm::vec3(b.x, b.y, b.z); at.yaw = b.w;
        if (space && !space->free(box_of(t, v, at), 0.2f) && glm::distance(xz(V.pos), xz(at.pos)) > 1.0f) return;
        V.pos = at.pos; V.yaw = at.yaw; V.speed = 0.0f; V.parked = true; V.beacon = false; V.siren = false; V.homing = false; V.arrived = false; V.axle_ok = false; V.lat = V.lat_to = V.lat_slope = 0.0f;
        V.drv = Drive(); V.next.clear(); V.bend = 0.0f;
        if (v == Tipper) V.wait = 20.0f;       // (a new load)
    }

    // ---- the crew on foot
    void walk(Walker& W, float dt) {
        if (!W.shown) { W.speed = 0.0f; return; }
        if (W.way.empty()) { W.speed = 0.0f; if (W.pose == Pose::Walk) W.pose = Pose::Stand; return; }
        const float v = 1.5f * std::min(pace, 2.0f);
        glm::vec2 d = xz(W.way.front()) - xz(W.pos);
        const float l = glm::length(d);
        if (l < v * dt + 0.05f) { W.pos = W.way.front(); W.way.erase(W.way.begin()); }
        else {
            d /= l;
            const glm::vec2 q = xz(W.pos) + d * v * dt;
            W.pos = on_ground(q, W.pos.y); W.yaw = yaw_of(d);
        }
        W.pose = Pose::Walk; W.speed = v;
    }
    void face(Walker& W, glm::vec2 at) { const glm::vec2 d = at - xz(W.pos); if (glm::dot(d, d) > 1e-4f) W.yaw = yaw_of(glm::normalize(d)); }
    glm::vec3 frame(const Team& T, float along, float lat) const { return on_ground(T.L + T.a * along + T.r * lat, T.hole.y); }
    // ON FOOT ALONG THE VERGE: from where he is out to the strip beside the lane (clear of the team's vehicles in the
    // lane and of the hole), along it, and in to where he goes.
    std::vector<glm::vec3> foot_way(const Team& T, glm::vec3 from, glm::vec3 to) const {
        const float verge = std::max(4.6f, T.lh + T.radius + 1.6f);
        const float a0 = glm::dot(xz(from) - T.L, T.a), a1 = glm::dot(xz(to) - T.L, T.a);
        if (std::abs(a1 - a0) < 5.0f) return { to };
        return { frame(T, a0, verge), frame(T, a1, verge), to };
    }
    glm::vec3 by_cone(const Team& T, int k) const { return T.cone[k] + glm::vec3(T.r.x, 0.0f, T.r.y) * 0.55f; }
    glm::vec3 rim(const Team& T, float deg) const {      // (a place at the hole's edge: 0 beside it on the lane's side, 90 beyond it)
        const float th = glm::radians(deg);
        return on_ground(xz(T.hole) + (T.r * std::cos(th) + T.a * std::sin(th)) * (T.radius + 0.35f), T.hole.y);
    }
    glm::vec3 van_rear(const Team& T, float side) const {
        const Veh& V = T.car[Van];
        const glm::vec2 f = fwd_of(V.yaw), rt(-f.y, f.x);
        return on_ground(xz(V.pos) - f * (kDim[Van].hl + 0.7f) + rt * side, V.pos.y);
    }

    // ---- a job given to a team: the frame at the hole, everybody's way there
    bool begin_job(int t, WorksJob& J, bool from_depot) {
        Team& T = teams[size_t(t)];
        // the lane to the hole, from the depot's road (the frame is the same wherever its vehicles are)
        bool partial = false;
        std::vector<glm::vec3> r = by_road(from_depot ? site.road : T.car[Van].pos, J.pos, &partial);
        if (r.size() < 2) return false;
        const Drive D0 = make_drive(r, 13.0f, glm::vec4(0.0f));
        float best = 1e9f, sc = 0.0f;
        for (float x = 0.0f; x <= D0.length(); x += 1.0f) { const float d = glm::distance(xz(D0.point(x)), xz(J.pos)); if (d < best) { best = d; sc = x; } }
        if (best > 14.0f) return false;                       // (the road's way does not come by it)
        T.a = D0.dir(sc); T.r = glm::vec2(-T.a.y, T.a.x);
        T.L = xz(D0.point(sc)); T.lh = glm::dot(xz(J.pos) - T.L, T.r);
        T.job = J.id; T.hole_id = J.hole; T.hole = J.pos; T.radius = J.radius; T.fill = 0.0f; T.fill_said = 0; T.cones = 0; T.sub = 0; T.roll_k = 0;
        // everybody's stop, back along the lane
        for (int v = 0; v < kVehicles; ++v) {
            Veh& V = T.car[v];
            if (v == Tipper && !from_depot) continue;         // (it is on its way home for a load: it comes when it has one - step_team)
            V.replans = 0;
            if (!send_to_job(t, v, V, from_depot)) return false;
            V.wait = from_depot ? 5.0f * float(v) : 0.0f;     // (they leave one after the other: the tipper, the roller, the van)
        }
        // the cones: a taper from the lane's edge in to the centre line behind the van, one on the line between the
        // van and the roller, three along the hole's far side, two across the lane beyond it
        const float R = T.radius, stop_van = R + kStopBack[Van];
        int n = 0;
        auto put = [&](float along, float lat) { if (n < kCones) T.cone[n++] = frame(T, along, lat) ; };
        put(-(stop_van + 16.0f), 1.6f); put(-(stop_van + 13.0f), 0.5f); put(-(stop_van + 10.0f), -0.6f); put(-(stop_van + 7.0f), -1.7f);
        put(-(stop_van + 19.0f), 2.6f);
        const float far_side = std::min(-1.8f, T.lh - R - 1.0f);
        put(-(R + 3.0f), far_side); put(0.0f, far_side); put(R + 3.0f, far_side);
        put(R + 6.0f, -0.6f); put(R + 6.0f, 0.9f);
        T.n_cones = n;
        for (Walker& W : T.crew) W = Walker();
        T.phase = Phase::Out; T.t = 0.0f;
        return true;
    }
    bool send_to_job(int t, int v, Veh& V, bool from_depot) {
        Team& T = teams[size_t(t)];
        (void)t;
        std::vector<glm::vec3> w;
        Veh probe = V;
        if (from_depot || V.parked) {
            w = way_out(V);
            const std::vector<glm::vec3> r = by_road(site.road, T.hole);
            if (r.size() < 2) return false;
            append_road(w, r);
            probe.drv = drive(w, kDim[v].vmax); probe.next.clear();
        } else if (!plan_road(v, probe, T.hole, {})) return false;
        // cut where it stops: so far before the hole, along the last leg
        Drive& D = probe.next.empty() ? probe.drv : probe.next.back();
        float best = 1e9f, sc = D.length();
        for (float x = 0.0f; x <= D.length(); x += 1.0f) { const float d = glm::distance(xz(D.point(x)), xz(T.hole)); if (d < best) { best = d; sc = x; } }
        const float stop = std::max(sc - (T.radius + kStopBack[v]), std::min(4.0f, D.length()));
        std::vector<glm::vec3> cut;
        for (size_t i = 0; i < D.p.size() && D.s[i] < stop; ++i) cut.push_back(D.p[i]);
        cut.push_back(D.point(stop));
        if (cut.size() < 2) cut.insert(cut.begin(), D.p.front());
        // THE ROLLER AND THE VAN STAND PULLED OVER on the lane's right-hand strip (2.3 m right of its middle), and the
        // tipper comes by on the lane's left half (0.9 m left): so it reaches its place whoever got there first (a
        // team that went on to its next job is there before its tipper comes with the new load).
        {
            std::vector<float> run(cut.size(), 0.0f);
            for (size_t i = 1; i < cut.size(); ++i) run[i] = run[i - 1] + glm::distance(xz(cut[i]), xz(cut[i - 1]));
            const std::vector<glm::vec3> base = cut;
            auto ss = [](float a, float b, float x) { const float t2 = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t2 * t2 * (3.0f - 2.0f * t2); };
            for (size_t i = 0; i < cut.size(); ++i) {
                const float rem = run.back() - run[i];                        // (metres before its stop)
                const float before = rem + T.radius + kStopBack[v];           // (... before the hole's middle)
                float lat = 0.0f;
                if (v == Tipper) lat = -0.9f * ss(T.radius + 78.0f, T.radius + 62.0f, before) * ss(T.radius + 26.0f, T.radius + 31.0f, before);
                else lat = 2.3f * ss(22.0f, 5.0f, rem);
                if (lat == 0.0f) continue;
                const glm::vec2 f2 = norm_or(xz(base[std::min(i + 1, base.size() - 1)]) - xz(base[i > 0 ? i - 1 : 0]), glm::vec2(0.0f, -1.0f));
                cut[i].x += -f2.y * lat; cut[i].z += f2.x * lat;
            }
        }
        D = drive(cut, kDim[v].vmax);
        V.drv = probe.drv; V.next = probe.next;
        start_from(V.drv, V, site.yard); V.lat = V.lat_to = V.lat_slope = 0.0f;
        V.parked = false; V.beacon = true; V.arrived = false; V.homing = false; V.held = 0.0f; V.axle_ok = false; V.pause = 0.0f;
        V.siren = true; V.goal = D.p.back(); V.has_goal = true;      // (2026-12-05: on its way to a job the others make way - drive_step)
        return true;
    }

    void fill_to(Team& T, float f) {
        T.fill = std::max(T.fill, std::min(f, 1.0f));
        const int step = int(std::floor(T.fill * float(kFillSteps) + 1e-3f));
        while (T.fill_said < step) {
            ++T.fill_said;
            Event e; e.what = Event::FillStep; e.job = T.job; e.hole = T.hole_id; e.pos = T.hole; e.radius = T.radius; e.fill = float(T.fill_said) / float(kFillSteps); e.yaw = yaw_of(T.a);
            events.push_back(e);
        }
    }

    // ---- a team's story
    void set_phase(Team& T, Phase p) { T.phase = p; T.t = 0.0f; T.sub = 0; }
    void step_team(int t) {
        Team& T = teams[size_t(t)];
        T.t += kDt;
        const float R = T.radius;
        // the vehicles
        for (int v = 0; v < kVehicles; ++v) {
            Veh& V = T.car[v];
            if (V.gone > 0.0f) {      // (taken by a player: a new one in its bay once nobody sees it)
                V.gone -= kDt; V.wait = std::max(V.wait, kDt);
                if (V.gone <= 0.0f && space && space->seen(V.pos, 300.0f)) V.gone = 5.0f;
                if (V.gone <= 0.0f) say("team %d: a new %s stands in its bay", t, v == Tipper ? "tipper" : v == Roller ? "roller" : "van");
                continue;
            }
            if (V.wait > 0.0f) {
                V.wait -= kDt;
                if (v == Tipper && V.parked) V.load = std::min(1.0f, V.load + kDt / 20.0f);
                if (V.wait > 0.0f && (V.parked || T.phase == Phase::Out)) { V.speed = 0.0f; continue; }
            }
            step_car(t, v, V);
            if (V.homing && V.idle() && !V.parked && !V.drv.p.empty()) park_in_bay(t, v, V);
            if (!V.homing && !V.parked && V.idle() && T.phase == Phase::Out && !V.arrived) {
                // (2026-12-05: a leg given up far from its stop was counted as there - the crew got out a hundred metres
                //  back in the queue. Now: there is within 12 m of its stop; else its way there is planned again from
                //  where it stands, and it waits for a minute before it may give that up as well)
                if (!V.has_goal || glm::distance(xz(V.pos), xz(V.goal)) < 12.0f || T.t > 900.0f) { V.arrived = true; V.siren = false; }
                else if (V.replans >= 3 || !send_to_job(t, v, V, false)) { V.arrived = true; V.siren = false; say("team %d: its %s could not reach its place at job %u - it works from where it stands", t, v == Tipper ? "tipper" : v == Roller ? "roller" : "van", T.job); }
                else { ++V.replans; say("team %d: its %s is %.0f m short of its place - its way there is planned again", t, v == Tipper ? "tipper" : v == Roller ? "roller" : "van", double(glm::distance(xz(V.pos), xz(V.goal)))); }
            }
        }
        // the tipper of a team that went on to its next job: out again when it has its load
        if (T.job != 0 && T.car[Tipper].parked && T.car[Tipper].wait <= 0.0f && T.phase != Phase::Ready && T.phase != Phase::Home && T.phase < Phase::Tip) {
            T.car[Tipper].load = 1.0f;
            if (!send_to_job(t, Tipper, T.car[Tipper], true)) T.car[Tipper].wait = 30.0f;
        }
        for (Walker& W : T.crew) walk(W, kDt);
        const glm::vec2 hole = xz(T.hole);
        const glm::vec2 side = T.r * (T.lh + R + 1.6f);                       // (beside the hole, on the lane's own side)
        Veh& TP = T.car[Tipper]; Veh& RL = T.car[Roller]; Veh& VN = T.car[Van];
        switch (T.phase) {
        case Phase::Ready: {
            bool all = true;
            for (int v = 0; v < kVehicles; ++v) all = all && T.car[v].parked && T.car[v].wait <= 0.0f;
            if (!all) break;
            if (WorksJob* J = queue.next(site.gate)) {
                TP.load = 1.0f;
                const uint32_t id = J->id;
                if (begin_job(t, *J, true)) { queue.assign(id, t); say("team %d sets out for job %u at (%.0f, %.0f): a hole of %.1f m in a class %d road, %d waiting behind it; %d more jobs wait", t, id, double(J->pos.x), double(J->pos.z), double(J->radius), int(J->road_class), int(J->queue), queue.waiting()); }
                else { queue.put_back(id, 120.0f); say("job %u at (%.0f, %.0f): no road comes by it - held back two minutes", id, double(J->pos.x), double(J->pos.z)); }
            }
            break; }
        case Phase::Out:
            // (the hole went by itself: home)
            if (VN.arrived && (TP.arrived || T.t > 900.0f)) {      // (the cones go out when the tipper is past them)
                // the crew gets out: one each side, one at the back
                for (int c = 0; c < kCrew; ++c) {
                    Walker& W = T.crew[c];
                    W = Walker(); W.shown = true; W.pos = van_rear(T, c == 0 ? -1.3f : c == 1 ? 1.3f : 0.0f); W.yaw = VN.yaw;
                }
                say("team %d: its van is at job %u, %.0f s after setting out; the crew sets the cones", t, T.job, double(T.t));
                set_phase(T, Phase::Cones);
            }
            break;
        case Phase::Cones: {
            // man 0: the taper and the cone on the line; man 1: the hole's side and beyond; man 2: to where he guides the tipper
            if (T.sub == 0) {
                T.sub = 1;
                for (int c = 0; c < 2; ++c) { Walker& W = T.crew[c]; W.tool = 1; W.k = c == 0 ? 0 : 5; W.way = foot_way(T, W.pos, by_cone(T, W.k)); W.t = 0.0f; }
                T.crew[2].way = foot_way(T, T.crew[2].pos, on_ground(hole + side - T.a * (R + 9.0f), T.hole.y));
            }
            bool all = true;
            for (int c = 0; c < 2; ++c) {
                Walker& W = T.crew[c];
                const int end = c == 0 ? 5 : T.n_cones;
                if (W.k >= end) continue;
                all = false;
                if (!W.there()) continue;
                W.pose = Pose::Work;
                if ((W.t += kDt * pace) < 1.6f) continue;
                T.cones |= uint16_t(1u << W.k); W.t = 0.0f; ++W.k;
                if (W.k < end) W.way = foot_way(T, W.pos, by_cone(T, W.k));
                else { W.tool = c == 0 ? 2 : 3; W.way = foot_way(T, W.pos, on_ground(hole + side + T.a * (c == 0 ? -2.5f : 2.5f), T.hole.y)); }
            }
            if (T.crew[2].there()) face(T.crew[2], hole - T.a * (R + 20.0f));
            if (all && TP.arrived) {
                std::vector<glm::vec3> a, b, c;
                turn_legs(Tipper, TP.pos, TP.yaw, a, b, c);
                TP.drv = drive(a, 2.2f); TP.next.clear(); TP.next.push_back(drive(b, 1.5f, true)); TP.next.push_back(drive(c, 2.2f));
                TP.arrived = false; TP.held = 0.0f; TP.axle_ok = false;
                set_phase(T, Phase::Turn);
                say("team %d: %d cones stand; the tipper turns in the road", t, T.n_cones);
            }
            break; }
        case Phase::Turn:
            if (TP.idle()) {
                // back to the hole's edge: its tail 0.8 m short of the rim's foot, in line with the hole's middle
                const glm::vec3 end = on_ground(hole - T.a * (R + kDim[Tipper].hl + 0.8f), T.hole.y);
                const glm::vec3 mid = on_ground(hole - T.a * (R + kDim[Tipper].hl + 7.0f), T.hole.y);
                TP.drv = drive(fillet({ TP.pos, mid, end }, 9.0f), 1.5f, true); TP.next.clear(); TP.held = 0.0f;
                T.crew[2].pose = Pose::Work;                  // (he waves it back)
                set_phase(T, Phase::Back);
            }
            break;
        case Phase::Back:
            if (T.crew[2].shown && T.crew[2].there()) { face(T.crew[2], xz(TP.pos)); T.crew[2].pose = Pose::Work; }
            if (TP.idle()) { T.crew[2].pose = Pose::Stand; set_phase(T, Phase::Tip); say("team %d: the tipper stands at the hole, %.1f m from its middle; it tips", t, double(glm::distance(xz(TP.pos), hole))); }
            break;
        case Phase::Tip: {
            // the body up (6 s), the load out (8 s: the hole fills to three quarters, in steps), the body down (6 s)
            const float s = T.t * pace;
            TP.tip = s < 6.0f ? s / 6.0f : s < 14.0f ? 1.0f : std::max(0.0f, 1.0f - (s - 14.0f) / 6.0f);
            if (s > 6.0f) { const float out = std::clamp((s - 6.0f) / 8.0f, 0.0f, 1.0f); TP.load = 1.0f - out; fill_to(T, out * float(kFillSteps - 1) / float(kFillSteps)); }
            if (s >= 20.0f) {
                TP.tip = 0.0f; TP.load = 0.0f;
                plan_home(Tipper, TP);                        // (it faces away from the hole already)
                for (int c = 0; c < 2; ++c) { Walker& W = T.crew[c]; W.k = 0; W.t = 0.0f; W.way = { rim(T, c == 0 ? -40.0f : 50.0f) }; }
                set_phase(T, Phase::Rake);
                say("team %d: the load is in; the tipper leaves for the depot, the crew rakes", t);
            }
            break; }
        case Phase::Rake: {
            // two men rake: three places each round the hole's edge, 9 s at each; then they stand clear and the hole is level
            bool all = true;
            for (int c = 0; c < 2; ++c) {
                Walker& W = T.crew[c];
                if (W.k >= 3) continue;
                all = false;
                if (!W.there()) continue;
                W.pose = Pose::Work; face(W, hole);
                if ((W.t += kDt * pace) < 9.0f) continue;
                W.t = 0.0f; ++W.k;
                if (W.k < 3) W.way = { rim(T, (c == 0 ? -40.0f : 50.0f) + 40.0f * float(W.k)) };
                else W.way = { on_ground(hole + side + T.a * (c == 0 ? -2.5f : 2.5f) + T.r * 1.0f, T.hole.y) };
            }
            if (all && T.crew[0].there() && T.crew[1].there() && T.sub == 0) {
                T.sub = 1;
                fill_to(T, 1.0f);
                T.crew[2].way = { on_ground(hole + side - T.a * (R + 4.0f) + T.r * 1.0f, T.hole.y) };
                // the roller's first lane
                T.roll_k = 0;
                RL.drv = drive(fillet({ RL.pos, frame(T, -(R + 12.0f), T.lh - 0.5f * R * 0.8f), frame(T, R + 1.5f, T.lh - 0.5f * R * 0.8f) }, 8.0f), 1.6f * std::min(pace, 3.0f));
                RL.next.clear(); RL.arrived = false; RL.held = 0.0f; RL.axle_ok = false;
                set_phase(T, Phase::Roll);
                say("team %d: the fill is raked level; the roller comes", t);
            }
            break; }
        case Phase::Roll:
            // three lanes over the patch: forward, back, and over to the next; the last one forward only
            if (RL.idle()) {
                const float lanes[3] = { -0.4f * R, 0.0f, 0.4f * R };
                const float vr = 1.6f * std::min(pace, 3.0f);
                ++T.sub;
                const int k = T.roll_k;
                if (T.sub % 2 == 0 && k < 2) {               // back over the lane it came
                    RL.drv = drive({ RL.pos, frame(T, -(R + 2.0f), T.lh + lanes[k]) }, vr, true);
                } else if (k < 2) {                           // forward over the next lane
                    ++T.roll_k;
                    RL.drv = drive(fillet({ RL.pos, frame(T, -(R * 0.2f), T.lh + lanes[T.roll_k]), frame(T, R + 1.5f, T.lh + lanes[T.roll_k]) }, 6.0f), vr);
                } else {
                    // done: the patch is made, every lane closed there is open again
                    Event e; e.what = Event::Repaired; e.job = T.job; e.hole = T.hole_id; e.pos = T.hole; e.radius = R; e.fill = 1.0f; e.yaw = yaw_of(T.a);
                    events.push_back(e);
                    Patch P; P.pos = T.hole; P.radius = R; P.yaw = yaw_of(T.a);
                    patch.push_back(P); if (int(patch.size()) > kPatches) patch.erase(patch.begin());
                    queue.done(T.job); ++n_repaired;
                    for (int c = 0; c < kCrew; ++c) { Walker& W = T.crew[c]; W.tool = 1; W.t = 0.0f; W.k = 0; W.way.clear(); }
                    set_phase(T, Phase::Clear);
                    say("team %d: job %u is rolled - a patch of %.1f m; the cones come in", t, T.job, double(R));
                    break;
                }
                RL.held = 0.0f; RL.axle_ok = false;
            }
            break;
        case Phase::Clear: {
            // each man takes the nearest cone still standing, and so on; then to the van
            bool any = T.cones != 0;
            for (int c = 0; c < kCrew; ++c) {
                Walker& W = T.crew[c];
                if (!W.shown) continue;
                if (W.k > 0 && W.there()) {                   // (at a cone: he picks it up)
                    W.pose = Pose::Work;
                    if ((W.t += kDt * pace) < 1.2f) continue;
                    T.cones &= uint16_t(~(1u << (W.k - 1))); W.k = 0; W.t = 0.0f;
                }
                if (W.k == 0 && W.there()) {
                    int pick = -1; float pd = 1e9f;
                    for (int i = 0; i < T.n_cones; ++i) {
                        if (!(T.cones & (1u << i))) continue;
                        bool taken = false;
                        for (int o = 0; o < kCrew; ++o) taken = taken || (o != c && T.crew[o].k == i + 1);
                        const float d = glm::distance(xz(T.cone[i]), xz(W.pos));
                        if (!taken && d < pd) { pd = d; pick = i; }
                    }
                    if (pick >= 0) { W.k = pick + 1; W.way = foot_way(T, W.pos, by_cone(T, pick)); }
                    else if (!any || T.cones == 0) {
                        const glm::vec3 door = van_rear(T, c == 0 ? -1.3f : c == 1 ? 1.3f : 0.0f);
                        if (glm::distance(xz(W.pos), xz(door)) < 0.5f) { W.shown = false; W.tool = 0; }
                        else W.way = foot_way(T, W.pos, door);
                    }
                }
            }
            bool aboard = true;
            for (const Walker& W : T.crew) aboard = aboard && !W.shown;
            if (aboard) {
                if (space) space->road_repaired(hole, R + 45.0f);      // (a queue's head notes its closed lane where it stands: up to 38 m before a hole)
                T.job = 0; T.hole_id = 0; T.fill = 0.0f;
                // the next job, straight from here - or home
                WorksJob* J = queue.next(VN.pos);
                bool on = false;
                if (J) {
                    const uint32_t id = J->id;
                    if (begin_job(t, *J, false)) { queue.assign(id, t); on = true; say("team %d goes on to job %u at (%.0f, %.0f); its tipper comes from the depot with a load", t, id, double(J->pos.x), double(J->pos.z)); }
                    else queue.put_back(id, 120.0f);
                }
                if (!on) {
                    plan_home(Roller, RL); plan_home(Van, VN);
                    set_phase(T, Phase::Home);
                    say("team %d: the road is open; it drives home (%d jobs done)", t, n_repaired);
                }
            }
            break; }
        case Phase::Home: {
            bool all = true;
            for (int v = 0; v < kVehicles; ++v) all = all && T.car[v].parked;
            if (all) { set_phase(T, Phase::Ready); say("team %d is back in its bays", t); }
            break; }
        default: break;
        }
        // a job whose hole went by other means while they were on their way: home
        if (T.job != 0 && (T.phase == Phase::Out || T.phase == Phase::Cones)) {
            const WorksJob* J = queue.find(T.job);
            if (!J || J->state == WorksJob::Dropped) {
                say("team %d: job %u is gone - it turns for home", t, T.job);
                T.job = 0; T.cones = 0;
                for (Walker& W : T.crew) W = Walker();
                for (int v = 0; v < kVehicles; ++v) if (!T.car[v].parked && !T.car[v].homing) plan_home(v, T.car[v]);
                set_phase(T, Phase::Home);
            }
        }
    }

    // =========================================================================================== THE RECOVERY TRUCKS
    std::vector<TowT> tows;
    std::vector<TowJob> tjobs;
    uint32_t tjob_next = 1;
    int n_towed = 0;
    TowJob* tjob(uint32_t id) { for (TowJob& j : tjobs) if (j.id == id) return &j; return nullptr; }
    // How far the wreck reaches along the lane's way from its middle (its outline turned to the lane).
    static float reach_along(const TowJob& J, glm::vec2 a) { const glm::vec2 f = fwd_of(J.yaw); const float c = std::abs(glm::dot(f, a)); return J.hl * c + J.hw * std::sqrt(std::max(0.0f, 1.0f - c * c)); }
    // Truck-local (along its heading, height, right) to the world, from where it stands.
    glm::vec3 truck_at(const Veh& V, float along, float h) const { const glm::vec2 f = fwd_of(V.yaw); return glm::vec3(V.pos.x + f.x * along, V.pos.y + h, V.pos.z + f.y * along); }
    // The wreck's pose for the winch's progress w (0..1): from where it stood to the bed's foot, then up the bed.
    void wreck_pose(TowT& T) const {
        const Veh& V = T.v;
        const float d0 = -0.75f * T.whl - 0.35f, d1 = std::max(Works::kBedLen - T.whl - 0.30f, 0.6f * T.whl + 0.1f);
        const float w = std::clamp(T.winch, 0.0f, 1.0f);
        const float d = w < kFoot ? d0 : d0 + (d1 - d0) * (w - kFoot) / (1.0f - kFoot);
        // (its two axles 0.6 of its half length either side of its middle: each on the road behind the tail, or on the deck)
        const Works::BedPose B = Works::tow_bed(T.bed);
        const float c = std::cos(B.slope), s = std::sin(B.slope), ax = 0.6f * T.whl;
        auto deck = [&](float x) { return x > 0.0f ? B.tail_h + x * s : 0.0f; };
        const float hf = deck(d + ax), hr = deck(d - ax);
        const float along = B.tail_along + d * c, h = 0.5f * (hf + hr);
        float pitch = std::atan2(hf - hr, 2.0f * ax);
        glm::vec3 p = truck_at(V, along, h);
        float yaw = T.flip ? V.yaw + 3.14159265f : V.yaw;
        if (T.flip) pitch = -pitch;
        if (w < kFoot) {      // (dragged on its wheels over the road, turning into line behind the truck)
            const float k = w / kFoot, e = k * k * (3.0f - 2.0f * k);
            const float y0 = T.wyaw0;
            yaw = y0 + std::remainder(yaw - y0, kTwoPi) * e;
            p = glm::mix(T.w0, p, e);
            p.y = gnd(xz(p), p.y);
            pitch = 0.0f;
        }
        T.wpos = p; T.wyaw = std::remainder(yaw, kTwoPi); T.wpitch = pitch;
    }
    // ---- THE TOW YARD (npc/works.h): the wreck is brought there and set down in a bay
    bool yard_ok = false; glm::vec3 yard_top{0.0f}, yard_gate{0.0f}, yard_stand{0.0f};
    std::vector<glm::vec4> yard_free;
    // A free bay that no other truck is bringing a wreck to (false: none).
    bool yard_bay(int i, glm::vec4& out) const {
        for (const glm::vec4& b : yard_free) {
            bool other = false;
            for (size_t k = 0; k < tows.size(); ++k)
                other = other || (int(k) != i && tows[k].carrying && (tows[k].phase == Works::TowPhase::Yard || tows[k].phase == Works::TowPhase::Set) && glm::distance(xz(glm::vec3(tows[k].bay)), xz(glm::vec3(b))) < 1.0f);
            if (!other) { out = b; return true; }
        }
        return false;
    }
    // By road to the yard's drive and 12 m past it, then BACKING down the drive through the gate to where it unloads.
    bool plan_yard(TowT& T) {
        Veh& V = T.v;
        const std::vector<glm::vec3> r = by_road(V.pos, yard_top);
        if (r.size() < 2 || glm::distance(xz(r.back()), xz(yard_top)) > 14.0f) return false;
        const glm::vec2 a = norm_or(xz(r.back()) - xz(r[r.size() - 2]), fwd_of(V.yaw));
        const glm::vec3 at = r.back(), past = on_ground(xz(at) + a * 12.0f, at.y);
        if (!plan_road(kTowV, V, yard_top, { past })) return false;
        V.next.push_back(drive(fillet({ past, at, yard_gate, yard_stand }, 6.0f), 1.5f, true));
        V.homing = false; V.arrived = false; V.goal = yard_stand; V.has_goal = true;
        T.back_to = past;      // (where the backing begins)
        return true;
    }
    // Out of the yard's gate, up its drive, by road home and into its bay.
    void plan_from_yard(Veh& V) {
        std::vector<glm::vec3> fwd, back;
        way_in(V, fwd, back);
        const std::vector<glm::vec3> r = by_road(yard_top, site.road);
        if (r.size() < 2) { plan_home(kTowV, V); return; }
        std::vector<glm::vec3> w{ V.pos, yard_gate };
        append_road(w, r);
        w = fillet(w, 6.0f);
        w.insert(w.end(), fwd.begin() + 1, fwd.end());
        V.drv = drive(w, kDim[kTowV].vmax); V.next.clear(); V.next.push_back(drive(back, 1.5f, true));
        V.parked = false; V.beacon = true; V.siren = false; V.held = 0.0f; V.axle_ok = false; V.pause = 0.0f;
        V.lat = V.lat_to = V.lat_slope = 0.0f; V.homing = true; V.arrived = false;
    }
    void tow_publish(int i) {
        if (!space) return;
        TowT& T = tows[size_t(i)];
        if (T.v.gone > 0.0f) space->drop(key_of(i, kTowV)); else space->put(box_of(i, kTowV, T.v));
        // (the wreck on its winch, while it is still on the road behind the truck: the others go round it as before)
        if (T.carrying && (T.phase == Works::TowPhase::Winch || T.phase == Works::TowPhase::Set) && T.winch < 0.75f) { VBox wb = vs_box(wreck_key(i), T.wpos, T.wyaw, T.whl, 1.0f, 0.0f, kVsParked); wb.owner = key_of(i, kTowV); space->put(wb); }
        else space->drop(wreck_key(i));
    }
    void tow_set(TowT& T, Works::TowPhase p) { T.phase = p; T.t = 0.0f; }
    // Out to a wreck: by road, round the queue and the wreck, to stop in the lane beyond it; then back up to it. Where
    // the road's way there does not run past it (it ends there, or comes the other way), it stops short of it, turns in
    // the road and backs up to it from the near side.
    bool begin_tow(int i, TowJob& J) {
        TowT& T = tows[size_t(i)]; Veh& V = T.v;
        std::vector<glm::vec3> r = by_road(site.road, J.pos);
        if (r.size() < 2) return false;
        Drive D0 = make_drive(r, 13.0f, glm::vec4(0.0f));
        float best = 1e9f, sc = 0.0f;
        for (float x = 0.0f; x <= D0.length(); x += 1.0f) { const float d = glm::distance(xz(D0.point(x)), xz(J.pos)); if (d < best) { best = d; sc = x; } }
        if (best > 16.0f) return false;                      // (no road comes by it)
        const glm::vec2 a = D0.dir(sc);
        const float ext = reach_along(J, a);
        const float tail = -Works::tow_bed(1.0f).tail_along;  // (its bed's tail behind its middle, the bed slid back)
        // the way on past it, the same way
        std::vector<glm::vec3> r2 = by_road(site.road, J.pos + glm::vec3(a.x, 0.0f, a.y) * 45.0f);
        Drive D2 = r2.size() >= 2 ? make_drive(r2, 13.0f, glm::vec4(0.0f)) : Drive();
        float b2 = 1e9f, s2 = 0.0f;
        for (float x = 0.0f; x <= D2.length(); x += 1.0f) { const float d = glm::distance(xz(D2.point(x)), xz(J.pos)); if (d < b2) { b2 = d; s2 = x; } }
        const float extra = 10.0f;                           // (room to come back into its lane after passing, and to back up)
        T.beyond = r2.size() >= 2 && b2 < 16.0f && glm::dot(D2.dir(s2), a) > 0.7f && D2.length() - s2 > ext + tail + extra + 4.0f;
        std::vector<glm::vec3> w = way_out(V);
        append_road(w, T.beyond ? r2 : r);
        Drive D = drive(w, kDim[kTowV].vmax);
        float bd = 1e9f, sw = 0.0f;
        for (float x = 0.0f; x <= D.length(); x += 1.0f) { const float d = glm::distance(xz(D.point(x)), xz(J.pos)); if (d < bd) { bd = d; sw = x; } }
        // (the wreck's middle beside the lane: the truck takes it in line, at most 1.2 m off its lane)
        const glm::vec2 rt(-a.y, a.x);
        const float lat_w = std::clamp(glm::dot(xz(J.pos) - xz(D.point(sw)), rt), -1.2f, 1.2f);
        const float stop = T.beyond ? sw + ext + tail + 0.5f + extra : std::max(sw - ext - 26.0f, std::min(4.0f, D.length()));
        std::vector<glm::vec3> cut;
        for (size_t k = 0; k < D.p.size() && D.s[k] < stop; ++k) cut.push_back(D.p[k]);
        cut.push_back(D.point(stop));
        if (cut.size() < 2) return false;
        V.drv = drive(cut, kDim[kTowV].vmax); V.next.clear();
        const glm::vec2 L = xz(D.point(sw)) + rt * lat_w;
        const float sg = T.beyond ? 1.0f : -1.0f;
        const glm::vec2 m = L + a * (sg * (ext + tail + 0.5f));
        T.back_to = on_ground(m, J.pos.y);
        if (T.beyond) V.next.push_back(drive({ cut.back(), on_ground(L + a * (ext + tail + 0.5f + 0.5f * extra), J.pos.y), T.back_to }, 1.5f, true));
        T.a = a; T.job = J.id; T.wreck = J.wreck; T.look = J.look; T.whl = J.hl; T.w0 = J.pos; T.wyaw0 = J.yaw;
        T.carrying = false; T.winch = 0.0f; T.bed = 0.0f; T.taken_said = false;
        V.parked = false; V.beacon = true; V.siren = true; V.homing = false; V.arrived = false; V.held = 0.0f; V.axle_ok = false; V.pause = 0.0f;
        V.lat = V.lat_to = V.lat_slope = 0.0f; V.goal = T.back_to; V.has_goal = true; V.replans = 0;
        tow_set(T, Works::TowPhase::Out);
        return true;
    }
    void step_tow(int i) {
        TowT& T = tows[size_t(i)]; Veh& V = T.v;
        T.t += kDt;
        if (V.gone > 0.0f) {      // (taken by a player: a new one in its bay once that is free and nobody sees it)
            V.gone -= kDt;
            if (V.gone <= 0.0f) {
                const glm::vec4 b = bay_of(V);
                Veh at = V; at.pos = glm::vec3(b.x, b.y, b.z); at.yaw = b.w;
                if (space && (space->seen(at.pos, 300.0f) || !space->free(box_of(i, kTowV, at), 0.3f))) { V.gone = 5.0f; return; }
                V = Veh(); V.bay = at.bay; V.pos = at.pos; V.yaw = at.yaw; V.parked = true;
                say("recovery truck %d: a new one stands in its bay", i);
            }
            return;
        }
        if (!V.parked) step_car(i, kTowV, V);
        else V.speed = 0.0f;
        const float pace_k = std::min(pace, 4.0f);
        switch (T.phase) {
        case Works::TowPhase::Ready: {
            if (!V.parked) break;
            // the oldest waiting wreck that is nobody's
            TowJob* best = nullptr;
            for (TowJob& J : tjobs) if (J.state == TowJob::Waiting && J.hold <= 0.0f && J.since < 3.0f && (!best || J.age > best->age)) best = &J;
            if (!best) break;
            if (begin_tow(i, *best)) { best->state = TowJob::Assigned; best->truck = i; say("recovery truck %d sets out for wreck %u at (%.0f, %.0f): %s", i, best->wreck, double(best->pos.x), double(best->pos.z), T.beyond ? "past it, then back up to it" : "short of it, turn, back up to it"); }
            else { best->hold = 120.0f; say("wreck %u at (%.0f, %.0f): no road comes by it - held back two minutes", best->wreck, double(best->pos.x), double(best->pos.z)); }
            break; }
        case Works::TowPhase::Out: {
            TowJob* J = tjob(T.job);
            if (!J || J->state == TowJob::Dropped) { say("recovery truck %d: wreck %u is gone - it turns for home", i, T.wreck); T.job = 0; T.wreck = 0; plan_home(kTowV, V); tow_set(T, Works::TowPhase::Home); break; }
            // (its way past was stopped for good - the wreck and the queue fill both lanes: from the near side)
            if (T.beyond && !V.drv.done() && V.held > 20.0f && glm::distance(xz(V.pos), xz(T.w0)) < 45.0f) {
                std::vector<glm::vec3> a1, b1, c1;
                turn_legs(kTowV, V.pos, V.yaw, a1, b1, c1);
                T.beyond = false;
                const float ext = reach_along(*J, T.a), tail = -Works::tow_bed(1.0f).tail_along;
                T.back_to = on_ground(xz(J->pos) - T.a * (ext + tail + 0.5f), J->pos.y);
                V.drv = drive(a1, 2.2f); V.next.clear(); V.next.push_back(drive(b1, 1.5f, true)); V.next.push_back(drive({ c1.back(), T.back_to }, 1.5f, true));
                V.held = 0.0f; V.axle_ok = false; V.goal = T.back_to;
                say("recovery truck %d: no way past wreck %u - it turns short of it and backs up to it", i, T.wreck);
            }
            if (!V.idle()) break;
            if (!T.beyond && V.next.empty() && glm::distance(xz(V.pos), xz(T.back_to)) > 3.0f && T.t < 600.0f && V.replans < 2) {
                // (stopped short of it, facing it: a turn in the road and back up to it)
                std::vector<glm::vec3> a1, b1, c1;
                turn_legs(kTowV, V.pos, V.yaw, a1, b1, c1);
                V.drv = drive(a1, 2.2f); V.next.clear(); V.next.push_back(drive(b1, 1.5f, true)); V.next.push_back(drive({ c1.back(), T.back_to }, 1.5f, true));
                ++V.replans; V.siren = false;
                break;
            }
            V.siren = false;
            if (glm::distance(xz(V.pos), xz(T.back_to)) > 12.0f) {      // (it gave its way up short of it: the job waits a minute for another try)
                J->state = TowJob::Waiting; J->truck = -1; J->hold = 60.0f;
                say("recovery truck %d could not reach wreck %u (%.0f m short) - home; the job waits a minute", i, T.wreck, double(glm::distance(xz(V.pos), xz(T.back_to))));
                T.job = 0; T.wreck = 0; plan_home(kTowV, V); tow_set(T, Works::TowPhase::Home);
                break;
            }
            say("recovery truck %d is at wreck %u, %.0f s after setting out (%.1f m from where it takes it); the bed goes down", i, T.wreck, double(T.t), double(glm::distance(xz(V.pos), xz(T.back_to))));
            T.flip = std::abs(std::remainder(J->yaw - V.yaw, kTwoPi)) > 1.5708f;      // (it comes up the way it lies: nose first or tail first)
            tow_set(T, Works::TowPhase::Tilt);
            break; }
        case Works::TowPhase::Tilt:
            T.bed = std::min(1.0f, T.bed + kDt * pace_k / 7.0f);
            if (T.bed >= 1.0f) {
                TowJob* J = tjob(T.job);
                if (!J || J->state == TowJob::Dropped) { T.bed = 1.0f; tow_set(T, Works::TowPhase::Level); T.carrying = false; break; }
                T.w0 = J->pos; T.wyaw0 = J->yaw; T.whl = J->hl; T.look = J->look;
                T.carrying = true; T.winch = 0.0f; wreck_pose(T);
                Event e; e.what = Event::WreckTaken; e.job = T.job; e.hole = T.wreck; e.pos = J->pos; e.yaw = J->yaw;
                events.push_back(e);
                say("recovery truck %d: the winch has wreck %u", i, T.wreck);
                tow_set(T, Works::TowPhase::Winch);
            }
            break;
        case Works::TowPhase::Winch:
            T.winch = std::min(1.0f, T.winch + kDt * pace_k / 16.0f);
            wreck_pose(T);
            if (T.winch >= 1.0f) tow_set(T, Works::TowPhase::Level);
            break;
        case Works::TowPhase::Level:
            T.bed = std::max(0.0f, T.bed - kDt * pace_k / 7.0f);
            if (T.carrying) wreck_pose(T);
            if (T.bed <= 0.0f) {
                if (TowJob* J = tjob(T.job)) { J->state = TowJob::Done; J->truck = -1; }
                if (space) space->road_repaired(xz(T.w0), 25.0f);      // (the lanes closed at it are open again)
                say("recovery truck %d: wreck %u is on the bed - the road is open; home", i, T.wreck);
                // (THE TOW YARD: an NPC wreck goes there while a bay is free for it - works.h)
                if (T.carrying && T.wreck < Works::kPlayersWreck && yard_ok && yard_bay(i, T.bay) && (V.replans = 0, plan_yard(T))) {
                    say("recovery truck %d takes wreck %u to the tow yard, the bay at (%.0f, %.0f)", i, T.wreck, double(T.bay.x), double(T.bay.z));
                    tow_set(T, Works::TowPhase::Yard);
                    break;
                }
                plan_home(kTowV, V);
                tow_set(T, Works::TowPhase::Home);
            }
            break;
        case Works::TowPhase::Yard:
            if (T.carrying) wreck_pose(T);
            // (the way to the drive was given up short of it - somebody stood in its turn for minutes: it does not back
            //  down the road from there. Planned again from where it stands, three times; then home with it.)
            if (V.drv.done() && V.next.size() == 1 && V.next.back().reverse && glm::distance(xz(V.pos), xz(T.back_to)) > 6.0f) {
                if (++V.replans <= 3 && plan_yard(T)) { say("recovery truck %d: short of the tow yard's drive - its way there planned again", i); break; }
                say("recovery truck %d could not reach the tow yard with wreck %u - home with it", i, T.wreck);
                plan_home(kTowV, V); tow_set(T, Works::TowPhase::Home);
                break;
            }
            if (!V.idle()) break;
            if (glm::distance(xz(V.pos), xz(yard_stand)) > 2.5f || !yard_bay(i, T.bay)) {      // (it gave its way up, or the bays were taken meanwhile: home with it, as before)
                say("recovery truck %d could not unload wreck %u in the tow yard (%.0f m from its place) - home with it", i, T.wreck, double(glm::distance(xz(V.pos), xz(yard_stand))));
                plan_home(kTowV, V); tow_set(T, Works::TowPhase::Home);
                break;
            }
            say("recovery truck %d stands in the tow yard with wreck %u, %.0f s after leaving the road; the bed goes down", i, T.wreck, double(T.t));
            T.set = 0; T.set_held = 0.0f;
            tow_set(T, Works::TowPhase::Set);
            break;
        case Works::TowPhase::Set: {
            // the bed down (0); the wreck down the bed to its foot (1); on its wheels into the bay, turning into it - held
            // while anything is in its way, NO GHOSTING (2); the bed level (3); out of the gate and home
            if (T.set == 0) {
                T.bed = std::min(1.0f, T.bed + kDt * pace_k / 7.0f);
                wreck_pose(T);
                if (T.bed >= 1.0f) { T.w0 = glm::vec3(T.bay); T.wyaw0 = T.bay.w; T.winch = 1.0f; T.set = 1; }
            } else if (T.set == 1) {
                T.winch = std::max(kFoot, T.winch - kDt * pace_k / 16.0f);
                wreck_pose(T);
                if (T.winch <= kFoot) T.set = 2;
            } else if (T.set == 2) {
                const TowT was = T;
                { TowT F = T; F.winch = kFoot; wreck_pose(F); T.winch = std::max(0.0f, T.winch - kDt * kFoot * 1.5f * std::min(pace_k, 2.0f) / std::max(glm::distance(xz(F.wpos), xz(T.w0)), 1.0f)); }
                wreck_pose(T);
                VBox wb = vs_box(wreck_key(i), T.wpos, T.wyaw, T.whl, 1.0f, 0.0f, kVsParked); wb.owner = key_of(i, kTowV);
                const uint32_t mine = key_of(i, kTowV);
                if (space && !space->may_move(wb, nullptr, [&](const VBox& o) { return o.key == mine; })) {
                    T = was; T.t += 0.0f;
                    if ((T.set_held += kDt) > 90.0f) {      // (its way to the bay stays shut: the game stands it in a bay that is free, as a wreck brought to the depot)
                        Event e; e.what = Event::WreckGone; e.job = T.job; e.hole = T.wreck; e.pos = V.pos;
                        events.push_back(e); ++n_towed;
                        say("recovery truck %d: wreck %u's way to its bay stayed shut for 90 s - the yard takes it from the bed", i, T.wreck);
                        T.carrying = false; T.set = 3;
                    }
                    break;
                }
                T.set_held = 0.0f;
                if (T.winch <= 0.0f) {
                    Event e; e.what = Event::WreckSet; e.job = T.job; e.hole = T.wreck; e.pos = glm::vec3(T.bay); e.yaw = T.bay.w;
                    events.push_back(e); ++n_towed;
                    say("recovery truck %d: wreck %u stands in the tow yard's bay at (%.1f, %.1f) (%d taken away)", i, T.wreck, double(T.bay.x), double(T.bay.z), n_towed);
                    T.carrying = false; T.set = 3;
                }
            } else {
                T.bed = std::max(0.0f, T.bed - kDt * pace_k / 7.0f);
                if (T.bed <= 0.0f) { T.job = 0; T.wreck = 0; plan_from_yard(V); tow_set(T, Works::TowPhase::Home); }
            }
            break; }
        case Works::TowPhase::Home:
            if (T.carrying) wreck_pose(T);
            if (V.homing && V.idle() && !V.parked && !V.drv.p.empty()) park_in_bay(i, kTowV, V);
            if (V.parked) {
                if (T.carrying) {
                    Event e; e.what = Event::WreckGone; e.job = T.job; e.hole = T.wreck; e.pos = V.pos;
                    events.push_back(e);
                    ++n_towed;
                    say("recovery truck %d is back in its bay with wreck %u (%d taken away)", i, T.wreck, n_towed);
                }
                T.carrying = false; T.job = 0; T.wreck = 0; T.bed = 0.0f;
                tow_set(T, Works::TowPhase::Ready);
            }
            break;
        default: break;
        }
    }
    Tow tow_of(const TowT& T) const {
        Tow u;
        u.phase = T.phase; u.job = T.job; u.wreck = T.wreck;
        const Veh& V = T.v;
        u.car.pos = V.pos; u.car.yaw = V.yaw; u.car.speed = V.speed; u.car.beacon = V.beacon; u.car.parked = V.parked; u.car.gone = V.gone > 0.0f;
        u.bed = T.bed; u.carrying = T.carrying; u.look = T.look; u.wpos = T.wpos; u.wyaw = T.wyaw; u.wpitch = T.wpitch; u.whl = T.whl;
        return u;
    }

    Unit unit_of(const Team& T) const {
        Unit u;
        u.phase = T.phase; u.job = T.job; u.hole = T.hole; u.radius = T.radius; u.fill = T.fill; u.cones = T.cones;
        for (int c = 0; c < kCones; ++c) u.cone[c] = T.cone[c];
        for (int v = 0; v < kVehicles; ++v) {
            const Veh& V = T.car[v];
            Car& c = u.car[v];
            c.pos = V.pos; c.yaw = V.yaw; c.speed = V.speed; c.beacon = V.beacon; c.parked = V.parked; c.load = V.load; c.tip = V.tip; c.bend = V.bend; c.gone = V.gone > 0.0f;
        }
        for (int c = 0; c < kCrew; ++c) {
            const Walker& W = T.crew[c];
            Person& p = u.crew[c];
            p.shown = W.shown; p.pos = W.pos; p.yaw = W.yaw; p.pose = W.pose; p.speed = W.speed; p.tool = W.tool;
        }
        return u;
    }
};

// ==================================================================== the wire
// 'W', 1, teams, patches; a team: phase, job, hole 3 f32, radius, fill u8, cones u16, kCones x 3 f32; a vehicle:
// pos 3 f32, yaw u16, speed i8 (x 0.25), flags, load u8, tip u8, bend i8; a man: flags + pose + tool, pos 3 f32, yaw u16.
// A patch: pos 3 f32, radius, yaw u16.
namespace {
template <class T> void put(std::vector<uint8_t>& o, T v) { const size_t at = o.size(); o.resize(at + sizeof(T)); std::memcpy(o.data() + at, &v, sizeof(T)); }
template <class T> bool get(const uint8_t*& p, const uint8_t* e, T& v) { if (size_t(e - p) < sizeof(T)) return false; std::memcpy(&v, p, sizeof(T)); p += sizeof(T); return true; }
void put3(std::vector<uint8_t>& o, glm::vec3 v) { put<float>(o, v.x); put<float>(o, v.y); put<float>(o, v.z); }
bool get3(const uint8_t*& p, const uint8_t* e, glm::vec3& v) { return get(p, e, v.x) && get(p, e, v.y) && get(p, e, v.z) && std::isfinite(v.x + v.y + v.z) && std::abs(v.x) < 1e7f && std::abs(v.z) < 1e7f; }
uint16_t pack_yaw(float y) { return uint16_t(int(std::lround(std::remainder(y, kTwoPi) / kTwoPi * 65536.0f)) & 0xFFFF); }
float unpack_yaw(uint16_t y) { return float(int16_t(y)) / 65536.0f * kTwoPi; }
uint8_t u8(float f) { return uint8_t(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); }
}  // namespace

void Works::serialize(std::vector<uint8_t>& out) const {
    out.clear();
    if (d_->replica) return;
    put<uint8_t>(out, 'W'); put<uint8_t>(out, 1); put<uint8_t>(out, uint8_t(d_->teams.size())); put<uint8_t>(out, uint8_t(d_->patch.size()));
    for (const Team& T : d_->teams) {
        const Unit u = d_->unit_of(T);
        put<uint8_t>(out, uint8_t(u.phase)); put<uint32_t>(out, u.job); put3(out, u.hole); put<float>(out, u.radius); put<uint8_t>(out, u8(u.fill)); put<uint16_t>(out, u.cones);
        for (int c = 0; c < kCones; ++c) put3(out, u.cone[c]);
        for (const Car& c : u.car) {
            put3(out, c.pos); put<uint16_t>(out, pack_yaw(c.yaw));
            put<int8_t>(out, int8_t(std::clamp(int(std::lround(c.speed * 4.0f)), -127, 127)));
            put<uint8_t>(out, uint8_t((c.beacon ? 1 : 0) | (c.parked ? 2 : 0) | (c.gone ? 4 : 0)));
            put<uint8_t>(out, u8(c.load)); put<uint8_t>(out, u8(c.tip));
            put<int8_t>(out, int8_t(std::clamp(int(std::lround(c.bend * 200.0f)), -127, 127)));
        }
        for (const Person& p : u.crew) {
            put<uint8_t>(out, uint8_t((p.shown ? 1 : 0) | (uint8_t(p.pose) << 1) | (p.tool << 5)));
            put3(out, p.pos); put<uint16_t>(out, pack_yaw(p.yaw));
        }
    }
    for (const Patch& P : d_->patch) { put3(out, P.pos); put<float>(out, P.radius); put<uint16_t>(out, pack_yaw(P.yaw)); }
    // (2026-12-05) 'T', the recovery trucks: phase, wreck u32, pos, yaw u16, speed i8, flags (1 beacon 2 parked 4 gone 8 carrying),
    // bed u8, the wreck's look u8, pos, yaw u16, pitch i8 (x 0.01), half length u8 (x 0.05)
    put<uint8_t>(out, 'T'); put<uint8_t>(out, uint8_t(d_->tows.size()));
    for (const TowT& T : d_->tows) {
        const Tow u = d_->tow_of(T);
        put<uint8_t>(out, uint8_t(u.phase)); put<uint32_t>(out, u.wreck); put3(out, u.car.pos); put<uint16_t>(out, pack_yaw(u.car.yaw));
        put<int8_t>(out, int8_t(std::clamp(int(std::lround(u.car.speed * 4.0f)), -127, 127)));
        put<uint8_t>(out, uint8_t((u.car.beacon ? 1 : 0) | (u.car.parked ? 2 : 0) | (u.car.gone ? 4 : 0) | (u.carrying ? 8 : 0)));
        put<uint8_t>(out, u8(u.bed)); put<uint8_t>(out, u.look); put3(out, u.wpos); put<uint16_t>(out, pack_yaw(u.wyaw));
        put<int8_t>(out, int8_t(std::clamp(int(std::lround(u.wpitch * 100.0f)), -127, 127))); put<uint8_t>(out, uint8_t(std::clamp(int(std::lround(u.whl * 20.0f)), 0, 255)));
    }
}

bool Works::apply(const uint8_t* data, size_t size) {
    const uint8_t* p = data; const uint8_t* e = data + size;
    uint8_t m = 0, ver = 0, n = 0, np = 0;
    if (!get(p, e, m) || !get(p, e, ver) || !get(p, e, n) || !get(p, e, np) || m != 'W' || ver != 1 || n > 16 || np > kPatches) return false;
    std::vector<Unit> us(n);
    for (Unit& u : us) {
        uint8_t ph = 0, fl = 0;
        if (!get(p, e, ph) || !get(p, e, u.job) || !get3(p, e, u.hole) || !get(p, e, u.radius) || !get(p, e, fl) || !get(p, e, u.cones)) return false;
        if (ph >= uint8_t(Phase::kCount) || !std::isfinite(u.radius)) return false;
        u.phase = Phase(ph); u.fill = float(fl) / 255.0f;
        for (int c = 0; c < kCones; ++c) if (!get3(p, e, u.cone[c])) return false;
        for (Car& c : u.car) {
            uint16_t yw = 0; int8_t sp = 0, bd = 0; uint8_t f = 0, ld = 0, tp = 0;
            if (!get3(p, e, c.pos) || !get(p, e, yw) || !get(p, e, sp) || !get(p, e, f) || !get(p, e, ld) || !get(p, e, tp) || !get(p, e, bd)) return false;
            c.yaw = unpack_yaw(yw); c.speed = float(sp) * 0.25f; c.beacon = (f & 1) != 0; c.parked = (f & 2) != 0; c.gone = (f & 4) != 0; c.load = float(ld) / 255.0f; c.tip = float(tp) / 255.0f; c.bend = float(bd) / 200.0f;
        }
        for (Person& q : u.crew) {
            uint8_t f = 0; uint16_t yw = 0;
            if (!get(p, e, f) || !get3(p, e, q.pos) || !get(p, e, yw)) return false;
            q.shown = (f & 1) != 0; q.pose = Pose(std::min<int>((f >> 1) & 7, int(Pose::Run))); q.tool = uint8_t(f >> 5); q.yaw = unpack_yaw(yw);
            q.speed = q.pose == Pose::Walk ? 1.5f : 0.0f;
        }
    }
    std::vector<Patch> ps(np);
    for (Patch& P : ps) { uint16_t yw = 0; if (!get3(p, e, P.pos) || !get(p, e, P.radius) || !get(p, e, yw)) return false; P.yaw = unpack_yaw(yw); }
    std::vector<Tow> ts;
    uint8_t tm = 0, nt = 0;
    if (p < e && get(p, e, tm) && tm == 'T' && get(p, e, nt) && nt <= 8) {
        ts.resize(nt);
        for (Tow& u : ts) {
            uint8_t ph = 0, f = 0, bd = 0, hl = 0; uint16_t yw = 0, wy = 0; int8_t sp = 0, pt = 0;
            if (!get(p, e, ph) || !get(p, e, u.wreck) || !get3(p, e, u.car.pos) || !get(p, e, yw) || !get(p, e, sp) || !get(p, e, f) || !get(p, e, bd) || !get(p, e, u.look) || !get3(p, e, u.wpos) || !get(p, e, wy) || !get(p, e, pt) || !get(p, e, hl)) return false;
            if (ph >= uint8_t(TowPhase::kCount)) return false;
            u.phase = TowPhase(ph); u.car.yaw = unpack_yaw(yw); u.car.speed = float(sp) * 0.25f; u.car.beacon = (f & 1) != 0; u.car.parked = (f & 2) != 0; u.car.gone = (f & 4) != 0; u.carrying = (f & 8) != 0;
            u.bed = float(bd) / 255.0f; u.wyaw = unpack_yaw(wy); u.wpitch = float(pt) * 0.01f; u.whl = float(hl) * 0.05f;
        }
    }
    d_->replica = true;
    d_->snap_a = d_->snap_b.empty() ? us : d_->snap_b;
    d_->snap_b = std::move(us);
    d_->patch = std::move(ps);
    d_->tsnap_a = d_->tsnap_b.empty() ? ts : d_->tsnap_b;
    d_->tsnap_b = std::move(ts);
    d_->gap = std::clamp(d_->since, 0.05f, 1.0f);
    d_->since = 0.0f;
    return true;
}

// ==================================================================== the public face
Works::Works() : d_(new Impl()) {}
Works::~Works() { delete d_; }

bool Works::set_site(const WorksSite& s) {
    d_->site = s;
    d_->site_ok = s.bays.size() >= size_t(kVehicles);
    return d_->site_ok;
}
void Works::set_roads(const std::vector<RoadGraph::LineIn>& lines) { d_->roads.build(lines); }
void Works::set_ground(std::function<float(float, float)> h) { d_->ground = std::move(h); }
void Works::set_space(VehicleSpace* space) {
    if (d_->space && d_->space != space) d_->space->drop_system(VSys::Works);
    d_->space = space;
}
void Works::set_pace(float k) { d_->pace = std::clamp(k, 0.25f, 20.0f); }

void Works::populate(int teams) {
    Impl& w = *d_;
    w.teams.clear(); w.replica = false; w.before.clear();
    if (!w.site_ok) return;
    teams = std::clamp(teams, 0, std::min(kTeams, int(w.site.bays.size()) / kVehicles));
    for (int t = 0; t < teams; ++t) {
        Team T;
        for (int v = 0; v < kVehicles; ++v) {
            Veh& V = T.car[v];
            V.bay = t * kVehicles + v;
            const glm::vec4 b = w.site.bays[size_t(V.bay)];
            V.pos = glm::vec3(b.x, b.y, b.z); V.yaw = b.w; V.parked = true;
            if (v == Tipper) V.load = 1.0f;
        }
        w.teams.push_back(T);
    }
    w.tows.clear(); w.tjobs.clear(); w.tows_before.clear();
    for (size_t i = 0; i < w.site.tow_bays.size() && i < size_t(kTows); ++i) {
        TowT T; T.v.bay = 100 + int(i);
        const glm::vec4 b = w.site.tow_bays[i];
        T.v.pos = glm::vec3(b.x, b.y, b.z); T.v.yaw = b.w; T.v.parked = true;
        w.tows.push_back(T);
    }
}

uint32_t Works::report(glm::vec3 pos, float radius, int road_class, uint32_t hole) {
    if (d_->replica || !std::isfinite(pos.x + pos.y + pos.z) || !(radius > 0.2f)) return 0;
    const int before = d_->queue.open();
    const uint32_t id = d_->queue.report(pos, std::min(radius, 14.0f), road_class, hole);
    if (id && d_->queue.open() > before) d_->say("job %u: a hole of %.1f m at (%.0f, %.0f) in a class %d road; %d jobs wait", id, double(radius), double(pos.x), double(pos.z), road_class, d_->queue.waiting());
    return id;
}
void Works::set_queue(uint32_t job, int vehicles) { d_->queue.set_queue(job, vehicles); }
void Works::cancel_hole(uint32_t hole) {
    if (!hole) return;
    for (const WorksJob& j : d_->queue.jobs())
        if (j.hole == hole && (j.state == WorksJob::Waiting || (j.state == WorksJob::Assigned && j.team >= 0 && size_t(j.team) < d_->teams.size() && d_->teams[size_t(j.team)].phase <= Phase::Cones))) { d_->queue.drop(j.id); break; }
}

void Works::update(float dt) {
    Impl& w = *d_;
    if (w.replica) { w.since += dt; return; }
    w.acc += dt;
    int steps = 0;
    while (w.acc >= kDt && steps < 50) {
        w.acc -= kDt; ++steps;
        w.before.clear();
        for (const Team& T : w.teams) w.before.push_back(w.unit_of(T));
        w.queue.tick(kDt);
        for (int t = 0; t < int(w.teams.size()); ++t) w.publish(t);
        for (int t = 0; t < int(w.teams.size()); ++t) { const auto t0_ = std::chrono::steady_clock::now(); w.step_team(t); w.publish(t); const double ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count(); if (ms_ > 2.0 && w.log.size() < 8000) { char b_[160]; std::snprintf(b_, sizeof(b_), "[works] slow step: %s %d %.2f ms\n", "team", t, ms_); w.log += b_; } }      // (2026-12-05: steps over 2 ms are logged - the frame-stall meter)
        w.tows_before.clear();
        for (const TowT& T : w.tows) w.tows_before.push_back(w.tow_of(T));
        for (TowJob& J : w.tjobs) {
            J.age += kDt; J.since += kDt; J.hold = std::max(0.0f, J.hold - kDt);
            // (no longer told of: gone by itself - unless it is on a winch)
            const bool held = J.truck >= 0 && size_t(J.truck) < w.tows.size() && w.tows[size_t(J.truck)].carrying;
            if ((J.state == TowJob::Waiting || J.state == TowJob::Assigned) && !held && J.since > 6.0f) J.state = TowJob::Dropped;
        }
        if (w.tjobs.size() > 64) w.tjobs.erase(std::remove_if(w.tjobs.begin(), w.tjobs.end(), [](const TowJob& J) { return J.state == TowJob::Done || J.state == TowJob::Dropped; }), w.tjobs.end());
        for (int i = 0; i < int(w.tows.size()); ++i) { const auto t0_ = std::chrono::steady_clock::now(); w.step_tow(i); w.tow_publish(i); const double ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count(); if (ms_ > 2.0 && w.log.size() < 8000) { char b_[160]; std::snprintf(b_, sizeof(b_), "[works] slow step: %s %d %.2f ms\n", "recovery truck", i, ms_); w.log += b_; } }
    }
    if (steps >= 50) w.acc = 0.0f;
}

static void works_tow_blend(const Works::Tow& a, Works::Tow& u, float t) {
    Works::Car& c = u.car; const Works::Car& ca = a.car;
    if (glm::distance(ca.pos, c.pos) < 20.0f) { c.pos = glm::mix(ca.pos, c.pos, t); c.yaw = ca.yaw + std::remainder(c.yaw - ca.yaw, kTwoPi) * t; c.speed = glm::mix(ca.speed, c.speed, t); }
    u.bed = glm::mix(a.bed, u.bed, t);
    if (a.carrying && u.carrying && glm::distance(a.wpos, u.wpos) < 20.0f) { u.wpos = glm::mix(a.wpos, u.wpos, t); u.wyaw = a.wyaw + std::remainder(u.wyaw - a.wyaw, kTwoPi) * t; u.wpitch = glm::mix(a.wpitch, u.wpitch, t); }
}

static void works_blend(const Works::Unit& a, Works::Unit& u, float t) {
    for (int v = 0; v < Works::kVehicles; ++v) {
        const Works::Car& ca = a.car[v]; Works::Car& c = u.car[v];
        if (glm::distance(ca.pos, c.pos) < 20.0f) { c.pos = glm::mix(ca.pos, c.pos, t); c.yaw = ca.yaw + std::remainder(c.yaw - ca.yaw, kTwoPi) * t; c.speed = glm::mix(ca.speed, c.speed, t); }
        c.load = glm::mix(ca.load, c.load, t); c.tip = glm::mix(ca.tip, c.tip, t); c.bend = glm::mix(ca.bend, c.bend, t);
    }
    for (int k = 0; k < Works::kCrew; ++k) {
        const Works::Person& pa = a.crew[k]; Works::Person& p = u.crew[k];
        if (pa.shown && p.shown && glm::distance(pa.pos, p.pos) < 5.0f) { p.pos = glm::mix(pa.pos, p.pos, t); p.yaw = pa.yaw + std::remainder(p.yaw - pa.yaw, kTwoPi) * t; }
    }
}

// ---- THE RECOVERY TRUCKS (2026-12-05)
Works::BedPose Works::tow_bed(float b) {
    // (level: the deck on the sub-frame from just behind the cab, its tail 5.70 m behind the truck's middle, its top 1.30 m
    //  up - assets/towtruck/bed.mesh, tools/truck/make_truck.py TRUCK_TOW; tilted: slid 1 m back and tipped till its tail
    //  is on the road - 6.7 m back, 6 cm up: a slope of 14.7 degrees, its front 1.30 m up over the rear axle)
    b = std::clamp(b, 0.0f, 1.0f);
    const float slide = std::clamp(b / 0.4f, 0.0f, 1.0f), tip = std::clamp((b - 0.25f) / 0.75f, 0.0f, 1.0f);
    const float s1 = slide * slide * (3.0f - 2.0f * slide), t1 = tip * tip * (3.0f - 2.0f * tip);
    BedPose p;
    p.slope = 0.2560f * t1;
    p.tail_along = -5.70f - 1.0f * s1;
    p.tail_h = glm::mix(1.30f, 0.06f, t1);
    return p;
}
void Works::on_bed(float b, float d, float& along, float& h, float& pitch) {
    const BedPose p = tow_bed(b);
    // (the wreck's wheels on the deck: a car's origin is the ground under it - jeep.cpp car_on_ground)
    const float c = std::cos(p.slope), s = std::sin(p.slope);
    along = p.tail_along + d * c;
    h = p.tail_h + d * s;
    pitch = p.slope;
}
uint32_t Works::report_wreck(uint32_t wreck, glm::vec3 pos, float yaw, float hl, float hw, uint8_t look) {
    Impl& w = *d_;
    if (w.replica || w.tows.empty() || wreck == 0 || !std::isfinite(pos.x + pos.y + pos.z)) return 0;
    for (TowJob& J : w.tjobs) {
        if (J.wreck != wreck || (J.state != TowJob::Waiting && J.state != TowJob::Assigned)) continue;
        J.since = 0.0f;
        const bool held = J.truck >= 0 && size_t(J.truck) < w.tows.size() && w.tows[size_t(J.truck)].carrying;
        if (!held) { J.pos = pos; J.yaw = yaw; J.hl = std::max(hl, 1.5f); J.hw = std::max(hw, 0.7f); J.look = look; }
        return J.id;
    }
    TowJob J; J.id = w.tjob_next++; J.wreck = wreck; J.pos = pos; J.yaw = yaw; J.hl = std::max(hl, 1.5f); J.hw = std::max(hw, 0.7f); J.look = look;
    w.tjobs.push_back(J);
    w.say("wreck %u at (%.0f, %.0f) reported: tow job %u", wreck, double(pos.x), double(pos.z), J.id);
    return J.id;
}
void Works::cancel_wreck(uint32_t wreck) {
    for (TowJob& J : d_->tjobs) {
        if (J.wreck != wreck || (J.state != TowJob::Waiting && J.state != TowJob::Assigned)) continue;
        const bool held = J.truck >= 0 && size_t(J.truck) < d_->tows.size() && d_->tows[size_t(J.truck)].carrying;
        if (!held) { J.state = TowJob::Dropped; d_->say("wreck %u went by other means: tow job %u dropped", wreck, J.id); }
    }
}
void Works::set_tow_yard(glm::vec3 top, glm::vec3 gate, glm::vec3 stand) {
    Impl& w = *d_;
    w.yard_top = top; w.yard_gate = gate; w.yard_stand = stand;
    w.yard_ok = std::isfinite(top.x + gate.x + stand.x) && glm::distance(xz(gate), xz(stand)) > 0.5f;
}
void Works::set_tow_bays(const std::vector<glm::vec4>& free_bays) { d_->yard_free = free_bays; }
void Works::tows(std::vector<Tow>& out) const {
    out.clear();
    const Impl& w = *d_;
    if (!w.replica) {
        const float t = std::clamp(w.acc / kDt, 0.0f, 1.0f);
        const bool blend = w.tows_before.size() == w.tows.size();
        for (size_t i = 0; i < w.tows.size(); ++i) {
            Tow u = w.tow_of(w.tows[i]);
            if (blend) works_tow_blend(w.tows_before[i], u, t);
            out.push_back(u);
        }
        return;
    }
    const float t = std::clamp(w.since / std::max(w.gap, 0.05f), 0.0f, 1.0f);
    for (size_t i = 0; i < w.tsnap_b.size(); ++i) {
        Tow u = w.tsnap_b[i];
        if (i < w.tsnap_a.size()) works_tow_blend(w.tsnap_a[i], u, t);
        out.push_back(u);
    }
}
bool Works::can_take(int which) const {
    const Impl& w = *d_;
    if (w.replica || which < 0) return false;
    if (which < kTeams * 2) {
        const size_t t = size_t(which / 2);
        if (t >= w.teams.size() || w.teams[t].phase != Phase::Ready) return false;
        const Veh& V = w.teams[t].car[which % 2 == 0 ? Tipper : Van];
        return V.parked && V.gone <= 0.0f;
    }
    // (2026-12-05: kTeams*2 + kTows + t team t's roller - in its bay as the others; docs/ARCHITECTURE.md "Every vehicle with wheels is drivable")
    if (which >= kTeams * 2 + kTows) {
        const size_t t = size_t(which - kTeams * 2 - kTows);
        if (t >= w.teams.size() || w.teams[t].phase != Phase::Ready) return false;
        const Veh& V = w.teams[t].car[Roller];
        return V.parked && V.gone <= 0.0f;
    }
    const size_t i = size_t(which - kTeams * 2);
    if (i >= w.tows.size()) return false;
    const TowT& T = w.tows[i];
    return T.phase == TowPhase::Ready && T.v.parked && T.v.gone <= 0.0f;
}
bool Works::take(int which) {
    if (!can_take(which)) return false;
    Impl& w = *d_;
    const bool roller = which >= kTeams * 2 + kTows;
    Veh& V = roller ? w.teams[size_t(which - kTeams * 2 - kTows)].car[Roller]
                    : which < kTeams * 2 ? w.teams[size_t(which / 2)].car[which % 2 == 0 ? Tipper : Van] : w.tows[size_t(which - kTeams * 2)].v;
    V.gone = kTakenBack; V.speed = 0.0f;
    if (which < kTeams * 2 || roller) V.wait = std::max(V.wait, 1.0f);      // (the team stays in its bays until a new one stands there)
    w.say("%s taken by a player: a new one in %.0f s", roller ? "a roller" : which < kTeams * 2 ? (which % 2 == 0 ? "a tipper" : "a van") : "a recovery truck", double(kTakenBack));
    return true;
}
int Works::towed() const { return d_->n_towed; }

void Works::units(std::vector<Unit>& out) const {
    out.clear();
    const Impl& w = *d_;
    if (!w.replica) {
        const float t = std::clamp(w.acc / kDt, 0.0f, 1.0f);
        const bool blend = w.before.size() == w.teams.size();
        for (size_t i = 0; i < w.teams.size(); ++i) {
            Unit u = w.unit_of(w.teams[i]);
            if (blend) works_blend(w.before[i], u, t);
            out.push_back(u);
        }
        return;
    }
    const float t = std::clamp(w.since / std::max(w.gap, 0.05f), 0.0f, 1.0f);
    for (size_t i = 0; i < w.snap_b.size(); ++i) {
        Unit u = w.snap_b[i];
        if (i < w.snap_a.size()) works_blend(w.snap_a[i], u, t);
        out.push_back(u);
    }
}
void Works::patches(std::vector<Patch>& out) const { out = d_->patch; }
std::vector<Works::Event> Works::take_events() { std::vector<Event> e; e.swap(d_->events); return e; }
bool Works::replica() const { return d_->replica; }
const WorksQueue& Works::queue() const { return d_->queue; }
const RoadGraph& Works::roads() const { return d_->roads; }
int Works::repaired() const { return d_->n_repaired; }
int Works::gave_up() const { return d_->n_gave_up; }
std::string Works::take_log() { std::string s; s.swap(d_->log); return s; }

void Works::test_near_job(int t, float metres) {
    if (t < 0 || size_t(t) >= d_->teams.size()) return;
    Team& T = d_->teams[size_t(t)];
    if (T.phase != Phase::Out) return;
    for (int v = 0; v < kVehicles; ++v) {
        Veh& V = T.car[v];
        if (V.parked || V.drv.p.size() < 2) continue;
        V.wait = 0.0f;
        while (!V.next.empty()) { V.drv = V.next.front(); V.next.erase(V.next.begin()); }
        V.drv.at = std::max(0.0f, V.drv.length() - metres);
        V.pos = V.drv.point(V.drv.at); V.yaw = yaw_of(V.drv.dir(V.drv.at)); V.axle_ok = false; V.speed = 0.0f;
    }
}

std::string Works::describe() const {
    std::string s;
    char b[320];
    const Impl& w = *d_;
    std::snprintf(b, sizeof(b), "queue: %d waiting, %d open; %d repaired, %d legs given up\n", w.queue.waiting(), w.queue.open(), w.n_repaired, w.n_gave_up);
    s += b;
    for (size_t t = 0; t < w.teams.size(); ++t) {
        const Team& T = w.teams[t];
        if (T.phase == Phase::Ready) continue;
        std::snprintf(b, sizeof(b), "team %zu: %s, job %u, fill %.2f, cones %d; tipper (%.0f, %.0f) %.1f m/s load %.2f; roller (%.0f, %.0f) %.1f m/s; van (%.0f, %.0f) %.1f m/s\n", t, works_phase_name(T.phase), T.job, double(T.fill),
                      int(std::count_if(T.cone, T.cone + kCones, [&](const glm::vec3& q) { return (T.cones >> (&q - T.cone)) & 1u; })), double(T.car[0].pos.x), double(T.car[0].pos.z), double(T.car[0].speed), double(T.car[0].load), double(T.car[1].pos.x), double(T.car[1].pos.z), double(T.car[1].speed),
                      double(T.car[2].pos.x), double(T.car[2].pos.z), double(T.car[2].speed));
        s += b;
    }
    for (size_t i = 0; i < w.tows.size(); ++i) {
        const TowT& T = w.tows[i];
        if (T.phase == TowPhase::Ready) continue;
        std::snprintf(b, sizeof(b), "recovery truck %zu: phase %d, wreck %u, (%.0f, %.0f) %.1f m/s, bed %.2f, winch %.2f%s\n", i, int(T.phase), T.wreck, double(T.v.pos.x), double(T.v.pos.z), double(T.v.speed), double(T.bed), double(T.winch), T.carrying ? ", carrying" : "");
        s += b;
    }
    return s;
}

const char* works_phase_name(Works::Phase p) {
    static const char* k[] = { "ready", "on its way", "setting cones", "the tipper turns", "the tipper backs up", "tipping", "raking", "rolling", "collecting cones", "driving home" };
    const int i = int(p);
    return i >= 0 && i < int(sizeof(k) / sizeof(k[0])) ? k[i] : "?";
}

}  // namespace vibe::npc
