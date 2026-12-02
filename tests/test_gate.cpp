// The gates' barriers (npc/gate.h): one boom, and the lock of two (the airbase's scanner).
#include <catch2/catch_test_macros.hpp>

#include "npc/gate.h"

using namespace vibe::npc;

namespace {
// a car on the lane (it runs along +z from the origin's far side), its middle at z, at speed v
void car(VehicleSpace& V, uint32_t i, float z, float v) {
    V.put(vs_box(vs_key(VSys::Commute, i), glm::vec3(0.0f, 0.0f, z), 3.14159265f, 2.3f, 1.0f, v, 0));
}
GateBarrier boom(float z) { GateBarrier b; b.at = glm::vec2(0.0f, z); b.dir = glm::vec2(0.0f, 1.0f); return b; }
void run(GateBarrier& b, const VehicleSpace& V, float secs, bool lock = true) {
    for (float t = 0.0f; t < secs; t += 0.05f) gate_step(b, gate_look(b, V), lock, 0.05f);
}
}  // namespace

TEST_CASE("a boom stays down until a car stands before it, checks it, rises, and falls behind it", "[gate]") {
    VehicleSpace V;
    GateBarrier b = boom(0.0f);
    run(b, V, 5.0f);
    CHECK(b.st == GateBarrier::Down);
    car(V, 1, -20.0f, 8.0f);                 // far off
    run(b, V, 3.0f);
    CHECK(b.st == GateBarrier::Down);
    car(V, 1, -6.0f, 6.0f);                  // near, still rolling: not checked yet
    run(b, V, 3.0f);
    CHECK(b.st == GateBarrier::Down);
    car(V, 1, -5.0f, 0.0f);                  // it stands, its nose 2.7 m before the boom
    run(b, V, 1.0f);
    CHECK(b.st == GateBarrier::Check);
    CHECK(b.blocks());
    run(b, V, 1.2f);
    CHECK(b.st == GateBarrier::Rising);
    run(b, V, 1.5f);
    CHECK(b.st == GateBarrier::Up);
    CHECK_FALSE(b.blocks());
    car(V, 1, 0.0f, 3.0f);                   // under it
    run(b, V, 1.0f);
    CHECK(b.st == GateBarrier::Up);
    car(V, 1, 6.0f, 3.0f);                   // through
    run(b, V, 0.2f);
    CHECK(b.st == GateBarrier::Falling);
    run(b, V, 1.5f);
    CHECK(b.st == GateBarrier::Down);
}

TEST_CASE("a boom does not come down on a car, and a car that drives off is not waited for", "[gate]") {
    VehicleSpace V;
    GateBarrier b = boom(0.0f);
    car(V, 1, -5.0f, 0.0f);
    run(b, V, 4.0f);
    REQUIRE(b.st == GateBarrier::Up);
    car(V, 1, 0.0f, 3.0f);
    run(b, V, 0.2f);
    car(V, 1, 6.0f, 3.0f);
    car(V, 2, -5.0f, 0.0f);                  // the next one stands there already: it is checked by itself
    run(b, V, 0.3f);
    CHECK(b.st == GateBarrier::Falling);
    car(V, 2, 0.0f, 2.0f);                   // ... but it rolls under the falling boom
    run(b, V, 0.1f);
    CHECK(b.st == GateBarrier::Rising);
    V.drop(vs_key(VSys::Commute, 2));
    V.drop(vs_key(VSys::Commute, 1));
    run(b, V, 6.0f);
    CHECK(b.st == GateBarrier::Down);
    // one that is being checked turns away
    car(V, 3, -5.0f, 0.0f);
    run(b, V, 0.5f);
    CHECK(b.st == GateBarrier::Check);
    V.drop(vs_key(VSys::Commute, 3));
    run(b, V, 0.2f);
    CHECK(b.st == GateBarrier::Down);
}

TEST_CASE("a car park's boom stays up for the next car that is waiting", "[gate]") {
    VehicleSpace V;
    GateBarrier b = boom(0.0f);
    b.tailgate = true;
    car(V, 1, -5.0f, 0.0f);
    run(b, V, 4.0f);
    REQUIRE(b.st == GateBarrier::Up);
    car(V, 1, 0.0f, 3.0f);
    run(b, V, 0.2f);
    car(V, 1, 6.0f, 3.0f);
    car(V, 2, -8.0f, 2.0f);
    run(b, V, 1.0f);
    CHECK(b.st == GateBarrier::Up);
}

TEST_CASE("a lock holds one car between two booms that are both down while it is scanned", "[gate]") {
    VehicleSpace V;
    GateBarrier a = boom(0.0f), b = boom(15.0f);
    a.need_clear = true; a.beyond = 15.0f; a.check_s = 1.0f;
    b.check_s = 5.0f;
    auto step = [&](float secs) {
        for (float t = 0.0f; t < secs; t += 0.05f) {
            const bool a_down = a.st == GateBarrier::Down, b_down = b.st == GateBarrier::Down;
            gate_step(a, gate_look(a, V), b_down, 0.05f);
            gate_step(b, gate_look(b, V), a_down, 0.05f);
        }
    };
    car(V, 1, -5.0f, 0.0f);
    step(3.0f);
    REQUIRE(a.st == GateBarrier::Up);
    CHECK(b.st == GateBarrier::Down);
    car(V, 1, 0.0f, 3.0f);                   // under the first boom
    step(0.2f);
    car(V, 1, 10.0f, 0.0f);                  // in the bay, standing before the second boom
    car(V, 2, -5.0f, 0.0f);                  // the next one arrives at the first
    step(0.5f);
    CHECK(b.st == GateBarrier::Down);         // (the first boom is still coming down)
    step(1.5f);
    CHECK(a.st == GateBarrier::Down);         // ... and stays down: somebody is in the bay
    CHECK(b.st == GateBarrier::Check);
    step(2.0f);
    CHECK(a.st == GateBarrier::Down);
    CHECK(b.st == GateBarrier::Check);        // (the scan takes 5 s)
    step(4.5f);
    CHECK(b.st == GateBarrier::Up);
    CHECK(a.st == GateBarrier::Down);
    car(V, 1, 15.0f, 3.0f);                  // under the second
    step(0.2f);
    car(V, 1, 30.0f, 5.0f);                  // out of the bay
    step(2.5f);
    CHECK(b.st == GateBarrier::Down);
    CHECK(a.blocks() == (a.st != GateBarrier::Rising && a.st != GateBarrier::Up));
    step(2.0f);
    CHECK(a.green());                         // now the second car is let in
}
