#pragma once
// Somebody frightened, made here: no recording. A voice as a source and a filter - a glottal tone
// (its harmonics, each as loud as the voice's spectral tilt and the vowel's formants make it at its
// frequency: additive, so the formants stay put while the pitch moves) with a little breath noise,
// a pitch that rises and falls with a quick tremble and some roughness, under an envelope.
//   variant 0  a scream: high, "ah", 1.4 s, the pitch up from 560 to 950 Hz and down
//   variant 1  a shorter, higher scream: "ee", 0.9 s
//   variant 2  a man's shout: "hey!", 0.55 s, 210 - 320 Hz
// write_wav (glass_synth.h) writes them as 16-bit mono WAV at 44.1 kHz; npc_world.cpp (THE CROWD:
// screams) writes assets/sounds/scream_<n>.wav the first time and plays them where somebody starts to run.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::scream_synth {

constexpr int kRate = 44100;

struct Formant { float f, bw, gain; };
// How much the vocal tract lets through at `hz` (a sum of resonances).
inline float tract(float hz, const Formant* fm, int n) {
    float g = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float r = hz / fm[i].f;
        const float q = fm[i].bw * hz / (fm[i].f * fm[i].f);
        g += fm[i].gain / std::sqrt((1.0f - r * r) * (1.0f - r * r) + q * q);
    }
    return g;
}

inline std::vector<int16_t> make(int variant) {
    struct Spec { float seconds, f_lo, f_hi, rise, rough; Formant fm[4]; };
    static const Spec kSpec[3] = {
        { 1.40f, 560.0f, 950.0f, 0.35f, 0.18f, { { 950.0f, 140.0f, 1.0f }, { 1450.0f, 160.0f, 0.7f }, { 2900.0f, 260.0f, 0.35f }, { 3700.0f, 300.0f, 0.2f } } },
        { 0.90f, 700.0f, 1150.0f, 0.20f, 0.22f, { { 420.0f, 90.0f, 0.8f }, { 2500.0f, 200.0f, 0.9f }, { 3200.0f, 260.0f, 0.5f }, { 4000.0f, 320.0f, 0.2f } } },
        { 0.55f, 210.0f, 320.0f, 0.12f, 0.30f, { { 620.0f, 110.0f, 1.0f }, { 1850.0f, 150.0f, 0.75f }, { 2600.0f, 220.0f, 0.4f }, { 3400.0f, 300.0f, 0.2f } } },
    };
    const Spec& s = kSpec[std::clamp(variant, 0, 2)];
    const int n = int(s.seconds * float(kRate));
    std::vector<float> out(size_t(n), 0.0f);
    uint32_t rng = 0x9e3779b9u * uint32_t(variant + 1);
    auto noise = [&]() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) * (2.0f / 16777216.0f) - 1.0f; };
    constexpr int kH = 48;
    float phase = 0.0f, jitter = 0.0f, lp = 0.0f, hp = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float t = float(i) / float(kRate), u = t / s.seconds;
        // the pitch: up over `rise` of the time, held with a tremble, down at the end
        const float k = u < s.rise ? std::sin(1.5707963f * u / s.rise) : 1.0f - 0.35f * std::pow(std::max(0.0f, (u - 0.6f) / 0.4f), 1.5f);
        if (i % 64 == 0) jitter += (noise() * 0.5f - jitter) * 0.2f;
        const float f0 = (s.f_lo + (s.f_hi - s.f_lo) * k) * (1.0f + 0.025f * std::sin(6.2831853f * 6.5f * t) + 0.02f * jitter);
        phase += f0 / float(kRate);
        if (phase > 1.0f) phase -= 1.0f;
        float v = 0.0f;
        for (int h = 1; h <= kH; ++h) {
            const float fh = f0 * float(h);
            if (fh > 7000.0f) break;
            // (the glottis: -12 dB an octave; the tract on top)
            v += std::sin(6.2831853f * phase * float(h)) * tract(fh, s.fm, 4) / float(h);
        }
        // roughness: the amplitude flutters a little, and now and then a subharmonic (a strained voice)
        v *= 1.0f + s.rough * std::sin(6.2831853f * f0 * 0.5f * t) * (0.5f + 0.5f * noise());
        // breath: noise, high-passed
        const float wn = noise();
        lp += (wn - lp) * 0.25f; hp = wn - lp;
        v += hp * 0.9f * (0.3f + 0.7f * k);
        // the envelope
        const float a = std::min(1.0f, t / 0.05f), r = std::min(1.0f, (s.seconds - t) / 0.25f);
        out[size_t(i)] = v * a * std::max(r, 0.0f);
    }
    float peak = 1e-6f;
    for (float x : out) peak = std::max(peak, std::abs(x));
    std::vector<int16_t> pcm(out.size());
    for (size_t i = 0; i < out.size(); ++i) pcm[i] = int16_t(std::lround(std::clamp(out[i] / peak * 0.85f, -1.0f, 1.0f) * 32767.0f));
    return pcm;
}

}  // namespace vibe::scream_synth
