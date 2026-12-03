#pragma once
// TWO CARS MEET: ONE BLOW, SOLVED ONCE FOR BOTH (2026-12-03, the owner: "when we crash into another
// car, can we make it a bit more realistic in getting and creating damage"). Plain numbers, no
// engine (tests/test_car_crash.cpp, tag [crash]).
//
// What was there (jeep.cpp cars_collide): the struck car went off with the striker's share of the
// closing speed by weight, turned by a rule of thumb, and each was dented "as by a wall at the
// closing speed" scaled by the other's mass. The striker's own loss was the physics' contact with
// a body that does not move. So a glancing blow dented like a square one, nothing was said about
// friction, the same crash gave different dents from the two sides, and where a car was struck did
// not matter to how much it gave.
//
// The rule here, on the ground plan (x, z), each car a rigid plate with a mass and a moment of
// inertia about its middle:
//   1. THE IMPULSE along the contact normal from the speed the two POINTS OF CONTACT close at
//      (the cars' own speeds and their turning), the masses and the inertias - a blow off the
//      middle turns a car instead of only pushing it (a T-bone behind the rear axle spins the
//      struck car round), a lorry barely notices a saloon. Restitution kRestitution: metal does
//      not bounce.
//   2. FRICTION along the surfaces, at most kFriction x the normal impulse, against the sliding of
//      the two points: a glancing blow drags the cars along each other and turns them a little.
//   3. THE ENERGY that is gone after the blow (kinetic before - after: exact, with the turning) is
//      what bent metal. It is SPLIT BY STIFFNESS: two structures pressed together carry the same
//      force, so the softer one takes the larger share - E_a = E x k_b / (k_a + k_b). Stiffness by
//      WHERE a car is struck (`stiffness`): the nose and the tail are crumple zones (1, 1.15), the
//      doors in between twice as stiff over the cabin (2.2), a corner at a wheel in between
//      (1.5) - and by the car: its mass (a lorry's frame) x its toughness.
//   4. Each car's share as THE SPEED AT WHICH IT WOULD HAVE TO STRIKE A WALL to bend as much
//      (`ebs`, the "equivalent barrier speed" of crash reconstruction: sqrt(2 E / m)) - which is
//      what the crumple field takes (car_deform.h crush_depth). Two alike head-on at 50 km/h each:
//      each as into a wall at 50. A saloon into a standing lorry at 70: the saloon as into a wall
//      at 58, the lorry at 13.
//   5. WHAT KIND of crash it was (head-on, rear-end, T-bone, side-swipe) from where each was struck
//      and how the points slid: for the log, the tests, and the scrape that a side-swipe leaves
//      (long, shallow: the sliding speed is handed on with the blow).
// And NO TUNNELLING: `time_of_impact` sweeps the two outlines over the step - at 250 km/h closing a
// step of 1 / 30 s is 2.3 m, half a car.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::car_crash {

constexpr float kRestitution = 0.08f;
constexpr float kFriction = 0.45f;         // painted steel on painted steel, with what catches

// A car on the ground plan. `fwd`: unit, the way its nose points; `w`: turning about +y, rad/s -
// a point at r from the middle moves at vel + w x (r.y, -r.x) (r.y: the plan's z).
struct Body {
    float     mass = 1500.0f;
    float     inertia = 0.0f;              // about its middle; 0: from its outline (plate_inertia)
    glm::vec2 pos{0.0f}, vel{0.0f}, fwd{0.0f, -1.0f};
    float     w = 0.0f;
    float     half_w = 0.9f, half_l = 2.3f;
    float     toughness = 1.0f;            // car_damage's (a truck 1.6, a sports car 0.8)
};

inline float plate_inertia(float mass, float half_w, float half_l) { return mass * (half_w * half_w + half_l * half_l) * (4.0f / 12.0f) * 1.15f; }       // (a plate, a little more: the engine and the axles sit toward the ends)
inline glm::vec2 perp(glm::vec2 r) { return glm::vec2(r.y, -r.x); }                    // w x r for w about +y
inline float cross(glm::vec2 r, glm::vec2 f) { return r.y * f.x - r.x * f.y; }          // (r x f) . +y
inline glm::vec2 point_vel(const Body& b, glm::vec2 p) { return b.vel + perp(p - b.pos) * b.w; }
inline float kinetic(const Body& b) { const float I = b.inertia > 0.0f ? b.inertia : plate_inertia(b.mass, b.half_w, b.half_l); return 0.5f * b.mass * glm::dot(b.vel, b.vel) + 0.5f * I * b.w * b.w; }

// Where on a car a point is: along it -1 (tail) .. +1 (nose), across it -1 .. +1 (right).
inline glm::vec2 local(const Body& b, glm::vec2 p) {
    const glm::vec2 r = p - b.pos, right(-b.fwd.y, b.fwd.x);
    return glm::vec2(glm::dot(r, right) / std::max(b.half_w, 0.1f), glm::dot(r, b.fwd) / std::max(b.half_l, 0.1f));
}
enum Zone : uint8_t { Nose = 0, Tail = 1, Side = 2, Corner = 3 };
inline Zone zone(const Body& b, glm::vec2 p) {
    const glm::vec2 l = local(b, p);
    const bool end = std::abs(l.y) > 0.80f, flank = std::abs(l.x) > 0.80f;
    if (end && flank) return std::abs(l.y) > 0.93f ? (l.y > 0.0f ? Nose : Tail) : Corner;
    if (end) return l.y > 0.0f ? Nose : Tail;
    if (std::abs(l.y) > 0.55f) return Corner;         // (a wing over a wheel: the axle and the wheel behind it)
    return Side;
}
// How stiff a car is where it is struck (1: a saloon's nose).
inline float stiffness(const Body& b, glm::vec2 p) {
    static constexpr float kZone[4] = { 1.0f, 1.15f, 2.2f, 1.5f };
    return kZone[zone(b, p)] * (b.mass / 1500.0f) * std::max(b.toughness, 0.2f);
}

enum Kind : uint8_t { None = 0, HeadOn = 1, RearEnd = 2, TBone = 3, SideSwipe = 4, Other = 5 };
inline const char* kind_name(Kind k) { static const char* n[] = { "none", "head-on", "rear-end", "T-bone", "side-swipe", "other" }; return n[std::min<int>(k, 5)]; }

struct Result {
    bool      hit = false;
    float     closing = 0.0f;              // the points' closing speed along the normal, m/s
    float     slide = 0.0f;                // their sliding speed along the surfaces before the blow (signed, along `tangent`)
    glm::vec2 tangent{0.0f};
    float     jn = 0.0f, jt = 0.0f;        // the impulses, N s
    glm::vec2 dv_a{0.0f}, dv_b{0.0f};      // what each car's speed changes by
    float     dw_a = 0.0f, dw_b = 0.0f;    // ... and its turning (about +y)
    float     energy = 0.0f;               // J gone into metal
    float     e_a = 0.0f, e_b = 0.0f;      // each car's share
    float     ebs_a = 0.0f, ebs_b = 0.0f;  // each car's blow as a speed into a wall, m/s
    Kind      kind = None;
    Zone      zone_a = Nose, zone_b = Nose;
};

// The blow. `p`: the point of contact; `n`: unit, from a toward b.
inline Result solve(const Body& a, const Body& b, glm::vec2 p, glm::vec2 n, float restitution = kRestitution, float friction = kFriction) {
    Result r;
    const float nl = glm::length(n);
    if (nl < 1e-5f || a.mass <= 0.0f || b.mass <= 0.0f) return r;
    n /= nl;
    const float ia = a.inertia > 0.0f ? a.inertia : plate_inertia(a.mass, a.half_w, a.half_l);
    const float ib = b.inertia > 0.0f ? b.inertia : plate_inertia(b.mass, b.half_w, b.half_l);
    const glm::vec2 ra = p - a.pos, rb = p - b.pos;
    const glm::vec2 rel = point_vel(a, p) - point_vel(b, p);
    r.closing = glm::dot(rel, n);
    r.tangent = glm::vec2(-n.y, n.x);
    r.slide = glm::dot(rel, r.tangent);
    r.zone_a = zone(a, p); r.zone_b = zone(b, p);
    if (r.closing <= 0.0f) return r;                   // (parting already)
    r.hit = true;
    const float can = cross(ra, n), cbn = cross(rb, n);
    const float kn = 1.0f / a.mass + 1.0f / b.mass + can * can / ia + cbn * cbn / ib;
    r.jn = (1.0f + restitution) * r.closing / kn;
    // (friction: against the sliding as it is after the normal impulse, never more than would stop it)
    const glm::vec2 t = r.tangent;
    const float cat = cross(ra, t), cbt = cross(rb, t);
    const float kt = 1.0f / a.mass + 1.0f / b.mass + cat * cat / ia + cbt * cbt / ib;
    const glm::vec2 va1 = a.vel - n * (r.jn / a.mass), vb1 = b.vel + n * (r.jn / b.mass);
    const float wa1 = a.w - can * r.jn / ia, wb1 = b.w + cbn * r.jn / ib;
    const float slide1 = glm::dot((va1 + perp(ra) * wa1) - (vb1 + perp(rb) * wb1), t);
    r.jt = std::clamp(slide1 / kt, -friction * r.jn, friction * r.jn);
    const glm::vec2 J = n * r.jn + t * r.jt;           // on b; -J on a
    r.dv_a = -J / a.mass; r.dv_b = J / b.mass;
    r.dw_a = -cross(ra, J) / ia; r.dw_b = cross(rb, J) / ib;
    Body a2 = a, b2 = b;
    a2.inertia = ia; b2.inertia = ib;
    const float before = kinetic(a2) + kinetic(b2);
    a2.vel += r.dv_a; a2.w += r.dw_a; b2.vel += r.dv_b; b2.w += r.dw_b;
    r.energy = std::max(0.0f, before - kinetic(a2) - kinetic(b2));
    const float ka = stiffness(a, p), kb = stiffness(b, p);
    r.e_a = r.energy * kb / (ka + kb); r.e_b = r.energy - r.e_a;
    r.ebs_a = std::sqrt(2.0f * r.e_a / a.mass); r.ebs_b = std::sqrt(2.0f * r.e_b / b.mass);
    // -- what kind --
    const bool glancing = std::abs(r.slide) > 2.2f * r.closing && r.zone_a != Nose && r.zone_b != Nose && r.zone_a != Tail && r.zone_b != Tail;
    const float facing = glm::dot(a.fwd, b.fwd);
    auto front = [](Zone z) { return z == Nose; };
    if (glancing || (r.zone_a == Side && r.zone_b == Side)) r.kind = SideSwipe;
    else if (front(r.zone_a) && front(r.zone_b) && facing < -0.5f) r.kind = HeadOn;
    else if ((front(r.zone_a) && r.zone_b == Tail) || (front(r.zone_b) && r.zone_a == Tail)) r.kind = facing > 0.3f ? RearEnd : Other;
    else if ((front(r.zone_a) || r.zone_a == Corner) && r.zone_b == Side && std::abs(facing) < 0.75f) r.kind = TBone;
    else if ((front(r.zone_b) || r.zone_b == Corner) && r.zone_a == Side && std::abs(facing) < 0.75f) r.kind = TBone;
    else if (std::abs(r.slide) > 2.2f * r.closing) r.kind = SideSwipe;
    else r.kind = Other;
    return r;
}

// ---- the outlines: how far apart, where they touch, when they meet ----
struct Box { glm::vec2 c{0.0f}, ax{1.0f, 0.0f}, az{0.0f, 1.0f}; float hx = 1.0f, hz = 2.3f; };
// The gap between two outlines (under 0: how deep in each other) and the way from a to b (the axis of least overlap).
inline float gap(const Box& a, const Box& b, glm::vec2& n) {
    float best = -1e9f;
    const glm::vec2 d = b.c - a.c;
    for (const glm::vec2& axis : { a.ax, a.az, b.ax, b.az }) {
        const float ra = a.hx * std::abs(glm::dot(a.ax, axis)) + a.hz * std::abs(glm::dot(a.az, axis));
        const float rb = b.hx * std::abs(glm::dot(b.ax, axis)) + b.hz * std::abs(glm::dot(b.az, axis));
        const float along = glm::dot(d, axis);
        const float sep = std::abs(along) - ra - rb;
        if (sep > best) { best = sep; n = along >= 0.0f ? axis : -axis; }
    }
    return best;
}
// The point of an outline nearest `p` (inside: p itself).
inline glm::vec2 nearest(const Box& b, glm::vec2 p) {
    const glm::vec2 r = p - b.c;
    return b.c + b.ax * std::clamp(glm::dot(r, b.ax), -b.hx, b.hx) + b.az * std::clamp(glm::dot(r, b.az), -b.hz, b.hz);
}
// WHERE two outlines touch: the corner of either that is deepest in (or nearest to) the other, taken on
// the other's edge - a nose into a door gives a point on the door at the nose's corner or its middle,
// not "the point of the door nearest the striker's middle" (which for a long car was a metre off).
inline glm::vec2 contact(const Box& a, const Box& b) {
    // (FACE TO FACE - the two outlines square to each other within ten degrees, a nose on a tail, a nose on a
    //  door: the middle of the stretch they share along the faces. 2026-12-03: it was the one corner nearest the
    //  other outline, and a square shunt from behind spun the struck car like a top - seen in the game.)
    {
        glm::vec2 n(0.0f);
        gap(a, b, n);
        const float al = std::abs(glm::dot(a.ax, b.ax));
        if (glm::dot(n, n) > 0.5f && (al > 0.985f || al < 0.174f)) {
            const glm::vec2 t(-n.y, n.x);
            auto reach = [](const Box& k, glm::vec2 d) { return k.hx * std::abs(glm::dot(k.ax, d)) + k.hz * std::abs(glm::dot(k.az, d)); };
            const float ca = glm::dot(a.c, t), cb = glm::dot(b.c, t), ra = reach(a, t), rb = reach(b, t);
            const float lo = std::max(ca - ra, cb - rb), hi = std::min(ca + ra, cb + rb);
            if (hi > lo) {
                const float fa = glm::dot(a.c, n) + reach(a, n), fb = glm::dot(b.c, n) - reach(b, n);
                return t * (0.5f * (lo + hi)) + n * (0.5f * (fa + fb));
            }
        }
    }
    glm::vec2 best(0.0f), sum(0.0f); float bd = 1e9f; int cnt = 0;
    auto corners = [&](const Box& of, const Box& other) {
        for (int k = 0; k < 4; ++k) {
            const glm::vec2 c = of.c + of.ax * ((k & 1) ? of.hx : -of.hx) + of.az * ((k & 2) ? of.hz : -of.hz);
            const glm::vec2 q = nearest(other, c);
            const float d = glm::distance(q, c);
            if (d < 0.02f) { sum += c; ++cnt; }                         // (inside the other)
            if (d < bd) { bd = d; best = 0.5f * (q + c); }
        }
    };
    corners(a, b); corners(b, a);
    return cnt > 0 ? sum / float(cnt) : best;
}
// WHEN two outlines that move (straight, at `va` and `vb`) meet within `dt`: the share of the step
// 0..1, or -1 if they do not. Stepped no further than 0.25 m of closing travel at a time (a car is
// 1.8 m wide: nothing passes through), then narrowed by halving.
inline float time_of_impact(Box a, glm::vec2 va, Box b, glm::vec2 vb, float dt, float margin = 0.0f) {
    glm::vec2 n;
    if (gap(a, b, n) <= margin) return 0.0f;
    const float travel = glm::length(va - vb) * dt;
    if (travel < 1e-5f) return -1.0f;
    const int steps = std::clamp(int(std::ceil(travel / 0.25f)), 1, 64);
    float t0 = 0.0f;
    for (int i = 1; i <= steps; ++i) {
        const float t1 = float(i) / float(steps);
        Box a1 = a, b1 = b;
        a1.c += va * (dt * t1); b1.c += vb * (dt * t1);
        if (gap(a1, b1, n) <= margin) {
            float lo = t0, hi = t1;
            for (int k = 0; k < 8; ++k) {
                const float m = 0.5f * (lo + hi);
                Box am = a, bm = b;
                am.c += va * (dt * m); bm.c += vb * (dt * m);
                if (gap(am, bm, n) <= margin) hi = m; else lo = m;
            }
            return hi;
        }
        t0 = t1;
    }
    return -1.0f;
}

}  // namespace vibe::car_crash
