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
