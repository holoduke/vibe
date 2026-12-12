#pragma once
// HOW A HELD LOOK IS SHARED OUT (2026-12-12, agent "gaze"; the owner on Ritler at the bus's window, `gaze 60 -10`: "the
// position is a bit weird. The shoulders and neck"). Pure rule for CharacterAnimator::hold_look (life_layers.cpp), kept
// here so it can be tested on its own (tests/anim/test_look_split.cpp).
//
// The first version gave the eyes 12 % of any turn and the neck and head nearly all of the rest: at 60 degrees, measured
// on the seat, the eyes 7, the trunk 13 and neck + head 43 - more than a neck turns in comfort, with eyes that hardly moved. A person who looks out of a side window does it
// the other way round: the EYES go first and far (they are free), the head and neck follow to what is comfortable, and
// the trunk comes round for the rest, the shoulders with it. So, for a turn of `yaw` (radians, + to the right):
//   - up to kSmall (20 degrees) nothing is different from the first version (eyes 0.12, chest 0.12 of the rest, the rest
//     neck 0.40 / head 0.60): a small look stays what it was;
//   - past it the eyes take kEyeGain of every further radian until they are at kEyeMax (17 degrees, where the white
//     of the eye still shows on both sides);
//   - of what the eyes leave, the chest takes 0.12 and kChestGain of what is past kSmall, to about 20 degrees at the widest look (a seated
//     trunk turns that far against the back of a seat; kChestMax, 22, is a guard that kYawMax does not reach) - the first 0.12 over Spine1 / Spine2 as it was, the rest
//     over all three spine joints, so that the trunk winds up from the waist and the shoulders come round with it;
//   - what is left is the neck's (kNeckShare) and the head's, never more than kHeadNeckMax (40 degrees) together.
// The parts always add up to the turn that was asked (within kYawMax), each is continuous and never shrinks as the turn
// grows, and none goes past its limit. At 60 degrees: eyes 17, trunk 13, neck 12, head 18.
// Up and down (`pitch`, + up) is small and stays as it was: eyes 0.12, a tenth of the rest in the chest, neck 0.35 / head 0.65.
#include <algorithm>
#include <cmath>

namespace vibe::anim {

struct LookSplit {
    // radians, signed like the turn asked for; yaw: eyes + spine + spine1 + spine2 + neck + head = the turn
    float eyes = 0.0f, spine = 0.0f, spine1 = 0.0f, spine2 = 0.0f, neck = 0.0f, head = 0.0f;
    // pitch: eyes_p + chest_p + neck_p + head_p = the pitch (the chest's share on Spine2)
    float eyes_p = 0.0f, chest_p = 0.0f, neck_p = 0.0f, head_p = 0.0f;
    float chest() const { return spine + spine1 + spine2; }                 // the trunk's turn: what the shoulders show
    float body() const { return chest() + neck + head; }                    // where the face points, without the eyes
    float body_p() const { return chest_p + neck_p + head_p; }
};

namespace look {
constexpr float kYawMax = 1.31f, kPitchUp = 0.45f, kPitchDown = 0.60f;      // what may be asked: 75 degrees, 26 up, 34 down
constexpr float kSmall = 0.35f;                                             // up to here: the first version's shares
constexpr float kEyeShare = 0.12f, kEyeGain = 0.45f, kEyeMax = 0.30f;
constexpr float kChestShare = 0.12f, kChestGain = 0.35f, kChestMax = 0.38f;
constexpr float kNeckShare = 0.40f, kHeadNeckMax = 0.70f;
}  // namespace look

inline LookSplit look_split(float yaw, float pitch) {
    using namespace look;
    LookSplit s;
    const float sign = yaw < 0.0f ? -1.0f : 1.0f;
    const float a = std::min(std::abs(yaw), kYawMax);
    float eyes = std::min(kEyeShare * a + (kEyeGain - kEyeShare) * std::max(0.0f, a - kSmall), kEyeMax);
    const float b = a - eyes;                                               // chest, neck and head together
    const float chest_base = kChestShare * b;
    float chest_more = std::min(kChestGain * std::max(0.0f, b - kSmall), kChestMax - chest_base);
    float rest = b - chest_base - chest_more;
    if (rest > kHeadNeckMax) {                                              // (not within kYawMax with these numbers: the trunk, then the eyes)
        const float over = rest - kHeadNeckMax, to_chest = std::min(over, kChestMax - chest_base - chest_more);
        chest_more += to_chest; eyes += over - to_chest; rest = kHeadNeckMax;
    }
    s.eyes = sign * eyes;
    s.spine = sign * 0.30f * chest_more;
    s.spine1 = sign * (0.35f * chest_base + 0.35f * chest_more);
    s.spine2 = sign * (0.65f * chest_base + 0.35f * chest_more);
    s.neck = sign * kNeckShare * rest;
    s.head = sign * (1.0f - kNeckShare) * rest;
    const float p = std::clamp(pitch, -kPitchDown, kPitchUp);
    s.eyes_p = kEyeShare * p;
    const float bp = p - s.eyes_p;
    s.chest_p = 0.10f * bp;
    s.neck_p = 0.35f * (bp - s.chest_p);
    s.head_p = 0.65f * (bp - s.chest_p);
    return s;
}

}  // namespace vibe::anim
