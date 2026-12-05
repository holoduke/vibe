// The loading screen's arithmetic (engine/load_progress.h): the bar only ever goes up and never
// jumps, the stages' shares add up, the times file comes back as written, the picture is cut to
// any screen without stretching.
#include "engine/load_progress.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace lp = vibe::load_progress;
using Catch::Approx;

namespace {
const lp::Stage kFour[4] = {
    { "a", "First", 1.0f }, { "b", "Second", 3.0f }, { "c", "Third", 0.0f }, { "d", "Fourth", 4.0f },
};
}

TEST_CASE("loading: the stages' shares of the bar follow their seconds and add up to the whole", "[loader]") {
    lp::Tracker t(kFour, 4);
    REQUIRE(t.count() == 4);
    REQUIRE(t.begin_of(0) == 0.0f);
    REQUIRE(t.end_of(0) == Approx(0.125f));
    REQUIRE(t.end_of(1) == Approx(0.5f));
    REQUIRE(t.end_of(2) == Approx(0.5f));          // (a stage of no weight takes no room)
    REQUIRE(t.end_of(3) == 1.0f);
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i) {
        REQUIRE(t.begin_of(i) == (i == 0 ? 0.0f : t.end_of(i - 1)));
        REQUIRE(t.end_of(i) >= t.begin_of(i));
        sum += t.end_of(i) - t.begin_of(i);
    }
    REQUIRE(sum == Approx(1.0f));

    // no weights at all: equal shares
    const lp::Stage none[3] = { { "a", "", 0.0f }, { "b", "", 0.0f }, { "c", "", 0.0f } };
    lp::Tracker e(none, 3);
    REQUIRE(e.end_of(0) == Approx(1.0f / 3.0f));
    REQUIRE(e.end_of(2) == 1.0f);

    // other weights are taken only as a whole
    REQUIRE_FALSE(t.set_seconds({ 1.0f, 2.0f }));
    REQUIRE_FALSE(t.set_seconds({ 1.0f, -2.0f, 1.0f, 1.0f }));
    REQUIRE_FALSE(t.set_seconds({ 0.0f, 0.0f, 0.0f, 0.0f }));
    REQUIRE(t.set_seconds({ 1.0f, 1.0f, 1.0f, 1.0f }));
    REQUIRE(t.end_of(1) == Approx(0.5f));
    REQUIRE(t.end_of(3) == 1.0f);
}

TEST_CASE("loading: the bar only goes up, in small steps, and is never ahead of its target", "[loader]") {
    lp::Tracker t(kFour, 4);
    // A start-up as it runs: frames 1/30 s apart, stages that end early, late, at once; a hole
    // of two seconds without a frame; a counted stage.
    struct Ev { double at; int stage; };
    const Ev evs[] = { { 0.0, 0 }, { 0.2, 1 }, { 6.0, 2 }, { 6.0, 3 }, };
    float prev = 0.0f, biggest = 0.0f;
    size_t next = 0;
    double now = 0.0;
    for (int f = 0; f < 400; ++f) {
        now = f / 30.0;
        if (f == 120) now += 0.0;                     // (frames go on)
        while (next < 4 && evs[next].at <= now) { t.begin(evs[next].stage, now); ++next; }
        if (t.stage() == 3) t.set_share(float(now - 6.0) / 5.0f);
        if (f > 200 && f < 260) continue;             // two seconds without a frame
        const float s = t.advance(now);
        REQUIRE(s >= prev);
        REQUIRE(s <= t.target() + 1e-6f);
        REQUIRE(s <= 1.0f);
        if (t.stage() >= 0) REQUIRE(t.target() <= t.end_of(t.stage()) + 1e-6f);
        biggest = std::max(biggest, s - prev);
        prev = s;
    }
    REQUIRE(biggest < 0.08f);                         // no jump, also after the hole and at a stage that ended early
    REQUIRE(prev < 1.0f);                             // not there before it is over
    // An earlier stage, or the same one again, changes nothing.
    const float before = t.target();
    t.begin(1, now); t.begin(3, now);
    REQUIRE(t.stage() == 3);
    REQUIRE(t.target() == before);
    // The end: the bar closes quickly and reaches exactly 1.
    t.finish(now);
    REQUIRE(t.done());
    float s = prev;
    for (int f = 1; f <= 30; ++f) {
        const float n = t.advance(now + f / 30.0);
        REQUIRE(n >= s);
        s = n;
    }
    REQUIRE(s == 1.0f);
    // The seconds each stage took are kept for the next start.
    REQUIRE(t.measured(0) == Approx(0.2).margin(0.04));
    REQUIRE(t.measured(1) == Approx(5.8).margin(0.04));
    REQUIRE(t.measured(2) == Approx(0.0).margin(0.04));
    REQUIRE(t.measured(3) > 6.0);
}

TEST_CASE("loading: a stage that takes longer than expected creeps on and never reaches its end", "[loader]") {
    REQUIRE(lp::creep(0.0, 2.0) == 0.0f);
    float prev = 0.0f;
    for (double s = 0.0; s < 600.0; s += 0.25) {
        const float c = lp::creep(s, 2.0);
        REQUIRE(c >= prev);
        REQUIRE(c <= lp::kCreepMost);
        prev = c;
    }
    REQUIRE(lp::creep(2.0, 2.0) == Approx(lp::kCreepMost * 0.632f).margin(0.01));
    REQUIRE(lp::creep(1.0, 0.0) > 0.9f);              // (a stage expected to take no time: nearly full at once, no division by zero)

    lp::Tracker t(kFour, 4);
    t.begin(1, 0.0);
    float s = 0.0f;
    for (int f = 0; f < 30 * 120; ++f) s = t.advance(f / 30.0);
    REQUIRE(s > t.begin_of(1) + 0.9f * lp::kCreepMost * (t.end_of(1) - t.begin_of(1)));
    REQUIRE(s < t.end_of(1));
}

TEST_CASE("loading: easing curves", "[loader]") {
    REQUIRE(lp::smoothstep01(-1.0f) == 0.0f);
    REQUIRE(lp::smoothstep01(0.5f) == Approx(0.5f));
    REQUIRE(lp::smoothstep01(2.0f) == 1.0f);
    REQUIRE(lp::ease_out_cubic(0.0f) == 0.0f);
    REQUIRE(lp::ease_out_cubic(1.0f) == 1.0f);
    float a = 0.0f, b = 0.0f;
    for (float x = 0.0f; x <= 1.0f; x += 0.01f) {
        REQUIRE(lp::smoothstep01(x) >= a);
        REQUIRE(lp::ease_out_cubic(x) >= b);
        REQUIRE(lp::ease_out_cubic(x) >= x - 1e-6f);  // (out: ahead of the straight line)
        a = lp::smoothstep01(x); b = lp::ease_out_cubic(x);
    }
}

TEST_CASE("loading: the times file comes back as written; rubbish in it is left out", "[loader]") {
    lp::Tracker t(kFour, 4);
    t.begin(0, 0.0); t.begin(1, 1.5); t.begin(3, 2.0); t.finish(4.25);
    const std::string text = lp::format_times(t, 133);
    const lp::Times back = lp::parse_times(text, kFour, 4);
    REQUIRE(back.complete());
    REQUIRE(back.pipelines == 133);
    REQUIRE(back.seconds[0] == Approx(1.5f));
    REQUIRE(back.seconds[1] == Approx(0.5f));
    REQUIRE(back.seconds[2] == Approx(0.0f));
    REQUIRE(back.seconds[3] == Approx(2.25f));
    lp::Tracker next(kFour, 4);
    REQUIRE(next.set_seconds(back.seconds));
    REQUIRE(next.end_of(0) == Approx(1.5f / 4.25f));

    const lp::Times part = lp::parse_times("a 1\nzz 3\nb -4\nnonsense\nd 1e9\n\n", kFour, 4);
    REQUIRE_FALSE(part.complete());
    REQUIRE(part.seconds[0] == 1.0f);
    REQUIRE(part.seconds[1] == -1.0f);                // (a negative time is not taken)
    REQUIRE(part.seconds[3] == -1.0f);                // (nor an absurd one)
    REQUIRE_FALSE(lp::parse_times("", kFour, 4).complete());
}

TEST_CASE("loading: tips take turns and fade in and out", "[loader]") {
    REQUIRE(lp::tip_index(0.0, 5, 4.0) == 0);
    REQUIRE(lp::tip_index(3.9, 5, 4.0) == 0);
    REQUIRE(lp::tip_index(4.1, 5, 4.0) == 1);
    REQUIRE(lp::tip_index(4.0 * 5 + 0.1, 5, 4.0) == 0);
    REQUIRE(lp::tip_index(0.0, 5, 4.0, 3) == 3);
    REQUIRE(lp::tip_index(8.5, 5, 4.0, 3) == 0);
    REQUIRE(lp::tip_index(1.0, 0, 4.0) == 0);
    REQUIRE(lp::tip_alpha(0.0, 4.0) == 0.0f);         // changes while it cannot be seen
    REQUIRE(lp::tip_alpha(2.0, 4.0) == 1.0f);
    REQUIRE(lp::tip_alpha(4.0, 4.0) == Approx(0.0f).margin(1e-4));
    for (double s = 0.0; s < 12.0; s += 0.01) {
        const float a = lp::tip_alpha(s, 4.0);
        REQUIRE(a >= 0.0f);
        REQUIRE(a <= 1.0f);
    }
}

TEST_CASE("loading: the picture covers a screen of any shape without stretching", "[loader]") {
    const float iw = 2560.0f, ih = 1440.0f;
    struct Scr { float w, h; };
    for (const Scr s : { Scr{ 1920, 1080 }, Scr{ 3440, 1440 }, Scr{ 5120, 1440 }, Scr{ 1600, 1200 }, Scr{ 1080, 1920 } }) {
        for (float zoom : { 1.0f, 1.045f }) {
            for (float px : { -1.0f, 0.0f, 1.0f }) {
                for (float py : { -1.0f, 0.3f, 1.0f }) {
                    const lp::Cover c = lp::cover_fit(iw, ih, s.w, s.h, zoom, px, py);
                    // inside the picture
                    REQUIRE(c.u0 >= -1e-5f); REQUIRE(c.v0 >= -1e-5f);
                    REQUIRE(c.u1 <= 1.0f + 1e-5f); REQUIRE(c.v1 <= 1.0f + 1e-5f);
                    // the part shown has the screen's shape: nothing is stretched
                    const float shape = ((c.u1 - c.u0) * iw) / ((c.v1 - c.v0) * ih);
                    REQUIRE(shape == Approx(s.w / s.h).epsilon(1e-3));
                }
            }
        }
    }
    // The same shape, no zoom: all of it.
    const lp::Cover all = lp::cover_fit(iw, ih, 1280.0f, 720.0f);
    REQUIRE(all.u0 == Approx(0.0f).margin(1e-6)); REQUIRE(all.u1 == Approx(1.0f));
    REQUIRE(all.v0 == Approx(0.0f).margin(1e-6)); REQUIRE(all.v1 == Approx(1.0f));
    // 21:9: the rows the art script counts on (184 .. 1256 of 1440), centred.
    const lp::Cover wide = lp::cover_fit(iw, ih, 3440.0f, 1440.0f);
    REQUIRE(wide.v0 * ih == Approx(184.2f).margin(1.0f));
    REQUIRE(wide.v1 * ih == Approx(1255.8f).margin(1.0f));
    // The pan moves the view, and only within the zoom's room.
    const lp::Cover l = lp::cover_fit(iw, ih, 1280.0f, 720.0f, 1.05f, -1.0f, 0.0f);
    const lp::Cover r = lp::cover_fit(iw, ih, 1280.0f, 720.0f, 1.05f, 1.0f, 0.0f);
    REQUIRE(l.u0 < r.u0);
    REQUIRE(l.u0 >= -1e-5f);
    REQUIRE(r.u1 <= 1.0f + 1e-5f);
}

// The panels' turns as the loading screen plays them (loader_early.cpp panel_at): turn k of
// panel p runs from (k - p / n) to (k + 1 - p / n) loops; turn 0 starts for all at once.
// Calls f(panel, turn, clip, what the other panels show at that moment) in the order of time.
template <class F>
static void play(const std::vector<std::vector<int>>& order, int turns, F f) {
    const size_t n = order.size();
    std::vector<int> now(n, -1);
    for (int k = 0; k < turns; ++k)
        for (size_t i = 0; i < n; ++i) {
            const size_t p = k == 0 ? i : n - 1 - i;
            const int c = order[p][size_t(k)];
            std::vector<int> others;
            for (size_t q = 0; q < n; ++q) if (q != p && now[q] >= 0) others.push_back(now[q]);
            f(p, k, c, others);
            now[p] = c;
        }
}

TEST_CASE("the panels' clips: one pool, every clip once a round, nothing twice on screen", "[loader]") {
    const int panels = 4, turns = 480;
    SECTION("every clip its own place: strict rounds") {
        for (size_t m : { size_t(12), size_t(34), size_t(45) }) {
            std::vector<uint32_t> places;
            for (size_t c = 0; c < m; ++c) places.push_back(uint32_t(100 + c));
            for (uint32_t seed = 1; seed <= 12; ++seed) {
                const auto order = lp::make_playlists(places, panels, turns, seed);
                REQUIRE(order.size() == size_t(panels));
                for (const auto& o : order) REQUIRE(int(o.size()) == turns);
                std::vector<int> seq;                    // the choices in the order of time
                play(order, turns, [&](size_t, int, int c, const std::vector<int>& others) {
                    REQUIRE(c >= 0); REQUIRE(c < int(m));
                    for (int o : others) REQUIRE(o != c);          // never the same clip in two panels
                    seq.push_back(c);
                });
                // every round of m choices shows every clip exactly once
                // (but for a clip that had to wait a choice because it was still on screen from the round before)
                std::vector<int> count(m, 0);
                for (int c : seq) ++count[size_t(c)];
                const int lo = *std::min_element(count.begin(), count.end()), hi = *std::max_element(count.begin(), count.end());
                REQUIRE(hi - lo <= 1);
                std::vector<int> last(m, -1);
                for (size_t i = 0; i < seq.size(); ++i) {
                    const int c = seq[i];
                    if (last[size_t(c)] >= 0) REQUIRE(int(i) - last[size_t(c)] >= int(m) / 2 - panels);      // and it is not back within (about) half the pool
                    last[size_t(c)] = int(i);
                }
                // strictly: the first round is a permutation of the pool
                std::vector<int> first(seq.begin(), seq.begin() + std::ptrdiff_t(m));
                std::sort(first.begin(), first.end());
                for (size_t c = 0; c < m; ++c) REQUIRE(first[c] == int(c));
            }
        }
    }
    SECTION("shared places: never one place in two panels") {
        // 34 clips at 12 places, some places with six clips (as the real file: the highway, the station)
        std::vector<uint32_t> places;
        for (int c = 0; c < 34; ++c) places.push_back(uint32_t(c < 6 ? 1 : c < 12 ? 2 : c < 16 ? 3 : c < 19 ? 4 : 5 + (c - 19) / 2));
        for (uint32_t seed = 1; seed <= 25; ++seed) {
            const auto order = lp::make_playlists(places, panels, turns, seed);
            std::vector<int> count(places.size(), 0);
            play(order, turns, [&](size_t p, int k, int c, const std::vector<int>& others) {
                for (int o : others) REQUIRE(places[size_t(o)] != places[size_t(c)]);
                if (k > 0) REQUIRE(order[p][size_t(k - 1)] != c);  // a panel never plays one clip twice running
                ++count[size_t(c)];
            });
            // all of them are shown, and none much more often than another
            const int lo = *std::min_element(count.begin(), count.end()), hi = *std::max_element(count.begin(), count.end());
            REQUIRE(lo > 0);
            REQUIRE(hi <= lo * 2);
        }
    }
    SECTION("another start, another order") {
        std::vector<uint32_t> places;
        for (uint32_t c = 0; c < 34; ++c) places.push_back(c);
        REQUIRE(lp::make_playlists(places, panels, turns, 1) != lp::make_playlists(places, panels, turns, 2));
        REQUIRE(lp::make_playlists(places, panels, turns, 7) == lp::make_playlists(places, panels, turns, 7));
    }
    SECTION("the panels open with the still's clips, then the rounds go on as before") {
        std::vector<uint32_t> places;
        for (int c = 0; c < 30; ++c) places.push_back(uint32_t(c < 6 ? 1 : c));
        const std::vector<int> first = { 0, 7, 12, 3 };              // (3 shares place 1 with 0: it must wait)
        for (uint32_t seed = 1; seed <= 12; ++seed) {
            const auto order = lp::make_playlists(places, panels, turns, seed, first);
            REQUIRE(order[0][0] == 0);
            REQUIRE(order[1][0] == 7);
            REQUIRE(order[2][0] == 12);
            REQUIRE(places[size_t(order[3][0])] != 1);
            std::vector<int> seq;
            play(order, turns, [&](size_t, int, int c, const std::vector<int>& others) {
                for (int o : others) REQUIRE(places[size_t(o)] != places[size_t(c)]);
                seq.push_back(c);
            });
            std::vector<int> count(places.size(), 0);
            for (int c : seq) ++count[size_t(c)];
            REQUIRE(*std::min_element(count.begin(), count.end()) > 0);
        }
    }
    SECTION("few clips, or none: still an answer") {
        REQUIRE(lp::make_playlists({}, 4, 8, 3).size() == 4);
        const auto one = lp::make_playlists({ 9 }, 2, 3, 3);
        REQUIRE(one[0] == std::vector<int>{ 0, 0, 0 });
        REQUIRE(one[1] == std::vector<int>{ 0, 0, 0 });
    }
}
