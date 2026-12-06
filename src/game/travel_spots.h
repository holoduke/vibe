// WHERE THE MENU'S "LOCATION" PAGE CAN SET THE PLAYER DOWN (2026-12-06). A level's list of spots is a
// file beside its places (assets/world/<level>.travel) - nothing of it is typed into code:
//
//   spot <id> "<Name>" at <x> <z> [yaw <radians>] [note "<one line>"]
//   spot <id> "<Name>" place <place id> [offset <dx> <dz>] [yaw <radians>] [note "<one line>"]
//
// `place`: a place of the level's registry (engine/world_places.h) - the spot is where that place
// stands (its `at`, or the middle of its outline), moved by `offset`. The height is never written:
// the engine takes the ground as it is drawn there. `#` starts a comment. A line that is not
// understood refuses the whole file with its line number, as the level's other files do.
//
// And the rule for setting somebody down SAFELY near a spot: `ring_offset` gives the points to try,
// nearest first (the spot itself, then rings 3 m apart); the engine takes the first that is dry,
// level, in the open and free (ui_pause.cpp travel_set_down).
// No engine types. tests/test_menu_nav.cpp, tag [menu].
#pragma once

#include <glm/glm.hpp>

#include <cmath>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::game::travel {

struct Spot {
    std::string id, name, note;
    std::string place;           // "" : `x`, `z` are the spot itself; else they are the offset from that place
    float x = 0.0f, z = 0.0f;
    float yaw = 0.0f;            // radians, 0 looks toward -z (the player's)
    bool  has_yaw = false;
};

// Text -> spots. False (and `error` with the line's number) when a line is not understood.
inline bool parse(std::string_view text, std::vector<Spot>& out, std::string* error = nullptr) {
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
        // words; a "quoted one" keeps its spaces; # ends the line (outside quotes)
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
        if (w[0] != "spot") return fail(line_no, "not understood: '" + w[0] + "'");
        if (w.size() < 3 || !quoted[2] || quoted[1]) return fail(line_no, "spot <id> \"<Name>\" ...");
        Spot s;
        s.id = w[1]; s.name = w[2];
        for (const Spot& o : out) if (o.id == s.id) return fail(line_no, "the spot '" + s.id + "' is there twice");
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
            if (k == "at") {
                if (where || !num(i + 1, s.x) || !num(i + 2, s.z)) return fail(line_no, "at <x> <z>");
                where = true; i += 3;
            } else if (k == "place") {
                if (where || i + 1 >= w.size() || quoted[i + 1]) return fail(line_no, "place <place id>");
                s.place = w[i + 1]; where = true; i += 2;
            } else if (k == "offset") {
                if (s.place.empty() || !num(i + 1, s.x) || !num(i + 2, s.z)) return fail(line_no, "offset <dx> <dz> (after place)");
                i += 3;
            } else if (k == "yaw") {
                if (!num(i + 1, s.yaw)) return fail(line_no, "yaw <radians>");
                s.has_yaw = true; i += 2;
            } else if (k == "note") {
                if (i + 1 >= w.size() || !quoted[i + 1]) return fail(line_no, "note \"<one line>\"");
                s.note = w[i + 1]; i += 2;
            } else {
                return fail(line_no, "not understood: '" + k + "'");
            }
        }
        if (!where) return fail(line_no, "a spot needs `at <x> <z>` or `place <id>`");
        out.push_back(std::move(s));
    }
    return true;
}

// A spot as the menu lists it: where it is in the level.
struct Resolved {
    std::string id, name, note;
    glm::vec2 xz{0.0f};
    float yaw = 0.0f;
};

// The spots with their places looked up. `place_xz(id, out)`: false when the level has no such place -
// that spot is left out and named in `missing`.
inline std::vector<Resolved> resolve(const std::vector<Spot>& spots, const std::function<bool(const std::string&, glm::vec2&)>& place_xz,
                                     std::vector<std::string>* missing = nullptr) {
    std::vector<Resolved> out;
    for (const Spot& s : spots) {
        Resolved r;
        r.id = s.id; r.name = s.name; r.note = s.note; r.yaw = s.yaw;
        if (s.place.empty()) {
            r.xz = glm::vec2(s.x, s.z);
        } else {
            glm::vec2 o(0.0f);
            if (!place_xz || !place_xz(s.place, o)) { if (missing) missing->push_back(s.id + " (place " + s.place + ")"); continue; }
            r.xz = o + glm::vec2(s.x, s.z);
        }
        out.push_back(std::move(r));
    }
    return out;
}

// The points to try round a spot, nearest first: i = 0 the spot itself, then rings of 8, 3 m apart,
// every second ring turned half a step. kRingTries of them reach 30 m.
constexpr int kRingTries = 1 + 8 * 10;
inline glm::vec2 ring_offset(int i) {
    if (i <= 0) return glm::vec2(0.0f);
    const int ring = (i - 1) / 8 + 1, k = (i - 1) % 8;
    const float a = (float(k) + (ring % 2 ? 0.0f : 0.5f)) * 0.78539816f;
    return glm::vec2(std::sin(a), -std::cos(a)) * (3.0f * float(ring));
}

// Is the ground level enough to stand on? `h`: its height at the point, 1.2 m north, east, south, west.
inline bool level_enough(float h0, float hn, float he, float hs, float hw, float max_step = 0.55f) {
    return std::abs(hn - h0) < max_step && std::abs(he - h0) < max_step && std::abs(hs - h0) < max_step && std::abs(hw - h0) < max_step;
}

// "1.2 KM" / "340 M": how far a spot is, for the list.
inline std::string distance_text(float metres) {
    char b[32];
    if (metres >= 995.0f) std::snprintf(b, sizeof(b), "%.1f KM", double(metres) * 0.001);
    else std::snprintf(b, sizeof(b), "%d M", int(std::lround(metres / 10.0f)) * 10);
    return b;
}

}  // namespace vibe::game::travel
