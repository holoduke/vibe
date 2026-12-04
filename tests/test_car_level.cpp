// Which ground an NPC car is drawn on where a deck lies over the land (npc/car_level.h).
#include <catch2/catch_test_macros.hpp>

#include "npc/car_level.h"

using namespace vibe;

TEST_CASE("level: at the foot of a flyover the car is on the deck, not in the ramp", "[level]") {
    // (measured at the interchange, line 6: the lane 77.43, the deck 77.42, the land beneath 75.16 - the old rule
    //  took the land because it is within 2.5 m)
    CHECK(npc::car_level(77.43f, 75.16f, true, 77.42f) == 77.42f);
    // a ramp's sheet 0.3 m over its shelf (line 4: 70.76, 70.80, 70.49)
    CHECK(npc::car_level(70.76f, 70.49f, true, 70.80f) == 70.80f);
    // high on the flyover: the land is far below
    CHECK(npc::car_level(82.0f, 70.0f, true, 81.9f) == 81.9f);
    // on the road UNDER a flyover: the deck is far above, the land is the road
    CHECK(npc::car_level(70.0f, 70.1f, true, 77.0f) == 70.1f);
    CHECK(npc::car_level(70.0f, 70.1f, false, 0.0f) == 70.1f);
    // neither fits (a bridge the ground search answers for a car under it): its own height
    CHECK(npc::car_level(60.0f, 66.0f, false, 0.0f) == 60.0f);
    CHECK(npc::car_level(60.0f, 66.0f, true, 70.0f) == 60.0f);
    // rising through it: no leap where the deck comes to 2.5 m over the land
    float last = npc::car_level(70.0f, 70.0f, true, 70.0f);
    for (float s = 0.0f; s <= 60.0f; s += 0.5f) {
        const float deck = 70.0f + 0.08f * s;
        const float y = npc::car_level(deck + 0.05f, 70.0f, true, deck);
        CHECK(std::abs(y - last) < 0.06f);
        last = y;
    }
}
