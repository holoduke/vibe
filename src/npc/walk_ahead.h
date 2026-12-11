#pragma once
// WALK AHEAD (2026-12-11, the owner: "people ... when they make a turn it looks very robotic"): where somebody who walks a
// planned way will be over the next 1.4 seconds - for the animation (motion matching wants the trajectory ahead, a turn
// before it is made, and where a walk will stop and which way the body will face there).
//
// WHO FILLS IT: the NPC world (npc::World, npc_people.cpp follow_plan / publish_ahead) at each step of a walker that follows
// a planned way (npc/walk_path.h: a navmesh path or the site graph's nodes, then the GoPoints after it - to a seat, a spot,
// a car door). Nobody else: n == 0 means "no plan now" (standing, sitting, in a car, the crowd running, a hiker, a runner,
// a commuter, a fight) - use the view's own speed and yaw then.
//
// HOW TO READ IT (any thread, no lock):
//     npc::WalkAhead wa; npc::WalkStop st; float lag = 0.0f;
//     if (world.walk_ahead(view.id, wa, &st, &lag) && wa.n > 0) { ... }
//   view.id is npc::View::id (the person's number). The samples are in WORLD x/z (pos.x = world x, pos.y = world z), at
//   t seconds after the state of the walker's last step (World::state()); World::views() shows a blend that is `lag`
//   seconds BEHIND that state (0 .. kStep), so a sample is `t + lag` seconds ahead of what is drawn this frame.
//   dir is the unit way the body means to face there (the path's tangent: x/z, 0 yaw = (0, -1), as View::yaw), speed
//   the planned speed (m/s). The heights are the floor's - the view's pos.y; the path is level enough not to need them.
//   WalkStop: the planned way ENDS with a stop (a seat, a spot, a car door, the end of a GoPoint): stop pos and the
//   facing he will turn to there (a seat: the way he sits; a spot: the way he stands), `in` seconds from now as planned
//   (-1: beyond 6 s), `step` the NPC world's step count when it was written.
//
// THREADS: the writer is the thread that steps the NPC world (the game's frame thread today); every slot is a SEQLOCK
// (WalkAheadSlot below): the reader copies and retries if a write came in between - never blocked, never torn.
//
// MULTIPLAYER: the walkers are the host's (the NPC world steps only on the authority). A client's World is a replica:
// walk_ahead() returns false there - nothing is sent over the wire (no protocol change); a client's animation uses the
// views' own motion.
#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include <glm/glm.hpp>

namespace vibe::npc {

struct WalkAhead { uint8_t n; float t[6]; glm::vec2 pos[6]; glm::vec2 dir[6]; float speed[6]; };

// Sample times, seconds after the walker's step.
constexpr float kWalkAheadT[6] = { 0.2f, 0.4f, 0.6f, 0.8f, 1.0f, 1.4f };

// The stop at the end of the planned way (see above).
struct WalkStop {
    bool      stop = false;
    glm::vec2 pos{0.0f};
    glm::vec2 dir{0.0f, -1.0f};
    float     in = -1.0f;
    uint32_t  step = 0;
};

// One walker's slot: a sequence lock over the two structs, stored as relaxed atomic words (so a reader that races a writer
// reads stale or mixed words - and throws them away - but never has undefined behaviour). One writer.
class WalkAheadSlot {
public:
    struct Data { WalkAhead ahead; WalkStop stop; };
    static_assert(std::is_trivially_copyable_v<WalkAhead> && std::is_trivially_copyable_v<WalkStop>);
    static constexpr size_t kWords = (sizeof(Data) + 3) / 4;

    WalkAheadSlot() { for (auto& w : w_) w.store(0u, std::memory_order_relaxed); }

    void write(const WalkAhead& a, const WalkStop& s) {
        Data d; std::memset(&d, 0, sizeof d); d.ahead = a; d.stop = s;
        uint32_t words[kWords] = {}; std::memcpy(words, &d, sizeof d);
        const uint32_t q = seq_.load(std::memory_order_relaxed);
        seq_.store(q + 1u, std::memory_order_relaxed);                 // (odd: a write is under way)
        std::atomic_thread_fence(std::memory_order_release);
        for (size_t i = 0; i < kWords; ++i) w_[i].store(words[i], std::memory_order_relaxed);
        seq_.store(q + 2u, std::memory_order_release);
    }
    // False only if a writer kept it busy for every try (it writes a few times a second: does not happen).
    bool read(WalkAhead& a, WalkStop& s) const {
        for (int tries = 0; tries < 64; ++tries) {
            const uint32_t q0 = seq_.load(std::memory_order_acquire);
            if (q0 & 1u) continue;
            uint32_t words[kWords];
            for (size_t i = 0; i < kWords; ++i) words[i] = w_[i].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) != q0) continue;
            Data d; std::memcpy(&d, words, sizeof d);
            a = d.ahead; s = d.stop;
            return true;
        }
        return false;
    }
    void clear() { WalkAhead a; std::memset(&a, 0, sizeof a); write(a, WalkStop{}); }

private:
    std::atomic<uint32_t> seq_{0u};
    std::atomic<uint32_t> w_[kWords];
};

}  // namespace vibe::npc
