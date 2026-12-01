#pragma once
// THE CROWD (2026-12-01): what a shot, a blast, a crash or somebody falling dead does to the people
// of the NPC world - the rules, as plain functions of numbers (no world, no drawing), so that
// tests/test_npc.cpp can check them. npc.cpp "THE CROWD" applies them to every person of the world
// (station staff, office people, bus riders, hikers, travellers ...; not the soldiers - they keep
// their own drill) and npc/commute.cpp to the commuters on foot.
//
// A THREAT is an event with a place, a loudness (dB at 1 m) and a kind. Each person hears it by
//   distance   20 log10(d) spreading and kAirDbM a metre (air and ground)
//   what is between   the dB the sound environment's probe gives for the line from the threat to the
//              person's ear (engine/sound_occlusion.h: a hill, a building) - a shot behind a hill is
//              heard muffled and frightens less
// and sees it when the line is clear (less than kSeenDb lost) and it is near: a shooter in view, a
// body falling. What was heard and seen becomes FEAR (0 .. 1), and fear decides the MOOD:
//   Alert    (kAlert ..)  flinches, turns toward the sound and looks
//   Hide     (kHide ..)   crouches where it is, hands to the head, facing away
//   Flee     (kFlee ..)   runs from the threat to a safe point (the site's graph: a node further from
//                         the threat, never past it, preferably out of its line; the open land: away,
//                         steering round roads and water) - and hides there
// Panic SPREADS: who sees somebody run (within kSpreadRange) takes on part of his fear. Fear DECAYS
// (after kHold seconds without a new threat, by exp(-t / kTau)): Hide gives way to Alert below kHideEnd,
// Alert to calm below kCalm - and they go back to what they were doing.
//
// GATHERING. Somebody dies (or lies wounded): after a delay (kGatherDelayMin .. Max s, and once no shot
// has been heard near for kGatherQuiet s) the curious come - one every few seconds, up to a number
// that grows with time (gather_limit) - and stand in a loose ring kRingMin .. kRingMax m round the
// body, facing it: looking, at a phone, pointing, a few down on a knee, some with their hands to the
// head. When the paramedics come they make room (the ring widens and leaves the side they come from
// clear, nobody kneels); when the body is taken, or after a few minutes, they go back to their day.
// A new shot scatters them like everybody else.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>

namespace vibe::npc {

enum class Mood : uint8_t { Calm = 0, Alert = 1, Flee = 2, Hide = 3, Gather = 4 };
constexpr int kMoods = 5;
inline const char* mood_name(Mood m) {
    switch (m) { case Mood::Calm: return "calm"; case Mood::Alert: return "alert"; case Mood::Flee: return "fleeing"; case Mood::Hide: return "hiding"; case Mood::Gather: return "gathering"; }
    return "?";
}
enum class ThreatKind : uint8_t { Shot = 0, Blast = 1, Crash = 2, Fall = 3 };
struct Threat {
    glm::vec3  pos{0.0f};
    float      loud = 155.0f;      // dB at 1 m
    ThreatKind kind = ThreatKind::Shot;
};
// View::mood: the low three bits the Mood, the next three its MANNER (the renderer's way of showing it):
//   Alert   0 looking toward it, 1 startled (the first seconds)
//   Gather  kRingWatch, kRingPhone, kRingPoint, kRingKneel, kRingUpset
//   Hide    0 crouched, hands to the head
enum : uint8_t { kRingWatch = 0, kRingPhone = 1, kRingPoint = 2, kRingKneel = 3, kRingUpset = 4 };
inline Mood    mood_of(uint8_t m)   { return Mood(std::min<uint8_t>(m & 7u, uint8_t(Mood::Gather))); }
inline uint8_t manner_of(uint8_t m) { return uint8_t((m >> 3) & 7u); }
inline uint8_t mood_byte(Mood m, uint8_t manner) { return uint8_t(uint8_t(m) | ((manner & 7u) << 3)); }

namespace crowd {

// How loud each kind is at 1 m (dB): a rifle's report, a bomb or a rocket, two cars striking, a scream.
constexpr float kShotDb = 155.0f, kBlastDb = 180.0f, kCrashDb = 135.0f, kFallDb = 100.0f;
constexpr float kAirDbM = 0.01f;           // dB a metre beyond spreading (air, ground, the odd tree)
constexpr float kQuietDb = 70.0f;          // heard below this: nothing
constexpr float kFearPerDb = 1.0f / 45.0f; // fear a dB above that
constexpr float kSeenDb = 8.0f;            // a line that loses less than this is in view
constexpr float kSeenShooter = 60.0f;      // a shooter seen within this frightens more (+kSeenFear)
constexpr float kSeenFear = 0.3f;
constexpr float kPointBlank = 15.0f;       // a shot this near: everybody runs
constexpr float kSeenFall = 60.0f;         // somebody falling dead is seen to this far
constexpr float kCrashMax = 0.44f;         // a crash makes people look, not run (and a blast high in the sky - kAirBurst over the ground)
constexpr float kAirBurst = 40.0f;
constexpr float kBlastFar = 600.0f;        // a blast further than this: alert at most (the game's far bombardment kept everybody hiding)
// The moods by fear.
constexpr float kAlert = 0.15f, kHide = 0.45f, kFlee = 0.70f;
constexpr float kHideEnd = 0.30f;          // hiding: up again (alert) below this
constexpr float kCalm = 0.06f;             // alert: calm again below this
constexpr float kHold = 4.0f;              // seconds after a threat before fear begins to fall
constexpr float kTau = 25.0f;              // ... and how fast it falls then
constexpr float kFleeMax = 30.0f;          // seconds running at most - then it hides where it is
constexpr float kSpreadRange = 18.0f;      // who sees somebody run within this ...
constexpr float kSpreadShare = 0.85f;      // ... takes on this share of his fear, less with distance
// Gathering.
constexpr float kGatherDelayMin = 30.0f, kGatherDelayMax = 90.0f;
constexpr float kGatherQuiet = 20.0f;      // seconds without a shot near before anybody comes
constexpr float kGatherReach = 70.0f;      // who is this near the body may come
constexpr int   kGatherMax = 9;            // at most so many round one body
constexpr float kGatherEvery = 10.0f;      // one more allowed every so many seconds
constexpr float kRingMin = 2.2f, kRingMax = 4.8f;
constexpr float kRoomExtra = 2.2f;         // the paramedics there: the ring this much wider ...
constexpr float kRoomSector = 1.05f;       // ... and nobody within this angle (rad) of the way they come
constexpr float kMakeRoom = 14.0f;         // a paramedic this near the body counts
constexpr float kStayMin = 150.0f, kStayMax = 300.0f;      // how long one stays at most

inline float hash01(uint32_t a, uint32_t b) {
    uint32_t h = a * 2654435761u ^ (b + 0x9e3779b9u + (a << 6) + (a >> 2));
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return float(h >> 8) * (1.0f / 16777216.0f);
}

// What reaches somebody `dist` m from a source of `src_db` (at 1 m), `loss_db` taken by what is between.
inline float heard_db(float src_db, float dist, float loss_db) {
    return src_db - 20.0f * std::log10(std::max(dist, 1.0f)) - kAirDbM * dist - std::max(loss_db, 0.0f);
}

// The fear one threat gives somebody `dist` m from it with `loss_db` between (0 .. 1).
inline float fear_of(ThreatKind kind, float src_db, float dist, float loss_db) {
    const bool in_view = loss_db < kSeenDb;
    float f = std::clamp((heard_db(src_db, dist, loss_db) - kQuietDb) * kFearPerDb, 0.0f, 1.0f);
    switch (kind) {
    case ThreatKind::Shot:
        if (in_view && dist < kSeenShooter) f += kSeenFear;
        if (dist < kPointBlank) f = 1.0f;
        break;
    case ThreatKind::Blast:          // (far off - the battle beyond the hills: people look, they do not hide)
        if (dist > kBlastFar) f = std::min(f, kCrashMax);
        break;
    case ThreatKind::Crash:
        f = std::min(f, kCrashMax);
        break;
    case ThreatKind::Fall:          // (seen, mostly: a scream carries little)
        if (in_view && dist < kSeenFall) f = std::max(f, 0.95f * (1.0f - dist / kSeenFall));
        break;
    }
    return std::clamp(f, 0.0f, 1.0f);
}

// NOBODY IS AFRAID FOR EVER (2026-12-01, the owner: "don't let people be afraid forever"). Three rules:
//   * a threat weaker than the fear one has (rearms) neither adds to it nor holds it up:
//     far gunfire, a flak burst in the sky, a crash on the road heard again and again - people get used to
//     it (until then each one added 12 % and reset the hold: a far steady noise climbed to panic and held it);
//   * a burst from one place keeps the fear up for kBurstHold s at most;
//   * WORN OUT: kFearMax s afraid with no close threat (kClose) for kCloseQuiet s - calm again, whatever.
// Running ends at the safe point, after kFleeMax, or kFleeStuck s without getting anywhere.
constexpr float kBurstHold = 20.0f;
constexpr float kFearMax = 100.0f, kCloseQuiet = 30.0f;
constexpr float kFleeStuck = 3.0f;
constexpr float kNumb = 1.0e9f;            // worn out: from then on only a close threat (kFlee) frightens it again (and that ends it)
inline bool rearms(float now, float f) { return f >= kFlee || f >= now; }
inline bool worn_out(float afraid_for, float since_close) { return afraid_for > kFearMax && since_close > kCloseQuiet; }

// Fear after one more threat: the larger of the two, and a little more for one heard again - if it is not
// much weaker than the fear there is (rearms).
inline float add_fear(float now, float f) {
    if (f <= 0.0f || !rearms(now, f)) return now;
    return std::clamp(std::max(now, f) + (now > 0.2f && f >= now ? 0.12f * f : 0.0f), 0.0f, 1.0f);      // (more only for one at least as strong)
}

// The mood fear asks for. A threat only makes things worse: a calmer mood than the present one is
// not taken here (calming down is decay's - next_mood). Gathering counts as calm.
inline Mood react(float fear, Mood now) {
    auto rank = [](Mood m) { return m == Mood::Flee ? 3 : m == Mood::Hide ? 2 : m == Mood::Alert ? 1 : 0; };
    const Mood want = fear >= kFlee ? Mood::Flee : fear >= kHide ? Mood::Hide : fear >= kAlert ? Mood::Alert : Mood::Calm;
    if (want == Mood::Calm) return now;
    return rank(want) > rank(now) ? want : now;
}

// Fear a step later: held for kHold after the last threat, then falling.
inline float decay(float fear, float dt, float since_threat) {
    if (since_threat < kHold) return fear;
    return fear * std::exp(-dt / kTau);
}

// The mood after a step with this fear: running ends in hiding (arrived, or ran long enough), hiding
// in alert, alert in calm.
inline Mood next_mood(Mood now, float fear, float t_in_mood, bool arrived) {
    switch (now) {
    case Mood::Flee:  return (arrived || t_in_mood > kFleeMax) ? Mood::Hide : Mood::Flee;
    case Mood::Hide:  return fear < kHideEnd ? Mood::Alert : Mood::Hide;
    case Mood::Alert: return fear < kCalm ? Mood::Calm : Mood::Alert;
    default:          return now;
    }
}

// The fear somebody takes on from seeing another run `dist` m away.
inline float spread(float theirs, float dist) {
    if (dist >= kSpreadRange) return 0.0f;
    return theirs * kSpreadShare * (1.0f - dist / kSpreadRange);
}

// How many may stand round a body `age` s after it fell (its own delay `delay`), `quiet` s since a shot near.
inline int gather_limit(float age, float delay, float quiet) {
    if (age < delay || quiet < kGatherQuiet) return 0;
    return std::min(kGatherMax, 1 + int((age - delay) / kGatherEvery));
}
inline float gather_delay(uint32_t body) { return kGatherDelayMin + (kGatherDelayMax - kGatherDelayMin) * hash01(body, 17u); }

// THE RING. Place k (0, 1, ...) round a body: golden-angle steps (any number of places spread round),
// a radius between kRingMin and kRingMax of its own. `room` (x, z; zero = none): the way from the body
// to the paramedics - then the ring is kRoomExtra wider and nobody stands within kRoomSector of that way.
inline glm::vec3 ring_slot(glm::vec3 body, int k, uint32_t seed, glm::vec2 room = glm::vec2(0.0f)) {
    float ang = 6.2831853f * hash01(seed, 3u) + 2.3999632f * float(k);
    float r = kRingMin + (kRingMax - kRingMin) * hash01(seed + uint32_t(k) * 7919u, 5u);
    if (glm::dot(room, room) > 1e-6f) {
        r += kRoomExtra;
        const float keep = std::atan2(room.y, room.x);
        float d = std::remainder(ang - keep, 6.2831853f);
        if (std::abs(d) < kRoomSector) ang = keep + (d < 0.0f ? -kRoomSector : kRoomSector) * (1.0f + 0.25f * std::abs(d) / kRoomSector);
    }
    return body + glm::vec3(std::cos(ang) * r, 0.0f, std::sin(ang) * r);
}
// How place k shows its interest (a manner of Mood::Gather): looking, a phone, pointing, a knee down
// (only close in, and not while the paramedics work), hands to the head.
inline uint8_t ring_manner(int k, uint32_t seed, float r, bool room) {
    static const uint8_t kOrder[10] = { kRingWatch, kRingPhone, kRingPoint, kRingWatch, kRingKneel, kRingUpset, kRingPhone, kRingWatch, kRingPoint, kRingUpset };
    uint8_t m = kOrder[uint32_t(k + int(hash01(seed, 11u) * 10.0f)) % 10u];
    if (m == kRingKneel && (room || r > 3.4f)) m = kRingWatch;
    return m;
}

}  // namespace crowd
}  // namespace vibe::npc
