// GATES THAT WORK (2026-12-02, the owner: "make gates at entrances really working. Car approaches, gate
// opens, gate closes. Real check of a car. At the airbase a scanner and 2 gates, so a car waits in a
// scanning area").
//
// One barrier is one boom across one lane. It is DOWN until a vehicle STANDS before it; then the vehicle is
// CHECKED (it has to stay there that long), the boom RISES, stays UP while the vehicle drives under it, and
// FALLS behind it. What it knows of the road it reads from the one space of all vehicles
// (npc/vehicle_space.h) - every system's cars and the players' - so nothing has to tell it who comes.
//
// A LOCK is two barriers one after the other on the same lane (the airbase's scanner): each has `after` =
// the other one and rises only while that one is down; the first one also has `need_clear` - it lets
// nobody in while somebody is still between the two. So exactly one vehicle stands in the bay, with both
// booms down, for as long as the second one's check takes: that is the scan.
//
// Who stops for a boom that is down is not decided here: the engine lays a bar on the lane, as it does for
// a red light (vk_engine/gates.cpp, vk_engine/signals.cpp).
#pragma once

#include "npc/vehicle_space.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::npc {

struct GateBarrier {
    // where: on the lane's middle where the boom crosses it, and the way the lane is driven
    glm::vec2 at{0.0f}, dir{0.0f, 1.0f};
    float half_w = 1.6f;        // the lane's half width
    // its rules
    float check_s = 2.0f;       // how long a vehicle stands before the boom before it rises
    float approach = 12.0f;     // a vehicle whose nose is within this of the boom is "at the gate"
    float beyond = 7.0f;        // the stretch past the boom `need_clear` looks at
    bool  need_clear = false;   // rises only while nobody is on that stretch (a lock's first boom: the bay)
    bool  tailgate = false;     // stays up for the next one that is already waiting (a car park's boom)
    int   after = -1;           // a lock: rises only while that barrier is down
    // its state
    enum St { Down, Check, Rising, Up, Falling };
    St    st = Down;
    float t = 0.0f;             // seconds in Check, or since the boom was up / somebody was last under it
    float up = 0.0f;            // 0 down .. 1 up
    bool  passed = false;       // somebody has driven under it since it rose
    bool  was_under = false;    // (somebody was under it at the last step)
    int   through = 0;          // how many vehicles have driven under it (a count for the logs: each one that came under it)
    bool  blocks() const { return st == Down || st == Check || st == Falling; }
    bool  green() const { return st == Rising || st == Up; }
};

// What a barrier sees on its lane.
struct GateSeen {
    bool waiting = false;       // a vehicle before the boom, within `approach`
    bool standing = false;      // ... that stands, its nose within 5.5 m of the boom
    bool under = false;         // a vehicle across the boom's line
    bool beyond = false;        // a vehicle on the stretch past it
};

constexpr float kGateBoomS = 1.3f;      // seconds the boom takes to rise or fall
// THE WAY OUT of a guarded gate (2026-12-07, the airbase's third round): whoever leaves was checked on the way in - an
// induction loop lifts the boom after a moment and it stays up for the next car that follows (tailgate). At the 1.5 s
// check of the way in, the airbase's way out let a car out every 7 - 8 s, and at the evening's rate that was all it could.
constexpr float kGateOutCheckS = 0.5f;

inline GateSeen gate_look(const GateBarrier& b, const VehicleSpace& V) {
    GateSeen s;
    std::vector<const VBox*> found;
    V.around(b.at, b.approach + b.beyond + 8.0f, found);
    const glm::vec2 r(-b.dir.y, b.dir.x);
    for (const VBox* v : found) {
        if (vs_sys(v->key) == VSys::None || vs_sys(v->key) == VSys::Hazard || (v->flags & kVsPerson)) continue;       // (the bars; people on foot)
        const glm::vec2 d = v->c - b.at;
        const float u = glm::dot(d, b.dir), w = glm::dot(d, r);
        if (std::abs(w) > b.half_w) continue;                                       // (its middle is in another lane)
        const float eu = std::abs(glm::dot(v->fwd(), b.dir)) * v->hl + std::abs(glm::dot(v->right(), b.dir)) * v->hw;
        const float lo = u - eu, hi = u + eu;
        if (hi > -0.4f && lo < 0.8f) s.under = true;
        else if (hi <= -0.4f && hi > -b.approach) {
            s.waiting = true;
            if (hi > -5.5f && glm::length(v->vel) < 0.7f) s.standing = true;
        }
        if (hi > 0.8f && lo < b.beyond) s.beyond = true;
    }
    return s;
}

// One step. lock_down: the barrier `after` is down (true when there is none).
inline void gate_step(GateBarrier& b, const GateSeen& s, bool lock_down, float dt) {
    if (s.under && !b.was_under) ++b.through;
    b.was_under = s.under;
    const float rate = dt / kGateBoomS;
    switch (b.st) {
    case GateBarrier::Down:
        b.up = 0.0f;
        if (s.under) { b.st = GateBarrier::Rising; break; }                         // (never a boom on a roof)
        if (s.standing && lock_down && !(b.need_clear && s.beyond)) { b.st = GateBarrier::Check; b.t = 0.0f; }
        break;
    case GateBarrier::Check:
        if (s.under) { b.st = GateBarrier::Rising; break; }
        if (!s.waiting || !lock_down) { b.st = GateBarrier::Down; break; }          // (it left; or the lock opened behind it)
        b.t += dt;
        if (b.t >= b.check_s) b.st = GateBarrier::Rising;
        break;
    case GateBarrier::Rising:
        b.up = std::min(1.0f, b.up + rate);
        if (b.up >= 1.0f) { b.st = GateBarrier::Up; b.t = 0.0f; b.passed = false; }
        break;
    case GateBarrier::Up:
        b.up = 1.0f;
        b.t += dt;
        if (s.under) { b.passed = true; b.t = 0.0f; break; }
        if (b.passed) { if (!(b.tailgate && s.waiting && b.t < 20.0f)) b.st = GateBarrier::Falling; }
        else if ((!s.waiting && b.t > 2.5f) || b.t > 25.0f) b.st = GateBarrier::Falling;      // (it never came through)
        break;
    case GateBarrier::Falling:
        if (s.under) { b.st = GateBarrier::Rising; break; }
        b.up = std::max(0.0f, b.up - rate);
        if (b.up <= 0.0f) b.st = GateBarrier::Down;
        break;
    }
}

}  // namespace vibe::npc
