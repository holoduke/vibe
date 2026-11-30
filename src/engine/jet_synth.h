#pragma once
// A JET ENGINE, SYNTHESISED AS IT SOUNDS (2026-11-30). The piston simulator (live_engine.h) has
// no turbines; this is the published procedural model of a jet from the sound-design literature
// (A. Farnell, "Designing Sound", practical 24), with its numbers, written out in C++:
//
//   TURBINE  five sines at 3097, 4495, 5588, 7471 and 11000 Hz x the engine's speed (0..1),
//            weighted 0.25, 0.25, 1, 0.4, 0.4, their sum clipped at +-0.9: the whine, which
//            climbs as the engine spools up.
//   BURN     white noise -> band-pass 8 kHz (Q 0.5) -> a resonant band at 150 Hz x speed^2
//            (Q 1) -> high-pass 120 Hz -> x 120, clipped at +-1 -> a band at 12 kHz x speed
//            (Q 0.6): the roar of the burning and the forced air, which opens with the speed.
//   OUT      0.1 x low-pass 11 kHz (burn + 0.5 turbine).
//
// Added here (not in the model): the engine's speed follows what is asked over 1.6 s, not
// 0.8 s (a jet spools slowly); the whine and the roar grow with the speed, so an idling engine
// is not as loud as one at full power; and an AFTERBURNER, a low rumble (noise under 260 Hz,
// fluttering) on top.
//
// read() runs ON THE AUDIO THREAD (AudioEngine::stream_start): a dozen filters a sample, no
// lock, no allocation. The game thread only sets `want` and `burner`.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vibe {

struct JetSynth {
    static constexpr int kRate = 44100;
    std::atomic<float> want{ 0.0f };        // the engine's speed asked for, 0 (stopped) .. 1 (full power)
    std::atomic<float> burner{ 0.0f };      // the afterburner, 0 .. 1
    std::atomic<float> now{ 0.0f };         // the speed it has (read by the game)

    size_t read(float* out, size_t frames) {
        constexpr float kPi = 3.14159265f, sr = float(kRate);
        static const float kHz[5] = { 3097.0f, 4495.0f, 5588.0f, 7471.0f, 11000.0f }, kAmp[5] = { 0.25f, 0.25f, 1.0f, 0.4f, 0.4f };
        const float w = want.load(std::memory_order_relaxed), ab_t = burner.load(std::memory_order_relaxed);
        const float k_speed = 1.0f - std::exp(-1.0f / (1.6f * sr)), k_ab = 1.0f - std::exp(-1.0f / (0.35f * sr));
        size_t i = 0;
        while (i < frames) {
            // (the filters follow the speed every 32 samples)
            const float s = speed_;
            bp1_.band(8000.0f, 0.5f, sr);
            bp2_.band((std::max)(150.0f * s * s, 20.0f), 1.0f, sr);
            bp3_.band((std::min)((std::max)(12000.0f * s, 60.0f), 0.45f * sr), 0.6f, sr);
            const float hp_a = std::exp(-2.0f * kPi * 120.0f / sr), lp_a = 1.0f - std::exp(-2.0f * kPi * 11000.0f / sr), ab_a = 1.0f - std::exp(-2.0f * kPi * 260.0f / sr);
            const float whine = (std::min)(1.0f, s * 1.6f), roar = 0.15f + 0.85f * s * s;
            const size_t end = (std::min)(frames, i + 32);
            for (; i < end; ++i) {
                speed_ += (w - speed_) * k_speed;
                ab_ += (ab_t - ab_) * k_ab;
                float turb = 0.0f;
                for (int k = 0; k < 5; ++k) {
                    ph_[k] += kHz[k] * speed_ / sr;
                    if (ph_[k] >= 1.0f) ph_[k] -= 1.0f;
                    turb += kAmp[k] * std::sin(2.0f * kPi * ph_[k]);
                }
                turb = (std::max)(-0.9f, (std::min)(0.9f, turb)) * whine;
                const float n = noise();
                float b = bp2_.run(bp1_.run(n));
                const float hp = b - hp_x_ + hp_a * hp_y_;       // high-pass 120 Hz
                hp_x_ = b; hp_y_ = hp;
                b = bp3_.run((std::max)(-1.0f, (std::min)(1.0f, hp * 120.0f))) * roar;
                // the afterburner: low noise that flutters
                ab_lp1_ += (noise() - ab_lp1_) * ab_a; ab_lp2_ += (ab_lp1_ - ab_lp2_) * ab_a;
                flut_ += (noise() - flut_) * 0.0008f;
                const float rumble = ab_lp2_ * 26.0f * ab_ * (0.75f + 6.0f * flut_);
                lp_ += (b + 0.5f * turb + rumble - lp_) * lp_a;
                out[i] = 0.1f * lp_ * (std::min)(1.0f, speed_ * 12.0f);       // (a stopped engine is silent)
            }
        }
        now.store(speed_, std::memory_order_relaxed);
        return frames;
    }

private:
    struct Band {       // a band-pass, 0 dB at its centre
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
    float noise() { rng_ = rng_ * 1664525u + 1013904223u; return float(int32_t(rng_)) * (1.0f / 2147483648.0f); }

    Band bp1_, bp2_, bp3_;
    float speed_ = 0.0f, ab_ = 0.0f, ph_[5] = {}, hp_x_ = 0.0f, hp_y_ = 0.0f, lp_ = 0.0f, ab_lp1_ = 0.0f, ab_lp2_ = 0.0f, flut_ = 0.0f;
    uint32_t rng_ = 0x1234567u;
};

}  // namespace vibe
