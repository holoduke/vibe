#pragma once
// WHAT A LATE JOINER HAS MISSED, BEYOND THE CRATERS (2026-12-05 review; protocol 39). The host's kMsgJoin block
// (vk_engine/net/server_world.cpp srv_join_bytes: 'J', the craters) carries after the craters what else the session
// changed for good and no event will tell again:
//   * the roadside things that fell or went dark (engine/prop_break.h Session: by id, and where a fallen one lies),
//   * the AA vehicles destroyed (vk_engine/vehicles/air_combat.cpp: by WHERE they stand - their place in the list is
//     no key, the castle's are placed again when the chart comes back; a dead one fires no more),
//   * the flown aircraft's damage (their hit points as the host knows them).
// No engine types: the engine's sides are roadside_break.cpp rbreak_join_* and air_combat.cpp air_join_*; tests:
// tests/test_join_state.cpp. Everything is cut to `budget` bytes (net.h kMaxJoinBytes for the whole block): the
// small parts first, then the fallen things as many as fit.
#include "server/wire.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::join_state {

struct Prop  { uint32_t id = 0; bool fallen = false, dark = false, rest_known = false; glm::vec3 p{0.0f}; glm::quat q{1.0f, 0.0f, 0.0f, 0.0f}; };
struct Plane { uint8_t plane = 0; float hp = 100.0f; };
struct Extra {
    std::vector<glm::vec3> aa_down;      // where an AA vehicle was destroyed
    std::vector<Plane>     planes;
    std::vector<Prop>      props;
};

constexpr uint8_t kTag = 'X', kVersion = 1;
constexpr size_t  kMaxAa = 64, kMaxPlanes = 16;

inline size_t prop_bytes(const Prop& p) { return 5 + (p.rest_known ? 17 : 0); }

// Appends to `out`, no more than `budget` bytes. Returns how many props went in.
inline size_t write(const Extra& x, std::vector<uint8_t>& out, size_t budget) {
    server::Writer w(out);
    const size_t na = std::min(x.aa_down.size(), kMaxAa), np = std::min(x.planes.size(), kMaxPlanes);
    const size_t head = 2 + 1 + na * 9 + 1 + np * 2 + 2;
    if (head > budget) return 0;
    size_t nprops = 0, bytes = head;
    while (nprops < x.props.size() && bytes + prop_bytes(x.props[nprops]) <= budget && nprops < 0xFFFF) bytes += prop_bytes(x.props[nprops++]);
    w.u8(kTag); w.u8(kVersion);
    w.u8(uint32_t(na));
    for (size_t i = 0; i < na; ++i) { w.s24(server::q_cm(x.aa_down[i].x)); w.s24(server::q_cm(x.aa_down[i].y)); w.s24(server::q_cm(x.aa_down[i].z)); }
    w.u8(uint32_t(np));
    for (size_t i = 0; i < np; ++i) { w.u8(x.planes[i].plane); w.u8(uint32_t(std::clamp(std::lround(x.planes[i].hp), 0L, 100L))); }
    w.u16(uint32_t(nprops));
    for (size_t i = 0; i < nprops; ++i) {
        const Prop& p = x.props[i];
        w.u32(p.id);
        w.u8((p.fallen ? 1u : 0u) | (p.dark ? 2u : 0u) | (p.rest_known ? 4u : 0u));
        if (p.rest_known) {
            w.s24(server::q_cm(p.p.x)); w.s24(server::q_cm(p.p.y)); w.s24(server::q_cm(p.p.z));
            const glm::quat q = glm::normalize(p.q);
            for (float c : { q.w, q.x, q.y, q.z }) w.s16(int32_t(std::lround(std::clamp(c, -1.0f, 1.0f) * 32767.0f)));
        }
    }
    return nprops;
}

// Reads what write() made (and nothing else: false, `x` left empty).
inline bool read(const uint8_t* data, size_t n, Extra& x) {
    x = Extra{};
    server::Reader r(data, n);
    if (r.u8() != kTag || r.u8() != kVersion) return false;
    Extra y;
    const uint32_t na = r.u8();
    if (na > kMaxAa) return false;
    for (uint32_t i = 0; i < na; ++i) { glm::vec3 p; p.x = server::cm_m(r.s24()); p.y = server::cm_m(r.s24()); p.z = server::cm_m(r.s24()); y.aa_down.push_back(p); }
    const uint32_t np = r.u8();
    if (np > kMaxPlanes) return false;
    for (uint32_t i = 0; i < np; ++i) { Plane p; p.plane = uint8_t(r.u8()); p.hp = float(r.u8()); y.planes.push_back(p); }
    const uint32_t nprops = r.u16();
    if (!r.ok() || r.left() < size_t(nprops) * 5) return false;
    y.props.reserve(nprops);
    for (uint32_t i = 0; i < nprops; ++i) {
        Prop p;
        p.id = r.u32();
        const uint32_t f = r.u8();
        p.fallen = f & 1u; p.dark = (f & 2u) != 0; p.rest_known = (f & 4u) != 0;
        if (p.rest_known) {
            p.p.x = server::cm_m(r.s24()); p.p.y = server::cm_m(r.s24()); p.p.z = server::cm_m(r.s24());
            float c[4];
            for (float& v : c) v = float(r.s16()) / 32767.0f;
            p.q = glm::quat(c[0], c[1], c[2], c[3]);
            const float l = glm::length(p.q);
            p.q = l > 0.5f ? p.q / l : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        }
        y.props.push_back(p);
    }
    if (!r.ok() || r.left() != 0) return false;
    x = std::move(y);
    return true;
}

}  // namespace vibe::join_state
