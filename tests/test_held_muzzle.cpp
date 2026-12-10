// Where a held gun's muzzle is, in the world (engine/held_muzzle.h; the engine's npc_muzzle - 2026-12-10, agent "cops").
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/held_muzzle.h"

#include <glm/gtc/matrix_transform.hpp>

using Catch::Matchers::WithinAbs;

TEST_CASE("held gun: the muzzle and the bore in the world from the view frame and the weapon offset", "[muzzle]") {
    const glm::vec3 muzzle(0.18f, -0.18f, -0.72f);
    glm::vec3 p, d;
    // the view frame alone (no offset): the muzzle where the frame puts it, the bore along the frame's -z
    glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 1.6f, -5.0f));
    held::muzzle_world(view, glm::mat4(1.0f), muzzle, p, d);
    CHECK_THAT(p.x, WithinAbs(10.18, 1e-5)); CHECK_THAT(p.y, WithinAbs(1.42, 1e-5)); CHECK_THAT(p.z, WithinAbs(-5.72, 1e-5));
    CHECK_THAT(d.z, WithinAbs(-1.0, 1e-6));
    // the body turned to face east (+x: yaw 90 degrees to the right) - the bore points east
    view = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.6f, 0.0f)) * glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    held::muzzle_world(view, glm::mat4(1.0f), muzzle, p, d);
    CHECK_THAT(d.x, WithinAbs(1.0, 1e-5));
    CHECK_THAT(p.x, WithinAbs(0.72, 1e-5)); CHECK_THAT(p.z, WithinAbs(0.18, 1e-5));
    // the low ready: the offset turns the gun 30 degrees muzzle down about its butt - the bore goes 30 degrees down, the muzzle lower
    const glm::vec3 butt(0.172f, -0.175f, 0.03f);
    const glm::mat4 ready = glm::translate(glm::mat4(1.0f), butt) * glm::rotate(glm::mat4(1.0f), glm::radians(-30.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
                            glm::translate(glm::mat4(1.0f), -butt);
    held::muzzle_world(glm::mat4(1.0f), ready, muzzle, p, d);
    CHECK_THAT(d.y, WithinAbs(-0.5, 1e-5));
    CHECK(p.y < muzzle.y - 0.3f);
    CHECK_THAT(glm::distance(p, butt), WithinAbs(glm::distance(muzzle, butt), 1e-5));      // (turned about the butt: as far from it)
    // a scaled frame still gives a unit direction
    held::muzzle_world(glm::scale(glm::mat4(1.0f), glm::vec3(1.07f)), glm::mat4(1.0f), muzzle, p, d);
    CHECK_THAT(glm::length(d), WithinAbs(1.0, 1e-6));
}
