#pragma once
// THE FLIGHT MODEL of an aircraft a player flies (vk_engine/pilot.cpp; tests/test_flight.cpp). No
// engine headers: the state, the controls, the airframe's numbers and one step of 1 / 120 s or so.
//
// The forces are the real ones in their simplest useful form (SI units throughout):
//   lift   0.5 rho v^2 S CL(alpha), across the path in the plane of the wings' up - CL rises with the
//          angle of attack to CLmax at the stall (17 degrees) and falls away beyond it;
//   drag   0.5 rho v^2 S (CD0 + k CL^2), plus the drag rise near the speed of sound;
//   thrust along the nose: the throttle x the engine's, the afterburner on top; air thinner higher up;
//   side force against sideslip; gravity.
// The attitude is flown by RATES, as the flight computer of a modern jet does it: the stick asks for a
// roll rate and a pitch rate (the rudder a yaw rate), which the airframe reaches in ~0.15 s, with the
// authority of the controls growing with the speed (nothing at a standstill, all of it from 70 m/s).
// With the stick let go the computer holds the angle of attack that carries the aircraft's weight in a
// level turn of its bank: it flies on along its path instead of dropping its nose. The nose weathervanes
// into the airflow (static stability), so it never flies sideways for long.
// ON THE GROUND it stands on its gear (gear_h under the body's origin): it rolls, the brakes and the
// tyres' grip act, the nose wheel steers with the rudder, the wings are held level and the nose cannot go
// below the ground line - lifting it off is the rotation at take-off speed.
// A CRASH: touching the ground or the water too hard (more than 6 m/s down), banked or nose
// down - `crashed` is set and the step does nothing more; what follows is the caller's.
// GEAR UP (2026-12-04): touching down with the gear not down and locked is a BELLY LANDING when it is gentle
// (under 0.6 x crash_vs down, wings level, nose not down, under kBellyMax m/s): the body slides on its
// belly (belly_h over the ground), the ground's friction stops it, `scrape` is the speed it scrapes at
// this step (the caller's damage and sparks); faster or harder it is a crash. A belly-landed aircraft
// stays on its belly (`belly`). FLAPS (Controls::flaps): more lift and more drag; GEAR (gear_ext): its
// drag by how far it is out.
#include <glm/glm.hpp>

#include <functional>

namespace vibe::flight {

struct Airframe {
    float mass       = 8000.0f;     // kg
    float wing_area  = 28.0f;       // m2
    float thrust     = 75000.0f;    // N, military power at sea level
    float thrust_ab  = 40000.0f;    // N, more with the afterburner lit
    float cl0        = 0.15f;       // lift at no angle of attack (cambered wing)
    float cl_alpha   = 4.8f;        // per radian
    float alpha_stall= 0.30f;       // rad (17 degrees)
    float cd0        = 0.022f;
    float k_induced  = 0.06f;
    float max_roll   = 3.0f;        // rad/s
    float max_pitch  = 1.1f;
    float max_yaw    = 0.35f;
    float gear_h     = 1.55f;       // m, the body's origin over the ground standing on its gear
    float crash_vs   = 6.0f;        // m/s down: harder is a crash
    float cl_flaps   = 0.55f;       // lift the flaps add at full travel
    float cd_flaps   = 0.05f;       // ... and their drag
    float gear_drag  = 0.6f;        // m2 of drag area, the gear all the way out
    float belly_h    = 0.55f;       // m, the body's origin over the ground lying on its belly
};
constexpr float kBellyMax = 105.0f; // m/s: a belly landing faster than this breaks the aircraft up

struct State {
    glm::vec3 pos{0.0f};
    glm::vec3 vel{0.0f};
    glm::vec3 fwd{0.0f, 0.0f, 1.0f};    // the nose (unit)
    glm::vec3 up{0.0f, 1.0f, 0.0f};     // the top (unit, square to fwd)
    glm::vec3 rate{0.0f};               // roll, pitch, yaw rate (rad/s; roll right +, nose up +, nose right +)
    bool  on_ground = true;
    bool  crashed   = false;
    float impact    = 0.0f;             // m/s it came down at, when it crashed (0 otherwise)
    float g_load    = 1.0f;             // the load along the top, in g (for the HUD)
    bool  belly     = false;            // landed on its belly (gear up): it lies there from now on
    float scrape    = 0.0f;             // m/s it scraped along the ground at this step (0: not scraping)
};

struct Controls {
    float pitch = 0.0f;     // -1 .. 1: back (nose up) +
    float roll  = 0.0f;     // -1 .. 1: right +
    float yaw   = 0.0f;     // -1 .. 1: right +
    float throttle = 0.0f;  // 0 .. 1
    bool  afterburner = false;
    float brake = 0.0f;     // 0 .. 1
    bool  gear_down = true;
    float gear_ext = -1.0f; // how far the gear is out, 0 up .. 1 down and locked (-1: as gear_down says)
    float flaps = 0.0f;     // 0 up .. 1 landing
};

// What the aircraft stands on at (x, z): the ground's height (water included as the caller wants it),
// and whether that place is water (a touch-down there is a ditching: a crash above 20 m/s).
struct Ground {
    std::function<float(float, float)> height;
    std::function<bool(float, float)>  water;
};

float air_density(float altitude);                                  // kg/m3, the standard atmosphere's fall
float angle_of_attack(const State& s);                              // rad, the nose above the path in the plane of the wings
float lift_coefficient(const Airframe& a, float alpha);
float stall_speed(const Airframe& a, float altitude = 0.0f, float flaps = 0.0f);        // m/s, level at CLmax
float bank_angle(const State& s);                                   // rad, right wing down +

void step(State& s, const Controls& c, const Airframe& a, const Ground& g, float dt);

}  // namespace vibe::flight
