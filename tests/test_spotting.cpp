// THE PLANE SPOTTERS' VIEWPOINT (engine/spotting.h): the caravan's counter, the purchase, the package that holds it.
#include "engine/place_package.h"
#include "engine/spotting.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace vibe;

TEST_CASE("spotting: the counter is in reach only before the hatch", "[spotting]") {
    const glm::vec3 at = spotting::kAt;
    const glm::vec2 c(at.x + spotting::kCounter.x, at.z + spotting::kCounter.y);
    REQUIRE(spotting::at_counter(c, at));
    REQUIRE(spotting::at_counter(c + glm::vec2(spotting::kReach * 0.9f, 0.0f), at));
    REQUIRE_FALSE(spotting::at_counter(c + glm::vec2(spotting::kReach * 1.1f, 0.0f), at));
    REQUIRE_FALSE(spotting::at_counter(glm::vec2(at.x + spotting::kBays[0].x, at.z + spotting::kBays[0].y), at));      // (the parking is not the counter)
}

TEST_CASE("spotting: a purchase takes its price, or nothing when the cash is short", "[spotting]") {
    long long cash = 20;
    REQUIRE(spotting::buy(0, cash));
    REQUIRE(cash == 20 - spotting::kMenu[0].price);
    long long poor = spotting::kMenu[3].price - 1;
    REQUIRE_FALSE(spotting::buy(3, poor));
    REQUIRE(poor == spotting::kMenu[3].price - 1);
    long long c2 = 100;
    REQUIRE(spotting::buy(spotting::kMenuN + 1, c2));            // (the index wraps round the menu)
    REQUIRE(c2 == 100 - spotting::kMenu[1].price);
    for (int k = 0; k < spotting::kMenuN; ++k) REQUIRE(spotting::kMenu[k].price > 0);
}

TEST_CASE("spotting: the package is there and its people, its caravan and its bays are where the code thinks", "[spotting][package]") {
    place_package::Package p;
    std::string err;
    const char* roots[] = { "assets/places/spotting", "../assets/places/spotting", "../../assets/places/spotting" };
    bool ok = false;
    for (const char* r : roots) if (place_package::load(r, p, &err)) { ok = true; break; }
    INFO(err);
    REQUIRE(ok);
    REQUIRE(p.id == spotting::kId);
    // the nav: a vendor, spotters, and the counter's places where engine/spotting.h has the counter
    std::ifstream f(p.root + "/spotting.nav");
    REQUIRE(f);
    std::string line; int vendor = 0, spotters = 0, counter = 0; bool counter_mid = false;
    while (std::getline(f, line)) {
        std::istringstream ls(line); std::string kw, kind; float x, y, z;
        if (!(ls >> kw) || kw != "spot" || !(ls >> kind >> x >> y >> z)) continue;
        if (kind == "vendor") ++vendor;
        if (kind == "spotter" || kind == "spotter_hi") ++spotters;
        if (kind == "counter") { ++counter; if (std::abs(x - spotting::kCounter.x) < 0.05f && std::abs(z - spotting::kCounter.y) < 0.05f) counter_mid = true; }
    }
    REQUIRE(vendor == 1);
    REQUIRE(spotters >= 8);
    REQUIRE(counter == 3);
    REQUIRE(counter_mid);
    // the level-file block: its `at` is the header's
    const std::string lv = place_package::level_text(p);
    REQUIRE(lv.find("place spotting") != std::string::npos);
    REQUIRE(lv.find("at 1069.0 98.00 -181.0") != std::string::npos);
}
