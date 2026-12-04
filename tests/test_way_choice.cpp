// THE CHOICE AT A BLOCKAGE (npc/way_choice.h): every way out weighed in seconds, with the vehicle's own size and
// turning circle - round it right or left, wait, back up and come again, turn round, another route.
#include <catch2/catch_test_macros.hpp>

#include "npc/way_choice.h"

using namespace vibe;
using npc::Way;

namespace {
npc::WayIn car_at_hole() {
    npc::WayIn in;                      // a car, a hole 4 m wide in the middle of its own lane, 12 m before its nose
    in.thing_off = 0.0f; in.thing_hw = 2.0f; in.thing_len = 4.0f; in.room_ahead = 12.0f;
    in.reach_right = 3.0f; in.reach_left = 5.7f; in.paved_right = 1.9f; in.paved_left = 5.7f;
    return in;
}
npc::WayIn lorry_at_hole() {
    npc::WayIn in = car_at_hole();
    in.hl = 3.2f; in.hw = 1.25f; in.min_radius = 7.6f;
    return in;
}
}  // namespace

TEST_CASE("way choice: a quiet road - round the hole over the free lane, at once, nobody waits or turns", "[way]") {
    const npc::WayOut o = npc::way_choose(car_at_hole());
    REQUIRE(o.best == Way::RoundLeft);                   // (the other lane is asphalt and free; the verge is too narrow)
    REQUIRE(o.of(Way::RoundLeft).ok);
    REQUIRE(o.of(Way::RoundLeft).cost < 12.0f);          // (a few seconds lost)
    REQUIRE_FALSE(o.of(Way::RoundRight).ok);
    REQUIRE_FALSE(o.of(Way::Wait).ok);                   // (nobody waits for a hole to go away)
    REQUIRE_FALSE(o.of(Way::UTurn).ok);                  // (nowhere it was told to go)
    REQUIRE_FALSE(o.of(Way::BackUp).ok);
}

TEST_CASE("way choice: something comes down the other lane - the verge when it is wide enough, else the gap is waited for", "[way]") {
    npc::WayIn in = car_at_hole();
    in.oncoming_s = 3.0f;
    const npc::WayOut narrow = npc::way_choose(in);
    REQUIRE(narrow.best == Way::RoundLeft);              // (still the only side - after the gap)
    REQUIRE(narrow.of(Way::RoundLeft).cost > npc::way_choose(car_at_hole()).of(Way::RoundLeft).cost + 5.0f);
    in.reach_right = 7.0f;                               // (a wide verge and grass on its own side)
    const npc::WayOut wide = npc::way_choose(in);
    REQUIRE(wide.of(Way::RoundRight).ok);
    REQUIRE(wide.best == Way::RoundRight);
    // nothing coming: the asphalt of the other lane is the quicker of the two
    in.oncoming_s = 1e9f;
    REQUIRE(npc::way_choose(in).best == Way::RoundLeft);
}

TEST_CASE("way choice: by the vehicle's own size and circle - where a car gets round, a lorry does not, and a bus does not turn", "[way]") {
    npc::WayIn car = car_at_hole(), lorry = lorry_at_hole();
    car.reach_left = lorry.reach_left = 4.6f;            // (a wall 4.6 m left of its line)
    REQUIRE(npc::way_choose(car).best == Way::RoundLeft);
    const npc::WayOut lo = npc::way_choose(lorry);
    REQUIRE_FALSE(lo.of(Way::RoundLeft).ok);
    REQUIRE(lo.best == Way::Count);                      // (no way out at all: it stands, and says so)
    // the way out to the side is longer on a wider circle
    REQUIRE(npc::way_swing(3.5f, 7.6f / 0.88f) > npc::way_swing(3.5f, 3.95f / 0.88f) + 3.0f);
    // room enough: the lorry goes round too, but it costs it more
    car.reach_left = lorry.reach_left = 5.7f;
    REQUIRE(npc::way_choose(lorry).best == Way::RoundLeft);
    REQUIRE(npc::way_choose(lorry).of(Way::RoundLeft).cost > npc::way_choose(car).of(Way::RoundLeft).cost);
    // closed for good: a car turns round in a two-lane road, a bus (11 m) cannot - it takes another route when there is one
    npc::WayIn c2 = car_at_hole(); c2.closed = true; c2.turn_detour = 60.0f;
    REQUIRE(npc::way_choose(c2).best == Way::UTurn);
    npc::WayIn bus = c2; bus.hl = 5.5f; bus.hw = 1.25f; bus.min_radius = 10.0f;
    REQUIRE_FALSE(npc::way_choose(bus).of(Way::UTurn).ok);
    REQUIRE(npc::way_choose(bus).best == Way::Count);
    bus.route_detour = 150.0f;
    REQUIRE(npc::way_choose(bus).best == Way::Reroute);
    // ... and a car with a junction before the place takes the other route when that is quicker than turning
    c2.route_detour = 25.0f;
    REQUIRE(npc::way_choose(c2).best == Way::Reroute);
    c2.route_detour = 400.0f;
    REQUIRE(npc::way_choose(c2).best == Way::UTurn);
}

TEST_CASE("way choice: too near the thing to swing out - it backs up first when nobody is behind it", "[way]") {
    npc::WayIn in = car_at_hole();
    in.room_ahead = 2.0f;
    const npc::WayOut o = npc::way_choose(in);
    REQUIRE(o.best == Way::BackUp);
    REQUIRE_FALSE(o.of(Way::RoundLeft).ok);
    REQUIRE(o.of(Way::BackUp).cost > npc::way_choose(car_at_hole()).of(Way::RoundLeft).cost);
    in.behind = true;
    const npc::WayOut boxed = npc::way_choose(in);
    REQUIRE_FALSE(boxed.of(Way::BackUp).ok);
    REQUIRE(boxed.best == Way::Count);
    in.turn_detour = 30.0f;
    REQUIRE(npc::way_choose(in).best == Way::UTurn);
}

TEST_CASE("way choice: further back - the queue at a busy passage against another route, by the time each costs", "[way]") {
    npc::WayIn in;
    in.reach_right = in.reach_left = 0.0f;               // (it is not at the thing: the ways round it are the queue's)
    in.contraflow = true; in.per_car = 8.0f; in.queue_moves = true;
    in.queue_ahead = 12; in.route_detour = 40.0f;
    npc::WayOut o = npc::way_choose(in);
    REQUIRE(o.of(Way::Wait).ok);
    REQUIRE(o.of(Way::Wait).cost == 96.0f);
    REQUIRE(o.best == Way::Reroute);
    in.queue_ahead = 3;                                  // (three cars before it: quicker to wait)
    REQUIRE(npc::way_choose(in).best == Way::Wait);
    in.queue_ahead = 12; in.route_detour = 300.0f;       // (the other way is five minutes longer)
    REQUIRE(npc::way_choose(in).best == Way::Wait);
    in.queue_moves = false; in.route_detour = 300.0f;    // (nobody gets through: it does not wait for that)
    REQUIRE(npc::way_choose(in).best == Way::Reroute);
    in.route_detour = -1.0f;
    REQUIRE(npc::way_choose(in).best == Way::Count);
}

TEST_CASE("way choice: at a contraflow its side's wait is part of the price; ways that failed here cost more each time", "[way]") {
    npc::WayIn in = car_at_hole();
    in.contraflow = true; in.passage_wait = 30.0f; in.thing_hw = 3.8f; in.reach_right = 9.0f; in.reach_left = 4.0f;
    const npc::WayOut o = npc::way_choose(in);
    REQUIRE(o.best == Way::RoundRight);                  // (the hole takes the road: over the verge on its own side)
    REQUIRE(o.of(Way::RoundRight).cost > 30.0f);
    in.failed = 3; in.turn_detour = 20.0f;               // (three ways given up here: turning round is now the cheaper)
    REQUIRE(npc::way_choose(in).best == Way::UTurn);
}
