#pragma once
// A car striking something, made here: no recordings (as engine/glass_synth.h, whose pieces it uses).
//
//   crash(variant)  0.9 s, three of them: the blow (a dull thump at 55 - 95 Hz and a burst of low
//                   noise), the sheet metal giving way (some dozens of short snaps in the first
//                   quarter second, each ringing a panel on two or three partials between 250 Hz
//                   and 2.6 kHz that die in tens of milliseconds - metal that is crumpled does
//                   not ring on), and what rattles loose after it.
//   knock(variant)  0.3 s, two of them: a bump that dents nothing much - the thump and one panel.
//   scrape()        0.6 s under a Hann window: metal dragged along something - a chatter of small
//                   snaps on a few panel partials. Played again every 0.3 s while it lasts, the
//                   windows add up to an even sound (as the rain bed's).
//
// car_damage.cpp writes them to assets/sounds/car_*.wav the first time a car is struck and they
// are not there, and plays them at the place struck (WorldSound::play_at).
#include "engine/glass_synth.h"

namespace vibe::crash_synth {

using glass_synth::kRate;
using glass_synth::Rng;

// Low noise from `t0` dying with `tau`: white noise through a one-pole low-pass at `hz`.
inline void thud(std::vector<float>& out, Rng& r, float t0, float tau, float amp, float hz) {
    const int i0 = std::max(0, int(t0 * float(kRate)));
    const int n = int(tau * 7.0f * float(kRate));
    const float k = 1.0f - std::exp(-6.2831853f * hz / float(kRate));
    float lp = 0.0f, lp2 = 0.0f;
    for (int i = 0; i < n && size_t(i0 + i) < out.size(); ++i) {
        const float t = float(i) / float(kRate);
        lp += (r.pm() - lp) * k; lp2 += (lp - lp2) * k;
        out[size_t(i0 + i)] += amp * std::min(1.0f, float(i) / 20.0f) * std::exp(-t / tau) * lp2 * 3.0f;
    }
}

// A panel struck at `t`: a snap and two or three partials that die quickly.
inline void panel(std::vector<float>& out, Rng& r, float t, float amp, float lo_hz, float hi_hz) {
    glass_synth::burst(out, r, t, r.range(0.0015f, 0.005f), amp, r.range(0.2f, 0.7f));
    const float f0 = r.range(lo_hz, hi_hz);
    glass_synth::ring(out, t, f0, r.range(0.010f, 0.040f), amp * 0.55f, r.range(0.0f, 6.28f));
    glass_synth::ring(out, t, f0 * r.range(1.4f, 1.75f), r.range(0.008f, 0.028f), amp * 0.38f, r.range(0.0f, 6.28f));
    if (r.next() < 0.5f) glass_synth::ring(out, t, f0 * r.range(2.2f, 2.9f), r.range(0.006f, 0.018f), amp * 0.22f, r.range(0.0f, 6.28f));
}

inline std::vector<int16_t> crash(int variant) {
    std::vector<float> f(size_t(kRate * 0.9f), 0.0f);
    Rng r{ 0x7A3C91D5u + uint32_t(variant) * 0x9E3779B9u };
    // the blow
    glass_synth::ring(f, 0.0f, r.range(55.0f, 95.0f), 0.055f, 1.0f);
    glass_synth::ring(f, 0.0f, r.range(120.0f, 170.0f), 0.030f, 0.6f, 1.0f);
    thud(f, r, 0.0f, 0.045f, 1.1f, 320.0f);
    glass_synth::burst(f, r, 0.0f, 0.004f, 0.7f, 0.3f);
    // the metal giving way: dense at first, thinning
    const int snaps = 34 + variant * 9;
    for (int k = 0; k < snaps; ++k) {
        const float u = r.next();
        const float t = 0.002f + 0.26f * u * u;
        panel(f, r, t, (0.55f - 1.5f * t) * r.range(0.3f, 1.0f), 250.0f, 2600.0f);
    }
    thud(f, r, 0.01f, 0.11f, 0.45f, 900.0f);                 // (the crunch's body under the snaps)
    // what rattles after it
    const int rattles = 4 + variant * 2;
    for (int k = 0; k < rattles; ++k) {
        const float t = r.range(0.30f, 0.72f);
        panel(f, r, t, 0.10f * r.range(0.4f, 1.0f) * (1.0f - t), 600.0f, 3200.0f);
    }
    return glass_synth::to_pcm(f, 0.95f);
}

inline std::vector<int16_t> knock(int variant) {
    std::vector<float> f(size_t(kRate * 0.3f), 0.0f);
    Rng r{ 0x19D4F2A7u + uint32_t(variant) * 0x85EBCA6Bu };
    glass_synth::ring(f, 0.0f, r.range(70.0f, 110.0f), 0.040f, 1.0f);
    thud(f, r, 0.0f, 0.025f, 0.9f, 400.0f);
    panel(f, r, 0.001f, 0.35f, 300.0f, 900.0f);
    panel(f, r, r.range(0.01f, 0.03f), 0.16f, 500.0f, 1600.0f);
    return glass_synth::to_pcm(f, 0.9f);
}

inline std::vector<int16_t> scrape() {
    const size_t n = size_t(kRate * 0.6f);
    std::vector<float> f(n, 0.0f);
    Rng r{ 0x5C4A7E13u };
    const float hz[4] = { 640.0f, 1130.0f, 1870.0f, 2950.0f };
    for (int k = 0; k < 150; ++k) {
        const float t = r.range(0.0f, 0.57f), a = r.range(0.15f, 0.6f);
        glass_synth::burst(f, r, t, r.range(0.001f, 0.004f), a, r.range(0.5f, 1.0f));
        glass_synth::ring(f, t, hz[k & 3] * r.range(0.93f, 1.07f), r.range(0.006f, 0.02f), a * 0.5f, r.range(0.0f, 6.28f));
    }
    thud(f, r, 0.0f, 0.5f, 0.25f, 1400.0f);
    for (size_t i = 0; i < n; ++i) f[i] *= 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(n - 1));
    return glass_synth::to_pcm(f, 0.85f);
}

}  // namespace vibe::crash_synth
