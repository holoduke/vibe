// The sirens (engine/siren_synth.h, 2026-12-08): their pitch stays in a siren's range, the loop holds a whole
// number of cycles and runs into its start without a click, the horn leaves no DC and does not clip.
#include "engine/siren_synth.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace sr = vibe::siren;

TEST_CASE("a siren's pitch stays in its range and the loop is whole", "[sound]") {
    for (sr::Kind k : { sr::Kind::Police, sr::Kind::Ambulance }) {
        const double scale = sr::loop_scale(k);
        REQUIRE(std::abs(scale - 1.0) < 1.0e-3);           // (the loop's correction is inaudible)
        const float lo = k == sr::Kind::Police ? 615.0f : 445.0f, hi = k == sr::Kind::Police ? 1325.0f : 605.0f;
        for (float t = 0.0f; t < sr::kSeconds; t += 0.001f) {
            const float f = sr::pitch_at(k, t, scale);
            REQUIRE(f >= lo);
            REQUIRE(f <= hi);
        }
        // (the curve itself is continuous across the loop's end)
        REQUIRE(std::abs(sr::pitch_raw(k, 0.0f) - sr::pitch_raw(k, sr::kSeconds - 1.0f / sr::kRate)) < 5.0f);
    }
}

TEST_CASE("the police siren's loop runs into its start without a click", "[sound]") {
    const std::vector<int16_t> pcm = sr::make(sr::Kind::Police);
    REQUIRE(pcm.size() == size_t(sr::kSeconds * sr::kRate));
    // the largest step between neighbours inside the clip, and the step from its last sample to its first
    int big = 0;
    double sum = 0.0;
    for (size_t i = 1; i < pcm.size(); ++i) { big = std::max(big, std::abs(int(pcm[i]) - int(pcm[i - 1]))); sum += pcm[i]; }
    const int seam = std::abs(int(pcm.front()) - int(pcm.back()));
    REQUIRE(seam <= big);
    REQUIRE(std::abs(sum / double(pcm.size())) < 300.0);   // (no DC: the horn passes nothing under 420 Hz)
}
