// AIM ASSIST FOR THE CONTROLLER (2026-12-06, the owner: "enable auto aim for controller users").
//
// A thumb stick turns the view at a speed, a mouse by a distance: on a stick, staying on a target that
// moves is hard. What console shooters do about it, and what is here, are four small helps that never
// take the aim away from the player:
//
//   FRICTION   the look stick turns the view slower while the reticle is on or near a target
//              (`friction`): the target is not passed over, fine corrections become possible.
//   PULL       while the player gives input (moves or looks), the view follows a share of the
//              target's motion across the screen - his own strafing included (`Tracker::pull`). It
//              adds nothing when the target stands still on the screen and never centres by itself.
//   SNAP       when the sights are raised, the view turns most of the way to the nearest target in a
//              small cone, over a moment (`Snap`).
//   BEND       a shot that would pass a target closely is turned just into it, with the lead a slow
//              bolt needs (`bend`).
//
// WHO IS A TARGET is the engine's business (player/aim_assist.cpp): only what is hostile to the player,
// in range of the weapon in the hand, and IN SIGHT - `pick` asks a predicate for the line of sight, the
// best candidates first, so a target behind a wall is never chosen and never hides the one beside it.
// Angles in radians; yaw 0 looks toward -z, as the player's; pitch up is positive.
// Pure arithmetic, no engine types. tests/test_aim_assist.cpp, tag [aimassist].
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::game::aim {

enum class Weapon : uint8_t { Laser, Rifle };
enum class Kind : uint8_t { Person, Vehicle, Aircraft };

struct Target {
    uint32_t  id = 0;            // stable from frame to frame (the tracker's key)
    Kind      kind = Kind::Person;
    glm::vec3 pos{0.0f};         // what to aim at (a person's chest)
    glm::vec3 vel{0.0f};         // m/s
    float     radius = 0.35f;    // how big it is, as a sphere
    bool      hostile = false;   // only these are ever chosen
};

// The settings' strength: 0 off, 1 light, 2 normal, 3 strong.
constexpr int kOff = 0, kLight = 1, kNormal = 2, kStrong = 3;
inline const char* strength_name(int s) {
    static const char* const k[] = { "Off", "Light", "Normal", "Strong" };
    return k[std::clamp(s, 0, 3)];
}

struct Tuning {
    float range[3]{};            // per Kind: how far the weapon is helped (m)
    float friction_min = 1.0f;   // the look speed left with the reticle on the target (1: none)
    float friction_margin = 0.0f;// beyond the target's edge the friction fades out over this angle
    float pull = 0.0f;           // the share of the target's motion across the view that is followed
    float pull_margin = 0.0f;    // ... fading out over this angle beyond its edge
    float pull_rate = 0.0f;      // ... and never faster than this (rad/s)
    float snap_cone = 0.0f;      // raising the sights: targets within this angle of the reticle
    float snap_share = 0.0f;     // ... the view turns this share of the way to it
    float snap_time = 0.14f;     // ... over this long (s)
    float bend_margin = 0.0f;    // a shot passing within this angle of the target's edge is turned into it
    bool  on() const { return friction_min < 1.0f || pull > 0.0f || snap_cone > 0.0f || bend_margin > 0.0f; }
};

inline Tuning tuning(int strength, Weapon w) {
    Tuning t;
    strength = std::clamp(strength, 0, 3);
    if (strength == kOff) return t;
    constexpr float d2r = 0.01745329252f;
    const int i = strength - 1;
    static const float kFric[3]   = { 0.75f, 0.55f, 0.40f };
    static const float kFricM[3]  = { 2.0f, 3.0f, 4.0f };
    static const float kPull[3]   = { 0.25f, 0.45f, 0.65f };
    static const float kPullM[3]  = { 2.5f, 3.5f, 5.0f };
    static const float kPullR[3]  = { 40.0f, 60.0f, 90.0f };
    static const float kSnapC[3]  = { 5.0f, 8.0f, 11.0f };
    static const float kSnapS[3]  = { 0.70f, 0.85f, 1.00f };
    static const float kBend[3]   = { 0.5f, 1.0f, 1.6f };
    t.friction_min = kFric[i];  t.friction_margin = kFricM[i] * d2r;
    t.pull = kPull[i];          t.pull_margin = kPullM[i] * d2r;   t.pull_rate = kPullR[i] * d2r;
    t.snap_cone = kSnapC[i] * d2r;  t.snap_share = kSnapS[i];
    t.bend_margin = kBend[i] * d2r;
    // The laser's bolt is slow and bright: a close-quarters gun. The rifle reaches further.
    const float person = w == Weapon::Rifle ? 160.0f : 110.0f;
    t.range[int(Kind::Person)] = person;
    t.range[int(Kind::Vehicle)] = person * 1.5f;
    t.range[int(Kind::Aircraft)] = w == Weapon::Rifle ? 900.0f : 700.0f;
    return t;
}

constexpr float kPi = 3.14159265358979f;
inline float wrap(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}
inline glm::vec3 forward(float yaw, float pitch) {
    return glm::vec3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
}
// The yaw and pitch of the direction `d` (need not be unit).
inline glm::vec2 angles_of(glm::vec3 d) {
    const float h = std::sqrt(d.x * d.x + d.z * d.z);
    return glm::vec2(std::atan2(d.x, -d.z), std::atan2(d.y, h));
}
inline float smooth01(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }

struct Pick {
    int   index = -1;            // into the targets given (-1: none)
    float ang = 0.0f;            // between the view and the target's middle
    float ang_radius = 0.0f;     // how big the target is, as an angle
    float edge = 0.0f;           // max(0, ang - ang_radius): how far the reticle is off the target
    float dist = 0.0f;
    float dyaw = 0.0f, dpitch = 0.0f;   // what would turn the view onto its middle
    int   blocked = 0;           // better candidates passed over because they were not in sight
    explicit operator bool() const { return index >= 0; }
};

// The target the reticle is on or nearest to: hostile, in the weapon's range, its edge within `margin`
// of the view's direction, and in sight. `visible(const Target&)` is asked for at most kSightTries
// candidates, the nearest to the reticle first (a ray each: the engine's cost).
// `zoom`: tan(half the view's angle now) / tan(half the usual one) - sights up, the picture is larger
// and the same margin on SCREEN is a smaller angle.
constexpr int kSightTries = 3;
template <class Visible>
inline Pick pick(glm::vec3 eye, float yaw, float pitch, const Target* targets, int n, const Tuning& t, float margin, float zoom, Visible&& visible) {
    Pick best[kSightTries];
    int nb = 0;
    const glm::vec3 fw = forward(yaw, pitch);
    const float m = margin * std::clamp(zoom, 0.1f, 1.0f);
    for (int i = 0; i < n; ++i) {
        const Target& T = targets[i];
        if (!T.hostile) continue;
        const glm::vec3 d = T.pos - eye;
        const float dist = glm::length(d);
        if (dist < 0.5f || dist > t.range[int(T.kind)]) continue;
        const float c = glm::dot(d, fw) / dist;
        if (c <= 0.0f) continue;
        Pick p;
        p.index = i; p.dist = dist;
        p.ang = std::acos(std::min(c, 1.0f));
        p.ang_radius = std::atan2(T.radius, dist);
        p.edge = std::max(0.0f, p.ang - p.ang_radius);
        if (p.edge > m) continue;
        const glm::vec2 a = angles_of(d);
        p.dyaw = wrap(a.x - yaw); p.dpitch = a.y - pitch;
        // (the reticle ON several: the nearest one; else the one whose edge is nearest to it)
        auto better = [](const Pick& x, const Pick& y) { return x.edge != y.edge ? x.edge < y.edge : x.dist < y.dist; };
        int at = nb;
        while (at > 0 && better(p, best[at - 1])) --at;
        if (at >= kSightTries) continue;
        for (int k = std::min(nb, kSightTries - 1); k > at; --k) best[k] = best[k - 1];
        best[at] = p;
        nb = std::min(nb + 1, kSightTries);
    }
    for (int k = 0; k < nb; ++k) {
        if (visible(targets[best[k].index])) { best[k].blocked = k; return best[k]; }
    }
    Pick none;
    none.blocked = nb;
    return none;
}

// FRICTION: what the look stick's speed is multiplied by (1: untouched).
inline float friction(const Pick& p, const Tuning& t, float zoom) {
    if (!p || t.friction_min >= 1.0f) return 1.0f;
    const float m = std::max(t.friction_margin * std::clamp(zoom, 0.1f, 1.0f), 1e-5f);
    const float k = 1.0f - smooth01(p.edge / m);
    return 1.0f + (t.friction_min - 1.0f) * k;
}

// PULL: follows the target's motion across the view. It remembers where the target was (as seen from
// the eye) and gives back the share of its angular motion since - which holds the player's own
// sideways walk too. Nothing while the player gives no input, nothing on the first frame of a target.
struct Tracker {
    uint32_t id = 0;
    bool     has = false;
    float    yaw = 0.0f, pitch = 0.0f;
    void reset() { has = false; }
    // -> (yaw, pitch) to add to the view this frame.
    glm::vec2 pull(const Pick& p, const Target* target, glm::vec3 eye, const Tuning& t, float zoom, bool active, float dt) {
        if (!p || !target) { has = false; return glm::vec2(0.0f); }
        const glm::vec2 a = angles_of(target->pos - eye);
        glm::vec2 out(0.0f);
        if (has && id == target->id && active && t.pull > 0.0f && dt > 0.0f) {
            const float m = std::max(t.pull_margin * std::clamp(zoom, 0.1f, 1.0f), 1e-5f);
            const float w = t.pull * (1.0f - smooth01(p.edge / m));
            out = glm::vec2(wrap(a.x - yaw), a.y - pitch) * w;
            const float cap = t.pull_rate * dt, l = glm::length(out);
            if (l > cap) out *= cap / l;
        }
        id = target->id; has = true; yaw = a.x; pitch = a.y;
        return out;
    }
};

// SNAP: the turn toward a target when the sights are raised, given out over snap_time.
struct Snap {
    float left = 0.0f;                  // seconds still to go
    float yaw = 0.0f, pitch = 0.0f;     // still to turn
    bool busy() const { return left > 0.0f; }
    void start(const Pick& p, const Tuning& t) {
        if (!p || t.snap_share <= 0.0f) return;
        // (onto the body, not to the last hair of its middle: what is left is the player's)
        const float keep = p.ang > 1e-6f ? std::max(0.0f, 1.0f - 0.5f * p.ang_radius / p.ang) : 0.0f;
        yaw = p.dyaw * keep * t.snap_share;
        pitch = p.dpitch * keep * t.snap_share;
        left = t.snap_time;
    }
    void stop() { left = 0.0f; yaw = pitch = 0.0f; }
    glm::vec2 step(float dt) {
        if (left <= 0.0f || dt <= 0.0f) return glm::vec2(0.0f);
        const float k = std::min(dt / left, 1.0f);
        const glm::vec2 d(yaw * k, pitch * k);
        yaw -= d.x; pitch -= d.y; left -= dt;
        if (left <= 1e-5f) stop();
        return d;
    }
};

// BEND: the direction a shot leaves in. `dir` unit. A shot whose line passes within bend_margin of the
// target's edge is turned to strike it half-way out from its middle - and where the target WILL be
// when a bolt of `speed` m/s gets there (0: at once). A shot already on it, or wide, is left alone.
inline glm::vec3 bend(glm::vec3 dir, glm::vec3 eye, const Target& T, const Tuning& t, float zoom, float speed) {
    if (t.bend_margin <= 0.0f) return dir;
    const glm::vec3 d0 = T.pos - eye;
    const float dist = glm::length(d0);
    if (dist < 0.5f) return dir;
    const float ang_r = std::atan2(T.radius, dist);
    const float ang0 = std::acos(std::clamp(glm::dot(d0, dir) / dist, -1.0f, 1.0f));
    if (ang0 - ang_r > t.bend_margin * std::clamp(zoom, 0.1f, 1.0f)) return dir;          // wide of it: the player's miss
    const float lead = speed > 1.0f ? std::min(dist / speed, 0.6f) : 0.0f;
    const glm::vec3 d1 = d0 + T.vel * lead;
    const float l1 = glm::length(d1);
    if (l1 < 0.5f) return dir;
    const glm::vec3 to = d1 / l1;
    const float ang = std::acos(std::clamp(glm::dot(to, dir), -1.0f, 1.0f));
    const float want = 0.5f * std::atan2(T.radius, l1);
    if (ang <= want) return dir;                                    // already on it
    // turn `dir` toward `to` by (ang - want)
    const float k = (ang - want) / ang;
    const float s = std::sin(ang);
    if (s < 1e-5f) return dir;
    const glm::vec3 r = dir * (std::sin((1.0f - k) * ang) / s) + to * (std::sin(k * ang) / s);
    return glm::normalize(r);
}

}  // namespace vibe::game::aim
