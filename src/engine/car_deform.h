#pragma once
// CAR DEFORMATION, the crumple field (2026-12-03; tests/test_car_deform.cpp, tag [deform];
// docs/ARCHITECTURE.md "Cars crumple"). The owner: "make deforming like in <the reference off-road
// game> possible for all cars. use same techniques." That game's body is a soft one: where a blow lands
// the body's own vertices go in, along the blow, most at the point struck and less with distance; panels
// fold; wheels are knocked out of line and the car pulls to a side.
//
// What was here before (engine/car_damage.h): a cage of 32 points bent by the blow, the skin carried by
// it - the car's SHAPE changes (a shorter nose, a lower roof) but a panel stays a smooth panel - and
// "marks", dents of at most 9 cm. This file is the layer between the two, as plain numbers (no engine):
//
//   an impact    where (the car's frame, as built), which way (into the car), how deep, how far it
//                reaches, a seed. Kept with the damage's marks: a car has at most car_damage::kMaxMarks.
//   displace     a vertex's movement by one impact: along the blow, depth x (1 - (d/r)^2)^2 - smooth, no
//                step at the rim - and the FOLDS: sheet metal that is pushed in is shorter than it was, and
//                buckles. A ripple across the blow (ridges about 15 cm apart, their place from the seed),
//                as high as a fifth of the depth, strongest half way out where the metal is squeezed most.
//   the cell     the cabin keeps its shape: what lies round the people (from the pedals to behind the
//                seats, sill to roof) may give only kCabinGive; ahead of and behind it the crumple zones
//                give up to kMaxCrush. Between the two the limit changes smoothly (no step in the skin).
//   depth        a body that crushes is a spring that does not come back: E = 1/2 k x^2, so the depth
//                grows with the SPEED the two met at, not its square: 30 km/h 0.11 m, 60 km/h 0.25 m,
//                100 km/h 0.43 m for an ordinary car (toughness 1), on top of the cage's own bend.
//   wheels       a blow at a wheel bends what holds it: toe (it points to a side) and camber (it leans).
//                The car then pulls (steer_pull) and the wheel is drawn askew.
#include <glm/vec3.hpp>

#include <cstdint>

namespace vibe::car_deform {

constexpr float kMaxCrush = 0.55f;       // the most a vertex of a crumple zone moves by the impacts (m)
constexpr float kCabinGive = 0.10f;      // ... and one of the cabin's
constexpr float kCellBlend = 0.35f;      // the limit goes from one to the other over this far outside the cell (m)
constexpr float kFoldLength = 0.15f;     // ridge to ridge (m)
constexpr float kFoldShare = 0.20f;      // a fold's height as a share of the impact's depth

struct Impact {
    glm::vec3 p{0.0f};                   // where (the car's frame, as built)
    glm::vec3 dir{0.0f, 0.0f, 1.0f};     // into the car (unit)
    float depth = 0.0f;                  // metres at the middle
    float radius = 0.3f;                 // reach
    uint8_t seed = 0;                    // which folds
};

// THE CELL: the box round the people. valid false: no limit but kMaxCrush.
struct Cell { glm::vec3 lo{0.0f}, hi{0.0f}; bool valid = false; };
// From a car's own numbers (its frame: front -z): the driver's hips, half the hull's width, the roof. The
// cell runs from the pedals (0.95 m ahead of the hips) to behind the front seats (0.55 m; 1.45 m when the
// body goes on that far under a roof - a rear bench), from the ground up.
Cell cell_from(glm::vec3 hip, float hull_x, float roof_y, float body_rear_z);

// The falloff: 1 at the middle, 0 at the reach and beyond, smooth at both.
float falloff(float d, float r);
// How deep and how far a blow at `closing` m/s goes (toughness 1: an ordinary car; a truck 2).
float crush_depth(float closing, float toughness);
float crush_radius(float closing);
// The speed that carries `joules` with `mass` (a blast, a shared blow: the energy the body took).
float closing_of(float joules, float mass);
// The energy a blow between two bodies leaves in the wreckage (the reduced mass at the closing speed): what
// both together crush by. Each takes the share the OTHER's stiffness gives it - equal for two cars.
float crash_energy(float mass_a, float mass_b, float closing);
// The speed a wall would have to be struck at to do to `self` what `other` does to it at `closing`: the same for
// two alike (a parked car struck at 60 km/h is dented as by a wall at 60 - the game's rule from the start), more
// from something heavier, less from something lighter; at most 1.3 x.
float shared_closing(float mass_self, float mass_other, float closing);

// -1 .. 1, smooth, the same for the same place and seed (value noise on a kFoldLength lattice).
float fold_noise(glm::vec3 p, uint8_t seed);
// A vertex at `p` (as built), its movement by one impact.
glm::vec3 displace(const Impact& m, glm::vec3 p);
// The most a vertex at `p` (as built) may move by the impacts in all.
float limit(const Cell& c, glm::vec3 p);
// `disp` held to that (its direction kept).
glm::vec3 hold(const Cell& c, glm::vec3 p, glm::vec3 disp);

// ---- the wheels' alignment
constexpr float kMaxToe = 0.16f, kMaxCamber = 0.20f;       // radians (9 and 11 degrees: seen, and still drivable)
constexpr float kWheelKnock = 5.0f;                        // m/s: slower than this a wheel shrugs it off
struct Align { float toe = 0.0f, camber = 0.0f; };          // toe + : its front points to the car's right; camber + : its top leans to the right
// A blow at `p` going `dir` (into the car), `closing` m/s, on a wheel whose middle is `wheel`, radius `r`.
// True when it changed. A blow from the side pushes the wheel's nearer end in (toe) and its top over
// (camber); one from ahead or behind folds it back (toe, away from the blow's side); one from below (a
// hard landing: knock_landing) splays it.
bool knock(Align& a, glm::vec3 wheel, float r, glm::vec3 p, glm::vec3 dir, float closing, float toughness);
// A landing that took `dv` m/s out of the car's fall, on wheel w (0 / 1 front left / right, 2 / 3 rear):
// over kLandingKnock the wheel's top leans in (the arm bends up). True when it changed.
constexpr float kLandingKnock = 7.0f;
bool knock_landing(Align& a, bool left, float dv, float toughness, uint8_t seed);
// What the front wheels' bend does to a car with the wheel let go: a share of the lock, + to the right (it pulls that
// way). `cage_toe`: the cage's own bend at the front wheels (car_damage::toe, their mean). Free rack: the toe mostly
// cancels, the camber pushes (car_deform.cpp). At most 0.05.
float steer_pull(const Align& front_left, const Align& front_right, float max_steer, float cage_toe = 0.0f);
// The grip a bent wheel keeps (1 straight .. 0.7 at the most bend): it scrubs.
float grip_left(const Align& a);

}  // namespace vibe::car_deform
