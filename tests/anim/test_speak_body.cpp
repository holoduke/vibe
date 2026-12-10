// The body of somebody who speaks (anim/speak_body.h): small nods with the stress, a slight tilt for the line, one calm
// move a line - the low talking hand, or a shift of the weight when the hand was used a moment ago.
#include "anim/speak_body.h"

#include <catch2/catch_test_macros.hpp>
#include <cmath>

using namespace vibe::anim;

TEST_CASE("speak body: still when nobody speaks", "[speakbody]") {
    speak::State s;
    for (int i = 0; i < 600; ++i) {
        const speak::Out o = speak::update(s, 1.0f / 60.0f, false, 0.8f);
        CHECK(o.nod == 0.0f); CHECK(o.tilt == 0.0f); CHECK(o.move == speak::kNone); CHECK(o.seq == 0u);
    }
}

TEST_CASE("speak body: a nod with each stressed syllable, small, down quickly and back slowly", "[speakbody]") {
    speak::State s;
    float most = 0.0f, most_tilt = 0.0f, at_peak_end = 0.0f, later = 0.0f;
    for (int i = 0; i < 180; ++i) {
        const float t = float(i) / 60.0f;
        const float e = (t > 0.5f && t < 0.75f) ? 1.0f : 0.0f;      // one stressed syllable; the line is voiced (energy seen)
        const speak::Out o = speak::update(s, 1.0f / 60.0f, true, e);
        most = std::max(most, o.nod); most_tilt = std::max(most_tilt, std::abs(o.tilt));
        if (i == 45) at_peak_end = o.nod;
        if (i == 75) later = o.nod;
    }
    CHECK(most > 0.6f * speak::kNod); CHECK(most <= speak::kNod);      // (most of it within the syllable; never over 4.3 degrees)
    CHECK(at_peak_end > 0.9f * most);
    CHECK(later < 0.2f * most);                                        // (back up half a second on)
    CHECK(most_tilt > 0.3f * speak::kTilt); CHECK(most_tilt <= speak::kTilt);
    for (int i = 0; i < 300; ++i) speak::update(s, 1.0f / 60.0f, false, 0.0f);
    const speak::Out o = speak::update(s, 1.0f / 60.0f, false, 0.0f);
    CHECK(o.nod == 0.0f); CHECK(o.tilt == 0.0f);                       // (level again when he has said it)
}

TEST_CASE("speak body: an unvoiced line nods slowly by itself", "[speakbody]") {
    speak::State s;
    float most = 0.0f; int nods = 0; bool up = true;
    for (int i = 0; i < 60 * 6; ++i) {
        const speak::Out o = speak::update(s, 1.0f / 60.0f, true, 0.0f);
        most = std::max(most, o.nod);
        if (up && o.nod > 0.3f * speak::kNod) { ++nods; up = false; }
        if (o.nod < 0.1f * speak::kNod) up = true;
    }
    CHECK(most > 0.3f * speak::kNod); CHECK(most < 0.7f * speak::kNod);
    CHECK(nods >= 2); CHECK(nods <= 4);
}

TEST_CASE("speak body: one move a line - the hand, then within the gap a shift of the weight, never two hands close", "[speakbody]") {
    speak::State s;
    auto line = [&](float seconds) { speak::Out o; for (int i = 0; i < int(seconds * 60.0f); ++i) o = speak::update(s, 1.0f / 60.0f, true, 0.4f); return o; };
    auto pause = [&](float seconds) { for (int i = 0; i < int(seconds * 60.0f); ++i) speak::update(s, 1.0f / 60.0f, false, 0.0f); };
    speak::Out o = speak::update(s, 1.0f / 60.0f, true, 0.4f);
    CHECK(o.seq == 0u);                                  // (not on the line's first frame)
    o = line(2.0f);
    CHECK(o.move == speak::kHand); CHECK(o.seq == 1u);   // (and only one in the line)
    pause(1.0f);
    o = line(1.5f);
    CHECK(o.move == speak::kShift); CHECK(o.seq == 2u);  // (3 s after the hand: the weight)
    pause(0.5f);
    o = line(1.0f);
    CHECK(o.seq == 2u);                                  // (both used a moment ago: nothing)
    pause(3.0f);
    o = line(1.0f);
    CHECK(o.move == speak::kHand); CHECK(o.seq == 3u);   // (over six seconds since the first hand)
}
