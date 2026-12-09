// ANOTHER ROUTE OUT OF A LONG QUEUE (npc/queue_reroute.h, 2026-12-09): when a car in a queue looks for another route,
// and when it takes it - only a detour quicker than the wait, never one of more than eight minutes, three at most.
#include <catch2/catch_test_macros.hpp>

#include "npc/queue_reroute.h"

using namespace vibe;

TEST_CASE("reroute: a car looks after standing 25 s (its patience), or crawling behind a long queue", "[reroute]") {
    npc::RerouteSeen s;
    s.stood = 10.0f;
    REQUIRE_FALSE(npc::reroute_look(s));
    s.stood = 25.0f;
    REQUIRE(npc::reroute_look(s));
    s.patience = 1.6f;                                 // a patient driver waits longer
    REQUIRE_FALSE(npc::reroute_look(s));
    s.stood = 0.0f; s.slow = 70.0f; s.queue = 8;       // it creeps behind eight cars
    REQUIRE(npc::reroute_look(s));
    s.queue = 3;                                       // ... behind three it waits
    REQUIRE_FALSE(npc::reroute_look(s));
    s.stood = 100.0f; s.tries = npc::kRerouteTries;    // three new routes on this trip already
    REQUIRE_FALSE(npc::reroute_look(s));
}

TEST_CASE("reroute: the other route is taken only when it is the quicker", "[reroute]") {
    npc::RerouteSeen s;
    s.stood = 30.0f; s.queue = 10; s.per_car = 8.0f; s.head_moves = true;      // the queue: 80 s
    s.detour_s = -1.0f;
    REQUIRE_FALSE(npc::reroute_take(s));               // no other route
    s.detour_s = 60.0f;
    REQUIRE(npc::reroute_take(s));                     // a minute more beats 80 s of queue
    s.detour_s = 120.0f;
    REQUIRE_FALSE(npc::reroute_take(s));               // two minutes more does not
    s.head_moves = false;                              // ... unless nobody at its head moves: at least as long again + a minute
    s.stood = 90.0f;
    REQUIRE(npc::reroute_wait(s) >= 150.0f);
    REQUIRE(npc::reroute_take(s));
    s.detour_s = npc::kRerouteMax + 1.0f; s.stood = 1000.0f;
    REQUIRE_FALSE(npc::reroute_take(s));               // never a detour of more than eight minutes
}
