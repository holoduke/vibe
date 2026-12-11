#pragma once
// THE GUNSHOT LAYERS, made here (2026-12-11, agent "gunsfx"; how they are chosen: engine/gun_sound.h).
//
// No recordings: the sound library on offer was licensed per video, not for a game, so each layer
// is built from what a shot physically is, then put through the surroundings it is heard in by
// convolution with an impulse response made for that distance:
//
//   the DRY shot       the muzzle blast as a pressure wave (a Friedlander pulse: a sharp rise, a
//                      fall through zero, a suck back), the gas's bright hiss and its body (low-passed
//                      noise), the thump (a sine falling in pitch), the bullet's own crack; for the
//                      close layer the gun's action (the bolt or slide back and home: dry clacks with
//                      metal partials) and the case flying.
//   the SURROUNDINGS   an impulse response: the ground's reflection, early reflections, a diffuse
//                      tail, single slaps (a wall, a treeline); among hills, clusters of echoes over
//                      four seconds, each later one duller and more smeared, over a low roll.
//
//   rifle_close 1..4   0.9 s   sharp, loud, the action and a short tail          (0 .. 30 m)
//   rifle_mid 1..3     1.6 s   the crack softened, body and room                  (30 .. 150 m)
//   far_open 1..2      1.2 s   a dull thump, little after it                      (150 m +, open land)
//   far_hills 1..3     4.8 s   a crack, then long rolling echoes off the slopes   (150 m +, hills / buildings)
//   pistol_close 1..3  0.7 s   a lighter, higher report, the slide
//   pistol_mid 1..2    1.4 s
//   passby 1..4        0.35 s  a bullet going past: 1-2 a supersonic crack, 3-4 a whiz
//
// All mono 16-bit WAV at 48 kHz, loudness-matched (the loudest 20 ms of each at the same RMS) with a
// soft ceiling at -0.5 dBFS. make_missing() writes the ones not there (combat.cpp, on the first shot);
// the files are in the repo, so that is normally nothing. A change of the sound: count kVersion up.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace vibe::gunfire_synth {

constexpr int kRate = 48000;
constexpr int kVersion = 1;
using Buf = std::vector<float>;

struct Rng {
    uint32_t s;
    float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s & 0xFFFFFF) / float(0x1000000); }
    float pm() { return next() * 2.0f - 1.0f; }
    float range(float a, float b) { return a + (b - a) * next(); }
};

inline size_t idx(float t) { return size_t((std::max)(t, 0.0f) * float(kRate)); }
constexpr float kTwoPi = 6.2831853f;

// ---- filters (RBJ biquads) ----
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float run(float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
inline Biquad make_bq(int kind, float hz, float q) {        // 0 low-pass, 1 high-pass, 2 band-pass (0 dB peak)
    hz = std::clamp(hz, 10.0f, 0.45f * float(kRate));
    const float w = kTwoPi * hz / float(kRate), c = std::cos(w), al = std::sin(w) / (2.0f * q);
    float b0, b1, b2;
    if (kind == 0)      { b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2; }
    else if (kind == 1) { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; }
    else                { b0 = al; b1 = 0; b2 = -al; }
    const float a0 = 1 + al;
    Biquad f; f.b0 = b0 / a0; f.b1 = b1 / a0; f.b2 = b2 / a0; f.a1 = -2 * c / a0; f.a2 = (1 - al) / a0;
    return f;
}
inline void lowpass(Buf& b, float hz, int stages = 1) { for (int s = 0; s < stages; ++s) { Biquad f = make_bq(0, hz, 0.707f); for (float& x : b) x = f.run(x); } }
inline void highpass(Buf& b, float hz, int stages = 1) { for (int s = 0; s < stages; ++s) { Biquad f = make_bq(1, hz, 0.707f); for (float& x : b) x = f.run(x); } }

// ---- pieces of a shot ----
// The blast: a Friedlander pulse p(t) = (1 - t/T) exp(-k t/T), rising in a few samples.
inline void blast(Buf& o, float t0, float T, float amp, float k = 1.3f) {
    const size_t i0 = idx(t0);
    const int n = int(T * 7.0f * float(kRate));
    for (int i = 0; i < n && i0 + size_t(i) < o.size(); ++i) {
        const float t = float(i) / float(kRate);
        const float rise = (std::min)(1.0f, float(i) / 2.0f);
        o[i0 + size_t(i)] += amp * rise * (1.0f - t / T) * std::exp(-k * t / T);
    }
}
// The bullet's crack: an N-wave (a jump up, a straight fall through zero, a jump back) of length T.
inline void nwave(Buf& o, float t0, float T, float amp) {
    const size_t i0 = idx(t0);
    const int n = (std::max)(2, int(T * float(kRate)));
    for (int i = 0; i <= n && i0 + size_t(i) < o.size(); ++i) o[i0 + size_t(i)] += amp * (1.0f - 2.0f * float(i) / float(n));
}
// Noise from t0: attack, exponential decay tau, through a band (lo..hi Hz, 0 = open), amp.
inline void noise(Buf& o, Rng& r, float t0, float attack, float tau, float amp, float lo_hz, float hi_hz, int stages = 2) {
    const size_t i0 = idx(t0);
    const int n = int((attack + tau * 7.0f) * float(kRate));
    Buf b(size_t(n), 0.0f);
    for (int i = 0; i < n; ++i) {
        const float t = float(i) / float(kRate);
        const float env = (attack > 0.0f ? (std::min)(1.0f, t / attack) : 1.0f) * std::exp(-(std::max)(t - attack, 0.0f) / tau);
        b[size_t(i)] = r.pm() * env;
    }
    if (hi_hz > 0.0f) lowpass(b, hi_hz, stages);
    if (lo_hz > 0.0f) highpass(b, lo_hz, stages);
    for (int i = 0; i < n && i0 + size_t(i) < o.size(); ++i) o[i0 + size_t(i)] += amp * b[size_t(i)];
}
// A sine falling from hz0 to hz1 as it dies (the thump).
inline void thump(Buf& o, float t0, float hz0, float hz1, float tau, float amp) {
    const size_t i0 = idx(t0);
    const int n = int(tau * 7.0f * float(kRate));
    float ph = 0.0f;
    for (int i = 0; i < n && i0 + size_t(i) < o.size(); ++i) {
        const float t = float(i) / float(kRate);
        ph += kTwoPi * (hz1 + (hz0 - hz1) * std::exp(-t / (tau * 0.5f))) / float(kRate);
        o[i0 + size_t(i)] += amp * (std::min)(1.0f, float(i) / 24.0f) * std::exp(-t / tau) * std::sin(ph);
    }
}
// A struck metal partial.
inline void ring(Buf& o, float t0, float hz, float tau, float amp, float phase = 0.0f) {
    const size_t i0 = idx(t0);
    const int n = int(tau * 7.0f * float(kRate));
    for (int i = 0; i < n && i0 + size_t(i) < o.size(); ++i) {
        const float t = float(i) / float(kRate);
        o[i0 + size_t(i)] += amp * (std::min)(1.0f, float(i) / 6.0f) * std::exp(-t / tau) * std::sin(kTwoPi * hz * t + phase);
    }
}
// A clack: a click of bright noise and a handful of partials.
inline void clack(Buf& o, Rng& r, float t0, float amp, float f_lo, float f_hi, int partials, float tau) {
    noise(o, r, t0, 0.0f, 0.0009f, amp, 1800.0f, 0.0f, 1);
    noise(o, r, t0, 0.0002f, 0.004f, amp * 0.5f, 600.0f, 5000.0f, 1);
    for (int k = 0; k < partials; ++k)
        ring(o, t0, r.range(f_lo, f_hi), tau * r.range(0.5f, 1.4f), amp * r.range(0.15f, 0.4f), r.range(0.0f, kTwoPi));
}

// ---- the surroundings: impulse responses ----
// A reflection: a short smeared impulse (smear 0 = a single sample), low-passed, of the given energy.
inline void tap(Buf& h, Rng& r, float t, float amp, float smear, float lp_hz) {
    const size_t i0 = idx(t);
    if (i0 >= h.size()) return;
    if (smear < 0.0004f) {
        Buf b(64, 0.0f); b[0] = 1.0f;
        if (lp_hz > 0.0f && lp_hz < 16000.0f) lowpass(b, lp_hz, 1);
        for (size_t i = 0; i < b.size() && i0 + i < h.size(); ++i) h[i0 + i] += amp * b[i];
        return;
    }
    const int n = int(smear * 4.0f * float(kRate));
    Buf b(size_t(n), 0.0f);
    for (int i = 0; i < n; ++i) {
        const float t2 = float(i) / float(kRate);
        b[size_t(i)] = r.pm() * (std::min)(1.0f, t2 / (smear * 0.25f)) * std::exp(-t2 / smear);
    }
    if (lp_hz > 0.0f) lowpass(b, lp_hz, 2);
    double e = 0.0; for (float x : b) e += double(x) * double(x);
    const float g = amp / float(std::sqrt((std::max)(e, 1e-12)));
    for (int i = 0; i < n && i0 + size_t(i) < h.size(); ++i) h[i0 + size_t(i)] += g * b[size_t(i)];
}
// A diffuse tail from t0: noise dying with tau (to -60 dB in 6.9 tau), low-passed.
inline void tail(Buf& h, Rng& r, float t0, float attack, float tau, float amp, float lp_hz, float hp_hz = 0.0f) {
    Buf b(h.size() > idx(t0) ? h.size() - idx(t0) : 0, 0.0f);
    for (size_t i = 0; i < b.size(); ++i) {
        const float t = float(i) / float(kRate);
        b[i] = r.pm() * (std::min)(1.0f, t / (std::max)(attack, 1e-4f)) * std::exp(-t / tau);
    }
    if (lp_hz > 0.0f) lowpass(b, lp_hz, 2);
    if (hp_hz > 0.0f) highpass(b, hp_hz, 1);
    const float k = amp * 0.05f;          // (a noise tail is many reflections: each small)
    for (size_t i = 0; i < b.size(); ++i) h[idx(t0) + i] += k * b[i];
}

// ---- convolution (radix-2 FFT) ----
inline void fft(std::vector<std::complex<double>>& a, bool inv) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 6.283185307179586 / double(len) * (inv ? 1.0 : -1.0);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const std::complex<double> u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v; a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inv) for (auto& x : a) x /= double(n);
}
inline Buf convolve(const Buf& x, const Buf& h, size_t out_len) {
    size_t n = 1;
    while (n < x.size() + h.size()) n <<= 1;
    std::vector<std::complex<double>> A(n), B(n);
    for (size_t i = 0; i < x.size(); ++i) A[i] = x[i];
    for (size_t i = 0; i < h.size(); ++i) B[i] = h[i];
    fft(A, false); fft(B, false);
    for (size_t i = 0; i < n; ++i) A[i] *= B[i];
    fft(A, true);
    Buf y((std::min)(out_len, n), 0.0f);
    for (size_t i = 0; i < y.size(); ++i) y[i] = float(A[i].real());
    return y;
}

// ---- the dry shots ----
inline Buf rifle_dry(Rng& r, bool action) {
    Buf f(idx(0.7f), 0.0f);
    const float v = r.range(0.93f, 1.07f);
    nwave(f, 0.0f, 0.00035f, 0.55f);                                   // the bullet leaving: its crack
    blast(f, 0.0003f, 0.0016f * v, 1.0f);                              // the muzzle blast
    blast(f, 0.0019f, 0.0011f, -0.35f);                                // (the gas behind it: a second, smaller kick)
    noise(f, r, 0.0003f, 0.0002f, 0.0030f, 0.75f, 1500.0f, 0.0f, 1);   // the bright hiss of the gas
    noise(f, r, 0.0005f, 0.0006f, 0.0110f, 0.45f, 400.0f, 6500.0f);    // ... its crackle
    noise(f, r, 0.0008f, 0.0015f, 0.0350f * v, 0.55f, 0.0f, 900.0f);   // the body
    thump(f, 0.0f, 150.0f * v, 52.0f, 0.032f, 0.65f);                  // the thump
    if (action) {
        const float ta = r.range(0.034f, 0.042f);                      // the bolt back ...
        clack(f, r, ta, 0.10f, 1900.0f, 6800.0f, 5, 0.012f);
        const float th = ta + r.range(0.020f, 0.026f);                 // ... and home
        clack(f, r, th, 0.14f, 1400.0f, 5200.0f, 5, 0.016f);
        ring(f, th, r.range(820.0f, 980.0f), 0.022f, 0.025f);          // (the receiver's own ring)
        const float tc = th + r.range(0.03f, 0.06f);                   // the case flying: a faint ting
        ring(f, tc, r.range(6200.0f, 7800.0f), 0.030f, 0.010f);
        ring(f, tc, r.range(9500.0f, 11500.0f), 0.018f, 0.006f);
    }
    return f;
}
inline Buf pistol_dry(Rng& r, bool action) {
    Buf f(idx(0.6f), 0.0f);
    const float v = r.range(0.94f, 1.06f);
    nwave(f, 0.0f, 0.00025f, 0.35f);
    blast(f, 0.0002f, 0.0010f * v, 1.0f, 1.5f);
    noise(f, r, 0.0002f, 0.0002f, 0.0022f, 0.7f, 2000.0f, 0.0f, 1);
    noise(f, r, 0.0004f, 0.0004f, 0.0080f, 0.40f, 600.0f, 8000.0f);
    noise(f, r, 0.0006f, 0.0010f, 0.0200f * v, 0.40f, 120.0f, 1600.0f);
    thump(f, 0.0f, 240.0f * v, 90.0f, 0.018f, 0.42f);
    if (action) {
        const float ts = r.range(0.016f, 0.021f);                      // the slide back and forward: light, quick
        clack(f, r, ts, 0.07f, 2600.0f, 8200.0f, 4, 0.008f);
        clack(f, r, ts + r.range(0.012f, 0.016f), 0.09f, 2200.0f, 7000.0f, 4, 0.010f);
        ring(f, ts + 0.05f, r.range(7000.0f, 8800.0f), 0.025f, 0.008f);
    }
    return f;
}

// ---- the surroundings for each distance ----
inline Buf ir_close(Rng& r) {
    Buf h(idx(0.75f), 0.0f);
    h[0] = 1.0f;
    tap(h, r, r.range(0.0022f, 0.0032f), 0.50f, 0.0f, 6000.0f);         // the ground
    for (int k = 0; k < 6; ++k) tap(h, r, r.range(0.008f, 0.060f), r.range(0.04f, 0.10f), r.range(0.0005f, 0.003f), 5000.0f);
    tail(h, r, 0.010f, 0.004f, 0.11f, 0.30f, 4500.0f, 120.0f);
    tap(h, r, r.range(0.09f, 0.16f), 0.10f, 0.004f, 2600.0f);           // a wall or a slope near
    tap(h, r, r.range(0.22f, 0.34f), 0.05f, 0.010f, 1800.0f);
    return h;
}
inline Buf ir_mid(Rng& r) {
    Buf h(idx(1.6f), 0.0f);
    h[0] = 1.0f;
    tap(h, r, 0.0006f, 0.75f, 0.0f, 4000.0f);                           // the ground (nearly with it at this distance)
    for (int k = 0; k < 12; ++k) tap(h, r, r.range(0.015f, 0.10f), r.range(0.08f, 0.22f), r.range(0.003f, 0.010f), 3000.0f);
    tail(h, r, 0.020f, 0.012f, 0.24f, 1.30f, 2600.0f, 90.0f);
    tap(h, r, r.range(0.18f, 0.30f), 0.22f, 0.018f, 1600.0f);
    tap(h, r, r.range(0.38f, 0.55f), 0.14f, 0.030f, 1200.0f);
    return h;
}
inline Buf ir_far_open(Rng& r) {
    Buf h(idx(1.2f), 0.0f);
    h[0] = 1.0f;
    tap(h, r, 0.0004f, -0.45f, 0.0f, 2000.0f);                          // the ground, grazing: takes from the mids
    tail(h, r, 0.010f, 0.020f, 0.14f, 0.55f, 1100.0f, 60.0f);
    tap(h, r, r.range(0.30f, 0.55f), 0.12f, 0.040f, 800.0f);            // a treeline far off
    return h;
}
inline Buf ir_hills(Rng& r) {
    Buf h(idx(4.8f), 0.0f);
    h[0] = 1.0f;
    tap(h, r, 0.0005f, 0.6f, 0.0f, 3000.0f);
    // the slopes: clusters of echoes, each later one duller, more smeared, a little quieter (some slopes are big)
    float t = r.range(0.22f, 0.40f);
    while (t < 4.0f) {
        const float big = r.next() < 0.22f ? 1.7f : 1.0f;
        const float a = 0.55f * big * std::exp(-t / 1.5f) * r.range(0.55f, 1.15f);
        const float smear = 0.018f + 0.055f * t;
        const float lp = 1700.0f / (1.0f + 0.55f * t);
        tap(h, r, t, a, smear, lp);
        tap(h, r, t + smear * r.range(0.8f, 1.6f), a * 0.45f, smear * 1.4f, lp * 0.8f);
        t += r.range(0.10f, 0.42f) * (1.0f + 0.25f * t);
    }
    // the roll under them: low, swelling and fading as the echoes come and go
    Buf roll(h.size(), 0.0f);
    const float ph1 = r.range(0.0f, kTwoPi), ph2 = r.range(0.0f, kTwoPi);
    for (size_t i = idx(0.12f); i < roll.size(); ++i) {
        const float tt = float(i) / float(kRate);
        const float swell = 0.65f + 0.35f * std::sin(kTwoPi * 0.55f * tt + ph1) * std::sin(kTwoPi * 0.23f * tt + ph2);
        roll[i] = r.pm() * (std::min)(1.0f, (tt - 0.12f) / 0.25f) * std::exp(-tt / 1.25f) * swell;
    }
    lowpass(roll, 480.0f, 2); highpass(roll, 45.0f, 1);
    for (size_t i = 0; i < h.size(); ++i) h[i] += 0.045f * roll[i];
    return h;
}

// ---- finishing: loudness match, soft ceiling, fade out ----
inline std::vector<int16_t> finish(Buf f, float target_rms = 0.20f) {
    const size_t w = idx(0.020f);
    double best = 1e-12, acc = 0.0;
    for (size_t i = 0; i < f.size(); ++i) {
        acc += double(f[i]) * double(f[i]);
        if (i >= w) acc -= double(f[i - w]) * double(f[i - w]);
        if (i + 1 >= w) best = (std::max)(best, acc / double(w));
    }
    const float g = target_rms / float(std::sqrt(best));
    const size_t fade = idx(0.04f);
    std::vector<int16_t> out(f.size());
    for (size_t i = 0; i < f.size(); ++i) {
        float x = f[i] * g;
        const float ax = std::fabs(x);
        if (ax > 0.6f) x = std::copysign(0.6f + 0.34f * std::tanh((ax - 0.6f) / 0.34f), x);      // (knee at 0.6, ceiling 0.94)
        const float edge = (std::min)(1.0f, float(f.size() - 1 - i) / float(fade));
        out[i] = int16_t(std::lround(std::clamp(x * edge, -1.0f, 1.0f) * 32767.0f));
    }
    return out;
}
inline Buf trim_dc(Buf f) { highpass(f, 25.0f, 1); return f; }

// ---- the layers ----
inline std::vector<int16_t> rifle_close(int v) {
    Rng r{ 0xC105E000u + uint32_t(v) * 0x9E3779B9u };
    Buf d = rifle_dry(r, true);
    return finish(trim_dc(convolve(d, ir_close(r), idx(0.9f))), 0.24f);
}
inline std::vector<int16_t> rifle_mid(int v) {
    Rng r{ 0x0A1D0000u + uint32_t(v) * 0x9E3779B9u };
    Buf d = rifle_dry(r, false);
    lowpass(d, 4200.0f, 2);                                             // (the crack's edge gone at this distance)
    return finish(trim_dc(convolve(d, ir_mid(r), idx(1.6f))), 0.20f);
}
inline std::vector<int16_t> far_open(int v) {
    Rng r{ 0xFA0E0000u + uint32_t(v) * 0x9E3779B9u };
    Buf d = rifle_dry(r, false);
    lowpass(d, 1300.0f, 2); highpass(d, 55.0f, 1);
    return finish(trim_dc(convolve(d, ir_far_open(r), idx(1.2f))), 0.20f);
}
inline std::vector<int16_t> far_hills(int v) {
    Rng r{ 0xFA11E000u + uint32_t(v) * 0x9E3779B9u };
    Buf d = rifle_dry(r, false);
    lowpass(d, 2600.0f, 2); highpass(d, 50.0f, 1);                      // (the crack still has an edge: it starts the roll)
    return finish(trim_dc(convolve(d, ir_hills(r), idx(4.8f))), 0.20f);
}
inline std::vector<int16_t> pistol_close(int v) {
    Rng r{ 0x9157C000u + uint32_t(v) * 0x9E3779B9u };
    Buf d = pistol_dry(r, true);
    return finish(trim_dc(convolve(d, ir_close(r), idx(0.7f))), 0.22f);
}
inline std::vector<int16_t> pistol_mid(int v) {
    Rng r{ 0x91570000u + uint32_t(v) * 0x9E3779B9u };
    Buf d = pistol_dry(r, false);
    lowpass(d, 4800.0f, 2);
    return finish(trim_dc(convolve(d, ir_mid(r), idx(1.4f))), 0.19f);
}
// A bullet going past: 0-1 a supersonic crack (a sharp N-wave, its ground reflection, the air torn
// behind it), 2-3 a whiz (the crack weak, the flutter of the air louder and longer).
inline std::vector<int16_t> passby(int v) {
    Rng r{ 0xBA55B700u + uint32_t(v) * 0x9E3779B9u };
    Buf f(idx(0.35f), 0.0f);
    const bool crack = v < 2;
    const float t0 = 0.002f;
    nwave(f, t0, crack ? r.range(0.00030f, 0.00042f) : 0.00050f, crack ? 1.0f : 0.35f);
    nwave(f, t0 + r.range(0.0012f, 0.0026f), crack ? 0.00045f : 0.0006f, crack ? 0.45f : 0.15f);     // (off the ground)
    // the whiz: band-passed noise sweeping down (the bullet's Doppler), with a flutter
    {
        const int n = int(idx(0.20f));
        const float f0 = r.range(3600.0f, 4600.0f), f1 = r.range(1300.0f, 1800.0f);
        const float tau = crack ? 0.022f : 0.045f, amp = crack ? 0.30f : 0.75f;
        const float flutter = r.range(70.0f, 120.0f);
        Biquad bp;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(kRate);
            if (i % 32 == 0) {
                const float hz = f1 + (f0 - f1) * std::exp(-t / 0.035f);
                Biquad nb = make_bq(2, hz, crack ? 2.5f : 4.5f); nb.z1 = bp.z1; nb.z2 = bp.z2; bp = nb;
            }
            const float env = (std::min)(1.0f, t / 0.0025f) * std::exp(-t / tau) * (1.0f + 0.35f * std::sin(kTwoPi * flutter * t));
            const size_t i0 = idx(t0 + 0.0006f) + size_t(i);
            if (i0 < f.size()) f[i0] += amp * env * bp.run(r.pm()) * 3.0f;
        }
    }
    // the air torn behind it, and what the surroundings send back
    noise(f, r, t0 + 0.0005f, 0.001f, 0.012f, crack ? 0.10f : 0.06f, 300.0f, 3500.0f);
    noise(f, r, t0 + r.range(0.04f, 0.07f), 0.010f, 0.050f, crack ? 0.05f : 0.025f, 200.0f, 2500.0f);
    return finish(trim_dc(f), crack ? 0.18f : 0.16f);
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

// The files, in ClipID order (audio.h GunRifleClose1 ..): the name under kDir and how each is made.
constexpr const char* kDir = "assets/sounds/weapons";
struct File { const char* name; std::vector<int16_t> (*make)(int); int v; };
inline const File* files(size_t& n) {
    static const File k[] = {
        { "rifle_close_1.wav", rifle_close, 0 }, { "rifle_close_2.wav", rifle_close, 1 }, { "rifle_close_3.wav", rifle_close, 2 }, { "rifle_close_4.wav", rifle_close, 3 },
        { "rifle_mid_1.wav", rifle_mid, 0 }, { "rifle_mid_2.wav", rifle_mid, 1 }, { "rifle_mid_3.wav", rifle_mid, 2 },
        { "far_open_1.wav", far_open, 0 }, { "far_open_2.wav", far_open, 1 },
        { "far_hills_1.wav", far_hills, 0 }, { "far_hills_2.wav", far_hills, 1 }, { "far_hills_3.wav", far_hills, 2 },
        { "pistol_close_1.wav", pistol_close, 0 }, { "pistol_close_2.wav", pistol_close, 1 }, { "pistol_close_3.wav", pistol_close, 2 },
        { "pistol_mid_1.wav", pistol_mid, 0 }, { "pistol_mid_2.wav", pistol_mid, 1 },
        { "passby_1.wav", passby, 0 }, { "passby_2.wav", passby, 1 }, { "passby_3.wav", passby, 2 }, { "passby_4.wav", passby, 3 },
    };
    n = sizeof(k) / sizeof(k[0]);
    return k;
}
// Writes the files that are not there (all of them with `force`); how many it wrote, -1 on a failure.
inline int make_missing(bool force = false) {
    std::error_code ec;
    std::filesystem::create_directories(kDir, ec);
    size_t n = 0; const File* f = files(n);
    int made = 0;
    for (size_t i = 0; i < n; ++i) {
        const std::string p = std::string(kDir) + "/" + f[i].name;
        if (!force && std::filesystem::exists(p, ec)) continue;
        if (!write_wav(p, f[i].make(f[i].v))) return -1;
        ++made;
    }
    return made;
}

}  // namespace vibe::gunfire_synth
