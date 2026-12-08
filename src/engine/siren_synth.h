#pragma once
// THE SIRENS, made here (no recording): sixteen seconds that loop, two kinds.
//
//   Police     an electronic siren as used on patrol cars: two slow WAILS (the pitch rises from 620 Hz
//              to 1320 Hz in 2.1 s and falls back over 2.9 s, linear in Hz as an electronic driver
//              sweeps it) and six seconds of YELP (the same sweep 3.33 times a second).
//   Ambulance  the European two-tone HI-LO: 450 Hz and 600 Hz (a fourth apart), 0.571 s each, the
//              change glided over 25 ms - 14 pairs in the loop.
//
// HOW IT SOUNDS LIKE ONE (2026-12-08; the owner: "police sirens are very pitched. can you make realistic
// ones. same for ambulances"). The first synth (2026-11-25) was a sine with a few overtones driven into
// tanh - a bright whistle with nothing of a loudspeaker. A real siren is an amplifier's SQUARE wave (the
// two-tone: a brassier wave with all its overtones) into a horn speaker, and the horn is what one hears:
//   - the wave: band-limited (no overtone over 9 kHz: no aliasing whistle when the sweep goes up);
//   - the horn: nothing under its cut-off (2nd-order high-pass at 420 Hz), a broad hump round 1.5 kHz
//     (the driver's resonance, +3 dB), the top rolled off from 3 kHz (two low-passes) - the
//     overtones of a 1.3 kHz tone are there but dull, the 600 Hz fundamental is not thin;
//   - a little cone break-up (a soft tanh clip) and the road under the bar (a reflection
//     4.4 ms late at 0.3: the hollow, outdoor colour).
// Distance, the air's loss of highs, Doppler and echo are the spatialiser's (sound_space.h kSirenShape),
// not baked in.
// THE LOOP IS EXACT: the pitch curve is scaled by under a tenth of a per cent so that the 16 s hold a
// whole number of cycles, and the filters are run over the loop twice (the second pass kept), so the end
// runs into the start with no click and no beat.
//
// write_siren_wav() writes 16-bit mono WAV at 44.1 kHz. jeep.cpp (siren_audio_tick) plays
// assets/sounds/siren_police.wav and assets/sounds/siren_ambulance.wav (tracked; written here only when
// one is missing) as looping sources of the spatialiser.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe::siren {

constexpr int   kRate = 44100;
constexpr float kSeconds = 16.0f;
enum class Kind { Police, Ambulance };

// The pitch (Hz) `t` seconds into the loop, before the loop's scale (pitch_at).
inline float pitch_raw(Kind k, float t) {
    t = std::fmod(std::fmax(t, 0.0f), kSeconds);
    if (k == Kind::Ambulance) {
        const float lo = 450.0f, hi = 600.0f, half = kSeconds / 28.0f, glide = 0.025f;
        const float u = std::fmod(t, 2.0f * half);
        // (hi first, then lo; each change glided)
        auto ramp = [&](float x) { const float a = std::clamp(x / glide, 0.0f, 1.0f); return a * a * (3.0f - 2.0f * a); };
        return lo + (hi - lo) * (u < half ? ramp(u) : 1.0f - ramp(u - half));
    }
    const float lo = 620.0f, hi = 1320.0f;
    float a;                                            // 0 at the bottom .. 1 at the top
    if (t < 10.0f) {                                    // two wails: 2.1 s up, 2.9 s down
        const float u = std::fmod(t, 5.0f);
        if (u < 2.1f) { const float x = u / 2.1f; a = x * (2.0f - x) * 0.92f + x * 0.08f; }     // (it slows towards the top)
        else          { const float x = (u - 2.1f) / 2.9f; a = 1.0f - x * x * (3.0f - 2.0f * x); }
    } else {                                            // the yelp: 20 sweeps in 6 s, a fast rise and a fall
        const float u = std::fmod(t - 10.0f, 0.3f) / 0.3f;
        a = u < 0.4f ? u / 0.4f : 1.0f - (u - 0.4f) / 0.6f;
    }
    return lo + (hi - lo) * a;
}

// The scale that makes the loop hold a whole number of cycles (cached per kind).
inline double loop_scale(Kind k) {
    double cyc = 0.0;
    const int n = int(kSeconds * float(kRate));
    for (int i = 0; i < n; ++i) cyc += double(pitch_raw(k, float(i) / float(kRate))) / double(kRate);
    return std::round(cyc) / cyc;
}
inline float pitch_at(Kind k, float t, double scale) { return float(double(pitch_raw(k, t)) * scale); }

// A biquad (RBJ), direct form I.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    double run(double x) { const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x; y2 = y1; y1 = y; return y; }
    static Biquad make(int type, double f, double q, double gain_db = 0.0) {        // 0 low-pass, 1 high-pass, 2 peak
        const double w = 6.283185307179586 * f / kRate, c = std::cos(w), s = std::sin(w), al = s / (2.0 * q), A = std::pow(10.0, gain_db / 40.0);
        double b0, b1, b2, a0, a1, a2;
        if (type == 0)      { b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; }
        else if (type == 1) { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; }
        else                { b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A; }
        Biquad q_; q_.b0 = b0 / a0; q_.b1 = b1 / a0; q_.b2 = b2 / a0; q_.a1 = a1 / a0; q_.a2 = a2 / a0; return q_;
    }
};

inline std::vector<int16_t> make(Kind k) {
    const int n = int(kSeconds * float(kRate));
    const double scale = loop_scale(k);
    std::vector<float> one(static_cast<size_t>(n));
    Biquad hp1 = Biquad::make(1, 420.0, 0.707), hp2 = Biquad::make(1, 420.0, 0.6);
    Biquad pk = Biquad::make(2, 1500.0, 0.8, 3.0), lp1 = Biquad::make(0, 3000.0, 0.707), lp2 = Biquad::make(0, 4600.0, 0.6);
    const int refl = int(0.0044 * kRate);
    std::vector<float> ring(static_cast<size_t>(refl), 0.0f);
    double phase = 0.0;
    for (int pass = 0; pass < 2; ++pass) {               // (the first pass only settles the filters for a seamless loop)
        phase = 0.0;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(kRate);
            const double f = double(pitch_at(k, t, scale));
            const double p = phase * 6.283185307179586;
            // the wave, band-limited to 9 kHz: the police's square (odd overtones 1/k, a trace of the even ones
            // - an amplifier's output is never quite symmetric), the two-tone's brass (every overtone, 1/k^1.15)
            double s = 0.0;
            for (int h = 1; double(h) * f < 9000.0 && h < 40; ++h) {
                const double fade = 1.0 - double(h) * f / 9000.0;                 // (the top overtone comes in softly as the sweep rises)
                double a;
                if (k == Kind::Police) a = (h & 1) ? 1.0 / h : 0.06 / h;
                else a = 1.0 / std::pow(double(h), 1.15);
                s += a * fade * std::sin(double(h) * p);
            }
            phase += f / double(kRate);
            if (phase >= 1.0) phase -= 1.0;
            // the horn
            double y = lp2.run(lp1.run(pk.run(hp2.run(hp1.run(s)))));
            y = std::tanh(y * 1.25) / 1.25;               // (the cone's break-up: a soft clip)
            // the road under the bar
            const size_t ri = static_cast<size_t>(i % refl);
            const float out = float(y) + 0.3f * ring[ri];
            ring[ri] = float(y);
            if (pass == 1) one[static_cast<size_t>(i)] = out;
        }
    }
    float peak = 1e-6f;
    for (float v : one) peak = std::fmax(peak, std::fabs(v));
    std::vector<int16_t> pcm(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) pcm[static_cast<size_t>(i)] = int16_t(std::lround(one[static_cast<size_t>(i)] / peak * 29000.0f));
    return pcm;
}

inline bool write_wav(const std::string& path, const std::vector<int16_t>& pcm) {
    std::FILE* f = nullptr;
#ifdef _MSC_VER
    if (fopen_s(&f, path.c_str(), "wb") != 0) f = nullptr;
#else
    f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    const uint32_t data = uint32_t(pcm.size() * 2), riff = 36 + data, fmt = 16, rate = uint32_t(kRate), bytes = rate * 2;
    const uint16_t pcm_tag = 1, chans = 1, align = 2, bits = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f); std::fwrite(&fmt, 4, 1, f);
    std::fwrite(&pcm_tag, 2, 1, f); std::fwrite(&chans, 2, 1, f); std::fwrite(&rate, 4, 1, f); std::fwrite(&bytes, 4, 1, f);
    std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&data, 4, 1, f);
    const bool ok = std::fwrite(pcm.data(), 2, pcm.size(), f) == pcm.size();
    std::fclose(f);
    return ok;
}
inline bool write_siren_wav(const std::string& path, Kind k) { return write_wav(path, make(k)); }
inline const char* siren_path(Kind k) { return k == Kind::Police ? "assets/sounds/siren_police.wav" : "assets/sounds/siren_ambulance.wav"; }

}  // namespace vibe::siren
