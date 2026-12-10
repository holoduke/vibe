// The pause menu's logic (src/game/menu_nav.h) and the Location page's spots (src/game/travel_spots.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/world_places.h"
#include "game/menu_nav.h"
#include "game/travel_spots.h"

#include <fstream>
#include <set>
#include <sstream>
#include <string>

using namespace vibe::game;
using Catch::Matchers::WithinAbs;

namespace {
menu::Input key_down() { menu::Input i; i.down = true; return i; }
menu::Input key_up() { menu::Input i; i.up = true; return i; }
menu::Input accept() { menu::Input i; i.accept = true; return i; }
menu::Input back() { menu::Input i; i.back = true; return i; }
menu::Input toggle() { menu::Input i; i.toggle = true; return i; }
const menu::Config kCfg{ .locations = 14, .quit = true, .visible = 6 };
void go_to(menu::State& s, menu::Item it) {
    menu::open(s);
    for (int i = 0; i < int(it); ++i) menu::step(s, key_down(), kCfg);
    REQUIRE(s.sel == int(it));
}
}  // namespace

TEST_CASE("menu: Esc opens it on Resume, Esc again resumes", "[menu]") {
    menu::State s;
    CHECK_FALSE(s.open());
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::None);       // closed: a stray button does nothing
    CHECK_FALSE(s.open());
    CHECK(menu::step(s, toggle(), kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Main);
    CHECK(s.sel == int(menu::Item::Resume));
    CHECK(menu::step(s, toggle(), kCfg) == menu::Cmd::Resume);
    CHECK_FALSE(s.open());
    // ... and B on Main, and choosing Resume
    menu::open(s);
    CHECK(menu::step(s, back(), kCfg) == menu::Cmd::Resume);
    menu::open(s);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::Resume);
    CHECK_FALSE(s.open());
}

TEST_CASE("menu: up and down go round Main; without Quit it is one shorter", "[menu]") {
    menu::State s; menu::open(s);
    CHECK(menu::step(s, key_up(), kCfg) == menu::Cmd::None);
    CHECK(s.sel == int(menu::Item::Quit));
    menu::step(s, key_down(), kCfg);
    CHECK(s.sel == int(menu::Item::Resume));
    menu::Config no_quit = kCfg; no_quit.quit = false;
    menu::step(s, key_up(), no_quit);
    CHECK(s.sel == int(menu::Item::Settings));
    // up and down in one frame (a stick's noise): stays
    menu::Input both; both.up = both.down = true;
    menu::step(s, both, no_quit);
    CHECK(s.sel == int(menu::Item::Settings));
    // Quit asks the game to quit and stays open (the game closes)
    go_to(s, menu::Item::Quit);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::Quit);
}

TEST_CASE("menu: Restart asks first, Cancel is the default, back keeps Main's place", "[menu]") {
    menu::State s;
    go_to(s, menu::Item::Restart);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Confirm);
    CHECK(s.sel == 0);                                             // cancel
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::None);       // A at once: nothing is lost
    CHECK(s.page == menu::Page::Main);
    CHECK(s.sel == int(menu::Item::Restart));
    menu::step(s, accept(), kCfg);
    CHECK(menu::step(s, back(), kCfg) == menu::Cmd::None);         // B: back to Main
    CHECK(s.page == menu::Page::Main);
    menu::step(s, accept(), kCfg);
    menu::step(s, key_down(), kCfg);
    CHECK(s.sel == 1);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::Restart);
    CHECK_FALSE(s.open());
}

TEST_CASE("menu: the Location list stops at its ends, scrolls with the choice, and travels", "[menu]") {
    menu::State s;
    go_to(s, menu::Item::Location);
    menu::step(s, accept(), kCfg);
    REQUIRE(s.page == menu::Page::Location);
    menu::step(s, key_up(), kCfg);
    CHECK(s.sel == 0);                                             // no wrap in a long list
    for (int i = 0; i < 8; ++i) menu::step(s, key_down(), kCfg);
    CHECK(s.sel == 8);
    CHECK(s.scroll == 3);                                          // row 8 is the last of the 6 on screen
    for (int i = 0; i < 20; ++i) menu::step(s, key_down(), kCfg);
    CHECK(s.sel == 13);
    CHECK(s.scroll == 8);
    for (int i = 0; i < 4; ++i) menu::step(s, key_up(), kCfg);
    CHECK(s.sel == 9);
    CHECK(s.scroll == 8);
    // the wheel scrolls the list and stops at its ends
    menu::Input w; w.wheel = 3;
    menu::step(s, w, kCfg);
    CHECK(s.scroll == 2);
    w.wheel = 30; menu::step(s, w, kCfg);
    CHECK(s.scroll == 0);
    w.wheel = -30; menu::step(s, w, kCfg);
    CHECK(s.scroll == 8);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::Travel);
    CHECK(s.travel == 9);
    CHECK_FALSE(s.open());
    // Esc in the list: back to Main on "Location"
    go_to(s, menu::Item::Location);
    menu::step(s, accept(), kCfg);
    CHECK(menu::step(s, toggle(), kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Main);
    CHECK(s.sel == int(menu::Item::Location));
    // a level without spots: an empty page that only leads back
    menu::Config none = kCfg; none.locations = 0;
    menu::step(s, accept(), none);
    CHECK(menu::step(s, accept(), none) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Location);
    CHECK(menu::step(s, back(), none) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Main);
}

TEST_CASE("menu: Settings takes no keys of ours but back", "[menu]") {
    menu::State s;
    go_to(s, menu::Item::Settings);
    menu::step(s, accept(), kCfg);
    REQUIRE(s.page == menu::Page::Settings);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::None);       // (A presses a widget of the window, not of ours)
    CHECK(menu::step(s, key_down(), kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Settings);
    CHECK(menu::step(s, back(), kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Main);
    CHECK(s.sel == int(menu::Item::Settings));
}

TEST_CASE("menu: the pointer chooses when it moves, a click presses what is under it", "[menu]") {
    menu::State s; menu::open(s);
    menu::Input lying; lying.hover = 3;                            // the pointer lies on Settings, not moving
    menu::step(s, lying, kCfg);
    CHECK(s.sel == 0);
    menu::Input d = key_down(); d.hover = 3;
    menu::step(s, d, kCfg);
    CHECK(s.sel == 1);                                             // the keys are not overruled by it
    menu::Input moved = lying; moved.pointer_moved = true;
    menu::step(s, moved, kCfg);
    CHECK(s.sel == 3);
    menu::Input click; click.hover = int(menu::Item::Location); click.click = true;        // a click without a move (a touch): chooses and presses
    CHECK(menu::step(s, click, kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Location);
    menu::Input nowhere; nowhere.click = true;                     // a click beside the list: nothing
    CHECK(menu::step(s, nowhere, kCfg) == menu::Cmd::None);
    CHECK(s.page == menu::Page::Location);
    menu::Input row; row.hover = 5; row.click = true;
    CHECK(menu::step(s, row, kCfg) == menu::Cmd::Travel);
    CHECK(s.travel == 5);
}

TEST_CASE("menu: a held direction repeats, the fade ends at its ends", "[menu]") {
    menu::Repeat r;
    int presses = 0;
    for (int f = 0; f < 60; ++f) presses += r.step(true, 1.0f / 60.0f) ? 1 : 0;      // one second held
    CHECK(presses >= 6);
    CHECK(presses <= 9);
    CHECK_FALSE(r.step(false, 0.016f));
    CHECK(r.step(true, 0.016f));                                   // let go and pressed again: at once
    float a = 0.0f;
    for (int f = 0; f < 30; ++f) a = menu::fade_step(a, true, 1.0f / 60.0f);
    CHECK(a == 1.0f);
    for (int f = 0; f < 30; ++f) a = menu::fade_step(a, false, 1.0f / 60.0f);
    CHECK(a == 0.0f);
}

TEST_CASE("menu: travelling - black before the move, the wait for the place, then in again", "[menu]") {
    menu::Travel t;
    CHECK_FALSE(t.busy());
    CHECK(t.step(0.016f, true) == 0);
    t.start(4);
    int moved_at = -1, down_at = -1;
    float black_at_move = 0.0f;
    for (int f = 0; f < 600 && t.busy(); ++f) {
        const bool ready = f > 90;                                 // the place takes a second and a half to stream in
        const int what = t.step(1.0f / 60.0f, ready);
        if (what == 1) { REQUIRE(moved_at < 0); moved_at = f; black_at_move = t.black(); }
        if (what == 2) { REQUIRE(down_at < 0); down_at = f; CHECK(t.black() == 1.0f); }
        CHECK(t.black() >= 0.0f); CHECK(t.black() <= 1.0f);
    }
    CHECK_FALSE(t.busy());
    CHECK(moved_at > 5);                       // not a cut: the picture went dark first
    CHECK(black_at_move == 1.0f);              // the move is never seen
    CHECK(down_at > 90);                       // not before the place was there
    CHECK(down_at < 100);
    // a place that never says it is ready: set down anyway after the longest wait
    t.start(1);
    int down = -1;
    for (int f = 0; f < 1200 && t.busy(); ++f) if (t.step(1.0f / 60.0f, false) == 2) down = f;
    CHECK(down > 0);
    CHECK(float(down) / 60.0f < menu::Travel::kOut + menu::Travel::kHoldMax + 0.1f);
    CHECK_FALSE(t.busy());
    // a slow machine (5 frames a second): still a few frames behind black for the streaming
    t.start(2);
    int frames_held = 0, st = 0;
    for (int f = 0; f < 200 && t.busy(); ++f) {
        const int what = t.step(0.2f, true);
        if (what == 1) st = 1; else if (what == 2) st = 2; else if (st == 1) ++frames_held;
    }
    CHECK(st == 2);
    CHECK(frames_held >= 15);
}

TEST_CASE("travel spots: the file's two kinds of line, notes, comments", "[menu]") {
    std::vector<travel::Spot> s;
    std::string err;
    const char* text =
        "# a level's spots\n"
        "spot chapel \"The chapel\" at 30.7 118.9 yaw 0.6 note \"Where every game starts\"\n"
        "\n"
        "spot station \"Service station\" place service_station offset -12 4   # by the pumps\n"
        "spot tower \"The tower\" place tower\n";
    REQUIRE(travel::parse(text, s, &err));
    REQUIRE(s.size() == 3);
    CHECK(s[0].id == "chapel"); CHECK(s[0].name == "The chapel"); CHECK(s[0].note == "Where every game starts");
    CHECK(s[0].place.empty()); CHECK(s[0].has_yaw);
    CHECK_THAT(s[0].x, WithinAbs(30.7, 1e-4)); CHECK_THAT(s[0].yaw, WithinAbs(0.6, 1e-5));
    CHECK(s[1].place == "service_station"); CHECK_THAT(s[1].x, WithinAbs(-12.0, 1e-5)); CHECK_FALSE(s[1].has_yaw);
    CHECK(s[2].place == "tower"); CHECK(s[2].x == 0.0f);

    std::vector<std::string> missing;
    const auto r = travel::resolve(s, [](const std::string& id, glm::vec2& o) {
        if (id == "service_station") { o = glm::vec2(1616.0f, 545.0f); return true; }
        return false;
    }, &missing);
    REQUIRE(r.size() == 2);                                         // the tower's place is not in this level: left out, named
    CHECK_THAT(r[1].xz.x, WithinAbs(1604.0, 1e-3)); CHECK_THAT(r[1].xz.y, WithinAbs(549.0, 1e-3));
    REQUIRE(missing.size() == 1);
    CHECK(missing[0].find("tower") != std::string::npos);
}

TEST_CASE("travel spots: a line that is not understood refuses the file, with its number", "[menu]") {
    std::vector<travel::Spot> s;
    std::string err;
    const char* bad[] = {
        "spot a \"A\" at 1 2\nspot b \"B\" at x 2\n",              // not a number
        "spot a \"A\" at 1 2\nplace b\n",                           // another file's statement
        "spot a \"A\" at 1 2\nspot a \"Again\" at 3 4\n",           // twice
        "spot a \"A\" at 1 2\nspot b B at 3 4\n",                   // the name is not quoted
        "spot a \"A\" at 1 2\nspot b \"B\" yaw 1\n",                // nowhere
        "spot a \"A\" at 1 2\nspot b \"B\" offset 1 2\n",           // an offset from nothing
        "spot a \"A\" at 1 2\nspot b \"B\" at 1 2 note \"open\n",   // a quote left open
        "spot a \"A\" at 1 2\nspot b \"B\" at 1 2 place tower\n",   // two places
    };
    for (const char* t : bad) {
        INFO(t);
        CHECK_FALSE(travel::parse(t, s, &err));
        CHECK(s.empty());
        CHECK(err.find("line 2") != std::string::npos);
    }
}

TEST_CASE("travel spots: the points tried round a spot go outward, all different, to 30 m", "[menu]") {
    CHECK(glm::length(travel::ring_offset(0)) == 0.0f);
    float last = 0.0f;
    std::set<std::pair<int, int>> seen;
    for (int i = 0; i < travel::kRingTries; ++i) {
        const glm::vec2 o = travel::ring_offset(i);
        const float r = glm::length(o);
        CHECK(r >= last - 1e-3f);
        last = r;
        CHECK(seen.insert({ int(std::lround(o.x * 100.0f)), int(std::lround(o.y * 100.0f)) }).second);
    }
    CHECK_THAT(last, WithinAbs(30.0, 1e-3));
    CHECK(travel::level_enough(10.0f, 10.1f, 9.9f, 10.2f, 10.0f));
    CHECK_FALSE(travel::level_enough(10.0f, 11.0f, 10.0f, 10.0f, 10.0f));     // a wall's foot, a bank
    CHECK(travel::distance_text(340.0f) == "340 M");
    CHECK(travel::distance_text(1234.0f) == "1.2 KM");
}

TEST_CASE("travel spots: the level's own file reads, and every place it names is in the level", "[menu]") {
    std::ifstream f(VIBE_SOURCE_DIR "/assets/world/home.travel", std::ios::binary);
    REQUIRE(f.good());
    std::stringstream ss; ss << f.rdbuf();
    std::vector<travel::Spot> spots;
    std::string err;
    REQUIRE(travel::parse(ss.str(), spots, &err));
    INFO(err);
    CHECK(spots.size() >= 10);
    const vibe::places::Registry& reg = vibe::places::home();
    REQUIRE(reg.loaded());
    for (const travel::Spot& s : spots) {
        INFO(s.id);
        CHECK_FALSE(s.name.empty());
        CHECK(s.name.size() <= 28);                                 // fits the list's row
        if (!s.place.empty()) CHECK(reg.find(s.place) != nullptr);
        else { CHECK(std::abs(s.x) < 6000.0f); CHECK(std::abs(s.z) < 6000.0f); }
    }
    CHECK(spots[0].place.empty());                                  // the first is the start: a point of its own
}

TEST_CASE("menu: MAP closes the menu and asks for the full map", "[menu]") {
    menu::State s; menu::open(s);
    go_to(s, menu::Item::Map);
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::Map);
    CHECK_FALSE(s.open());
}

TEST_CASE("menu: STORY MODE starts the story at once", "[menu]") {
    menu::State s; menu::open(s);
    menu::step(s, key_down(), kCfg);
    REQUIRE(s.sel == int(menu::Item::Story));
    CHECK(std::string(menu::item_label(menu::Item::Story)) == "STORY MODE");
    CHECK(menu::step(s, accept(), kCfg) == menu::Cmd::Story);
    CHECK_FALSE(s.open());
}
