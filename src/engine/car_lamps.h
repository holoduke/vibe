#pragma once
// A CAR'S LAMPS AS SECTIONS (2026-12-03, the owner: "right now the light is just a bulb. but should it
// not be more like led light. really the shape of the actual light of the car? same with rear lights").
// Plain numbers, no engine (tests/test_car_lamps.cpp, tag [lamps]). The models' lamp units are built
// by the Blender scripts as assemblies; what EMITS is split by material name into sections, and each
// section is lit by itself from what the car does:
//
//   <p>_light        Low    the low beam's emitter (a projector's lens, matrix cells, a sealed beam's hot centre)
//   <p>_light_lens   Lens   the lit lens / reflector round it (a sealed beam's fluted face): dimmer, with the beam
//   <p>_light_drl    Drl    daytime running lights: full by day while the car runs, dimmed to a position light with the beam
//   <p>_light_red    Tail   tail lights: dim red with the lights
//   <p>_light_brake  Brake  brake lights: bright red with the pedal (a model without them: its tail lights brighten)
//   <p>_light_amber  IndL / IndR   indicators (split by side when the model is read): blink
//   <p>_light_rev    Rev    reverse lamps: white while it backs
//
// The glare drawn over a lamp (the FX pass) follows the same sections: one small sprite per lit
// cluster of emitting triangles, in that cluster's own outline (a light bar glows as a bar), tight
// against it close by - the emitting faces themselves are what one sees - and a point of at least
// three pixels from afar, brightest on the lamp's own axis.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace vibe::car_lamps {

enum Section : uint8_t { None = 0, Low = 1, Tail = 2, Drl = 3, Brake = 4, IndL = 5, IndR = 6, Rev = 7, Lens = 8, kSections = 9 };

// Which section a mesh group is, by its material's name ("@r" after it: the right-hand half of a group
// split by side). 0: not a lamp.
inline Section section_of(const std::string& name) {
    const size_t at = name.find('@');
    const std::string n = name.substr(0, at);
    const bool right = at != std::string::npos && name.compare(at, std::string::npos, "@r") == 0;
    auto ends = [&](const char* s) { const size_t l = std::char_traits<char>::length(s); return n.size() >= l && n.compare(n.size() - l, l, s) == 0; };
    if (ends("_light_red")) return Tail;
    if (ends("_light_brake")) return Brake;
    if (ends("_light_drl")) return Drl;
    if (ends("_light_rev")) return Rev;
    if (ends("_light_lens")) return Lens;
    if (ends("_light_amber")) return right ? IndR : IndL;
    if (ends("_light")) return Low;
    return None;
}

// What the car does, as far as its lamps care.
struct State {
    bool  lights = false;      // the low beam is on (L, or the dusk)
    bool  running = false;     // somebody drives it (daytime running lights)
    bool  braking = false;
    bool  reversing = false;
    uint8_t blink = 0;         // 1 left, 2 right, 3 both (hazard lights)
    bool  blink_on = false;    // the flasher's phase now (flasher_on)
    bool  has_brake = true;    // the model has brake sections of its own
};

// The flasher: 1.5 Hz, on for the first half of each period; `phase` 0..1 sets a car apart from the next.
inline bool flasher_on(double t, float phase = 0.0f) {
    const double u = t * 1.5 + double(phase);
    return u - std::floor(u) < 0.5;
}

// THE BRAKE LAMP OF A CAR WHOSE PEDALS ARE NOT KNOWN (2026-12-04, the owner: "sometimes when npc cars is driving
// slow you see brake lights flashing"). An NPC car is a place and a speed, ten times a second; its lamp was lit
// on every frame whose speed was 0.8 m/s2 under the last frame's - a speed that is held by small corrections
// (a queue creeping, a car following another, a bend's limit) winked the lamp at every one of them. A driver's
// lamp is lit by his foot: while he really brakes, and while he holds the car at a stand. So:
//   * the acceleration along the way it goes is smoothed (kTau: a third of a second - longer than the gap
//     between two corrections, shorter than anybody notices a lamp come on late);
//   * ON from a deceleration of kOn (0.6 m/s2: more than lifting off gives), OFF under kOff (0.25) - between
//     the two it stays as it is;
//   * once on it burns kMinOn (0.5 s) at least;
//   * at a stand with the engine running (`holds`) it is on after kStand (0.4 s), and stays on until the car
//     moves off; a car that only creeps (under kCreep, 0.3 m/s) does not light it by slowing.
struct BrakeLamp {
    float a = 0.0f;          // the smoothed acceleration along its way, m/s2 (negative: slowing)
    float on_t = 0.0f;       // seconds the lamp has been on
    float stand_t = 0.0f;    // seconds at a stand
    bool  on = false;
};
constexpr float kBrakeTau = 0.33f, kBrakeOn = 0.6f, kBrakeOff = 0.25f, kBrakeMinOn = 0.5f, kBrakeStand = 0.4f, kBrakeCreep = 0.3f;
// One frame. `accel`: the change of its speed along the way it goes (m/s2; slowing is negative, whichever way
// it drives), `speed`: how fast it goes (absolute), `holds`: somebody is at the wheel with the engine running
// (a parked car's lamp is off). Returns whether the lamp is lit.
inline bool brake_lamp_step(BrakeLamp& b, float accel, float speed, bool holds, float dt) {
    if (dt <= 0.0f) return b.on;
    b.a += (std::clamp(accel, -12.0f, 12.0f) - b.a) * std::min(1.0f, dt / kBrakeTau);
    b.stand_t = (holds && speed < 0.15f) ? b.stand_t + dt : 0.0f;
    const bool stand = b.stand_t >= kBrakeStand;
    const bool want = stand || (b.a < -kBrakeOn && speed > kBrakeCreep);
    const bool keep = stand || b.a < -kBrakeOff;
    if (b.on) {
        b.on_t += dt;
        if (!keep && b.on_t >= kBrakeMinOn) { b.on = false; b.on_t = 0.0f; }
    } else if (want) { b.on = true; b.on_t = 0.0f; }
    return b.on;
}

struct Level { float r = 0.0f, g = 0.0f, b = 0.0f; };       // emissive, in the picture's units (2.2 = a brake light)

// How bright a section is now. The numbers: a low beam's emitter is the hottest thing on the car
// (4), its lens a tenth of that (more, and a sealed beam was one white disc: its hot centre and its flutes gone); a brake light 2.2 as before (2026-12-01: more blew into a halo),
// a tail light a fifth of a brake light; running lights 2 by day and under 1 beside the beam.
inline Level level(Section s, const State& c) {
    auto white = [](float k) { return Level{ k, k * 0.97f, k * 0.86f }; };
    auto cool = [](float k) { return Level{ k * 0.94f, k * 0.97f, k }; };              // (LED white: a little blue)
    auto red = [](float k) { return Level{ k, k * 0.04f, k * 0.03f }; };
    auto amber = [](float k) { return Level{ k, k * 0.42f, k * 0.03f }; };
    switch (s) {
    case Low:   return c.lights ? white(4.0f) : Level{};
    case Lens:  return c.lights ? white(0.35f) : Level{};
    case Drl:   return c.lights ? cool(0.8f) : c.running ? cool(2.0f) : Level{};
    case Tail:  return (!c.has_brake && c.braking) ? red(2.2f) : c.lights ? red(0.45f) : Level{};
    case Brake: return c.braking ? red(2.2f) : Level{};
    case IndL:  return (c.blink & 1) && c.blink_on ? amber(2.4f) : Level{};
    case IndR:  return (c.blink & 2) && c.blink_on ? amber(2.4f) : Level{};
    case Rev:   return c.reversing ? white(1.8f) : Level{};
    default:    return Level{};
    }
}

// THE GLARE over one lit cluster. `hw`, `hh`: half the cluster's own width and height (metres), `d`
// the eye's distance, `facing` the cosine between the lamp's axis and the way to the eye, `px` the
// angle of one render pixel, `beam`: a head lamp (a narrow lobe: it dazzles on its axis only).
// Out: the sprite's half sizes and its strength 0..1 (times the section's level).
//  - close by the sprite hugs the cluster: its outline plus a rim that grows with distance
//    (3 cm at arm's length, 12 cm at 30 m) - no ball of light round a lamp one stands beside;
//  - it is never smaller than three pixels across (a stable point under the upscaler's jitter);
//  - from the side it fades; a head lamp is at full strength only within some 25 degrees of its axis;
//  - within 6 m it is dimmed (the emitting faces are in view themselves), and beyond `far_m` the
//    point keeps its size and dims with 1 / d^2, as every lamp far off (fx.cpp point_glow).
struct Glare { float half_w = 0.0f, half_h = 0.0f, strength = 0.0f; };
inline Glare glare(float hw, float hh, float d, float facing, float px, bool beam, float far_m) {
    Glare g;
    if (facing < 0.05f || d < 0.05f) return g;
    const float rim = std::clamp(0.025f + 0.0032f * d, 0.03f, 0.14f) * (beam ? 1.6f : 1.0f);
    const float min_r = d * px * 1.5f;
    g.half_w = std::max(hw + rim, min_r);
    g.half_h = std::max(hh + rim, min_r);
    const float t = std::clamp((facing - 0.05f) / 0.45f, 0.0f, 1.0f);
    float k = t * t * (3.0f - 2.0f * t);
    if (beam) { const float f2 = facing * facing; k *= 0.22f + 0.78f * f2 * f2 * f2; }
    const float near_k = 0.35f + 0.65f * std::clamp((d - 2.0f) / 4.0f, 0.0f, 1.0f);
    const float fall = d <= far_m ? 1.0f : (far_m / d) * (far_m / d);
    g.strength = k * near_k * fall;
    if (g.strength < 0.004f) g = Glare{};
    return g;
}

// WHEN A CAR INDICATES, from how it is steered (the driving code knows no "turn" as such - neither
// the player's nor the traffic's): a wheel held over well to one side at town speed sets that side's
// indicator; it stays on while the turn lasts and a moment after. Hazard lights (after a crash) win.
struct Indicate { float held = 0.0f, hang = 0.0f; uint8_t side = 0; };
inline uint8_t indicate_step(Indicate& s, float steer, float speed, float dt, float hazard_t) {
    // (steer: + to the right, of the full lock; speed m/s)
    const bool turning = std::abs(steer) > 0.30f && std::abs(speed) > 1.0f && std::abs(speed) < 17.0f;
    const uint8_t side = steer > 0.0f ? 2 : 1;
    if (turning && (s.side == 0 || s.side == side)) {
        s.held += dt;
        if (s.held > 0.35f) { s.side = side; s.hang = 1.2f; }
    } else {
        s.held = 0.0f;
        s.hang = std::max(0.0f, s.hang - dt);
        if (s.hang <= 0.0f) s.side = 0;
    }
    return hazard_t > 0.0f ? uint8_t(3) : s.side;
}

}  // namespace vibe::car_lamps
