#pragma once
// THE FILM CAMERA OF A TALK (2026-12-07; game/dialog.h, vk_engine/people/talk.cpp). Where the camera stands and
// what it frames for each kind of shot, from two heads alone: the person talked to (N) and the player (P). No engine
// types; tests/test_dialog.cpp [dialog].
//
// THE 180-DEGREE LINE: the line through the two heads. Every shot of one talk stands on the SAME side of it (`side`,
// +1 / -1, chosen once when the talk starts - the side with room), so the two always face each other across the
// screen: N looks to the left of the picture and P to the right, or the other way, in every cut.
//   Ots      over the player's shoulder onto N: the shoulder soft at one edge, N's face on the far upper third
//   Close    N alone, closer and with a longer lens: her face on the upper third, the room to look into on the side
//            the player is
//   Reverse  over N's shoulder onto the player (when he answers)
//   Two      both, from the side, wider (something done between them: the drink put on the counter)
//   Wide     a step further back and higher (an end)
// FRAMING: the subject is put where the shot wants it on the screen (thirds: x +-1/3, y +1/3 of the half picture),
// not in the middle. HANDHELD: a slow drift of a fraction of a degree and a centimetre (drift()).
#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/glm.hpp>

#include "game/dialog.h"

namespace vibe::game::film {

using dialog::Shot;

struct Pose {
    glm::vec3 eye{0.0f};
    glm::vec3 fwd{0.0f, 0.0f, -1.0f};
    float     fov = 40.0f;          // vertical, degrees
    glm::vec3 pivot{0.0f};          // where the camera is kept clear from (a ray pivot -> eye: walls, the counter)
    glm::vec3 subject{0.0f};        // what it frames ...
    float     fx = 0.0f, fy = 0.0f;  // ... and where on the screen (frame_dir)
};

inline glm::vec3 forward_of(float yaw, float pitch) { return glm::vec3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)); }
inline float yaw_of(glm::vec3 f) { return std::atan2(f.x, -f.z); }
inline float pitch_of(glm::vec3 f) { return std::asin(glm::clamp(f.y / std::max(glm::length(f), 1e-6f), -1.0f, 1.0f)); }

// The view direction from `eye` that puts `subject` at (x, y) on the screen (-1 .. 1 each way; y up), for a vertical
// field of view `fov` (degrees) and the picture's width / height.
inline glm::vec3 frame_dir(glm::vec3 eye, glm::vec3 subject, float fov, float aspect, float x, float y) {
    const glm::vec3 d = subject - eye;
    const float tv = std::tan(glm::radians(fov) * 0.5f), th = tv * aspect;
    const float dist_h = std::sqrt(d.x * d.x + d.z * d.z);
    // (yaw: turned away from the subject so that it lies x across; pitch: the same up and down. The yaw's tangent is
    //  taken in the plane of the view, so the offset is exact at the screen's middle row and near it.)
    const float yaw = yaw_of(d) - std::atan(x * th);
    const float pitch = std::atan2(d.y, std::max(dist_h, 1e-4f)) - std::atan(y * tv);
    return forward_of(yaw, pitch);
}

// The axis from P to N on the ground (unit), and the side vector (unit, level) of the chosen side.
inline glm::vec3 axis(glm::vec3 N, glm::vec3 P) {
    glm::vec3 a(N.x - P.x, 0.0f, N.z - P.z);
    const float l = glm::length(a);
    return l > 1e-4f ? a / l : glm::vec3(0.0f, 0.0f, -1.0f);
}
inline glm::vec3 side_vec(glm::vec3 a, float side) { return glm::normalize(glm::cross(a, glm::vec3(0.0f, 1.0f, 0.0f))) * (side < 0.0f ? -1.0f : 1.0f); }

// Where a picture point of the camera lies: which side of the screen `q` is on, as seen from `p` (+1 right, -1 left).
inline float screen_side(const Pose& p, glm::vec3 q) {
    const glm::vec3 r = glm::cross(p.fwd, glm::vec3(0.0f, 1.0f, 0.0f));
    return glm::dot(q - p.eye, r) >= 0.0f ? 1.0f : -1.0f;
}

// The camera of a shot. N, P: the eyes of the person and of the player; side: +1 / -1 (the line's side);
// aspect: the picture's width / height.
inline Pose shot(Shot s, glm::vec3 N, glm::vec3 P, float side, float aspect) {
    const glm::vec3 a = axis(N, P), S = side_vec(a, side), up(0.0f, 1.0f, 0.0f);
    const float sd = side < 0.0f ? -1.0f : 1.0f;
    // (on the screen of a camera that looks along +a, +S lies to the right when sd is +1: the subject at x = +sd / 3
    //  is on the side away from the near shoulder, which is at -sd)
    Pose p;
    switch (s == Shot::Auto ? Shot::Close : s) {
    case Shot::Ots:
        p.fov = 36.0f;
        p.eye = P - a * 0.80f + S * 0.46f + up * 0.10f;
        p.subject = N; p.fx = sd * 0.30f; p.fy = 0.30f;
        p.pivot = P + up * 0.10f;
        break;
    case Shot::Reverse:
        p.fov = 36.0f;
        p.eye = N + a * 0.72f + S * 0.44f + up * 0.10f;
        p.subject = P; p.fx = -sd * 0.30f; p.fy = 0.30f;
        p.pivot = N + up * 0.10f;
        break;
    case Shot::Two: {
        p.fov = 44.0f;
        const glm::vec3 mid = 0.5f * (N + P);
        const float gap = glm::length(glm::vec2(N.x - P.x, N.z - P.z));      // (back far enough that both are in the frame)
        p.eye = mid + S * std::max(2.3f, 1.05f * gap) + up * 0.05f;
        p.subject = mid - up * 0.10f; p.fx = 0.0f; p.fy = 0.22f;
        p.pivot = mid;
        break; }
    case Shot::Wide: {
        p.fov = 50.0f;
        const glm::vec3 mid = 0.5f * (N + P);
        const float gap = glm::length(glm::vec2(N.x - P.x, N.z - P.z));
        p.eye = mid + S * std::max(3.4f, 1.4f * gap) - a * 0.8f + up * 0.75f;
        p.subject = mid - up * 0.25f; p.fx = 0.0f; p.fy = 0.20f;
        p.pivot = mid;
        break; }
    case Shot::Close:
    default: {
        p.fov = 30.0f;
        // (in front of N toward the player, a little to the line's side, at her eye's height: she looks past the lens)
        const float d = std::min(1.25f, 0.62f * glm::length(glm::vec2(N.x - P.x, N.z - P.z)) + 0.15f);
        p.eye = N - a * d + S * 0.34f - up * 0.04f;
        p.subject = N; p.fx = sd * 0.24f; p.fy = 0.33f;
        p.pivot = N;
        break; }
    }
    p.fwd = frame_dir(p.eye, p.subject, p.fov, aspect, p.fx, p.fy);
    return p;
}

// The reverse shot while the player SAYS his line (2026-12-10): the same stand, a longer lens.
constexpr float kSpeakerFov = 25.0f;

// The camera moved (pulled in front of a wall): its view turned again so the subject stays where the shot wants it.
inline void reframe(Pose& p, float aspect) { p.fwd = frame_dir(p.eye, p.subject, p.fov, aspect, p.fx, p.fy); }

// A CLEAR VIEW OF THE FACE (2026-12-08, the owner: "the camera in the bar scene is in front of some kind of object on
// the bar, so we don't see the face while she speaks"). The shots are placed from the two heads alone, so a thing
// on the counter between the lens and her face - the blender, the beer taps, the ice bucket's bottle - could fill the
// picture. When a shot is placed (a cut, a new line) the lines from the lens to her face (eyes and mouth; for the
// over-the-shoulder also to the player's shoulder) are tested against the place's triangles near the two (talk.cpp
// talk_sight), and if one is blocked the nearest pose that sees clear is taken: the lens swung round what it frames
// (never across the 180-degree line), raised or lowered a little, brought closer - in order of how little the shot
// changes (fix_cost). None clear: the shot as it was (it is still pulled in front of walls).
struct Fix { float swing = 0.0f, raise = 0.0f, closer = 1.0f; };      // radians about the vertical through `about`; metres up; x distance
inline float fix_cost(const Fix& f) {
    return std::abs(f.swing) / glm::radians(7.0f) + std::abs(f.raise) / 0.08f * 1.2f + (1.0f - f.closer) / 0.15f * 1.5f;
}
// The candidates, cheapest first (the plain shot is the first).
inline std::vector<Fix> fix_candidates() {
    std::vector<Fix> v;
    for (float sw : { 0.0f, 7.0f, -7.0f, 14.0f, -14.0f, 21.0f, -21.0f, 28.0f, -28.0f, 36.0f, -36.0f })
        for (float up : { 0.0f, 0.08f, -0.07f, 0.16f, 0.26f })
            for (float nr : { 1.0f, 0.82f, 0.66f, 0.5f }) v.push_back(Fix{ glm::radians(sw), up, nr });
    std::stable_sort(v.begin(), v.end(), [](const Fix& a, const Fix& b) { return fix_cost(a) < fix_cost(b); });
    return v;
}
// What a shot is swung round: what it frames (her face; the player's for the reverse; the middle for two and wide).
inline glm::vec3 fix_about(const Pose& p) { return p.subject; }
// The shot moved by `f` (its view turned again to keep the framing).
inline Pose fix_apply(Pose p, const Fix& f, float aspect) {
    const glm::vec3 about = fix_about(p);
    glm::vec3 d = p.eye - about;
    const float c = std::cos(f.swing), s = std::sin(f.swing);
    d = glm::vec3(c * d.x - s * d.z, d.y, s * d.x + c * d.z);
    p.eye = about + d * f.closer + glm::vec3(0.0f, f.raise, 0.0f);
    reframe(p, aspect);
    return p;
}
// Still on the shot's side of the 180-degree line (S: side_vec of the talk): the lens at least `margin` m to that
// side of the line through what it is swung round, as the plain shot is (two and wide stand far to the side).
inline bool fix_keeps_side(const Pose& plain, const Pose& moved, glm::vec3 S, float margin = 0.08f) {
    const glm::vec3 about = fix_about(plain);
    const float d0 = glm::dot(plain.eye - about, S), d1 = glm::dot(moved.eye - about, S);
    return d0 <= margin ? d1 >= d0 - 1e-3f : d1 >= margin;
}
// Does the segment a -> b pass through the triangle (t0, t1, t2)? (Moller-Trumbore, both faces.)
inline bool segment_hits_tri(glm::vec3 a, glm::vec3 b, glm::vec3 t0, glm::vec3 t1, glm::vec3 t2) {
    const glm::vec3 d = b - a, e1 = t1 - t0, e2 = t2 - t0, pv = glm::cross(d, e2);
    const float det = glm::dot(e1, pv);
    if (std::abs(det) < 1e-12f) return false;
    const float inv = 1.0f / det;
    const glm::vec3 tv = a - t0;
    const float u = glm::dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    const glm::vec3 qv = glm::cross(tv, e1);
    const float v = glm::dot(d, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    const float t = glm::dot(e2, qv) * inv;
    return t > 0.0f && t < 1.0f;
}

// Does the segment a -> b pass within r of c? (The player's own head and shoulders: not in the place's triangles, and
// a lens swung round her face can put them in front of it.)
inline bool segment_hits_sphere(glm::vec3 a, glm::vec3 b, glm::vec3 c, float r) {
    const glm::vec3 d = b - a;
    const float t = glm::clamp(glm::dot(c - a, d) / std::max(glm::dot(d, d), 1e-9f), 0.0f, 1.0f);
    const glm::vec3 q = a + d * t - c;
    return glm::dot(q, q) < r * r;
}

// A handheld camera's drift at time t (seconds): small turns (radians) and a shift (metres), slow and never
// repeating quickly - sums of sines at unrelated rates. `amount` 1 = the talk's (about 0.25 degree, 6 mm).
struct Drift { float yaw = 0.0f, pitch = 0.0f, roll = 0.0f; glm::vec3 shift{0.0f}; };
inline Drift drift(float t, float amount) {
    auto n = [&](float a, float b, float c) { return 0.55f * std::sin(t * a + 1.3f) + 0.30f * std::sin(t * b + 0.4f) + 0.15f * std::sin(t * c + 2.1f); };
    Drift d;
    d.yaw = glm::radians(0.26f) * amount * n(0.61f, 1.37f, 2.9f);
    d.pitch = glm::radians(0.20f) * amount * n(0.53f, 1.21f, 3.3f);
    d.roll = glm::radians(0.18f) * amount * n(0.41f, 0.97f, 2.3f);
    d.shift = glm::vec3(n(0.37f, 1.1f, 2.6f), n(0.47f, 0.89f, 2.2f), n(0.29f, 1.3f, 3.1f)) * (0.006f * amount);
    return d;
}

// The ease of the camera's way in and out (smootherstep).
inline float ease(float x) { x = glm::clamp(x, 0.0f, 1.0f); return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f); }

}  // namespace vibe::game::film
