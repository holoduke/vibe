// MINI GAMES (2026-12-06; the owner: "Mini games are started when the player enters a circle"). A mini game is a
// START CIRCLE in the world and a small story that every game goes through:
//
//   Idle        the circle waits (a ring on the ground, a label seen from afar)
//   Armed       the player stood in the circle: the game says what to do to begin (the race: get into a car)
//   Countdown   the player has joined: `countdown` seconds, a light and a beep a second, everybody held
//   Running     the game itself
//   Finished    the results, the reward paid once
//   Resetting   the world is put back for the next go (the race: the crew returns the cars to the grid)
//
// and back to Idle. What a game IS (a race, something else later) lives in its own files and talks to this
// machine through `In` (what the game sees) and `Out` (what happened this step). Nothing here knows an engine
// type; tests/test_minigame.cpp, tag [minigame].
//
// A LEVEL'S MINI GAMES ARE A FILE beside its places (assets/world/<level>.minigames), read by `parse`:
//
//   minigame <id> "<Name>" kind <kind> at <x> <z> | place <place id> [offset <dx> <dz>]
//            [radius <m>] [laps <n>] [countdown <s>] [prize <1st> [<2nd> [<3rd> [<4th>]]]] [note "<one line>"]
//            [leave <m>] [grace <s>]
//
// `kind`: which game the engine starts there (today: race). `place`: a place of the level's registry
// (engine/world_places.h), moved by `offset`. No heights: the ring lies on the ground as it is drawn.
// `leave`: how far the player may go from the game's AREA while it counts down or runs (the race: metres beyond the
// track's edge; a game without a course of its own: from its circle) - further out, a warning counts `grace` seconds
// down ("Return to the race - 10 s") and then the game ends as FAILED (2026-12-08, the owner: "When leaving a mini
// game for a certain distance, end the mission. Failed.").
// `#` starts a comment; a line that is not understood refuses the file with its number.
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::game::minigame {

enum class Phase : uint8_t { Idle, Armed, Countdown, Running, Finished, Resetting };
inline const char* phase_name(Phase p) {
    static const char* k[] = { "idle", "armed", "countdown", "running", "finished", "resetting" };
    return k[int(p) < 6 ? int(p) : 0];
}

struct Def {
    std::string id, name, kind, note;
    std::string place;                 // "" : x, z are the circle's middle; else the offset from that place
    float x = 0.0f, z = 0.0f;
    float radius = 3.0f;               // the circle's (m)
    int   laps = 3;
    float countdown = 5.0f;            // seconds from joining to GO
    int   prize[4] = { 500, 200, 75, 0 };      // cash by place, 1st first
    float leave = 60.0f;               // metres beyond the game's area before the warning counts (`leave`)
    float grace = 10.0f;               // seconds of the warning before the game is failed (`grace`)
};

// Text -> the level's mini games. False (and `error` with the line's number) when a line is not understood.
inline bool parse(std::string_view text, std::vector<Def>& out, std::string* error = nullptr) {
    out.clear();
    auto fail = [&](int line, const std::string& why) {
        if (error) *error = "line " + std::to_string(line) + ": " + why;
        out.clear();
        return false;
    };
    int line_no = 0;
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        ++line_no;
        std::vector<std::string> w;
        std::vector<bool> quoted;
        for (size_t i = 0; i < line.size();) {
            const char c = line[i];
            if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
            if (c == '#') break;
            if (c == '"') {
                const size_t q = line.find('"', i + 1);
                if (q == std::string_view::npos) return fail(line_no, "a quote that is not closed");
                w.emplace_back(line.substr(i + 1, q - i - 1)); quoted.push_back(true);
                i = q + 1;
                continue;
            }
            size_t j = i;
            while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r' && line[j] != '#' && line[j] != '"') ++j;
            w.emplace_back(line.substr(i, j - i)); quoted.push_back(false);
            i = j;
        }
        if (w.empty()) continue;
        if (w[0] != "minigame") return fail(line_no, "not understood: '" + w[0] + "'");
        if (w.size() < 3 || !quoted[2] || quoted[1]) return fail(line_no, "minigame <id> \"<Name>\" ...");
        Def d;
        d.id = w[1]; d.name = w[2];
        for (const Def& o : out) if (o.id == d.id) return fail(line_no, "the mini game '" + d.id + "' is there twice");
        auto num = [&](size_t i, float& v) {
            if (i >= w.size() || quoted[i]) return false;
            char* e = nullptr;
            v = std::strtof(w[i].c_str(), &e);
            return e && *e == 0 && e != w[i].c_str();
        };
        bool where = false;
        for (size_t i = 3; i < w.size();) {
            const std::string& k = w[i];
            if (quoted[i]) return fail(line_no, "a text where a word was expected: \"" + k + "\"");
            float v = 0.0f;
            if (k == "kind") {
                if (i + 1 >= w.size() || quoted[i + 1]) return fail(line_no, "kind <kind>");
                d.kind = w[i + 1]; i += 2;
            } else if (k == "at") {
                if (where || !num(i + 1, d.x) || !num(i + 2, d.z)) return fail(line_no, "at <x> <z>");
                where = true; i += 3;
            } else if (k == "place") {
                if (where || i + 1 >= w.size() || quoted[i + 1]) return fail(line_no, "place <place id>");
                d.place = w[i + 1]; where = true; i += 2;
            } else if (k == "offset") {
                if (d.place.empty() || !num(i + 1, d.x) || !num(i + 2, d.z)) return fail(line_no, "offset <dx> <dz> (after place)");
                i += 3;
            } else if (k == "radius") {
                if (!num(i + 1, d.radius) || d.radius < 0.5f || d.radius > 50.0f) return fail(line_no, "radius <0.5 .. 50 m>");
                i += 2;
            } else if (k == "laps") {
                if (!num(i + 1, v) || v < 1.0f || v > 99.0f || v != std::floor(v)) return fail(line_no, "laps <1 .. 99>");
                d.laps = int(v); i += 2;
            } else if (k == "countdown") {
                if (!num(i + 1, d.countdown) || d.countdown < 0.0f || d.countdown > 60.0f) return fail(line_no, "countdown <0 .. 60 s>");
                i += 2;
            } else if (k == "prize") {
                int n = 0;
                for (int p = 0; p < 4; ++p) d.prize[p] = 0;
                while (n < 4 && num(i + 1 + size_t(n), v)) { if (v < 0.0f) return fail(line_no, "a prize under 0"); d.prize[n++] = int(v); }
                if (n == 0) return fail(line_no, "prize <1st> [<2nd> [<3rd> [<4th>]]]");
                i += 1 + size_t(n);
            } else if (k == "leave") {
                if (!num(i + 1, d.leave) || d.leave < 5.0f || d.leave > 2000.0f) return fail(line_no, "leave <5 .. 2000 m>");
                i += 2;
            } else if (k == "grace") {
                if (!num(i + 1, d.grace) || d.grace < 1.0f || d.grace > 60.0f) return fail(line_no, "grace <1 .. 60 s>");
                i += 2;
            } else if (k == "note") {
                if (i + 1 >= w.size() || !quoted[i + 1]) return fail(line_no, "note \"<one line>\"");
                d.note = w[i + 1]; i += 2;
            } else {
                return fail(line_no, "not understood: '" + k + "'");
            }
        }
        if (!where) return fail(line_no, "a mini game needs `at <x> <z>` or `place <id>`");
        if (d.kind.empty()) return fail(line_no, "a mini game needs `kind <kind>`");
        out.push_back(std::move(d));
    }
    return true;
}

// The circle's middle with its place looked up. False: the level has no such place.
inline bool resolve(const Def& d, const std::function<bool(const std::string&, glm::vec2&)>& place_xz, glm::vec2& out) {
    if (d.place.empty()) { out = glm::vec2(d.x, d.z); return true; }
    glm::vec2 o(0.0f);
    if (!place_xz || !place_xz(d.place, o)) return false;
    out = o + glm::vec2(d.x, d.z);
    return true;
}

// The prize for a place (0 = first). Nothing for a place the list does not have, nothing for not finishing.
inline int prize_for(const Def& d, int place, bool finished = true) {
    return finished && place >= 0 && place < 4 ? d.prize[place] : 0;
}

// The label over a game's circle (2026-12-07, the owner: "the mission label ... is seen from too far away. only
// show it close up"): fully there within kLabelNear metres, fading out to nothing at kLabelFar, none beyond. The
// map and the minimap show where a game is from afar (vk_engine/ui/ui_map.cpp).
constexpr float kLabelNear = 40.0f, kLabelFar = 55.0f;
inline float label_alpha(float away) {
    if (away <= kLabelNear) return 1.0f;
    if (away >= kLabelFar) return 0.0f;
    const float t = (kLabelFar - away) / (kLabelFar - kLabelNear);
    return t * t * (3.0f - 2.0f * t);
}

// THE PLAYER'S CASH starts with some pocket money (2026-12-07: the spotters' caravan sells coffee before anybody has won a
// race - vk_engine/places/spotting.cpp). One wallet: race_game.cpp holds it (player_cash()).
constexpr long long kPocketMoney = 20;

// "$1,250"
inline std::string cash_text(long long cash) {
    char digits[32];
    std::snprintf(digits, sizeof(digits), "%lld", cash < 0 ? -cash : cash);
    std::string s;
    const size_t n = std::char_traits<char>::length(digits);
    for (size_t i = 0; i < n; ++i) { s += digits[i]; if ((n - 1 - i) % 3 == 0 && i + 1 < n) s += ','; }
    return std::string(cash < 0 ? "-$" : "$") + s;
}

// ---------------------------------------------------------------------------------------------------------------
// THE MACHINE. One per mini game. `step` once a frame.

// What the game sees this frame.
struct In {
    bool in_circle = false;      // the player stands in the start circle (on foot)
    bool nearby = false;           // ... or is still about (within the game's own reach): Armed holds
    bool joined = false;         // the player did what begins the game (the race: sits at the wheel of a race car)
    bool ready = true;           // the world is ready for a start (the race: every car on its slot, as new)
    bool left = false;           // the player gave up (got out of the car, went away, died)
    bool outside = false;        // Countdown / Running: the player is further than Def::leave from the game's area
    bool done = false;           // Running: the game has its result
    int  place = -1;             // ... the player's place (0 = first), -1: did not finish
    bool dismissed = false;      // Finished: the player has seen the results (a key, or walked off)
    bool reset_done = false;     // Resetting: the world is back
};

// What happened in this step.
struct Out {
    bool  entered = false;       // the phase changed in this step (phase is the new one)
    int   beep = 0;              // Countdown: a second went by - how many whole seconds are left (5, 4 .. 1)
    bool  go = false;            // the countdown reached 0: the game runs
    bool  aborted = false;       // given up before a result
    bool  failed = false;        // ... because the player stayed outside the game's area for its `grace` (aborted too)
    float warn = -1.0f;          // outside the area: the seconds left before the game is failed (-1: inside)
    int   pay = 0;               // cash won, once, in the step that leaves Running with a result
};

struct Config {
    float countdown = 5.0f;
    float armed_timeout = 90.0f;     // Armed with nobody near for this long: Idle again
    float results_min = 3.0f;        // the results stay at least this long ...
    float results_max = 25.0f;       // ... and at most this long without the player doing anything
    float reset_min = 1.0f;          // Resetting lasts at least this long (the board's fade)
};

struct Machine {
    Phase phase = Phase::Idle;
    float t = 0.0f;                  // seconds in this phase
    float count_left = 0.0f;         // Countdown: seconds to GO
    int   place = -1;                // the last result's place (-1: none / did not finish)
    int   paid = 0;                  // ... and what it paid
    int   games = 0;                 // results so far
    bool  must_leave = false;        // Idle after a game: the circle arms again once the player has stepped out of it
    float outside_t = 0.0f;          // Countdown / Running: seconds outside the game's area without coming back
    bool  failed = false;            // the last game was failed for leaving its area (the HUD's word) - until the next one starts

    void enter(Phase p, Out& o) { phase = p; t = 0.0f; o.entered = true; }
    // Outside the area: the warning counts; true when its time is up (the game is failed).
    bool away(const In& in, const Def& def, float dt, Out& o) {
        if (!in.outside) { outside_t = 0.0f; return false; }
        outside_t += dt;
        if (outside_t >= def.grace) return true;
        o.warn = def.grace - outside_t;
        return false;
    }
    void fail(Out& o) { o.aborted = o.failed = true; failed = true; place = -1; paid = 0; outside_t = 0.0f; enter(Phase::Resetting, o); }

    Out step(const In& in, const Def& def, const Config& cfg, float dt) {
        Out o;
        t += dt;
        switch (phase) {
        case Phase::Idle:
            if (!in.in_circle) must_leave = false;
            if (in.in_circle && !must_leave && in.ready) enter(Phase::Armed, o);
            break;
        case Phase::Armed:
            if (!in.ready) { enter(Phase::Resetting, o); break; }           // (a car was driven off or wrecked meanwhile)
            if (in.joined) {
                count_left = cfg.countdown; outside_t = 0.0f; failed = false; enter(Phase::Countdown, o);
                o.beep = int(std::ceil(count_left));                        // (the first light: "5")
                if (count_left <= 0.0f) { o.beep = 0; o.go = true; enter(Phase::Running, o); }
                break;
            }
            if (in.in_circle || in.nearby) { if (in.in_circle) t = 0.0f; if (t > cfg.armed_timeout) enter(Phase::Idle, o); }
            else enter(Phase::Idle, o);
            break;
        case Phase::Countdown: {
            if (in.left) { o.aborted = true; place = -1; paid = 0; enter(Phase::Resetting, o); break; }
            if (away(in, def, dt, o)) { fail(o); break; }
            const float before = count_left;
            count_left = std::max(0.0f, count_left - dt);
            // (a beep as each whole second begins: 5 when it starts - the step that entered -, then 4, 3, 2, 1)
            if (std::ceil(count_left) < std::ceil(before) && count_left > 0.0f) o.beep = int(std::ceil(count_left));
            if (count_left <= 0.0f) { o.go = true; enter(Phase::Running, o); }
            break;
        }
        case Phase::Running:
            if (in.done) {
                place = in.place;
                paid = prize_for(def, in.place, in.place >= 0);
                o.pay = paid;
                ++games;
                enter(Phase::Finished, o);
            } else if (in.left) { o.aborted = true; place = -1; paid = 0; enter(Phase::Resetting, o); }
            else if (away(in, def, dt, o)) fail(o);
            break;
        case Phase::Finished:
            if ((in.dismissed && t >= cfg.results_min) || t >= cfg.results_max) enter(Phase::Resetting, o);
            break;
        case Phase::Resetting:
            if (in.reset_done && t >= cfg.reset_min) { must_leave = in.in_circle; enter(Phase::Idle, o); }
            break;
        }
        return o;
    }
};

}  // namespace vibe::game::minigame
