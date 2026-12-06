// THE DIRT TRACK'S RACE (2026-12-06), the first mini game (game/minigame.h): its RULES and its AI DRIVERS, with no
// engine type in them - the track is engine/race_track.h, a car is a place, a heading and a speed.
//
//   LAPS     counted by ORDERED GATES along the course line (`Course`: n gates a lap, the last one is the start /
//            finish line). A gate counts when the car goes through it forwards, on or near the track, as the next
//            one in order. A gate that was passed by (a short cut across the infield, a jump of the nearest point)
//            is MISSED: the lap does not count until the car has gone back and through it. Driving against the lap
//            for a while is WRONG WAY.
//   PLACES   by laps and gates done, then by metres toward the next gate; who has finished is ahead of who has
//            not, in the order they finished.
//   DRIVERS  `drive`: a point ahead on the course line (the way round the half-width ramps, the driver's own line,
//            a step aside for a car ahead), as fast as the bends ahead allow at this driver's pace, braking for
//            them; held up -> backs off and tries again; off the track, on its roof or stuck for too long -> asks
//            to be PUT BACK (`Driver::wants_reset`: the engine sets the car on the line where it last was on the
//            track, standing - the time lost is the penalty). `rubber`: a little pace given or taken by how far
//            the player is behind or ahead.
//
// tests/test_minigame.cpp, tags [minigame] and [minigame][race].
#pragma once

#include "engine/race_track.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe::game::race {

constexpr int   kCars = 4;
constexpr float kGateReach = 13.0f;        // a gate counts within this of the centre line (the firm dirt is 5 m either side, its shelf 7.4)
constexpr float kJump = 45.0f;             // the nearest point moved further than this along the lap in one step: a jump, not driving

inline float wrap(float s, float len) { s = std::fmod(s, len); return s < 0.0f ? s + len : s; }
inline float wrap_signed(float ds, float len) { ds = std::fmod(ds, len); if (ds > 0.5f * len) ds -= len; if (ds < -0.5f * len) ds += len; return ds; }

// The lap as the rules see it: its length, where the line is, how many gates.
struct Course {
    float length = 1000.0f, start_s = 0.0f;
    int   gates = 8;
    float gate_at(int k) const { return length * float(k + 1) / float(gates); }      // metres past the line; gate gates-1 IS the line
    float rel(float s) const { return wrap(s - start_s, length); }
};
inline Course course_of(const race_track::Track& t, int gates = 0) {
    Course c;
    c.length = t.length; c.start_s = race_track::start_s(t);
    c.gates = gates > 0 ? gates : std::clamp(int(std::lround(t.length / 110.0f)), 4, 32);
    return c;
}

// One car's race.
struct Progress {
    bool  has_rel = false;
    float rel = 0.0f;                  // metres past the line where it is now
    bool  started = false;             // it has crossed the line for the first time (the grid is behind the line)
    int   lap = 0;                     // laps done
    int   next_gate = 0;               // the gate it has to go through next
    bool  missed = false;              // it is past that gate without having gone through it
    bool  wrong_way = false;
    float back_m = 0.0f;               // metres driven against the lap since it last went forwards
    float total_t = 0.0f, lap_t = 0.0f, best_lap = 0.0f, last_lap = 0.0f;
    bool  finished = false;
    float finish_t = 0.0f;
    int   resets = 0;                  // times put back on the track
    std::vector<float> lap_times;

    // How far it is in the race, for the places: metres from the first crossing of the line; a missed gate holds it.
    float score(const Course& c) const {
        if (!started) return has_rel ? -(c.length - rel) : -c.length;
        const float g0 = next_gate > 0 ? c.gate_at(next_gate - 1) : 0.0f, g1 = c.gate_at(next_gate);
        return float(lap) * c.length + std::clamp(has_rel ? rel : g0, g0, g1);
    }
};

// One step for one car: `s` metres along the track's line where it is nearest (race_track::nearest), `d` its
// distance from the line, `on_line`: nearest() found it at all. Returns true in the step it crossed the line and a
// lap counted.
inline bool advance(Progress& p, const Course& c, float s, float d, bool on_line, float dt, int laps) {
    if (p.finished) return false;
    p.total_t += dt; p.lap_t += dt;
    if (!on_line) { p.has_rel = false; return false; }
    const float rel = c.rel(s);
    if (!p.has_rel) { p.has_rel = true; p.rel = rel; return false; }
    const float ds = wrap_signed(rel - p.rel, c.length);
    const float before = p.rel;
    p.rel = rel;
    // wrong way: metres against the lap add up, a few metres forwards clear them
    if (ds < 0.0f) p.back_m -= ds; else if (ds > 0.0f) p.back_m = std::max(0.0f, p.back_m - 4.0f * ds);
    p.wrong_way = p.back_m > 18.0f;
    const bool drove = ds > 0.0f && ds < kJump && std::abs(d) < kGateReach;
    bool lap_done = false;
    if (!p.started) {
        // (the first crossing of the line: from the grid behind it)
        if (drove && before > 0.5f * c.length && rel < 0.5f * c.length) { p.started = true; p.lap = 0; p.next_gate = 0; p.missed = false; }
        return false;
    }
    const float g = c.gate_at(p.next_gate);
    const bool is_line = p.next_gate == c.gates - 1;
    const bool through = is_line ? (before > 0.5f * c.length && rel < 0.5f * c.length) : (before < g && rel >= g);
    if (drove && through) {
        p.missed = false;
        if (is_line) {
            p.next_gate = 0; ++p.lap; lap_done = true;
            p.last_lap = p.lap_t; p.lap_times.push_back(p.lap_t);
            if (p.best_lap <= 0.0f || p.lap_t < p.best_lap) p.best_lap = p.lap_t;
            p.lap_t = 0.0f;
            if (p.lap >= laps) { p.finished = true; p.finish_t = p.total_t; }
        } else ++p.next_gate;
    } else if (is_line) {
        // over the line by a jump or off the track: missed - until it is back before the line
        if (through) p.missed = true; else if (p.missed && rel > 0.5f * c.length) p.missed = false;
    } else {
        // well past the next gate without having gone through it (a short cut): missed - until it is back before it
        if (rel - g > 25.0f) p.missed = true; else if (rel < g) p.missed = false;
    }
    return lap_done;
}

// The places: out[0] is the car in front. Finished cars first, in the order they finished.
inline std::array<int, kCars> places(const std::array<Progress, kCars>& p, const Course& c, int n = kCars) {
    std::array<int, kCars> o{};
    for (int i = 0; i < kCars; ++i) o[size_t(i)] = i;
    std::stable_sort(o.begin(), o.begin() + n, [&](int a, int b) {
        const Progress& A = p[size_t(a)]; const Progress& B = p[size_t(b)];
        if (A.finished != B.finished) return A.finished;
        if (A.finished) return A.finish_t < B.finish_t;
        return A.score(c) > B.score(c);
    });
    return o;
}
inline int place_of(const std::array<int, kCars>& order, int car) { for (int i = 0; i < kCars; ++i) if (order[size_t(i)] == car) return i; return kCars - 1; }
inline const char* place_name(int place) { static const char* k[] = { "1ST", "2ND", "3RD", "4TH" }; return k[std::clamp(place, 0, 3)]; }

// "1:04.37"
inline std::string time_text(float t) {
    if (t <= 0.0f) return "-:--.--";
    const int cs = int(std::lround(double(t) * 100.0));
    char b[32];
    std::snprintf(b, sizeof(b), "%d:%02d.%02d", cs / 6000, (cs / 100) % 60, cs % 100);
    return b;
}

// ---------------------------------------------------------------------------------------------------------------
// THE AI DRIVERS

struct DriverTune {
    const char* name;
    float pace;          // the share of the grip this driver uses in a bend (0.50 careful .. 0.66 quick; the bench's driver: 0.62)
    float brake;         // ... and under braking (0.36 .. 0.46)
    float line;          // where on the track this driver likes to be (m from the course line, + right)
    float nerve;         // 0 .. 1: how close it follows before it lifts, how late it steps aside
    glm::vec3 colour;    // for the HUD's rows
};
// The three who race the player (the fourth row is whoever sits in the fourth car in a game without a player: tests).
inline const DriverTune& driver_tune(int i) {
    static const DriverTune k[kCars] = {
        { "RUDI",   0.600f, 0.43f, -1.1f, 0.8f, { 0.95f, 0.75f, 0.15f } },
        { "MARA",   0.575f, 0.41f,  1.0f, 0.5f, { 0.95f, 0.45f, 0.10f } },
        { "DUTCH",  0.545f, 0.39f, -0.3f, 0.3f, { 0.25f, 0.55f, 0.95f } },
        { "OLLIE",  0.520f, 0.38f,  0.6f, 0.2f, { 0.30f, 0.80f, 0.40f } },
    };
    return k[std::clamp(i, 0, kCars - 1)];
}

// LIGHT RUBBER-BANDING: the pace's factor from how far (metres of race) the driver is ahead of the player (+) or
// behind (-): up to 6 % slower when more than 150 m ahead, up to 5 % quicker when more than 150 m behind.
inline float rubber_band(float ahead_m) {
    const float x = std::clamp(ahead_m / 150.0f, -1.0f, 1.0f);
    return x > 0.0f ? 1.0f - 0.06f * x : 1.0f - 0.05f * x;
}

struct DriverIn {
    glm::vec3 pos{0.0f};               // the car's centre
    glm::vec3 fwd{0.0f, 0.0f, -1.0f}, right{1.0f, 0.0f, 0.0f};
    glm::vec3 vel{0.0f};
    float up_y = 1.0f;                 // the car's up axis' height: under 0.3 it lies on its side or roof
    int   wheels_down = 4;
};
struct Other { float s = 0.0f, d = 0.0f, speed = 0.0f; };      // another car: where on the lap, how fast along it
struct DriverOut { float throttle = 0.0f, steer = 0.0f, brake = 0.0f, hand = 0.0f; };

struct Driver {
    float lane = 0.0f;                 // metres aside of its own line just now (stepping round somebody)
    float stuck_t = 0.0f, off_t = 0.0f, flip_t = 0.0f, back_t = 0.0f, hold_t = 0.0f;
    int   tries = 0;
    float good_s = 0.0f; bool has_good = false;      // where it last was on the track, going
    bool  wants_reset = false;
    // (for logs and tests)
    float target_v = 0.0f, last_s = 0.0f, last_d = 0.0f;
    bool  on_track = true;
    void put_back(float hold) { stuck_t = off_t = flip_t = back_t = 0.0f; tries = 0; wants_reset = false; hold_t = hold; lane = 0.0f; }
};

// The speed a bend of the line allows `s` metres along, for a sideways acceleration.
inline float corner_speed(const race_track::Track& t, float s, float a_lat) {
    const float k = std::abs(t.curv[std::min(t.curv.size() - 1, size_t(wrap(s, t.length) / race_track::kStep))]);
    return std::sqrt(a_lat / std::max(k, 1e-4f));
}

// One step of a driver. `grip_g`: what the tyres hold on this ground in m/s2 (the dirt's grip x the car's gravity);
// `pace_k`: the rubber band's factor (and a test's); `others`: the other cars near.
inline DriverOut drive(Driver& D, const race_track::Track& T, const DriverTune& tune, const DriverIn& in, const std::vector<Other>& others,
                       float grip_g, float pace_k, float dt) {
    DriverOut o;
    const float hw = race_track::half_width(T);
    const float speed = glm::length(glm::vec2(in.vel.x, in.vel.z));
    race_track::Near nr;
    const bool found = race_track::nearest(T, in.pos.x, in.pos.z, 80.0f, nr);
    D.on_track = found && std::abs(nr.d) < hw + 2.5f;
    if (found) { D.last_s = nr.s; D.last_d = nr.d; }
    // WHAT GOES WRONG, and for how long
    D.flip_t = in.up_y < 0.35f ? D.flip_t + dt : 0.0f;
    D.off_t = (!found || std::abs(nr.d) > hw + 9.0f) ? D.off_t + dt : std::max(0.0f, D.off_t - 2.0f * dt);
    if (D.on_track && speed > 4.0f && in.up_y > 0.8f && in.wheels_down >= 3) { D.good_s = nr.s; D.has_good = true; D.tries = 0; }
    if (D.flip_t > 3.0f || D.off_t > 5.0f || !found) D.wants_reset = true;
    if (D.wants_reset) { o.brake = 1.0f; return o; }
    if (D.hold_t > 0.0f) { D.hold_t -= dt; o.brake = 1.0f; o.hand = 1.0f; return o; }       // (just put back: the time lost)
    // THE LINE: the way round the ramps, the driver's own line, a step aside
    float want_lane = 0.0f, cap_v = 1e9f;
    for (const Other& ot : others) {
        const float ahead = wrap_signed(ot.s - nr.s, T.length);
        const float side = ot.d - nr.d;
        if (ahead > 1.0f && ahead < 10.0f + 0.9f * speed) {
            const float closing = speed - ot.speed;
            if (std::abs(side) < 2.5f && closing > -1.0f) {
                // (round it on the side with more room; not yet clear and close: no faster than it)
                const float to = ot.d > 0.0f ? ot.d - 3.0f : ot.d + 3.0f;
                want_lane = std::clamp(to, -(hw - 1.3f), hw - 1.3f) - tune.line;
                const float gap = ahead - 4.6f;
                if (std::abs(side) < 2.0f && gap < 2.0f + (1.2f - 0.7f * tune.nerve) * std::max(closing, 0.0f)) cap_v = std::min(cap_v, std::max(ot.speed - 0.5f, 2.0f) + std::max(gap, 0.0f));
            }
        } else if (std::abs(ahead) <= 5.5f && std::abs(side) < 2.6f) {
            // (side by side: room for both)
            want_lane += (side > 0.0f ? -1.0f : 1.0f) * std::clamp(3.0f - std::abs(side), 0.0f, 1.6f);
        }
    }
    D.lane += std::clamp(want_lane - D.lane, -2.2f * dt, 2.2f * dt);
    const float look = std::max(7.0f, 0.55f * speed);
    glm::vec2 ad;
    glm::vec3 tgt = race_track::at(T, nr.s + look, &ad);
    {
        const float wr = race_track::way_round(T, nr.s + look);
        // (beside a ramp the way round is the line: the driver's own line and the step aside only where it leaves room)
        float off = wr + (std::abs(wr) > 0.3f ? std::clamp(D.lane, -0.5f, 0.5f) : tune.line + D.lane);
        off = std::clamp(off, -(hw - 1.2f), hw - 1.2f);
        tgt.x += -ad.y * off; tgt.z += ad.x * off;
    }
    const glm::vec2 to = glm::vec2(tgt.x - in.pos.x, tgt.z - in.pos.z);
    const float tl = glm::length(to);
    const glm::vec2 tn = tl > 1e-3f ? to / tl : glm::vec2(in.fwd.x, in.fwd.z);
    const float err = std::atan2(glm::dot(tn, glm::vec2(in.right.x, in.right.z)), glm::dot(tn, glm::vec2(in.fwd.x, in.fwd.z)));
    // THE SPEED the bends ahead allow, braking counted in
    const float a_lat = grip_g * tune.pace * pace_k, a_brake = grip_g * tune.brake * pace_k;
    float vt = 1e9f;
    for (float a = 0.0f; a < 110.0f; a += 2.0f) { const float cv = corner_speed(T, nr.s + a, a_lat); vt = std::min(vt, std::sqrt(cv * cv + 2.0f * a_brake * a)); }
    // (flat out over a jump's run-up: the kicker and the tabletop are made for it)
    bool run_up = false;
    for (const race_track::Lip& l : race_track::lips(T)) { const float x = wrap(l.s - nr.s, T.length); if (x < 45.0f) run_up = true; }
    vt = std::min(vt, cap_v);
    // (far off its line, or pointing away from it: gently)
    if (std::abs(err) > 0.9f) vt = std::min(vt, 7.0f);
    if (!D.on_track) vt = std::min(vt, 11.0f);
    D.target_v = vt;
    // HELD UP: no speed with the throttle open -> back off a little with the wheels turned the other way, then again
    if (D.back_t > 0.0f) {
        D.back_t -= dt;
        o.throttle = -0.7f; o.steer = std::clamp(-err * 2.0f, -1.0f, 1.0f);
        return o;
    }
    D.stuck_t = (speed < 1.2f) ? D.stuck_t + dt : 0.0f;
    if (D.stuck_t > 2.2f) {
        D.stuck_t = 0.0f;
        if (++D.tries > 3) { D.wants_reset = true; o.brake = 1.0f; return o; }
        D.back_t = 1.5f;
    }
    const bool go = speed < vt || (run_up && cap_v > 1e8f);
    o.throttle = go ? 1.0f : 0.0f;
    o.brake = (!(run_up && cap_v > 1e8f) && speed > vt + 1.5f) ? std::clamp((speed - vt) * 0.25f, 0.35f, 1.0f) : 0.0f;
    o.steer = std::clamp(err * 2.2f, -1.0f, 1.0f);
    // (in the air: hands off, level)
    if (in.wheels_down == 0) { o.steer *= 0.3f; o.brake = 0.0f; }
    return o;
}

// Where a car that asked to be put back goes: on the course line (the way round a ramp), `back` metres before where
// it last was on the track going - or where it is nearest now, when it never was.
inline float put_back_s(const Driver& D, const race_track::Track& T, float back = 6.0f) {
    return wrap((D.has_good ? D.good_s : D.last_s) - back, T.length);
}

}  // namespace vibe::game::race
