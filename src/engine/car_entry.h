#pragma once
// GETTING INTO AND OUT OF A CAR (2026-11-27): the sequence as plain numbers - where the body stands and
// faces, what the hands hold, how far the door is open, which clip plays and how far - for any moment
// of it. No engine, no animation runtime (tests/test_car_entry.cpp). The engine side, which poses the
// body from this, drives the door and the camera and tells the network, is vk_engine/car_entry.cpp;
// the per-kind numbers are npc/car_handling.h kCarEntry; docs/ARCHITECTURE.md "Getting in and out".
//
// Getting in (the car's frame: +x right, -z forward, y up from the ground under it):
//   walk     to the door, beside its latch, a little back, turned to the car
//   reach    the hand nearer the back of the car to the handle
//   open     the door swung by that hand to 0.6 of its way; the body steps back with it
//   round    round the door's edge into the gap beside the seat, turned to face forward; the door
//            swings on to fully open
//   step in  the clip (car_enter) - sideways in, ducking under the roof, the other leg after - its hips
//            carried to this car's seat; one hand on the roof's edge (a low car) or the grab handle
//            (a high one)
//   shut     sitting: the hand on the door's side pulls it shut
//   slide    (only when the driver's door was blocked: in by the other door) along to the wheel
//   hands    to the wheel
// Getting out is the same backwards: the hand to the door's pull, the door pushed open, the clip
// (car_exit) out to beside the car, round the door's edge, the door pushed shut from outside.
// An open-sided car (the jeep) or a door that has come off: no door - walk, step in, hands.
#include <glm/vec3.hpp>

#include <cstdint>

namespace vibe::car_entry {

// How the body gets in (npc/car_handling.h kCarEntry::variant).
enum class Variant : uint8_t { Open = 0, Low = 1, Normal = 2, High = 3, Climb = 4 };

// What the plan needs of the car (its frame) and of the kind.
struct Geom {
    bool      door = true;                 // there is a door on that side (not the jeep, not one fallen off)
    float     side = -1.0f;                // -1 the left door, +1 the right
    float     x_out = 0.9f;                // the door's outer face (|x|)
    float     z_hinge = -0.9f, z_latch = 0.3f;     // the door's front and back edges
    float     sill = 0.30f, top = 1.25f;   // the door's bottom and top
    float     open_rad = 1.12f;            // how far it opens
    glm::vec3 hip{-0.37f, 0.55f, 0.15f};   // the driver's hip joint in the seat (car.json hip_driver)
    float     roof = 1.45f;
    // the kind's numbers
    Variant   variant = Variant::Normal;
    float     handle_up = 0.55f;           // the handle's height: share of the door from its bottom
    float     t_in = 1.30f;                // the clip's time (step in); getting out takes 0.9 of it
    bool      slide = false;               // in by the passenger's door, then along to the wheel
    // the clips' own turn (radians, + to the right; 2026-11-28): the step in begins turned by in_yaw0 so that
    // the clip's turn ends facing forward (the round phase turns there); the step out ends turned by out_yaw1
    float     in_yaw0 = 0.0f, out_yaw1 = 0.0f;
};

enum class Phase : uint8_t { Walk, Reach, Open, Round, StepIn, Shut, Slide, Hands, Done,
                             // getting out
                             Pull, Push, StepOut, Back, PushShut };
const char* phase_name(Phase p);

struct Plan {
    bool  enter = true;
    Geom  g;
    float walk = 0.5f;                     // seconds of the walk to the door (from where the key was pressed)
    glm::vec3 from{0.0f};                  // where the feet were then (the car's frame)
    float from_yaw = 0.0f;                 // ... and the way the body faced (radians, the car's frame; 0 = forward)
    float t_end[16]{};                     // each phase's end (seconds from the start), by Phase; 0: not in this plan
    float total = 0.0f;
};

// What the body does at a moment. Yaw: radians in the car's frame (0 faces forward, + turns right).
struct Frame {
    Phase     phase = Phase::Walk;
    float     k = 0.0f;                    // 0 .. 1 through that phase
    glm::vec3 feet{0.0f};                  // the model's origin, on the ground (car's frame, y = 0)
    float     yaw = 0.0f;
    float     speed = 0.0f;                // m/s the feet move (walk, round, back)
    float     door = -1.0f;                // 0 shut .. 1 open as the hand drives it; < 0 left to itself
    // the hands: hold[0] left, hold[1] right; weight 0 = what the pose below has
    bool      hold[2]{ false, false };
    glm::vec3 grip[2]{};
    // the clip: 0 none, 1 car_enter, 2 car_exit; how far through it (0 .. 1); played left for right
    int       clip = 0;
    float     clip_k = 0.0f;
    bool      mirror = false;
    // sitting (the seat pose); seat_x: the hips' x (the driver's seat, or on the way along from the other)
    bool      seated = false;
    float     seat_x = 0.0f;
    glm::vec3 look{0.0f};                  // where the eyes go (car's frame)
};

// The plan: from where the feet are (car's frame) and the way they face.
Plan plan_enter(const Geom& g, glm::vec3 feet, float yaw);
Plan plan_exit(const Geom& g);
// The moment t (seconds from the start); t past the end gives the end.
Frame at(const Plan& p, float t);
// Where the handle is with the door open by `open` (0 .. 1): outside (inside = false) or the pull inside.
glm::vec3 handle(const Geom& g, float open, bool inside);
// Where somebody stands to step in, beside the seat (the clip starts there); and to reach the handle.
glm::vec3 step_in_point(const Geom& g);
glm::vec3 reach_point(const Geom& g);

}  // namespace vibe::car_entry
