// Shoreside's beach: the day's rule for its people (npc/beach_day.h), the place's numbers against the
// level file (engine/beach.h, assets/world/home.places), and its people in the NPC world: there by day,
// at the bar in the evening, nobody at night; nobody vanishes on the sand.
#include "home_level.h"
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

#include "engine/beach.h"
#include "engine/beach_dress.h"
#include "engine/beach_party.h"
#include "engine/residential.h"
#include "npc/beach_cars.h"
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
    CHECK(evening(19.0f) > 0);
    CHECK(evening(19.0f) < evening(20.5f));                // the bar fills after sunset
    CHECK(evening(21.5f) == bd::kEveningGuests);           // everybody is there from a quarter past nine to half past ten
    CHECK(evening(22.4f) == bd::kEveningGuests);
    CHECK(evening(23.2f) < bd::kEveningGuests);
    CHECK(evening(23.72f) == 0);                           // ... and gone before the bartender closes
    for (uint32_t k = 0; k < 64; ++k) {
        const bd::Hours d = bd::hours_of(bd::Day, k), e = bd::hours_of(bd::Evening, k);
        CHECK(d.from >= 8.75f); CHECK(d.from <= 12.25f); CHECK(d.to >= 16.25f); CHECK(d.to <= 19.5f);
        CHECK(e.from >= 18.0f); CHECK(e.from <= 21.25f); CHECK(e.to >= 22.5f); CHECK(e.to <= 23.7f);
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
    std::istringstream in(test::home_level_text());      // (the beach's blocks are its package's: tests/home_level.h)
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

TEST_CASE("the beach's bed curves away into the deep: no platform, no wall, never below the natural bed", "[beach]") {
    // what lies under the feature along the bay's middle: the slope on its outline (to kRect's x), blending over 12 m
    // into a natural bed like home's here (-1 m at x 2075, falling 1 in 4 out to sea)
    auto nat = [](float x) { return -1.0f - 0.24f * (x - 2075.0f); };
    auto under = [&](float x) {
        const float t = std::clamp((x - beach::kRect[2]) / 12.0f, 0.0f, 1.0f);
        return beach::slope_y(x) + (nat(x) - beach::slope_y(x)) * t * t * (3.0f - 2.0f * t);
    };
    float last = 1e9f, last_dh = 0.0f, worst_wall = 0.0f;
    for (float x = 2040.0f; x < 2230.0f; x += 0.5f) {
        const float u = under(x), h = beach::shore_ground(u, x, 2700.0f);
        CHECK(h >= u);                                                 // never digs
        if (x <= beach::kShoreX) CHECK(h == u);                        // the dry sand and the swash: the slope itself
        CHECK(h <= last + 1e-4f);                                      // down all the way out
        const float dh = last - h;
        if (last < 1e8f) worst_wall = std::max(worst_wall, dh - last_dh);
        last_dh = last < 1e8f ? dh : 0.0f; last = h;
    }
    CHECK(worst_wall < 0.05f);                                         // its fall grows smoothly - no wall (5 cm more per half metre at most)
    CHECK(19.9f - beach::shore_ground(under(2090.0f), 2090.0f, 2700.0f) < 1.5f);      // shallow where people paddle (10 m out)
    // (2026-12-07, second pass: a SHELF - the bed sinks out of sight gradually, so the pale shallow water has no outline)
    CHECK(19.9f - beach::shore_ground(under(2118.0f), 2118.0f, 2700.0f) > 2.5f);      // 30 m out: deeper than a person stands
    CHECK(19.9f - beach::shore_ground(under(2118.0f), 2118.0f, 2700.0f) < 6.0f);      // ... but the sand still faintly seen
    CHECK(19.9f - beach::shore_ground(under(2148.0f), 2148.0f, 2700.0f) > 6.5f);      // 60 m out: out of sight (the old curve: 5 m at 10 m out)
    {   // where the bed can still be seen (under 7 m), it never falls more than 1 in 3: no edge for the eye
        float prev = beach::shore_ground(under(2088.0f), 2088.0f, 2700.0f);
        for (float x = 2089.0f; x < 2200.0f; x += 1.0f) {
            const float hh = beach::shore_ground(under(x), x, 2700.0f);
            if (19.9f - prev < 7.0f) CHECK(prev - hh < 1.0f / 3.0f);
            prev = hh;
        }
    }
    {   // toward the bay's ends the shelf sinks away gradually (the old 15 m blend was a straight-sided wall): along z, 30 m out
        float prev = beach::shore_ground(nat(2118.0f), 2118.0f, 2700.0f);
        for (float z = 2699.0f; z > 2600.0f; z -= 1.0f) {
            const float hh = beach::shore_ground(nat(2118.0f), 2118.0f, z);
            if (19.9f - prev < 7.0f) CHECK(prev - hh < 0.25f);
            prev = hh;
        }
    }
    CHECK(beach::shore_ground(nat(2215.0f), 2215.0f, 2700.0f) == nat(2215.0f));        // where the natural bed is well above the curve: the natural bed
    // beyond the place's outline (home.places beach_shore) and past the bay's ends nothing changes
    CHECK(beach::shore_ground(17.0f, 2100.0f, 2599.0f) == 17.0f);
    CHECK(beach::shore_ground(17.0f, 2100.0f, 2821.0f) == 17.0f);
    CHECK(std::abs(beach::shore_ground(-5.0f, 2100.0f, 2601.0f) + 5.0f) < 1e-3f);
}

TEST_CASE("the beach's people: there by day, at the bar in the evening, gone at night - and nobody vanishes on the sand", "[beach]") {
    npc::World w;
    REQUIRE(w.load_site_text(kFirst, glm::vec3(0.0f)));
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/places/beach/beach.nav", kAt));
    w.populate(7);
    REQUIRE(w.agent_count() <= npc::kMaxAgents);
    const glm::vec3 town = kAt + glm::vec3(-65.5f, 25.6f, 0.0f);       // (beach.nav: bch_town)
    w.set_eyes({ kAt + glm::vec3(20.0f, 0.0f, 0.0f) });
    // noon: the sand is full, most on their sunbeds
    w.set_time_of_day(13.0f); w.set_fair_weather(1.0f);
    run(w, 5.0f);
    npc::World::BeachCount c = w.beach_count();
    CHECK(c.here == 2 + bd::kDayGuests);
    CHECK(c.away == 1 + bd::kEveningGuests);                // (and the DJ)
    CHECK(c.sitting >= bd::kDayGuests / 2);
    run(w, 600.0f);
    c = w.beach_count();
    CHECK(c.here == 2 + bd::kDayGuests);
    CHECK(c.sitting >= 4);
    // the evening: the day's guests walk home - each is seen until he is at the car park
    w.set_time_of_day(21.75f);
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
    CHECK(c.here == 2 + bd::kEveningGuests);                // the bartender, the DJ and the guests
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

// ---- THE GUESTS' CARS (second pass, 2026-12-06): npc/beach_cars.h, npc/npc_beach.cpp
namespace {
namespace bc = vibe::npc::beachcars;
// Shoreside's car park as engine/residential.h has it (the aisle north off the north street, a dead end 49 m on - 23 before 2026-12-07)
const bc::Park kPark{ glm::vec3(1943.0f, 48.56f, 2679.0f), glm::vec2(0.0f, -1.0f), resi::kParkLength };
std::vector<glm::vec4> park_bays() {          // (assets/places/shoreside/street.col: eighteen east of the aisle, seventeen west)
    std::vector<glm::vec4> b;
    for (int i = 0; i < 18; ++i) b.push_back(glm::vec4(1948.6f, 48.56f, 2675.7f - 2.6f * float(i), 1.5708f));
    for (int i = 0; i < 17; ++i) b.push_back(glm::vec4(1937.4f, 48.56f, 2673.3f - 2.6f * float(i), -1.5708f));
    return b;
}
npc::BeachCarSetup car_setup() {
    npc::BeachCarSetup S;
    S.mouth = kPark.mouth; S.into = kPark.into; S.length = kPark.length; S.bays = park_bays();
    const float y = kPark.mouth.y, R = 4.5f;
    for (float x = 1700.0f; x < 1935.0f; x += 10.0f) S.way_in.push_back(glm::vec3(x, y, 2683.5f));
    for (float a = 0.0f; a <= 90.1f; a += 15.0f) S.way_in.push_back(glm::vec3(1943.0f - R + R * std::sin(glm::radians(a)), y, 2679.0f + R * std::cos(glm::radians(a))));
    for (float a = 0.0f; a <= 90.1f; a += 15.0f) S.way_out.push_back(glm::vec3(1943.0f - R * (1.0f - std::cos(glm::radians(a))), y, 2676.0f + R * std::sin(glm::radians(a))));
    for (float x = 1930.0f; x > 1700.0f; x -= 10.0f) S.way_out.push_back(glm::vec3(x, y, 2680.5f));
    return S;
}
}  // namespace

TEST_CASE("the beach guests' cars: which bays a car can use, the turn in and the way backwards out", "[beach]") {
    int good = 0;
    for (const glm::vec4& b4 : park_bays()) {
        const glm::vec3 b(b4);
        if (!bc::usable(kPark, b)) continue;
        ++good;
        // in: from the aisle's line to the bay's middle, in steps a car can follow, never beyond the bay
        const std::vector<glm::vec3> in = bc::bay_in(kPark, b);
        CHECK(std::abs(bc::along(kPark, in.front()).y) < 0.01f);
        CHECK(glm::distance(in.back(), b) < 1e-3f);
        const float side = bc::along(kPark, b).y;
        for (size_t i = 1; i < in.size(); ++i) {
            CHECK(glm::distance(in[i - 1], in[i]) < 3.0f);
            CHECK(bc::along(kPark, in[i]).x >= bc::along(kPark, in[i - 1]).x - 1e-3f);      // (always further in)
            CHECK(std::abs(bc::along(kPark, in[i]).y) <= std::abs(side) + 1e-3f);
        }
        // out: it ends in the aisle, nearer the dead end than the bay but with a car's length of room before it
        const std::vector<glm::vec3> back = bc::bay_back(kPark, b);
        CHECK(glm::distance(back.front(), b) < 1e-3f);
        const glm::vec2 e = bc::along(kPark, back.back());
        CHECK(std::abs(e.y) < 2.0f);
        CHECK(e.x > bc::along(kPark, b).x + bc::kTurn);
        CHECK(e.x + 2.3f < kPark.length);
        // the doors: the driver's on the left, nobody's place inside the car
        const glm::vec3 d0 = bc::door(b, b4.w, 0), d1 = bc::door(b, b4.w, 1), d2 = bc::door(b, b4.w, 2);
        CHECK(glm::distance(d0, d1) > 2.0f);
        CHECK(glm::distance(d1, d2) > 0.5f);
        CHECK(std::abs(bc::along(kPark, bc::aisle_beside(kPark, d0)).y) < 1e-3f);
    }
    CHECK(good == 26);                 // (those residential.cpp keeps free of the quarter's own cars: 6 before the aisle ran on north)
    {   // (the bays above are the model's: street.col has as many)
        std::ifstream in(VIBE_SOURCE_DIR "/assets/places/shoreside/street.col");
        REQUIRE(in.good());
        std::string line; int n = 0;
        while (std::getline(in, line)) n += line.rfind("bay ", 0) == 0 ? 1 : 0;
        CHECK(n == int(park_bays().size()));
    }
    // a guest's car takes every second of them: never two side by side
    const std::vector<glm::vec4> all = park_bays();
    int guests = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        if (!bc::guest_bay(kPark, all, i)) continue;
        ++guests;
        CHECK(bc::usable(kPark, glm::vec3(all[i])));
        for (size_t j = 0; j < all.size(); ++j)
            if (j != i && bc::guest_bay(kPark, all, j)) CHECK(glm::distance(glm::vec3(all[i]), glm::vec3(all[j])) > 4.0f);
    }
    CHECK(guests == 14);
    CHECK(guests >= bd::kCars);        // (a bay for every guest's car)
    // who shares a car: three to a car, the first cars the day's, nobody in a car there is no bay for
    int in_car[bd::kCars] = {};
    for (int i = 0; i < bd::kDayGuests; ++i) if (const int c = bd::car_of(bd::Day, i); c >= 0) { REQUIRE(c < bd::kDayCars); ++in_car[c]; }
    for (int i = 0; i < bd::kEveningGuests; ++i) if (const int c = bd::car_of(bd::Evening, i); c >= 0) { REQUIRE(c >= bd::kDayCars); REQUIRE(c < bd::kCars); ++in_car[c]; }
    for (int c = 0; c < bd::kCars; ++c) CHECK(in_car[c] == bd::kCarSeats);
    CHECK(bd::car_of(bd::Evening, 0, bd::kDayCars) == -1);
    CHECK(bd::car_of(bd::Barman, 0) == -1);
}

TEST_CASE("the beach guests' cars: they stand in bays by day, drive off in the evening and come back in the morning - nobody vanishes at the car park", "[beach]") {
    npc::World w;
    REQUIRE(w.load_site_text(kFirst, glm::vec3(0.0f)));
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/places/beach/beach.nav", kAt));
    const npc::BeachCarSetup S = car_setup();
    w.set_beach_cars(S);
    w.populate(7, 0);
    REQUIRE(w.agent_count() <= npc::kMaxAgents);
    w.set_eyes({ kAt + glm::vec3(20.0f, 0.0f, 0.0f) });
    w.set_time_of_day(13.0f); w.set_fair_weather(1.0f);
    run(w, 5.0f);
    npc::World::BeachCount c = w.beach_count();
    CHECK(c.here == 2 + bd::kDayGuests);
    CHECK(c.cars == bd::kDayCars);               // (their people are on the sand: the cars stand in their bays)
    CHECK(c.cars_driving == 0);
    auto in_a_bay = [&](glm::vec3 p) { for (size_t i = 0; i < S.bays.size(); ++i) if (glm::distance(p, glm::vec3(S.bays[i])) < 0.4f && bc::guest_bay(kPark, S.bays, i)) return true; return false; };
    for (const npc::View& v : w.state()) if (v.kind == npc::Kind::Car && !v.hidden) CHECK(in_a_bay(v.pos));
    // the evening: the day's guests go - on foot to where they came from, or to their car and off in it. A person
    // leaves the world at the gate's node or at a car's door; a car only at the far end of the way out.
    const glm::vec3 town = kAt + glm::vec3(-65.5f, 25.6f, 0.0f);
    auto check_day = [&](float seconds, int& lost_people, int& lost_cars, int& found_cars, int& driving) {
        std::vector<npc::View> before = w.state();
        for (float t = 0.0f; t < seconds; t += 1.0f) {
            run(w, 1.0f);
            const std::vector<npc::View>& now = w.state();
            int moving = 0;
            for (size_t i = 0; i < now.size() && i < before.size(); ++i) {
                if (now[i].kind == npc::Kind::Car) {
                    if (!now[i].hidden && now[i].pose == npc::Pose::Drive) ++moving;
                    if (now[i].hidden && !before[i].hidden && glm::distance(before[i].pos, S.way_out.back()) > 6.0f) ++lost_cars;
                    if (!now[i].hidden && before[i].hidden && glm::distance(now[i].pos, S.way_in.front()) > 12.0f) ++found_cars;
                    continue;
                }
                if (!now[i].hidden || before[i].hidden || glm::distance(before[i].pos, town) < 6.0f) continue;
                bool at_car = false;
                for (const npc::View& o : now) if (o.kind == npc::Kind::Car && !o.hidden && glm::distance(o.pos, before[i].pos) < 3.0f) at_car = true;
                if (!at_car) ++lost_people;
            }
            driving = std::max(driving, moving);
            before = now;
        }
    };
    int lost_people = 0, lost_cars = 0, found_cars = 0, driving = 0;
    w.set_time_of_day(21.75f);
    check_day(900.0f, lost_people, lost_cars, found_cars, driving);
    CHECK(lost_people == 0); CHECK(lost_cars == 0); CHECK(found_cars == 0);
    CHECK(driving >= 1);
    c = w.beach_count();
    CHECK(c.here == 2 + bd::kEveningGuests);
    CHECK(c.away == 1 + bd::kDayGuests);
    CHECK(c.cars == bd::kEveningCars);           // (the day's cars are gone, the evening guests' stand there)
    // the night: all gone
    w.set_time_of_day(2.0f);
    check_day(900.0f, lost_people, lost_cars, found_cars, driving);
    c = w.beach_count();
    CHECK(c.here == 0); CHECK(c.cars == 0);
    CHECK(lost_people == 0); CHECK(lost_cars == 0);
    // the next day, with the player still on the sand: the cars come down the road and park, their people walk down
    driving = 0;
    w.set_time_of_day(12.5f);
    check_day(600.0f, lost_people, lost_cars, found_cars, driving);
    CHECK(found_cars == 0);                      // (a car comes into the world at the top of the road, nowhere else)
    CHECK(driving >= 1);
    c = w.beach_count();
    CHECK(c.cars == bd::kDayCars);
    CHECK(c.cars_driving == 0);
    CHECK(c.here == 2 + bd::kDayGuests);
    int parked = 0;
    for (const npc::View& v : w.state()) if (v.kind == npc::Kind::Car && !v.hidden) { CHECK(in_a_bay(v.pos)); ++parked; }
    CHECK(parked == bd::kDayCars);
}

// ---------------------------------------------------------------------------------------------------------
// THE BAR'S EVENING (engine/beach_party.h): the programme, one track into the next, the beat, the lights, the dance.
namespace bp = beachparty;

TEST_CASE("the beach bar's evening: the programme runs from the day's track through the set to closing", "[beach]") {
    CHECK(bp::kOpens == bd::kBarOpens); CHECK(bp::kCloses == bd::kBarCloses); CHECK(bp::kSetBegins == bd::kSetBegins);
    CHECK(bp::slot_at(3.0f) == bp::Off); CHECK(bp::slot_at(9.0f) == bp::Off);
    CHECK(bp::slot_at(12.0f) == bp::Day);
    CHECK(bp::slot_at(19.0f) == bp::Sunset);
    CHECK(bp::slot_at(20.0f) == bp::Tropical);
    CHECK(bp::slot_at(21.0f) == bp::Funk);
    CHECK(bp::slot_at(22.0f) == bp::House);
    CHECK(bp::slot_at(23.2f) == bp::Closing);
    CHECK(bp::slot_at(23.8f) == bp::Off);
    // no gap, no overlap; every slot once; the last hour is the slow one
    float at = bp::kOpens; int seen = 0;
    for (const bp::Span& s : bp::kProgramme) { CHECK(s.from == at); CHECK(s.to > s.from); at = s.to; seen |= 1 << int(s.slot); }
    CHECK(at == bp::kCloses); CHECK(seen == (1 << int(bp::kSlots)) - 1);
    CHECK(bp::level_of(bp::Day) < 0.5f);                       // quiet by day
    CHECK(bp::level_of(bp::Funk) > 2.0f * bp::level_of(bp::Day));
    CHECK(bp::level_of(bp::Closing) < bp::level_of(bp::House));
    CHECK(bp::energy_of(bp::Closing) < 0.5f); CHECK(bp::energy_of(bp::House) > 0.9f);
    // rain: no set on the open stage - the day's quiet track under the roof
    CHECK(bp::slot_in_weather(21.0f, 0.0f) == bp::Day);
    CHECK(bp::slot_in_weather(21.0f, 1.0f) == bp::Funk);
    CHECK(bp::slot_in_weather(2.0f, 0.0f) == bp::Off);
}

TEST_CASE("the beach bar's tracks: the index file names one for every slot, and each loops on a whole bar", "[beach]") {
    std::ifstream in(VIBE_SOURCE_DIR "/assets/music/beach_party.txt");
    REQUIRE(in.good());
    std::string line; int seen = 0; double bpms[bp::kSlots] = {};
    while (std::getline(in, line)) {
        bp::Track t;
        if (!bp::parse_track(line.c_str(), t)) continue;
        seen |= 1 << int(t.slot); bpms[t.slot] = t.true_bpm();
        CHECK(!t.title.empty());
        CHECK(t.seconds() >= 75.0); CHECK(t.seconds() <= 300.0);  // (the day's lounge track is ~220 s: 28 MB of PCM, held only near the bar)
        CHECK(std::abs(t.true_bpm() - double(t.bpm)) < 0.6);       // the samples have the tempo the index says
        CHECK(std::ifstream(std::string(VIBE_SOURCE_DIR "/assets/music/") + t.file, std::ios::binary).good());
        // the place in the loop follows the clock everybody shares, and wraps
        CHECK(bp::loop_pos(0.0, t) == 0);
        CHECK(bp::loop_pos(t.seconds() + 1.0, t) / uint64_t(t.rate / 100) == bp::loop_pos(1.0, t) / uint64_t(t.rate / 100));
        CHECK(bp::loop_pos(1.0e6, t) < t.loop);
    }
    CHECK(seen == (1 << int(bp::kSlots)) - 1);
    CHECK(std::abs(bpms[bp::House] - bpms[bp::Closing]) > 30.0);      // different kinds of music
    CHECK(bpms[bp::Funk] > bpms[bp::Sunset] + 20.0);
    bp::Track bad;
    CHECK(!bp::parse_track("# track day x.wav 100 8 0 100 24000 1 X", bad));
    CHECK(!bp::parse_track("track nonsense x.wav 100 8 0 100 24000 1 X", bad));
    CHECK(!bp::parse_track("track day x.wav 100 8 0 0 24000 1 X", bad));
}

TEST_CASE("the beach bar's beat and deck: beats count from the loop's start; one track fades into the next without a hole", "[beach]") {
    const bp::Beat b = bp::beat_at(1.25, 120.0);       // 2.5 beats
    CHECK(b.on); CHECK(std::abs(b.beats - 2.5) < 1e-9); CHECK(std::abs(b.phase - 0.5f) < 1e-5f); CHECK(b.in_bar == 2); CHECK(b.bar == 0);
    const bp::Beat c = bp::beat_at(4.0, 120.0);        // beat 8: the third bar's first
    CHECK(c.in_bar == 0); CHECK(c.bar == 2); CHECK(c.phase < 1e-5f); CHECK(c.bar_phase < 1e-5f);
    bp::Deck d;
    d.step(bp::Sunset, 0.016f);
    CHECK(d.fading); CHECK(d.lead() == bp::Sunset);            // from silence the new track leads at once
    for (int i = 0; i < 600; ++i) d.step(bp::Sunset, 0.016f);
    CHECK(!d.fading); CHECK(d.a == bp::Sunset); CHECK(d.gain_a() == 1.0f); CHECK(d.gain_b() == 0.0f);
    d.step(bp::Tropical, 0.016f);
    float min_power = 9.0f; bool led_a = false, led_b = false; float last_level = d.level();
    for (int i = 0; i < 2000 && d.fading; ++i) {
        const float p = d.gain_a() * d.gain_a() + d.gain_b() * d.gain_b();
        min_power = std::min(min_power, p);
        CHECK(p < 1.001f);
        CHECK(d.level() >= last_level - 1e-4f); last_level = d.level();         // (the louder track comes up, no dip)
        (d.lead() == bp::Sunset ? led_a : led_b) = true;
        CHECK(d.lowpass_a() >= 249.0f);
        d.step(bp::Funk, 0.016f);                              // (a new wish meanwhile waits for the change to end)
    }
    CHECK(min_power > 0.999f);                                 // equal power: no hole in the change
    CHECK(led_a); CHECK(led_b);
    CHECK(d.a == bp::Tropical);
    for (int i = 0; i < 800; ++i) d.step(bp::Off, 0.016f);
    CHECK(d.a == bp::Off); CHECK(d.gain_a() == 0.0f); CHECK(d.level() == 0.0f);
}

TEST_CASE("the beach bar's lights: up at sunset, out at closing, smooth - nothing strobes", "[beach]") {
    CHECK(bp::show_level(12.0f) == 0.0f); CHECK(bp::show_level(18.4f) == 0.0f);
    CHECK(bp::show_level(19.0f) > 0.0f); CHECK(bp::show_level(19.0f) < bp::show_level(19.6f));      // they come up gradually
    CHECK(bp::show_level(21.5f) > 0.99f);
    CHECK(bp::show_level(23.4f) < bp::show_level(21.5f)); CHECK(bp::show_level(23.4f) > 0.5f);
    CHECK(bp::show_level(23.76f) == 0.0f); CHECK(bp::show_level(2.0f) == 0.0f);
    CHECK(bp::fires_level(12.0f) == 0.0f); CHECK(bp::fires_level(21.0f) == 1.0f); CHECK(bp::fires_level(0.5f) == 0.0f);
    CHECK(bp::bar_open(21.0f)); CHECK(!bp::bar_open(23.8f)); CHECK(!bp::bar_open(4.0f));
    // through eight bars at 124 bpm, sixty frames a second: no lamp jumps in brightness or colour from frame to frame
    for (int s = bp::Sunset; s < bp::kSlots; ++s) {
        float worst = 0.0f, worst_aim = 0.0f, lo = 9.0f, hi = 0.0f;
        bp::Rgb last{}; bp::Aim last_aim{}; float last_p = 0.0f;
        const float e = bp::energy_of(bp::Slot(s));
        for (int f = 0; f <= 60 * 16; ++f) {
            const bp::Beat b = bp::beat_at(double(f) / 60.0, 124.0);
            const bp::Rgb c = bp::lamp_colour(bp::Slot(s), b, 1, 1);
            const float p = bp::pulse(b.phase, 0.72f);
            const bp::Aim a = bp::head_aim(1, 4, b.beats, e);
            CHECK(c.r >= 0.0f); CHECK(c.g >= 0.0f); CHECK(c.b >= 0.0f); CHECK(std::max({ c.r, c.g, c.b }) <= 1.001f);
            CHECK(a.tilt > 0.05f); CHECK(a.tilt < 1.25f);              // a head points down at the floor, never at the sky or flat into eyes
            if (f > 0) {
                worst = std::max({ worst, std::abs(c.r - last.r), std::abs(c.g - last.g), std::abs(c.b - last.b), std::abs(p - last_p) });
                worst_aim = std::max({ worst_aim, std::abs(a.pan - last_aim.pan), std::abs(a.tilt - last_aim.tilt) });
            }
            lo = std::min(lo, p); hi = std::max(hi, p);
            last = c; last_aim = a; last_p = p;
        }
        CHECK(worst < 0.12f);
        CHECK(worst_aim < 0.06f);
        CHECK(lo >= 0.72f - 1e-4f); CHECK(hi <= 1.0f + 1e-4f); CHECK(hi - lo > 0.1f);      // it breathes with the beat, it does not go dark
    }
    // the palettes differ between the kinds of music
    const bp::Rgb a = bp::palette(bp::Sunset, 0), b = bp::palette(bp::House, 0);
    CHECK(std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b) > 0.3f);
    // the ball's specks point down and outward, and move as it turns
    for (int i = 0; i < 10; ++i) {
        const bp::Dir d0 = bp::ball_speck(i, 10, 0.0f), d1 = bp::ball_speck(i, 10, 0.3f);
        CHECK(d0.y < -0.1f); CHECK(std::abs(d0.x * d0.x + d0.y * d0.y + d0.z * d0.z - 1.0f) < 1e-3f);
        CHECK(std::abs(d0.x - d1.x) + std::abs(d0.z - d1.z) > 0.01f);
    }
    for (double t = 0.0; t < 20.0; t += 0.37) {
        for (int g = 0; g < 4; ++g) { CHECK(bp::twinkle(g, t) > 0.3f); CHECK(bp::twinkle(g, t) <= 1.001f); }
        CHECK(bp::flicker(3u, t) > 0.5f); CHECK(bp::flicker(3u, t) < 1.3f);
        CHECK(std::abs(bp::flicker(3u, t) - bp::flicker(3u, t + 1.0 / 60.0)) < 0.08f);
    }
}

TEST_CASE("the beach bar's dance: on the beat, each person in a way of his own, within what a body does", "[beach]") {
    int moves = 0;
    for (uint32_t who = 0; who < 40; ++who) {
        float dip_lo = 9.0f, dip_hi = 0.0f, worst = 0.0f; bp::Dance last;
        for (int f = 0; f <= 60 * 8; ++f) {
            const bp::Dance d = bp::dance_pose(double(f) / 60.0 * 120.0 / 60.0, who, 1.0f);
            CHECK(d.dip >= 0.0f); CHECK(d.dip <= 0.36f);
            CHECK(std::abs(d.sway) <= 0.16f);                       // he stays on his own spot: the spots are a metre apart
            CHECK(std::abs(d.turn) <= 0.5f); CHECK(std::abs(d.twist) <= 0.65f);
            for (int h = 0; h < 2; ++h) {
                CHECK(d.hand[h][1] > 0.75f); CHECK(d.hand[h][1] < 1.36f);      // (no hand over the shoulders - about 1.42 m in the animator's model: 2026-12-09)
                CHECK(d.hand[h][2] < -0.08f);                       // hands before the body
                CHECK(std::abs(d.hand[h][0]) < 0.75f);
            }
            if (f > 0) worst = std::max({ worst, std::abs(d.dip - last.dip), std::abs(d.sway - last.sway), std::abs(d.hand[0][1] - last.hand[0][1]), std::abs(d.hand[1][1] - last.hand[1][1]) });
            dip_lo = std::min(dip_lo, d.dip); dip_hi = std::max(dip_hi, d.dip);
            last = d; moves |= 1 << d.move;
        }
        CHECK(dip_hi - dip_lo > 0.03f);        // he moves
        CHECK(worst < 0.09f);                  // ... and does not jerk
    }
    CHECK((moves & 0xF) != (moves & -moves));          // more than one way of dancing among forty people
    // periodic in the beat: within a phrase the same knees and hips four beats later
    const bp::Dance a = bp::dance_pose(5.3, 7u, 0.8f), b = bp::dance_pose(9.3, 7u, 0.8f);
    CHECK(std::abs(a.dip - b.dip) < 1e-3f); CHECK(std::abs(a.sway - b.sway) < 1e-3f);
    // two people differ
    const bp::Dance p = bp::dance_pose(5.2, 3u, 1.0f), q = bp::dance_pose(5.2, 4u, 1.0f);
    CHECK(std::abs(p.dip - q.dip) + std::abs(p.sway - q.sway) + std::abs(p.hand[0][1] - q.hand[0][1]) > 1e-3f);
    // the slow last hour is smaller than the height of the evening
    float big = 0.0f, small = 0.0f;
    for (int f = 0; f < 240; ++f) { big = std::max(big, bp::dance_pose(f / 30.0, 9u, 1.0f).dip); small = std::max(small, bp::dance_pose(f / 30.0, 9u, 0.35f).dip); }
    CHECK(small < big);
    // the DJ: hands on the decks, nodding
    for (int f = 0; f < 240; ++f) {
        const bp::Dance d = bp::dj_pose(f / 30.0, 1.0f);
        CHECK(d.hand[0][1] > 0.8f); CHECK(d.hand[1][1] < 1.9f); CHECK(d.hand[0][2] < -0.15f);
    }
}

TEST_CASE("the beach bar's crowd: it builds after sunset, peaks at half past nine, dances most then, thins to closing", "[beach]") {
    CHECK(bd::kEveningGuests >= 25); CHECK(bd::kEveningGuests + 2 <= 40);
    CHECK(bd::dance_share(17.0f) == 0.0f);
    CHECK(bd::dance_share(19.0f) > 0.0f); CHECK(bd::dance_share(19.0f) < bd::dance_share(21.5f));
    CHECK(bd::dance_share(21.5f) > 0.5f);
    CHECK(bd::dance_share(23.3f) < bd::dance_share(21.5f));
    CHECK(bd::dance_share(23.8f) == 0.0f);
    CHECK(bd::present(bd::Dj, 99u, 19.0f, 1.0f)); CHECK(!bd::present(bd::Dj, 99u, 17.0f, 1.0f));
    CHECK(!bd::present(bd::Dj, 99u, 21.0f, 0.0f));               // no set in the rain
    CHECK(evening(21.5f, 0.0f) < bd::kEveningGuests * 3 / 4);    // fewer in bad weather
    CHECK(evening(21.5f, 0.0f) > 0);
    // in the world: at the evening's height people stand on the dance floor (style 13), the DJ at his decks (14)
    npc::World w;
    REQUIRE(w.load_site_text(kFirst, glm::vec3(0.0f)));
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/places/beach/beach.nav", kAt));
    w.populate(7);
    REQUIRE(w.agent_count() <= npc::kMaxAgents);
    w.set_eyes({ kAt + glm::vec3(20.0f, 0.0f, 20.0f) });
    w.set_time_of_day(21.75f); w.set_fair_weather(1.0f);
    run(w, 420.0f);
    int dancing = 0, dj = 0, on_floor = 0;
    for (const npc::View& v : w.state()) {
        if (v.hidden || v.kind != npc::Kind::Person || v.pose != npc::Pose::Stand) continue;
        if (v.style == 14) ++dj;
        if (v.style == 13) {
            ++dancing;
            const glm::vec3 l = v.pos - kAt;
            if ((l.x > 9.6f && l.x < 15.3f && l.z > 28.4f && l.z < 34.8f) || (l.x > 3.7f && l.x < 9.9f && l.z > 28.5f && l.z < 30.5f)) ++on_floor;
        }
    }
    CHECK(dj == 1);
    CHECK(dancing >= 6);
    CHECK(on_floor == dancing);
    // in the rain nobody dances
    w.set_fair_weather(0.0f);
    run(w, 400.0f);
    dancing = 0; dj = 0;
    for (const npc::View& v : w.state()) if (!v.hidden && v.kind == npc::Kind::Person && v.pose == npc::Pose::Stand) { dancing += v.style == 13; dj += v.style == 14; }
    CHECK(dancing == 0); CHECK(dj == 0);
}

TEST_CASE("a beach guest on the way home: street clothes off the sand or after dusk, changed only out of sight, never back and forth", "[beach][dress]") {
    // (2026-12-11, agent "dress": engine/beach_dress.h - she walked home on the boardwalk after nine at night in her bikini)
    namespace bw = beachdress;
    const float sx = (beach::kSandBox[0] + beach::kSandBox[2]) * 0.5f, sz = (beach::kSandBox[1] + beach::kSandBox[3]) * 0.5f;     // (the sand's middle)
    const float ox = beach::kSandBox[0] - 30.0f;                                                                                    // (the bluff's top, the way home)
    auto hold = [](bw::State& s, float x, float z, float h, bool unseen, float secs) { bool r = s.street; for (float t = 0.0f; t < secs; t += 0.1f) r = bw::step(s, x, z, h, unseen, 0.1f); return r; };
    // first seen: dressed for where and when he is
    bw::State s;
    bw::start(s, sx, sz, 14.0f); CHECK_FALSE(s.street);
    bw::start(s, ox, sz, 14.0f); CHECK(s.street);
    bw::start(s, sx, sz, 21.5f); CHECK(s.street);              // (on the sand at night)
    // by day on the sand: beachwear, whatever the eye
    bw::start(s, sx, sz, 14.0f);
    CHECK_FALSE(hold(s, sx, sz, 14.0f, true, 60.0f));
    // she walks off the sand onto the boardwalk in plain sight, near: no change while seen ...
    CHECK_FALSE(hold(s, ox, sz, 14.0f, false, 120.0f));
    // ... the moment she is out of sight (or beyond kFar - the caller's) she changes
    CHECK(hold(s, ox, sz, 14.0f, true, 2.0f));
    // the line along the edge: a step back onto the rim of the sand changes nothing (two lines) ...
    CHECK(hold(s, beach::kSandBox[0] + 1.0f, sz, 14.0f, true, 60.0f));
    // ... and walking well back onto the sand by day: beachwear again, but not before the hold since the last change
    bw::State t; bw::start(t, ox, sz, 14.0f);
    CHECK(hold(t, sx, sz, 14.0f, true, bw::kHold * 0.5f));     // (changed a moment ago: holds)
    CHECK_FALSE(hold(t, sx, sz, 14.0f, true, bw::kHold));      // (then back in beachwear on the sand)
    // after dusk on the sand: street clothes once unseen, and they stay on through the night wherever she walks
    bw::State n; bw::start(n, sx, sz, 19.0f);
    CHECK_FALSE(hold(n, sx, sz, 19.9f, true, 60.0f));
    CHECK(hold(n, sx, sz, 20.5f, true, 2.0f));
    CHECK(hold(n, sx, sz, 21.0f, true, 600.0f));
    CHECK(hold(n, ox, sz, 21.0f, true, 600.0f));
    // NO BACK AND FORTH: a wish that flips faster than kSettle, or while seen, never changes her
    bw::State f; bw::start(f, sx, sz, 14.0f);
    int changes = 0; bool was = f.street;
    for (int i = 0; i < 2000; ++i) {
        const float x = (i / 7) % 2 ? ox : sx;                  // (on and off the sand every 0.7 s)
        bw::step(f, x, sz, 14.0f, (i % 3) != 0, 0.1f);
        changes += f.street != was; was = f.street;
    }
    CHECK(changes <= 2000 * 0.1f / bw::kHold + 1);
    CHECK(bw::dark(23.0f)); CHECK(bw::dark(3.0f)); CHECK_FALSE(bw::dark(12.0f));
}
