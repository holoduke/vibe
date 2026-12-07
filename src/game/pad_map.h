#pragma once
// THE CONTROLLER, PER MODE (2026-12-05; the owner: "improve the Xbox controller mapping for car, plane etc.").
//
// One pad, four ways of holding it. Window::consume_input (engine/window.cpp) is told the mode the player was in last
// frame and reads the pad through that mode's table only:
//   Foot / Passenger   the walker's actions (enum Action in engine/window.h, defaults kFootPad below) - the common
//                      shooter's layout. A passenger looks and shoots as on foot (he does not walk).
//   Driver             kCarPad: the racing games' habit - RT throttle and LT brake / reverse (analog), the left stick
//                      steers (analog, dead zone + a mild curve), the right stick looks round (back to the road when
//                      let go), A handbrake, RB turbo, LB the vehicle's own function, Y out, View the next camera,
//                      R3 look back, D-pad up head lights. Every ground vehicle (cars, trucks, the works vehicles) is
//                      driven through the same car code (jeep.cpp), so this is their layout too.
//   Pilot              kAirPad: the left stick pitch and roll (analog, curve), LB / RB rudder, RT / LT throttle up /
//                      down (analog: the harder, the faster it moves), A gun, B bomb, X flares, Y out, View camera,
//                      the D-pad gear (right), flaps (up / down) and lights (left), L3 afterburner, R3 wheel brakes.
//   Menu               the pause menu's own keys (D-pad / left stick, A choose, B back: window.cpp InputFrame::nav); its
//                      settings window: ImGui's pad navigation. Start opens the menu and leads back.
// In a vehicle mode the walker's pad bindings do nothing (so D-pad down no longer sends a driver home): the mode's own
// table is the whole pad. Start is the menu's in every mode, never bindable. The keyboard and mouse are not touched
// by any of this.
// What the mode's table gives is turned into the InputFrame fields the vehicle code already reads (window.cpp), so
// the car and the aircraft see a pad exactly as they see keys - plus analog amounts.
// No engine types: tests/test_pad_map.cpp ([pad]).
#include <algorithm>
#include <cmath>

namespace vibe::game {

// A controller binding: a GLFW gamepad button (0..14, the numbers are GLFW's) or a trigger; -1 nothing.
namespace pad {
enum : int { A = 0, B, X, Y, LB, RB, Back, Start, Guide, L3, R3, DUp, DRight, DDown, DLeft, LT, RT, kCodes };
}
inline bool pad_reserved(int code) { return code == pad::Start || code == pad::Guide; }   // (the menu's; the system's)

enum class PadMode : int { Foot, Passenger, Driver, Pilot, Menu };

// The pad as read this frame: buttons, triggers 0 (out) .. 1 (in), sticks -1..1 with y DOWN positive (as GLFW gives).
struct PadState {
    bool  btn[15] = {};
    float lt = 0.0f, rt = 0.0f;
    float lx = 0.0f, ly = 0.0f, rx = 0.0f, ry = 0.0f;
};

constexpr float kTriggerDead  = 0.08f;   // of a trigger's travel: resting triggers often read a few per cent
constexpr float kTriggerPress = 0.40f;   // a trigger bound to a button-like action counts as pressed past this
constexpr float kSteerCurve   = 1.35f;   // steering: finer near the centre, full lock at the edge
constexpr float kFlightCurve  = 1.6f;    // the flight stick: finer still (small corrections at speed)

// A trigger 0..1 -> 0 inside the dead zone, then 0..1 again over the rest of its travel.
inline float trigger_shape(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v <= kTriggerDead ? 0.0f : (v - kTriggerDead) / (1.0f - kTriggerDead);
}
// A whole stick: the dead zone on its length (not per axis: that pulls diagonals to the axes), the curve on the rest.
inline void stick_shape(float& x, float& y, float dead, float curve) {
    const float len = std::sqrt(x * x + y * y);
    if (len <= dead || len < 1e-5f) { x = y = 0.0f; return; }
    const float t = (std::min)((len - dead) / (std::max)(1.0f - dead, 1e-3f), 1.0f);
    const float k = std::pow(t, curve) / len;
    x *= k; y *= k;
}
// One axis on its own (the steering: the wheel follows the stick's x only, wherever y is).
inline float axis_shape(float v, float dead, float curve) {
    const float a = std::abs(v);
    if (a <= dead) return 0.0f;
    const float t = (std::min)((a - dead) / (std::max)(1.0f - dead, 1e-3f), 1.0f);
    return std::copysign(std::pow(t, curve), v);
}
// How much of a binding is pressed: 0 / 1 for a button, 0..1 for a trigger.
inline float pad_amount(const PadState& s, int code) {
    if (code == pad::LT) return trigger_shape(s.lt);
    if (code == pad::RT) return trigger_shape(s.rt);
    return (code >= 0 && code < 15 && s.btn[code]) ? 1.0f : 0.0f;
}
inline bool pad_pressed(const PadState& s, int code) {
    if (code == pad::LT) return s.lt > kTriggerPress;
    if (code == pad::RT) return s.rt > kTriggerPress;
    return code >= 0 && code < 15 && s.btn[code];
}

struct PadActInfo { const char* label; const char* id; int pad; bool analog; };

// ---- on foot (the order of enum Action, engine/window.h; window.cpp static_asserts the count) ----
// 2026-12-05 (settings version 3): the torch to D-pad up (the common shooter's place for it), fly mode to D-pad left, third
// person on R3; previous brush has no pad button (X goes round all of them). Keyboard-only: photo, wireframe, the
// brush's size, the third person's shoulder, weapon 3 / away / previous (the D-pad right ring reaches them all).
constexpr int kFootPad[] = {
    -1, -1, -1, -1,                       // forward, back, left, right: the left stick
    pad::A, pad::L3, pad::B,              // jump, sprint, crouch
    pad::RT, pad::LT,                     // fire, aim
    pad::Y, pad::X, pad::DUp,             // use, reload, flashlight
    pad::LB, pad::RB, -1,                 // weapon 1, 2, 3
    pad::DLeft, pad::Back, pad::DDown,    // fly, rocket camera, home
    -1, -1, -1, -1, -1,                   // photo, brush prev / smaller / larger, wireframe
    pad::R3, -1,                          // third person, shoulder
    -1,                                   // vehicle function (the car's own table has it)
    -1, pad::DRight, -1,                  // away, next (tap; hold = away), previous
    -1,                                   // the map (M; on the controller: the pause menu's MAP)
};
constexpr int kFootPadCount = int(sizeof(kFootPad) / sizeof(kFootPad[0]));
// (a changed default here needs a row in engine/settings_migrate.h, or a file saved before keeps the old one)

// ---- driving ----
enum class CarAct : int { Throttle, Brake, Handbrake, Boost, Function, Exit, Camera, LookBack, Lights, Count };
constexpr int kCarActCount = int(CarAct::Count);
inline constexpr PadActInfo kCarPad[kCarActCount] = {
    { "Throttle",                              "throttle",  pad::RT,    true  },
    { "Brake / reverse",                       "brake",     pad::LT,    true  },
    { "Handbrake",                             "handbrake", pad::A,     false },
    { "Turbo boost",                           "boost",     pad::RB,    false },
    { "Vehicle function (siren, tipper body)", "function",  pad::LB,    false },
    { "Get out",                               "exit",      pad::Y,     false },
    { "Next camera",                           "camera",    pad::Back,  false },
    { "Look back (held)",                      "look_back", pad::R3,    false },
    { "Head lights",                           "lights",    pad::DUp,   false },
};
struct CarPad {
    float throttle = 0.0f, brake = 0.0f;  // 0..1 each
    float steer = 0.0f;                   // -1 (left) .. 1
    bool  handbrake = false, boost = false, function = false, exit = false, camera = false, look_back = false, lights = false;
};
inline CarPad car_pad(const PadState& s, const int* bind, float dead) {
    CarPad c;
    auto i = [](CarAct a) { return static_cast<int>(a); };
    c.throttle  = pad_amount(s, bind[i(CarAct::Throttle)]);
    c.brake     = pad_amount(s, bind[i(CarAct::Brake)]);
    c.steer     = axis_shape(s.lx, dead, kSteerCurve);
    c.handbrake = pad_pressed(s, bind[i(CarAct::Handbrake)]);
    c.boost     = pad_pressed(s, bind[i(CarAct::Boost)]);
    c.function  = pad_pressed(s, bind[i(CarAct::Function)]);
    c.exit      = pad_pressed(s, bind[i(CarAct::Exit)]);
    c.camera    = pad_pressed(s, bind[i(CarAct::Camera)]);
    c.look_back = pad_pressed(s, bind[i(CarAct::LookBack)]);
    c.lights    = pad_pressed(s, bind[i(CarAct::Lights)]);
    return c;
}

// ---- flying ----
enum class AirAct : int { ThrottleUp, ThrottleDown, RudderLeft, RudderRight, Gun, Bomb, Flares, Exit, Camera, Gear,
                          FlapsUp, FlapsDown, Lights, Afterburner, Brakes, Count };
constexpr int kAirActCount = int(AirAct::Count);
inline constexpr PadActInfo kAirPad[kAirActCount] = {
    { "Throttle up",                     "throttle_up",   pad::RT,     true  },
    { "Throttle down",                   "throttle_down", pad::LT,     true  },
    { "Rudder left",                     "rudder_left",   pad::LB,     false },
    { "Rudder right",                    "rudder_right",  pad::RB,     false },
    { "Gun (held)",                      "gun",           pad::A,      false },
    { "Bomb",                            "bomb",          pad::B,      false },
    { "Flares",                          "flares",        pad::X,      false },
    { "Get out (stopped on the ground)", "exit",          pad::Y,      false },
    { "Next camera",                     "camera",        pad::Back,   false },
    { "Landing gear",                    "gear",          pad::DRight, false },
    { "Flaps up",                        "flaps_up",      pad::DUp,    false },
    { "Flaps down",                      "flaps_down",    pad::DDown,  false },
    { "Lights",                          "lights",        pad::DLeft,  false },
    { "Afterburner",                     "afterburner",   pad::L3,     false },
    { "Wheel brakes (held)",             "brakes",        pad::R3,     false },
};
struct AirPad {
    float pitch = 0.0f, roll = 0.0f;      // the left stick: pitch + = stick back = the nose up; roll + = right
    float yaw = 0.0f;                     // the rudder -1..1
    float throttle_rate = 0.0f;           // -1..1: how fast the throttle lever moves (pilot.cpp's rate times this)
    bool  gun = false, bomb = false, flares = false, exit = false, camera = false, gear = false;
    bool  flaps_up = false, flaps_down = false, lights = false, afterburner = false, brakes = false;
};
inline AirPad air_pad(const PadState& s, const int* bind, float dead) {
    AirPad a;
    auto i = [](AirAct x) { return static_cast<int>(x); };
    float x = s.lx, y = s.ly;
    stick_shape(x, y, dead, kFlightCurve);
    a.roll = x; a.pitch = y;
    a.yaw = pad_amount(s, bind[i(AirAct::RudderRight)]) - pad_amount(s, bind[i(AirAct::RudderLeft)]);
    a.throttle_rate = pad_amount(s, bind[i(AirAct::ThrottleUp)]) - pad_amount(s, bind[i(AirAct::ThrottleDown)]);
    a.gun         = pad_pressed(s, bind[i(AirAct::Gun)]);
    a.bomb        = pad_pressed(s, bind[i(AirAct::Bomb)]);
    a.flares      = pad_pressed(s, bind[i(AirAct::Flares)]);
    a.exit        = pad_pressed(s, bind[i(AirAct::Exit)]);
    a.camera      = pad_pressed(s, bind[i(AirAct::Camera)]);
    a.gear        = pad_pressed(s, bind[i(AirAct::Gear)]);
    a.flaps_up    = pad_pressed(s, bind[i(AirAct::FlapsUp)]);
    a.flaps_down  = pad_pressed(s, bind[i(AirAct::FlapsDown)]);
    a.lights      = pad_pressed(s, bind[i(AirAct::Lights)]);
    a.afterburner = pad_pressed(s, bind[i(AirAct::Afterburner)]);
    a.brakes      = pad_pressed(s, bind[i(AirAct::Brakes)]);
    return a;
}

// Two actions of one table on the same button: the index of the later one, or -1. (-1 bindings never clash.)
inline int pad_conflict(const int* bind, int n) {
    for (int j = 1; j < n; ++j)
        for (int k = 0; k < j; ++k)
            if (bind[j] >= 0 && bind[j] == bind[k]) return j;
    return -1;
}

}  // namespace vibe::game
