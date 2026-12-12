#pragma once
// STORY SCENES: THE CUTSCENE SEQUENCER (2026-12-10; the engine side is vk_engine/story/story.cpp, the rules are in
// docs/ARCHITECTURE.md "Story and cutscenes"). A scene is a plain-text timeline (assets/story/<name>.seq) of timed
// events: camera shots from keyframes, letterbox, fades, text cards, music and sounds, the light and the weather, and
// actors that act on cue. This header holds the file's grammar and every rule that can be stated without the engine:
// the parse, where the camera is at a time, what a card's / a fade's / the letterbox's level is, where an actor on
// rails is, the lizard's pose. No engine types; tests/test_story.cpp [story].
//
// THE SCENE'S FRAME: `anchor x z heading` puts the scene somewhere in the world (heading: degrees, the forward
// direction's yaw - yaw 0 looks along -z, 90 along +x, as the player's). Every place in the file is then
// "right up forward" in metres in that frame, and UP IS ABOVE THE GROUND as drawn at that spot - a scene moved to
// another stretch of road is one line. A place may also be `@actor r u f`: in the actor's own frame at that moment
// (up from the actor's origin) - a camera that follows the bus, a focus on the lizard.
//
// GRAMMAR (one statement per line; # starts a comment; times in seconds from the scene's start):
//   scene <name>                       length <seconds>                anchor <x> <z> <heading deg>
//   env hour <h> sun <elev deg> <azimuth deg from the anchor's forward, + to the right> clouds <0..1> haze <k> dry
//   look <key> <value> ...             the camera profile: motion_blur, flare, glare, grain, vignette, shafts, bloom,
//                                      exposure (EV), dust (the bus's dust x), fill, key, sun_disc, fog (x), mist (the low
//                                      mist on water and land, 0..3), fog_falloff (1/m)
//   letterbox <t> <aspect | off> [<fade s>]
//   fade <t> <seconds> <black|white|r,g,b> <in|out|flash>    in: from the colour; out: to it; flash: up and back
//   card <t0> <t1> <fade s> [typed <chars/s>] <text ...>  a title card, bottom left above the lower bar; `typed`: it
//                                      appears as if typed - letter by letter behind a cursor, an uneven hand
//                                      (typed_times), a key's click each (the engine: assets/story/keys/)
//   shot <t> [handheld <amount>] [smooth] [back <k> <az> <elev>] [key <k>] [fill <k>]     a cut; the keys that follow belong to it. back: this
//                                      shot's own second low light on the stone (strength, where it stands: degrees from the
//                                      anchor's forward + to the right, degrees over the horizon): the subject's long shadow
//                                      key / fill: the key's / the fill's strength in this shot (instead of `look key` / `look fill`)
//                                      (a `focus ` key followed by a `focus ` key: the focus is pulled from a to b between them)
//     key <t> pos <place> look <place> [mm <focal length>] [focus <metres | @actor>] [fstop <N>]
//   music <t> <file> [vol <v>] [fade <s>]                music_stop <t> [fade <s>]
//   sound <t> <file> [at <place> | follow @actor] [vol <v>] [ref <m>] [loop] [until <t>]   (follow: a moving source, Doppler;
//                                      ref: a placed sound's reference distance - larger carries further)| follow @actor] [vol <v>] [loop] [until <t>]   (follow: a moving source, Doppler)
//   actor <name> <kind> [at <place>] [yaw <deg>] [path <place> <place> ... ] [speed <m/s>] [start <t>] [look <n>]
//         [road <id> <lane m> <from m> <to m>] [outfit <name>] [gaze <yaw deg> <pitch deg>]   (on rails along a road of the network: its centre line from chainage
//                                               `from` to `to`, `lane` metres right of it in the way it goes)
//     kinds: bus (on rails: path or road), lizard, stone, and two SEATED PEOPLE (2026-12-11, the bus interior): `player`
//     (the player's own body, his model and outfit - Ritler) and `passenger` (a person of the NPC world's, `look` its
//     appearance byte: npc::View::look). A seated one's `at` is its SEAT POINT (where the pelvis rests; ` r u f` rides
//     with the bus, its tilt included) and `yaw` is relative to that frame (the bus's heading, or the scene's).
//     `outfit <name>` (2026-12-11, agent uniform; the `player`): the outfit of his identity he wears in the scene - by the
//     .outfits file's name ("uniform": Ritler's field uniform with his name tape); "own" his first. `gaze <yaw> <pitch>`: his
//     head held turned from the start - degrees from his seat's way (+ yaw to his right, + pitch up), shared by the chest,
//     neck, head and eyes (CharacterAnimator's held look); see `act .. gaze` for a turn on cue.
//     act <t> <what> [<numbers>]       the lizard: head <deg> <s> | tongue | walk <m> <s> | dart <turn deg> <m> |
//                                      at <place> [yaw <deg>] | peek <m> <s> | bob <n> <s> (push-ups)
//                                      the player: gaze <yaw deg> <pitch deg> [<s>] - the head turns there over s seconds
//                                      (default kGazeBlend), eased in and out, and holds | gaze off [<s>] - back to the clip's own
//   end <t>                            the scene hands over at t (default: length)
// A place is three numbers or `@actor r u f`. Unknown words are errors with their line (Seq::errors).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace vibe::game::story {

struct Place {
    int actor = -1;                   // -1: the scene's frame; else an actor's index (its frame at the time)
    std::string actor_name;           // (resolved to `actor` after the parse)
    glm::vec3 p{0.0f};                // right, up, forward (metres)
};

struct CamKey {
    float t = 0.0f;
    Place pos, look;
    float mm = 35.0f;                 // focal length, full-frame equivalent (36 mm wide picture)
    float focus = -1.0f;              // metres; < 0: the distance to `look` (or to focus_actor)
    int focus_actor = -1; std::string focus_name;
    float fstop = 0.0f;               // 0: everything sharp
};

struct Shot {
    float t = 0.0f;
    float handheld = 0.0f;
    bool smooth = false;              // the move eases in at its first key and out at its last
    float back = 0.0f, back_az = 0.0f, back_el = 10.0f;      // this shot's back light on the stone: strength, where it stands (degrees from the anchor's forward, + to the right; over the horizon)
    float key = -1.0f;                // >= 0: the key's strength (`look key`) in this shot
    float fill = -1.0f;               // >= 0: the fill's strength (`look fill`) in this shot
    std::vector<CamKey> keys;
};

struct Card { float t0 = 0, t1 = 0, fade = 1; std::string text; float cps = 0; };      // cps > 0: typed
struct Fade { float t = 0, dur = 1; glm::vec3 col{0.0f}; int mode = 0; };       // mode 0 in, 1 out, 2 flash
struct Letterbox { float t = 0; float aspect = 0; float fade = 0; };            // aspect 0: off
struct Cue {
    float t = 0; int kind = 0;        // 0 music, 1 music_stop, 2 sound
    std::string file; float vol = 1, fade = 0, until = -1, ref = 0; bool loop = false;      // (ref > 0: a placed sound's own reference distance, metres)
    bool positional = false; Place at; int follow = -1; std::string follow_name;
};
struct Act { float t = 0; std::string what; float a = 0, b = 0; Place at; bool has_at = false; float yaw = 0; bool has_yaw = false;
             float c = -1.0f; bool off = false; };      // (gaze: a yaw, b pitch, c the blend's seconds (< 0: kGazeBlend); off: the look let go)
struct Actor {
    std::string name, kind;
    Place at; float yaw = 0;          // degrees in the scene's frame
    std::vector<Place> path; float speed = 0, start = 0;
    std::string road; float road_lane = 0, road_s0 = 0, road_s1 = 0;     // on rails along a road (instead of path)
    int look = -1;                                                      // a passenger: its appearance (npc::View::look); -1 the scene's choice
    std::string outfit;                                                 // the player: the outfit he wears in the scene ("" his own as he is)
    bool has_gaze = false; float gaze_yaw = 0, gaze_pitch = 0;          // the player: his head held turned from the start (degrees)
    std::vector<Act> acts;
};
struct Env { float hour = -1, sun_elev = -100, sun_az = 0, clouds = -1, haze = -1; bool dry = false; };
struct LookKV { std::string key; float v = 0; };

struct Seq {
    std::string name;
    float length = 0, end = -1;
    float ax = 0, az = 0, heading = 0;          // the anchor
    Env env;
    std::vector<LookKV> look;
    std::vector<Letterbox> boxes;
    std::vector<Fade> fades;
    std::vector<Card> cards;
    std::vector<Shot> shots;
    std::vector<Cue> cues;
    std::vector<Actor> actors;
    std::vector<std::string> errors;
    float end_t() const { return end >= 0 ? end : length; }
    int actor(const std::string& n) const {
        for (size_t i = 0; i < actors.size(); ++i) if (actors[i].name == n) return int(i);
        return -1;
    }
    float look_v(const char* k, float def) const {
        for (const auto& l : look) if (l.key == k) return l.v;
        return def;
    }
};

// ---- the parse ------------------------------------------------------------------------------------------------
namespace detail {
inline bool num(const std::string& s, float& v) {
    if (s.empty()) return false;
    char* e = nullptr;
    v = std::strtof(s.c_str(), &e);
    return e && *e == 0;
}
// A place from the words at i: "@name r u f" or "r u f". Moves i past it.
inline bool place(const std::vector<std::string>& w, size_t& i, Place& out) {
    Place p;
    if (i < w.size() && !w[i].empty() && w[i][0] == '@') { p.actor_name = w[i].substr(1); ++i; }
    if (i + 3 > w.size()) return false;
    if (!num(w[i], p.p.x) || !num(w[i + 1], p.p.y) || !num(w[i + 2], p.p.z)) return false;
    i += 3; out = p; return true;
}
inline glm::vec3 colour(const std::string& s) {
    if (s == "white") return glm::vec3(1.0f);
    if (s == "black") return glm::vec3(0.0f);
    glm::vec3 c(0.0f); std::sscanf(s.c_str(), "%f,%f,%f", &c.x, &c.y, &c.z);
    return c;
}
}  // namespace detail

inline Seq parse(const std::string& text) {
    using detail::num; using detail::place;
    Seq S;
    std::istringstream in(text);
    std::string line;
    int ln = 0;
    auto err = [&](const std::string& m) { S.errors.push_back("line " + std::to_string(ln) + ": " + m); };
    while (std::getline(in, line)) {
        ++ln;
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::vector<std::string> w; std::string t;
        while (ls >> t) w.push_back(t);
        if (w.empty()) continue;
        const std::string& k = w[0];
        float a = 0, b = 0, c = 0;
        if (k == "scene" && w.size() >= 2) S.name = w[1];
        else if (k == "length" && w.size() >= 2 && num(w[1], a)) S.length = a;
        else if (k == "end" && w.size() >= 2 && num(w[1], a)) S.end = a;
        else if (k == "anchor" && w.size() >= 4 && num(w[1], a) && num(w[2], b) && num(w[3], c)) { S.ax = a; S.az = b; S.heading = c; }
        else if (k == "env") {
            for (size_t i = 1; i < w.size(); ++i) {
                if (w[i] == "hour" && i + 1 < w.size() && num(w[i + 1], a)) { S.env.hour = a; ++i; }
                else if (w[i] == "sun" && i + 2 < w.size() && num(w[i + 1], a) && num(w[i + 2], b)) { S.env.sun_elev = a; S.env.sun_az = b; i += 2; }
                else if (w[i] == "clouds" && i + 1 < w.size() && num(w[i + 1], a)) { S.env.clouds = a; ++i; }
                else if (w[i] == "haze" && i + 1 < w.size() && num(w[i + 1], a)) { S.env.haze = a; ++i; }
                else if (w[i] == "dry") S.env.dry = true;
                else err("env: unknown '" + w[i] + "'");
            }
        } else if (k == "look") {
            for (size_t i = 1; i + 1 < w.size(); i += 2) {
                if (!num(w[i + 1], a)) { err("look: " + w[i] + " needs a number"); break; }
                S.look.push_back({ w[i], a });
            }
        } else if (k == "letterbox" && w.size() >= 3 && num(w[1], a)) {
            Letterbox L; L.t = a;
            if (w[2] != "off" && !num(w[2], L.aspect)) { err("letterbox: aspect or off"); continue; }
            if (w.size() >= 4) num(w[3], L.fade);
            S.boxes.push_back(L);
        } else if (k == "fade" && w.size() >= 5 && num(w[1], a) && num(w[2], b)) {
            Fade F; F.t = a; F.dur = std::max(b, 1e-3f); F.col = detail::colour(w[3]);
            F.mode = w[4] == "in" ? 0 : w[4] == "out" ? 1 : w[4] == "flash" ? 2 : -1;
            if (F.mode < 0) { err("fade: in, out or flash"); continue; }
            S.fades.push_back(F);
        } else if (k == "card" && w.size() >= 5 && num(w[1], a) && num(w[2], b) && num(w[3], c)) {
            Card C; C.t0 = a; C.t1 = b; C.fade = c;
            size_t i0 = 4;
            if (w.size() >= 7 && w[4] == "typed") {
                if (!num(w[5], C.cps) || C.cps <= 0.0f) { err("card: typed <chars per second>"); continue; }
                i0 = 6;
            }
            for (size_t i = i0; i < w.size(); ++i) C.text += (i > i0 ? " " : "") + w[i];
            S.cards.push_back(C);
        } else if (k == "shot" && w.size() >= 2 && num(w[1], a)) {
            Shot H; H.t = a;
            for (size_t i = 2; i < w.size(); ++i) {
                if (w[i] == "handheld" && i + 1 < w.size() && num(w[i + 1], b)) { H.handheld = b; ++i; }
                else if (w[i] == "smooth") H.smooth = true;
                else if (w[i] == "back" && i + 3 < w.size() && num(w[i + 1], b) && num(w[i + 2], H.back_az) && num(w[i + 3], H.back_el)) { H.back = b; i += 3; }
                else if (w[i] == "key" && i + 1 < w.size() && num(w[i + 1], b) && b >= 0.0f) { H.key = b; ++i; }
                else if (w[i] == "fill" && i + 1 < w.size() && num(w[i + 1], b) && b >= 0.0f) { H.fill = b; ++i; }
                else err("shot: unknown '" + w[i] + "'");
            }
            S.shots.push_back(H);
        } else if (k == "key" && w.size() >= 2 && num(w[1], a)) {
            if (S.shots.empty()) { err("key before any shot"); continue; }
            CamKey K; K.t = a;
            bool ok = true, has_pos = false, has_look = false;
            for (size_t i = 2; i < w.size() && ok;) {
                const std::string& x = w[i++];
                if (x == "pos") { ok = place(w, i, K.pos); has_pos = true; }
                else if (x == "look") { ok = place(w, i, K.look); has_look = true; }
                else if (x == "mm" && i < w.size()) ok = num(w[i++], K.mm);
                else if (x == "fstop" && i < w.size()) ok = num(w[i++], K.fstop);
                else if (x == "focus" && i < w.size()) {
                    if (!w[i].empty() && w[i][0] == '@') K.focus_name = w[i++].substr(1);
                    else ok = num(w[i++], K.focus);
                } else ok = false;
            }
            if (!ok || !has_pos || !has_look) { err("key: needs pos <place> look <place> [mm N] [focus F] [fstop N]"); continue; }
            S.shots.back().keys.push_back(K);
        } else if (k == "music" && w.size() >= 3 && num(w[1], a)) {
            Cue Q; Q.t = a; Q.kind = 0; Q.file = w[2];
            for (size_t i = 3; i + 1 < w.size(); i += 2) {
                if (w[i] == "vol") num(w[i + 1], Q.vol); else if (w[i] == "fade") num(w[i + 1], Q.fade); else err("music: unknown '" + w[i] + "'");
            }
            S.cues.push_back(Q);
        } else if (k == "music_stop" && w.size() >= 2 && num(w[1], a)) {
            Cue Q; Q.t = a; Q.kind = 1;
            if (w.size() >= 4 && w[2] == "fade") num(w[3], Q.fade);
            S.cues.push_back(Q);
        } else if (k == "sound" && w.size() >= 3 && num(w[1], a)) {
            Cue Q; Q.t = a; Q.kind = 2; Q.file = w[2];
            bool ok = true;
            for (size_t i = 3; i < w.size() && ok;) {
                const std::string& x = w[i++];
                if (x == "at") { ok = place(w, i, Q.at); Q.positional = true; }
                else if (x == "follow" && i < w.size() && w[i][0] == '@') { Q.follow_name = w[i++].substr(1); Q.positional = true; }
                else if (x == "vol" && i < w.size()) ok = num(w[i++], Q.vol);
                else if (x == "until" && i < w.size()) ok = num(w[i++], Q.until);
                else if (x == "ref" && i < w.size()) ok = num(w[i++], Q.ref) && Q.ref > 0.0f;
                else if (x == "loop") Q.loop = true;
                else ok = false;
            }
            if (!ok) { err("sound: <t> <file> [at <place> | follow @actor] [vol v] [ref m] [loop] [until t]"); continue; }
            S.cues.push_back(Q);
        } else if (k == "actor" && w.size() >= 3) {
            Actor A; A.name = w[1]; A.kind = w[2];
            bool ok = true;
            for (size_t i = 3; i < w.size() && ok;) {
                const std::string& x = w[i++];
                if (x == "at") ok = place(w, i, A.at);
                else if (x == "yaw" && i < w.size()) ok = num(w[i++], A.yaw);
                else if (x == "speed" && i < w.size()) ok = num(w[i++], A.speed);
                else if (x == "start" && i < w.size()) ok = num(w[i++], A.start);
                else if (x == "look" && i < w.size()) { float v = 0; ok = num(w[i++], v) && v >= 0.0f && v < 256.0f; A.look = int(v); }
                else if (x == "outfit" && i < w.size()) A.outfit = w[i++];
                else if (x == "gaze" && i + 2 <= w.size()) { ok = num(w[i], A.gaze_yaw) && num(w[i + 1], A.gaze_pitch); A.has_gaze = ok; i += 2; }
                else if (x == "road" && i + 4 <= w.size()) { A.road = w[i]; ok = num(w[i + 1], A.road_lane) && num(w[i + 2], A.road_s0) && num(w[i + 3], A.road_s1); i += 4; }
                else if (x == "path") {
                    Place p;
                    while (i < w.size() && w[i] != "speed" && w[i] != "start" && w[i] != "yaw" && w[i] != "at" && w[i] != "road" && w[i] != "look"
                           && w[i] != "outfit" && w[i] != "gaze") {
                        if (!place(w, i, p)) { ok = false; break; }
                        A.path.push_back(p);
                    }
                } else ok = false;
            }
            if (!ok) { err("actor: <name> <kind> [at <place>] [yaw deg] [path <place>...] [road id lane from to] [speed m/s] [start t] [look n] [outfit name] [gaze yaw pitch]"); continue; }
            S.actors.push_back(A);
        } else if (k == "act" && w.size() >= 3 && num(w[1], a)) {
            if (S.actors.empty()) { err("act before any actor"); continue; }
            Act X; X.t = a; X.what = w[2];
            size_t i = 3;
            if (X.what == "at") {
                if (!place(w, i, X.at)) { err("act at: needs a place"); continue; }
                X.has_at = true;
                if (i + 1 < w.size() && w[i] == "yaw" && num(w[i + 1], X.yaw)) X.has_yaw = true;
            } else if (X.what == "gaze") {           // (gaze <yaw> <pitch> [<s>] | gaze off [<s>])
                bool ok = true;
                if (i < w.size() && w[i] == "off") { X.off = true; ++i; }
                else { ok = i + 2 <= w.size() && num(w[i], X.a) && num(w[i + 1], X.b); i += 2; }
                if (ok && i < w.size()) ok = num(w[i++], X.c) && X.c >= 0.0f;
                if (!ok || i < w.size()) { err("act gaze: <yaw deg> <pitch deg> [<s>] or off [<s>]"); continue; }
            } else {
                if (i < w.size()) num(w[i++], X.a);
                if (i < w.size()) num(w[i++], X.b);
            }
            S.actors.back().acts.push_back(X);
        } else err("unknown statement '" + k + "'");
    }
    // names -> indices
    auto res = [&](Place& p) {
        if (p.actor_name.empty()) return;
        p.actor = S.actor(p.actor_name);
        if (p.actor < 0) S.errors.push_back("no actor '" + p.actor_name + "'");
    };
    for (auto& H : S.shots) for (auto& K : H.keys) {
        res(K.pos); res(K.look);
        if (!K.focus_name.empty() && (K.focus_actor = S.actor(K.focus_name)) < 0) S.errors.push_back("no actor '" + K.focus_name + "'");
    }
    for (auto& Q : S.cues) {
        res(Q.at);
        if (!Q.follow_name.empty() && (Q.follow = S.actor(Q.follow_name)) < 0) S.errors.push_back("no actor '" + Q.follow_name + "'");
    }
    for (auto& A : S.actors) { res(A.at); for (auto& p : A.path) res(p); for (auto& X : A.acts) res(X.at); }
    for (auto& H : S.shots) {
        std::stable_sort(H.keys.begin(), H.keys.end(), [](const CamKey& x, const CamKey& y) { return x.t < y.t; });
        if (H.keys.empty()) S.errors.push_back("shot at " + std::to_string(H.t) + " has no keys");
    }
    std::stable_sort(S.shots.begin(), S.shots.end(), [](const Shot& x, const Shot& y) { return x.t < y.t; });
    std::stable_sort(S.cues.begin(), S.cues.end(), [](const Cue& x, const Cue& y) { return x.t < y.t; });
    if (S.length <= 0) S.errors.push_back("no length");
    return S;
}

// ---- a seated person's held look (2026-12-11, agent uniform) -----------------------------------------------------------
// Where the player actor's head is held at t: its weight (0 the clip's own head, 1 held) and the turn (degrees from his seat's
// way; + yaw right, + pitch up). From the actor's `gaze` (held from the start) and its `act t gaze ..` lines in time order: each
// eases from where the look is at its time to its own over its seconds (smoothstep); from nothing (weight 0) only the weight
// eases in - the turn is the new one's. The animator adds the head's own weight and speed on top (CharacterAnimator).
constexpr float kGazeBlend = 1.2f;            // seconds a look takes to come in, change or go, unless the act says
struct Gaze { float w = 0.0f, yaw = 0.0f, pitch = 0.0f; };
inline float smooth01(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
inline Gaze gaze_at(const Actor& A, float t) {
    Gaze from, to;
    if (A.has_gaze) { to.w = 1.0f; to.yaw = A.gaze_yaw; to.pitch = A.gaze_pitch; }
    from = to;
    float t0 = -1e9f, dur = 1.0f;
    std::vector<const Act*> acts;
    for (const Act& X : A.acts) if (X.what == "gaze") acts.push_back(&X);
    std::stable_sort(acts.begin(), acts.end(), [](const Act* x, const Act* y) { return x->t < y->t; });
    auto at = [&](float tt) {
        const float u = dur > 1e-4f ? smooth01((tt - t0) / dur) : (tt >= t0 ? 1.0f : 0.0f);
        Gaze g; g.w = from.w + (to.w - from.w) * u; g.yaw = from.yaw + (to.yaw - from.yaw) * u; g.pitch = from.pitch + (to.pitch - from.pitch) * u;
        return g;
    };
    for (const Act* X : acts) {
        if (X->t > t) break;
        Gaze now = at(X->t), next;
        next.w = X->off ? 0.0f : 1.0f;
        next.yaw = X->off ? now.yaw : X->a;
        next.pitch = X->off ? now.pitch : X->b;
        if (now.w < 1e-3f) { now.yaw = next.yaw; now.pitch = next.pitch; }      // (from nothing: only the weight comes in)
        from = now; to = next; t0 = X->t; dur = X->c >= 0.0f ? X->c : kGazeBlend;
    }
    return at(t);
}

// ---- levels at a time -----------------------------------------------------------------------------------------

// A TYPED CARD (2026-12-11, the intro's title): the cursor stands alone for kTypedLead s, then the letters come. When
// each one comes, in seconds from the card's t0: an uneven hand round 1 / cps - each key 0.6 .. 1.4 of the beat (a
// fixed hash of its place, so every showing is the same), a little longer before a capital, and a breath after a
// number ends and after a dash (where a typist looks at what comes next).
constexpr float kTypedLead = 0.5f, kTypedNumberPause = 0.38f, kTypedDashPause = 0.32f;
inline std::vector<float> typed_times(const Card& c) {
    std::vector<float> out;
    const float beat = 1.0f / std::max(c.cps, 0.1f);
    float t = kTypedLead;
    auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
    for (size_t i = 0; i < c.text.size(); ++i) {
        if (i > 0) {
            uint32_t h = uint32_t(i) * 2654435761u; h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            float dt = beat * (0.6f + 0.8f * float(h & 1023u) / 1023.0f);
            const char p = c.text[i - 1], ch = c.text[i];
            if (ch >= 'A' && ch <= 'Z') dt += 0.25f * beat;                       // (the shift key)
            if (digit(p) && !digit(ch)) dt += kTypedNumberPause;
            if (p == '-') dt += kTypedDashPause;
            t += dt;
        }
        out.push_back(t);
    }
    return out;
}
// How many of a card's letters show at t (all of an untyped card's).
inline size_t typed_count(const Card& c, float t) {
    if (c.cps <= 0.0f) return c.text.size();
    const std::vector<float> T = typed_times(c);
    size_t n = 0;
    while (n < T.size() && c.t0 + T[n] <= t) ++n;
    return n;
}
// A card's opacity at t (a typed one comes in quickly - its cursor first - and goes by its fade).
inline float card_alpha(const Card& c, float t) {
    if (t <= c.t0 || t >= c.t1) return 0.0f;
    const float f = std::max(c.fade, 1e-3f);
    const float fi = c.cps > 0.0f ? 0.2f : f;
    return smooth01((t - c.t0) / fi) * smooth01((c.t1 - t) / f);
}
// How much of the colour covers the picture at t (the strongest fade wins), and which colour.
inline float fade_level(const Seq& S, float t, glm::vec3& col) {
    float best = 0.0f;
    for (const auto& F : S.fades) {
        const float u = (t - F.t) / F.dur;
        float k = 0.0f;
        if (F.mode == 0) k = u < 0.0f ? (t < F.t ? 1.0f : 0.0f) : 1.0f - smooth01(u);   // (before an "in": still covered)
        else if (F.mode == 1) k = u <= 0.0f ? 0.0f : smooth01(u);
        else k = (u <= 0.0f || u >= 1.0f) ? 0.0f : (u < 0.12f ? smooth01(u / 0.12f) : 1.0f - smooth01((u - 0.12f) / 0.88f));
        if (F.mode == 0 && F.t > 0.05f && t < F.t) k = 0.0f;                                // (a later "in" only covers from its out)
        if (k > best) { best = k; col = F.col; }
    }
    return best;
}
// The black bars: the picture's aspect they cut to at t (0: none); eased between settings over each one's fade.
inline float letterbox_aspect(const Seq& S, float t, float screen_aspect) {
    float cur = 0.0f;
    for (const auto& L : S.boxes) {
        if (t < L.t) break;
        const float to = L.aspect, from = cur;
        const float u = L.fade > 0.0f ? smooth01((t - L.t) / L.fade) : 1.0f;
        const float a0 = from > 0.0f ? from : screen_aspect, a1 = to > 0.0f ? to : screen_aspect;
        cur = a0 + (a1 - a0) * u;
        if (to <= 0.0f && u >= 1.0f) cur = 0.0f;
    }
    return cur;
}
// The height of each bar as a share of the screen's height.
inline float bar_share(float cut_aspect, float screen_aspect) {
    if (cut_aspect <= screen_aspect) return 0.0f;
    return 0.5f * (1.0f - screen_aspect / cut_aspect);
}

// ---- frames ---------------------------------------------------------------------------------------------------
// A frame in the world: origin, forward (level unit), right, and the yaw (radians; forward = (sin, 0, -cos)).
struct Frame {
    glm::vec3 o{0.0f}; float yaw = 0.0f;
    glm::vec3 fwd() const { return glm::vec3(std::sin(yaw), 0.0f, -std::cos(yaw)); }
    glm::vec3 right() const { return glm::vec3(std::cos(yaw), 0.0f, std::sin(yaw)); }
    glm::vec3 at(glm::vec3 rup) const { return o + right() * rup.x + glm::vec3(0.0f, rup.y, 0.0f) + fwd() * rup.z; }
};
inline Frame anchor_frame(const Seq& S) { Frame f; f.o = glm::vec3(S.ax, 0.0f, S.az); f.yaw = glm::radians(S.heading); return f; }

using GroundFn = std::function<float(float, float)>;   // the ground's height as drawn at (x, z)

// The world point of a scene-frame place: up is above the ground there.
inline glm::vec3 scene_point(const Seq& S, glm::vec3 rup, const GroundFn& ground) {
    const Frame f = anchor_frame(S);
    glm::vec3 p = f.at(glm::vec3(rup.x, 0.0f, rup.z));
    p.y = (ground ? ground(p.x, p.z) : 0.0f) + rup.y;
    return p;
}

// ---- an actor on rails: the polyline's point at a distance --------------------------------------------------------
struct RailPose { glm::vec3 p{0.0f}; float yaw = 0.0f; float dist = 0.0f; bool moving = false; };
inline RailPose rail_at(const std::vector<glm::vec3>& pts, float dist) {
    RailPose r; r.dist = dist;
    if (pts.empty()) return r;
    if (pts.size() == 1) { r.p = pts[0]; return r; }
    float d = std::max(dist, 0.0f);
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        const glm::vec3 a = pts[i], b = pts[i + 1];
        const float L = glm::length(glm::vec2(b.x - a.x, b.z - a.z));
        if (d <= L || i + 2 == pts.size()) {
            const float u = L > 1e-4f ? std::min(d / L, 1.0f) : 0.0f;
            r.p = a + (b - a) * u;
            r.yaw = std::atan2(b.x - a.x, -(b.z - a.z));
            return r;
        }
        d -= L;
    }
    return r;
}

// ---- the camera at a time -----------------------------------------------------------------------------------------
struct CamOut {
    bool valid = false;
    glm::vec3 eye{0.0f}, target{0.0f};
    float mm = 35.0f, focus = 10.0f, fstop = 0.0f, handheld = 0.0f;
    int shot = -1;                                  // which shot (a change = a cut)
};
// Catmull-Rom of four values at u.
template <class T> inline T cr(const T& p0, const T& p1, const T& p2, const T& p3, float u) {
    const float u2 = u * u, u3 = u2 * u;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u3);
}
// `resolve` turns a key's place into a world point at the time (the engine knows the ground and the actors).
inline CamOut camera_at(const Seq& S, float t, const std::function<glm::vec3(const Place&)>& resolve,
                        const std::function<float(int)>& actor_focus_dist = {}) {
    CamOut o;
    int si = -1;
    for (size_t i = 0; i < S.shots.size(); ++i) if (S.shots[i].t <= t + 1e-6f) si = int(i);
    if (si < 0) si = 0;
    if (S.shots.empty() || S.shots[size_t(si)].keys.empty()) return o;
    const Shot& H = S.shots[size_t(si)];
    const auto& K = H.keys;
    float tt = t;
    if (H.smooth && K.size() >= 2) {
        const float a = K.front().t, b = K.back().t;
        if (b > a) {
            const float x = std::clamp((t - a) / (b - a), 0.0f, 1.0f);
            tt = a + (b - a) * (x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f));
        }
    }
    size_t i = 0;
    while (i + 1 < K.size() && K[i + 1].t <= tt) ++i;
    const size_t i0 = i > 0 ? i - 1 : i, i1 = i, i2 = std::min(i + 1, K.size() - 1), i3 = std::min(i + 2, K.size() - 1);
    const float span = K[i2].t - K[i1].t;
    const float u = span > 1e-5f ? std::clamp((tt - K[i1].t) / span, 0.0f, 1.0f) : 0.0f;
    const glm::vec3 P0 = resolve(K[i0].pos), P1 = resolve(K[i1].pos), P2 = resolve(K[i2].pos), P3 = resolve(K[i3].pos);
    const glm::vec3 L0 = resolve(K[i0].look), L1 = resolve(K[i1].look), L2 = resolve(K[i2].look), L3 = resolve(K[i3].look);
    o.eye = cr(P0, P1, P2, P3, u);
    o.target = cr(L0, L1, L2, L3, u);
    o.mm = std::max(1.0f, cr(K[i0].mm, K[i1].mm, K[i2].mm, K[i3].mm, u));
    o.fstop = std::max(0.0f, K[i1].fstop + (K[i2].fstop - K[i1].fstop) * u);
    auto fdist = [&](const CamKey& k, glm::vec3 eye, glm::vec3 look) {
        if (k.focus_actor >= 0 && actor_focus_dist) return actor_focus_dist(k.focus_actor);
        return k.focus > 0.0f ? k.focus : glm::length(look - eye);
    };
    o.focus = std::max(0.05f, fdist(K[i1], P1, L1) + (fdist(K[i2], P2, L2) - fdist(K[i1], P1, L1)) * u);
    // (a key that follows an actor holds it to the next key - unless the next key follows ANOTHER actor: then the focus
    //  is PULLED from the one to the other between the two keys, eased, and even in 1 / distance as a lens's ring is -
    //  from a lizard at 1 m to a bus at 100 m the half-way point is 2 m, not 50)
    if (K[i1].focus_actor >= 0 && actor_focus_dist) {
        const float d1 = std::max(0.05f, actor_focus_dist(K[i1].focus_actor));
        if (K[i2].focus_actor >= 0 && K[i2].focus_actor != K[i1].focus_actor) {
            const float d2 = std::max(0.05f, actor_focus_dist(K[i2].focus_actor)), e = u * u * (3.0f - 2.0f * u);
            o.focus = 1.0f / (1.0f / d1 + (1.0f / d2 - 1.0f / d1) * e);
        } else o.focus = d1;
    }
    o.handheld = H.handheld;
    o.shot = si;
    o.valid = true;
    return o;
}

// The vertical field of view (degrees) of a focal length on a full-frame (36 mm wide) picture of the given aspect.
inline float fov_of_mm(float mm, float aspect) {
    const float h = 2.0f * std::atan(18.0f / std::max(mm, 1.0f));
    return glm::degrees(2.0f * std::atan(std::tan(h * 0.5f) / std::max(aspect, 0.1f)));
}
// The blur of a thin lens: the diameter (as a share of the picture's height) of the circle that a point at infinity
// makes when the lens (focal length mm, f-number N) is focused at `focus` metres.
inline float coc_inf_share(float mm, float fstop, float focus) {
    if (fstop <= 0.0f) return 0.0f;
    const float F = mm * 0.001f;
    const float c = F * F / (fstop * std::max(focus - F, 1e-3f));    // metres on the sensor
    return c / 0.024f;                                                // (a 24 mm high picture)
}

}  // namespace vibe::game::story
