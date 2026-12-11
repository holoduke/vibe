#pragma once
// THE INTRO'S LIZARD (2026-12-10, second version 2026-12-11; a story prop, not an NPC: game/story_seq.h
// `actor <name> lizard`, drawn by vk_engine/story/story.cpp). The model is twelve rigid parts made by
// tools/story/make_lizard.py, each about its own joint (assets/story/lizard/*.mesh); this header poses them from what
// the lizard is doing - pure maths, stepped with the scene's clock, no engine types (tests/test_story.cpp [story]).
// How a lizard moves, and so how this one does: nothing for a while, then something quick. The head SNAPS to a new
// direction (a turn of a fraction of a second, a tiny overshoot) and holds dead still; it walks in short bursts with
// stops between; it runs in a blur and stops dead; a push-up bob (the front legs straighten, the chest goes up and
// down) says "my stone"; the tail swings after the body with a lag that grows to its tip.
//   head <deg> <s>     turns its head (+ to its right) in s seconds (snappy: most of the turn in the first third)
//   tongue             two quick flicks of the tongue (0.5 s)
//   walk <m> <s>       steps forward m metres over s seconds, in bursts (go, stop, go), the trunk swaying with the gait
//   peek <m> <s>       the same, slower and smooth, the head raised (out from under a stone)
//   dart <deg> <m>     turns by deg in a tenth of a second and runs m metres at 2.4 m/s, legs a blur; the tail swings out
//   bob <n> <s>        n push-ups in s seconds
//   at <place> [yaw]   is put there (out of the picture between shots)
// The feet follow the surface under the body (surface(x, z): the ground, or the stone's top - the engine's).
// ON THE SURFACE (2026-12-11, intro3; the owner: "it floats a bit in the air"): the model's origin is its foot plane (the
// feet's soles 0.2 - 0.3 mm over it, the belly 4.6 mm), and the body used to stand level at the height under its middle -
// on the stone's dome the feet, the tail and the head hung in the air past the curve. lizard_pose now lays the trunk on
// the plane through the four feet's surface heights (pitch and roll), never with the belly in the surface, and bends each
// tail segment down (or up) onto the surface under its end. The engine's surface is the stone's own mesh (a height grid of
// its triangles) over the ground as drawn.
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace vibe::game::story {

// The joints (game coordinates of the model: x right, y up, z back - make_lizard.py's, x = X, y = Z, z = -Y).
namespace liz {
constexpr int kBody = 0, kHead = 1, kTongue = 2, kTail1 = 3, kTails = 5, kLegFL = 8, kLegFR = 9, kLegBL = 10, kLegBR = 11, kParts = 12;
inline const char* part_file(int i) {
    static const char* n[kParts] = { "body", "head", "tongue", "tail1", "tail2", "tail3", "tail4", "tail5", "leg_fl", "leg_fr", "leg_bl", "leg_br" };
    return n[i];
}
// (2026-12-11, third lizard: the model is made at the second one's size and scaled by kS - 24.3 cm snout to tail tip,
//  the owner's 20 - 25 cm; make_lizard.py K. Every length below that is the animal's own goes with it.)
constexpr float kS = 0.84f;
inline glm::vec3 g(float X, float Y, float Z) { return glm::vec3(X, Z, -Y) * kS; }
inline glm::vec3 neck()  { return g(0.0f, 0.060f, 0.0190f); }
inline glm::vec3 snout() { return g(0.0f, 0.0905f, 0.0172f); }
inline glm::vec3 tail(int k) {
    static const float y[kTails] = { -0.026f, -0.058f, -0.092f, -0.126f, -0.160f }, z[kTails] = { 0.0118f, 0.0082f, 0.0060f, 0.0047f, 0.0038f };
    return g(0.0f, y[k], z[k]);
}
inline glm::vec3 leg(int k) {           // fl, fr, bl, br
    static const float x[4] = { -0.0115f, 0.0115f, -0.0125f, 0.0125f }, y[4] = { 0.040f, 0.040f, -0.016f, -0.016f }, z[4] = { 0.0140f, 0.0140f, 0.0120f, 0.0120f };
    return g(x[k], y[k], z[k]);
}
}  // namespace liz

struct LizardAct { float t = 0; std::string what; float a = 0, b = 0; bool has_at = false; glm::vec3 at{0.0f}; bool has_yaw = false; float yaw = 0; };

struct Lizard {
    // where it is and which way it looks (radians; forward = (sin, 0, -cos))
    glm::vec3 pos{0.0f}; float yaw = 0.0f;
    // what it does now
    int act = -1; float act_t = 0.0f; float moved = 0.0f;
    float head_from = 0, head_to = 0, head_t = 0, head_dur = 0;   // the head's turn (radians)
    float tongue_t = -1.0f;                                      // since the flick began (< 0: in)
    float bob_t = -1.0f, bob_dur = 0.0f; int bob_n = 0;          // the push-ups (< 0: none)
    float phase = 0.0f;                                          // the gait (radians)
    float stride_k = 0.0f;                                       // how much of the gait shows (eased to 0 when it stops)
    float yaw_from = 0, yaw_to = 0;
    float speed = 0.0f;
    float time = 0.0f;
    float tail_yaw[liz::kTails] = {};                            // each tail segment's own heading in the world (it follows the one before)
    bool tail_init = false;
    size_t next = 0;                                             // the next act to start
    bool fast = false, peek = false;
};

// A snap: most of the way at once, a hair over, settled (u 0..1).
inline float liz_snap(float u) {
    u = std::clamp(u, 0.0f, 1.0f);
    const float e = 1.0f - std::pow(1.0f - u, 4.0f);
    return e + 0.06f * std::sin(u * 3.14159265f) * (1.0f - u);
}

// One step of dt seconds. acts sorted by time; surface(x, z) the height it stands on.
inline void lizard_step(Lizard& L, const std::vector<LizardAct>& acts, float dt, const std::function<float(float, float)>& surface) {
    L.time += dt;
    while (L.next < acts.size() && acts[L.next].t <= L.time) {
        const LizardAct& A = acts[L.next];
        if (A.what == "at") {
            if (A.has_at) L.pos = A.at;
            if (A.has_yaw) L.yaw = A.yaw;
            L.act = -1; L.speed = 0.0f; L.stride_k = 0.0f; L.tail_init = false;
        } else if (A.what == "head") {
            L.head_from = L.head_from + (L.head_to - L.head_from) * liz_snap(L.head_dur > 0 ? L.head_t / L.head_dur : 1.0f);
            L.head_to = glm::radians(A.a); L.head_t = 0.0f; L.head_dur = std::max(A.b, 0.05f);
        } else if (A.what == "tongue") {
            L.tongue_t = 0.0f;
        } else if (A.what == "bob") {
            L.bob_t = 0.0f; L.bob_n = std::max(1, int(A.a + 0.5f)); L.bob_dur = std::max(A.b, 0.2f);
        } else {          // walk, peek, dart
            L.act = int(L.next); L.act_t = 0.0f; L.moved = 0.0f;
            L.fast = A.what == "dart"; L.peek = A.what == "peek";
            L.yaw_from = L.yaw; L.yaw_to = L.yaw + (L.fast ? glm::radians(A.a) : 0.0f);
        }
        ++L.next;
    }
    L.head_t += dt;
    if (L.tongue_t >= 0.0f) { L.tongue_t += dt; if (L.tongue_t > 0.55f) L.tongue_t = -1.0f; }
    if (L.bob_t >= 0.0f) { L.bob_t += dt; if (L.bob_t > L.bob_dur) L.bob_t = -1.0f; }
    float want_speed = 0.0f;
    bool snap_stop = false;
    if (L.act >= 0) {
        const LizardAct& A = acts[size_t(L.act)];
        L.act_t += dt;
        const float dist = L.fast ? A.b : A.a;
        if (L.fast) {
            const float u = std::clamp(L.act_t / 0.10f, 0.0f, 1.0f);
            L.yaw = L.yaw_from + (L.yaw_to - L.yaw_from) * u * u * (3.0f - 2.0f * u);
            want_speed = L.act_t < 0.06f ? 0.0f : 2.4f;
        } else if (L.peek) {
            const float T = std::max(A.b, 0.1f);
            want_speed = dist / T * 1.15f * std::clamp(L.act_t / 0.25f, 0.0f, 1.0f);
        } else {
            // (a walk in bursts: 0.28 s of going, 0.22 s of stillness; the going pace makes the distance in the time)
            const float T = std::max(A.b, 0.1f);
            const float cyc = std::fmod(L.act_t, 0.5f);
            want_speed = cyc < 0.28f ? dist / (T * 0.56f) * 1.05f : 0.0f;
            snap_stop = cyc >= 0.28f;
        }
        if (L.moved >= dist) { L.act = -1; want_speed = 0.0f; snap_stop = true; }
    }
    // (a dart starts at once; a burst starts at once and stops dead; a peek eases)
    const float tau = (L.fast || (!L.peek && L.act >= 0) || snap_stop) ? 0.035f : 0.15f;
    const float k = 1.0f - std::exp(-dt / tau);
    L.speed += (want_speed - L.speed) * k;
    if (want_speed == 0.0f && L.speed < 0.004f) L.speed = 0.0f;
    const float step = L.speed * dt;
    L.moved += step;
    L.pos += glm::vec3(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)) * step;
    const float stride = L.fast ? 0.10f : 0.05f;
    L.phase = std::fmod(L.phase + step / stride * 6.2831853f, 6.2831853f * 64.0f);
    const float sk_to = L.speed > 0.005f ? 1.0f : 0.0f;
    L.stride_k += (sk_to - L.stride_k) * (1.0f - std::exp(-dt / 0.06f));
    // the tail: each segment's heading follows the one before it, a little later the further down (on a dart's turn
    // the tail swings wide and comes round after the body)
    if (!L.tail_init) { for (float& y : L.tail_yaw) y = L.yaw; L.tail_init = true; }
    float parent = L.yaw;
    for (int s = 0; s < liz::kTails; ++s) {
        const float tau_s = 0.035f + 0.022f * float(s) + (L.speed > 0.5f ? 0.0f : 0.02f);
        L.tail_yaw[s] += (parent - L.tail_yaw[s]) * (1.0f - std::exp(-dt / tau_s));
        // (a segment cannot fold back on the one before)
        L.tail_yaw[s] = parent + std::clamp(L.tail_yaw[s] - parent, glm::radians(-55.0f), glm::radians(55.0f));
        parent = L.tail_yaw[s];
    }
    if (surface) {
        const float h = surface(L.pos.x, L.pos.z);
        // (onto a lower surface it drops quickly, onto a higher one it climbs as fast as it goes)
        L.pos.y = L.pos.y > h ? std::max(h, L.pos.y - dt * 1.2f) : h;
    }
}

// The trunk's frame on the surface: the plane through the surface under its four feet (pitch, roll), its belly clear of
// the surface under its middle. fwd / right: its heading (level); lift: over the foot plane.
inline glm::mat4 liz_on_surface(glm::vec3 pos, glm::vec3 fwd, glm::vec3 right, float lift, const std::function<float(float, float)>& surface) {
    float h[4];
    for (int k = 0; k < 4; ++k) {
        const glm::vec3 j = liz::leg(k);
        const float out = ((k % 2 == 0) ? -0.010f : 0.010f) * liz::kS;                       // (the toes spread out past the shoulder)
        const glm::vec3 p = pos + right * (j.x + out) - fwd * j.z;
        h[k] = surface(p.x, p.z);
    }
    const float fz = -liz::leg(0).z, bz = -liz::leg(2).z;                        // (the shoulders 4 cm ahead, the hips 1.6 cm behind)
    const float wid = 2.0f * (liz::leg(1).x + 0.010f * liz::kS);
    const float front = 0.5f * (h[0] + h[1]), back = 0.5f * (h[2] + h[3]), left = 0.5f * (h[0] + h[2]), rgt = 0.5f * (h[1] + h[3]);
    const float pitch = std::clamp(std::atan2(front - back, fz - bz), -0.45f, 0.45f);
    const float roll = std::clamp(std::atan2(rgt - left, wid), -0.45f, 0.45f);
    float y = back + (front - back) * (-bz) / (fz - bz);                           // (the plane at the origin)
    // (the belly - 4.6 mm over the foot plane - never in the surface: under the middle and under the chest)
    y = std::max(y, surface(pos.x, pos.z) - 0.0035f * liz::kS);
    const glm::vec3 c = pos + fwd * (0.02f * liz::kS);
    y = std::max(y, surface(c.x, c.z) - 0.0035f * liz::kS - std::sin(pitch) * 0.02f * liz::kS);
    glm::mat4 B(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(pos.x, y + lift, pos.z, 1.0f));
    return B * glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1, 0, 0)) * glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0, 0, 1));
}

// The tongue's pitch against the head (radians, + up) for a head with the world matrix H: it points kTongueDown under
// the level in the world, never more than 40 degrees under the head's own axis and never over it.
// (make_lizard.py tongue_rel is the same rule, for its pictures.)
constexpr float kLizTongueDown = 0.12f;         // 7 degrees
inline float liz_tongue_pitch(const glm::mat4& H) {
    const glm::vec3 f = glm::normalize(glm::vec3(H * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const float head = std::asin(std::clamp(f.y, -1.0f, 1.0f));
    return std::clamp(-kLizTongueDown - head, glm::radians(-40.0f), 0.0f);
}

// The parts' matrices (world) for the lizard as it is, and how far the tongue is out (0 .. 1).
struct LizardPose { glm::mat4 part[liz::kParts]; float tongue = 0.0f; };
inline LizardPose lizard_pose(const Lizard& L, const std::function<float(float, float)>& surface = {}) {
    using glm::mat4; using glm::vec3; using glm::rotate; using glm::translate;
    LizardPose P;
    const float t = L.time;
    const float s = std::sin(L.phase);
    const float sk = L.stride_k;
    // the trunk sways with the gait; at rest only a breath (a lizard at rest is still)
    const float sway = sk * glm::radians(L.fast ? 11.0f : 8.0f) * s;
    const float yaw = L.yaw + sway;
    const vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
    // the push-up: the front of the trunk rises on straightened front legs and drops, n times
    float bob = 0.0f;
    if (L.bob_t >= 0.0f && L.bob_n > 0) {
        const float u = L.bob_t / L.bob_dur * float(L.bob_n);
        bob = std::pow(std::max(0.0f, std::sin(std::fmod(u, 1.0f) * 3.14159265f)), 0.7f);
    }
    // (raised a little while it runs: the legs straighten; a breath lifts the trunk by a fraction of a millimetre)
    const float lift = ((L.fast ? 0.0035f : 0.0010f) * sk + 0.00035f * std::sin(t * 2.4f) * (1.0f - sk)) * liz::kS;
    const float chest = glm::radians(13.0f) * bob;                 // the trunk pitched up about the hips
    mat4 B(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(L.pos + vec3(0.0f, lift - 0.0004f * liz::kS, 0.0f), 1.0f));
    if (surface) B = liz_on_surface(L.pos, fwd, right, lift - 0.0004f * liz::kS, surface);
    B = B * translate(mat4(1.0f), liz::leg(2) * vec3(0, 1, 1)) * rotate(mat4(1.0f), chest, vec3(1, 0, 0)) * translate(mat4(1.0f), -liz::leg(2) * vec3(0, 1, 1));
    P.part[liz::kBody] = B;
    // the head: up off the ground at rest (it looks about), its turn held against the trunk's sway, raised when peeking
    const float hu = L.head_dur > 0.0f ? L.head_t / L.head_dur : 1.0f;
    const float head_yaw = L.head_from + (L.head_to - L.head_from) * liz_snap(hu) - 0.7f * sway;
    const float head_pitch = glm::radians(9.0f) * (1.0f - sk) + (L.peek ? glm::radians(8.0f) : 0.0f) + (L.fast ? glm::radians(-3.0f) : 0.0f)
                             - chest * 0.6f;
    const mat4 H = B * translate(mat4(1.0f), liz::neck()) * rotate(mat4(1.0f), -head_yaw, vec3(0, 1, 0)) * rotate(mat4(1.0f), head_pitch, vec3(1, 0, 0));
    P.part[liz::kHead] = H;
    // the tongue: two flicks in half a second
    float tg = 0.0f;
    if (L.tongue_t >= 0.0f) {
        const float u = L.tongue_t;
        tg = std::max(0.0f, std::sin(std::min(u, 0.20f) / 0.20f * 3.14159f));
        if (u > 0.25f) tg = std::max(0.0f, std::sin(std::min(u - 0.25f, 0.20f) / 0.20f * 3.14159f)) * 0.85f;
    }
    P.tongue = tg;
    // (2026-12-11, liz4) It leaves the mouth LEVEL-TO-DOWN in the world, whatever the head's pitch: straight along the head's
    // axis, a head raised 9 - 17 degrees (on a trunk the stone tilts further) sent the tip 6 - 8 mm up - higher than the
    // top of the head, and seen head-on it stood over the head. The turn is about the point where it leaves the lips.
    P.part[liz::kTongue] = H * translate(mat4(1.0f), liz::snout() - liz::neck()) * rotate(mat4(1.0f), liz_tongue_pitch(H), vec3(1, 0, 0)) * glm::scale(mat4(1.0f), vec3(1.0f, 1.0f, std::max(tg, 0.02f)))
                           * translate(mat4(1.0f), vec3(0.0f, 0.0f, 0.003f * liz::kS));      // (its root a little inside the mouth)
    // the tail: a rest curve (an S lying on the ground), the heading lag of every segment, a wave down it with the gait
    const float rest[liz::kTails] = { glm::radians(5.0f), glm::radians(8.0f), glm::radians(6.0f), glm::radians(-4.0f), glm::radians(-9.0f) };
    mat4 T = B;
    vec3 prev(0.0f);
    float acc = yaw;                    // (the heading the chain has so far)
    for (int k = 0; k < liz::kTails; ++k) {
        const float wave = sk * glm::radians(L.fast ? 13.0f : 9.0f) * std::sin(L.phase - 0.8f * float(k + 1)) * (0.7f + 0.15f * float(k));
        const float follow = L.tail_init ? (L.tail_yaw[k] - acc) : 0.0f;        // (positive yaw = to its LEFT here: the rotation's sign)
        const float drift = glm::radians(1.2f) * std::sin(t * 0.45f + float(k)) * (1.0f - sk);
        const float a = rest[k] * (1.0f - 0.7f * sk) + wave + drift - follow + (k == 0 ? -sway * 0.8f : 0.0f);
        T = T * translate(mat4(1.0f), liz::tail(k) - prev) * rotate(mat4(1.0f), a, vec3(0, 1, 0));
        if (surface) {      // (down - or up - onto the surface under the segment's end, its own thickness over it)
            const vec3 end = k + 1 < liz::kTails ? liz::tail(k + 1) - liz::tail(k) : vec3(0.0f, -0.0016f, 0.034f) * liz::kS;
            const float len = glm::length(end);
            const vec3 e = vec3(T * glm::vec4(end, 1.0f));
            const float want = surface(e.x, e.z) + (k + 1 < liz::kTails ? liz::tail(k + 1).y : 0.0022f * liz::kS) * 0.85f;
            const float d = std::asin(std::clamp((e.y - want) / std::max(len, 1e-4f), -0.6f, 0.6f));
            T = T * rotate(mat4(1.0f), d, vec3(1, 0, 0));
        }
        if (k == 0) T = T * rotate(mat4(1.0f), -chest, vec3(1, 0, 0));      // (the tail stays on the ground through a push-up)
        acc -= a;
        prev = liz::tail(k);
        P.part[liz::kTail1 + k] = T;
    }
    // the legs: diagonal pairs (front left + back right, then the others) swing forward and back about the shoulder,
    // the one swinging forward lifted; in a push-up the front legs straighten (roll down under the chest)
    for (int k = 0; k < 4; ++k) {
        const bool left = (k % 2) == 0, front = k < 2;
        const bool pair_a = (k == 0 || k == 3);
        const float ph = pair_a ? 0.0f : 3.14159265f;
        const float sw = sk * glm::radians(L.fast ? 34.0f : 26.0f) * std::sin(L.phase + ph);
        const float up = sk * glm::radians(L.fast ? 24.0f : 18.0f) * std::max(0.0f, std::cos(L.phase + ph));
        const float push = front ? glm::radians(38.0f) * bob : 0.0f;
        const mat4 J = B * translate(mat4(1.0f), liz::leg(k))
                     * rotate(mat4(1.0f), (front ? chest : 0.0f) * -1.0f, vec3(1, 0, 0))
                     * rotate(mat4(1.0f), left ? -sw : sw, vec3(0, 1, 0))
                     * rotate(mat4(1.0f), left ? -(up - push) : (up - push), vec3(0, 0, 1));
        P.part[liz::kLegFL + k] = J;
    }
    return P;
}

}  // namespace vibe::game::story
