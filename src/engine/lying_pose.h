#pragma once
// LYING ON A SUNBED OR A TOWEL (the beach; 2026-12-06 in npc_world.cpp, here since 2026-12-10 so that the game, the
// offline table (`vibe_animbench <asset> lying`) and the unit tests ([lying]) pose the same body on the same bed).
// No clip: the animator's seat pose (CharacterAnimationInput::seated) with the hip frame tipped back, the trunk
// leaning further at the spine so that the back lies along the raised backrest (tools/beach make_beach.py sunbed: 32
// degrees from level, the seat point on the mattress 0.22 m in front of its hinge) or nearly flat on a towel; the
// legs along the mattress, heels on it; the hands where a resting body has them. And the bed as the limb guard meets
// it (anim/limb_guard.h World). No Vulkan, no engine state.
#include "engine/vk_engine/people/limb_world.h"

#include <glm/glm.hpp>

#include <cmath>

namespace vibe::lying {

struct Pose {
    glm::mat4 hip{1.0f};            // the hip frame in the world (x right, y up the trunk's line, z back), origin the hips
    glm::vec3 hand[2]{};            // the wrists, world (left, right)
    float     back = 22.0f;         // degrees the trunk leans further at the spine (seat_back)
    glm::vec3 heel[2]{}, ball[2]{}; // the feet, world (seat_heel_*, seat_ball_*)
    float     lie[2]{ 0.965f, 0.955f };      // the legs out this share of their own length (seat_lie_*)
    glm::vec3 fingers[2]{}, palm[2]{};     // the hands' lie, world: along the fingers, out of the palm (zero: the animator's own)
    uint8_t   settle = 0;                   // the arms the limb guard brings down onto what is under them (World::settle)
};

// pos: the seat point (on the mattress / the towel), fwd: toward the feet, right: the lying person's right (level, unit).
// belly: the hands on the belly, not beside the hips. draw: metres the right heel is drawn up (0 none).
// rest: the hands rest on the body / the bed (false: the fixed places of before 2026-12-10, to compare).
inline Pose pose(glm::vec3 pos, glm::vec3 fwd, glm::vec3 right, bool towel, bool belly, float draw, bool rest = true) {
    Pose p;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const float tip = glm::radians(towel ? 64.0f : 36.0f);
    const glm::vec3 y1 = up * std::cos(tip) - fwd * std::sin(tip), z1 = -fwd * std::cos(tip) - up * std::sin(tip);
    // (2026-12-06, "make poses of npcs better": the hips AT THE HINGE - the seat point is 0.22 m foot-ward of it.
    //  With the hips 0.27 m in front of the hinge the back, leaning as the backrest does, was a hand and a half
    //  above it: the trunk hung in the air. Somebody who lies back on a sunbed has the seat in the fold.)
    const glm::vec3 at = pos + fwd * (towel ? 0.0f : -0.13f) + up * 0.105f;
    p.hip = glm::mat4(glm::vec4(right, 0.0f), glm::vec4(y1, 0.0f), glm::vec4(z1, 0.0f), glm::vec4(at, 1.0f));
    // (the hands: on the belly - a hand's breadth over the trunk's line, a quarter of a metre up it from the hips -
    //  or on the mattress beside the hips; both follow the hips)
    const glm::vec3 hp = at - up * 0.105f;
    p.hand[0] = belly ? hp - right * 0.10f - fwd * (towel ? 0.20f : 0.15f) + up * (towel ? 0.24f : 0.33f) : hp - right * 0.27f + fwd * 0.08f + up * 0.07f;
    p.hand[1] = belly ? hp + right * 0.07f - fwd * (towel ? 0.16f : 0.11f) + up * (towel ? 0.25f : 0.34f) : hp + right * 0.27f + fwd * 0.10f + up * 0.07f;
    p.back = towel ? 14.0f : 22.0f;
    // THE HANDS REST (2026-12-10, the owner: "people on beach chairs are lying, but some have their hands half in the
    // air"; measured with `vibe_animbench <asset> lying`). The places above are the soldier's: a wrist 11 cm over the
    // hips' line is 1 cm inside his belly and 4 - 9 cm inside a MetaHuman woman's (her trunk lies lower on the seat) -
    // the limb guard then took the arm out the nearest way, SIDEWAYS: the elbow 11 cm out over the bed's edge, the hand
    // 6 - 8 cm over the belly; a wrist "7 cm over the mattress" beside the hips was 4 - 5 cm in the air on every body
    // that is not a MetaHuman, and nothing ever brought it down; and the hand itself pointed "forward and a little
    // down" in the MODEL's space - on a body tipped back 36 or 64 degrees that is fingers 25 - 50 degrees up into the
    // air. Now: the places are a little OUTSIDE any body (a hand's breadth over the belly along the trunk's own normal,
    // 10 cm over the mattress), the limb guard brings each hand down onto what is really under it on THIS body
    // (anim/limb_guard.h World::settle), and the hand is given its lie: on the belly across it, palm on it; beside the
    // hips flat on the mattress, fingers toward the feet.
    if (rest) {
        const float a = tip + glm::radians(p.back);
        const glm::vec3 t = up * std::cos(a) - fwd * std::sin(a), f = fwd * std::cos(a) + up * std::sin(a);      // (up the trunk, out of its front)
        if (belly) {
            p.hand[0] = at - right * 0.14f + t * 0.12f + f * 0.20f;      // (the left under the right, both on the belly - 27 cm up the trunk the right one lay on a woman's chest)
            p.hand[1] = at + right * 0.13f + t * 0.20f + f * 0.20f;
            p.fingers[0] = glm::normalize(right * 0.9f + t * 0.35f); p.fingers[1] = glm::normalize(-right * 0.9f + t * 0.35f);
            p.palm[0] = p.palm[1] = -f;
        } else {
            p.hand[0] = hp - right * 0.27f + fwd * 0.03f + up * 0.10f;      // (5 cm nearer the shoulder than before: a short arm reaches the mattress)
            p.hand[1] = hp + right * 0.27f + fwd * 0.05f + up * 0.10f;
            p.fingers[0] = glm::normalize(fwd + right * 0.12f); p.fingers[1] = glm::normalize(fwd - right * 0.12f);
            p.palm[0] = p.palm[1] = -up;
        }
        p.settle = 3;
    }
    // (the heels on the mattress - one leg a little drawn up on one in three - the toes up; the legs out as far as this
    //  body's own go - character_animator.h seat_lie_*)
    p.heel[0] = pos - right * 0.11f + fwd * 0.88f;
    p.heel[1] = pos + right * 0.12f + fwd * (0.86f - draw);
    p.ball[0] = p.heel[0] + up * 0.16f + fwd * 0.05f - right * 0.03f;
    p.ball[1] = p.heel[1] + up * 0.16f + fwd * 0.05f + right * 0.03f;
    p.lie[0] = 0.965f; p.lie[1] = draw > 0.0f ? 0.88f : 0.955f;
    return p;
}

// The bed for the limb guard: a towel on the ground, or a sunbed's mattress (flat to the feet, the back raised 32
// degrees from its hinge 0.22 m behind the seat point); they carry the body.
inline void boxes(anim::limb::World& w, const limbworld::Into& to, glm::vec3 pos, glm::vec3 fwd, glm::vec3 right, bool towel) {
    namespace lb = anim::limb;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const uint8_t all = lb::kArms | lb::kLegs | lb::kCarry;
    if (towel) { to.box(w, pos + fwd * 0.30f - up * 0.05f, glm::vec3(0.5f, 0.05f, 1.2f), right, up, -fwd, all); return; }
    const glm::vec3 hinge = pos - fwd * 0.22f;
    to.box(w, hinge + fwd * 0.60f - up * 0.05f, glm::vec3(0.33f, 0.05f, 0.60f), right, up, -fwd, all);
    const float c32 = std::cos(glm::radians(32.0f)), s32 = std::sin(glm::radians(32.0f));
    const glm::vec3 along = -fwd * c32 + up * s32, n = up * c32 + fwd * s32;
    to.box(w, hinge + along * 0.40f - n * 0.05f, glm::vec3(0.33f, 0.40f, 0.05f), right, along, n, all);
}

}  // namespace vibe::lying
