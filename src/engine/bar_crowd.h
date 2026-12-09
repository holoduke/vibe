#pragma once
// THE BAR'S CROWD, WHAT EACH BODY DOES (2026-12-07; the owner: "make at least 20 animations for dancing" and "in the bar
// also let people or groups stand together and have some kind of interaction"). Plain logic, no engine types - tests
// tests/test_bar_crowd.cpp [barcrowd]. The renderer (vk_engine/npc_world.cpp "THE BAR'S CROWD") asks it every frame for
// the people it shows; nothing of it is sent over the network: every machine works it out from what it already has
// (the views' places, the beat of the track that plays, its own clock).
//
//   THE DANCE FLOOR   assign_dances: which dance clip each dancer plays and where in it. The clips are loops cooked
//                     at 120 beats a minute (anim/offline/beat_loop.h: one beat = 0.5 s of clip, frame 0 on a beat),
//                     so clip time = the track's beats x 0.5 x m keeps every step on the beat at any tempo; m is 1,
//                     1/2 or 2 - whichever plays the clip nearest the pace it was made at (never more than 1.41 x
//                     off it, kTempoSlack). Each person keeps a dance
//                     for 4 or 8 bars (his own), the changes fall on bar lines at moments of his own, he starts the
//                     loop at a beat of his own; the programme says how hard (warm-up, peak, closing: level_share);
//                     a dancer never has the same dance as one within kNeighbour metres.
//   THE GROUPS        plan_groups: people standing together (within kGroupReach of each other, a chain) are a group.
//                     It turns them to face its middle; one talks at a time (turns of 9 .. 14 s, the talker by the
//                     group's own dice), the others listen - nod, sip, look at the talker - and laugh when a turn
//                     begins with a laugh; now and then a toast (everybody with a glass; the rest look on); who has
//                     just joined greets the nearest one of the group (a handshake, or a hug) and the two face each
//                     other while they do.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "engine/talk_calm.h"

namespace barcrowd {

inline float hash01(uint32_t k, uint32_t salt) {
    uint32_t h = (k + 1u) * 2654435761u ^ (salt * 0x9E3779B9u + 0x7F4A7C15u);
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return float(h >> 8) * (1.0f / 16777216.0f);
}

// ------------------------------------------------------------------ the dances
// level: 0 calm (warm-up, closing), 1 a groove, 2 the peak (kicks, shuffles).
// (2026-12-09, the owner: "many NPCs are waving with their arms or pointing in the air. Don't let them do that": seven takes
//  out - dance_wave_sway, dance_disco_point, dance_drink_bounce, dance_sprinkler, dance_arm_wave, dance_clap_overhead,
//  dance_jump_hands: a wrist 28 - 51 cm over its shoulder for most of the loop - vibe_animbench <asset> arms. They are still
//  cooked: a dance floor that wants them back puts them here again.)
// bpm: the pace the take was made at (the cook's log: vibe_animcook ... --dance); beats: the loop's length.
struct DanceClip { const char* name; float bpm; int beats; int level; };
constexpr float kClipBeat = 0.5f;            // seconds of clip a beat (the cook's ref_bpm 120)
constexpr float kTempoSlack = 1.42f;         // played at most this much faster or slower than it was made: with x2 and x1/2 no clip is ever off by more than
                                             // 1.41, so every clip fits every track (the generated takes' own tempi are loose: their beat repeats weakly)
constexpr float kNeighbour = 1.9f;           // metres: nobody within this does the same dance
// (the takes and their tempi: docs/animation/actions.md "Dancing")
constexpr DanceClip kDances[] = {
    { "dance_body_roll",      107.5f, 4, 0 },
    { "dance_head_nod",        98.6f, 4, 0 },
    { "dance_hip_sway",        70.6f, 2, 0 },
    { "dance_salsa",           73.5f, 2, 0 },
    { "dance_slow_sway",       79.1f, 4, 0 },
    { "dance_step_touch",      70.6f, 2, 0 },
    { "dance_two_step",        73.5f, 2, 0 },
    { "dance_arm_roll",       130.9f, 4, 1 },
    { "dance_shimmy",          70.6f, 2, 1 },
    { "dance_side_clap",       90.6f, 8, 1 },
    { "dance_spin",           122.0f, 4, 1 },
    { "dance_twist",           83.7f, 4, 1 },
    { "dance_kick_step",       75.0f, 2, 2 },
    { "dance_shuffle",         88.9f, 4, 2 },
};
constexpr int kDanceCount = int(sizeof(kDances) / sizeof(kDances[0]));

// How hard people dance by the programme (engine/beach_party.h Slot: 1 sunset .. 5 closing): the share of each level.
struct LevelShare { float calm, groove, peak; };
inline LevelShare level_share(int slot) {
    switch (slot) {
    case 1:  return { 0.70f, 0.30f, 0.00f };       // sunset: the warm-up
    case 2:  return { 0.25f, 0.55f, 0.20f };       // tropical
    case 3:  return { 0.12f, 0.50f, 0.38f };       // funk: the peak
    case 4:  return { 0.10f, 0.48f, 0.42f };       // house: the peak
    case 5:  return { 1.00f, 0.00f, 0.00f };       // closing: slow
    default: return { 1.00f, 0.00f, 0.00f };
    }
}

// The multiplier of the track's beats (1, 1/2, 2) that plays clip c nearest its own pace at bpm; and that pace's
// ratio (1 = as made). ok: within kTempoSlack.
struct TempoFit { float mult = 1.0f, ratio = 1.0f; bool ok = false; };
inline TempoFit tempo_fit(const DanceClip& c, float bpm) {
    TempoFit best;
    float bd = 1e9f;
    for (float m : { 1.0f, 0.5f, 2.0f }) {
        const float r = bpm * m / std::max(c.bpm, 1.0f);
        const float d = std::fabs(std::log(r));
        if (d < bd) { bd = d; best.mult = m; best.ratio = r; }
    }
    best.ok = bd <= std::log(kTempoSlack);
    return best;
}

struct Dancer { uint32_t who = 0; float x = 0.0f, z = 0.0f; };
struct DanceNow {
    int    clip = -1;          // index in kDances (-1: none fits this track)
    float  time = 0.0f;        // seconds into the clip
    long   phrase = 0;         // which of his phrases this is (a change of dance = a new phrase)
    float  ratio = 1.0f;       // how much faster than made it plays
};

// Who dances what at `beats` (beach_party.h Beat::beats) of a track at `bpm`, in programme slot `slot`.
// n dancers (at most 64), out: one each. Deterministic in its inputs.
inline void assign_dances(const Dancer* d, int n, double beats, float bpm, int slot, DanceNow* out) {
    n = std::min(n, 64);
    const LevelShare ls = level_share(slot);
    int order[64];
    for (int i = 0; i < n; ++i) order[i] = i;
    std::sort(order, order + n, [&](int a, int b) { return d[a].who < d[b].who; });     // (the lower number chooses first)
    for (int oi = 0; oi < n; ++oi) {
        const int i = order[oi];
        const uint32_t w = d[i].who;
        DanceNow& o = out[i];
        o = DanceNow{};
        const double lag = 0.05 * double(hash01(w, 21u));                                   // (nobody is exactly on it)
        const double b = beats - lag;
        const int bars = hash01(w, 22u) < 0.5f ? 4 : 8;
        const double plen = 4.0 * double(bars);
        const double off = 4.0 * std::floor(double(hash01(w, 23u)) * double(bars));        // (his changes on bar lines of his own)
        const long phrase = long(std::floor((b + off) / plen));
        const double pstart = double(phrase) * plen - off;
        o.phrase = phrase;
        // a level by the programme, a dance of it by the dice; then the next that fits the tempo and the neighbours
        const float r = hash01(w * 977u + uint32_t(phrase & 0xFFFF), 24u);
        const int level = r < ls.calm ? 0 : r < ls.calm + ls.groove ? 1 : 2;
        const uint32_t pick = uint32_t(hash01(w * 131u + uint32_t(phrase & 0xFFFF), 25u) * 1024.0f);
        int lv[64], nl = 0;
        for (int k = 0; k < kDanceCount; ++k) if (kDances[k].level == level) lv[nl++] = k;
        int chosen = -1;
        for (int pass = 0; pass < 3 && chosen < 0; ++pass) {      // 0: his level, free of neighbours; 1: any level, free; 2: his level, whatever
            const int cnt = pass == 1 ? kDanceCount : nl;
            for (int t = 0; t < cnt && chosen < 0; ++t) {
                const int k = pass == 1 ? int((pick + uint32_t(t)) % uint32_t(kDanceCount)) : lv[(pick + uint32_t(t)) % uint32_t(std::max(nl, 1))];
                if (pass == 1 && slot == 5 && kDances[k].level > 0) continue;       // (closing stays slow)
                if (!tempo_fit(kDances[k], bpm).ok) continue;
                bool clash = false;
                if (pass < 2)
                    for (int oj = 0; oj < oi; ++oj) {
                        const int j = order[oj];
                        const float dx = d[j].x - d[i].x, dz = d[j].z - d[i].z;
                        if (out[j].clip == k && dx * dx + dz * dz < kNeighbour * kNeighbour) { clash = true; break; }
                    }
                if (!clash) chosen = k;
            }
        }
        if (chosen < 0) continue;
        const DanceClip& c = kDances[chosen];
        const TempoFit tf = tempo_fit(c, bpm);
        // (into the loop at a beat of his own: two who chose the same dance are not in step)
        const double start = std::floor(double(hash01(w * 31u + uint32_t(phrase & 0xFFFF), 26u)) * double(c.beats));
        const double cb = (b - pstart) * double(tf.mult) + start;
        const double len = double(c.beats) * double(kClipBeat);
        double t = std::fmod(cb * double(kClipBeat), len);
        if (t < 0.0) t += len;
        o.clip = chosen; o.time = float(t); o.ratio = tf.ratio;
    }
}

// ------------------------------------------------------------------ the groups
constexpr float kGroupReach = 2.3f;          // metres: people standing this near each other belong together
constexpr float kGreetFor = 3.2f;            // seconds: who has stood less than this has just joined
constexpr int   kMaxGroup = 64;
enum class Doing : uint8_t { Listen = 0, Sip, Talk, Laugh, Toast, Handshake, Hug, Alone };
struct Member { uint32_t who = 0; float x = 0.0f, z = 0.0f; bool cup = false; float stood = 99.0f; };
struct Role {
    Doing  doing = Doing::Alone;
    int    variant = 0;        // which of two talking clips
    float  t = 0.0f;           // seconds into a one-time clip (laugh, toast, greeting); a loop's own place otherwise
    float  face_x = 0.0f, face_z = 0.0f;      // the point to turn to
    bool   face = false;
    int    look = -1;          // index of the member to look at (-1: none)
    int    group = -1;         // index of the group (its lowest member's index)
};
// Durations of the one-time clips (s; the renderer clamps to the clip's own).
constexpr float kLaughS = 2.8f, kToastS = 4.6f, kToastEvery = 48.0f;

inline void plan_groups(const Member* m, int n, double clock, Role* out, float toast_every = kToastEvery) {
    n = std::min(n, kMaxGroup);
    int g[kMaxGroup];
    for (int i = 0; i < n; ++i) { g[i] = i; out[i] = Role{}; }
    auto root = [&](int i) { while (g[i] != i) i = g[i] = g[g[i]]; return i; };
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j) {
            const float dx = m[j].x - m[i].x, dz = m[j].z - m[i].z;
            if (dx * dx + dz * dz < kGroupReach * kGroupReach) { const int a = root(i), b = root(j); if (a != b) g[std::max(a, b)] = std::min(a, b); }
        }
    for (int r0 = 0; r0 < n; ++r0) {
        if (root(r0) != r0) continue;
        int idx[kMaxGroup], k = 0;
        for (int i = 0; i < n; ++i) if (root(i) == r0) idx[k++] = i;
        if (k < 2) continue;
        std::sort(idx, idx + k, [&](int a, int b) { return m[a].who < m[b].who; });
        uint32_t key = m[idx[0]].who;
        float cx = 0.0f, cz = 0.0f;
        for (int q = 0; q < k; ++q) { cx += m[idx[q]].x; cz += m[idx[q]].z; }
        cx /= float(k); cz /= float(k);
        // the talker: turns of 9 .. 14 s by the group's own clock (5 .. 8 until 2026-12-08: engine/talk_calm.h)
        const double T = talkcalm::off() ? 5.0 + 3.0 * double(hash01(key, 31u)) : talkcalm::kTurnMin + talkcalm::kTurnSpread * double(hash01(key, 31u));
        const double tc = clock + double(hash01(key, 32u)) * 100.0;
        const long turn = long(std::floor(tc / T));
        const float in_turn = float(tc - double(turn) * T);
        const int talker = idx[uint32_t(hash01(key * 7u + uint32_t(turn & 0xFFFF), 33u) * float(k)) % uint32_t(k)];
        const bool laugh = hash01(key * 7u + uint32_t(turn & 0xFFFF), 34u) < 0.3f && in_turn < kLaughS;
        // a toast now and then: everybody with a glass, together
        int cups = 0;
        for (int q = 0; q < k; ++q) cups += m[idx[q]].cup ? 1 : 0;
        const double tt = std::fmod(clock + double(hash01(key, 35u)) * double(toast_every), double(toast_every));
        const bool toast = cups >= 2 && tt < double(kToastS);
        for (int q = 0; q < k; ++q) {
            const int i = idx[q];
            Role& o = out[i];
            o.group = r0;
            o.face = true; o.face_x = cx; o.face_z = cz;
            if (toast && m[i].cup) { o.doing = Doing::Toast; o.t = float(tt); o.look = -1; continue; }
            if (i == talker) {
                o.doing = Doing::Talk; o.variant = int(hash01(key + uint32_t(turn & 0xFFFF), 36u) * 2.0f) & 1;
                o.t = in_turn;
                o.look = idx[(q + 1 + int((in_turn / 2.2f))) % k];      // (round the listeners, a glance each)
                if (o.look == i) o.look = idx[(q + 1) % k];
                continue;
            }
            o.look = talker;
            if (laugh && !toast) { o.doing = Doing::Laugh; o.t = in_turn; continue; }
            o.doing = (m[i].cup && hash01(m[i].who * 13u + uint32_t(turn & 0xFFFF), 37u) < 0.35f) ? Doing::Sip : Doing::Listen;
            o.t = in_turn;
        }
        // who has just joined greets the nearest of those already there
        for (int q = 0; q < k; ++q) {
            const int i = idx[q];
            if (m[i].stood >= kGreetFor) continue;
            int best = -1; float bd = 1e9f;
            for (int p = 0; p < k; ++p) {
                const int j = idx[p];
                if (j == i || m[j].stood < kGreetFor || out[j].doing == Doing::Handshake || out[j].doing == Doing::Hug) continue;
                const float dx = m[j].x - m[i].x, dz = m[j].z - m[i].z, dd = dx * dx + dz * dz;
                if (dd < bd) { bd = dd; best = j; }
            }
            if (best < 0) continue;
            const Doing how = hash01(m[i].who ^ (m[best].who * 2654435761u), 38u) < 0.35f ? Doing::Hug : Doing::Handshake;
            for (int s = 0; s < 2; ++s) {
                const int a = s ? best : i, b = s ? i : best;
                Role& o = out[a];
                o.doing = how; o.t = m[i].stood; o.look = b;
                o.face = true; o.face_x = m[b].x; o.face_z = m[b].z;
            }
        }
    }
}

}  // namespace barcrowd
