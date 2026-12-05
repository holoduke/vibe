#pragma once
// THE TRACTION CONTROL'S READING (2026-12-05 review; jeep.cpp "traction control" uses it, tests/test_cage_car.cpp holds it).
// A wheelspin is a driven wheel turning faster than the road: (wheel speed - road speed) / road speed (3 m/s at least).
// THROUGH A CHANGE OF GEAR the cage car's drivetrain (cage_car.cpp, "THE FLYWHEEL") keeps 1/2 I w^2 while the clutch is
// out: with the engine let go, a driven wheel's spin jumps x2.5 - 4 for the change's 0.2 - 0.4 s - not a wheel that
// lost the road. Read as one, every change up cut the throttle to 40 % (back at 6 a second). So while a change is under
// way the traction control holds what it had: it neither cuts further nor gives back.
#include <algorithm>
#include <cmath>

namespace vibe::traction {

// A wheel's spin read as wheelspin: how much faster than the road it turns (0: rolling; under 0: slower).
inline float spin_slip(float wheel_spin, float wheel_radius, float v_fwd) {
    return (std::abs(wheel_spin) * wheel_radius - std::abs(v_fwd)) / std::max(std::abs(v_fwd), 3.0f);
}

// The throttle's share the control allows from `slip` (spin_slip's most of the driven wheels): free up to `free_slip`,
// then off by `gain` a unit of slip, never under `floor_share`.
inline float cut_for(float slip, float free_slip, float gain, float floor_share) {
    return std::clamp(1.0f - (slip - free_slip) * gain, floor_share, 1.0f);
}

// Through a change of gear: the control's share stays where it was (`tc_now`) - no new cut from the drivetrain's jump.
inline float hold_through_shift(float cut, float tc_now, bool shifting) { return shifting ? tc_now : cut; }

}  // namespace vibe::traction
