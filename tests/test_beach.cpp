// Shoreside's beach: the day's rule for its people (npc/beach_day.h), the place's numbers against the
// level file (engine/beach.h, assets/world/home.places), and its people in the NPC world: there by day,
// at the bar in the evening, nobody at night; nobody vanishes on the sand.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

#include "engine/beach.h"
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

// ---- THE GUESTS' CARS (second pass, 2026-12-06): npc/beach_cars.h, npc/npc_beach.cpp
namespace {
namespace bc = vibe::npc::beachcars;
// Shoreside's car park as engine/residential.h has it (the aisle north off the north street, a dead end 23 m on)
const bc::Park kPark{ glm::vec3(1943.0f, 48.56f, 2679.0f), glm::vec2(0.0f, -1.0f), 23.0f };
std::vector<glm::vec4> park_bays() {          // (assets/residential/street.col: eight east of the aisle, seven west)
    std::vector<glm::vec4> b;
    for (int i = 0; i < 8; ++i) b.push_back(glm::vec4(1948.6f, 48.56f, 2675.7f - 2.6f * float(i), 1.5708f));
    for (int i = 0; i < 7; ++i) b.push_back(glm::vec4(1937.4f, 48.56f, 2673.3f - 2.6f * float(i), -1.5708f));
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
    CHECK(good == bd::kCars);          // (the six that residential.cpp keeps free of the quarter's own cars)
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
    CHECK(guests == 4);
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
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/beach/beach.nav", kAt));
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
    w.set_time_of_day(20.0f);
    check_day(900.0f, lost_people, lost_cars, found_cars, driving);
    CHECK(lost_people == 0); CHECK(lost_cars == 0); CHECK(found_cars == 0);
    CHECK(driving >= 1);
    c = w.beach_count();
    CHECK(c.here == 1 + bd::kEveningGuests);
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
