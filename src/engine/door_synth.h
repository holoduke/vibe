#pragma once
// A DOOR'S SOUNDS (2026-12-04), made, not recorded: a latch drawn back and a hinge's short creak (0), the leaf
// coming to in its frame - a thud and the latch's click (1), a locked door's handle tried three times (2), an
// automatic door's motor and its rollers (3), a garage door's slats rattling up its guides (4).
// write_wav (glass_synth.h) writes them as 16-bit mono WAV at 44.1 kHz; vk_engine/doors.cpp writes
// assets/sounds/door_<n>.wav when one is missing and plays them where the door is.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::door_synth {

constexpr int kRate = 44100;
constexpr int kVariants = 5;

inline std::vector<int16_t> make(int variant) {
    static const float secs[kVariants] = { 0.55f, 0.50f, 0.85f, 1.25f, 3.0f };
    variant = std::clamp(variant, 0, kVariants - 1);
    const int n = int(secs[variant] * float(kRate));
    std::vector<float> s(size_t(n), 0.0f);
    uint32_t seed = 0x9E3779B9u * uint32_t(variant + 3);
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / 8388608.0f - 1.0f; };
    const float two_pi = 6.2831853f;
    // a click: a burst of noise through a ringing band (metal on metal)
    auto click = [&](float at, float hz, float amp, float ring) {
        const int i0 = int(at * float(kRate));
        float lp = 0.0f, bp = 0.0f;
        const float f = 2.0f * std::sin(3.1415927f * hz / float(kRate));
        for (int i = i0; i < n && i < i0 + int(ring * 6.0f * float(kRate)); ++i) {
            const float t = float(i - i0) / float(kRate);
            const float in = t < 0.002f ? rnd() : 0.0f;
            const float hp = in - lp - 0.25f * bp;
            bp += f * hp; lp += f * bp;
            s[size_t(i)] += amp * bp * std::exp(-t / ring) * 6.0f;
        }
    };
    // a thud: a low sine that falls, with a little noise at its start (wood into a frame)
    auto thud = [&](float at, float hz, float amp, float len) {
        const int i0 = int(at * float(kRate));
        float ph = 0.0f;
        for (int i = i0; i < n && i < i0 + int(len * 5.0f * float(kRate)); ++i) {
            const float t = float(i - i0) / float(kRate);
            ph += two_pi * hz * (1.0f + 0.8f * std::exp(-t * 60.0f)) / float(kRate);
            s[size_t(i)] += amp * (std::sin(ph) + 0.35f * rnd() * std::exp(-t * 90.0f)) * std::exp(-t / len);
        }
    };
    switch (variant) {
    case 0: {                                           // opened
        click(0.01f, 2600.0f, 0.55f, 0.012f);
        click(0.05f, 1700.0f, 0.35f, 0.016f);
        float ph = 0.0f;                                // the hinge: a thin tone that wavers
        for (int i = int(0.10f * kRate); i < n; ++i) {
            const float t = float(i) / float(kRate) - 0.10f, u = t / 0.42f;
            if (u > 1.0f) break;
            ph += two_pi * (410.0f + 140.0f * u + 30.0f * std::sin(t * 41.0f)) / float(kRate);
            const float stick = 0.5f + 0.5f * std::sin(t * 190.0f);         // (stick and slip)
            s[size_t(i)] += 0.07f * std::sin(ph) * stick * std::sin(3.1415927f * u);
        }
    } break;
    case 1:                                             // shut
        thud(0.01f, 78.0f, 0.85f, 0.055f);
        click(0.012f, 900.0f, 0.30f, 0.02f);
        click(0.07f, 2400.0f, 0.50f, 0.012f);
        break;
    case 2:                                             // locked: the handle, three times
        for (int k = 0; k < 3; ++k) {
            const float at = 0.02f + 0.24f * float(k);
            click(at, 2100.0f + 150.0f * float(k), 0.5f, 0.014f);
            click(at + 0.06f, 1500.0f, 0.4f, 0.018f);
            thud(at + 0.065f, 95.0f, 0.35f, 0.03f);
        }
        break;
    case 3: {                                           // an automatic door slides
        float ph = 0.0f, lp = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(kRate), u = t / 1.25f;
            const float env = std::min(1.0f, t / 0.08f) * std::min(1.0f, (1.25f - t) / 0.2f);
            ph += two_pi * (118.0f + 40.0f * std::sin(3.1415927f * u)) / float(kRate);
            lp += 0.06f * (rnd() - lp);
            s[size_t(i)] += env * (0.10f * std::sin(ph) + 0.05f * std::sin(2.0f * ph) + 0.9f * lp);
        }
        click(1.12f, 700.0f, 0.3f, 0.03f);
    } break;
    default: {                                          // a garage door rolls
        float lp = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(kRate);
            const float env = std::min(1.0f, t / 0.1f) * std::min(1.0f, (3.0f - t) / 0.25f);
            lp += 0.12f * (rnd() - lp);
            const float rattle = 0.5f + 0.5f * std::sin(t * two_pi * 13.0f);
            s[size_t(i)] += env * (0.55f * lp * (0.4f + 0.6f * rattle) + 0.05f * std::sin(two_pi * 62.0f * t));
        }
        for (int k = 0; k < 22; ++k) click(0.1f + 0.125f * float(k), 1100.0f + 300.0f * rnd(), 0.16f, 0.012f);
        thud(2.8f, 70.0f, 0.5f, 0.05f);
    } break;
    }
    float peak = 1e-6f;
    for (float v : s) peak = std::max(peak, std::abs(v));
    std::vector<int16_t> out(s.size());
    for (size_t i = 0; i < s.size(); ++i) out[i] = int16_t(std::lround(std::clamp(s[i] / peak, -1.0f, 1.0f) * 26000.0f));
    return out;
}

}  // namespace vibe::door_synth
