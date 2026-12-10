// Calm talk (engine/talk_calm.h): small, slow arm gestures, one a line at most and none close after another; a group's
// talker keeps the turn longer.
#include "engine/talk_calm.h"
#include "engine/bar_crowd.h"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

TEST_CASE("calm talk: the arm gestures are small, slow and come in over more than a second", "[talkcalm]") {
    for (int g : { talkcalm::kTalk, talkcalm::kPoint }) {
        const talkcalm::GestureStyle s = talkcalm::line_gesture(g);
        CHECK(s.amp > 0.2f); CHECK(s.amp <= 0.6f);
        CHECK(s.rate <= 0.5f);
        CHECK(s.blend >= 1.2f);
    }
}

TEST_CASE("calm talk: a gesture after the first word of a line, never again within the gap", "[talkcalm]") {
    CHECK_FALSE(talkcalm::line_gesture_due(0.0f, 100.0, -100.0));                         // (not on the line's first frame)
    CHECK(talkcalm::line_gesture_due(talkcalm::kLineGestureAt, 100.0, -100.0));
    CHECK_FALSE(talkcalm::line_gesture_due(1.0f, 100.0, 100.0 - talkcalm::kMinGap + 0.5)); // (the last one too near)
    CHECK(talkcalm::line_gesture_due(1.0f, 100.0, 100.0 - talkcalm::kMinGap));
}

TEST_CASE("calm talk: the bar's group changes its talker at most every nine seconds", "[talkcalm][barcrowd]") {
    using namespace barcrowd;
    std::vector<Member> m(3);
    for (int i = 0; i < 3; ++i) { m[size_t(i)].who = uint32_t(70 + i); m[size_t(i)].x = float(i) * 0.9f; }
    std::vector<Role> r(m.size());
    int last = -1, changes = 0;
    double since = 0.0, shortest = 1e9;
    for (double t = 0.0; t < 300.0; t += 0.1) {
        plan_groups(m.data(), int(m.size()), t, r.data(), 1e6f);
        int talker = -1;
        for (int i = 0; i < 3; ++i) if (r[size_t(i)].doing == Doing::Talk) talker = i;
        if (talker >= 0 && talker != last) {
            if (changes > 1) shortest = std::min(shortest, t - since);      // (from the second change: the first turn began before t = 0)
            ++changes; since = t; last = talker;
        }
    }
    CHECK(changes >= 5);                                   // (turns still go round)
    CHECK(shortest >= talkcalm::kTurnMin - 0.2);
}

TEST_CASE("calm talk: the hand on the counter turns up slowly, holds, and lies down again", "[talkcalm]") {
    CHECK(talkcalm::hand_env(0.0f) == 0.0f);
    CHECK(talkcalm::hand_env(talkcalm::kHandIn + 0.5f) > 0.99f);
    CHECK(talkcalm::hand_env(talkcalm::kHandIn + talkcalm::kHandHold + talkcalm::kHandOut + 0.1f) == 0.0f);
    float worst = 0.0f;                                   // (never faster than all the way in 0.7 s)
    for (float t = 0.0f; t < 6.0f; t += 0.01f) worst = std::max(worst, std::abs(talkcalm::hand_env(t + 0.01f) - talkcalm::hand_env(t)) / 0.01f);
    CHECK(worst < 1.0f / 0.7f);
}

TEST_CASE("calm talk: she listens while the player speaks - one nod when he has said it", "[talkcalm]") {
    for (float len : { 1.2f, 2.5f, 4.0f }) {
        float most = 0.0f, at = 0.0f;
        for (float t = 0.0f; t <= len + 0.5f; t += 0.01f) {
            const float n = talkcalm::listen_nod(t, len);
            CHECK(n >= 0.0f); CHECK(n <= 1.0f);
            if (n > most) { most = n; at = t; }
        }
        INFO(len);
        CHECK(most > 0.95f);
        CHECK(at > 0.5f * len);                // (not while he is still in the middle of it)
        CHECK(at < len);
        CHECK(talkcalm::listen_nod(0.1f, len) == 0.0f);
        CHECK(talkcalm::listen_nod(len + 0.2f, len) == 0.0f);
    }
}

TEST_CASE("calm talk: a live face - blinks every few seconds, short and whole; the eyes mostly on the listener", "[talkcalm]") {
    for (uint32_t seed : { 1u, 0x51u, 977u }) {
        int blinks = 0, shut = 0, dart = 0, total = 0;
        bool in = false;
        float prev = 0.0f, gap = 0.0f, longest_gap = 0.0f;
        for (double t = 0.0; t < 120.0; t += 1.0 / 120.0) {
            const float b = talkcalm::blink(t, seed);
            CHECK(b >= 0.0f); CHECK(b <= 1.0f);
            CHECK(std::abs(b - prev) < 0.25f);                 // (no pop: a lid moves, it does not jump)
            prev = b;
            if (b > 0.5f && !in) { in = true; ++blinks; longest_gap = std::max(longest_gap, gap); gap = 0.0f; }
            if (b < 0.1f) in = false;
            if (b > 0.5f) ++shut; else gap += 1.0f / 120.0f;
            const talkcalm::Dart d = talkcalm::eye_dart(t, seed);
            CHECK(std::abs(d.x) <= talkcalm::kDartMost + 1e-5f);
            CHECK(std::abs(d.y) <= talkcalm::kDartMost + 1e-5f);
            if (std::abs(d.x) + std::abs(d.y) > 0.01f) ++dart;
            ++total;
        }
        INFO(seed);
        CHECK(blinks >= 120 / 5);                // (at least one every five seconds or so)
        CHECK(blinks <= 120 / 2);
        CHECK(longest_gap < 5.6f);
        CHECK(float(shut) / float(total) < 0.05f);     // (the eyes are open nearly all the time)
        CHECK(dart > 0);
        CHECK(float(dart) / float(total) < 0.12f);     // (and on the listener nearly all the time)
    }
    CHECK(talkcalm::blink(-1.0, 1u) == 0.0f);
}

TEST_CASE("calm talk: stress lifts the brows a little, only on a well opened syllable", "[talkcalm]") {
    CHECK(talkcalm::stress_of(0.0f) == 0.0f);
    CHECK(talkcalm::stress_of(0.12f) == 0.0f);            // (ordinary syllables: nothing)
    CHECK(talkcalm::stress_of(0.25f) > 0.4f);
    CHECK(talkcalm::stress_of(0.6f) == 1.0f);
    float bi = 0.0f, bl = 0.0f, br = 0.0f, cl = 0.0f, cr = 0.0f;
    talkcalm::stress_face(1.0f, bi, bl, br, cl, cr);
    CHECK(bi > 0.1f); CHECK(bi < 0.35f);                  // (small: an accent, not surprise)
    CHECK(bl == br); CHECK(cl == cr);
    CHECK(cl < 0.15f);
    CHECK(talkcalm::kStressEase >= 0.1f);                 // (eased: never a twitch per syllable)
    CHECK(talkcalm::kStressNod <= 0.05f);
}
