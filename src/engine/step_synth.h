#pragma once
// A footstep, made here: no recordings (as engine/glass_synth.h, whose pieces it uses). Three
// grounds, three of each so that no two steps in a row are the same:
//
//   hard(v)    asphalt, paving, a floor: the heel (a short dull knock at 90 - 140 Hz and a click of
//              a few milliseconds), then the sole coming down 60 - 90 ms later, softer, with a
//              little grit under it.
//   soft(v)    grass and earth: no knock to speak of - a low thump and a swish of the blades,
//              noise under 2.5 kHz that swells and dies in a tenth of a second.
//   crunch(v)  sand, snow, scree: the grains giving way - some dozens of tiny snaps packed into
//              0.12 s over a low thump.
//
// Each is 0.3 s, quiet by itself (a step is not a blow). game_loop.cpp writes them to
// assets/sounds/step_*.wav the first time the player walks and they are not there.
#include "engine/glass_synth.h"

namespace vibe::step_synth {

using glass_synth::kRate;
using glass_synth::Rng;

// Noise through a one-pole low-pass at `hz`, with a rise of `rise` s and a fall of `tau` s.
inline void swish(std::vector<float>& out, Rng& r, float t0, float rise, float tau, float amp, float hz) {
    const int i0 = std::max(0, int(t0 * float(kRate)));
    const int n = int((rise + tau * 6.0f) * float(kRate));
    const float k = 1.0f - std::exp(-6.2831853f * hz / float(kRate));
    float lp = 0.0f, lp2 = 0.0f;
    for (int i = 0; i < n && size_t(i0 + i) < out.size(); ++i) {
        const float t = float(i) / float(kRate);
        lp += (r.pm() - lp) * k; lp2 += (lp - lp2) * k;
        const float env = t < rise ? t / rise : std::exp(-(t - rise) / tau);
        out[size_t(i0 + i)] += amp * env * lp2 * 2.5f;
    }
}

inline std::vector<int16_t> hard(int v) {
    std::vector<float> f(size_t(kRate * 0.3f), 0.0f);
    Rng r{ 0x4D2A91B7u + uint32_t(v) * 0x9E3779B9u };
    // the heel
    glass_synth::ring(f, 0.0f, r.range(90.0f, 140.0f), 0.018f, 0.9f);
    glass_synth::burst(f, r, 0.0f, 0.0025f, 0.45f, 0.35f);
    glass_synth::ring(f, 0.0f, r.range(700.0f, 1100.0f), 0.004f, 0.18f, 1.0f);
    // the sole
    const float t = r.range(0.06f, 0.09f);
    glass_synth::ring(f, t, r.range(110.0f, 170.0f), 0.012f, 0.35f);
    swish(f, r, t, 0.004f, 0.018f, 0.5f, 3500.0f);            // (grit)
    return glass_synth::to_pcm(f, 0.6f);
}

inline std::vector<int16_t> soft(int v) {
    std::vector<float> f(size_t(kRate * 0.3f), 0.0f);
    Rng r{ 0x7C15E3A9u + uint32_t(v) * 0x85EBCA6Bu };
    glass_synth::ring(f, 0.0f, r.range(60.0f, 90.0f), 0.022f, 0.7f);
    swish(f, r, 0.0f, r.range(0.012f, 0.025f), r.range(0.03f, 0.05f), 1.0f, r.range(1800.0f, 2600.0f));
    swish(f, r, r.range(0.05f, 0.09f), 0.015f, 0.03f, 0.45f, 3200.0f);       // (the blades springing back)
    return glass_synth::to_pcm(f, 0.5f);
}

inline std::vector<int16_t> crunch(int v) {
    std::vector<float> f(size_t(kRate * 0.3f), 0.0f);
    Rng r{ 0x2B99F4C3u + uint32_t(v) * 0xC2B2AE35u };
    glass_synth::ring(f, 0.0f, r.range(70.0f, 100.0f), 0.020f, 0.6f);
    for (int k = 0; k < 46; ++k) {
        const float u = r.next();
        const float t = 0.12f * u * (0.4f + 0.6f * u);
        glass_synth::burst(f, r, t, r.range(0.0008f, 0.0025f), (0.5f - 2.5f * t) * r.range(0.3f, 1.0f), r.range(0.5f, 1.0f));
    }
    swish(f, r, 0.0f, 0.01f, 0.04f, 0.5f, 4500.0f);
    return glass_synth::to_pcm(f, 0.55f);
}

}  // namespace vibe::step_synth
