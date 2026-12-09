#pragma once
// SWAY (2026-12-09, agent "sway"; docs/ARCHITECTURE.md "Sway"): loose cloth and long hair that hang, lag and swing.
// The owner: "the women with these t-shirt dresses - they are not really moving". Until now every garment and every
// hair card was skinned rigidly to the body's joints.
//
// THE METHOD: SPRING BONES. The cook (tools/character/make_mh_people.py "SWAY") lays a few CHAINS of joints down each
// loose part - a ring of them round a skirt, a few down long hair, one down a pony tail - and skins the part's free
// vertices to the chains' bones (palette rows from kFirstRow on; a vertex keeps its four influences, the file format
// is unchanged). What a chain does is decided here, on the CPU, once a frame for the people near the eye:
//   - every chain joint has a TARGET: where the body's own skinning would carry it (its rest place blended through
//     the joints it rode on before - the cook stores them). With the joints AT their targets the part is drawn as it
//     always was: that is what everybody beyond the near people gets, at the cost of a few blends.
//   - near the eye the joints are particles: pulled to their targets by a spring, damped against the target's own
//     motion, pushed by the wind, hanging by gravity as far as the body is tilted out of its rest attitude, held at
//     their bone's length from the joint above, kept outside the person's capsules (engine/people_caps.h) and never
//     further from the target than a limit. Fixed-size sub-steps (at most kStepMax long): the same swing at any frame
//     rate. A jump of the root (a teleport, a first frame, a level switch) puts them back on their targets.
// Because the result is ordinary palette rows, everything that reads the palette agrees without a line of its own:
// the drawn mesh, the motion vectors (last frame's rows), the small shadow map and the ray-traced copy.
// No Vulkan, no engine: tests/test_sway.cpp.

#include "engine/people_caps.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::sway {

constexpr int kFirstRow = 96;       // a garment's chain bones: palette rows 96 .. 127 (after the MetaHuman extras, 66 .. 92)
constexpr int kHairRow = 128;       // the hair's: 128 .. 151
constexpr int kRows = 152;          // rows a character with sway has (vk_engine.h kSkinBones)
constexpr float kStepMax = 1.0f / 90.0f;   // the longest sub-step, seconds
constexpr int   kStepsMax = 6;      // sub-steps a frame at most (a frame longer than 67 ms is simulated as 67 ms)
constexpr float kJump = 1.2f;       // the root moved further than this in a frame: put back on the targets

struct Particle {
    glm::vec3 rest{ 0.0f };         // in the rest pose (model units, the engine's scale applied at load)
    int   bone[4] = { 0, 0, 0, 0 }; // the joints (palette rows) that carry its target
    float w[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
};

struct Chain {
    int   row = 0;                  // the first bone's palette row; bone k runs from particle k to k + 1
    int   first = 0, bones = 0;     // particles first .. first + bones (the first is the root: always on its target)
    float stiff = 60.0f;            // the spring to the target, 1 / s^2 (60: a swing of 0.8 s)
    float zeta = 0.35f;             // damping ratio against the target's own motion
    float wind = 0.6f;              // how much of the air's motion it takes, 1 / s
    float limit = 0.25f;            // never further from the target than this x (its place along the chain), model units
    float radius = 0.012f;          // the particle's own radius against the capsules, model units
    uint32_t caps = 0;              // which of the person's capsules it collides with (people_caps.h order), a bit each
};

struct Def {
    std::vector<Particle> p;
    std::vector<Chain> c;
    std::vector<float> clear;       // per particle x people_caps::kCaps: how near the capsule's axis it may come, as a share of
                                    // (capsule radius x kCapGrow + its own) - under 1 where the rest pose already has it nearer
    bool empty() const { return c.empty(); }
    int  last_row() const;          // one past the highest bone row
};
constexpr float kCapGrow = 1.12f;   // the light's capsules lie inside the skin: this much stouter for the cloth

// The cook's text ("sway 1", "chain <row> <bones> <stiff> <zeta> <wind> <limit> <radius> <caps>", then bones + 1 lines
// "p <x y z> <b0 w0 b1 w1 b2 w2 b3 w3>"). `scale`: the engine's scale of the model. False (and why) when it is not one.
bool parse(std::string_view text, float scale, Def& out, std::string* why = nullptr);
// Two sets as one (a body's and its hair's: their rows do not meet).
void append(Def& to, const Def& more);
// With the capsules of the REST pose: fills Def::clear (a hem that lies on the thigh at rest is not thrown off it).
void fit_clearance(Def& d, const people_caps::Capsule* rest_caps);

struct Env {
    glm::vec3 wind{ 0.0f };         // the air's velocity, m / s (world)
    float time = 0.0f;              // for the gusts
    float gravity = 9.81f;
};

struct State {
    std::vector<glm::vec3> x, v;    // the particles, world
    std::vector<glm::vec3> target;  // last frame's targets, world (the sub-steps go from them to this frame's)
    float blend = 0.0f;             // 0 on the targets .. 1 simulated (eased in after a reset and when someone comes near)
    bool  live = false;             // has a state to go on from
};

// One row (3 vec4) applied to a point / its turn.
glm::vec3 row_point(const glm::vec4* r, glm::vec3 p);
glm::mat3 row_turn(const glm::vec4* r);

// The targets in model space: each particle's rest place through the joints it rides on. rows: the character's
// palette rows (3 vec4 a joint; rest -> posed, model space).
void targets(const Def& d, std::span<const glm::vec4> rows, std::vector<glm::vec3>& out);

// One frame of the simulation. target: this frame's targets in the WORLD; tilt[i]: the turn (rest -> now, world) of the
// joint particle i mostly rides on; caps: the person's capsules in the world (nullptr: none), cap_scale: how much stouter
// than people_caps' they count (kCapGrow x the drawn size); unit: metres a model unit (the drawn scale). `near` eases
// the blend up (true) or down. After it s.x are the simulated particles; use blended() for what is drawn.
void step(const Def& d, State& s, std::span<const glm::vec3> target, std::span<const glm::mat3> tilt,
          const people_caps::Capsule* caps, float cap_scale, float unit, const Env& env, float dt, bool near_eye);
// What is drawn: the targets, eased to the simulated places by the state's blend.
void blended(const State& s, std::span<const glm::vec3> target, std::vector<glm::vec3>& out);

// The chains' palette rows for the joints at `pos` (model space): bone k carries its rest segment onto the segment
// pos[k] -> pos[k + 1], turned about it as the joint its lower end mostly rides on. rows must reach last_row().
void write_rows(const Def& d, std::span<const glm::vec3> pos, std::span<glm::vec4> rows);

}  // namespace vibe::sway
