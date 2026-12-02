// The traffic centre (src/npc/traffic_centre.h): a T junction with a main stream and a side stream.
#include <catch2/catch_test_macros.hpp>

#include "npc/traffic_centre.h"
#include "npc/vehicle_space.h"

using namespace vibe;
using npc::TcApproach;
using npc::TcJunction;
using npc::TrafficCentre;
using npc::VehicleSpace;
using npc::VSys;

namespace {
// The main road along +z through (0, 0), its stop line at z = -18; the side road along +x, its stop line at x = -11.
TrafficCentre centre() {
    TrafficCentre C;
    TcJunction J; J.name = "test"; J.centre = glm::vec2(0.0f);
    TcApproach m; m.name = "main"; m.stop = glm::vec2(0.0f, -18.0f); m.dir = glm::vec2(0.0f, 1.0f); m.phase = 0;
    TcApproach s; s.name = "side"; s.stop = glm::vec2(-11.0f, 0.0f); s.dir = glm::vec2(1.0f, 0.0f); s.phase = 1;
    J.app = { m, s };
    C.add(J);
    return C;
}
// yaw: forward (sin, -cos). Along +z: pi; along +x: pi / 2.
npc::VBox on_main(uint32_t i, float z, float v, uint8_t flags = 0) { return npc::vs_box(npc::vs_key(VSys::Commute, i), glm::vec3(0.0f, 0.0f, z), 3.14159265f, 2.35f, 1.0f, v, flags); }
npc::VBox on_side(uint32_t i, float x, float v) { return npc::vs_box(npc::vs_key(VSys::Commute, i), glm::vec3(x, 0.0f, 0.0f), 1.5707963f, 2.35f, 1.0f, v); }
void run(TrafficCentre& C, const VehicleSpace& V, float seconds) { for (float t = 0.0f; t < seconds; t += 0.1f) C.tick(0.1f, V); }
}  // namespace

TEST_CASE("nobody waits: the main stream rests on green", "[traffic_centre]") {
    TrafficCentre C = centre();
    VehicleSpace V;
    run(C, V, 120.0f);
    REQUIRE(C.light(0, 0) == 0);
    REQUIRE(C.light(0, 1) == 2);
}

TEST_CASE("a car on the side road gets green, and the main stream gets it back", "[traffic_centre]") {
    TrafficCentre C = centre();
    VehicleSpace V;
    V.put(on_side(1, -14.0f, 0.0f));
    run(C, V, 6.0f + 3.0f + 2.0f + 1.0f);      // (the least green, amber, all red)
    REQUIRE(C.light(0, 1) == 0);
    REQUIRE(C.light(0, 0) == 2);
    V.drop(npc::vs_key(VSys::Commute, 1));     // it drove off
    run(C, V, 20.0f);
    REQUIRE(C.light(0, 0) == 0);
}

TEST_CASE("a busy main stream cannot keep the side road waiting past its longest green", "[traffic_centre]") {
    TrafficCentre C = centre();
    VehicleSpace V;
    V.put(on_main(1, -30.0f, 12.0f));          // always somebody coming
    V.put(on_side(2, -14.0f, 0.0f));
    run(C, V, 20.0f + 3.0f + 2.0f + 1.0f);     // (the first green's longest: 20 s)
    REQUIRE(C.light(0, 1) == 0);
}

TEST_CASE("nobody gets green while a vehicle is in the middle", "[traffic_centre]") {
    TrafficCentre C = centre();
    VehicleSpace V;
    V.put(on_side(1, -14.0f, 0.0f));
    V.put(on_main(2, 0.0f, 0.0f));             // caught in the middle
    run(C, V, 6.0f + 3.0f + 2.0f + 5.0f);
    REQUIRE(C.light(0, 0) == 2);
    REQUIRE(C.light(0, 1) == 2);
    V.drop(npc::vs_key(VSys::Commute, 2));
    run(C, V, 1.0f);
    REQUIRE(C.light(0, 1) == 0);
}

TEST_CASE("a siren gets green at once", "[traffic_centre]") {
    TrafficCentre C = centre();
    VehicleSpace V;
    V.put(on_side(1, -14.0f, 0.0f));
    run(C, V, 12.5f);
    REQUIRE(C.light(0, 1) == 0);               // the side road's green has just begun
    V.put(on_main(2, -120.0f, 20.0f, npc::kVsSiren));
    run(C, V, 3.0f + 3.0f + 2.0f + 0.5f);
    REQUIRE(C.light(0, 0) == 0);
}
