// The traffic centre: what it measures, how it decides (traffic_centre.h).
#include "npc/traffic_centre.h"

#include "npc/vehicle_space.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vibe::npc {

namespace {
constexpr float kZone = 90.0f;      // how far up an approach it looks for the queue
constexpr float kSirenZone = 160.0f;
constexpr float kClose = 40.0f;     // "somebody is coming"
bool is_vehicle(const VBox& b) {
    const VSys s = vs_sys(b.key);
    return s != VSys::None && s != VSys::Walker && s != VSys::People && s != VSys::Hazard && !(b.flags & kVsPerson);
}
}  // namespace

void TrafficCentre::measure(TcJunction& J, const VehicleSpace& V, float dt) {
    std::vector<const VBox*> near;
    J.box = 0;
    near.clear();
    V.around(J.centre, J.box_r + 8.0f, near);
    for (const VBox* b : near)
        if (is_vehicle(*b) && !(b->flags & kVsParked) && glm::distance(b->c, J.centre) < J.box_r) ++J.box;
    for (TcApproach& A : J.app) {
        const glm::vec2 right(-A.dir.y, A.dir.x);
        near.clear();
        V.around(A.stop - A.dir * (kSirenZone * 0.5f), kSirenZone * 0.5f + 12.0f, near);
        A.queued = 0; A.present = false; A.siren = false;
        std::vector<uint32_t> now;
        for (const VBox* b : near) {
            if (!is_vehicle(*b) || (b->flags & kVsParked)) continue;
            const glm::vec2 rel = b->c - A.stop;
            const float along = glm::dot(rel, A.dir) + b->hl;      // (its nose: 0 at the line, negative before it)
            const float lat = std::abs(glm::dot(rel, right));
            if (along > 1.5f || along < -kSirenZone || glm::dot(b->fwd(), A.dir) < 0.5f) continue;
            if (lat > 2.2f + 0.04f * -std::min(along, 0.0f)) continue;      // (in its lane; wider far off: the road bends)
            if ((b->flags & kVsSiren) != 0) A.siren = true;
            if (along < -kZone) continue;
            const float v = glm::length(b->vel);
            if (v < 2.0f) { ++A.queued; A.delay += dt; }
            if (along > -kClose) A.present = true;
            if (along > -14.0f) now.push_back(b->key);
        }
        // (through: was at the line, is there no more)
        for (uint32_t k : A.near_) if (std::find(now.begin(), now.end(), k) == now.end()) ++A.passed;
        A.near_ = std::move(now);
    }
}

void TrafficCentre::tick(float dt, const VehicleSpace& V) {
    for (TcJunction& J : j_) {
        measure(J, V, dt);
        J.t += dt;
        std::vector<int> queue(size_t(std::max(J.n_phase, 1)), 0);
        int siren = -1;
        bool cur_present = false;
        for (const TcApproach& A : J.app) {
            if (A.phase < 0 || A.phase >= J.n_phase) continue;
            queue[size_t(A.phase)] += A.queued + ((A.present && A.queued == 0 && A.phase != J.phase) ? 1 : 0);
            if (A.siren && siren < 0) siren = A.phase;
            if (A.phase == J.phase && A.present) cur_present = true;
        }
        int other = -1;      // the stream that waits with the longest queue
        for (int p = 0; p < J.n_phase; ++p)
            if (p != J.phase && queue[size_t(p)] > 0 && (other < 0 || queue[size_t(p)] > queue[size_t(other)])) other = p;
        if (J.stage == 0) {
            J.gap = cur_present ? 0.0f : J.gap + dt;
            int to = -1; const char* why = "";
            if (siren >= 0 && siren != J.phase) { if (J.t >= 3.0f) { to = siren; why = "a siren"; } }
            else if (siren == J.phase) { /* (it keeps its green) */ }
            else if (other >= 0 && J.t >= kMinGreen && J.gap >= kGap) { to = other; why = "ran empty"; }
            else if (other >= 0 && J.t >= J.max_green) { to = other; why = "its longest green"; }
            else if (other < 0 && J.phase != 0 && J.t >= kMinGreen && J.gap >= kGap + 1.5f) { to = 0; why = "back to rest"; }
            if (to >= 0) { J.next = to; J.stage = 1; J.t = 0.0f; J.why = why; if (siren == to) ++J.n_siren; }
        } else if (J.stage == 1) {
            if (J.t >= kAmber) { J.stage = 2; J.t = 0.0f; }
        } else {
            if (J.t >= kAllRed && (J.box == 0 || J.t >= kBoxWait)) {
                if (J.t > kAllRed + 1.0f) ++J.n_box;      // (it waited for the middle to clear)
                J.phase = J.next; J.stage = 0; J.t = 0.0f; J.gap = 0.0f; ++J.n_green;
                J.max_green = std::clamp(8.0f + 2.2f * float(queue[size_t(J.phase)]), 10.0f, kMaxGreen);
                if (J.max_green > 30.0f) ++J.n_long;
            }
        }
    }
}

int TrafficCentre::light(int j, int approach) const {
    if (j < 0 || j >= int(j_.size())) return 0;
    const TcJunction& J = j_[size_t(j)];
    if (approach < 0 || approach >= int(J.app.size())) return 0;
    return J.app[size_t(approach)].phase == J.phase ? J.stage : 2;
}

std::string TrafficCentre::report(float seconds) {
    std::string out;
    char b[320];
    for (TcJunction& J : j_) {
        static const char* st[3] = { "green", "amber", "all red" };
        std::snprintf(b, sizeof(b), "junction %s: phase %d %s for %.0f s (%s), %d in the middle; %d greens, measures: %d for a siren, %d waits for the middle, %d long greens;",
                      J.name.c_str(), J.phase, st[std::clamp(J.stage, 0, 2)], double(J.t), J.why, J.box, J.n_green, J.n_siren, J.n_box, J.n_long);
        out += b;
        for (TcApproach& A : J.app) {
            std::snprintf(b, sizeof(b), " %s: queue %d, %d through (%.1f/min), mean wait %.0f s;", A.name.c_str(), A.queued, A.passed,
                          double(A.passed) * 60.0 / std::max(double(seconds), 1.0), A.passed > 0 ? double(A.delay) / double(A.passed) : double(A.delay));
            out += b;
            A.passed = 0; A.delay = 0.0f;
        }
        out += '\n';
        J.n_green = J.n_siren = J.n_box = J.n_long = 0;
    }
    for (const Closure& c : closed_) {
        std::snprintf(b, sizeof(b), "road closed at (%.0f, %.0f) on %s\n", double(c.p.x), double(c.p.y), c.road.c_str());
        out += b;
    }
    return out;
}

}  // namespace vibe::npc
