#pragma once
// WHAT A MOVING CAR SOUNDS OF BESIDES ITS ENGINE (2026-11-30): the tyres on the ground and the air
// past the body, made as they sound (a stream on the audio thread, as jet_synth.h). Without them
// 130 km/h sounds as 30 does but for the engine's pitch.
//
//   ROLL    noise through a band that climbs with the speed (220 Hz at a walk, about 900 Hz at
//           160 km/h, Q 0.8) and a rumble under 110 Hz: tread on a hard road.
//   ROUGH   off the road (grass, sand, snow, rock: `rough` 0..1) the rumble is four times as much
//           and stones and stalks tick against the tyre: random grains, each a few milliseconds of
//           noise through a band at 1.2 - 3.5 kHz, the more of them the faster.
//   WIND    noise through a band at 350 - 1500 Hz (Q 0.6) whose loudness goes with the speed
//           squared and wanders by a fifth (gusts).
//
// The game thread sets `roll` (the wheels' speed over the ground, 0..1 at 45 m/s; 0 in the air),
// `rough` and `wind` (the car's speed through the air, 0..1 at 60 m/s); they are followed over a
// tenth of a second here. `rms` is what came out over the last block (for the log).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vibe {

struct RoadSynth {
    static constexpr int kRate = 44100;
    std::atomic<float> roll{ 0.0f }, rough{ 0.0f }, wind{ 0.0f };
    std::atomic<float> rms{ 0.0f };

    size_t read(float* out, size_t frames) {
        constexpr float kPi = 3.14159265f, sr = float(kRate);
        const float roll_t = roll.load(std::memory_order_relaxed), rough_t = rough.load(std::memory_order_relaxed), wind_t = wind.load(std::memory_order_relaxed);
        const float k = 1.0f - std::exp(-1.0f / (0.10f * sr));
        const float rum_a = 1.0f - std::exp(-2.0f * kPi * 110.0f / sr);
        double sum = 0.0;
        size_t i = 0;
        while (i < frames) {
            tread_.band(220.0f + 700.0f * roll_, 0.8f, sr);
            air_.band(350.0f + 1150.0f * wind_, 0.6f, sr);
            const size_t end = (std::min)(frames, i + 32);
            for (; i < end; ++i) {
                roll_ += (roll_t - roll_) * k; rough_ += (rough_t - rough_) * k; wind_ += (wind_t - wind_) * k;
                const float n = noise();
                rum1_ += (n - rum1_) * rum_a; rum2_ += (rum1_ - rum2_) * rum_a;
                // (the road: louder than linear with the speed, as tyres are)
                const float r = roll_ * (0.35f + 0.65f * roll_);
                float v = r * (0.9f * tread_.run(n) + rum2_ * 7.0f * (1.0f + 3.0f * rough_));
                // the grains of rough ground
                if (grain_left_ <= 0 && noise01() < rough_ * roll_ * 0.004f + 0.0f) {
                    grain_left_ = grain_len_ = 60 + int(noise01() * 200.0f);
                    grain_amp_ = 0.25f + 0.75f * noise01();
                    grain_.band(1200.0f + 2300.0f * noise01(), 2.5f, sr);
                }
                if (grain_left_ > 0) {
                    const float e = float(grain_left_) / float(grain_len_);
                    v += grain_.run(noise()) * e * e * grain_amp_ * 1.6f * rough_;
                    --grain_left_;
                }
                // the wind: gusting a little
                gust_ += (noise() - gust_) * 0.00012f;
                v += air_.run(noise()) * wind_ * wind_ * 1.3f * (1.0f + 12.0f * gust_);
                out[i] = 0.5f * v;
                sum += double(out[i]) * double(out[i]);
            }
        }
        if (frames) rms.store(float(std::sqrt(sum / double(frames))), std::memory_order_relaxed);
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
    float noise01() { rng_ = rng_ * 1664525u + 1013904223u; return float(rng_ >> 8) * (1.0f / 16777216.0f); }

    Band tread_, air_, grain_;
    float roll_ = 0.0f, rough_ = 0.0f, wind_ = 0.0f, rum1_ = 0.0f, rum2_ = 0.0f, gust_ = 0.0f, grain_amp_ = 0.0f;
    int grain_left_ = 0, grain_len_ = 1;
    uint32_t rng_ = 0x2F6E2B1u;
};

}  // namespace vibe
