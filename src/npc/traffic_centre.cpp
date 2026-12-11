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
    bool box_stands = false;
    near.clear();
    V.around(J.centre, J.box_r + 8.0f, near);
    for (const VBox* b : near)
        if (is_vehicle(*b) && !(b->flags & kVsParked) && glm::distance(b->c, J.centre) < J.box_r) { ++J.box; if (glm::length(b->vel) < 1.0f) { box_stands = true; J.box_dir = b->fwd(); } }
    J.box_stand = (box_stands && J.stage == 0) ? J.box_stand + dt : 0.0f;
    for (TcApproach& A : J.app) {
        const glm::vec2 right(-A.dir.y, A.dir.x);
        near.clear();
        V.around(A.stop - A.dir * (kSirenZone * 0.5f), kSirenZone * 0.5f + 12.0f, near);
        A.queued = 0; A.present = false; A.siren = false;
        std::vector<uint32_t> now;
        bool head_stands = false;
        float head_d = 1e9f, head_v = 0.0f;      // (the first car before the line: its nose's distance to it, its speed)
        for (const VBox* b : near) {
            if (!is_vehicle(*b) || (b->flags & kVsParked)) continue;
            const glm::vec2 rel = b->c - A.stop;
            const float along = glm::dot(rel, A.dir) + b->hl;      // (its nose: 0 at the line, negative before it)
            const float lat = std::abs(glm::dot(rel, right));
            if (along > 1.5f || along < -kSirenZone || glm::dot(b->fwd(), A.dir) < 0.5f) continue;
            if (lat > A.half + 0.04f * -std::min(along, 0.0f)) continue;      // (in its lane; wider far off: the road bends)
            if ((b->flags & kVsSiren) != 0) A.siren = true;
            if (along < -kZone) continue;
            const float v = glm::length(b->vel);
            if (v < 2.0f) { ++A.queued; A.delay += dt; }
            if (along > -kClose) A.present = true;
            if (along > -25.0f && v < 1.0f) head_stands = true;
            if (along > -14.0f) now.push_back(b->key);
            if (along <= 0.0f && -along < head_d) { head_d = -along; head_v = v; }
        }
        // (through: was at the line, is there no more)
        for (uint32_t k : A.near_) if (std::find(now.begin(), now.end(), k) == now.end()) ++A.passed;
        A.near_ = std::move(now);
        // KEEP THE BOX CLEAR: somebody stands in the lane straight on beyond the middle, his tail within a car's length of the box
        bool exit_full = false;
        if (A.keep_clear) {
            const glm::vec2 lane0 = A.stop;      // (the lane's line: through its stop line, along its way)
            near.clear();
            V.around(J.centre + A.dir * J.box_r, 14.0f, near);
            for (const VBox* b : near) {
                if (!is_vehicle(*b) || (b->flags & kVsParked) || glm::dot(b->fwd(), A.dir) < 0.5f || glm::length(b->vel) > 0.7f) continue;
                const float a = glm::dot(b->c - J.centre, A.dir), tail = a - b->hl;
                const float lat = std::abs(glm::dot(b->c - lane0, right));
                if (tail > J.box_r * 0.4f && tail < J.box_r + 6.0f && lat < A.half + 0.04f * glm::dot(b->c - lane0, A.dir)) exit_full = true;
            }
        }
        const bool can_stop = head_d >= 1e8f || head_v < 0.8f || head_d >= head_v * 0.7f + head_v * head_v / 6.4f + 2.0f;
        A.kc = exit_full && (A.kc || can_stop);
        A.blocked = (head_stands && !A.kc && J.stage == 0 && green_in(A, J.phase)) ? A.blocked + dt : 0.0f;
    }
}

void TrafficCentre::tick(float dt, const VehicleSpace& V) {
    for (TcJunction& J : j_) {
        measure(J, V, dt);
        J.t += dt;
        std::vector<int> queue(size_t(std::max(J.n_phase, 1)), 0);
        int siren = -1;
        bool cur_present = false;
        int turn_call = -1;
        // (who stands in the middle waits to turn across the way he meets: his own way's turn is called - the approach with a
        //  turn whose way he faces most. A T junction has one such approach; a crossroads two, and the wrong one would give
        //  the oncoming stream he waits for its green alone - 2026-12-11)
        int box_turner = -1;
        { float best = -2.0f; for (size_t a = 0; a < J.app.size(); ++a) { const TcApproach& A = J.app[a]; if (A.turn < 0) continue; const float d = glm::dot(J.box_dir, A.dir); if (d > best) { best = d; box_turner = int(a); } } }
        for (size_t a = 0; a < J.app.size(); ++a) {
            const TcApproach& A = J.app[a];
            if (A.phase < 0 || A.phase >= J.n_phase) continue;
            const bool g = green_in(A, J.phase);
            if (!g) queue[size_t(A.phase)] += A.queued + ((A.present && A.queued == 0) ? 1 : 0);
            if (A.siren && siren < 0) siren = g ? J.phase : A.phase;
            if (g && A.present) cur_present = true;
            // (THE PROTECTED TURN: its lane stands at green - somebody at its head waits to turn across the oncoming traffic -
            //  or he stands in the middle: its own phase is called, in which the oncoming way has red)
            if (g && J.stage == 0 && A.turn >= 0 && A.turn < J.n_phase && A.turn != J.phase && (A.blocked > kTurnCall || (J.box_stand > kTurnCall && int(a) == box_turner))) { queue[size_t(A.turn)] += std::max(A.queued, 1); turn_call = A.turn; }
        }
        // (the walkers' green: a zebra over a side road comes with phase 0, one over the main road with a side road's)
        for (int p = 0; p < J.n_phase && p < 32; ++p) if ((J.ped_call >> p & 1u) && p != J.phase) queue[size_t(p)] += 1;
        // the stream that waits with the longest queue - and a vehicle more for every kAge seconds it has waited (2026-12-11: at
        // the crossroads a walker's call kept one side road's queue a car longer than the other's, and the other never won)
        J.waited.resize(size_t(std::max(J.n_phase, 1)), 0.0f);
        for (int p = 0; p < J.n_phase; ++p) J.waited[size_t(p)] = (p != J.phase && queue[size_t(p)] > 0) ? J.waited[size_t(p)] + dt : 0.0f;
        auto score = [&](int p) { return float(queue[size_t(p)]) + J.waited[size_t(p)] / kAge; };
        int other = -1;
        for (int p = 0; p < J.n_phase; ++p)
            if (p != J.phase && queue[size_t(p)] > 0 && (other < 0 || score(p) > score(other))) other = p;
        if (J.stage == 0) {
            J.gap = cur_present ? 0.0f : J.gap + dt;
            int to = -1; const char* why = "";
            if (siren >= 0 && siren != J.phase) { if (J.t >= 3.0f) { to = siren; why = "a siren"; } }
            else if (siren == J.phase) { /* (it keeps its green) */ }
            else if (turn_call >= 0 && J.t >= kMinGreen) { to = turn_call; why = "a turn held its lane"; }
            else if (other >= 0 && J.t >= kMinGreen && J.gap >= kGap) { to = other; why = "ran empty"; }
            else if (other >= 0 && J.t >= J.max_green) { to = other; why = "its longest green"; }
            else if (other < 0 && J.phase != 0 && J.t >= kMinGreen && J.gap >= kGap + 1.5f) { to = 0; why = "back to rest"; }
            if (to >= 0) { J.next = to; J.stage = 1; J.t = 0.0f; J.why = why; if (siren == to) ++J.n_siren; }
        } else if (J.stage == 1) {
            if (J.t >= kAmber) { J.stage = 2; J.t = 0.0f; }
        } else {
            // (a way that keeps its green into the next phase drives on through the middle: no waiting for it to be empty)
            bool keeps = false;
            for (const TcApproach& A : J.app) if (green_in(A, J.phase) && green_in(A, J.next)) keeps = true;
            if (J.t >= kAllRed && (((J.box == 0 || keeps) && J.walkers == 0) || J.t >= kBoxWait)) {
                if (J.t > kAllRed + 1.0f) ++J.n_box;      // (it waited for the middle to clear)
                J.phase = J.next; J.stage = 0; J.t = 0.0f; J.gap = 0.0f; ++J.n_green;
                J.max_green = std::clamp(8.0f + 2.2f * float(queue[size_t(J.phase)]), 10.0f, kMaxGreen);
                { bool own = false; for (const TcApproach& A : J.app) if (A.phase == J.phase) own = true; if (!own) J.max_green = kTurnGreen; }      // (a turn's phase: short)
                if (J.max_green > 30.0f) ++J.n_long;
            }
        }
    }
}

int TrafficCentre::light(int j, int approach) const {
    if (j < 0 || j >= int(j_.size())) return 0;
    const TcJunction& J = j_[size_t(j)];
    if (approach < 0 || approach >= int(J.app.size())) return 0;
    const TcApproach& A = J.app[size_t(approach)];
    if (!green_in(A, J.phase)) return 2;
    return (J.stage != 0 && green_in(A, J.next)) ? 0 : J.stage;      // (it keeps its green into the next phase)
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
