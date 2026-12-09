// Kestrel Court, the shopping centre (engine/mall.h): what is drawn at which distance, which bays have a car,
// the place in home's level file where the code has it, and the model's layout as the script wrote it
// (assets/mall/mall.col): the building where the code says, every bay on the plot's asphalt and none in another.
#include "engine/mall.h"
#include "engine/world_places.h"
#include "engine/airfield.h"
#include "engine/quarry.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;

TEST_CASE("mall: the level goes by distance and does not flicker at a boundary", "[mall]") {
    REQUIRE(mall::pick_level(-1, 10.0f) == mall::kNear);
    REQUIRE(mall::pick_level(-1, 400.0f) == mall::kMid);
    REQUIRE(mall::pick_level(-1, 2000.0f) == mall::kFar);
    // between `in` and `out` it stays as it is, whichever way it came
    const float mid = 0.5f * (mall::kNearIn + mall::kNearOut);
    REQUIRE(mall::pick_level(mall::kNear, mid) == mall::kNear);
    REQUIRE(mall::pick_level(mall::kMid, mid) == mall::kMid);
    const float fard = 0.5f * (mall::kMidIn + mall::kMidOut);
    REQUIRE(mall::pick_level(mall::kMid, fard) == mall::kMid);
    REQUIRE(mall::pick_level(mall::kFar, fard) == mall::kFar);
    // a jump (the travel menu) goes straight to the right level
    REQUIRE(mall::pick_level(mall::kFar, 5.0f) == mall::kNear);
    REQUIRE(mall::pick_level(mall::kNear, 5000.0f) == mall::kFar);
    REQUIRE(mall::shown(false, mall::kInsideIn - 1.0f, mall::kInsideIn, mall::kInsideOut));
    REQUIRE_FALSE(mall::shown(true, mall::kInsideOut + 1.0f, mall::kInsideIn, mall::kInsideOut));
    REQUIRE(mall::shown(true, mall::kInsideIn + 1.0f, mall::kInsideIn, mall::kInsideOut));
    REQUIRE_FALSE(mall::shown(false, mall::kInsideIn + 1.0f, mall::kInsideIn, mall::kInsideOut));
    // each file is read before the level that needs it is picked, and kept beyond where it is given up
    REQUIRE(mall::kRead > mall::kMidOut); REQUIRE(mall::kFree > mall::kRead);
    REQUIRE(mall::kInsideRead > mall::kInsideOut); REQUIRE(mall::kInsideFree > mall::kInsideRead);
    REQUIRE(mall::kFarFree > mall::kFarRead);
}

TEST_CASE("mall: distances to the plot and to the building", "[mall]") {
    REQUIRE(mall::plot_distance(mall::kOriginX, mall::kOriginZ) == 0.0f);
    REQUIRE(std::abs(mall::plot_distance(mall::kOriginX + mall::kHalfX + 30.0f, mall::kOriginZ) - 30.0f) < 1e-3f);
    REQUIRE(std::abs(mall::plot_distance(mall::kOriginX - mall::kHalfX - 3.0f, mall::kOriginZ - mall::kHalfZ - 4.0f) - 5.0f) < 1e-3f);
    // the car park's middle is outside the building, the building's middle inside
    REQUIRE(mall::building_distance(mall::kOriginX, mall::kOriginZ - 40.0f) > 40.0f);
    REQUIRE(mall::building_distance(mall::kOriginX, mall::kOriginZ + 40.0f) == 0.0f);
}

TEST_CASE("mall: about two bays in five have a car, more of them by the doors", "[mall]") {
    int far_n = 0, near_n = 0;
    for (int i = 0; i < 4000; ++i) { far_n += mall::bay_taken(i, 0.0f) ? 1 : 0; near_n += mall::bay_taken(i, 1.0f) ? 1 : 0; }
    REQUIRE(far_n > 4000 * 0.12); REQUIRE(far_n < 4000 * 0.25);
    REQUIRE(near_n > 4000 * 0.52); REQUIRE(near_n < 4000 * 0.68);
    for (int i = 0; i < 100; ++i) REQUIRE(mall::bay_taken(i, 0.5f) == mall::bay_taken(i, 0.5f));      // (the same every run)
}

TEST_CASE("mall: home's level file has the centre where the code has it", "[mall]") {
    std::ifstream in(VIBE_SOURCE_DIR "/assets/world/home.places");
    REQUIRE(in.good());
    std::stringstream ss;
    ss << in.rdbuf();
    places::Registry R;
    R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
    R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
    std::string err;
    REQUIRE(R.parse(ss.str(), &err));
    REQUIRE(R.find("mall") != nullptr);
    REQUIRE(R.find("mall_paving") != nullptr);
    const glm::vec3 o = R.origin("mall", glm::vec3(0.0f));
    REQUIRE(glm::distance(o, glm::vec3(mall::kOriginX, mall::kOriginY, mall::kOriginZ)) < 1e-3f);
    // the plot's rectangle is the place's (the text of the file: "shape rect x0 z0 x1 z1" after "place mall")
    const std::string t = ss.str();
    const size_t at = t.find("place mall\n");
    REQUIRE(at != std::string::npos);
    float x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    REQUIRE(std::sscanf(t.c_str() + t.find("shape rect", at), "shape rect %f %f %f %f", &x0, &z0, &x1, &z1) == 4);
    REQUIRE(x0 == mall::kOriginX - mall::kHalfX); REQUIRE(x1 == mall::kOriginX + mall::kHalfX);
    REQUIRE(z0 == mall::kOriginZ - mall::kHalfZ); REQUIRE(z1 == mall::kOriginZ + mall::kHalfZ);
    // the gate is on the plot's west edge, and the road's last way point comes to it from the west
    REQUIRE(mall::kGateX == x0);
    REQUIRE(mall::kGateZ > z0); REQUIRE(mall::kGateZ < z1);
    const size_t last = sizeof(mall::kRoadVia) / sizeof(mall::kRoadVia[0]) - 1;
    REQUIRE(mall::kRoadVia[last][0] < mall::kGateX);
}

TEST_CASE("mall: the model's layout - the building where the code has it, the bays on the asphalt and apart", "[mall]") {
    std::ifstream in(VIBE_SOURCE_DIR "/assets/mall/mall.col");
    REQUIRE(in.good());
    struct Bay { float x, z, yaw, toward; };
    std::vector<Bay> bays;
    float b[4] = {}, gate[3] = {};
    bool has_building = false, has_gate = false;
    int boxes = 0, lamps = 0;
    std::string line;
    while (std::getline(in, line)) {
        Bay v{}; float y = 0.0f, f[6];
        if (std::sscanf(line.c_str(), "building %f %f %f %f", &b[0], &b[1], &b[2], &b[3]) == 4) has_building = true;
        else if (std::sscanf(line.c_str(), "gate %f %f %f", &gate[0], &gate[1], &gate[2]) == 3) has_gate = true;
        else if (std::sscanf(line.c_str(), "bay %f %f %f %f %f", &v.x, &y, &v.z, &v.yaw, &v.toward) == 5) { bays.push_back(v); REQUIRE(std::abs(y - mall::kSlabTop) < 1e-3f); }
        else if (std::sscanf(line.c_str(), "box %f %f %f %f %f %f", &f[0], &f[1], &f[2], &f[3], &f[4], &f[5]) == 6) {
            ++boxes;
            REQUIRE(f[0] <= f[3]); REQUIRE(f[1] <= f[4]); REQUIRE(f[2] <= f[5]);
            // every collider is on the plot
            REQUIRE(f[0] >= -mall::kHalfX - 0.01f); REQUIRE(f[3] <= mall::kHalfX + 0.01f);
            REQUIRE(f[2] >= -mall::kHalfZ - 0.01f); REQUIRE(f[5] <= mall::kHalfZ + 0.01f);
        }
        else if (std::sscanf(line.c_str(), "light %f %f %f", &f[0], &f[1], &f[2]) == 3) ++lamps;
    }
    REQUIRE(has_building); REQUIRE(has_gate);
    for (int k = 0; k < 4; ++k) REQUIRE(std::abs(b[k] - mall::kBuilding[k]) < 1e-3f);
    REQUIRE(std::abs(mall::kOriginX + gate[0] - mall::kGateX) < 1e-3f);
    REQUIRE(std::abs(mall::kOriginZ + gate[2] - mall::kGateZ) < 1e-3f);
    REQUIRE(boxes > 100); REQUIRE(lamps >= 20);
    REQUIRE(bays.size() >= 250);
    for (size_t i = 0; i < bays.size(); ++i) {
        const Bay& v = bays[i];
        REQUIRE(std::abs(v.x) < mall::kHalfX - 6.0f);                  // (clear of the ring road)
        REQUIRE(v.z > -mall::kHalfZ + 7.0f); REQUIRE(v.z < mall::kBuilding[1] - 20.0f);      // (north of the plaza)
        REQUIRE(v.toward >= 0.0f); REQUIRE(v.toward <= 1.0f);
        // a bay lies along z: its car's nose points north or south
        REQUIRE(std::abs(std::sin(v.yaw)) < 1e-3f);
        for (size_t j = i + 1; j < bays.size(); ++j)
            REQUIRE((std::abs(bays[j].x - v.x) > 2.5f || std::abs(bays[j].z - v.z) > 4.9f));
    }
}
