// What stops a falling bomb besides the physics (engine/blast_solids.h): the hangar's arched roof.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "engine/blast_solids.h"

using namespace vibe;

namespace {
// The airfield's hangar roof as tools/airfield/make_airfield.py makes it: 80 x 44 m, eaves 8 m, crown 19 m, 40 strips.
std::vector<glm::vec3> hangar_roof() {
    const float X0 = -62.0f, X1 = 18.0f, Z0 = -167.0f, Z1 = -123.0f, HE = 8.0f, HC = 19.0f;
    const float w = 0.5f * (X1 - X0), h = HC - HE, R = (w * w + h * h) / (2.0f * h), xc = 0.5f * (X0 + X1);
    auto arch = [&](float x) { return HC - R + std::sqrt(std::max(R * R - (x - xc) * (x - xc), 0.0f)); };
    std::vector<glm::vec3> t;
    for (int i = 0; i < 40; ++i) {
        const float a = X0 + (X1 - X0) * float(i) / 40.0f, b = X0 + (X1 - X0) * float(i + 1) / 40.0f;
        const glm::vec3 p0(a, arch(a), Z0), p1(b, arch(b), Z0), p2(b, arch(b), Z1), p3(a, arch(a), Z1);
        t.insert(t.end(), { p0, p1, p2, p0, p2, p3 });
    }
    return t;
}
}  // namespace

TEST_CASE("blast: a bomb's step through the hangar's roof stops on it", "[blast]") {
    blast_solids::remove(blast_solids::kAirfield);
    const std::vector<glm::vec3> roof = hangar_roof();
    blast_solids::add(blast_solids::kAirfield, roof.data(), roof.size());
    REQUIRE(blast_solids::triangles(blast_solids::kAirfield) == 80);
    // over the crown, falling 6 m in a step (a bomb at 130 m/s takes ~2 m a frame)
    glm::vec3 at, n;
    REQUIRE(blast_solids::hit(glm::vec3(-22.0f, 22.0f, -145.0f), glm::vec3(-22.0f, 16.0f, -145.0f), at, &n));
    REQUIRE(std::abs(at.y - 19.0f) < 0.05f);
    REQUIRE(n.y > 0.9f);                              // (the face toward where it came from)
    // near the eaves, falling at a slant
    REQUIRE(blast_solids::hit(glm::vec3(-58.0f, 14.0f, -140.0f), glm::vec3(-56.0f, 4.0f, -141.0f), at));
    REQUIRE(at.y > 8.0f);
    REQUIRE(at.y < 14.0f);
    // beside the hangar: nothing
    REQUIRE_FALSE(blast_solids::hit(glm::vec3(40.0f, 22.0f, -145.0f), glm::vec3(40.0f, 0.0f, -145.0f), at));
    // a step that ends above the roof: nothing yet
    REQUIRE_FALSE(blast_solids::hit(glm::vec3(-22.0f, 30.0f, -145.0f), glm::vec3(-22.0f, 20.0f, -145.0f), at));
    // a long way (over many columns) still finds it
    REQUIRE(blast_solids::hit(glm::vec3(-300.0f, 14.0f, -145.0f), glm::vec3(300.0f, 14.0f, -145.0f), at));
    REQUIRE(at.x < -40.0f);                           // (the first face it meets: the west side of the arch)
    // given back: nothing stops it
    blast_solids::remove(blast_solids::kAirfield);
    REQUIRE_FALSE(blast_solids::hit(glm::vec3(-22.0f, 22.0f, -145.0f), glm::vec3(-22.0f, 16.0f, -145.0f), at));
}
