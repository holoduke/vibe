// The hub carrier's frame (engine/car_hub.h): what is bolted to it does not turn with the wheel.
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/car_hub.h"

using namespace vibe;

namespace {
float far_apart(const glm::mat4& a, const glm::mat4& b) {
    float d = 0.0f;
    for (int c = 0; c < 4; ++c) d = std::max(d, glm::length(glm::vec3(a[c]) - glm::vec3(b[c])));
    return d;
}
}  // namespace

TEST_CASE("a caliper keeps its place whatever the wheel's turn about its axle", "[car_hub]") {
    // a body that leans and climbs, a wheel that is steered and has travelled, a left wheel (turned half round)
    const glm::mat4 body = glm::rotate(glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(100.0f, 20.0f, -40.0f)), 0.7f, glm::vec3(0, 1, 0)), 0.2f, glm::vec3(1, 0, 0));
    for (int left = 0; left < 2; ++left) {
        const glm::mat4 hub = body * glm::translate(glm::mat4(1.0f), glm::vec3(left ? -0.8f : 0.8f, -0.3f, -1.3f)) * glm::rotate(glm::mat4(1.0f), 0.4f, glm::vec3(0, 1, 0)) *
                              (left ? glm::rotate(glm::mat4(1.0f), 3.14159265f, glm::vec3(0, 1, 0)) : glm::mat4(1.0f));
        const glm::mat4 at0 = car_hub::carrier(hub, body);
        // no spin: the carrier's frame is the wheel's own (the wheel's up is the body's, steered)
        CHECK(far_apart(at0, hub) < 1e-4f);
        for (float spin = 0.3f; spin < 12.0f; spin += 0.7f) {
            const glm::mat4 wheel = hub * glm::rotate(glm::mat4(1.0f), spin, glm::vec3(1, 0, 0));
            const glm::mat4 c = car_hub::carrier(wheel, body);
            CHECK(far_apart(c, at0) < 1e-4f);                     // the same place at every phase
            CHECK(far_apart(c, wheel) > 0.05f);                   // and the wheel itself has turned
        }
        // it steers with the wheel: another steering angle, another frame
        const glm::mat4 steered = hub * glm::rotate(glm::mat4(1.0f), 0.3f, glm::vec3(0, 1, 0));
        CHECK(far_apart(car_hub::carrier(steered, body), at0) > 0.05f);
    }
}
