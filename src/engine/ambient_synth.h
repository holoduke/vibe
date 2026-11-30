#pragma once
// THE WORLD'S OWN SOUNDS (2026-11-30), made here: no recordings. What decides when each is heard
// (the weather's wind, the woods, the shore, the hour, the season, the rain) is
// vk_engine/sound_env.cpp "THE WORLD'S OWN SOUNDS"; this file is only how each sounds.
//
// Streams (read() on the audio thread, as jet_synth.h: no lock, no allocation; the game sets the
// atomics, which are followed over a fraction of a second here):
//
//   WindSynth     the air: noise under 150 - 450 Hz that swells and sinks with the gusts (two slow
//                 random walks, about every 7 s and every 1.5 s), and above a strong breeze a
//                 narrow band round 800 Hz that wavers - the wind at the ear.
//                 LEAVES: noise through a broad band at 5 kHz (3.2 kHz bare or dry: twigs, not
//                 blades) whose loudness goes with the square of its own gust and flickers - a
//                 tree is thousands of leaves, each a tick. GRASS: the same, softer, lower
//                 (2.4 kHz), slower.
//   SurfSynth     the shore: a wave every 6 - 11 s. It gathers (1.5 s, low noise opening from
//                 250 Hz to 1.2 kHz), breaks (0.4 s, the whole band) and runs out over the sand
//                 (3 - 4.5 s, a hiss that thins from 5 kHz down) - two may overlap - over the
//                 steady low roar of the breakers further along.
//   CricketSynth  a summer night's field: seven field crickets, each chirping on its own clock
//                 (three or four pulses of a 4.4 - 5.0 kHz tone, 17 ms apart, a chirp every
//                 0.45 - 0.75 s), each as loud as it is near, and one steady trill at 3.1 kHz.
//
// Clips (16-bit mono, written once to assets/sounds/bird_*.wav):
//
//   bird::make(kind)  nine calls, each built from gliding tones as the birds' are:
//     0 chiffchaff   its two notes over and over, 5 a second, each a 60 ms downslur from 4.3 - 5.2 kHz
//     1 great tit    "tea-cher": 4.6 kHz then 3.6 kHz, five times
//     2 blackbird    a slow fluted phrase, 1.7 - 2.9 kHz with a slight vibrato, ending in a thin twitter
//     3 sparrow      cheeps: 70 ms, up to 5.5 kHz and down, rough, with its octave
//     4 wood pigeon  five coos round 500 Hz: hoo HOOO hoo, hoo-hoo
//     5 cuckoo       two notes a minor third apart (670 and 540 Hz), three times
//     6 robin        a quick thin warble, 3.5 - 7.5 kHz, two seconds
//     7 blue tit     two high notes (7.5 kHz) and a trill at 5.5 kHz
//     8 tawny owl    hooo ... hu, hu-hu-hu-hooo: 800 Hz, the last trembling
#include "engine/glass_synth.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vibe {

namespace ambient_detail {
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
struct Noise {
    uint32_t s = 0x1F123BB5u;
    float pm() { s = s * 1664525u + 1013904223u; return float(int32_t(s)) * (1.0f / 2147483648.0f); }
    float u01() { s = s * 1664525u + 1013904223u; return float(s >> 8) * (1.0f / 16777216.0f); }
};
// A slow random walk 0..1: a new aim every `every` s (+-50 %), eased toward.
struct Gust {
    float v = 0.5f, to = 0.5f; int left = 0;
    float run(Noise& n, float every, float sr) {
        if (--left <= 0) { to = n.u01(); left = int(every * (0.5f + n.u01()) * sr); }
        v += (to - v) * (2.5f / (every * sr));
        return v;
    }
};
}  // namespace ambient_detail

struct WindSynth {
    static constexpr int kRate = 44100;
    std::atomic<float> wind{ 0.0f };        // the air's speed 0..1 (20 m/s and more)
    std::atomic<float> leaves{ 0.0f };      // how much foliage moves near the ear 0..1
    std::atomic<float> grass{ 0.0f };       // ... grass
    std::atomic<float> dry{ 0.0f };         // 0 green leaves .. 1 bare twigs, dry leaves
    std::atomic<float> rms{ 0.0f };

    size_t read(float* out, size_t frames) {
        using namespace ambient_detail;
        constexpr float sr = float(kRate), kPi = 3.14159265f;
        const float wt = wind.load(std::memory_order_relaxed), lt = leaves.load(std::memory_order_relaxed), gt = grass.load(std::memory_order_relaxed), dt_ = dry.load(std::memory_order_relaxed);
        const float k = 1.0f - std::exp(-1.0f / (0.4f * sr));
        double sum = 0.0;
        size_t i = 0;
        while (i < frames) {
            const float g_slow = slow_.v, g_fast = fast_.v, gl = leaf_g_.v, gg = grass_g_.v;
            const float body_a = 1.0f - std::exp(-2.0f * kPi * (150.0f + 300.0f * g_slow * (0.4f + 0.6f * wind_)) / sr);
            whistle_.band(650.0f + 380.0f * g_fast, 4.0f, sr);
            leaf_.band(5000.0f - 1800.0f * dry_, 0.55f, sr);
            blade_.band(2400.0f, 0.7f, sr);
            const float body_amp = wind_ * std::sqrt(wind_) * (0.35f + 0.65f * g_slow) * (0.75f + 0.5f * g_fast);
            const float whistle_amp = wind_ * wind_ * wind_ * 0.5f * g_fast * g_fast;
            const float leaf_amp = leaves_ * (0.12f + 0.88f * gl * gl) * (1.0f - 0.35f * dry_);
            const float grass_amp = grass_ * (0.15f + 0.85f * gg * gg);
            const size_t end = (std::min)(frames, i + 32);
            for (; i < end; ++i) {
                wind_ += (wt - wind_) * k; leaves_ += (lt - leaves_) * k; grass_ += (gt - grass_) * k; dry_ += (dt_ - dry_) * k;
                slow_.run(n_, 7.0f, sr); fast_.run(n_, 1.5f, sr); leaf_g_.run(n_, 2.6f, sr); grass_g_.run(n_, 4.0f, sr);
                const float w = n_.pm();
                b1_ += (w - b1_) * body_a; b2_ += (b1_ - b2_) * body_a;
                flick_ += (n_.u01() - flick_) * 0.004f;                    // (the leaves' flicker, some 30 a second)
                float v = b2_ * 5.0f * body_amp + whistle_.run(w) * whistle_amp;
                v += leaf_.run(n_.pm()) * leaf_amp * (0.55f + 0.9f * flick_) * 0.7f;
                v += blade_.run(n_.pm()) * grass_amp * 0.45f;
                out[i] = 0.5f * v;
                sum += double(out[i]) * double(out[i]);
            }
        }
        if (frames) rms.store(float(std::sqrt(sum / double(frames))), std::memory_order_relaxed);
        return frames;
    }

private:
    ambient_detail::Noise n_;
    ambient_detail::Gust slow_, fast_, leaf_g_, grass_g_;
    ambient_detail::Band whistle_, leaf_, blade_;
    float wind_ = 0.0f, leaves_ = 0.0f, grass_ = 0.0f, dry_ = 0.0f, b1_ = 0.0f, b2_ = 0.0f, flick_ = 0.5f;
};

struct SurfSynth {
    static constexpr int kRate = 44100;
    std::atomic<float> sea{ 0.5f };         // how high the sea runs 0..1 (by its wind)
    std::atomic<float> rms{ 0.0f };

    size_t read(float* out, size_t frames) {
        using namespace ambient_detail;
        constexpr float sr = float(kRate), kPi = 3.14159265f;
        const float s = sea.load(std::memory_order_relaxed);
        const float roar_a = 1.0f - std::exp(-2.0f * kPi * 320.0f / sr);
        double sum = 0.0;
        size_t i = 0;
        while (i < frames) {
            // (a wave's filters follow its age every 32 samples)
            for (Wave& w : wave_) {
                if (!w.on) continue;
                const float t = float(w.age) / sr;
                float low_hz, low_amp, hiss_hz, hiss_amp;
                if (t < w.gather) {                 // it gathers
                    const float u = t / w.gather;
                    low_hz = 250.0f + 950.0f * u * u; low_amp = 0.25f * u * u; hiss_hz = 2500.0f; hiss_amp = 0.05f * u * u;
                } else if (t < w.gather + 0.4f) {   // it breaks
                    const float u = (t - w.gather) / 0.4f;
                    low_hz = 1200.0f + 600.0f * u; low_amp = 0.25f + 0.75f * std::sin(u * 1.5708f); hiss_hz = 2500.0f + 2500.0f * u; hiss_amp = 0.05f + 0.75f * u;
                } else {                            // it runs out over the sand
                    const float u = (t - w.gather - 0.4f) / w.wash;
                    if (u >= 1.0f) { w.on = false; continue; }
                    const float e = (1.0f - u) * (1.0f - u);
                    low_hz = 1800.0f - 1200.0f * u; low_amp = e * e; hiss_hz = 5000.0f - 2600.0f * u; hiss_amp = 0.8f * e * (0.8f + 0.2f * std::sin(u * 40.0f));
                }
                w.low_a = 1.0f - std::exp(-2.0f * kPi * low_hz / sr); w.low_amp = low_amp * w.size;
                w.hiss.band(hiss_hz, 0.6f, sr); w.hiss_amp = hiss_amp * w.size;
            }
            const size_t end = (std::min)(frames, i + 32);
            for (; i < end; ++i) {
                if (--next_ <= 0) {
                    next_ = int((6.0f + 5.0f * n_.u01() - 2.0f * s) * sr);
                    for (Wave& w : wave_) if (!w.on) {
                        w.on = true; w.age = 0; w.gather = 1.2f + 0.8f * n_.u01(); w.wash = 3.0f + 1.5f * n_.u01();
                        w.size = (0.45f + 0.55f * n_.u01()) * (0.5f + 0.5f * s); w.l1 = w.l2 = 0.0f;
                        break;
                    }
                }
                const float x = n_.pm();
                r1_ += (x - r1_) * roar_a; r2_ += (r1_ - r2_) * roar_a;
                float v = r2_ * 2.2f * (0.25f + 0.35f * s);                 // (the breakers further along)
                for (Wave& w : wave_) {
                    if (!w.on) continue;
                    ++w.age;
                    w.l1 += (x - w.l1) * w.low_a; w.l2 += (w.l1 - w.l2) * w.low_a;
                    v += w.l2 * 2.6f * w.low_amp + w.hiss.run(n_.pm()) * w.hiss_amp * 0.8f;
                }
                out[i] = 0.5f * v;
                sum += double(out[i]) * double(out[i]);
            }
        }
        if (frames) rms.store(float(std::sqrt(sum / double(frames))), std::memory_order_relaxed);
        return frames;
    }

private:
    struct Wave { bool on = false; int age = 0; float gather = 1.5f, wash = 3.5f, size = 1.0f, l1 = 0, l2 = 0, low_a = 0, low_amp = 0, hiss_amp = 0; ambient_detail::Band hiss; };
    Wave wave_[3];
    ambient_detail::Noise n_;
    int next_ = 22050;
    float r1_ = 0.0f, r2_ = 0.0f;
};

struct CricketSynth {
    static constexpr int kRate = 44100;
    std::atomic<float> rms{ 0.0f };

    CricketSynth() {
        ambient_detail::Noise n; n.s = 0x6A09E667u;
        for (int k = 0; k < kVoices; ++k) {
            Voice& v = voice_[k];
            v.hz = 4400.0f + 600.0f * n.u01();
            v.every = 0.45f + 0.30f * n.u01();
            v.pulses = 3 + (k % 3 == 0 ? 1 : 0);
            const float close_by = n.u01();
            v.amp = 0.06f + 0.94f * close_by * close_by * close_by;                    // (most are far, one or two near)
            v.wait = int(n.u01() * v.every * float(kRate));
        }
        voice_[0].amp = 1.0f;
    }

    size_t read(float* out, size_t frames) {
        constexpr float sr = float(kRate), kTwoPi = 6.2831853f;
        const int pulse_len = int(0.011f * sr), pulse_gap = int(0.017f * sr);
        double sum = 0.0;
        for (size_t i = 0; i < frames; ++i) {
            float v = 0.0f;
            for (Voice& c : voice_) {
                if (c.left == 0 && c.pulse >= c.pulses) {
                    if (--c.wait <= 0) {
                        c.pulse = 0; c.left = pulse_len; c.t = 0;
                        // (now and then one falls silent for a few seconds, as they do)
                        c.wait = int(c.every * (0.92f + 0.16f * n_.u01()) * sr) + (n_.u01() < 0.04f ? int((2.0f + 5.0f * n_.u01()) * sr) : 0);
                    }
                    continue;
                }
                if (c.left > 0) {
                    const float u = float(pulse_len - c.left) / float(pulse_len);
                    c.ph += c.hz / sr; if (c.ph >= 1.0f) c.ph -= 1.0f;
                    v += std::sin(kTwoPi * c.ph) * std::sin(3.14159265f * u) * c.amp * (0.7f + 0.3f * float(c.pulse + 1) / float(c.pulses));
                    --c.left;
                }
                if (++c.t >= pulse_gap && c.left == 0) { c.t = 0; if (++c.pulse < c.pulses) c.left = pulse_len; }
            }
            // the steady trill of another kind: 3.1 kHz in pulses 45 a second
            trill_ph_ += 3100.0f / sr; if (trill_ph_ >= 1.0f) trill_ph_ -= 1.0f;
            trill_am_ += 45.0f / sr; if (trill_am_ >= 1.0f) trill_am_ -= 1.0f;
            v += std::sin(kTwoPi * trill_ph_) * (std::max)(0.0f, std::sin(kTwoPi * trill_am_)) * 0.05f;
            out[i] = 0.3f * v;
            sum += double(out[i]) * double(out[i]);
        }
        if (frames) rms.store(float(std::sqrt(sum / double(frames))), std::memory_order_relaxed);
        return frames;
    }

private:
    static constexpr int kVoices = 7;
    struct Voice { float hz = 4700.0f, every = 0.6f, amp = 1.0f, ph = 0.0f; int pulses = 3, pulse = 99, left = 0, t = 0, wait = 0; };
    Voice voice_[kVoices];
    ambient_detail::Noise n_;
    float trill_ph_ = 0.0f, trill_am_ = 0.0f;
};

namespace bird {

using glass_synth::kRate;
using glass_synth::Rng;
constexpr int kKinds = 9;

// A tone from `t0` for `dur` s that glides from f0 to f1 (by `bend`: 1 straight, > 1 late), with a
// soft start and end, a vibrato, a second harmonic and a roughness (amplitude shaken at `rough_hz`).
inline void tone(std::vector<float>& out, float t0, float dur, float f0, float f1, float amp, float h2 = 0.0f, float vib_hz = 0.0f, float vib = 0.0f, float rough_hz = 0.0f, float rough = 0.0f, float bend = 1.0f, float edge = 0.18f) {
    const int i0 = std::max(0, int(t0 * float(kRate))), n = int(dur * float(kRate));
    double ph = 0.0;
    for (int i = 0; i < n && size_t(i0 + i) < out.size(); ++i) {
        const float u = float(i) / float(n), t = float(i) / float(kRate);
        const float f = (f0 + (f1 - f0) * std::pow(u, bend)) * (1.0f + vib * std::sin(6.2831853f * vib_hz * t));
        ph += double(f) / double(kRate);
        const float env = std::min(1.0f, std::min(u, 1.0f - u) / edge);
        const float e = env * env * (3.0f - 2.0f * env) * (1.0f + rough * std::sin(6.2831853f * rough_hz * t));
        out[size_t(i0 + i)] += amp * e * (std::sin(6.2831853f * float(ph - std::floor(ph))) + h2 * std::sin(12.5663706f * float(ph - std::floor(ph))));
    }
}

inline std::vector<int16_t> make(int kind) {
    Rng r{ 0xB5297A4Du + uint32_t(kind) * 0x68E31DA4u };
    std::vector<float> f;
    switch (kind) {
    case 0: {       // chiffchaff
        f.assign(size_t(kRate * 2.6f), 0.0f);
        const float note[3] = { 5200.0f, 4300.0f, 4750.0f };
        int k = 0;
        for (float t = 0.02f; t < 2.4f; t += r.range(0.185f, 0.215f)) {
            k = (k + 1 + int(r.next() * 1.3f)) % 3;
            tone(f, t, 0.065f, note[k] * 1.12f, note[k] * 0.86f, r.range(0.7f, 1.0f), 0.08f, 0, 0, 0, 0, 0.7f, 0.25f);
        }
    } break;
    case 1: {       // great tit
        f.assign(size_t(kRate * 1.9f), 0.0f);
        for (int k = 0; k < 5; ++k) {
            const float t = 0.02f + 0.36f * float(k);
            tone(f, t, 0.10f, 4650.0f, 4550.0f, 1.0f, 0.12f);
            tone(f, t + 0.15f, 0.13f, 3650.0f, 3550.0f, 0.85f, 0.12f);
        }
    } break;
    case 2: {       // blackbird
        f.assign(size_t(kRate * 2.7f), 0.0f);
        float t = 0.03f;
        for (int k = 0; k < 6; ++k) {
            const float d = r.range(0.16f, 0.36f), f0 = r.range(1750.0f, 2850.0f);
            tone(f, t, d, f0, f0 * r.range(0.82f, 1.22f), r.range(0.7f, 1.0f), 0.18f, 24.0f, 0.012f, 0, 0, r.range(0.6f, 1.8f), 0.14f);
            t += d + r.range(0.03f, 0.09f);
        }
        for (int k = 0; k < 4; ++k) { tone(f, t, 0.045f, r.range(5200.0f, 7400.0f), r.range(4600.0f, 7000.0f), 0.22f, 0.1f); t += 0.07f; }
    } break;
    case 3: {       // sparrow
        f.assign(size_t(kRate * 1.8f), 0.0f);
        float t = 0.03f;
        for (int k = 0; k < 5; ++k) {
            const float top = r.range(5000.0f, 5800.0f), a = r.range(0.6f, 1.0f);
            tone(f, t, 0.022f, 3300.0f, top, a, 0.4f, 0, 0, 190.0f, 0.35f, 1.0f, 0.3f);
            tone(f, t + 0.018f, 0.055f, top, 3000.0f, a, 0.4f, 0, 0, 190.0f, 0.35f, 0.8f, 0.2f);
            t += r.range(0.24f, 0.42f);
        }
    } break;
    case 4: {       // wood pigeon
        f.assign(size_t(kRate * 3.3f), 0.0f);
        const float at[5] = { 0.05f, 0.55f, 1.25f, 2.05f, 2.45f }, dur[5] = { 0.36f, 0.56f, 0.46f, 0.28f, 0.34f }, amp[5] = { 0.7f, 1.0f, 0.8f, 0.6f, 0.75f };
        for (int k = 0; k < 5; ++k) {
            tone(f, at[k], dur[k] * 0.5f, 470.0f, 525.0f, amp[k], 0.10f, 0, 0, 0, 0, 0.7f, 0.5f);
            tone(f, at[k] + dur[k] * 0.42f, dur[k] * 0.58f, 525.0f, 455.0f, amp[k], 0.10f, 0, 0, 0, 0, 1.3f, 0.4f);
        }
    } break;
    case 5: {       // cuckoo
        f.assign(size_t(kRate * 3.4f), 0.0f);
        for (int k = 0; k < 3; ++k) {
            const float t = 0.05f + 1.12f * float(k);
            tone(f, t, 0.19f, 675.0f, 665.0f, 1.0f, 0.08f, 0, 0, 0, 0, 1.0f, 0.22f);
            tone(f, t + 0.30f, 0.30f, 545.0f, 530.0f, 0.9f, 0.08f, 0, 0, 0, 0, 1.0f, 0.2f);
        }
    } break;
    case 6: {       // robin
        f.assign(size_t(kRate * 2.3f), 0.0f);
        float t = 0.03f;
        for (int k = 0; k < 17 && t < 2.1f; ++k) {
            const float d = r.range(0.04f, 0.11f), f0 = r.range(3500.0f, 7500.0f);
            tone(f, t, d, f0, f0 + 0.6f * (r.range(3500.0f, 7500.0f) - f0), r.range(0.35f, 1.0f), 0.06f, 0, 0, 0, 0, r.range(0.5f, 2.0f), 0.25f);
            t += d + (r.next() < 0.2f ? r.range(0.10f, 0.22f) : r.range(0.01f, 0.05f));
        }
    } break;
    case 7: {       // blue tit
        f.assign(size_t(kRate * 1.2f), 0.0f);
        tone(f, 0.03f, 0.09f, 7600.0f, 7400.0f, 0.9f, 0.05f);
        tone(f, 0.19f, 0.09f, 7600.0f, 7400.0f, 1.0f, 0.05f);
        for (int k = 0; k < 9; ++k) tone(f, 0.36f + 0.062f * float(k), 0.042f, 5700.0f, 5300.0f, 0.85f - 0.03f * float(k), 0.08f, 0, 0, 0, 0, 1.0f, 0.3f);
    } break;
    default: {      // tawny owl
        f.assign(size_t(kRate * 4.6f), 0.0f);
        tone(f, 0.05f, 0.95f, 790.0f, 830.0f, 1.0f, 0.06f, 0, 0, 0, 0, 0.4f, 0.25f);
        tone(f, 2.55f, 0.16f, 800.0f, 790.0f, 0.55f, 0.06f, 0, 0, 0, 0, 1.0f, 0.4f);
        tone(f, 3.00f, 1.45f, 820.0f, 770.0f, 0.95f, 0.06f, 0, 0, 10.5f, 0.55f, 1.0f, 0.12f);
    } break;
    }
    return glass_synth::to_pcm(f, kind == 8 || kind == 4 || kind == 5 ? 0.7f : 0.6f);
}

}  // namespace bird

}  // namespace vibe
