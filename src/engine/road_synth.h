#pragma once
// WHAT A MOVING CAR SOUNDS OF BESIDES ITS ENGINE (2026-11-30): the tyres on the ground and the air
// past the body, made as they sound (a stream on the audio thread, as jet_synth.h). Without them
// 130 km/h sounds as 30 does but for the engine's pitch.
//
//   ROLL    noise through a band that climbs with the speed (220 Hz at a walk, about 900 Hz at
//           160 km/h, Q 0.8) and a rumble under 110 Hz: tread on a hard road.
//   GROUND  (2026-12-12) what the wheels stand on, as shares (`surf`, the wheels on the ground; jeep.cpp
//           car_surface's kinds): ROAD the tread above; GRASS a soft swish and an uneven rumble;
//           SAND a hiss; SNOW a crunch and a squeak; DIRT / GRAVEL / ROCK a crunch, a heavy rumble and
//           stones ticking against the tyre and the arches (random grains, each a few milliseconds of
//           noise through a band at 1.2 - 3.5 kHz, the more the faster and the rougher).
//   WET     a wet road (`wet` 0..1 x the road's share): the hiss of the water the tread throws, up
//           over 2 kHz, with the speed.
//   BUMPS   a wheel that is struck up hard (a kerb, a joint, a pothole: `bump()` from the game, by how
//           fast its spring was compressed): a thump - 65 Hz dying in 60 ms - and a click.
//   WIND    outside: noise through a band at 350 - 1500 Hz (Q 0.6) and a hiss above it, loudness with the
//           speed squared, wandering by a fifth (gusts). From the seat (`cabin`): a muffled roar under
//           400 Hz that rises more steeply with the speed (the body's seals and the glass).
//   CABIN   from the seat the tyres come through the floor: dull (under 900 Hz) with the body's boom
//           under them. Followed over 0.3 s (a change of view is a fade, not a step).
//
// The game thread sets `roll` (the wheels' speed over the ground, 0..1 at 45 m/s; 0 in the air),
// the ground's shares, `wet`, `wind` (the car's speed through the air, 0..1 at 60 m/s) and `cabin`;
// they are followed over a tenth of a second here. `rms` is what came out over the last block (for the log).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vibe {

struct RoadSynth {
    static constexpr int kRate = 44100;
    enum Ground { Road, Grass, Sand, Snow, Dirt, kGrounds };      // (jeep.cpp car_surface's kinds: road, grass, sand, snow, rock - and a dirt road is rock)
    std::atomic<float> roll{ 0.0f }, wind{ 0.0f }, wet{ 0.0f }, cabin{ 0.0f };
    std::atomic<float> surf[kGrounds] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    std::atomic<float> rms{ 0.0f };
    // (game thread) a wheel struck up: how hard, 0..1
    void bump(float amount) { bump_amp_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed); bump_seq_.fetch_add(1, std::memory_order_release); }

    size_t read(float* out, size_t frames) {
        constexpr float kPi = 3.14159265f, sr = float(kRate);
        const float roll_t = roll.load(std::memory_order_relaxed), wind_t = wind.load(std::memory_order_relaxed);
        const float wet_t = wet.load(std::memory_order_relaxed), cab_t = cabin.load(std::memory_order_relaxed);
        float g_t[kGrounds];
        for (int i = 0; i < kGrounds; ++i) g_t[i] = surf[i].load(std::memory_order_relaxed);
        if (const uint32_t s = bump_seq_.load(std::memory_order_acquire); s != bump_seen_) { bump_seen_ = s; thump_env_ = bump_amp_.load(std::memory_order_relaxed); thump_ph_ = 0.0f; click_left_ = 130; }
        const float k = 1.0f - std::exp(-1.0f / (0.10f * sr));
        const float kc = 1.0f - std::exp(-1.0f / (0.30f * sr));
        const float rum_a = 1.0f - std::exp(-2.0f * kPi * 110.0f / sr);
        const float thump_decay = std::exp(-1.0f / (0.060f * sr));
        double sum = 0.0;
        size_t i = 0;
        while (i < frames) {
            // (filters whose centre moves are set a block of 32 at a time)
            tread_.band(220.0f + 700.0f * roll_, 0.8f, sr);
            air_.band(350.0f + 1150.0f * wind_, 0.6f, sr);
            const float tex_w = g_[Grass] + g_[Sand] + g_[Snow] + g_[Dirt] + 1.0e-4f;
            tex_.band((500.0f * g_[Grass] + 1500.0f * g_[Sand] + 900.0f * g_[Snow] + 1100.0f * g_[Dirt]) / tex_w + 60.0f, 0.7f, sr);
            const size_t end = (std::min)(frames, i + 32);
            for (; i < end; ++i) {
                roll_ += (roll_t - roll_) * k; wind_ += (wind_t - wind_) * k; wet_ += (wet_t - wet_) * k; cab_ += (cab_t - cab_) * kc;
                for (int q = 0; q < kGrounds; ++q) g_[q] += (g_t[q] - g_[q]) * k;
                const float n = noise();
                rum1_ += (n - rum1_) * rum_a; rum2_ += (rum1_ - rum2_) * rum_a;
                // (the road: louder than linear with the speed, as tyres are)
                const float r = roll_ * (0.35f + 0.65f * roll_);
                // the rumble: on a road as it was; off it heavier (grass 2.5 x, sand 2 x, snow 1.5 x, dirt and gravel 3.5 x)
                const float rum_k = g_[Road] + 2.5f * g_[Grass] + 2.0f * g_[Sand] + 1.5f * g_[Snow] + 3.5f * g_[Dirt];
                const float rumble = rum2_ * 7.0f * rum_k;
                const float tread = 0.9f * tread_.run(n) * (g_[Road] + 0.35f * (1.0f - g_[Road]));
                // the ground's own texture (a swish, a hiss, a crunch): off the road
                const float tex = tex_.run(noise()) * (0.50f * g_[Grass] + 0.60f * g_[Sand] + 0.75f * g_[Snow] + 0.55f * g_[Dirt]) * (0.6f + 0.4f * crunch_);
                if ((crunch_t_ -= 1) <= 0) { crunch_t_ = 300 + int(noise01() * 900.0f); crunch_to_ = noise01(); }
                crunch_ += (crunch_to_ - crunch_) * 0.003f;
                // the wet road's hiss
                const float hiss = hiss_.run(noise()) * wet_ * g_[Road] * 2.0f * (0.4f + 0.6f * roll_);
                float tyres = r * (tread + rumble + tex + hiss);
                // the grains of rough ground (stones, stalks): dirt and gravel the most, snow squeaks higher
                const float rough = 0.25f * g_[Grass] + 0.30f * g_[Sand] + 0.45f * g_[Snow] + 1.0f * g_[Dirt];
                if (grain_left_ <= 0 && noise01() < rough * roll_ * 0.006f) {
                    grain_left_ = grain_len_ = 60 + int(noise01() * 200.0f);
                    grain_amp_ = 0.25f + 0.75f * noise01();
                    grain_.band((g_[Snow] > 0.5f ? 3000.0f : 1200.0f) + 2300.0f * noise01(), 2.5f, sr);
                }
                if (grain_left_ > 0) {
                    const float e = float(grain_left_) / float(grain_len_);
                    tyres += grain_.run(noise()) * e * e * grain_amp_ * 1.6f * (std::min)(rough, 1.0f);
                    --grain_left_;
                }
                // a bump: a thump and a click
                if (thump_env_ > 1.0e-4f) {
                    thump_ph_ += 65.0f / sr;
                    tyres += thump_env_ * 0.9f * std::sin(6.2831853f * thump_ph_);
                    thump_env_ *= thump_decay;
                }
                if (click_left_ > 0) { tyres += click_.run(noise()) * 0.6f * bump_amp_.load(std::memory_order_relaxed) * float(click_left_) / 130.0f; --click_left_; }
                // the wind: gusting a little; outside a band and a hiss, from the seat a roar
                gust_ += (noise() - gust_) * 0.00012f;
                const float w2 = wind_ * wind_ * (1.0f + 12.0f * gust_);
                const float wind_out = air_.run(noise()) * w2 * 1.3f + whoosh_.run(noise()) * w2 * 0.35f;
                roar1_ += (noise() - roar1_) * roar_a_; roar2_ += (roar1_ - roar2_) * roar_a_;
                const float wind_in = roar2_ * 9.0f * wind_ * w2 * 0.9f;
                // from the seat: the tyres through the floor, the wind as a roar
                const float tyres_in = 0.80f * cab_lo2_.run(cab_lo1_.run(tyres)) + 0.5f * cab_boom_.run(tyres);
                const float v = (tyres + wind_out) + ((tyres_in + wind_in) - (tyres + wind_out)) * cab_;
                out[i] = 0.5f * v;
                sum += double(out[i]) * double(out[i]);
            }
        }
        if (frames) rms.store(float(std::sqrt(sum / double(frames))), std::memory_order_relaxed);
        return frames;
    }

    RoadSynth() {
        const float sr = float(kRate);
        hiss_.band(3500.0f, 0.6f, sr); whoosh_.band(4200.0f, 0.7f, sr); click_.band(2000.0f, 1.2f, sr);
        cab_lo1_.low(900.0f, sr); cab_lo2_.low(900.0f, sr); cab_boom_.band(60.0f, 1.0f, sr);
        roar_a_ = 1.0f - std::exp(-2.0f * 3.14159265f * 400.0f / sr);
    }

private:
    struct Band {       // a band-pass, 0 dB at its centre (or a low-pass)
        float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        void band(float hz, float q, float sr) {
            const float w0 = 2.0f * 3.14159265f * hz / sr, al = std::sin(w0) / (2.0f * q), a0 = 1.0f + al;
            b0 = al / a0; b1 = 0.0f; b2 = -al / a0; a1 = -2.0f * std::cos(w0) / a0; a2 = (1.0f - al) / a0;
        }
        void low(float hz, float sr) {
            const float w0 = 2.0f * 3.14159265f * hz / sr, al = std::sin(w0) / (2.0f * 0.7071f), cw = std::cos(w0), a0 = 1.0f + al;
            b0 = (1.0f - cw) * 0.5f / a0; b1 = (1.0f - cw) / a0; b2 = b0; a1 = -2.0f * cw / a0; a2 = (1.0f - al) / a0;
        }
        float run(float x) {
            const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }
    };
    float noise() { rng_ = rng_ * 1664525u + 1013904223u; return float(int32_t(rng_)) * (1.0f / 2147483648.0f); }
    float noise01() { rng_ = rng_ * 1664525u + 1013904223u; return float(rng_ >> 8) * (1.0f / 16777216.0f); }

    Band tread_, air_, grain_, tex_, hiss_, whoosh_, click_, cab_lo1_, cab_lo2_, cab_boom_;
    float roll_ = 0.0f, wind_ = 0.0f, wet_ = 0.0f, cab_ = 0.0f, rum1_ = 0.0f, rum2_ = 0.0f, gust_ = 0.0f, grain_amp_ = 0.0f;
    float g_[kGrounds] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    float crunch_ = 0.5f, crunch_to_ = 0.5f; int crunch_t_ = 0;
    float roar1_ = 0.0f, roar2_ = 0.0f, roar_a_ = 0.05f;
    float thump_env_ = 0.0f, thump_ph_ = 0.0f; int click_left_ = 0;
    std::atomic<float> bump_amp_{ 0.0f };
    std::atomic<uint32_t> bump_seq_{ 0 };
    uint32_t bump_seen_ = 0;
    int grain_left_ = 0, grain_len_ = 1;
    uint32_t rng_ = 0x2F6E2B1u;
};

}  // namespace vibe
