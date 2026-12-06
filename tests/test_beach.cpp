// Shoreside's beach: the day's rule for its people (npc/beach_day.h), the place's numbers against the
// level file (engine/beach.h, assets/world/home.places), and its people in the NPC world: there by day,
// at the bar in the evening, nobody at night; nobody vanishes on the sand.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

#include "engine/beach.h"
#include "npc/beach_day.h"
#include "npc/npc.h"

using namespace vibe;
namespace bd = vibe::npc::beachday;

namespace {
int there(bd::Who who, int n, int first, float hours, float fair) {
    int c = 0;
    for (int k = 0; k < n; ++k) c += bd::present(who, uint32_t(first + k), hours, fair) ? 1 : 0;
    return c;
}
// (the numbers populate gives: the bartender 0, the lifeguard 1, the day's guests, the evening's)
int day(float h, float fair = 1.0f) { return there(bd::Day, bd::kDayGuests, 2, h, fair); }
int evening(float h, float fair = 1.0f) { return there(bd::Evening, bd::kEveningGuests, 2 + bd::kDayGuests, h, fair); }
void run(npc::World& w, float seconds) { for (float t = 0.0f; t < seconds; t += 0.05f) w.update(0.05f); }
const char* kFirst = "node fa 0 0 0\nnode fb 4 0 0\nlink fa fb\nseat bench 2 0.5 2 0\n";
const glm::vec3 kAt(beach::kOriginX, beach::kOriginY, beach::kOriginZ);
}  // namespace

TEST_CASE("the beach's day: empty at night, filling through the morning, fullest after noon, the bar's guests in the evening", "[beach]") {
    for (float h : { 0.0f, 3.0f, 6.0f, 8.5f }) { CHECK(day(h) == 0); CHECK(evening(h) == 0); }
    CHECK(day(10.0f) > 0);
    CHECK(day(10.0f) < day(13.0f));
    CHECK(day(13.0f) == bd::kDayGuests);                   // everybody is there from a quarter past twelve to a quarter past four
    CHECK(day(16.0f) == bd::kDayGuests);
    CHECK(day(18.5f) < day(16.0f));
    CHECK(day(19.6f) == 0);                                // the last has left the sand by half past seven
    CHECK(evening(13.0f) == 0);
    CHECK(evening(20.0f) == bd::kEveningGuests);
    CHECK(evening(23.6f) == 0);                            // ... and the bar by half past eleven
    for (uint32_t k = 0; k < 64; ++k) {
        const bd::Hours d = bd::hours_of(bd::Day, k), e = bd::hours_of(bd::Evening, k);
        CHECK(d.from >= 8.75f); CHECK(d.from <= 12.25f); CHECK(d.to >= 16.25f); CHECK(d.to <= 19.5f);
        CHECK(e.from >= 16.5f); CHECK(e.to <= 23.5f); CHECK(e.to - e.from >= 2.5f);
        CHECK(e.to < bd::kBarCloses);                      // the bartender closes after his last guest
    }
    CHECK(bd::present(bd::Barman, 0, 22.0f, 0.0f));
    CHECK(!bd::present(bd::Barman, 0, 2.0f, 1.0f));
    CHECK(bd::present(bd::Lifeguard, 1, 12.0f, 0.0f));
    CHECK(!bd::present(bd::Lifeguard, 1, 20.0f, 1.0f));
}

TEST_CASE("the beach in bad weather: few come, who works there comes anyway", "[beach]") {
    CHECK(day(14.0f, 0.0f) < bd::kDayGuests / 2);
    CHECK(day(14.0f, 0.0f) <= day(14.0f, 0.5f));
    CHECK(day(14.0f, 0.5f) <= day(14.0f, 1.0f));
    CHECK(evening(20.0f, 0.0f) <= evening(20.0f, 1.0f));
    CHECK(bd::comes(bd::Barman, 0, 0.0f));
    CHECK(bd::comes(bd::Lifeguard, 1, 0.0f));
    for (uint32_t k = 0; k < 40; ++k) if (bd::comes(bd::Day, k, 0.2f)) CHECK(bd::comes(bd::Day, k, 0.8f));      // (a finer day never keeps anybody at home)
}

TEST_CASE("the beach's numbers are the level file's", "[beach]") {
    std::ifstream in(VIBE_SOURCE_DIR "/assets/world/home.places");
    REQUIRE(in.good());
    std::string line; bool mine = false, slope = false, origin = false;
    while (std::getline(in, line)) {
        std::istringstream ss(line); std::string a, b; ss >> a >> b;
        if (a == "place") { mine = b == "beach"; continue; }
        if (!mine) continue;
        float x = 0, y = 0, z = 0, h0 = 0, x0 = 0, z0 = 0, h1 = 0, x1 = 0, z1 = 0;
        if (std::sscanf(line.c_str(), " at %f %f %f", &x, &y, &z) == 3) { origin = true; CHECK(x == beach::kOriginX); CHECK(y == beach::kOriginY); CHECK(z == beach::kOriginZ); }
        if (std::sscanf(line.c_str(), " ground slope %f at %f %f to %f at %f %f", &h0, &x0, &z0, &h1, &x1, &z1) == 6) {
            slope = true;
            CHECK(h0 == beach::kOriginY); CHECK(x0 == beach::kOriginX); CHECK(h1 == beach::kSlopeLowY); CHECK(x1 == beach::kSlopeLowX);
        }
    }
    CHECK(origin); CHECK(slope);
    // the sand falls evenly to the sea; the water's edge lies well inside the bay
    CHECK(beach::slope_y(beach::kOriginX) == beach::kOriginY);
    CHECK(std::abs(beach::slope_y(beach::waterline_x(19.9f)) - 19.9f) < 1e-3f);
    CHECK(beach::waterline_x(19.9f) > beach::kOriginX + 30.0f);
    CHECK(beach::waterline_x(19.9f) < beach::kSlopeLowX - 20.0f);
    CHECK(beach::sand(2050.0f, 2700.0f) == 1.0f);
    CHECK(beach::sand(1990.0f, 2700.0f) == 0.0f);
}

TEST_CASE("the beach's people: there by day, at the bar in the evening, gone at night - and nobody vanishes on the sand", "[beach]") {
    npc::World w;
    REQUIRE(w.load_site_text(kFirst, glm::vec3(0.0f)));
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/beach/beach.nav", kAt));
    w.populate(7);
    REQUIRE(w.agent_count() <= npc::kMaxAgents);
    const glm::vec3 town = kAt + glm::vec3(-65.5f, 25.6f, 0.0f);       // (beach.nav: bch_town)
    w.set_eyes({ kAt + glm::vec3(20.0f, 0.0f, 0.0f) });
    // noon: the sand is full, most on their sunbeds
    w.set_time_of_day(13.0f); w.set_fair_weather(1.0f);
    run(w, 5.0f);
    npc::World::BeachCount c = w.beach_count();
    CHECK(c.here == 2 + bd::kDayGuests);
    CHECK(c.away == bd::kEveningGuests);
    CHECK(c.sitting >= bd::kDayGuests / 2);
    run(w, 600.0f);
    c = w.beach_count();
    CHECK(c.here == 2 + bd::kDayGuests);
    CHECK(c.sitting >= 4);
    // the evening: the day's guests walk home - each is seen until he is at the car park
    w.set_time_of_day(20.0f);
    std::vector<npc::View> before = w.state();
    int vanished_on_sand = 0;
    for (int s = 0; s < 900; ++s) {
        run(w, 1.0f);
        const std::vector<npc::View>& now = w.state();
        for (size_t i = 0; i < now.size() && i < before.size(); ++i)
            if (now[i].kind == npc::Kind::Person && now[i].hidden && !before[i].hidden && glm::distance(before[i].pos, town) > 6.0f) ++vanished_on_sand;
        before = now;
    }
    CHECK(vanished_on_sand == 0);
    c = w.beach_count();
    CHECK(c.here == 1 + bd::kEveningGuests);                // the bartender and his guests
    CHECK(c.leaving == 0);
    CHECK(c.away == 1 + bd::kDayGuests);
    // the night: nobody
    w.set_time_of_day(2.0f);
    run(w, 900.0f);
    c = w.beach_count();
    CHECK(c.here == 0); CHECK(c.leaving == 0);
    // the morning after, a rainy one: the bartender, the lifeguard and a few
    w.set_time_of_day(14.0f); w.set_fair_weather(0.0f);
    run(w, 300.0f);
    c = w.beach_count();
    CHECK(c.here >= 2);
    CHECK(c.here < 2 + bd::kDayGuests / 2);
}
