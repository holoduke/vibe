// Where the game's window stands (engine/window_place.h): the first start's window on the desktop the system
// reports, a saved window on the monitors there are now, the settings file's keys.
#include "engine/window_place.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace vibe;
using winplace::Frame;
using winplace::Rect;
using winplace::Saved;

TEST_CASE("window: the first start is 80 % of the work area, 16:9, centred, inside it", "[window]") {
    const Frame f{ 8, 31, 8, 8 };
    // the main monitor (3440 x 1440, a 48 px task bar), the second PC's desktop (2560 x 1080), a laptop, a tall one
    for (const Rect work : { Rect{ 0, 0, 3440, 1392 }, Rect{ 0, 0, 2560, 1032 }, Rect{ 0, 0, 1366, 728 }, Rect{ -1080, 0, 1080, 1872 }, Rect{ 1920, 40, 1920, 1040 } }) {
        const Rect r = winplace::default_rect(work, f);
        CAPTURE(work.w, work.h, r.x, r.y, r.w, r.h);
        CHECK(r.w * 9 >= r.h * 16 - 16);                                    // 16:9 (to the rounding)
        CHECK(r.w * 9 <= r.h * 16 + 16);
        CHECK(r.w <= int(0.8f * float(work.w)) + 1);
        CHECK(r.h <= int(0.8f * float(work.h)) + 1);
        CHECK((r.w >= int(0.8f * float(work.w)) - 2 || r.h >= int(0.8f * float(work.h)) - 2));      // one way it fills the 80 %
        // with its frame wholly inside the work area, and in its middle
        CHECK(r.x - f.l >= work.x);
        CHECK(r.y - f.t >= work.y);
        CHECK(r.x + r.w + f.r <= work.x + work.w);
        CHECK(r.y + r.h + f.b <= work.y + work.h);
        CHECK(std::abs((r.x - f.l - work.x) - (work.x + work.w - (r.x + r.w + f.r))) <= 1);
        CHECK(std::abs((r.y - f.t - work.y) - (work.y + work.h - (r.y + r.h + f.b))) <= 1);
    }
    const Rect r = winplace::default_rect(Rect{ 0, 0, 3440, 1392 }, f);
    CHECK(r.w == 1978);
    CHECK(r.h == 1112);
    // a work area smaller than any window: still inside it
    const Rect t = winplace::default_rect(Rect{ 0, 0, 300, 200 }, f);
    CHECK(t.w + f.l + f.r <= 300);
    CHECK(t.h + f.t + f.b <= 200);
}

TEST_CASE("window: a saved window comes back where it was, or onto a monitor that is there", "[window]") {
    const Frame f{ 8, 31, 8, 8 };
    const std::vector<Rect> two{ Rect{ 0, 0, 3440, 1392 }, Rect{ 3440, 0, 1920, 1040 } };
    Saved s; s.rect = Rect{ 200, 150, 1280, 720 }; s.has_rect = true;
    Rect r = winplace::fit(s, two, f);
    CHECK((r.x == 200 && r.y == 150 && r.w == 1280 && r.h == 720));         // as it was
    s.rect = Rect{ 3600, 100, 1600, 900 };                                  // on the second monitor
    r = winplace::fit(s, two, f);
    CHECK((r.x == 3600 && r.y == 100 && r.w == 1600 && r.h == 900));
    // the second monitor is gone: onto the first, the same size
    const std::vector<Rect> one{ two[0] };
    r = winplace::fit(s, one, f);
    CHECK(r.w == 1978);                                                     // (on no monitor at all: the default place)
    s.rect = Rect{ 3300, 100, 1600, 900 };                                  // a sliver of it still on the first
    r = winplace::fit(s, one, f);
    CHECK((r.w == 1600 && r.h == 900));
    CHECK(r.x + r.w + f.r <= 3440);
    CHECK(r.y == 100);
    // the desktop became smaller (3440 x 1440 -> 2560 x 1080): no larger than it, inside it
    const std::vector<Rect> small{ Rect{ 0, 0, 2560, 1032 } };
    s.rect = Rect{ 300, 100, 3000, 1200 };
    r = winplace::fit(s, small, f);
    CHECK(r.w + f.l + f.r <= 2560);
    CHECK(r.h + f.t + f.b <= 1032);
    CHECK(r.x - f.l >= 0);
    CHECK(r.y - f.t >= 0);
    // its title bar above the screen: brought down
    s.rect = Rect{ 500, -300, 1280, 720 };
    r = winplace::fit(s, one, f);
    CHECK(r.y - f.t >= 0);
    CHECK(r.x == 500);
    // half off the side with the title bar in reach stays (the player put it there)
    s.rect = Rect{ -500, 200, 1280, 720 };
    r = winplace::fit(s, one, f);
    CHECK(r.x == -500);
    // nothing saved: the default on the primary
    r = winplace::fit(Saved{}, two, f, 1);
    CHECK(r.x > 3440);
    CHECK(winplace::best_monitor(Rect{ 3000, 0, 1000, 500 }, two) == 1);
    CHECK(winplace::best_monitor(Rect{ 9000, 0, 100, 100 }, two) == -1);
}

TEST_CASE("window: the settings file's keys", "[window]") {
    Saved s; s.mode = 1; s.rect = Rect{ -1200, 77, 1600, 900 }; s.maximized = true; s.has_rect = true;
    const std::string text = "# Vibe settings\nrender_scale = 0.77\n" + winplace::write_keys(s) + "player_yaw = 1.5\n";
    const std::string path_s = vibe::test::tmp_path("window_place.tmp").string(); const char* path = path_s.c_str();      // (this process's own: test_tmp.h)
    { FILE* fp = std::fopen(path, "w"); REQUIRE(fp != nullptr); std::fputs(text.c_str(), fp); std::fclose(fp); }
    const Saved back = winplace::read_file(path);
    std::remove(path);
    CHECK(back == s);
    CHECK(winplace::read_file("no_such_file.cfg") == Saved{});              // a first start: a window, the default place
    CHECK(winplace::is_key("window_mode"));
    CHECK_FALSE(winplace::is_key("window_shade"));
    CHECK_FALSE(winplace::is_key("render_scale"));
    Saved t;
    CHECK(winplace::read_key("window_mode", "7", t));                        // (anything but 1 is a window)
    CHECK(t.mode == 0);
    CHECK(winplace::read_key("window_w", "abc", t));
    CHECK_FALSE(t.has_rect);
    CHECK(winplace::read_key("window_w", "800", t));
    CHECK_FALSE(t.has_rect);                                                 // (a width alone is no size)
    CHECK(winplace::read_key("window_h", "600", t));
    CHECK(t.has_rect);
}
