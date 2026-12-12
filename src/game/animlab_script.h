#pragma once
// THE ANIMATION LAB's SCENARIOS (2026-12-12, agent "animlab"; docs/animation/animlab.md). Each is a spot to start from
// and a list of steps: how far the stick is pushed (or the keys held), sprint / aim / fire, and the view's yaw and pitch
// swept linearly through the step (degrees, the yaw from the spot's own). Pure: the engine (vk_engine/player/animlab.cpp)
// samples it every frame into the player's input; the unit tests check names, lengths and the sampling.
//
// Paces (game/player.h): the stick fully pushed or a key = a run, 4.0 m/s; `walk` pushes it 45 % (1.8 m/s); sprint
// 6.8 m/s; aiming caps every pace at 1.8 m/s.
#include "game/animlab_layout.h"

#include <glm/glm.hpp>

#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::game::animlab {

enum : unsigned { kSprint = 1u, kAim = 2u, kFire = 4u };

struct Step {
    float dur;                 // s
    float ax, ay;              // the stick: x right, y forward (-1 .. 1); 0, 0 = stand
    unsigned flags;            // kSprint | kAim | kFire
    float yaw0, yaw1;          // the view's yaw over the step (degrees, + to the right, from the spot's own)
    float pitch0, pitch1;      // the view's pitch (degrees, + up)
};

struct Scenario {
    const char* name;
    const char* what;
    Spot spot;
    std::vector<Step> steps;
};

// What the input is at time t (s) into a scenario's steps (after its last step: standing, the last view).
struct Cmd {
    float ax = 0.0f, ay = 0.0f;
    bool sprint = false, aim = false, fire = false;
    float yaw = 0.0f, pitch = 0.0f;      // radians, the yaw from the spot's own
    int step = -1;                       // which step (-1: after the last)
};

inline constexpr float kSettle = 1.0f;       // s standing at the spot before a scenario's steps (not measured)
inline constexpr float kWalk = 0.45f;        // the stick's push for a walk

namespace detail {
inline Step mv(float dur, float ax, float ay, unsigned f = 0, float yaw = 0.0f, float pitch = 0.0f) { return { dur, ax, ay, f, yaw, yaw, pitch, pitch }; }
inline Step turn(float dur, float ay, float yaw0, float yaw1, unsigned f = 0) { return { dur, 0.0f, ay, f, yaw0, yaw1, 0.0f, 0.0f }; }
inline Step look(float dur, float ax, float ay, unsigned f, float yaw0, float yaw1, float p0, float p1) { return { dur, ax, ay, f, yaw0, yaw1, p0, p1 }; }
}  // namespace detail

inline const std::vector<Scenario>& scenarios() {
    using namespace detail;
    static const std::vector<Scenario> s = {
        { "walk", "walk straight (stick at 45 %)", kRunSpot, { mv(6.0f, 0, kWalk) } },
        { "run", "run straight", kRunSpot, { mv(6.0f, 0, 1) } },
        { "sprint", "sprint straight", kRunSpot, { mv(6.0f, 0, 1, kSprint) } },
        { "start_stop", "run, stop, run ... then walk, stop", kRunSpot,
          { mv(1.5f, 0, 1), mv(1.5f, 0, 0), mv(1.5f, 0, 1), mv(1.5f, 0, 0), mv(1.5f, 0, 1), mv(1.5f, 0, 0),
            mv(1.5f, 0, kWalk), mv(1.5f, 0, 0), mv(1.5f, 0, kWalk), mv(1.5f, 0, 0) } },
        { "turn90", "run, 90 deg right, back, 90 deg left", kTurnSpot,
          { mv(2.0f, 0, 1), turn(0.25f, 1, 0, 90), mv(2.0f, 0, 1, 0, 90), turn(0.25f, 1, 90, 0), mv(2.0f, 0, 1),
            turn(0.25f, 1, 0, -90), mv(2.0f, 0, 1, 0, -90), mv(1.0f, 0, 0, 0, -90) } },
        { "turn180", "run, turn about, run back, turn about", kTurnSpot,
          { mv(2.0f, 0, 1), turn(0.3f, 1, 0, 180), mv(2.0f, 0, 1, 0, 180), turn(0.3f, 1, 180, 360), mv(2.0f, 0, 1, 0, 360), mv(1.0f, 0, 0, 0, 360) } },
        { "strafe", "strafe left, right, left", kRunSpot, { mv(3.0f, -1, 0), mv(3.0f, 1, 0), mv(3.0f, -1, 0), mv(1.0f, 0, 0) } },
        { "backpedal", "walk backwards, then run backwards", kTurnSpot, { mv(3.0f, 0, -kWalk), mv(3.0f, 0, -1), mv(1.0f, 0, 0) } },
        { "aim_walk", "aimed: forward, back, left, right", kTurnSpot,
          { mv(2.5f, 0, 1, kAim), mv(2.5f, 0, -1, kAim), mv(2.5f, -1, 0, kAim), mv(2.5f, 1, 0, kAim), mv(1.0f, 0, 0, kAim) } },
        { "aim_sweep", "aimed, standing: pitch -60..+60, yaw -90..+90", kFireSpot,
          { mv(0.5f, 0, 0, kAim), look(3.0f, 0, 0, kAim, 0, 0, -60, 60), look(1.5f, 0, 0, kAim, 0, 0, 60, 0),
            look(2.0f, 0, 0, kAim, 0, -90, 0, 0), look(4.0f, 0, 0, kAim, -90, 90, 0, 0), look(2.0f, 0, 0, kAim, 90, 0, 0, 0) } },
        { "aim_sweep_walk", "aimed, walking: pitch -60..+60, yaw -90..+90", kTurnSpot,
          { mv(0.5f, 0, 1, kAim), look(3.0f, 0, 1, kAim, 0, 0, -60, 60), look(1.5f, 0, 1, kAim, 0, 0, 60, 0),
            look(2.0f, 0, 1, kAim, 0, -90, 0, 0), look(4.0f, 0, 1, kAim, -90, 90, 0, 0), look(2.0f, 0, 1, kAim, 90, 0, 0, 0) } },
        { "shoot", "aimed at the dummies: bursts standing, then strafing", kFireSpot,
          { mv(0.6f, 0, 0, kAim), mv(0.4f, 0, 0, kAim | kFire), mv(0.6f, 0, 0, kAim), mv(0.4f, 0, 0, kAim | kFire), mv(0.6f, 0, 0, kAim),
            mv(0.4f, 0, 0, kAim | kFire), mv(0.6f, 0, 0, kAim), mv(0.4f, -1, 0, kAim | kFire), mv(0.6f, -1, 0, kAim), mv(0.4f, -1, 0, kAim | kFire),
            mv(0.6f, 1, 0, kAim), mv(0.4f, 1, 0, kAim | kFire), mv(0.6f, 1, 0, kAim) } },
        { "ramp10", "run over the 10 deg ramp and back", kRampSpot[0], { mv(8.0f, 0, 1), turn(0.4f, 0, 0, 180), mv(7.0f, 0, 1, 0, 180), mv(1.0f, 0, 0, 0, 180) } },
        { "ramp20", "run over the 20 deg ramp and back", kRampSpot[1], { mv(7.0f, 0, 1), turn(0.4f, 0, 0, 180), mv(6.5f, 0, 1, 0, 180), mv(1.0f, 0, 0, 0, 180) } },
        { "stairs", "run up and down the stairs, back, then walk over", kStairSpot,
          { mv(4.0f, 0, 1), turn(0.4f, 0, 0, 180), mv(4.0f, 0, 1, 0, 180), turn(0.4f, 0, 180, 360), mv(8.0f, 0, kWalk, 0, 360), mv(1.0f, 0, 0, 0, 360) } },
    };
    return s;
}

inline float duration(const Scenario& sc) {
    float t = 0.0f;
    for (const Step& st : sc.steps) t += st.dur;
    return t;
}

inline Cmd sample(const Scenario& sc, float t) {
    constexpr float kD = kPi / 180.0f;
    Cmd c;
    float t0 = 0.0f;
    for (size_t i = 0; i < sc.steps.size(); ++i) {
        const Step& st = sc.steps[i];
        if (t < t0 + st.dur) {
            const float u = st.dur > 0.0f ? (t - t0) / st.dur : 1.0f;
            c.ax = st.ax; c.ay = st.ay;
            c.sprint = (st.flags & kSprint) != 0; c.aim = (st.flags & kAim) != 0; c.fire = (st.flags & kFire) != 0;
            c.yaw = (st.yaw0 + (st.yaw1 - st.yaw0) * u) * kD;
            c.pitch = (st.pitch0 + (st.pitch1 - st.pitch0) * u) * kD;
            c.step = int(i);
            return c;
        }
        t0 += st.dur;
    }
    if (!sc.steps.empty()) {
        const Step& l = sc.steps.back();
        c.yaw = l.yaw1 * kD; c.pitch = l.pitch1 * kD; c.aim = (l.flags & kAim) != 0;
    }
    return c;
}

inline int find(std::string_view name) {
    const auto& s = scenarios();
    for (size_t i = 0; i < s.size(); ++i) if (name == s[i].name) return int(i);
    return -1;
}

// "all", or names separated by commas ("1" also means none: the lab without a script). Unknown names are left out
// and returned in `bad`.
inline std::vector<int> parse_list(const char* text, std::string* bad = nullptr) {
    std::vector<int> out;
    if (!text || !*text || std::strcmp(text, "1") == 0) return out;
    if (std::strcmp(text, "all") == 0) { for (size_t i = 0; i < scenarios().size(); ++i) out.push_back(int(i)); return out; }
    std::string_view s(text);
    while (!s.empty()) {
        const size_t c = s.find(',');
        const std::string_view w = s.substr(0, c);
        if (!w.empty()) {
            const int k = find(w);
            if (k >= 0) out.push_back(k);
            else if (bad) { if (!bad->empty()) *bad += ","; bad->append(w); }
        }
        if (c == std::string_view::npos) break;
        s.remove_prefix(c + 1);
    }
    return out;
}

}  // namespace vibe::game::animlab
