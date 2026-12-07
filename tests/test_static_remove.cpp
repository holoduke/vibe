// remove_static_box and the static cells (2026-12-07, the crash at speed on the test PC; src/engine/physics_world.cpp):
// a cell holding ONE box is a bare box body at that box's centre. remove_static_box took that body as if it were its own;
// the cell kept the dead BodyID, and when the cell was rebuilt it destroyed whatever body had the slot by then - the
// box just added in the removed one's place (the race track's things put on the ground as drawn do exactly that) -
// while it was still in the broadphase: the next step read a freed slot.
#include "engine/physics_world.h"

#include <catch2/catch_test_macros.hpp>

using namespace vibe;

TEST_CASE("remove_static_box takes a cell's box out of its cell, never the cell's body", "[static_cells][physics]") {
    PhysicsWorld w;
    const PhysicsWorld::StaticBox a{ glm::vec3(10.0f, 1.0f, 10.0f), glm::vec3(0.5f) };
    w.static_set_group(PhysicsWorld::kStaticWorld, &a, 1);
    const PhysicsWorld::StreamPlace near{ glm::vec3(10.0f, 0.0f, 10.0f), 512.0f, 96.0f };
    w.static_stream(&near, 1);                       // (urgent: the one-box cell is a body now)
    REQUIRE(w.body_count() == 1);

    // the box moved 0.3 m up: out where it was, in where it is (roadside_break.cpp track_seat)
    REQUIRE(w.remove_static_box(a.center, a.half_extents));
    const PhysicsWorld::StaticBox b{ a.center + glm::vec3(0.0f, 0.3f, 0.0f), a.half_extents };
    w.add_static_boxes(&b, 1);
    CHECK(w.body_count() == 1);                      // (the cell emptied, the moved box its own body)

    // the cell is touched again (a tree blown down there, a rebuild): the moved box's body must survive it
    const glm::vec2 p(a.center.x, a.center.z);
    w.static_remove_at(PhysicsWorld::kStaticWorld, &p, 1, 1.0f);
    w.static_stream(&near, 1);
    CHECK(w.body_count() == 1);
    w.step(1.0f / 60.0f);                            // (the broadphase rebuilt: no freed body in it)
    const PhysicsWorld::RayHit h = w.raycast(glm::vec3(10.0f, 5.0f, 10.0f), glm::vec3(0.0f, -1.0f, 0.0f), 10.0f);
    REQUIRE(h.hit);
    CHECK(h.position.y > 1.7f);                        // (the moved box's top: 1.8 m)

    // and the moved box itself goes as before
    CHECK(w.remove_static_box(b.center, b.half_extents));
    CHECK(w.body_count() == 0);
}
