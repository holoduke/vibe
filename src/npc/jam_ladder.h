#pragma once
// THE JAM LADDER (2026-12-05; the owner: "I noticed a huge traffic jam, all waiting for a hole in the road. Make more
// alternative actions to make sure people don't remain in traffic forever"). Pure numbers, no world: what a driver who
// stands in a queue does next, by how long he has stood and by what the road lets him do. Every system that drives
// (npc/commute.cpp, npc/npc_traffic.cpp) asks the same rules; tests/test_jam_ladder.cpp ([jam]).
//
// Each driver has his own PATIENCE (jam_patience: a factor 0.6 - 1.6 on every wait, the same driver the same every
// run). The rungs, tried from the top each time he looks, the first that is possible wins:
//   ROUND  what stands for good (a hole, a wreck) and a way round is there: round it (the systems' planners).
//   TURN   a turn in the road fits here and the TURN TOKEN of this stretch is his (one car turns at a time, of either
//          direction - turning out of a queue does not itself become the next deadlock): after `turn` seconds when the
//          road ahead is known blocked, four times that behind a queue of which nothing is known.
//   BACK   no turn fits where he stands but nothing is behind him: he backs along his own way to where one does.
//   PARK   the last rung: stood `park` seconds and a free place OFF THE LANE within reach - he parks there, gets out and
//          walks. Never in the lane: with no such place he waits (the queue behind is taken down from its back, so a
//          place comes free).
//   WAIT   none of these yet.
//   (LEAVE, beyond the ladder: jam_leave - a car that cannot move at all is left as a wreck, the driver walks.)
// The longest wait is bounded by the rungs' times x 1.6 for every car that has a rung open; a car with none open waits
// for the one behind it to leave, which has one (the last of a queue can always back or turn).
#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace vibe::npc {

// A driver's patience: the factor on every wait of the ladder, from 0.6 (in a hurry) to 1.6 (calm). `who`: anything
// that names the driver for good (a commuter's number, a traffic car's key).
inline float jam_patience(uint32_t who) {
    uint32_t h = who * 2654435761u + 0x9E3779B9u;
    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; h *= 3266489917u; h ^= h >> 16;
    return 0.6f + float(h % 1001u) / 1000.0f;
}

enum class JamRung : uint8_t { Wait = 0, Round, Turn, Back, Park };
inline const char* jam_rung_name(JamRung r) {
    switch (r) { case JamRung::Round: return "goes round"; case JamRung::Turn: return "turns round"; case JamRung::Back: return "backs up to turn";
                 case JamRung::Park: return "parks off the lane and walks"; default: return "waits"; }
}

// What the driver knows and what the road lets him do, as he looks.
struct JamSeen {
    float stood = 0.0f;        // seconds since he last made two metres
    float patience = 1.0f;     // jam_patience
    bool  forgood = false;     // what holds the queue will not move by itself (seen, or told: the road is closed ahead)
    bool  can_round = false;   // a way round is there now
    bool  can_turn = false;    // a turn in the road fits here (the token is asked separately: JamTokens)
    bool  can_back = false;    // nothing behind him within reach, and a turn fits further back along his way
    bool  can_park = false;    // a free place off the lane within reach
};
// The rungs' waits in seconds (x patience).
struct JamTimes { float round = 3.0f, turn = 30.0f, back = 45.0f, park = 150.0f, unknown = 4.0f; };

inline JamRung jam_choose(const JamSeen& s, const JamTimes& t = JamTimes{}) {
    const float p = std::clamp(s.patience, 0.3f, 3.0f);
    if (s.stood < t.round * p) return JamRung::Wait;
    if (s.forgood && s.can_round) return JamRung::Round;
    const float turn_at = (s.forgood ? t.turn : t.turn * t.unknown) * p;
    if (s.stood >= turn_at && s.can_turn) return JamRung::Turn;
    if (s.stood >= std::max(turn_at, t.back * p) && s.can_back) return JamRung::Back;
    if (s.stood >= t.park * p && s.can_park) return JamRung::Park;
    return JamRung::Wait;
}

// BEYOND THE LAST RUNG: a car that cannot move at all - the search for a place off the lane failed `fails` times (a car
// the bomb fell beside, its nose in the crater's edge: the planner cannot even begin) - is LEFT where it stands, past
// park x 1.25 (x patience: at most 300 s): its driver gets out and walks, the car is a wreck for the recovery truck
// (npc/works.h). The one exception to "never in the lane", for what no rule above can move.
inline bool jam_leave(float stood, float patience, int fails, int need = 3, const JamTimes& t = JamTimes{}) {
    return fails >= need && stood >= 1.25f * t.park * std::clamp(patience, 0.3f, 3.0f);
}

// THE TURN TOKENS: one vehicle at a time turns (or backs out) within `r` metres of a place, of any system and either
// direction. A token is held by asking again every step (hold); one not held for `lease` ticks is free again - a turn
// given up or a vehicle taken away never keeps the stretch for good.
class JamTokens {
public:
    struct Tok { uint32_t key; glm::vec2 p; int tick; };
    // May `key` turn at `p` now? Yes if it holds the token there already, or nobody else holds one within r.
    bool ask(uint32_t key, glm::vec2 p, int now, float r = 30.0f) {
        expire(now);
        for (Tok& t : toks_) if (t.key == key) { t.p = p; t.tick = now; return true; }
        for (const Tok& t : toks_) if (glm::distance(t.p, p) < r) return false;
        toks_.push_back({ key, p, now });
        return true;
    }
    void hold(uint32_t key, int now) { for (Tok& t : toks_) if (t.key == key) t.tick = now; }
    void drop(uint32_t key) { toks_.erase(std::remove_if(toks_.begin(), toks_.end(), [&](const Tok& t) { return t.key == key; }), toks_.end()); }
    bool held_by(uint32_t key) const { for (const Tok& t : toks_) if (t.key == key) return true; return false; }
    void expire(int now) { toks_.erase(std::remove_if(toks_.begin(), toks_.end(), [&](const Tok& t) { return now - t.tick > lease; }), toks_.end()); }
    size_t size() const { return toks_.size(); }
    int lease = 30;            // ticks (the planner's: a tenth of a second each)
private:
    std::vector<Tok> toks_;
};

}  // namespace vibe::npc
