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

// THE AIRBASE'S STAFF LANE (2026-12-07): a queue of cars driven through a gate - each one keeps 2 m behind the one
// ahead, stops 0.5 m before a boom that is down, pulls away at 2 m/s2 and brakes at 3 - for five minutes; how many
// came out under the last boom. The scanner's lock (1.2 s + 5 s, a 16 m bay) against one boom with a badge check.
namespace {
int queue_through(std::vector<GateBarrier>& bars, float secs) {
    VehicleSpace V;
    struct C { float z, v; };
    std::vector<C> cars;
    for (int i = 0; i < 60; ++i) cars.push_back({ -8.0f - 6.8f * float(i), 0.0f });
    const float hl = 2.3f, dt = 0.05f;
    for (float t = 0.0f; t < secs; t += dt) {
        for (size_t i = 0; i < cars.size(); ++i) {
            C& c = cars[i];
            const float nose = c.z + hl;
            float lim = 1e9f;
            for (const GateBarrier& b : bars) if (b.blocks() && nose < b.at.y - 0.3f) lim = std::min(lim, b.at.y - 0.5f);
            if (i > 0) lim = std::min(lim, cars[i - 1].z - hl - 2.0f);
            const float room = lim - nose;
            c.v = (room - 0.1f < c.v * c.v / 6.0f) ? std::max(0.0f, c.v - 3.0f * dt) : std::min(6.0f, c.v + 2.0f * dt);
            c.z += c.v * dt;
            if (c.z + hl > lim) { c.z = lim - hl; c.v = 0.0f; }
            V.put(vs_box(vs_key(VSys::Commute, uint32_t(i + 1)), glm::vec3(0.0f, 0.0f, c.z), 3.14159265f, hl, 1.0f, c.v, 0));
        }
        std::vector<bool> down(bars.size());
        for (size_t k = 0; k < bars.size(); ++k) down[k] = bars[k].st == GateBarrier::Down;
        for (GateBarrier& b : bars) gate_step(b, gate_look(b, V), b.after < 0 || down[size_t(b.after)], dt);
    }
    return bars.back().through;
}
}  // namespace

TEST_CASE("the airbase's staff lane lets a queue through half as fast again as the scanner", "[gate]") {
    std::vector<GateBarrier> lock(2);
    lock[0] = boom(0.0f); lock[1] = boom(16.0f);
    lock[0].need_clear = true; lock[0].beyond = 15.5f; lock[0].check_s = 1.2f; lock[0].after = 1;
    lock[1].check_s = 5.0f; lock[1].after = 0;
    std::vector<GateBarrier> staff(1, boom(0.0f));
    staff[0].check_s = 3.5f;                       // (engine/airfield.h kStaffCheckS)
    const int n_lock = queue_through(lock, 300.0f), n_staff = queue_through(staff, 300.0f);
    INFO("in five minutes: the scanner " << n_lock << " cars, the staff lane " << n_staff);
    CHECK(n_lock >= 12);
    CHECK(n_lock <= 24);
    CHECK(n_staff >= n_lock * 3 / 2);
}

TEST_CASE("a way out's boom with a short check stays up for a stream of cars", "[gate]") {
    std::vector<GateBarrier> out(1, boom(0.0f));
    out[0].check_s = kGateOutCheckS; out[0].tailgate = true;
    std::vector<GateBarrier> old(1, boom(0.0f));
    old[0].check_s = 1.5f;
    const int n_out = queue_through(out, 120.0f), n_old = queue_through(old, 120.0f);
    INFO("in two minutes: " << n_out << " cars out (was " << n_old << ")");
    CHECK(n_out >= n_old * 2);
}
