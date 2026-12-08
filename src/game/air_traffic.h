#pragma once
// THE AIR TRAFFIC: WHEN WHAT FLIES, AND WHERE (2026-12-08; the owner: "there are way too many planes flying over when
// airplanes are enabled. a plane once in a while is ok. let one come and go from the airfield. also let some patrol
// the area: from the sea along the coast, circle around the entire area. not always the same path. groups, sometimes
// solo. variations."). No engine types: tests/test_air_traffic.cpp ([air]). The engine's side - the flights, the
// airfield's runway - is vk_engine/vehicles/spacejets.cpp (the schedule, the routes followed) and
// vk_engine/places/airfield.cpp (the movements on the runway).
//
//   THE SCHEDULE  two streams of SORTIES on one clock (seconds): the AIRFIELD's movements (an aircraft ARRIVES from
//                 the sea and lands - and later leaves again -, or one DEPARTS: lines up, takes off, leaves over the
//                 sea) and the PATROLS. Sortie k of a stream starts at mean x (k + 0.2 + 0.6 u), u a hash of (seed,
//                 stream, k): the gaps vary from 0.4 to 1.6 of the mean, never two at once in a stream. A pure function
//                 of (seed, clock): two machines with the same seed and clock fly the same schedule.
//   DENSITY       the setting "Air traffic" (Low / Normal / Busy): the mean gaps (density()).
//   A PATROL      a single aircraft (40 %) or a group of 2 (30 %), 3 (20 %), 4 (10 %) in formation. It comes in from
//                 the sea on a sea bearing, flies along the coast for a few legs, then circles the whole area (the
//                 places' middle, at about the area's radius - out over the water where the coast is nearer) for one
//                 to 1.3 turns, either way round, sometimes crossing the middle once; then out to sea again. Height,
//                 speed, radius and every waypoint vary per sortie.
//   THE COAST     what the routes are made from: per bearing round the area's middle, how far the land goes before
//                 the sea (Coast::d; measured once by the engine from the ground formula).
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::game::air {

// ---- randomness that two machines agree on --------------------------------------------------------
inline uint32_t hash(uint32_t a, uint32_t b = 0, uint32_t c = 0) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return h;
}
inline float unit(uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); }      // [0, 1)
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(hash(seed, 0xA11CEu) | 1u) {}
    float u() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return unit(s * 0x2545F491u); }
    float range(float a, float b) { return a + (b - a) * u(); }
    int below(int n) { return std::min(n - 1, int(u() * float(n))); }
};

// ---- the schedule -----------------------------------------------------------------------------------
enum class Kind : int { Arrive, Depart, Patrol };
inline const char* kind_name(Kind k) { return k == Kind::Arrive ? "arrival" : k == Kind::Depart ? "departure" : "patrol"; }
enum Stream : int { kField = 0, kPatrol = 1, kStreams = 2 };

struct Density { float field_s = 0.0f, patrol_s = 0.0f; };    // the mean seconds between two sorties of a stream (0: none)
// level 0 none, 1 low, 2 normal (the default), 3 busy
inline Density density(int level) {
    switch (level) {
    case 1: return { 600.0f, 1200.0f };
    case 2: return { 300.0f, 600.0f };
    case 3: return { 150.0f, 300.0f };
    default: return { 0.0f, 0.0f };
    }
}
inline const char* density_name(int level) {
    static const char* const n[] = { "None", "Low", "Normal", "Busy" };
    return n[std::clamp(level, 0, 3)];
}

struct Sortie {
    Kind kind = Kind::Patrol;
    int stream = kPatrol;
    int k = 0;                 // its number in its stream
    double start = 0.0;        // the clock's seconds
    int group = 1;             // aircraft in it (a patrol: 1..4; the airfield's: 1)
    uint32_t seed = 0;         // what its route is made from
};

inline double slot_start(uint32_t seed, int stream, int k, float mean) {
    return double(mean) * (double(k) + 0.2 + 0.6 * double(unit(hash(seed, uint32_t(stream) + 11u, uint32_t(k)))));
}
inline Sortie sortie(uint32_t seed, int stream, int k, float mean) {
    Sortie s;
    s.stream = stream; s.k = k; s.start = slot_start(seed, stream, k, mean);
    s.seed = hash(seed, uint32_t(stream) + 101u, uint32_t(k));
    const float u = unit(hash(s.seed, 7u));
    if (stream == kField) { s.kind = u < 0.5f ? Kind::Arrive : Kind::Depart; s.group = 1; }
    else { s.kind = Kind::Patrol; s.group = u < 0.4f ? 1 : u < 0.7f ? 2 : u < 0.9f ? 3 : 4; }
    return s;
}

// Where the schedule stands: the next sortie of each stream not yet launched.
struct Clock {
    int next[kStreams] = { -1, -1 };
    int level = -1;
};
constexpr double kStale = 30.0;        // a sortie more than this late (joined late, the game paused, the density changed) is skipped
// The sorties that are due at clock t (appended to out), the clock moved on. The first call - and a change of density -
// starts at the first sortie not yet stale, so nothing of the past is flown all at once.
inline void due(uint32_t seed, int level, double t, Clock& c, std::vector<Sortie>& out) {
    const Density d = density(level);
    const float mean[kStreams] = { d.field_s, d.patrol_s };
    for (int s = 0; s < kStreams; ++s) {
        if (mean[s] <= 0.0f) { c.next[s] = -1; continue; }
        if (c.next[s] < 0 || c.level != level) {
            int k = std::max(0, int(std::floor(t / double(mean[s]))) - 2);
            while (slot_start(seed, s, k, mean[s]) < t - kStale) ++k;
            c.next[s] = k;
        }
        for (int guard = 0; guard < 64 && slot_start(seed, s, c.next[s], mean[s]) <= t; ++guard, ++c.next[s]) {
            const Sortie so = sortie(seed, s, c.next[s], mean[s]);
            if (t - so.start <= kStale) out.push_back(so);
        }
    }
    c.level = level;
}

// ---- the coast and the routes ----------------------------------------------------------------------
struct Coast {
    glm::vec2 mid{0.0f};         // the area's middle (x, z)
    float area_r = 3000.0f;      // its radius: every place within it
    std::vector<float> d;        // per bearing i (angle 2 pi i / n from +x toward +z): metres to the sea; < 0 none within reach
    glm::vec2 dir(int i) const {
        const int n = int(d.size());
        const float a = 6.2831853f * float(((i % n) + n) % n) / float(n);
        return glm::vec2(std::cos(a), std::sin(a));
    }
    float at(int i) const { const int n = int(d.size()); return d[size_t(((i % n) + n) % n)]; }
    bool sea(int i) const { return at(i) >= 0.0f; }
};

struct Wp {
    glm::vec2 xz{0.0f};
    float agl = 300.0f;          // metres over the ground (or the sea)
    bool bomb = false;           // a bombing pass over the castle here (with the game's "Aircraft drop bombs")
};
struct Route {
    glm::vec2 spawn{0.0f};       // where it appears (out over the sea)
    float agl = 300.0f;          // its height when it appears
    float speed = 125.0f;        // m/s
    std::vector<Wp> wps;         // in order
    glm::vec2 exit_dir{1.0f, 0.0f};      // after the last waypoint: on this way, out of sight
};

// A sea bearing by chance (the coast nearest to the area first among equals); -1: no sea anywhere.
inline int pick_sea(const Coast& C, Rng& R) {
    std::vector<int> s;
    for (int i = 0; i < int(C.d.size()); ++i) if (C.sea(i)) s.push_back(i);
    if (s.empty()) return -1;
    return s[size_t(R.below(int(s.size())))];
}
// The sea bearing nearest to bearing i (searching both ways).
inline int nearest_sea(const Coast& C, int i) {
    const int n = int(C.d.size());
    for (int k = 0; k <= n / 2; ++k) {
        if (C.sea(i + k)) return ((i + k) % n + n) % n;
        if (C.sea(i - k)) return ((i - k) % n + n) % n;
    }
    return -1;
}
// A point `out` metres beyond the coast on bearing i (or beyond the area when there is no sea there).
inline glm::vec2 off_coast(const Coast& C, int i, float out) {
    const float base = C.sea(i) ? C.at(i) : C.area_r + 2000.0f;
    return C.mid + C.dir(i) * (base + out);
}

inline Route patrol_route(const Coast& C, uint32_t seed, bool bombs) {
    Rng R(seed);
    Route r;
    const int n = std::max(int(C.d.size()), 4);
    int i0 = pick_sea(C, R);
    if (i0 < 0) i0 = R.below(n);
    const int way = R.u() < 0.5f ? 1 : -1;
    const float agl0 = R.range(180.0f, 650.0f);
    r.agl = agl0;
    r.speed = R.range(115.0f, 150.0f);
    r.spawn = off_coast(C, i0, R.range(6000.0f, 8000.0f));
    auto wp = [&](glm::vec2 p, float k = 1.0f) { r.wps.push_back({ p, agl0 * k, false }); };
    // in from the sea: to just off the coast
    wp(off_coast(C, i0, R.range(500.0f, 1000.0f)));
    // along the coast, a few legs: while there is coast on that bearing and it is not far beyond the area
    int i = i0;
    const int legs = 2 + R.below(4);
    for (int j = 0; j < legs; ++j) {
        const int nx = i + way;
        if (!C.sea(nx) || C.at(nx) > 2.5f * C.area_r) break;
        i = nx;
        wp(C.mid + C.dir(i) * (C.at(i) + R.range(-150.0f, 400.0f)), R.range(0.8f, 1.15f));
    }
    // round the whole area: one to 1.3 turns from where it came in, a bearing or two a leg
    const float ring = C.area_r * R.range(0.85f, 1.3f);
    const int turn = int(float(n) * R.range(1.0f, 1.3f));
    const bool cross = R.u() < 0.3f;
    const int cross_at = int(float(turn) * R.range(0.35f, 0.65f));
    bool bomb_left = bombs && R.u() < 0.35f;
    for (int done = int(std::abs(i - i0)); done < turn;) {
        const int step = 1 + (R.u() < 0.4f ? 1 : 0);
        i += way * step; done += step;
        if (cross && done >= cross_at && done - step < cross_at) {
            // across the middle once (a bombing pass, when it carries bombs), then on round from the far side
            r.wps.push_back({ C.mid + glm::vec2(R.range(-300.0f, 300.0f), R.range(-300.0f, 300.0f)), agl0 * 0.7f, bomb_left });
            bomb_left = false;
            i += n / 2;      // (the crossing does not count: the circle round is still flown whole)
            continue;
        }
        float rr = ring * R.range(0.85f, 1.15f);
        if (C.sea(i) && C.at(i) < rr) rr = C.at(i) + R.range(200.0f, 600.0f);      // (the coast is nearer: along it, over the water)
        wp(C.mid + C.dir(i) * rr, R.range(0.75f, 1.3f));
    }
    if (bomb_left) {      // (no crossing on this one: a pass over the middle half-way)
        const size_t at = r.wps.size() / 2;
        r.wps.insert(r.wps.begin() + long(at), Wp{ C.mid, agl0 * 0.7f, true });
    }
    // out to sea by the nearest sea bearing
    int ex = nearest_sea(C, i);
    if (ex < 0) ex = i;
    wp(off_coast(C, ex, R.range(4000.0f, 6000.0f)), 1.2f);
    r.exit_dir = C.dir(ex);
    return r;
}

// An aircraft that leaves the airfield (after its climb-out): out over the sea on a sea bearing by chance, climbing.
inline Route departure_route(const Coast& C, uint32_t seed) {
    Rng R(seed ^ 0xDE9A27u);
    Route r;
    int j = pick_sea(C, R);
    if (j < 0) j = 0;
    r.agl = R.range(350.0f, 700.0f);
    r.speed = R.range(120.0f, 145.0f);
    r.wps.push_back({ off_coast(C, j, R.range(2000.0f, 3500.0f)), r.agl, false });
    const int j2 = C.sea(j + 1) && R.u() < 0.5f ? j + 1 : C.sea(j - 1) ? j - 1 : j;      // (a bearing beside it, if that is sea too)
    r.wps.push_back({ off_coast(C, j2, R.range(7000.0f, 9000.0f)), r.agl * R.range(1.4f, 2.0f), false });
    r.exit_dir = C.dir(j);
    return r;
}

// Where an arriving aircraft appears: out over the sea, 7 - 10 km beyond the coast on a sea bearing by chance (from
// there the airfield's approach takes it to the runway).
inline glm::vec2 arrival_spawn(const Coast& C, uint32_t seed) {
    Rng R(seed ^ 0xA77A1u);
    int j = pick_sea(C, R);
    if (j < 0) j = 0;
    return off_coast(C, j, R.range(7000.0f, 10000.0f));
}

}  // namespace vibe::game::air
