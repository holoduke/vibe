#pragma once
// JETS HEARD FROM AFAR (2026-12-01; the owner: "We have jet sounds from code. We also have real
// samples. Can you also use the samples for planes flying a bit higher").
//
// A jet low and close is its synthesised engine (jet_synth.h: the whine, the burning, the
// afterburner, all with their Doppler). A jet higher up or far off is heard as the recordings
// have it: a rolling roar that has come a long way. The two are cross-faded by height and
// distance (mix()), with equal power, followed slowly - a jet climbing away goes over into the
// roar over seconds, never at a step.
//
//   THE ROAR    one loop made at start-up from the recorded passes (assets/sounds/jet_flyby_*.mp3:
//               build_roar_loop): the part of each after its loudest moment - the receding
//               rumble - levelled out (so it does not swell where one pass ends), joined with
//               cross-fades and looped. Each jet starts it at its own place.
//   A PASS      a jet passing at a medium height within 700 m of the listener plays a whole
//               recorded pass once (pass_wanted(); spacejets.cpp tick_jet_audio times its
//               loudest moment to the heard closest approach); the roar and the engine duck
//               under it.
//   THE DELAY   sound is heard from where the jet WAS: the moment it left is found in the jet's
//               own track (Track::heard: |p(t_e) - ear| = c (now - t_e)), so a jet 2 km off is
//               heard 6 s late, from a point a fifth of its speed x 6 s behind it - the sound
//               "behind the plane". Doppler follows from that point's own velocity.
//   THE GROUND  RoarStream adds the reflection from the ground under the listener: the same
//               sound a few ms later (the image source's longer path) and duller. As the jet
//               moves the delay sweeps, and so do the notches it makes - the slow phasing a
//               jet high up has.
//   THE AIR     far off the roar also swells and fades a little (turbulence), more with the
//               distance; the air's low-pass and its loss a metre are the spatialiser's
//               (kRoarShape, applied with what is between - hills, buildings).
//
// All of this is set by numbers (VIBE_LOG_JET_MIX's lines and VIBE_LOG_WORLD_SOUND's OUT column),
// not by ear. Pure functions and an audio-thread stream (no lock, no allocation in read());
// tests/test_jet_roar.cpp.
#include "engine/sound_space.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vibe::jet_roar {

// --- which layer ---
constexpr float kHighFrom   = 150.0f;   // a jet higher than this over the ground begins to be the roar (m) ...
constexpr float kHighTo     = 300.0f;   // ... and is all roar from here
constexpr float kHighAway0  = 100.0f;   // (the height rule needs the listener at least this far from it: the pilot of a jet 2 km up hears his engine)
constexpr float kHighAway1  = 220.0f;
constexpr float kDistFrom    = 400.0f;   // further off than this a jet begins to be the roar (m) ...
constexpr float kDistTo      = 1100.0f;  // ... and is all roar from here
constexpr float kFollowS    = 1.6f;     // the share is followed over this (s): a slow cross-fade
constexpr float kFadeInS    = 3.0f;     // a roar fades in over this when it starts, and out when it is let go (s)
constexpr int   kRoarVoices = 6;        // the nearest this many jets have a roar
// --- HOW LOUD: one physical level for the whole chain (engine, roar, pass) ---
// A military jet is ~kSourceSpl dB SPL at 1 m; heard at d it is that less the spreading 20 log10(d)
// and the air (kAirDbPerM: the low roar that carries loses ~1 dB a km). The game's scale: dBFS =
// SPL - kSplToDbfs, fixed so that against the wind beside the listener (-34 dBFS, VIBE_LOG_WORLD_SOUND)
// a jet 300 m off is 17 dB over it (-17 dBFS), at 1 km 6 dB over it (-28), at 5 km 12 dB under it
// (-46). (The wind then stands for ~73 dB SPL: a breezy day.) target_dbfs(d) is that curve.
// Each layer's level is worked out from it and the layer's own measured output (its source's RMS
// at the meter, kSynthRms / kLoopRms / kPassPeakDbfs), so all three meet the same curve.
// Overhead and close the curve would pass 0 dBFS (-1 dBFS at 50 m), and a formation of four is 6 dB
// over one: the JETS TOGETHER (their energies summed off the curve) go through a soft knee - above
// kKneeDbfs at most kKneeDbfs + kKneeRangeDb (knee_db), every jet turned down alike (group_knee) - the
// rest of the mix is ducked a little while they are that loud (duck_db: loudness masking - AudioEngine::set_duck), and the output has a
// peak limiter (audio.cpp) as the last guard.
constexpr float kSourceSpl     = 140.0f;
constexpr float kSplToDbfs     = 107.0f;
constexpr float kAirDbPerM     = 0.001f;
constexpr float kKneeDbfs      = -20.0f;
constexpr float kKneeRangeDb   = 4.0f;    // (so the jets together are never over -16 dBFS RMS an ear: the recorded passes have peaks ~15 dB over their RMS, and at -12 the output limiter took up to 11 dB off - VIBE_LOG_JET_MIX, 2026-12-01)
constexpr float kDuckFromDbfs  = -24.0f;  // the jets together louder than this duck the rest ...
constexpr float kDuckMaxDb     = 6.0f;    // ... by half the excess, at most this
// The layers' own output: the synthesised engine (2026-12-07: the same RMS from the side at every
// power, jet_synth.h kOut; how loud a power is, is power_db below) at the meter through the low-pass
// at 30 m - vibe_jetsound prints it; the loop after its joins 0.067 (VIBE_LOG_JET_MIX); a recorded pass
// at its loudest moment -24.5 dBFS at a volume of 1 (clip 1; clip 3 x1.7 as before).
constexpr float kSynthRms      = 0.035f;   // (vibe_jetsound 2026-12-07: 0.0349)
constexpr float kLoopRms       = 0.10f;   // (what build_roar_loop levels to)
constexpr float kRoarRms       = 0.067f;  // (what it came out as)
constexpr float kPassPeakDbfs  = -24.5f;
// The spatialiser's law beyond its ref is ref/d x 10^(-excess d/20): with ref 30 m and excess =
// kAirDbPerM a constant level puts a layer on the curve at every distance.
constexpr float kRef           = 30.0f;
// heard to 9 km (the window to nothing from 6 km); bright from beside it, the cut-off halved every
// 450 m (2.6 kHz at 1 km, 1.1 kHz at 3 km, 0.6 kHz at 6 km).
constexpr sound_space::Shape kRoarShape{ kRef, 8500.0f, 9000.0f, kAirDbPerM, 450.0f };
// --- a recorded pass ---
constexpr float kPassAglMin   = kHighFrom;  // a whole recorded pass for a jet this high over the ground ...
constexpr float kPassAglMax   = 1500.0f;    // ... up to this
constexpr float kPassMaxM     = 700.0f;     // passing within this of the listener
constexpr float kPassEarAgl   = 40.0f;      // the listener on (or near) the ground
constexpr float kPassDuck     = 0.18f;      // the roar and the engine under a pass, x this
// --- the ground ---
constexpr float kGroundR      = 0.55f;      // how much the ground gives back (grass and earth; hard ground more)
constexpr float kGroundHz     = 2500.0f;    // ... and the reflection's low-pass
constexpr float kTurbDb       = 2.5f;       // the swell far off, at the most (dB, about one sigma)

inline float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// THE CURVE: a jet heard at d metres, in dBFS RMS an ear (before the knee).
inline float target_dbfs(float d) {
    d = (std::max)(d, 1.0f);
    return kSourceSpl - kSplToDbfs - 20.0f * std::log10(d) - kAirDbPerM * d;
}
// The soft knee: what a level of `db` comes out as (the same below kKneeDbfs, at most
// kKneeDbfs + kKneeRangeDb above it, no step anywhere).
inline float knee_db(float db) {
    return db <= kKneeDbfs ? db : kKneeDbfs + kKneeRangeDb * std::tanh((db - kKneeDbfs) / kKneeRangeDb);
}
inline float db_to_amp(float db) { return std::pow(10.0f, db / 20.0f); }
// A layer's level (the spatialiser's `level`, its law ref/d x the air) that puts a source of RMS
// `rms` on the curve: the curve's 1/d is the spatialiser's, so it does not change with the distance.
inline float layer_level(float rms) { return db_to_amp(kSourceSpl - kSplToDbfs) / (kRef * rms); }
// A recorded pass's volume (play_tracked: no law of its own) for a closest approach at d_min: its
// loudest moment on the curve there.
inline float pass_volume(float d_min) { return db_to_amp(target_dbfs(d_min) - kPassPeakDbfs); }
// The jets together, `sum_db` loud off the curve: every jet's level x this (the knee on the sum).
inline float group_knee(float sum_db) { return db_to_amp(knee_db(sum_db) - sum_db); }
// What the game measured this frame (pilot.cpp pilot_audio_tick, game thread): the knee's factor and
// the jets' level x 1/duck - read by spacejets.cpp for the recorded passes.
struct Live { float knee = 1.0f, undo_duck = 1.0f; };
inline Live live;
// How much the rest of the mix is ducked (dB, <= 0) under jets that together are `jets_db` loud.
inline float duck_db(float jets_db) { return -std::clamp((jets_db - kDuckFromDbfs) * 0.5f, 0.0f, kDuckMaxDb); }

// --- POWER, THE GROUND, AND WHERE IT ENDS (2026-12-07, the owner: "airplanes are too hearable from
// long distances without being in the air") ---
// The curve above is a jet at PATROL power (N1 0.8) in the air. A jet idling or taxiing on the ground
// is two things less:
//   POWER     a jet's sound power goes about as N1^3 (the jet's speed out of the nozzle rises steeply
//             with the fan's): power_db = 30 log10(N1 / 0.8) - idle (0.22) -17 dB, full +3 dB - and the
//             afterburner +4 dB on that (kBurnerDb). An engine running down keeps falling below idle.
//   GROUND    a source and a listener both near the ground: the sound grazes over grass and earth,
//             which takes up to kGroundMaxDb (from 50 m, all of it by 500 m - the ground effect's dip
//             at the roar's own frequencies) plus kGroundDbPerM a metre. Gone once the path rises
//             (their mean height 4 -> 30 m): a jet that has climbed away is heard as in the air.
//             (Hills and buildings in the line are the occlusion's: sound_occlusion.h, as for any source.)
//   THE END   heard_dbfs under kCutDbfs is nothing (faded over kCutFadeDb): an idling jet on the ground
//             is gone at ~1.1 km, one at full power with the afterburner on the ground at ~3.5 km, one in
//             the air at patrol power keeps the roar's 9 km.
// Heard at the side, standing: idle 50 m -18, 100 m -25, 200 m -34 (the wind), 600 m -53, 1 km -60 -> cut.
constexpr float kRefN1        = 0.80f;      // the curve's power (patrol)
constexpr float kIdleN1       = 0.22f;
constexpr float kBurnerDb     = 4.0f;
constexpr float kGroundMaxDb  = 10.0f;
constexpr float kGroundDbPerM = 0.005f;
constexpr float kCutDbfs      = -62.0f;
constexpr float kCutFadeDb    = 8.0f;
inline float power_db(float n1, float burner) {
    return 30.0f * std::log10((std::max)(n1, 0.01f) / kRefN1) + kBurnerDb * std::clamp(burner, 0.0f, 1.0f);
}
inline float ground_db(float d, float src_agl, float ear_agl) {
    const float hm = 0.5f * ((std::max)(src_agl, 0.0f) + (std::max)(ear_agl, 0.0f));
    const float grazing = 1.0f - smooth01((hm - 4.0f) / 26.0f);
    return grazing * (kGroundMaxDb * smooth01((d - 50.0f) / 450.0f) + kGroundDbPerM * (std::max)(d, 0.0f));
}
// A jet heard at d: dBFS RMS an ear, before the knee (its N1, afterburner, height over the ground,
// the listener's height over the ground).
inline float heard_dbfs(float d, float n1, float burner, float src_agl, float ear_agl) {
    return target_dbfs(d) + power_db(n1, burner) - ground_db(d, src_agl, ear_agl);
}
// 1 .. 0: heard at all (kCutDbfs, faded over kCutFadeDb above it).
inline float audible(float heard_db) { return smooth01((heard_db - kCutDbfs) / kCutFadeDb); }
// What a layer's `level` is multiplied by, against the curve at patrol power in the air: the power, the
// ground and the end. aim_db: how much louder the engine is in the listener's direction than from the
// side (jet_synth.h jet_layers::aim_db) - only for where it ends; the synthesiser applies it itself.
inline float level_factor(float d, float n1, float burner, float src_agl, float ear_agl, float aim_db = 0.0f) {
    const float h = heard_dbfs(d, n1, burner, src_agl, ear_agl);
    return db_to_amp(h - target_dbfs(d)) * audible(h + aim_db);
}
// THE SPOOL: N1 follows what is asked as a jet's does - slowly (up from idle to 95 % in ~4 s, down in
// ~3 s), and a shut-down engine runs down over ~10 s. `want` 0 = shut down.
constexpr float kSpoolUpS = 1.4f, kSpoolDownS = 1.0f, kRunDownS = 3.5f;
inline float spool_step(float n1, float want, float dt) {
    const float tau = want <= 0.0f ? kRunDownS : (want > n1 ? kSpoolUpS : kSpoolDownS);
    return n1 + (want - n1) * (1.0f - std::exp(-(std::max)(dt, 0.0f) / tau));
}
// N1 a throttle asks for (0..1): idle at 0.
inline float n1_for_throttle(float thr) { return kIdleN1 + (1.0f - kIdleN1) * std::clamp(thr, 0.0f, 1.0f); }

// How much of a jet is the recordings' roar (0 the engine .. 1 the roar), by its height over the
// ground under it (agl) and its distance from the listener (d). (2026-12-07: by the distance only
// once it is off the ground - the recordings are of jets in the air; one on the runway far off stays
// its engine, which the ground and the air make a low rumble.)
inline float roar_share(float agl, float d) {
    const float high = smooth01((agl - kHighFrom) / (kHighTo - kHighFrom)) * smooth01((d - kHighAway0) / (kHighAway1 - kHighAway0));
    const float dist_w = smooth01((d - kDistFrom) / (kDistTo - kDistFrom)) * smooth01((agl - 10.0f) / 30.0f);
    return (std::max)(high, dist_w);
}
// Equal power (the two are not alike: their energies add).
struct Mix { float synth = 1.0f, roar = 0.0f; };
inline Mix mix_of(float share) {
    share = std::clamp(share, 0.0f, 1.0f);
    return { std::cos(share * 1.5707963f), std::sin(share * 1.5707963f) };
}

// A recorded pass: the jet at a medium height, its closest approach within reach, the listener
// down on the ground.
inline bool pass_wanted(float agl, float d_min, float ear_agl) {
    return agl >= kPassAglMin && agl <= kPassAglMax && d_min <= kPassMaxM && ear_agl <= kPassEarAgl;
}

// The time sound takes from a source moving straight on at v (at p now) to the ear: tau with
// |p - v tau - ear| = c tau. (A jet's track bends: Track::heard is the exact one.)
inline float delay_straight(glm::vec3 p, glm::vec3 v, glm::vec3 ear) {
    float tau = glm::length(p - ear) / sound_space::kSpeedOfSound;
    for (int i = 0; i < 12; ++i) tau = glm::length(p - v * tau - ear) / sound_space::kSpeedOfSound;
    return tau;
}

// The ground's reflection: how much later it comes than the direct sound (s). The listener's
// ground is taken as the plane; h_src and h_ear are heights over it, dh the distance along it.
inline float reflect_delay_s(float dh, float h_src, float h_ear) {
    h_src = (std::max)(h_src, 0.0f); h_ear = (std::max)(h_ear, 0.0f);
    const float direct = std::sqrt(dh * dh + (h_src - h_ear) * (h_src - h_ear));
    const float bounced = std::sqrt(dh * dh + (h_src + h_ear) * (h_src + h_ear));
    return (bounced - direct) / sound_space::kSpeedOfSound;
}
// ... and how much of it there is: the ground's, while the listener stands near it.
// (up on a roof or a tower the bounce comes too late to colour the sound: it is left out from 15 m)
inline float reflect_gain(float h_ear) { return kGroundR * (1.0f - smooth01((h_ear - 5.0f) / 10.0f)); }

// A jet's own track, for the moment its sound left (game thread).
struct Track {
    struct Pt { double t; glm::vec3 p, v; };
    static constexpr int kN = 256;          // a sample each 0.08 s: 20 s back (sound from 7 km is 20 s late)
    static constexpr double kEveryS = 0.08;
    Pt pts[kN];
    int head = 0, n = 0;
    void push(double t, glm::vec3 p, glm::vec3 v) {
        if (n > 0 && t - pts[(head + kN - 1) % kN].t < kEveryS) { pts[(head + kN - 1) % kN] = { t, p, v }; return; }       // (the newest follows every frame)
        pts[head] = { t, p, v }; head = (head + 1) % kN; n = (std::min)(n + 1, kN);
    }
    const Pt& at(int i) const { return pts[(head + kN - n + i) % kN]; }       // 0 the oldest
    // Where the sound heard now at `ear` left from, the source's velocity then, and how long ago.
    // false: no track yet.
    bool heard(double now, glm::vec3 ear, glm::vec3& p, glm::vec3& v, float& tau) const {
        if (n == 0) return false;
        const float c = sound_space::kSpeedOfSound;
        // f(t) = |p(t) - ear| - c (now - t): rises with t (a jet is slower than sound); its zero is the moment
        auto f = [&](const Pt& q) { return glm::length(q.p - ear) - c * float(now - q.t); };
        if (f(at(n - 1)) <= 0.0f) { const Pt& q = at(n - 1); p = q.p; v = q.v; tau = float(now - q.t); return true; }       // (beside the ear)
        if (f(at(0)) > 0.0f) {          // older than the track: carried back along its first point's velocity
            const Pt& q = at(0);
            const float t0 = delay_straight(q.p, q.v, ear) - float(now - q.t);
            p = q.p - q.v * (std::max)(t0, 0.0f); v = q.v; tau = float(now - q.t) + (std::max)(t0, 0.0f);
            return true;
        }
        int lo = 0, hi = n - 1;         // f(lo) <= 0 < f(hi)
        while (hi - lo > 1) { const int m = (lo + hi) / 2; (f(at(m)) > 0.0f ? hi : lo) = m; }
        const Pt& a = at(lo); const Pt& b = at(hi);
        const float fa = f(a), fb = f(b), s = fb > fa ? std::clamp(-fa / (fb - fa), 0.0f, 1.0f) : 0.0f;
        p = glm::mix(a.p, b.p, s); v = glm::mix(a.v, b.v, s);
        tau = float(now - (a.t + (b.t - a.t) * double(s)));
        return true;
    }
};

// THE LOOP: the recorded passes' receding parts, levelled, joined and looped. `peaks` the second
// each pass is loudest (spacejets.cpp kClips). Mono floats at `rate`. Empty when there is nothing.
struct RoarLoopInfo { float seconds = 0.0f, rms = 0.0f; int parts = 0; };
inline std::vector<float> build_roar_loop(const std::vector<std::vector<float>>& clips, const std::vector<float>& peaks, int rate, RoarLoopInfo* info = nullptr) {
    const size_t X = size_t(rate);                                   // cross-fades of 1 s
    const size_t blk = size_t(rate / 20);                            // the level is measured over 50 ms
    std::vector<float> out;
    int parts = 0;
    for (size_t c = 0; c < clips.size() && c < peaks.size(); ++c) {
        const std::vector<float>& pcm = clips[c];
        const size_t a = size_t((peaks[c] + 1.8f) * float(rate)), b = pcm.size() > size_t(0.4f * float(rate)) ? pcm.size() - size_t(0.4f * float(rate)) : 0;
        if (b <= a + 3 * X) continue;                                // (too short to be a part)
        const size_t len = b - a, nb = len / blk;
        if (nb < 4) continue;
        // its level, block by block, then smoothed over a second
        std::vector<float> lv(nb), sm(nb);
        for (size_t k = 0; k < nb; ++k) {
            double e = 0.0;
            for (size_t i = 0; i < blk; ++i) { const float x = pcm[a + k * blk + i]; e += double(x) * x; }
            lv[k] = float(std::sqrt(e / double(blk)));
        }
        for (size_t k = 0; k < nb; ++k) {
            double e = 0.0; int m = 0;
            for (int j = -10; j <= 10; ++j) { const long q = long(k) + j; if (q < 0 || q >= long(nb)) continue; e += double(lv[size_t(q)]) * lv[size_t(q)]; ++m; }
            sm[k] = float(std::sqrt(e / double((std::max)(m, 1))));
        }
        // levelled: x kLoopRms / level, no more than x4 (12 dB: the noise at the end is not raised)
        std::vector<float> part(len);
        for (size_t i = 0; i < len; ++i) {
            const float kb = (float(i) / float(blk)) - 0.5f;
            const size_t k0 = size_t(std::clamp(kb, 0.0f, float(nb - 1))), k1 = (std::min)(k0 + 1, nb - 1);
            const float t = std::clamp(kb - float(k0), 0.0f, 1.0f);
            const float l = sm[k0] + (sm[k1] - sm[k0]) * t;
            part[i] = pcm[a + i] * std::clamp(kLoopRms / (std::max)(l, 1.0e-6f), 0.25f, 4.0f);
        }
        if (out.empty()) out = std::move(part);
        else {                                                       // joined: an equal-power cross-fade
            const size_t o = out.size() - X;
            for (size_t i = 0; i < X; ++i) {
                const float t = (float(i) + 0.5f) / float(X) * 1.5707963f;
                out[o + i] = out[o + i] * std::cos(t) + part[i] * std::sin(t);
            }
            out.insert(out.end(), part.begin() + long(X), part.end());
        }
        ++parts;
    }
    if (out.size() > 3 * X) {                                        // looped: the end fades into the start
        const size_t o = out.size() - X;
        for (size_t i = 0; i < X; ++i) {
            const float t = (float(i) + 0.5f) / float(X) * 1.5707963f;
            out[i] = out[o + i] * std::cos(t) + out[i] * std::sin(t);
        }
        out.resize(o);
    } else out.clear();
    if (info) {
        double e = 0.0; for (float x : out) e += double(x) * x;
        info->seconds = float(out.size()) / float(rate); info->rms = out.empty() ? 0.0f : float(std::sqrt(e / double(out.size()))); info->parts = parts;
    }
    return out;
}

// THE ROAR AS IT SOUNDS: the loop, with the ground's reflection and the swell far off. read() on
// the audio thread (AudioEngine::stream_start); the game sets the atomics.
struct RoarStream {
    static constexpr int kRate = 44100;
    const std::vector<float>* loop = nullptr;       // (lives to the end: the game's)
    std::atomic<float> refl_s{ 0.0f };              // the ground's reflection: its delay (s) ...
    std::atomic<float> refl_g{ 0.0f };              // ... and its share
    std::atomic<float> turb{ 0.0f };                // the swell, 0 .. 1
    std::atomic<float> rms{ 0.0f };                 // what it puts out (read by the game's log)

    explicit RoarStream(const std::vector<float>* l, uint32_t seed) : loop(l), rng_(seed * 2654435761u + 12345u) {
        if (loop && !loop->empty()) pos_ = size_t(seed * 7919u * 37u) % loop->size();
    }
    size_t read(float* out, size_t frames) {
        if (!loop || loop->empty()) { for (size_t i = 0; i < frames; ++i) out[i] = 0.0f; return frames; }
        const std::vector<float>& L = *loop;
        const float sr = float(kRate);
        const float d_t = std::clamp(refl_s.load(std::memory_order_relaxed) * sr, 1.0f, float(kRing - 4));
        const float g_t = refl_g.load(std::memory_order_relaxed), tb = turb.load(std::memory_order_relaxed);
        const float k_d = 1.0f - std::exp(-1.0f / (0.05f * sr));      // (the delay glides: a step would click)
        const float a_lp = 1.0f - std::exp(-2.0f * 3.14159265f * kGroundHz / sr);
        const float a_sw = 1.0f - std::exp(-2.0f * 3.14159265f * 0.6f / sr);
        const float sw_db = kTurbDb * tb * 0.11512925f;              // (dB -> ln)
        double e = 0.0;
        for (size_t i = 0; i < frames; ++i) {
            const float x = L[pos_];
            if (++pos_ >= L.size()) pos_ = 0;
            ring_[w_] = x;
            d_ += (d_t - d_) * k_d; g_ += (g_t - g_) * k_d;
            // (the reflection, a fractional delay read back from the ring)
            const float rp = float(w_) - d_ + float(kRing);
            const size_t i0 = size_t(rp) % kRing, i1 = (i0 + 1) % kRing;
            const float fr = rp - std::floor(rp);
            const float r = ring_[i0] + (ring_[i1] - ring_[i0]) * fr;
            w_ = (w_ + 1) % kRing;
            lp_ += (r - lp_) * a_lp;
            // (the swell: very low noise, about +-1)
            sw_ += (noise() * 170.0f - sw_) * a_sw;
            const float y = (x + g_ * lp_) * std::exp(sw_db * std::clamp(sw_, -2.0f, 2.0f));
            out[i] = y;
            e += double(y) * y;
        }
        rms.store(float(std::sqrt(e / double((std::max)(frames, size_t(1))))), std::memory_order_relaxed);
        return frames;
    }

private:
    static constexpr size_t kRing = 4096;           // 93 ms: the longest reflection heard (a listener 15 m up, the jet overhead: 87 ms) fits
    float noise() { rng_ = rng_ * 1664525u + 1013904223u; return float(int32_t(rng_)) * (1.0f / 2147483648.0f); }
    float ring_[kRing] = {};
    size_t pos_ = 0, w_ = 0;
    float d_ = 1.0f, g_ = 0.0f, lp_ = 0.0f, sw_ = 0.0f;
    uint32_t rng_;
};

}  // namespace vibe::jet_roar
