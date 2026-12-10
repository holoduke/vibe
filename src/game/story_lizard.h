#pragma once
// THE INTRO'S LIZARD (2026-12-10; a story prop, not an NPC: game/story_seq.h `actor <name> lizard`, drawn by
// vk_engine/story/story_props.cpp). The model is ten rigid parts made by tools/story/make_lizard.py, each about its
// own joint (assets/story/lizard/*.mesh); this header poses them from what the lizard is doing - pure maths, stepped
// with the scene's clock, no engine types (tests/test_story.cpp [story]).
//   head <deg> <s>     turns its head (+ to its right) over s seconds and holds it there
//   tongue             two quick flicks of the tongue (0.5 s)
//   walk <m> <s>       a few slow steps forward: the diagonal legs together, the trunk and tail swaying with the gait
//   peek <m> <s>       the same, slower, the head raised (out from under a stone)
//   dart <deg> <m>     turns by deg in a tenth of a second and runs m metres at 2.4 m/s, legs a blur
//   at <place> [yaw]   is put there (out of the picture between shots)
// The feet follow the surface under the body (surface(x, z): the ground, or the stone's top - the engine's).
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
constexpr int kBody = 0, kHead = 1, kTongue = 2, kTail1 = 3, kTail2 = 4, kTail3 = 5, kLegFL = 6, kLegFR = 7, kLegBL = 8, kLegBR = 9, kParts = 10;
inline const char* part_file(int i) {
    static const char* n[kParts] = { "body", "head", "tongue", "tail1", "tail2", "tail3", "leg_fl", "leg_fr", "leg_bl", "leg_br" };
    return n[i];
}
inline glm::vec3 g(float X, float Y, float Z) { return glm::vec3(X, Z, -Y); }
inline glm::vec3 neck()  { return g(0.0f, 0.060f, 0.016f); }
inline glm::vec3 snout() { return g(0.0f, 0.094f, 0.0125f); }
inline glm::vec3 tail(int k) { static const float y[3] = { -0.048f, -0.095f, -0.142f }, z[3] = { 0.013f, 0.0125f, 0.012f }; return g(0.0f, y[k], z[k]); }
inline glm::vec3 leg(int k) {           // fl, fr, bl, br
    static const float x[4] = { -0.012f, 0.012f, -0.013f, 0.013f }, y[4] = { 0.040f, 0.040f, -0.036f, -0.036f }, z[4] = { 0.014f, 0.014f, 0.013f, 0.013f };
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
    float phase = 0.0f;                                          // the gait (radians)
    float stride_k = 0.0f;                                       // how much of the gait shows (eased to 0 when it stops)
    float yaw_from = 0, yaw_to = 0;
    float speed = 0.0f;
    float time = 0.0f;
    size_t next = 0;                                             // the next act to start
    bool fast = false, peek = false;
};

// One step of dt seconds. acts sorted by time; surface(x, z) the height it stands on.
inline void lizard_step(Lizard& L, const std::vector<LizardAct>& acts, float dt, const std::function<float(float, float)>& surface) {
    L.time += dt;
    while (L.next < acts.size() && acts[L.next].t <= L.time) {
        const LizardAct& A = acts[L.next];
        if (A.what == "at") {
            if (A.has_at) L.pos = A.at;
            if (A.has_yaw) L.yaw = A.yaw;
            L.act = -1; L.speed = 0.0f; L.stride_k = 0.0f;
        } else if (A.what == "head") {
            L.head_from = L.head_from + (L.head_to - L.head_from) * std::clamp(L.head_dur > 0 ? L.head_t / L.head_dur : 1.0f, 0.0f, 1.0f);
            L.head_to = glm::radians(A.a); L.head_t = 0.0f; L.head_dur = std::max(A.b, 0.05f);
        } else if (A.what == "tongue") {
            L.tongue_t = 0.0f;
        } else {          // walk, peek, dart
            L.act = int(L.next); L.act_t = 0.0f; L.moved = 0.0f;
            L.fast = A.what == "dart"; L.peek = A.what == "peek";
            L.yaw_from = L.yaw; L.yaw_to = L.yaw + (L.fast ? glm::radians(A.a) : 0.0f);
        }
        ++L.next;
    }
    L.head_t += dt;
    if (L.tongue_t >= 0.0f) { L.tongue_t += dt; if (L.tongue_t > 0.55f) L.tongue_t = -1.0f; }
    float want_speed = 0.0f;
    if (L.act >= 0) {
        const LizardAct& A = acts[size_t(L.act)];
        L.act_t += dt;
        const float dist = L.fast ? A.b : A.a;
        if (L.fast) {
            const float u = std::clamp(L.act_t / 0.10f, 0.0f, 1.0f);
            L.yaw = L.yaw_from + (L.yaw_to - L.yaw_from) * u * u * (3.0f - 2.0f * u);
            want_speed = L.act_t < 0.06f ? 0.0f : 2.4f;
        } else {
            // (a slow walk: a steady pace that gets going and stops softly)
            const float T = std::max(A.b, 0.1f);
            want_speed = dist / T * 1.15f * std::clamp(L.act_t / 0.25f, 0.0f, 1.0f);
        }
        if (L.moved >= dist) { L.act = -1; want_speed = 0.0f; }
    }
    // (a dart starts at once; a walk eases)
    const float k = L.fast ? 1.0f - std::exp(-dt / 0.04f) : 1.0f - std::exp(-dt / 0.15f);
    L.speed += (want_speed - L.speed) * k;
    if (L.act < 0 && want_speed == 0.0f && L.speed < 0.004f) L.speed = 0.0f;
    const float step = L.speed * dt;
    L.moved += step;
    L.pos += glm::vec3(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)) * step;
    const float stride = L.fast ? 0.11f : 0.055f;
    L.phase = std::fmod(L.phase + step / stride * 6.2831853f, 6.2831853f * 64.0f);
    const float sk_to = L.speed > 0.005f ? 1.0f : 0.0f;
    L.stride_k += (sk_to - L.stride_k) * (1.0f - std::exp(-dt / 0.12f));
    if (surface) {
        const float h = surface(L.pos.x, L.pos.z);
        // (onto a lower surface it drops quickly, onto a higher one it climbs as fast as it goes)
        L.pos.y = L.pos.y > h ? std::max(h, L.pos.y - dt * 1.2f) : h;
    }
}

// The ten parts' matrices (world) for the lizard as it is, and how far the tongue is out (0 .. 1).
struct LizardPose { glm::mat4 part[liz::kParts]; float tongue = 0.0f; };
inline LizardPose lizard_pose(const Lizard& L) {
    using glm::mat4; using glm::vec3; using glm::rotate; using glm::translate;
    LizardPose P;
    const float t = L.time;
    const float s = std::sin(L.phase), c = std::cos(L.phase);
    const float sk = L.stride_k;
    // the trunk sways with the gait; at rest a slow breath and the odd shift of weight
    const float sway = sk * glm::radians(L.fast ? 9.0f : 7.0f) * s;
    const float idle = (1.0f - sk) * glm::radians(1.2f) * std::sin(t * 0.9f);
    const float yaw = L.yaw + sway + idle;
    const vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
    // (raised a little while it runs: the legs straighten; a breath lifts the trunk by a fraction of a millimetre)
    const float lift = (L.fast ? 0.004f : 0.0015f) * sk + 0.0004f * std::sin(t * 2.6f) * (1.0f - sk);
    mat4 B(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(L.pos + vec3(0.0f, lift - 0.008f, 0.0f), 1.0f));      // (-8 mm: the belly low, the toes on the surface - make_lizard.py)
    P.part[liz::kBody] = B;
    // the head: its turn, against the trunk's sway (it keeps looking where it looks), raised when peeking
    const float hu = L.head_dur > 0.0f ? std::clamp(L.head_t / L.head_dur, 0.0f, 1.0f) : 1.0f;
    const float head_yaw = L.head_from + (L.head_to - L.head_from) * hu * hu * (3.0f - 2.0f * hu) - 0.7f * sway;
    const float head_pitch = (L.peek ? glm::radians(10.0f) : 0.0f) + glm::radians(1.5f) * std::sin(t * 0.7f + 1.0f) * (1.0f - sk)
                             + (L.fast ? glm::radians(-4.0f) : 0.0f);
    const mat4 H = B * translate(mat4(1.0f), liz::neck()) * rotate(mat4(1.0f), -head_yaw, vec3(0, 1, 0)) * rotate(mat4(1.0f), head_pitch, vec3(1, 0, 0));
    P.part[liz::kHead] = H;
    // the tongue: two flicks in half a second
    float tg = 0.0f;
    if (L.tongue_t >= 0.0f) {
        const float u = L.tongue_t;
        tg = std::max(0.0f, std::sin(std::min(u, 0.22f) / 0.22f * 3.14159f));
        if (u > 0.26f) tg = std::max(0.0f, std::sin(std::min(u - 0.26f, 0.22f) / 0.22f * 3.14159f)) * 0.85f;
    }
    P.tongue = tg;
    P.part[liz::kTongue] = H * translate(mat4(1.0f), liz::snout() - liz::neck()) * glm::scale(mat4(1.0f), vec3(1.0f, 1.0f, std::max(tg, 0.02f)))
                           * translate(mat4(1.0f), vec3(0.0f, 0.0f, 0.004f));      // (its root a little inside the mouth)
    // the tail: a rest curve to one side, a wave that runs down it with the gait (lagging, growing to the tip)
    const float rest[3] = { glm::radians(4.0f), glm::radians(7.0f), glm::radians(10.0f) };
    mat4 T = B;
    vec3 prev(0.0f);
    for (int k = 0; k < 3; ++k) {
        const float wave = sk * glm::radians(L.fast ? 16.0f : 11.0f) * std::sin(L.phase - 0.9f * float(k + 1)) * (0.8f + 0.3f * float(k));
        const float drift = glm::radians(2.0f) * std::sin(t * 0.5f + float(k)) * (1.0f - sk);
        T = T * translate(mat4(1.0f), liz::tail(k) - prev) * rotate(mat4(1.0f), -sway * 0.8f * (k == 0 ? 1.0f : 0.0f) + rest[k] * (1.0f - 0.7f * sk) + wave + drift, vec3(0, 1, 0));
        prev = liz::tail(k);
        P.part[liz::kTail1 + k] = T;
    }
    // the legs: diagonal pairs (front left + back right, then the others) swing forward and back about the shoulder,
    // the one swinging forward lifted off the ground
    for (int k = 0; k < 4; ++k) {
        const bool left = (k % 2) == 0, front = k < 2;
        const bool pair_a = (k == 0 || k == 3);
        const float ph = pair_a ? 0.0f : 3.14159265f;
        const float sw = sk * glm::radians(L.fast ? 32.0f : 24.0f) * std::sin(L.phase + ph) + (front ? 0.0f : glm::radians(-6.0f));
        const float up = sk * glm::radians(L.fast ? 22.0f : 16.0f) * std::max(0.0f, std::cos(L.phase + ph));
        const mat4 J = B * translate(mat4(1.0f), liz::leg(k))
                     * rotate(mat4(1.0f), left ? -sw : sw, vec3(0, 1, 0))
                     * rotate(mat4(1.0f), left ? -up : up, vec3(0, 0, 1));
        P.part[liz::kLegFL + k] = J;
    }
    return P;
}

}  // namespace vibe::game::story
