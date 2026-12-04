// Who stands on a vehicle goes with it (engine/platform_carry.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/platform_carry.h"

using namespace vibe;
using Catch::Approx;

namespace {
glm::mat4 body_at(glm::vec3 p, float yaw) {
    // (0 looks toward -z; forward = (sin, ., -cos))
    return glm::translate(glm::mat4(1.0f), p) * glm::rotate(glm::mat4(1.0f), -yaw, glm::vec3(0.0f, 1.0f, 0.0f));
}
}

TEST_CASE("platform: feet on a roof stand on it, beside or above it they do not", "[platform]") {
    const glm::mat4 B = body_at({ 100.0f, 5.0f, 40.0f }, 0.7f);
    const glm::vec3 c(0.0f, 1.0f, 0.2f), h(0.8f, 0.4f, 1.1f);
    const glm::vec3 on(B * glm::vec4(0.3f, 1.4f, 0.9f, 1.0f));
    CHECK(platform::stands_on(B, c, h, on, 0.4f));
    CHECK(platform::stands_on(B, c, h, glm::vec3(B * glm::vec4(1.1f, 1.4f, 0.0f, 1.0f)), 0.4f));      // on the edge
    CHECK_FALSE(platform::stands_on(B, c, h, glm::vec3(B * glm::vec4(1.4f, 1.4f, 0.0f, 1.0f)), 0.4f)); // beside it
    CHECK_FALSE(platform::stands_on(B, c, h, on + glm::vec3(0.0f, 0.6f, 0.0f), 0.4f));                 // in the air over it
    CHECK_FALSE(platform::stands_on(B, c, h, on - glm::vec3(0.0f, 1.3f, 0.0f), 0.4f));                 // on the ground under it
}

TEST_CASE("platform: a walker on a vehicle that drives and turns keeps his place on it", "[platform]") {
    // a lorry on a curve: 12 m/s, turning 0.4 rad/s, climbing; 5 s at 120 steps a second
    glm::vec3 pos(0.0f, 2.0f, 0.0f); float yaw = 0.3f;
    glm::mat4 prev = body_at(pos, yaw);
    const glm::vec3 local(0.5f, 1.6f, -1.2f);
    glm::vec3 p(prev * glm::vec4(local, 1.0f));
    float look = 1.0f; const float look0 = look, yaw0 = yaw;
    const float dt = 1.0f / 120.0f;
    for (int i = 0; i < 600; ++i) {
        yaw += 0.4f * dt;
        pos += glm::vec3(std::sin(yaw), 0.05f, -std::cos(yaw)) * 12.0f * dt;
        const glm::mat4 now = body_at(pos, yaw);
        const platform::Carry c = platform::carry(prev, now, p);
        REQUIRE(c.on);
        p += c.move; look += c.yaw;
        prev = now;
    }
    const glm::vec3 l(glm::inverse(prev) * glm::vec4(p, 1.0f));
    CHECK(glm::distance(l, local) < 0.01f);                  // where he stood
    CHECK(glm::distance(p, glm::vec3(prev * glm::vec4(local, 1.0f))) < 0.01f);
    CHECK(glm::length(p - glm::vec3(0.5f, 3.6f, -1.2f)) > 30.0f);      // and far from where he began
    CHECK(look - look0 == Approx(yaw - yaw0).margin(0.01));  // he turned with it
}

TEST_CASE("platform: a vehicle that stands moves nobody, one that was put elsewhere carries nobody", "[platform]") {
    const glm::mat4 B = body_at({ 10.0f, 0.0f, 10.0f }, 1.0f);
    const platform::Carry still = platform::carry(B, B, { 10.0f, 1.5f, 10.0f });
    CHECK(still.on);
    CHECK(glm::length(still.move) < 1e-4f);
    CHECK(std::abs(still.yaw) < 1e-5f);
    const platform::Carry jump = platform::carry(B, body_at({ 60.0f, 0.0f, 10.0f }, 1.0f), { 10.0f, 1.5f, 10.0f });
    CHECK_FALSE(jump.on);
    CHECK(glm::length(jump.move) == 0.0f);
}
