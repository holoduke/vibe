#pragma once
// A STRUCK CAR THAT NOBODY STEERS, ON ITS FOUR TYRES (2026-12-09, the owner: "the player must be able to push other cars
// better; sometimes they can't be moved at all"). Plain numbers, no engine (tests/test_car_crash.cpp, tag [crash]).
//
// What was there: a struck car (jeep.cpp cars_collide's shove, npc's `knock`, the commuters' `knock`) lost 5 - 6 m/s
// every second whichever way it went - a car shunted from behind stopped as fast as one thrown sideways, as if its
// four wheels were locked, and a parked car leaned on gave way at a walk at most.
//
// The rule: along its own axis a car ROLLS - its brakes let go for a moment after a blow (`kLooseTime`, the driver
// stunned, a parked car's handbrake not holding against a shunt): rolling resistance and drag only (`kRollLoose`);
// after that the brakes are on again (`kRollBraked`). Across its axis the tyres SCRUB (`kScrub`, ~0.5 g). Its
// turning dies away by `kSpinDecay`.
//
// And LEANING ON A CAR under power (`push_accel`): the pusher's drive force moves both cars, so the pair speeds up
// by that force over the two masses together - a light car pushes a heavy one slowly, a heavy one a light one
// nearly as fast as it drives alone.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::npc::car_slide {

constexpr float kRollLoose  = 0.6f;    // m/s2 along the car, brakes off (rolling resistance, a little drag)
constexpr float kRollBraked = 6.0f;    // m/s2 along the car, brakes on again
constexpr float kScrub      = 5.0f;    // m/s2 across it: the tyres slide (half a g: they scrub, partly rolling)
constexpr float kSpinDecay  = 3.0f;    // rad/s2
constexpr float kLooseTime  = 1.5f;    // s after a blow (or a push) the brakes are off

// One step of the slide. `v` world speed on the ground plan, `w` turning (rad/s), `fwd` the car's nose (unit),
// `loose` the seconds of loose brakes left (counted down here).
inline void step(glm::vec2& v, float& w, glm::vec2 fwd, float& loose, float dt) {
    if (dt <= 0.0f) return;
    const float fl = glm::length(fwd);
    if (fl > 1e-4f) fwd /= fl; else fwd = glm::vec2(0.0f, -1.0f);
    float along = glm::dot(v, fwd);
    glm::vec2 side = v - fwd * along;
    const float da = (loose > 0.0f ? kRollLoose : kRollBraked) * dt;
    along = std::abs(along) > da ? along - std::copysign(da, along) : 0.0f;
    const float sl = glm::length(side);
    side = sl > kScrub * dt ? side * ((sl - kScrub * dt) / sl) : glm::vec2(0.0f);
    v = fwd * along + side;
    w = std::abs(w) > kSpinDecay * dt ? w - std::copysign(kSpinDecay * dt, w) : 0.0f;
    loose = std::max(0.0f, loose - dt);
}

// How fast a car pushing another speeds the pair up (m/s2): `throttle` 0..1, `a_drive` what the pusher's drive gives
// it alone (traction-limited in a low gear), the two masses.
constexpr float kDriveAccel = 4.5f;    // m/s2: a car's own pull at full throttle in first gear on tarmac
inline float push_accel(float throttle, float m_pusher, float m_pushed, float a_drive = kDriveAccel) {
    if (m_pusher <= 0.0f || m_pushed <= 0.0f) return 0.0f;
    return std::clamp(throttle, 0.0f, 1.0f) * a_drive * m_pusher / (m_pusher + m_pushed);
}

}  // namespace vibe::npc::car_slide
