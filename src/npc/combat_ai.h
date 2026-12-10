#pragma once
// THE ARMED NPCs' FIGHT (2026-12-10, the owner: "they should run after you and take cover with proper AI"). What one armed
// person (a guard, a soldier on patrol, a police officer on foot) does while a player he is hostile to is about: a small
// state machine, decided by the host only (vk_engine/people/wanted_world.cpp), no engine types (tests/test_wanted.cpp
// "[fight]"). npc/armed.h stays the trigger (when a shot goes, how well it aims); this is where he goes and whether he may
// fire. Paths and cover come through npc/nav_query.h.
//
//   IDLE        at his post / on his way: the world's own day. Sees a hostile target: TAKE COVER. Knows where he was (seen
//               before, gunfire heard) but does not see him: CHASE.
//   TAKE COVER  asks the engine for cover (want_cover; pick_cover scores what the nav query found) and runs there - no
//               shot on the run. None: he fights from where he stands (FIRE in the open), and asks again after a while.
//   FIRE        in cover: down (crouched behind a low cover, back behind a high one) for a while, then up - peeking - and
//               firing in bursts, by turns. Under fire (suppress: the target's shots passing near him) he stays down
//               longer and aims worse. Flanked (his cover no longer between them), or kCoverStay seconds in one place:
//               REPOSITION. The target out of sight for kLostS, or out of his range: CHASE.
//   REPOSITION  another cover - not the one he leaves; sometimes (kFlankChance) one off to the side of the target: a flank.
//   CHASE       runs to where he last saw (or heard) the target. Sees him in range: TAKE COVER. There and nobody: SEARCH.
//   SEARCH      walks to places round where he lost him, kSearchS seconds; then gives up (IDLE, forgets him).
//   No longer hostile (the stars gone, arrested, dead): IDLE at once - the engine lets him go back to his day.
#include <glm/glm.hpp>

#include "npc/nav_query.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::npc::combat {

enum class State : uint8_t { Idle = 0, TakeCover, Fire, Reposition, Chase, Search };
inline const char* state_name(State s) {
    switch (s) { case State::Idle: return "idle"; case State::TakeCover: return "take cover"; case State::Fire: return "fire";
                 case State::Reposition: return "reposition"; case State::Chase: return "chase"; case State::Search: return "search"; }
    return "?";
}

constexpr float kRunV = 3.6f, kWalkV = 1.4f;       // m/s
constexpr float kAtGoal = 0.8f;                    // m: there
constexpr float kHideMin = 1.2f, kHideMax = 2.4f;  // s down in cover between peeks (x (1 + 2 suppress))
constexpr float kPeekMin = 1.8f, kPeekMax = 3.0f;  // s up, firing
constexpr float kCoverStay = 9.0f;                 // s in one cover before he moves to another (+ up to 4 s)
constexpr float kLostS = 3.0f;                     // s unseen while he fights before he goes after him
constexpr float kFlankedS = 2.0f;                  // s in a cover before "flanked" moves him on
constexpr float kSearchS = 20.0f, kSearchR = 10.0f;
constexpr float kFlankChance = 0.35f;
constexpr float kSuppressHit = 0.35f, kSuppressDecay = 0.25f, kSuppressDown = 0.7f;
constexpr float kCoverRadius = 22.0f;              // m: how far round him cover is looked for
constexpr float kMoveGiveUp = 12.0f;               // s running to a cover he does not reach: he fights where he is

// What he knows this frame (the engine's).
struct Sense {
    bool      hostile = false;      // he is hostile to the target (game/wanted.h: the level his kind fires from)
    bool      sees = false;         // the target in his view with a clear line (armed::in_view + the nav query's line)
    glm::vec3 me{0.0f}, target{0.0f};       // feet
    float     range = 55.0f;        // his weapon's (armed::Spec)
    bool      covered = true;       // his cover still stands between him (crouched) and the target
    bool      heard = false;        // gunfire of the target's heard this frame ...
    glm::vec3 heard_at{0.0f};       // ... from there
};

// What he does this frame.
struct Order {
    State     st = State::Idle;
    bool      fight = false;        // false: the world's own day (let go)
    bool      move = false;         // go to `go` at `speed` (the engine finds the way: nav_query)
    glm::vec3 go{0.0f};
    float     speed = 0.0f;
    bool      crouch = false;
    glm::vec3 face{0.0f};           // standing: turned to this
    bool      may_fire = false;     // the trigger (armed::Gun) may fire now
    float     aim_k = 1.0f;         // times armed::hit_chance (suppressed: worse)
    bool      want_cover = false;   // the engine: pick_cover from the nav query's candidates and hand it to Brain::cover
};

// How good a cover is against a threat at `threat` for somebody at `me` (higher better; < -1e8 unusable): it must stand
// between the point and the threat, the threat neither too near nor beyond his range, not far to run; a flank prefers a
// place off to the side of the threat; `avoid` (the cover he leaves) is not taken again.
constexpr float kNoCover = -1e9f;
inline float cover_score(const CoverPoint& c, glm::vec3 me, glm::vec3 threat, float range, bool flank,
                         const glm::vec3* avoid = nullptr) {
    const glm::vec2 p(c.pos.x, c.pos.z), m(me.x, me.z), t(threat.x, threat.z);
    const glm::vec2 to_t = t - p;
    const float dt = glm::length(to_t);
    if (dt < 5.0f || dt > range * 0.95f) return kNoCover;
    const glm::vec2 n(c.normal.x, c.normal.z);
    const float nl = glm::length(n);
    if (nl < 1e-3f) return kNoCover;
    const float protect = glm::dot(n / nl, to_t / dt);
    if (protect < 0.35f) return kNoCover;                     // (what covers him is not toward the threat)
    const float run = glm::length(p - m);
    if (run > kCoverRadius + 3.0f) return kNoCover;
    if (avoid && glm::length(p - glm::vec2(avoid->x, avoid->z)) < 2.5f) return kNoCover;
    const float ideal = std::clamp(range * 0.45f, 12.0f, 40.0f);
    float s = 10.0f * protect - (flank ? 0.3f : 0.6f) * run - 0.15f * std::abs(dt - ideal);      // (a flank runs further)
    const float now_t = glm::length(m - t);
    if (!flank && dt < now_t - 6.0f) s -= 6.0f;               // (no running at him)
    if (flank && now_t > 1e-3f) {
        const float a = std::acos(std::clamp(glm::dot((m - t) / now_t, to_t / -dt), -1.0f, 1.0f));      // (round the threat)
        s += 14.0f * std::clamp((a - 0.35f) / 0.8f, 0.0f, 1.0f);
    }
    if (!c.low) s += 0.5f;                                    // (a wall covers more than a car's body)
    return s;
}
inline int pick_cover(const std::vector<CoverPoint>& cs, glm::vec3 me, glm::vec3 threat, float range, bool flank,
                      const glm::vec3* avoid = nullptr) {
    int best = -1; float bs = kNoCover * 0.5f;
    for (size_t i = 0; i < cs.size(); ++i) {
        const float s = cover_score(cs[i], me, threat, range, flank, avoid);
        if (s > bs) { bs = s; best = int(i); }
    }
    return best;
}

// A COVER HE CAN FIGHT FROM (2026-12-10, the game run at the power station's gate: two guards ran from cover to cover
// for 40 s and fired nothing - every cover they took hid the player from them too: a wall he cannot see past when he
// is "up", so from there he lost him, chased, saw him, took cover again). The best-scored candidates, at most
// kCoverLooks of them, are asked in order whether he can see the threat from there standing up (`sees_from`: the
// engine's line of sight); the first that can is his. None: -1 - he fights where he stands.
constexpr int kCoverLooks = 8;
template <class SeesFrom>
int pick_cover_seen(const std::vector<CoverPoint>& cs, glm::vec3 me, glm::vec3 threat, float range, bool flank,
                    const glm::vec3* avoid, SeesFrom&& sees_from) {
    std::vector<std::pair<float, int>> order;
    for (size_t i = 0; i < cs.size(); ++i) {
        const float s = cover_score(cs[i], me, threat, range, flank, avoid);
        if (s > kNoCover * 0.5f) order.push_back({ s, int(i) });
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t k = 0; k < order.size() && k < size_t(kCoverLooks); ++k)
        if (sees_from(cs[size_t(order[k].second)])) return order[k].second;
    return -1;
}

struct Brain {
    State     st = State::Idle;
    float     t = 0.0f;             // seconds in this state
    float     phase = 0.0f;         // FIRE: seconds left of being down / up
    bool      up = true;            // FIRE: up (peeking, firing) or down
    bool      known = false;        // he knows where the target was ...
    glm::vec3 last{0.0f};           // ... there
    float     unseen = 0.0f;        // seconds since he last saw the target
    bool      has_cover = false, asked = false, flank = false;
    CoverPoint cover_at;
    bool      left_cover = false;   // REPOSITION: the cover he leaves (not taken again)
    glm::vec3 left_at{0.0f};
    glm::vec3 search_to{0.0f};
    float     suppress = 0.0f;      // 0..1: the target's fire round him
    uint32_t  rng = 0x9E3779B9u;

    float rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) * (1.0f / 16777216.0f); }
    float rnd(float a, float b) { return a + (b - a) * rnd(); }
    void enter(State s) { st = s; t = 0.0f; asked = false; }
    // A shot of the target's passed near him.
    void shot_near() { suppress = std::min(1.0f, suppress + kSuppressHit); }
    // The engine's answer to want_cover: the cover picked (null: none).
    void cover(const CoverPoint* c) {
        has_cover = c != nullptr;
        if (c) cover_at = *c;
    }
    const glm::vec3* avoid() const { return left_cover ? &left_at : nullptr; }      // (for pick_cover: the cover he leaves)
    bool in_cover(glm::vec3 me) const { return has_cover && glm::length(glm::vec2(me.x - cover_at.pos.x, me.z - cover_at.pos.z)) < kAtGoal * 1.5f; }

    Order tick(const Sense& s, float dt) {
        Order o;
        suppress = std::max(0.0f, suppress - kSuppressDecay * dt);
        if (!s.hostile) {
            if (st != State::Idle) { enter(State::Idle); known = false; has_cover = false; }
            o.st = st;
            return o;
        }
        if (s.sees) { known = true; last = s.target; unseen = 0.0f; }
        else {
            unseen += dt;
            if (s.heard) { known = true; last = s.heard_at; unseen = 0.0f; }      // (fresh news of him: he fights or goes there, not straight to a chase)
        }
        t += dt;
        const auto flat = [](glm::vec3 a, glm::vec3 b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); };
        const float dist = flat(s.me, s.sees ? s.target : last);
        o.fight = true; o.face = s.sees ? s.target : last;
        o.aim_k = 1.0f - 0.6f * suppress;
        switch (st) {
        case State::Idle:
            if (s.sees) { take_cover(); }
            else if (known) enter(State::Chase);
            else { o.fight = false; break; }
            return tick_again(s, o);
        case State::TakeCover:
        case State::Reposition:
            if (!has_cover) {
                if (!asked) { asked = true; o.want_cover = true; o.may_fire = s.sees; break; }
                enter(State::Fire);                                // (nothing to hide behind: he fights where he stands)
                return tick_again(s, o);
            }
            if (flat(s.me, cover_at.pos) < kAtGoal || t > kMoveGiveUp) { enter(State::Fire); up = false; phase = rnd(0.3f, 0.8f); return tick_again(s, o); }
            o.move = true; o.go = cover_at.pos; o.speed = kRunV;
            break;
        case State::Fire: {
            const bool covered_here = in_cover(s.me);
            // (just there: he looks before he gives up on him - 2026-12-10, the gate's guards came to cover with the player unseen
            //  for 3 s on the run and chased on at once, cover to cover, never firing)
            if (!s.sees && unseen > kLostS && t > kLostS) { enter(State::Chase); return tick_again(s, o); }
            if (s.sees && dist > s.range * 0.95f) { enter(State::Chase); return tick_again(s, o); }
            if (covered_here && !s.covered && t > kFlankedS) { reposition(); return tick_again(s, o); }      // (flanked - and not the moment he gets there: an officer moved every 0.4 s, 2026-12-10)
            if (covered_here && t > kCoverStay + 4.0f * (float(rng & 255u) / 255.0f)) { reposition(); return tick_again(s, o); }
            if (!covered_here && t > 5.0f) { take_cover(); return tick_again(s, o); }      // (in the open: look for cover again)
            if (covered_here) {
                phase -= dt;
                if (phase <= 0.0f) {
                    up = !up;
                    phase = up ? rnd(kPeekMin, kPeekMax) : rnd(kHideMin, kHideMax) * (1.0f + 2.0f * suppress);
                }
                if (up && suppress > kSuppressDown) { up = false; phase = rnd(kHideMin, kHideMax); }      // (pinned down)
            } else up = true;
            o.crouch = covered_here && cover_at.low && !up;
            o.may_fire = up && s.sees;
            break;
        }
        case State::Chase:
            if (s.sees && dist < s.range * 0.8f) { take_cover(); return tick_again(s, o); }
            if ((!s.sees && flat(s.me, last) < 2.0f) || t > 30.0f) { enter(State::Search); search_to = s.me; return tick_again(s, o); }
            o.move = true; o.go = last; o.speed = kRunV;      // (no shots on the run)
            break;
        case State::Search:
            if (s.sees) { take_cover(); return tick_again(s, o); }
            if (t > kSearchS) { enter(State::Idle); known = false; has_cover = false; o.fight = false; break; }
            if (flat(s.me, search_to) < 1.2f || std::fmod(t, 6.0f) < dt) {
                const float a = rnd(0.0f, 6.2831853f), r = rnd(3.0f, kSearchR);
                search_to = last + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
            }
            o.move = true; o.go = search_to; o.speed = kWalkV; o.face = search_to;
            break;
        }
        o.st = st;
        return o;
    }

private:
    int again = 0;
    // (a state just entered decides this same frame - at most twice, never a loop)
    Order tick_again(const Sense& s, const Order& was) {
        if (++again > 2) { again = 0; Order o = was; o.st = st; return o; }
        Order o = tick(s, 0.0f);
        again = 0;
        return o;
    }
    void take_cover() { enter(State::TakeCover); has_cover = false; flank = false; left_cover = false; }
    void reposition() {
        left_cover = has_cover; left_at = cover_at.pos;
        enter(State::Reposition);
        has_cover = false;
        flank = rnd() < kFlankChance;
    }
};

}  // namespace vibe::npc::combat
