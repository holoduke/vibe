// Sleep in a bed (src/game/sleep.h): the hour he wakes at, the phases, who moves the clock in multiplayer.
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "game/sleep.h"

using namespace vibe::game;

namespace {
bool near_h(float a, float b) { return std::abs(a - b) < 1e-3f; }
// Steps the run for `s` seconds; how many times it asked for the clock to be set.
int run_for(SleepRun& r, float s, bool authority, bool all, bool jumped = false) {
    int n = 0;
    for (float t = 0.0f; t < s; t += 1.0f / 60.0f) n += r.step(1.0f / 60.0f, authority, all, jumped) ? 1 : 0;
    return n;
}
}  // namespace

TEST_CASE("sleep: the evening and the night end at 07:00, a nap by day is 8 hours", "[sleep]") {
    REQUIRE(near_h(sleep_wake_hour(22.0f), 7.0f));
    REQUIRE(near_h(sleep_wake_hour(19.0f), 7.0f));       // 12 hours: still the morning after
    REQUIRE(near_h(sleep_wake_hour(1.5f), 7.0f));
    REQUIRE(near_h(sleep_wake_hour(4.9f), 7.0f));        // (2.1 hours to 07:00)
    REQUIRE(near_h(sleep_wake_hour(5.5f), 13.5f));       // under 2 hours to 07:00: 8 hours
    REQUIRE(near_h(sleep_wake_hour(14.0f), 22.0f));      // a nap by day
    REQUIRE(near_h(sleep_wake_hour(18.0f), 2.0f));       // 13 hours to 07:00: 8 hours, past midnight
    REQUIRE(near_h(sleep_wake_hour(-2.0f), 7.0f));       // (22:00 given the wrong way round)
    REQUIRE(near_h(hours_forward(22.0f, 7.0f), 9.0f));
    REQUIRE(near_h(hours_forward(14.0f, 22.0f), 8.0f));
}

TEST_CASE("sleep: alone, he lies down, the screen goes dark, the clock is set once, he gets up", "[sleep]") {
    SleepRun r;
    REQUIRE_FALSE(r.busy());
    r.lie_down();
    REQUIRE(r.busy());
    REQUIRE(r.phase == SleepPhase::LyingDown);
    REQUIRE(r.dark() == 0.0f);
    REQUIRE(run_for(r, SleepRun::kLie + 0.05f, true, true) == 0);
    REQUIRE(r.phase == SleepPhase::FadeOut);
    REQUIRE(r.lying() == 1.0f);
    REQUIRE(r.asleep());
    REQUIRE(run_for(r, SleepRun::kFade + 0.05f, true, true) == 0);
    REQUIRE(r.phase == SleepPhase::Asleep);
    REQUIRE(r.dark() == 1.0f);
    REQUIRE(run_for(r, SleepRun::kMinAsleep + SleepRun::kAfterSkip + 0.2f, true, true) == 1);     // the clock: once
    REQUIRE(r.slept);
    REQUIRE(run_for(r, SleepRun::kFade + SleepRun::kUp + 0.2f, true, true) == 0);
    REQUIRE(r.phase == SleepPhase::Awake);
    REQUIRE_FALSE(r.busy());
    REQUIRE(r.lying() == 0.0f);
}

TEST_CASE("sleep: the host waits for everybody; a client never moves the clock, it wakes with the host's night", "[sleep]") {
    SleepRun host;
    host.lie_down();
    REQUIRE(run_for(host, 30.0f, true, false) == 0);      // another player is awake: the night does not pass
    REQUIRE(host.phase == SleepPhase::Asleep);
    REQUIRE_FALSE(host.slept);
    REQUIRE(run_for(host, 1.0f, true, true) == 1);        // ... and when he too sleeps, it does
    SleepRun client;
    client.lie_down();
    REQUIRE(run_for(client, 30.0f, false, true) == 0);    // all asleep, but the clock is the host's
    REQUIRE(client.phase == SleepPhase::Asleep);
    REQUIRE(run_for(client, 0.1f, false, true, true) == 0);     // the host's clock jumped: awake
    REQUIRE(client.slept);
    run_for(client, 5.0f, false, true);
    REQUIRE(client.phase == SleepPhase::Awake);
}

TEST_CASE("sleep: E gets him up from any phase without a jump in the dark", "[sleep]") {
    SleepRun r;
    r.lie_down();
    run_for(r, SleepRun::kLie + 0.5f * SleepRun::kFade, true, false);     // half way into the dark
    const float d = r.dark();
    REQUIRE(d > 0.3f); REQUIRE(d < 0.7f);
    r.get_up();
    REQUIRE(r.phase == SleepPhase::FadeIn);
    REQUIRE(std::abs(r.dark() - d) < 0.05f);
    run_for(r, 5.0f, true, false);
    REQUIRE_FALSE(r.busy());
    SleepRun q;                                            // up again while still lying down: the way back from there
    q.lie_down();
    run_for(q, 0.5f * SleepRun::kLie, true, false);
    const float l = q.lying();
    q.get_up();
    REQUIRE(q.phase == SleepPhase::GettingUp);
    REQUIRE(std::abs(q.lying() - l) < 0.05f);
}
