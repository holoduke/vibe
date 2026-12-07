#pragma once
// A JET ENGINE, SYNTHESISED AS IT SOUNDS (2026-11-30; layers rebuilt 2026-12-07, the owner: "the
// sound of airplanes must be more like real jets").
//
// A turbofan heard from outside is a handful of sounds that come from different parts of the
// engine, change differently with the power and go out in different directions. Each is a LAYER
// here, made from noise and sines with the numbers of a small military turbofan:
//
//   INLET (strongest in front, -6 dB beside it, -12 dB behind)
//     WHINE      the high-pressure compressor's blade tones: 5.2 kHz x N2 and 1.37 x that, with
//                side bands one HP shaft turn apart; N2 = 0.55 + 0.45 N1, so it is there at idle
//                (4.1 kHz) and is most of what an idling jet is
//     FAN        the fan's blade-passing tone, 2.4 kHz x N1, and two harmonics: low at idle
//                (0.5 kHz), it climbs with the power
//     BUZZ-SAW   at high power the fan's tips go supersonic: every blade's shock a little
//                different, a ragged saw tooth at the blade rate whose energy sits at the
//                multiples of the SHAFT rate (92 Hz at full power). Fades in from N1 0.75 to 0.95.
//   EXHAUST (strongest at 140 deg from the nose, -8 dB beside, -14 dB in front, -3 dB straight behind)
//     ROAR       the jet's mixing noise, big eddies: broadband, its peak at 60 + 240 N1^2 Hz
//     TURBINE    the turbine's tone out of the nozzle, 8.8 kHz x N2, weak
//     CRACKLE    the shocks of a fast jet: sharp positive pressure spikes at random (25 - 85 a
//                second), from N1 0.9, most with the afterburner
//     BURNER     the afterburner's low roar (noise under 110 Hz) that flutters
//   ALL ROUND
//     HISS       the jet's small eddies: noise at 400 + 1600 N1 Hz (-3 dB in front)
//     CORE       the combustion's rumble (noise under 180 Hz), a little uneven
//
// Every layer is made at UNIT RMS (its normaliser is worked out from its filter, kLayerNorm) and
// weighed by the power (weights()); the sum is divided by the weights' energy SEEN FROM THE
// SIDE, so the output RMS is kOut beside the engine whatever the power. How LOUD an engine is at
// a power (and on the ground, and at a distance) is the caller's: jet_roar.h power_db /
// heard_dbfs. In front and behind the layers' directivity changes both tone and level.
//
// The game sets n1 (its own spool model, jet_roar.h spool_step: the engine's slow response), the
// afterburner and `aim` (the cosine of the angle between the nose and the listener, at the moment
// the sound left). All are followed per sample, never stepped. read() runs ON THE AUDIO THREAD
// (AudioEngine::stream_start): ~10 filters and ~12 sines a sample, no lock, no allocation.
// Rendered and measured offline by tools/sound/jetsound_main.cpp (vibe_jetsound); tests/test_jet_sound.cpp.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vibe {

namespace jet_layers {
enum Layer { Whine, Fan, Buzz, Roar, Turbine, Crackle, Burner, Hiss, Core, kCount };
inline constexpr const char* kName[kCount] = { "whine", "fan", "buzz-saw", "roar", "turbine", "crackle", "burner", "hiss", "core" };

inline float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
inline float n2_of(float n1) { return 0.55f + 0.45f * std::clamp(n1, 0.0f, 1.0f); }

// How much of each layer at a power (relative RMS; the sum is normalised by the caller).
// n1 0.22 idle .. 1 full; ab 0..1.
struct Weights { float w[kCount]; };
inline Weights weights(float n1, float ab) {
    const float t = std::clamp((n1 - 0.22f) / 0.78f, 0.0f, 1.0f);
    Weights W{};
    W.w[Whine]   = 0.95f - 0.55f * t;
    W.w[Fan]     = 0.28f + 0.30f * t;
    W.w[Buzz]    = 0.55f * smooth01((n1 - 0.75f) / 0.20f);
    W.w[Roar]    = 0.22f + 1.30f * t * std::sqrt(t);
    W.w[Turbine] = 0.22f;
    W.w[Crackle] = 0.20f * smooth01((n1 - 0.90f) / 0.10f) + 0.60f * ab;
    W.w[Burner]  = 1.30f * ab;
    W.w[Hiss]    = 0.30f + 0.50f * t;
    W.w[Core]    = 0.40f + 0.10f * t;
    return W;
}

// Directivity: each layer's gain by the angle from the nose (aim = cos of it). Inlet layers
// forward, exhaust layers to the rear quarter (their peak at 140 deg), the rest nearly round.
struct Gains { float g[kCount]; };
inline float db_amp(float db) { return std::pow(10.0f, db / 20.0f); }
inline float exhaust_db(float aim) {
    // degrees from the nose -> dB: 0 -14, 90 -8, 140 0, 180 -3 (piecewise linear)
    const float deg = std::acos(std::clamp(aim, -1.0f, 1.0f)) * 57.2957795f;
    if (deg < 90.0f)  return -14.0f + 6.0f * deg / 90.0f;
    if (deg < 140.0f) return -8.0f + 8.0f * (deg - 90.0f) / 50.0f;
    return -3.0f * (deg - 140.0f) / 40.0f;
}
inline float inlet_db(float aim) { return -6.0f * (1.0f - std::clamp(aim, -1.0f, 1.0f)); }
inline Gains directivity(float aim) {
    const float in = db_amp(inlet_db(aim)), ex = db_amp(exhaust_db(aim));
    const float hiss = db_amp(-3.0f * std::max(aim, 0.0f));
    Gains G{};
    G.g[Whine] = G.g[Fan] = G.g[Buzz] = in;
    G.g[Roar] = G.g[Turbine] = G.g[Crackle] = G.g[Burner] = ex;
    G.g[Hiss] = hiss;
    G.g[Core] = 1.0f;
    return G;
}
// Normalised to unit RMS seen from the side (aim 0): the output level the same at every power.
inline float side_norm(const Weights& W) {
    const Gains S = directivity(0.0f);
    float e = 0.0f;
    for (int i = 0; i < kCount; ++i) e += W.w[i] * W.w[i] * S.g[i] * S.g[i];
    return 1.0f / std::sqrt(std::max(e, 1.0e-6f));
}
// How much louder (dB) the engine is heard at `aim` than from the side, at a power: the
// directivity's whole effect on the level (for the jets' knee and where they stop being heard -
// jet_roar.h; the synthesiser itself applies it per layer). Idle: in front +3.5, behind -1; full
// power with the afterburner: in front -1, at 140 deg +5.
inline float aim_db(float n1, float ab, float aim) {
    const Weights W = weights(n1, ab);
    const Gains G = directivity(aim);
    float e = 0.0f;
    for (int i = 0; i < kCount; ++i) e += W.w[i] * W.w[i] * G.g[i] * G.g[i];
    return 10.0f * std::log10(std::max(e, 1.0e-9f)) + 20.0f * std::log10(side_norm(W));
}
}  // namespace jet_layers

struct JetSynth {
    static constexpr int kRate = 44100;
    static constexpr float kOut = 0.038f;   // the output RMS seen from the side (the old synth's at patrol power)
    std::atomic<float> want{ 0.0f };        // N1, the fan's speed 0 (stopped) .. 0.22 idle .. 1 full (spooled by the game)
    std::atomic<float> burner{ 0.0f };      // the afterburner, 0 .. 1
    std::atomic<float> aim{ 0.0f };         // cos(angle between the nose and the listener): 1 in front, -1 behind
    std::atomic<float> now{ 0.0f };         // the N1 it has (read by the game)
    std::atomic<float> layer_rms[jet_layers::kCount] = {};     // each layer's RMS as it went out, after weight and direction (the log; the tests)

    JetSynth() {
        // the buzz-saw's blades: each a little different (fixed, so an engine keeps its voice)
        uint32_t r = 0x9e3779b9u;
        for (int b = 0; b < kBlades; ++b) { r = r * 1664525u + 1013904223u; blade_[b] = 0.55f + 0.9f * float(r >> 8) * (1.0f / 16777216.0f); }
        float e = 0.0f; for (float a : blade_) e += a * a;
        blade_rms_ = std::sqrt(e / float(kBlades));
    }
    explicit JetSynth(uint32_t seed) : JetSynth() { rng_ = 0x1234567u ^ (seed * 2654435761u); }

    size_t read(float* out, size_t frames) {
        using namespace jet_layers;
        constexpr float sr = float(kRate);
        const float n1_t = std::clamp(want.load(std::memory_order_relaxed), 0.0f, 1.05f);
        const float ab_t = std::clamp(burner.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const float aim_t = std::clamp(aim.load(std::memory_order_relaxed), -1.0f, 1.0f);
        const float k_n1 = 1.0f - std::exp(-1.0f / (0.06f * sr)), k_ab = 1.0f - std::exp(-1.0f / (0.35f * sr)), k_aim = 1.0f - std::exp(-1.0f / (0.10f * sr));
        float acc[kCount] = {};
        size_t i = 0;
        while (i < frames) {
            // (filters, weights and directions follow every 32 samples)
            const float n1 = n1_, n2 = n2_of(n1), ab = ab_;
            const Weights W = weights(n1, ab);
            const Gains G = directivity(aim_);
            const float norm = side_norm(W) * kOut * (std::min)(1.0f, n1 * 12.0f);       // (a stopped engine is silent)
            float m[kCount];
            for (int k = 0; k < kCount; ++k) m[k] = W.w[k] * G.g[k] * norm;
            const float f_ls = 60.0f + 240.0f * n1 * n1, f_fs = 400.0f + 1600.0f * n1;
            roar_.band(f_ls, 0.6f, sr); hiss_.band(f_fs, 0.5f, sr);
            const float roar_n = band_norm(f_ls, 0.6f), hiss_n = band_norm(f_fs, 0.5f);
            const float f_wh = 5200.0f * n2, f_fan = 2400.0f * n1, f_tu = 8800.0f * n2, f_hp = 230.0f * n2;
            const float crackle_rate = 25.0f + 60.0f * ab, p_crack = crackle_rate / sr;
            const float crack_n = 1.0f / std::sqrt(crackle_rate * kCrackTau * 0.8f);      // (shot noise of exponential pulses: RMS sqrt(rate tau E[A^2] / 2), E[A^2] = 1.6 with the tail cut at 3)
            const float crack_k = std::exp(-1.0f / (kCrackTau * sr));
            const size_t end = (std::min)(frames, i + 32);
            for (; i < end; ++i) {
                n1_ += (n1_t - n1_) * k_n1;
                ab_ += (ab_t - ab_) * k_ab;
                aim_ += (aim_t - aim_) * k_aim;
                // slow unevenness: the tones' wobble, the combustion's and the burner's flutter
                wob_ += (noise() - wob_) * 0.0006f;          // ~4 Hz
                flut_ += (noise() - flut_) * 0.0012f;        // ~8 Hz
                const float wob = std::clamp(wob_ * 100.0f, -2.5f, 2.5f), flut = std::clamp(flut_ * 70.0f, -2.5f, 2.5f);      // (RMS about 1)
                // WHINE: two compressor tones and the HP shaft's side bands; the pitch wanders 0.3 %
                const float fw = f_wh * (1.0f + 0.003f * wob);
                const float whine = (sn(ph_[0], fw) + 0.5f * sn(ph_[1], fw * 1.37f) + 0.3f * sn(ph_[2], fw + f_hp) + 0.3f * sn(ph_[3], fw - f_hp))
                                  * kWhineNorm * (1.0f + 0.2f * wob);
                // FAN: the blade-passing tone and two harmonics
                const float ff = f_fan * (1.0f + 0.002f * wob);
                const float fan = (sn(ph_[4], ff) + 0.5f * sn(ph_[5], 2.0f * ff) + 0.25f * sn(ph_[6], 3.0f * ff)) * kFanNorm * (1.0f - 0.15f * wob);
                // BUZZ-SAW: the ragged saw (polyBLEP at each blade's step), the shaft turning at f_fan / blades
                const float buzz = buzz_sample(f_fan / sr) * (1.0f / (blade_rms_ * 0.28868f));
                // ROAR: the big eddies (and their slow rolling)
                const float roar = roar_.run(noise()) * roar_n * (1.0f + 0.2f * flut);
                // TURBINE
                const float turb = sn(ph_[7], f_tu * (1.0f + 0.004f * wob)) * 1.41421356f;
                // CRACKLE: sharp positive spikes at random, each decaying in 0.4 ms
                cr_ *= crack_k;
                if (uni() < p_crack) cr_ += (std::min)(-std::log((std::max)(uni(), 1.0e-6f)), 3.0f);        // (an exponential amplitude, its rare tail cut: no spike 20 dB over the rest)
                const float crk_raw = cr_ * crack_n;
                const float crackle = crk_raw - cr_hp_;                                // (its mean taken off: a high-pass)
                cr_hp_ += (crk_raw - cr_hp_) * 0.03f;
                // BURNER: low noise that flutters
                ab1_ += (noise() - ab1_) * kBurnA; ab2_ += (ab1_ - ab2_) * kBurnA;
                const float burn = ab2_ * kBurnNorm * (0.4f + 0.75f * std::abs(flut));
                // HISS
                const float hiss = hiss_.run(noise()) * hiss_n;
                // CORE
                co1_ += (noise() - co1_) * kCoreA; co2_ += (co1_ - co2_) * kCoreA;
                const float core = co2_ * kCoreNorm * (1.0f + 0.3f * wob);
                const float l[kCount] = { whine, fan, buzz, roar, turb, crackle, burn, hiss, core };
                float y = 0.0f;
                for (int k = 0; k < kCount; ++k) { const float v = l[k] * m[k]; y += v; acc[k] += v * v; }
                lp_ += (y - lp_) * kTopA;                    // (the top: 12 kHz)
                out[i] = lp_;
            }
        }
        for (int k = 0; k < kCount; ++k) layer_rms[k].store(std::sqrt(acc[k] / float((std::max)(frames, size_t(1)))), std::memory_order_relaxed);
        now.store(n1_, std::memory_order_relaxed);
        return frames;
    }

    // White noise of the generator below (uniform -1..1) through a constant-peak band-pass at f, Q:
    // its RMS is ~sqrt(pi f / (Q sr) / 3); this undoes that.
    static float band_norm(float f, float q) { return 1.0f / std::sqrt(3.14159265f * f / (q * float(kRate)) / 3.0f); }
    // ... and through two equal one-pole low-passes of coefficient a (pole p = 1 - a):
    // a^4 (1 + p^2) / (1 - p^2)^3 x 1/3.
    static float lp2_norm(float a) { const float p = 1.0f - a, p2 = p * p; return 1.0f / std::sqrt(a * a * a * a * (1.0f + p2) / ((1.0f - p2) * (1.0f - p2) * (1.0f - p2)) / 3.0f); }

private:
    static constexpr int kBlades = 26;
    static constexpr float kCrackTau = 0.0004f;
    static constexpr float kWhineNorm = 1.18257f;       // 1 / RMS of the four sines (amplitudes 1, .5, .3, .3: sqrt(1.43 / 2))
    static constexpr float kFanNorm = 1.23443f;         // 1 / RMS of the three (1, .5, .25: sqrt(1.3125 / 2))
    inline static const float kBurnA = 1.0f - std::exp(-2.0f * 3.14159265f * 110.0f / float(kRate));
    inline static const float kCoreA = 1.0f - std::exp(-2.0f * 3.14159265f * 180.0f / float(kRate));
    inline static const float kBurnNorm = lp2_norm(kBurnA);
    inline static const float kCoreNorm = lp2_norm(kCoreA);
    inline static const float kTopA = 1.0f - std::exp(-2.0f * 3.14159265f * 12000.0f / float(kRate));

    struct Band {       // a band-pass, 0 dB at its centre (RBJ)
        float b0 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        void band(float hz, float q, float sr) {
            const float w0 = 2.0f * 3.14159265f * hz / sr, al = std::sin(w0) / (2.0f * q), a0 = 1.0f + al;
            b0 = al / a0; b2 = -al / a0; a1 = -2.0f * std::cos(w0) / a0; a2 = (1.0f - al) / a0;
        }
        float run(float x) {
            const float y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }
    };
    float sn(float& ph, float hz) {
        ph += hz * (1.0f / float(kRate));
        ph -= std::floor(ph);
        return std::sin(6.2831853f * ph);
    }
    static float blep(float t, float dt) {       // polyBLEP residual for a unit step at t = 0
        if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
        if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
        return 0.0f;
    }
    // One sample of the ragged saw: the shaft's phase over a turn; each blade's tooth falls from +a/2
    // to -a/2 over its pitch, then steps up to the next blade's +a'/2 (the step band-limited).
    float buzz_sample(float tooth_dt) {
        tooth_dt = std::clamp(tooth_dt, 1.0e-6f, 0.45f);
        sp_ += tooth_dt;
        if (sp_ >= 1.0f) { sp_ -= 1.0f; blade_i_ = (blade_i_ + 1) % kBlades; }
        const float a = blade_[blade_i_], a_prev = blade_[(blade_i_ + kBlades - 1) % kBlades], a_next = blade_[(blade_i_ + 1) % kBlades];
        float y = a * (0.5f - sp_);
        // the step at the tooth's start (from -a_prev/2 up to +a/2) and the one coming (-a/2 to +a_next/2)
        if (sp_ < tooth_dt) y += 0.5f * (a_prev + a) * blep(sp_, tooth_dt) * 0.5f;
        else if (sp_ > 1.0f - tooth_dt) y += 0.5f * (a + a_next) * blep(sp_, tooth_dt) * 0.5f;
        bz_hp_ += (y - bz_hp_) * 0.03f;           // (its mean off: a high-pass ~200 Hz)
        return y - bz_hp_;
    }
    float noise() { rng_ = rng_ * 1664525u + 1013904223u; return float(int32_t(rng_)) * (1.0f / 2147483648.0f); }
    float uni() { rng_ = rng_ * 1664525u + 1013904223u; return float(rng_ >> 8) * (1.0f / 16777216.0f); }

    Band roar_, hiss_;
    float n1_ = 0.0f, ab_ = 0.0f, aim_ = 0.0f, ph_[8] = {}, lp_ = 0.0f;
    float wob_ = 0.0f, flut_ = 0.0f, cr_ = 0.0f, cr_hp_ = 0.0f, ab1_ = 0.0f, ab2_ = 0.0f, co1_ = 0.0f, co2_ = 0.0f;
    float sp_ = 0.0f, bz_hp_ = 0.0f, blade_[kBlades] = {}, blade_rms_ = 1.0f;
    int blade_i_ = 0;
    uint32_t rng_ = 0x1234567u;
};

}  // namespace vibe
