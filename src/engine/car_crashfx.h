#pragma once
// CRASH SPECTACLE (2026-12-05; the owner: "wheels breaking off, glass shattering out of a crashed car, sparks off
// scraping metal, fire and smoke from a wrecked engine"). The RULES as plain numbers - no engine, no Vulkan
// (tests/test_car_crashfx.cpp, tag [crashfx]). engine/car_damage.cpp applies the wheel and pane rules inside its
// blows; vk_engine/car_crashfx.cpp shows all four (the loose wheel, the glass dice, the sparks, the fire) and puts
// them on the network. docs/ARCHITECTURE.md "Crash spectacle".
//
//   wheels   a wheel loses strength (car_damage State::wheel_hp, 150) by blows near it, as before: 14 hit points per
//            m/s over 8 within 0.45 m of the tyre. NEW: a blow on the wheel's face (along its axle - a side hit at the
//            wheel, the car on its side, a kerb's face) costs kAxialBlow times as much (the arms are weakest that
//            way), and a landing on one or two wheels (a corner) past kCornerLand m/s into the ground costs those
//            wheels kCornerLandHp per m/s over it. At none the wheel is torn off: it becomes a body of its own - a
//            rubber tyre on a rim (wheel_body: mass, inertia of a ring and a disc, restitution and grip of the race
//            track's tyre walls) spinning as it rolled and thrown out along its axle.
//   glass    every pane has a strength and a crack: the laminated windscreen (kLaminatedHp) cracks into a web
//            round where it was struck and stays in until it is pushed out (a crushed roof, a blow that takes the
//            rest); the toughened side and rear windows (kTemperedHp) craze and then crumble into dice. pane_cost:
//            what one blow costs a pane; a blow while the car tumbles costs kRolledPane times as much.
//   sparks   steel on a hard surface throws sparks at a rate by how fast it slides and how hard it is pressed
//            (spark_rate); on dirt it throws dust (the caller asks the ground). A hard blow between cars or
//            against a wall throws a shower (shower_count).
//   fire     an engine destroyed (health under kFireDeadHealth) catches fire with chance kFireChance - decided once
//            from the damage itself, so the same on every machine -, a front hit at kFireFrontHit m/s or more
//            always. It smoulders for ignite_delay seconds (black smoke), then burns (fire_look: flames growing over
//            kFireGrow s, a light, thick black smoke), dies down after kEngineBurn s and goes out; a total wreck
//            (total_wreck) spreads into the cabin after kSpreadAt s and burns as a whole car until kTotalBurn s,
//            the body charred. It never explodes by itself (kFireExplodes false).
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::crashfx {

inline float clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
inline float smooth(float a, float b, float x) { const float t = clamp01((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline uint32_t hash(uint32_t x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }
inline float hash01(uint32_t x) { return float(hash(x) & 0xFFFFFFu) / float(0x1000000); }

// ---------------------------------------------------------------------------------------------- 1. WHEELS
constexpr float kAxialBlow = 1.6f;          // a blow on the wheel's face (along its axle) costs this much more
constexpr float kCornerLand = 11.0f;        // m/s into the ground on one or two wheels before the wheels lose strength by it
constexpr float kCornerLandHp = 45.0f;      // ... hit points per m/s over it (one wheel; two share: 0.6 each)
// What a blow costs a wheel beyond car_damage's rule: the factor for which way it came (`n_in` in the car's frame).
inline float wheel_blow_factor(glm::vec3 n_in) {
    const float l = glm::length(n_in);
    return (l > 1e-4f && std::abs(n_in.x) > 0.9f * l) ? kAxialBlow : 1.0f;
}
// A landing on `wheels_down` wheels at `vn` m/s into the ground (after the springs: car_landing.h wheel_knock): the
// hit points each of those wheels loses (0 for three or four wheels down - the arms share it: car_damage::landing).
inline float corner_landing_cost(float vn, int wheels_down, float toughness = 1.0f) {
    if (wheels_down < 1 || wheels_down > 2 || !(vn > kCornerLand)) return 0.0f;
    return (vn - kCornerLand) * kCornerLandHp * (wheels_down == 1 ? 1.0f : 0.6f) / std::max(toughness, 0.2f);
}
// THE LOOSE WHEEL: a tyre (55 % of its mass, a ring at 0.85 r) on a steel rim (45 %, about a disc of 0.75 r).
// `radius`, `width`: the car's wheel; `car_mass`: kg (a heavy car's wheel is heavier). Inertia x about its axle,
// y about a diameter (as engine/tyre_wall.h hands a tyre to PhysicsWorld::add_tyre_stack).
struct WheelBody { float mass = 17.0f, r = 0.32f, hh = 0.1f; glm::vec2 inertia{0.0f}; float restitution = 0.45f, friction = 0.9f; };
inline WheelBody wheel_body(float radius, float width, float car_mass) {
    WheelBody b;
    b.r = std::max(radius, 0.2f);
    b.hh = std::max(0.5f * width, 0.08f);
    const float k = (b.r / 0.32f) * (b.r / 0.32f) * std::clamp(std::sqrt(std::max(car_mass, 100.0f) / 1300.0f), 0.8f, 2.2f);
    b.mass = std::clamp(17.0f * k, 10.0f, 140.0f);
    const float mt = 0.55f * b.mass, mr = 0.45f * b.mass;
    const float ix = mt * (0.85f * b.r) * (0.85f * b.r) + 0.5f * mr * (0.75f * b.r) * (0.75f * b.r);
    b.inertia = glm::vec2(ix, 0.5f * ix + b.mass * (2.0f * b.hh) * (2.0f * b.hh) / 12.0f);
    return b;
}
// The spin of a wheel rolling at `v` on ground whose up is `up` (no slip at its foot): w x (-r up) + v = 0.
inline glm::vec3 rolling_spin(glm::vec3 v, glm::vec3 up, float r) { return glm::cross(up, v) / std::max(r, 0.05f); }
// How it leaves the car: the car's velocity, out along its axle (`axle` pointing away from the car) by how hard it was
// torn off, and up a little.
inline glm::vec3 throw_velocity(glm::vec3 car_v, glm::vec3 axle, glm::vec3 up, float closing) {
    return car_v * 0.9f + axle * (1.5f + 0.08f * std::min(closing, 40.0f)) + up * 1.2f;
}

// ---------------------------------------------------------------------------------------------- 2. GLASS
enum class Pane : uint8_t { Laminated = 0, Tempered = 1 };
inline Pane pane_kind(int w) { return w == 0 ? Pane::Laminated : Pane::Tempered; }      // (car_damage kWinFront = 0)
constexpr float kLaminatedHp = 90.0f, kTemperedHp = 30.0f;
inline float pane_hp(int w) { return pane_kind(w) == Pane::Laminated ? kLaminatedHp : kTemperedHp; }
constexpr float kPaneReach = 0.4f;          // a blow within this of the pane's box
constexpr float kRolledPane = 2.5f;         // a blow while the car tumbles
// What one blow costs a pane: `closing` m/s, `dist` metres from the pane's box. Near it: 6 per m/s over 3.
// `same_side` / `front`: the blow landed on the pane's own side of the car (a side window) or in the car's front half
// (the windscreen) - the door or the pillar pushed in cracks the glass in it from further away: 4 per m/s over 8 /
// 2.5 per m/s over 10. A pane at the roof's crush: see car_damage hit.
inline float pane_cost(int w, float closing, float dist, bool same_side, bool front, bool rolled) {
    float c = 0.0f;
    if (closing > 3.0f && dist < kPaneReach) c += (closing - 3.0f) * 6.0f * (1.0f - dist / kPaneReach);
    if (pane_kind(w) == Pane::Tempered) { if (same_side && closing > 8.0f && dist < 1.2f) c += (closing - 8.0f) * 4.0f; }
    else if (front && closing > 10.0f) c += (closing - 10.0f) * 2.5f;
    return rolled ? c * kRolledPane : c;
}
// The crack drawn on a pane (0 none .. 255 a web from edge to edge) from its strength left. A pane once struck shows
// at least a small star (48).
inline uint8_t crack_level(int w, float hp) {
    const float hp0 = pane_hp(w);
    if (!(hp < hp0 - 1e-3f)) return 0;
    const float k = clamp01(1.0f - hp / hp0);
    return uint8_t(std::lround(48.0f + 207.0f * k));
}
// ... and the strength a crack stands for (a decoded state: car_damage decode).
inline float hp_of_crack(int w, uint8_t crack) {
    if (crack == 0) return pane_hp(w);
    return pane_hp(w) * (1.0f - clamp01((float(crack) - 48.0f) / 207.0f));
}

// ---------------------------------------------------------------------------------------------- 3. SPARKS
constexpr float kScrapeMin = 1.5f;          // m/s of sliding before steel throws sparks
constexpr float kSparksMax = 260.0f;        // per second, one contact
// Sparks a second from one contact sliding at `slide` m/s, pressed `press` (0 a touch .. 1 the car's weight on it).
inline float spark_rate(float slide, float press) {
    if (!(slide > kScrapeMin)) return 0.0f;
    return std::min(kSparksMax, 9.0f * (slide - 1.0f) * (0.4f + 1.6f * clamp01(press)));
}
// A hard blow of steel on steel or stone (`closing` m/s): the sparks of the shower (none under 5 m/s).
inline int shower_count(float closing) { return closing <= 5.0f ? 0 : std::min(90, int((closing - 5.0f) * 6.0f)); }
// The light a scrape throws on what is round it, by its sparks a second (0 .. 1; the caller flickers it).
inline float spark_light(float rate) { return clamp01(rate / 180.0f); }

// ---------------------------------------------------------------------------------------------- 4. FIRE
enum FireStage : uint8_t { kNoFire = 0, kSmoulder = 1, kBurning = 2, kFireOut = 3 };
constexpr float kFireDeadHealth = 0.02f;    // the engine destroyed (engine/car_engine.h health: a 55 km/h head-on hit)
constexpr float kFireChance = 0.4f;         // ... catches fire this often
constexpr float kFireFrontHit = 24.0f;      // m/s: a front hit this hard always does (86 km/h)
constexpr float kFireGrow = 8.0f;           // s: the flames grow from licks at the bonnet's gaps to the whole bay
constexpr float kEngineBurn = 75.0f;        // s: an engine fire burns this long, then dies down over kDieDown
constexpr float kDieDown = 20.0f;
constexpr float kSpreadAt = 40.0f;          // s: a total wreck's fire reaches the cabin
constexpr float kSpreadGrow = 15.0f;
constexpr float kTotalBurn = 150.0f;        // s: then the whole car burns down over kTotalDown
constexpr float kTotalDown = 30.0f;
constexpr float kSmokeAfter = 20.0f;        // s of smoke after the last flame
constexpr bool  kFireExplodes = false;      // a burning wreck does not blow up by itself (shots and blasts still can: car_shot.cpp)
// Does a destroyed engine catch fire? `seed`: from the damage (the same on every machine).
inline bool fire_from_dead_engine(uint32_t seed) { return hash01(seed * 2654435761u + 17u) < kFireChance; }
// Seconds between the engine's end and the first flame (black smoke meanwhile): 3 .. 6.
inline float ignite_delay(uint32_t seed) { return 3.0f + 3.0f * hash01(seed * 40503u + 101u); }
// A wreck whose fire spreads to the whole car: blown up, four pieces or more gone, or its cage pushed in 0.45 m.
inline bool total_wreck(int pieces_lost, float max_disp, bool exploded) { return exploded || pieces_lost >= 4 || max_disp > 0.45f; }
// The fire at `age` seconds after the first flame (< 0: smouldering, before it).
struct FireLook {
    float flame = 0.0f;       // 0 .. 1: the engine bay's flames (under and through the bonnet)
    float cabin = 0.0f;       // 0 .. 1: the whole car burning (a total wreck's spread)
    float smoke = 0.0f;       // the smoke's mass (car_smoke.h EngineSmoke::mass's scale: 1 = a black column)
    float light = 0.0f;       // the light it throws (0 .. ~2)
    bool  charred = false;    // the body's paint burnt
    bool  out = false;        // nothing left: no flame, no smoke
    FireStage stage = kNoFire;
};
inline float fire_end(bool total) { return total ? kTotalBurn + kTotalDown : kEngineBurn + kDieDown; }
inline FireLook fire_look(float age, bool total) {
    FireLook o;
    if (age < 0.0f) { o.stage = kSmoulder; o.smoke = 0.45f + 0.25f * smooth(-6.0f, 0.0f, age); return o; }
    const float end = fire_end(total);
    if (age >= end + kSmokeAfter) { o.stage = kFireOut; o.out = true; o.charred = total; return o; }
    o.stage = age < end ? kBurning : kFireOut;
    const float grow = smooth(0.0f, kFireGrow, age);
    const float down = total ? 1.0f - smooth(kTotalBurn, end, age) : 1.0f - smooth(kEngineBurn, end, age);
    o.flame = (0.18f + 0.82f * grow) * down;
    if (total) o.cabin = smooth(kSpreadAt, kSpreadAt + kSpreadGrow, age) * down;
    if (age >= end) o.flame = o.cabin = 0.0f;
    const float burning = std::max(o.flame, 1.4f * o.cabin);
    o.smoke = age < end ? 0.55f + 0.75f * burning : 0.5f * (1.0f - smooth(end, end + kSmokeAfter, age));
    o.light = 0.9f * o.flame + 1.3f * o.cabin;
    o.charred = total && age > kSpreadAt + 0.6f * kSpreadGrow;
    return o;
}
// The flames' light flickers: two incommensurate wobbles and a hash step (0.6 .. 1.15 of its strength).
inline float flicker(float t, uint32_t seed) {
    const float a = std::sin(t * 13.1f + float(seed & 63u)) * 0.5f + std::sin(t * 7.3f + 1.7f) * 0.35f;
    const float b = hash01(uint32_t(t * 24.0f) * 977u + seed) - 0.5f;
    return std::clamp(0.88f + 0.16f * a + 0.22f * b, 0.6f, 1.15f);
}

// ---------------------------------------------------------------------------------------------- THE WIRE (Event::CarFx)
// One event per change, sent by the machine that speaks for the car (it simulates it), checked and passed on by the
// host (net.cpp: not for a car somebody else drives). to = key << 16 | what << 12 | index << 8 | value.
enum What : uint8_t { kWheelOff = 1, kPane = 2, kFire = 3 };
inline uint32_t pack_to(uint16_t key, What what, int index, uint8_t value) { return (uint32_t(key) << 16) | (uint32_t(what & 15u) << 12) | (uint32_t(index & 15) << 8) | value; }
struct Unpacked { uint16_t key = 0; What what = kWheelOff; int index = 0; uint8_t value = 0; };
inline Unpacked unpack_to(uint32_t to) {
    Unpacked u; u.key = uint16_t(to >> 16); u.what = What((to >> 12) & 15u); u.index = int((to >> 8) & 15u); u.value = uint8_t(to & 0xFFu);
    return u;
}
inline bool event_ok(const Unpacked& u) {
    if (u.key == 0) return false;
    if (u.what == kWheelOff) return u.index < 4;
    if (u.what == kPane) return u.index < 6;
    if (u.what == kFire) return u.index == 0 && u.value <= kFireOut;
    return false;
}

}  // namespace vibe::crashfx
