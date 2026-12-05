#pragma once
// CAR SMOKE, the rules (2026-12-03; no engine types: tests/test_car_smoke.cpp, tag [smoke]; the game's
// side is vk_engine/car_smoke.cpp, the particles engine/gpu_particles.h kind TyreSmoke).
//
//   * TYRE SMOKE comes from HEAT, and heat from friction: the power rubbed into the contact patch is
//     grip x load x the speed the rubber slides at (along: wheel speed against road speed; across:
//     the sideways speed once the tyre is past the slip angle where it grips best). Each tyre keeps a
//     temperature: it rises with that power and cools by itself. Under the smoke point nothing shows
//     (a chirp at a gear change, a quick correction); held - a burnout, a long slide, locked wheels
//     from speed - the smoke comes in over a few tenths of a second and gets thick. So how much and
//     how dense is by the energy that went in, not by a switch.
//   * THE SURFACE: on asphalt white-blue smoke; on a wet road a third of it (the water carries the
//     heat off) and spray; on earth no smoke but dust (jeep_marks' own); on grass, snow, sand nothing.
//   * THE EXHAUST: a warm modern engine shows nothing but hot air at the pipe, and that is torn away
//     by the car's own wake as soon as it moves. A puff comes when the throttle is stamped on (the
//     mixture goes rich for a moment) and at a change of gear under load; an old carburettor engine
//     shows more of it, a diesel a dark puff and a thin dark trail while it pulls hard. A cold engine
//     steams for its first half minute. Emission is by what the engine DOES, never by time alone.
//   * VORTONS: the smoke rolls because the air round it turns. A few vortex particles (a place, an
//     axis, a strength, a core) are shed with the smoke - by a spinning wheel about its axle, by the
//     hot smoke itself as it rises - and every smoke particle is carried round those near it
//     (gpu_particles.comp sums the same formula as vorton_velocity here).
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::car_smoke {

enum Surface : int { Asphalt = 0, Earth = 1, Soft = 2 };       // (Soft: grass, snow, sand - nothing burns there)

struct WheelIn {
    bool    contact = false;
    float   wheel_speed = 0.0f;     // |spin| x radius (m/s)
    float   v_long = 0.0f;          // the contact point's speed along the wheel (m/s, signed the same way as wheel_speed, >= 0)
    float   v_lat = 0.0f;           // ... and across it (m/s, >= 0)
    float   load = 1.0f;            // the wheel's share of its static load (1 = standing still)
    float   grip = 1.0f;            // the surface's grip
    Surface surface = Asphalt;
    float   wet = 0.0f;             // 0 dry .. 1 standing water
};

// The speed the rubber slides over the road at (m/s): along and across, each past what a rolling,
// gripping tyre does anyway.
inline float slide_speed(const WheelIn& w) {
    if (!w.contact) return 0.0f;
    const float along = std::max(0.0f, std::abs(w.wheel_speed - w.v_long) - 0.8f);
    // (across: only past the slip angle where a tyre grips best - about 8 degrees; at 11 it slides)
    const float ang = std::atan2(w.v_lat, std::max(w.v_long, 2.5f));
    const float t = glm::clamp((ang - 0.14f) / (0.30f - 0.14f), 0.0f, 1.0f);
    const float across = w.v_lat * t * t * (3.0f - 2.0f * t);
    return std::sqrt(along * along + across * across);
}

// The friction's power into the patch, in units of "a tyre sliding at 1 m/s under its static load".
inline float slide_power(const WheelIn& w) { return slide_speed(w) * std::max(w.load, 0.0f) * glm::clamp(w.grip, 0.2f, 1.3f); }

struct Tyre { float heat = 0.0f; float acc = 0.0f; float vort_acc = 0.0f; };

constexpr float kHeatGain = 0.9f;       // heat a second per unit of power
constexpr float kHeatLoss = 0.8f;       // 1/s
constexpr float kSmokePoint = 2.5f;     // heat from which the rubber smokes
constexpr float kSmokeFull = 12.0f;     // ... and from which it could not smoke more

struct TyreOut {
    float smoke = 0.0f;         // 0..1 how hard it smokes now
    float rate = 0.0f;          // smoke particles a second
    float opacity = 0.0f;       // of each
    float size = 0.0f;          // radius at birth (m)
    float life = 0.0f;          // s
    glm::vec3 color{0.0f};      // albedo
    float spray = 0.0f;         // water droplets a second (a wet road)
    float mark = 0.0f;          // 0..1 rubber laid on the road
    // FOR THE SMOKE VOLUME (smoke_volume.h Source::smoke): the smoke MASS the patch gives off, by the friction's
    // POWER once the rubber is hot - what is burnt off is what the sliding puts in. 1: a tyre well alight (a slide
    // at 10 m/s under its load); a burnout at the limiter 2.5 (held there: the patch cannot burn more than it
    // holds); a hot tyre that has just stopped sliding still fumes a little.
    float mass = 0.0f;
    float power = 0.0f;         // the friction's power into the patch (slide_power)
};
constexpr float kMassPower = 10.0f;     // the power at which a hot tyre gives off mass 1
constexpr float kMassMax = 2.5f;
constexpr float kFume = 0.06f;          // what a tyre at full heat still gives off when it no longer slides

// How hard a wheel is pressed on the road, against its share at rest (1 = at rest): from its spring.
// rest: the spring's length with the car standing (m), len: its length now, hz: the suspension's own
// frequency - standing, the spring is pressed in by g / (2 pi hz)^2 from where it carries nothing.
inline float wheel_load(float rest, float len, float hz) {
    const float w = 6.2831853f * std::max(hz, 0.3f);
    const float sag = 9.81f / (w * w);
    return glm::clamp(1.0f + (rest - len) / std::max(sag, 1e-3f), 0.0f, 3.0f);
}

// One tyre over dt: its heat, and what comes off it. `quality` 0 off, 1 low, 2 high (the particle
// count; the heat is the same).
inline TyreOut tyre_step(Tyre& t, const WheelIn& w, float dt, int quality = 2) {
    TyreOut o;
    const float p = slide_power(w);
    o.power = p;
    // (exact for a constant p over the step: stable at any dt)
    const float eq = p * kHeatGain / kHeatLoss;
    t.heat = eq + (t.heat - eq) * std::exp(-kHeatLoss * std::max(dt, 0.0f));
    if (!w.contact || w.surface != Asphalt) { t.heat *= std::exp(-2.0f * std::max(dt, 0.0f)); }      // (off the road it is cooled by what it runs through)
    const float sl = slide_speed(w);
    o.mark = w.surface == Asphalt ? glm::clamp((sl - 0.6f) / 4.0f, 0.0f, 1.0f) : 0.0f;
    if (!w.contact || w.surface != Asphalt || quality <= 0) return o;
    float hot = glm::clamp((t.heat - kSmokePoint) / (kSmokeFull - kSmokePoint), 0.0f, 1.0f);
    hot = hot * hot * (3.0f - 2.0f * hot);
    const float now = glm::clamp((sl - 1.5f) / 3.5f, 0.0f, 1.0f);      // (it smokes while it slides, not after)
    const float wetk = 1.0f - 0.67f * glm::clamp(w.wet, 0.0f, 1.0f);
    o.smoke = hot * now * wetk;
    o.mass = hot * wetk * std::min(p / kMassPower + kFume, kMassMax);
    // (never a lone puff: a wheel that smokes at all gives enough of them to overlap - thin smoke is thinner puffs, not fewer)
    const float full = quality >= 2 ? 95.0f : 40.0f;
    o.rate = o.smoke > 0.0f ? std::max(o.smoke, 0.35f) * full : 0.0f;
    o.opacity = (0.20f + 0.30f * hot) * wetk * (quality >= 2 ? 1.0f : 1.5f) * std::min(1.0f, o.smoke / 0.35f + 0.25f);
    o.size = 0.16f + 0.14f * hot;
    o.life = 5.0f + 4.0f * hot;
    // (burnt rubber: white with a little blue in it; thinner smoke is bluer)
    o.color = glm::mix(glm::vec3(0.78f, 0.82f, 0.90f), glm::vec3(0.90f, 0.91f, 0.93f), hot);
    o.spray = glm::clamp(w.wet, 0.0f, 1.0f) * glm::clamp(sl / 6.0f, 0.0f, 1.0f) * 120.0f;
    return o;
}

// Where the smoke leaves a tyre and how: at the back edge of the patch, carried round by the
// tread - backwards along the road under a wheel that spins forwards, forwards under a locked one -
// a little up into the arch and out to the car's side.
//   fw: the wheel's forward along the road, up, out: the axle's direction away from the car;
//   v: the contact point's velocity over the ground; spin_speed: spin x radius, signed (+ = forwards).
inline void tyre_throw(glm::vec3 fw, glm::vec3 up, glm::vec3 out, glm::vec3 v, float spin_speed, float radius, glm::vec3 patch,
                       glm::vec3& pos, glm::vec3& vel) {
    const float v_long = glm::dot(v, fw);
    const float tread = v_long - spin_speed;             // the tread's speed over the road at the patch (+ = forwards)
    const float s = glm::clamp(tread / 6.0f, -1.0f, 1.0f);
    pos = patch + fw * (0.35f * radius * s) + up * 0.05f;
    // (a third of the tread's speed is given to the air it drags, no more than 7 m/s; a quarter of the car's own)
    const float drag = glm::clamp(tread * 0.33f, -7.0f, 7.0f);
    vel = v * 0.25f + fw * drag + up * (0.5f + 0.10f * std::abs(drag)) + out * (0.5f + 0.12f * std::abs(drag));
}

// ---- DUST off unmade ground (2026-12-04: into the smoke volume as its own kind - smoke_volume.h KDust - where it
// was particles of its own; the particles stay where the volume does not reach). A rolling wheel throws up earth by its
// speed - a trail that hangs behind the car - and one that slides throws much more; wet ground little.
// (2026-12-05, "dirt smoke must be the fluid's and the particles'": the dust also makes the particle layer's tracers and
//  vortons - smoke_tracers.h DustTune -, it comes off the ground it is on - ground_dust -, damp ground gives less, and a spinning
//  or sliding wheel throws it - dust_throw: a rooster tail. Every car on loose ground: the driven one, traffic, remote players'.)
// THE GROUND: how much loose earth a wheel can throw up there (0..1) and the colour of that dust. `surf`: the car's ground kind
// (jeep.cpp: 0 road / paving, 1 grass, 2 sand, 3 snow, 4 rock and scree), `dirt_road`: a dirt road, the race track, the hill
// track, the quarry's haul road (highway::on_dirt), `water`: how deep the wheel stands in water (m).
struct GroundDust { float loose = 0.0f; glm::vec3 color{0.60f, 0.50f, 0.38f}; };
inline GroundDust ground_dust(int surf, bool dirt_road, float water = 0.0f) {
    GroundDust g;
    if (water > 0.05f) return g;                                                        // (in water: spray, no dust)
    if (dirt_road) { g.loose = 1.0f; g.color = glm::vec3(0.60f, 0.49f, 0.36f); return g; }      // (packed earth with a loose top: the most and the classic tan)
    switch (surf) {
    case 1: g.loose = 0.35f; g.color = glm::vec3(0.46f, 0.38f, 0.28f); break;          // (a field: earth between the grass, darker - torn turf and mud)
    case 2: g.loose = 0.80f; g.color = glm::vec3(0.74f, 0.66f, 0.52f); break;          // (sand: pale)
    case 4: g.loose = 0.55f; g.color = glm::vec3(0.58f, 0.54f, 0.47f); break;          // (rock and scree: grey grit)
    default: break;                                                                     // (the road, paving; snow - no dust)
    }
    return g;
}
struct DustOut {
    float mass = 0.0f;          // for the volume (smoke_volume.h Source::smoke): 1 a wheel rolling fast on a dry dirt road, 3 one spinning hard
    float rate = 0.0f;          // particles a second where the volume does not take it
    float opacity = 0.0f, size = 0.0f, life = 0.0f;
    float roll = 0.0f, slide = 0.0f;    // 0..1: how much of it the rolling and the sliding make
};
// One wheel's dust: by its speed over the ground (a trail behind a car that drives on dirt) and much more by how fast it slides
// or spins (slide_speed); `wet` 0 dry .. 1 soaked (the ground's own wetness or the rain, whichever is more: damp earth holds
// together - a third of the wetness takes half the dust, soaked none), `loose` the ground's (ground_dust).
inline DustOut dust_step(const WheelIn& w, float wet, float loose = 1.0f) {
    DustOut o;
    if (!w.contact || w.surface == Asphalt || loose <= 0.0f) return o;
    const float dry = 1.0f - glm::clamp(wet, 0.0f, 1.0f);
    const float keep = dry * dry * glm::clamp(loose, 0.0f, 1.0f);
    o.roll = glm::smoothstep(1.5f, 16.0f, w.v_long);
    o.slide = glm::smoothstep(1.0f, 7.0f, slide_speed(w));
    o.mass = (1.2f * o.roll + 2.2f * o.slide) * keep;
    o.rate = (18.0f * o.roll + 60.0f * o.slide) * keep;
    o.opacity = 0.22f + 0.18f * o.slide;
    o.size = 0.22f + 0.18f * o.roll;
    o.life = 2.6f + 2.0f * o.roll;
    return o;
}
// WHERE THE DUST LEAVES THE WHEEL AND HOW (the source's patch and throw, for the grids and the tracers): rolling, the tread
// lifts it off the back of the patch and the car's wake takes a share of the car's speed - it rises behind the car and is left
// there; a wheel that SPINS throws the earth back off the tread at near the tread's speed against the road, up at about 40
// degrees (the rooster tail); one that slides sideways bulldozes it the way it slides, out to that side. (Arguments as
// tyre_throw's; `roll`, `slide` from dust_step.)
inline void dust_throw(glm::vec3 fw, glm::vec3 up, glm::vec3 out, glm::vec3 v, float spin_speed, float radius, glm::vec3 patch,
                       float roll, float slide, glm::vec3& pos, glm::vec3& vel) {
    const float v_long = glm::dot(v, fw);
    const float tread = glm::clamp(v_long - spin_speed, -20.0f, 20.0f);     // (+: the tread goes forwards over the road - locked; -: spinning)
    const glm::vec3 v_side = v - fw * v_long - up * glm::dot(v, up);
    pos = patch + fw * (-0.35f * radius * (tread > 0.0f ? -1.0f : 1.0f)) + up * 0.06f;
    vel = v * 0.30f + up * (0.5f + 0.9f * roll + 0.04f * std::abs(v_long)) + out * (0.4f + 0.3f * roll);
    vel += fw * (0.55f * tread) + up * (0.45f * std::abs(tread));            // (the rooster tail, or the plough of a locked wheel)
    vel += v_side * (0.6f * slide) + up * (0.25f * slide * glm::length(v_side));
}

// ---- A DAMAGED ENGINE'S SMOKE (2026-12-04: into the smoke volume, smoke_volume.h KEngine; it was billboards of its own).
// Below 75 % of its health an engine smokes from under the bonnet: thin and pale at first (coolant steam, a little oil),
// more and darker as it goes, a thick black column from one that has died. Hot: it climbs.
struct EngineSmoke {
    float mass = 0.0f;          // for the volume
    float soot = 0.0f;          // the share of black soot in it (0 pale grey .. 1 black)
    float heat = 0.0f;          // its heat at the source (what lifts it: smoke_volume.h Source::heat)
    float rise = 0.0f;          // the speed it leaves the bonnet with (m/s, up)
    float rate = 0.0f;          // particles a second where the volume does not take it
    float bright = 1.0f;        // ... their brightness (0.1 black .. 0.85 pale)
};
constexpr float kEngineSmokes = 0.75f;      // (engine/car_engine.h kSmoke: keep in step)
inline EngineSmoke engine_smoke(float health) {
    EngineSmoke o;
    if (health >= kEngineSmokes) return o;
    const float k = glm::smoothstep(kEngineSmokes, 0.08f, health);
    const float dark = glm::smoothstep(0.55f, 0.05f, health);       // (all ink only once it has died)
    // (2026-12-05: a plume, not a wall - at 0.9 the volume drew a black block that hid the car, and 0.33 still did at
    //  15 %; a damaged engine's smoke is a tenth of a hard burnout's wheel at most, only wisps while it is mostly steam)
    o.mass = 0.04f + 0.10f * k * std::sqrt(k);
    o.soot = 0.12f + 0.85f * dark;
    o.heat = 1.2f + 1.3f * k;
    o.rise = 0.7f + 1.3f * k;
    o.rate = 3.0f + 16.0f * k;
    o.bright = glm::mix(0.85f, 0.10f, dark);
    return o;
}

// ---- the exhaust -------------------------------------------------------------------------------
enum Engine : int { Modern = 0, Old = 1, Diesel = 2 };

struct Exhaust {
    float load_was = 0.0f;
    int   gear_was = 0;
    float run_t = 0.0f;         // seconds since the engine was started
    float pend = 0.0f;          // puffs still to come out (a stab's puff is a few tenths of a second long)
    float acc = 0.0f;
    bool  was_running = false;
    float high_t = 9.0f;        // seconds since the load was last high (a lift straight after: an afterfire)
    bool  armed = false;
};

struct ExhaustIn {
    bool   running = false;
    float  rpm = 0.0f;          // 0..1 of the engine's limit
    float  load = 0.0f;         // 0..1 the throttle that reaches it
    int    gear = 0;
    float  speed = 0.0f;        // m/s
    Engine engine = Modern;
    bool   cold = false;        // the air is cold enough for steam (winter, night)
    bool   boost = false;       // the turbo boost pushes
};

struct ExhaustOut {
    float     shimmer = 0.0f;       // the hot air at the pipe (the lens's heat shimmer; 1 was "a revving car")
    uint32_t  puffs = 0;            // smoke particles to let out this step
    float     opacity = 0.0f, size = 0.0f, life = 0.0f;
    glm::vec3 color{0.0f};
    bool      pop = false;          // an afterfire: unburnt fuel lit in the pipe (a lift or a change of gear on the boost, an old engine on a lift from high revs)
};

// How fast the car's wake tears the exhaust apart: 1 standing, a tenth at 60 km/h, a 25th at 100.
inline float wake_keep(float speed) { const float s = std::max(speed, 0.0f) / 5.5f; return 1.0f / (1.0f + s * s); }

inline ExhaustOut exhaust_step(Exhaust& e, const ExhaustIn& in, float dt) {
    ExhaustOut o;
    dt = glm::clamp(dt, 0.0f, 0.1f);
    if (!in.running) { e.was_running = false; e.load_was = 0.0f; e.pend = 0.0f; e.gear_was = in.gear; return o; }
    if (!e.was_running) { e.was_running = true; e.run_t = 0.0f; e.gear_was = in.gear; e.armed = false; e.pend += in.engine == Modern ? 2.0f : in.engine == Old ? 6.0f : 9.0f; }      // (the start: a puff)
    e.run_t += dt;
    const float keep = wake_keep(in.speed);
    // -- the hot air: faint at idle, more as it works, gone in the wake
    o.shimmer = (0.22f + 0.35f * in.rpm + 0.45f * in.load + (in.boost ? 0.9f : 0.0f)) * (in.boost ? std::max(keep, 0.35f) : keep);
    // -- a stab of the throttle: the load up by more than half within a tenth of a second or so
    const float rise = dt > 0.0f ? (in.load - e.load_was) / dt : 0.0f;
    const float stab = glm::clamp((rise - 2.5f) / 6.0f, 0.0f, 1.0f) * glm::clamp((in.load - 0.5f) * 2.0f, 0.0f, 1.0f);
    const float per_stab = in.engine == Modern ? 1.5f : in.engine == Old ? 7.0f : 12.0f;
    if (stab > 0.0f) e.pend = std::min(e.pend + per_stab * stab * (rise * dt), per_stab);
    // -- a change of gear under load
    if (in.gear != e.gear_was) {
        if (in.gear > e.gear_was && in.gear > 1 && in.load > 0.5f) e.pend = std::min(e.pend + 0.6f * per_stab, 1.5f * per_stab);
        if ((in.boost || (in.engine == Old && in.rpm > 0.7f)) && in.gear > e.gear_was && in.gear > 1) o.pop = true;
        e.gear_was = in.gear;
    }
    // -- the lift at high revs: an old engine, or any on the boost, pops
    if (in.load > 0.7f) { e.high_t = 0.0f; e.armed = true; } else e.high_t += dt;
    if (e.armed && in.load < 0.2f) {
        if (e.high_t < 0.5f && in.rpm > 0.6f && (in.boost || in.engine == Old)) o.pop = true;
        e.armed = false;
    }
    e.load_was = in.load;
    // -- what comes out all the time: a diesel under load, a cold engine's steam
    float rate = 0.0f;
    if (in.engine == Diesel) rate += 14.0f * in.load * in.load * (0.3f + 0.7f * in.rpm);
    float steam = 0.0f;
    if (in.cold) steam = 18.0f * (1.0f - glm::clamp(e.run_t / 30.0f, 0.0f, 1.0f)) * (0.5f + 0.5f * in.load);
    rate += steam;
    // (the stab's puff comes out over ~0.25 s)
    const float out = std::min(e.pend, (4.0f * e.pend + 2.0f) * dt);
    e.pend -= out;
    e.acc += out + rate * dt;
    const float n = std::floor(e.acc);
    e.acc -= n;
    o.puffs = uint32_t(n);
    const bool mostly_steam = steam > 0.5f * std::max(rate, 1e-3f) && e.pend < 0.5f;
    if (in.engine == Diesel && !mostly_steam) { o.color = glm::vec3(0.07f, 0.065f, 0.06f); o.opacity = 0.16f + 0.22f * in.load; }
    else if (in.engine == Old && !mostly_steam) { o.color = glm::vec3(0.42f, 0.44f, 0.50f); o.opacity = 0.10f + 0.10f * in.load; }
    else { o.color = glm::vec3(0.86f, 0.87f, 0.90f); o.opacity = mostly_steam ? 0.26f : 0.05f; }      // (a cold morning's steam is seen: a white plume at the pipe that is gone a car's length on)
    // (thin enough to be gone at once at speed: its life and its density fall with the wake)
    o.opacity *= 0.35f + 0.65f * keep;
    o.size = in.engine == Diesel ? 0.14f : (mostly_steam ? 0.17f : 0.10f);
    o.life = (in.engine == Diesel ? 1.6f : 1.1f) * (0.45f + 0.55f * keep);
    return o;
}

// ---- vortons -------------------------------------------------------------------------------------
struct Vorton {
    glm::vec3 p{0.0f}, axis{0.0f, 1.0f, 0.0f};     // place, the axis it turns about (unit)
    glm::vec3 v{0.0f};                              // its own drift (m/s)
    float gamma = 0.0f;                             // strength: the speed (m/s) at the core's edge
    float core = 0.3f;                              // core radius (m), grows as it ages
    float age = 0.0f, life = 3.0f;
};

// The air's velocity at x from one vorton: a solid turn inside the core, falling off outside, fading
// with age and to nothing beyond four cores. (gpu_particles.comp vorton_vel: keep in step.)
inline glm::vec3 vorton_velocity(const Vorton& q, glm::vec3 x) {
    const glm::vec3 r = x - q.p;
    const float c2 = q.core * q.core;
    const float r2 = glm::dot(r, r);
    if (r2 > 16.0f * c2) return glm::vec3(0.0f);
    const float fade = (1.0f - q.age / std::max(q.life, 1e-3f));
    const float fall = 1.0f - r2 / (16.0f * c2);
    // |v| = gamma * (d / core) / (1 + (d / core)^2) * 2  ->  gamma at d = core, where it is largest
    return glm::cross(q.axis, r) * (2.0f * q.gamma * q.core / (c2 + r2) * std::max(fade, 0.0f) * fall * fall);
}

inline void vortons_step(std::vector<Vorton>& vs, glm::vec3 wind, float dt) {
    for (Vorton& q : vs) {
        q.age += dt;
        q.v = wind + (q.v - wind) * std::exp(-1.2f * dt);
        q.v.y += 0.25f * dt * std::max(0.0f, 1.0f - q.age / 2.0f);          // (hot air: it lifts for its first seconds)
        q.p += q.v * dt;
        q.core += 0.22f * dt;                                               // (it spreads and slows: gamma x core is kept)
        q.gamma *= std::exp(-0.35f * dt);
    }
    vs.erase(std::remove_if(vs.begin(), vs.end(), [](const Vorton& q) { return q.age >= q.life; }), vs.end());
}

// Add one, the weakest going when the list is full.
inline void vorton_add(std::vector<Vorton>& vs, const Vorton& q, size_t max_n) {
    if (vs.size() >= max_n && !vs.empty()) {
        size_t w = 0;
        for (size_t i = 1; i < vs.size(); ++i)
            if (std::abs(vs[i].gamma) * (1.0f - vs[i].age / vs[i].life) < std::abs(vs[w].gamma) * (1.0f - vs[w].age / vs[w].life)) w = i;
        vs[w] = q;
        return;
    }
    vs.push_back(q);
}

}  // namespace vibe::car_smoke
