#pragma once
// THE BEACH BAR'S EVENING (2026-12-06, third pass; the owner: "In the evening make music and nice lights at the
// bar. Make sure people gather around. Nice lighting effects. Different kinds of music.").
// The part that is plain logic - no engine types, tests/test_beach.cpp [beach]:
//
//   THE PROGRAMME   which track plays at which hour of the game's clock (slot_at): by day the lounge track,
//                   quiet; from a quarter to seven the DJ's set - sunset, tropical, funk, house - louder; the
//                   last hour slow; off when the bar closes. Everybody's game has the same clock (LAN), so
//                   everybody has the same track; WHERE in the track is the session's clock modulo the loop
//                   (loop_pos) - the same sample on every machine, and the beat with it.
//   THE DECK        the change from one track to the next (Deck): the outgoing one fades under a low-pass that
//                   closes (a DJ's filter), the incoming one fades in; 6 s. Tempi differ, so it is a clean
//                   change, not a beat-matched one.
//   THE BEAT        beats since the loop began, from the track's known tempo (beat_at): what the lights and the
//                   dancers move to.
//   THE LIGHTS      how far the rig is up (show_level: gradually through sunset, off at closing), a palette for
//                   each kind of music, the wash's colour per bar (smooth - no strobing), where each moving head
//                   points, the mirror ball's specks, twinkle, a flame's flicker.
//   THE DANCE       what a dancer's body does on the beat (dance_pose): knees, hips, shoulders, hands, head -
//                   from the beat and the person's number; the engine feeds it to the animator's existing
//                   inputs (npc_world.cpp), no clip.
// The game side: vk_engine/places/beach_music.cpp (the sound), places/beach.cpp (the rig, lights, effects),
// npc/beach_day.h + npc_people.cpp (who comes and what they do). The tracks: tools/music/make_party_music.py ->
// assets/music/*.ogg + beach_party.txt.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace beachparty {

enum Slot : int { Off = -1, Day = 0, Sunset = 1, Tropical = 2, Funk = 3, House = 4, Closing = 5, kSlots = 6 };
inline const char* slot_name(Slot s) {
    static const char* k[] = { "day", "sunset", "tropical", "funk", "house", "closing" };
    return s >= 0 && s < kSlots ? k[s] : "off";
}
inline Slot slot_of(const char* name) {
    for (int i = 0; i < kSlots; ++i) if (std::strcmp(name, slot_name(Slot(i))) == 0) return Slot(i);
    return Off;
}

// ------------------------------------------------------------------ the programme
constexpr float kOpens = 9.5f, kCloses = 23.75f;        // (npc/beach_day.h kBarOpens / kBarCloses: a test holds them together)
constexpr float kSetBegins = 18.75f;                    // the DJ's set: from here the party's levels and lights
struct Span { Slot slot; float from, to; float level; float energy; };      // level: loudness at the speakers; energy: how hard people dance, how fast the lights move
constexpr Span kProgramme[] = {
    { Day,      kOpens,     kSetBegins, 0.42f, 0.0f },
    { Sunset,   kSetBegins, 19.75f,     0.70f, 0.45f },
    { Tropical, 19.75f,     20.75f,     0.92f, 0.85f },
    { Funk,     20.75f,     21.75f,     1.00f, 1.0f },
    { House,    21.75f,     22.9f,      1.00f, 1.0f },
    { Closing,  22.9f,      kCloses,    0.62f, 0.35f },
};
inline const Span* span_at(float hours) {
    for (const Span& s : kProgramme) if (hours >= s.from && hours < s.to) return &s;
    return nullptr;
}
inline Slot slot_at(float hours) { const Span* s = span_at(hours); return s ? s->slot : Off; }
inline const Span* span_of(Slot slot) {
    for (const Span& s : kProgramme) if (s.slot == slot) return &s;
    return nullptr;
}
inline float level_of(Slot slot) { const Span* s = span_of(slot); return s ? s->level : 0.0f; }
inline float energy_of(Slot slot) { const Span* s = span_of(slot); return s ? s->energy : 0.0f; }
// In the rain the stage is not played from (it stands in the open): the lounge track goes on under the roof.
inline Slot slot_in_weather(float hours, float fair) {
    const Slot s = slot_at(hours);
    return s > Day && fair < 0.35f ? Day : s;
}

// ------------------------------------------------------------------ the tracks' index (assets/music/beach_party.txt)
//   track <slot> <file> <bpm> <bars> <lead samples> <loop samples> <rate> <channels> <title ...>
// The file holds a little before the loop (lead) and after it, so that a codec has something on both sides
// of the seam; the loop is exactly `bars` bars of four beats.
struct Track {
    Slot slot = Off;
    std::string file, title;
    float bpm = 120.0f;
    int bars = 0;
    uint64_t lead = 0, loop = 0;
    int rate = 0, channels = 1;
    double seconds() const { return rate > 0 ? double(loop) / double(rate) : 0.0; }
    double beats() const { return double(bars) * 4.0; }
    double true_bpm() const { const double s = seconds(); return s > 0.0 ? beats() * 60.0 / s : double(bpm); }      // (the tempo the samples really have: what the beat is counted by)
};
inline bool parse_track(const char* line, Track& t) {
    char slot[24] = {}, file[96] = {}; int at = 0; float bpm = 0.0f; int bars = 0, rate = 0, ch = 0; unsigned long long lead = 0, loop = 0;
    if (line[0] == '#' || std::sscanf(line, "track %23s %95s %f %d %llu %llu %d %d %n", slot, file, &bpm, &bars, &lead, &loop, &rate, &ch, &at) < 8) return false;
    t.slot = slot_of(slot);
    if (t.slot == Off || bpm < 30.0f || bars <= 0 || loop == 0 || rate <= 0 || ch < 1 || ch > 2) return false;
    t.file = file; t.bpm = bpm; t.bars = bars; t.lead = lead; t.loop = loop; t.rate = rate; t.channels = ch;
    t.title = at > 0 ? line + at : "";
    while (!t.title.empty() && (t.title.back() == '\n' || t.title.back() == '\r' || t.title.back() == ' ')) t.title.pop_back();
    return true;
}
// Where in its loop a track is at `clock_s` of the clock everybody shares (a sample of the loop, 0 .. loop - 1).
inline uint64_t loop_pos(double clock_s, const Track& t) {
    if (t.loop == 0 || t.rate <= 0) return 0;
    const double len = t.seconds();
    double s = std::fmod(clock_s, len);
    if (s < 0.0) s += len;
    return std::min(uint64_t(s * double(t.rate)), t.loop - 1);
}

// ------------------------------------------------------------------ the beat
struct Beat {
    double beats = 0.0;         // beats since the loop began
    float  bpm = 120.0f;
    float  phase = 0.0f;        // 0 on the beat .. 1 just before the next
    int    in_bar = 0;          // 0 .. 3
    float  bar_phase = 0.0f;    // 0 on the bar's first beat .. 1
    long   bar = 0;             // bars since the loop began
    bool   on = false;          // music with a beat plays
};
inline Beat beat_at(double pos_s, double bpm) {
    Beat b; b.bpm = float(bpm); b.on = bpm > 0.0;
    b.beats = pos_s * bpm / 60.0;
    const double fl = std::floor(b.beats);
    b.phase = float(b.beats - fl);
    b.bar = long(std::floor(b.beats / 4.0));
    b.in_bar = int(fl - double(b.bar) * 4.0);
    b.bar_phase = float(b.beats / 4.0 - double(b.bar));
    return b;
}

// ------------------------------------------------------------------ the deck: one track into the next
constexpr float kCrossS = 6.0f;
struct Deck {
    Slot a = Off, b = Off;      // a plays; b comes in while `fading`
    bool fading = false;
    float t = 0.0f;             // 0 .. 1 through the change
    // The slot wanted now; dt seconds on. A change that begins is finished before the next one begins.
    void step(Slot want, float dt) {
        if (!fading && want != a) { b = want; fading = true; t = 0.0f; }
        if (fading) {
            t += dt / kCrossS;
            if (t >= 1.0f) { a = b; b = Off; fading = false; t = 0.0f; }
        }
    }
    float gain_a() const { return a == Off ? 0.0f : fading ? std::cos(t * 1.5707963f) : 1.0f; }
    float gain_b() const { return fading && b != Off ? std::sin(t * 1.5707963f) : 0.0f; }
    // the outgoing track's low-pass: open, closing to 250 Hz over the change (Hz; 0 = none)
    float lowpass_a() const { return fading ? 16000.0f * std::pow(250.0f / 16000.0f, std::min(t * 1.15f, 1.0f)) : 0.0f; }
    // whose beat the lights and the dancers follow
    Slot lead() const { return fading && (t > 0.5f || a == Off) && b != Off ? b : a; }
    // the loudness at the speakers (the two tracks' own levels, through the change)
    float level() const {
        const float la = level_of(a), lb = level_of(b);
        return fading ? la + (lb - la) * (t * t * (3.0f - 2.0f * t)) : la;
    }
};

// ------------------------------------------------------------------ the lights
struct Rgb { float r, g, b; };
inline Rgb mix(Rgb a, Rgb b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }
inline Rgb scale(Rgb a, float k) { return { a.r * k, a.g * k, a.b * k }; }
inline float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
inline float hash01(uint32_t k, uint32_t salt) {
    uint32_t h = (k + 1u) * 2654435761u ^ (salt * 0x9E3779B9u + 0x7F4A7C15u);
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return float(h >> 8) * (1.0f / 16777216.0f);
}
// How far the rig is up, 0 .. 1: it comes up gradually from the set's beginning (sunset) over an hour of the
// clock, is full through the night's set, a little lower in the closing hour, and goes out at closing.
inline float show_level(float hours) {
    if (hours < kSetBegins - 0.25f || hours >= kCloses) return 0.0f;
    const float up = smooth01((hours - (kSetBegins - 0.25f)) / 1.25f);
    const float last = 1.0f - 0.3f * smooth01((hours - 22.9f) / 0.3f);
    const float out = 1.0f - smooth01((hours - (kCloses - 0.06f)) / 0.06f);
    return up * last * out;
}
// The warm lamps that are no part of the show - string lights, lanterns, torches, fire bowls: on from dusk
// (the engine's night) while the bar is open; after closing only the safety lamps burn.
inline bool bar_open(float hours) { return hours >= kOpens && hours < kCloses; }
inline float fires_level(float hours) {      // the torches and fire bowls: lit at sunset, put out at closing
    if (hours < 18.5f || hours >= kCloses + 0.1f) return 0.0f;
    return smooth01((hours - 18.5f) / 0.25f) * (1.0f - smooth01((hours - kCloses) / 0.1f));
}
// A palette for each kind of music: warm amber / magenta / teal families, four colours each.
inline Rgb palette(Slot s, int i) {
    static const Rgb k[kSlots][4] = {
        { { 1.00f, 0.62f, 0.26f }, { 1.00f, 0.55f, 0.22f }, { 1.00f, 0.66f, 0.30f }, { 1.00f, 0.58f, 0.24f } },      // day: the bar's own warm white
        { { 1.00f, 0.50f, 0.12f }, { 1.00f, 0.28f, 0.22f }, { 0.95f, 0.22f, 0.55f }, { 1.00f, 0.66f, 0.20f } },      // sunset: amber, coral, rose
        { { 0.08f, 0.90f, 0.72f }, { 1.00f, 0.62f, 0.08f }, { 1.00f, 0.18f, 0.55f }, { 0.35f, 0.95f, 0.25f } },      // tropical: teal, mango, pink, lime
        { { 1.00f, 0.12f, 0.62f }, { 1.00f, 0.52f, 0.06f }, { 0.55f, 0.22f, 1.00f }, { 1.00f, 0.80f, 0.20f } },      // funk: magenta, amber, violet, gold
        { { 0.10f, 0.28f, 1.00f }, { 0.05f, 0.85f, 0.85f }, { 0.60f, 0.15f, 1.00f }, { 1.00f, 0.10f, 0.50f } },      // house: deep blue, teal, violet, magenta
        { { 1.00f, 0.56f, 0.18f }, { 1.00f, 0.36f, 0.30f }, { 0.90f, 0.40f, 0.62f }, { 1.00f, 0.62f, 0.26f } },      // closing: amber and rose
    };
    return k[s >= 0 && s < kSlots ? s : 0][unsigned(i) & 3u];
}
// The colour lamp `k` has at this beat: it holds one of the palette's for `bars` bars and goes over to the
// next through the first quarter of a bar - smooth, never a flash.
inline Rgb lamp_colour(Slot s, const Beat& b, int k, int bars = 1) {
    const long step = b.bar / std::max(bars, 1);
    const float in_step = (float(b.bar % std::max(bars, 1)) + b.bar_phase) / float(std::max(bars, 1));
    const Rgb now = palette(s, int(step) + k), was = palette(s, int(step) - 1 + k);
    return mix(was, now, smooth01(in_step * 4.0f * float(std::max(bars, 1))));
}
// A soft swell on the beat: 1 on it, falling to `floor` before the next (no step: the rise takes a sixth of the beat).
inline float pulse(float phase, float floor = 0.7f) {
    const float rise = smooth01(phase / 0.16f), fall = std::exp(-3.2f * std::max(phase - 0.16f, 0.0f));
    return floor + (1.0f - floor) * rise * fall;
}
// Where moving head `k` (of n) points: pan (radians about the vertical, 0 = the rig's forward) and tilt
// (radians from straight down). Slow figures tied to the bars; the heads move as mirrored pairs; with more
// energy wider and quicker. Continuous in the beat - a head never jumps.
struct Aim { float pan, tilt; };
inline Aim head_aim(int k, int n, double beats, float energy) {
    const float e = std::clamp(energy, 0.0f, 1.0f);
    const double w = 6.2831853 / (energy > 0.7f ? 16.0 : 32.0);                  // a figure in four bars, or in eight
    const float side = (k & 1) ? -1.0f : 1.0f, row = float(k / 2) - 0.5f * float(std::max(n / 2 - 1, 0));
    const float ph = 0.9f * row;
    Aim a;
    a.pan = side * (0.35f + (0.45f + 0.35f * e) * float(std::sin(beats * w + ph))) + 0.25f * row;
    a.tilt = 0.75f + (0.22f + 0.16f * e) * float(std::sin(beats * w * 2.0 + 1.3 + ph * 0.7f));
    return a;
}
// The mirror ball: speck i of n is a ray from the ball - a fixed direction on the ball (rows of facets
// below its equator) turned about the vertical by `turn` (radians). Unit vector, y up (negative: downward).
struct Dir { float x, y, z; };
inline Dir ball_speck(int i, int n, float turn) {
    const float u = (float(i) + 0.5f) / float(std::max(n, 1));
    const float el = -(0.30f + 0.95f * hash01(uint32_t(i), 7u));                 // 17 .. 72 degrees below level
    const float az = 6.2831853f * (u * 5.0f + 0.37f * hash01(uint32_t(i), 9u)) + turn;
    const float c = std::cos(el);
    return { c * std::cos(az), std::sin(el), c * std::sin(az) };
}
constexpr float kBallTurn = 0.42f;        // radians a second
// String lights that twinkle: group g's brightness at time t (s), 0.45 .. 1, each group at its own slow pace.
inline float twinkle(int g, double t) {
    const double a = std::sin(t * (1.1 + 0.37 * g) + 1.7 * g), b = std::sin(t * (2.3 + 0.21 * g) + 0.6 * g);
    return float(0.72 + 0.20 * a + 0.08 * b);
}
// A flame: its brightness at time t (s), about 0.7 .. 1.2, restless but never dark (three sines whose periods share nothing).
inline float flicker(uint32_t seed, double t) {
    const double p = 6.2831853 * double(hash01(seed, 3u));
    return float(0.95 + 0.13 * std::sin(t * 9.7 + p) + 0.09 * std::sin(t * 23.3 + 2.0 * p) + 0.05 * std::sin(t * 41.0 + 3.0 * p));
}

// ------------------------------------------------------------------ the dance
// What a dancer does at a beat. Model space of the animator: x to the dancer's right, y up, forward is -z.
struct Dance {
    float dip = 0.0f;                 // knees: 0 standing .. about 0.3 (the animator's crouch)
    float sway = 0.0f;                // the body's shift to its right (m)
    float turn = 0.0f;                // the whole body's turn (radians, + to the right)
    float twist = 0.0f;               // the shoulders against the hips (radians)
    float hand[2][3] = {};            // where the hands are: left, right (x, y, z)
    float curl = 0.5f;                // how far the fingers are closed
    float nod = 0.0f;                 // the head: + down (m at 2 m ahead: the look point's drop)
    int   move = 0;                   // which way of dancing this is now (0 groove, 1 an arm up, 2 both hands up, 3 clap, 4 slow sway)
};
// beats: THE BEAT's; who: the person's number; energy 0 .. 1 (the programme's). Periodic in the beat; two
// people differ in move, size and by half a beat of lag in the body; a person keeps a move for eight bars.
inline Dance dance_phrase(double b, long phrase, uint32_t who, float e, float size) {
    Dance d;
    const float pick = hash01(who * 31u + uint32_t(phrase & 1023), 13u);
    // (2026-12-09, the owner: "many NPCs are waving with their arms or pointing in the air. Don't let them do that": a third
    //  of the phrases were an arm up pumping or both hands up waving - over the heads of a dance floor that is most of what
    //  one sees. A dancer's hands stay under the shoulders now: groove, clap, sway. The moves 1 and 2 are the DJ's alone.)
    d.move = e < 0.5f ? 4 : pick < 0.55f ? 0 : pick < 0.82f ? 3 : 4;
    const float ph = float(b - std::floor(b));                                 // 0 on the beat
    const float two = float(std::sin(b * 3.14159265));                         // a figure over two beats: + right on beat 0.5, - on 1.5
    const float four = float(std::sin(b * 1.5707963));
    const float down = 0.5f + 0.5f * float(std::cos(double(ph) * 6.2831853));   // 1 on the beat (the knees are lowest there), 0 between
    const bool slow = d.move == 4;
    // knees, hips, shoulders
    d.dip = (slow ? 0.05f + 0.05f * down : 0.07f + 0.17f * down) * e * size;
    d.sway = (slow ? 0.055f * four : 0.045f * two) * size * (0.6f + 0.4f * e);
    d.turn = (slow ? 0.10f * four : 0.14f * two) * size * e;
    d.twist = (slow ? 0.12f * four : -0.26f * two) * size * e;
    d.nod = (slow ? 0.10f : 0.28f) * down * e;
    // hands: at rest elbows bent, the fists before the belly, going up and down against each other on the beat
    const float pump = 0.5f + 0.5f * float(std::cos(double(ph) * 6.2831853));
    const float lx = -0.22f, rx = 0.22f, y0 = 1.02f, z0 = -0.26f;
    d.hand[0][0] = lx - 0.03f * two; d.hand[0][1] = y0 + 0.07f * (0.5f + 0.5f * two) * (0.6f + 0.4f * pump) * size; d.hand[0][2] = z0 - 0.04f * two;
    d.hand[1][0] = rx - 0.03f * two; d.hand[1][1] = y0 + 0.07f * (0.5f - 0.5f * two) * (0.6f + 0.4f * pump) * size; d.hand[1][2] = z0 + 0.04f * two;
    d.curl = 0.7f;
    if (d.move == 1) {                // an arm up, pumping; which arm changes with the phrase
        const int s = int((who + uint32_t(phrase)) & 1u);
        d.hand[s][0] = (s ? 0.26f : -0.26f); d.hand[s][1] = 1.74f + 0.14f * pump * size; d.hand[s][2] = -0.14f;
        d.curl = 0.85f;
    } else if (d.move == 2) {         // both hands up, waving from side to side over two beats
        for (int s = 0; s < 2; ++s) { d.hand[s][0] = (s ? 0.27f : -0.27f) + 0.12f * two; d.hand[s][1] = 1.70f + 0.06f * pump; d.hand[s][2] = -0.10f; }
        d.curl = 0.15f;
    } else if (d.move == 3) {         // a clap on two and four: the hands meet before the chest, and part
        const double bb = b - 2.0 * std::floor(b / 2.0);                       // 0 .. 2: the clap at 1
        const float open = std::clamp(float(std::fabs(bb - 1.0)) / 0.45f, 0.0f, 1.0f);
        const float gap = 0.035f + 0.21f * smooth01(open);
        d.hand[0][0] = -gap; d.hand[1][0] = gap;
        d.hand[0][1] = d.hand[1][1] = 1.30f; d.hand[0][2] = d.hand[1][2] = -0.30f;
        d.curl = 0.1f;
    } else if (d.move == 4) {         // the slow sway: the hands low and loose, going with the hips
        d.hand[0][0] = -0.25f + 0.05f * four; d.hand[0][1] = 0.94f + 0.03f * four; d.hand[0][2] = -0.16f;
        d.hand[1][0] = 0.25f + 0.05f * four;  d.hand[1][1] = 0.94f - 0.03f * four; d.hand[1][2] = -0.16f;
        d.curl = 0.45f;
    }
    return d;
}
inline Dance dance_pose(double beats, uint32_t who, float energy) {
    const float e = std::clamp(energy, 0.15f, 1.0f);
    const float size = 0.75f + 0.5f * hash01(who, 11u);
    const double lag = 0.08 * double(hash01(who, 12u));                       // (nobody is exactly on it)
    const double b = beats - lag;
    const long phrase = long(std::floor(b / 32.0));
    Dance d = dance_phrase(b, phrase, who, e, size);
    const float in = smooth01(float(b - double(phrase) * 32.0) / 2.0f);        // (into a new way of dancing over two beats)
    if (in < 1.0f) {
        const Dance o = dance_phrase(b, phrase - 1, who, e, size);
        auto mx = [in](float& x, float was) { x = was + (x - was) * in; };
        mx(d.dip, o.dip); mx(d.sway, o.sway); mx(d.turn, o.turn); mx(d.twist, o.twist); mx(d.curl, o.curl); mx(d.nod, o.nod);
        for (int s = 0; s < 2; ++s) for (int c = 0; c < 3; ++c) mx(d.hand[s][c], o.hand[s][c]);
    }
    return d;
}
// The DJ at the decks: the left hand on a deck, the right on the mixer, a nod on the beat; one bar in eight a
// hand goes up to the crowd, one bar in eight a hand to the headphone at the ear.
inline Dance dj_pose(double beats, float energy) {
    Dance d;
    const float e = std::clamp(energy, 0.3f, 1.0f);
    const float ph = float(beats - std::floor(beats));
    const float down = 0.5f + 0.5f * float(std::cos(double(ph) * 6.2831853));
    const long bar = long(std::floor(beats / 4.0));
    d.dip = 0.10f * down * e; d.nod = 0.30f * down * e; d.twist = 0.06f * float(std::sin(beats * 1.5707963));
    d.hand[0][0] = -0.40f; d.hand[0][1] = 1.01f; d.hand[0][2] = -0.50f;
    d.hand[1][0] = 0.10f + 0.04f * float(std::sin(beats * 0.7854)); d.hand[1][1] = 1.03f; d.hand[1][2] = -0.50f;
    d.curl = 0.25f;
    const int what = int(bar & 7);
    const float bp = float(beats / 4.0 - std::floor(beats / 4.0));
    const float in = smooth01(bp / 0.15f) * (1.0f - smooth01((bp - 0.85f) / 0.15f));       // (up and back within its bar)
    if (what == 3) { d.hand[1][0] += (0.30f - d.hand[1][0]) * in; d.hand[1][1] += (1.78f + 0.10f * down - 1.03f) * in; d.hand[1][2] += (-0.15f + 0.50f) * in; d.move = 1; }
    if (what == 6) { d.hand[0][0] += (-0.13f + 0.40f) * in; d.hand[0][1] += (1.60f - 1.01f) * in; d.hand[0][2] += (-0.06f + 0.50f) * in; d.move = 2; }
    return d;
}

}  // namespace beachparty
