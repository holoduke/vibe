#pragma once
// DOORS (2026-12-04; the owner: "all doors in the game should be open or closed. and with 'e' we can open
// doors. not doors without something behind it.")
//
// ONE door for the whole world: the launch pad's office, the station's shop, a house in Shoreside, a hangar's
// side door, a garage - each is a `Def` (where its hinge is, which way the shut leaf runs, how it opens: it
// swings, slides or rolls up) written by the script that made the building (assets/<site>/<x>.doors,
// tools/doors/door_lib.py), and a `State` the HOST owns (shut or open, how far, a rattle count for a locked
// one). Everything else follows from the two, here, without engine types (tests/test_door.cpp):
//   - the leaf's place at an opening (leaf_matrix): what is drawn and traced,
//   - what stops a walker (boxes: the leaf as a row of small upright boxes - the walker's world is
//     axis-aligned boxes; a leaf that stands at 37 degrees is a stair of them),
//   - who may use it (reach: within kReach of the leaf or of its doorway, and looked at - the jukebox's rule),
//   - what a press of the key does (use), how it moves (step: it never shuts on somebody standing in it, a
//     door with a closer shuts itself, a shop's door opens for whoever comes near - people of the NPC world
//     and players alike),
//   - what goes over the wire (pack / unpack: the wish and the opening in one byte, the rattle count in a
//     second) and how a client's leaf follows what it is told (follow).
// Engine side: vk_engine/doors.cpp (the leaves' meshes from assets/doors/kit.mesh, the prompt, the sounds),
// server/server.cpp step_doors, server/views.cpp (Cls::Door).
//
// The frame: the leaf's own x runs from the hinge along the shut leaf, y up, z through its thickness. In the
// world the shut leaf runs from `hinge` along dir = (cos yaw, 0, -sin yaw) (a turn about y by yaw).
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::door {

enum class Kind : uint8_t { Swing = 0, Slide = 1, Roll = 2 };
enum : uint8_t {
    kLocked = 1,      // never opens: it rattles (a service door nobody goes through)
    kAuto = 2,        // opens for whoever comes near and shuts behind them (a shop's sliding doors)
    kStartsOpen = 4,  // stands open when the world begins
    kNpcOpens = 8,    // people of the NPC world open it when they come to it (a door on their paths)
};

struct Def {
    Kind      kind = Kind::Swing;
    uint8_t   flags = 0;
    glm::vec3 hinge{0.0f};        // the foot of the hinge edge (Slide: of the edge away from where it slides to; Roll: one bottom corner)
    float     yaw = 0.0f;         // the shut leaf runs from the hinge along (cos yaw, 0, -sin yaw)
    float     width = 0.9f, height = 2.05f, thick = 0.045f;
    float     travel = 1.6f;      // Swing: radians, + = yaw grows (counter-clockwise seen from above); Slide: metres along the leaf's own line; Roll: the share of its height it gathers up (0..1)
    float     time = 1.0f;        // seconds for the whole travel
    float     close_after = 0.0f; // seconds it stands open before it shuts itself (0: it stays as it was left)
};

struct State {
    uint8_t want = 0;             // 0 shut, 1 open
    float   open = 0.0f;          // 0 shut .. 1 open
    float   held = 0.0f;          // seconds it has stood wide open
    uint8_t rattle = 0;           // counts the tries at a locked door (everybody hears it)
    uint8_t by_npc = 0;           // (the host's) somebody of the NPC world opened it: it shuts again after kNpcClose
};

constexpr float kReach = 2.4f;    // m: from the eye to the leaf (the jukebox's reach)
constexpr float kNearAuto = 2.6f; // m: an automatic door opens for somebody this near its doorway
constexpr float kNpcOpen = 1.5f;  // m: somebody of the NPC world this near a door on his way opens it
constexpr float kNpcClose = 4.0f; // s: a door somebody of the NPC world opened shuts again after this
constexpr int   kMaxBoxes = 16;
constexpr float kSeen = 90.0f;      // m: a leaf is drawn, heard and told to a client within this ...
constexpr float kSeenBig = 450.0f;  // ... a hangar's leaf (higher than kBigLeaf) from this far
constexpr float kBigLeaf = 5.0f;

struct Box { glm::vec3 lo{0.0f}, hi{0.0f}; };

inline glm::vec3 dir(const Def& d) { return glm::vec3(std::cos(d.yaw), 0.0f, -std::sin(d.yaw)); }
inline glm::vec3 face(const Def& d) { return glm::vec3(std::sin(d.yaw), 0.0f, std::cos(d.yaw)); }      // (the leaf's own z)
inline float ease(float open) { const float t = std::clamp(open, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
inline bool big(const Def& d) { return d.height > kBigLeaf; }
inline float seen_from(const Def& d) { return big(d) ? kSeenBig : kSeen; }
inline State initial(const Def& d) { State s; if ((d.flags & kStartsOpen) && !(d.flags & kLocked)) { s.want = 1; s.open = 1.0f; } return s; }
// The middle of the doorway, at the floor.
inline glm::vec3 doorway(const Def& d) { return d.hinge + dir(d) * (0.5f * d.width); }

// The leaf's matrix (its own frame -> the world) at an opening.
inline glm::mat4 leaf_matrix(const Def& d, float open) {
    const float e = ease(open);
    const glm::mat4 I(1.0f);
    switch (d.kind) {
    case Kind::Slide:
        return glm::rotate(glm::translate(I, d.hinge + dir(d) * (d.travel * e)), d.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    case Kind::Roll: {
        // (the curtain gathers up under the lintel: its slats close up toward the top)
        const float k = 1.0f - std::clamp(d.travel, 0.0f, 1.0f) * e;
        glm::mat4 m = glm::rotate(glm::translate(I, d.hinge + glm::vec3(0.0f, d.height, 0.0f)), d.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        m = glm::scale(m, glm::vec3(1.0f, k, 1.0f));
        return glm::translate(m, glm::vec3(0.0f, -d.height, 0.0f));
    }
    default:
        return glm::rotate(glm::translate(I, d.hinge), d.yaw + d.travel * e, glm::vec3(0.0f, 1.0f, 0.0f));
    }
}

// The leaf's line on the floor at an opening: from a to b.
inline void leaf_line(const Def& d, float open, glm::vec3& a, glm::vec3& b) {
    const float e = ease(open);
    if (d.kind == Kind::Swing) {
        const float y = d.yaw + d.travel * e;
        a = d.hinge; b = d.hinge + glm::vec3(std::cos(y), 0.0f, -std::sin(y)) * d.width;
    } else if (d.kind == Kind::Slide) {
        a = d.hinge + dir(d) * (d.travel * e); b = a + dir(d) * d.width;
    } else { a = d.hinge; b = d.hinge + dir(d) * d.width; }
}
// How high over the floor the leaf's lower edge is (a curtain rolling up).
inline float leaf_bottom(const Def& d, float open) { return d.kind == Kind::Roll ? d.height * std::clamp(d.travel, 0.0f, 1.0f) * ease(open) : 0.0f; }

// What stops a walker: the leaf as upright boxes along its line. Returns how many (<= kMaxBoxes, <= max).
inline int boxes(const Def& d, float open, Box* out, int max) {
    const float bottom = leaf_bottom(d, open);
    if (d.kind == Kind::Roll && bottom > 1.85f) return 0;          // (high enough to walk under)
    glm::vec3 a, b;
    leaf_line(d, open, a, b);
    const float len = glm::length(b - a), pad = 0.5f * d.thick + 0.02f;
    // (a leaf along an axis is one box; turned, pieces of at most 0.28 m - their corners stand out a few cm)
    const glm::vec3 u = len > 1e-4f ? (b - a) / len : glm::vec3(1.0f, 0.0f, 0.0f);
    const bool straight = std::abs(u.x) < 0.02f || std::abs(u.z) < 0.02f;
    const int n = std::min({ straight ? 1 : std::max(1, int(std::ceil(len / 0.28f))), kMaxBoxes, max });
    for (int i = 0; i < n; ++i) {
        const glm::vec3 p = a + (b - a) * (float(i) / float(n)), q = a + (b - a) * (float(i + 1) / float(n));
        out[i].lo = glm::vec3(std::min(p.x, q.x) - pad, d.hinge.y + bottom, std::min(p.z, q.z) - pad);
        out[i].hi = glm::vec3(std::max(p.x, q.x) + pad, d.hinge.y + d.height, std::max(p.z, q.z) + pad);
    }
    return n;
}

inline float seg_dist_xz(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, glm::vec3* nearest = nullptr) {
    const glm::vec2 ab(b.x - a.x, b.z - a.z), ap(p.x - a.x, p.z - a.z);
    const float t = std::clamp(glm::dot(ap, ab) / std::max(glm::dot(ab, ab), 1e-8f), 0.0f, 1.0f);
    const glm::vec3 q = a + (b - a) * t;
    if (nearest) *nearest = q;
    return glm::length(glm::vec2(p.x - q.x, p.z - q.z));
}

// Somebody (feet at p, a body of radius r) stands where the leaf has yet to pass on its way shut.
inline bool in_way(const Def& d, float open, const glm::vec3& p, float r) {
    if (p.y > d.hinge.y + d.height || p.y + 1.8f < d.hinge.y) return false;
    glm::vec3 a0, b0, a1, b1;
    leaf_line(d, 0.0f, a0, b0);
    leaf_line(d, open, a1, b1);
    if (d.kind != Kind::Swing) return seg_dist_xz(p, a0, b0) < r + 0.5f * d.thick + (d.kind == Kind::Roll ? 0.25f : 0.05f);
    if (open <= 0.001f) return false;
    // (the sector the leaf sweeps from where it is to shut)
    const glm::vec2 hp(p.x - d.hinge.x, p.z - d.hinge.z);
    const float dist = glm::length(hp);
    if (dist > d.width + r) return false;
    if (seg_dist_xz(p, a1, b1) < r + 0.5f * d.thick || seg_dist_xz(p, a0, b0) < r + 0.5f * d.thick) return true;
    if (dist < 1e-4f) return true;
    const float ang = std::atan2(-hp.y, hp.x);                       // (as yaw: dir = (cos, -sin))
    const float sweep = d.travel * ease(open);
    float rel = ang - d.yaw;
    rel -= 6.2831853f * std::floor((rel + 3.1415927f) / 6.2831853f);
    return sweep >= 0.0f ? (rel > 0.0f && rel < sweep) : (rel < 0.0f && rel > sweep);
}

// May whoever looks from `eye` along `fwd` use this door? Returns the distance to it (to the leaf where it
// stands, or to its doorway, whichever is nearer), or -1.
inline float reach(const Def& d, float open, const glm::vec3& eye, const glm::vec3& fwd) {
    glm::vec3 a, b, q0, q1;
    leaf_line(d, open, a, b);
    const float d1 = seg_dist_xz(eye, a, b, &q1);
    leaf_line(d, 0.0f, a, b);
    const float d0 = seg_dist_xz(eye, a, b, &q0);
    glm::vec3 q = d1 <= d0 ? q1 : q0;
    q.y = std::clamp(eye.y, d.hinge.y + 0.3f, d.hinge.y + d.height - 0.1f);
    const glm::vec3 to = q - eye;
    const float dist = glm::length(to);
    if (dist > kReach) return -1.0f;
    if (dist >= 0.7f && glm::dot(to / dist, fwd) <= 0.5f) return -1.0f;
    return dist;
}

enum class Use : uint8_t { Opens, Shuts, Locked };
// A press of the key (the host's to apply).
inline Use use(const Def& d, State& s) {
    if (d.flags & kLocked) { ++s.rattle; return Use::Locked; }
    s.want = s.want ? 0 : 1;
    s.held = 0.0f;
    s.by_npc = 0;
    return s.want ? Use::Opens : Use::Shuts;
}

// What happened in a step, for the sounds.
enum : uint8_t { kEvStart = 1, kEvShut = 2, kEvOpen = 4 };
// One step of the host's. `blocked`: somebody stands in its way shut (in_way); `somebody_near`: for an
// automatic door, somebody is within kNearAuto of its doorway; for a door people of the NPC world open
// (kNpcOpens), one of them is at it. Returns the events (kEv*).
inline uint8_t step(const Def& d, State& s, float dt, bool blocked, bool somebody_near) {
    if (d.flags & kLocked) { s.want = 0; s.open = 0.0f; s.held = 0.0f; return 0; }
    uint8_t ev = 0;
    const float was = s.open;
    if (somebody_near && (d.flags & (kAuto | kNpcOpens))) {
        if (!s.want && !(d.flags & kAuto)) s.by_npc = 1;        // (a door one of them opened shuts again behind him)
        s.want = 1; s.held = 0.0f;
    }
    const float rate = dt / std::max(d.time, 0.05f);
    if (s.want) s.open = std::min(1.0f, s.open + rate);
    else if (!blocked) s.open = std::max(0.0f, s.open - rate);
    if (s.open >= 1.0f) {
        s.held += dt;
        // (it shuts itself: a closer, an automatic door once nobody is near, a door one of the NPC world left open)
        const float after = (d.flags & kAuto) ? 1.2f : s.by_npc ? kNpcClose : d.close_after;
        if (after > 0.0f && s.held >= after && !blocked && !(somebody_near && (d.flags & (kAuto | kNpcOpens)))) { s.want = 0; s.held = 0.0f; }
    } else s.held = s.want ? s.held : 0.0f;
    if (was <= 0.0f && s.open > 0.0f) ev |= kEvStart;
    if (was >= 1.0f && s.open < 1.0f) ev |= kEvStart;
    if (was > 0.0f && s.open <= 0.0f) { ev |= kEvShut; s.by_npc = 0; }
    if (was < 1.0f && s.open >= 1.0f) ev |= kEvOpen;
    return ev;
}

// The wire: the wish in bit 0, the opening in seven bits; the rattle count apart.
inline uint8_t pack(const State& s) { return uint8_t((s.want & 1u) | (uint8_t(std::lround(std::clamp(s.open, 0.0f, 1.0f) * 127.0f)) << 1)); }
inline void unpack(uint8_t b, uint8_t& want, float& open) { want = b & 1u; open = float(b >> 1) / 127.0f; }
// A client's leaf: it moves as the host's does, toward what it was told; far off what it was told (it came
// into range while the door stood open) it is put there.
inline uint8_t follow(const Def& d, State& s, uint8_t want, float open, float dt) {
    const float was = s.open;
    s.want = want;
    if (std::abs(open - s.open) > 0.35f) s.open = open;
    else {
        const float rate = dt / std::max(d.time, 0.05f);
        const float to = want ? std::max(open, std::min(1.0f, s.open + rate)) : std::min(open, std::max(0.0f, s.open - rate));
        s.open = s.open + std::clamp(to - s.open, -rate * 1.5f, rate * 1.5f);
    }
    uint8_t ev = 0;
    if ((was <= 0.0f && s.open > 0.0f) || (was >= 1.0f && s.open < 1.0f)) ev |= kEvStart;
    if (was > 0.0f && s.open <= 0.0f) ev |= kEvShut;
    if (was < 1.0f && s.open >= 1.0f) ev |= kEvOpen;
    return ev;
}

}  // namespace vibe::door
