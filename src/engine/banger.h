#pragma once
// THE BANGER (2026-12-04; tools/banger/make_banger.py -> assets/banger; docs/ARCHITECTURE.md "The banger").
// What the game needs of it beyond an ordinary car, as plain logic (no engine types; tests/test_banger.cpp):
//
//   THE RACE NUMBER: the model carries both digits of its number as seven segments each, one mesh group a
//   segment ("s_seg0a" .. "s_seg1g": 0 the tens, 1 the units; a = top, b = top right, c = bottom right,
//   d = bottom, e = bottom left, f = top left, g = middle). A livery's car_<n>.json says "race_number": n and
//   jeep.cpp jeep_load paints each segment black (on) or the roundel's white (off): one model, any number.
//
//   WHERE BANGERS STAND: assets/banger/spawns.txt, one line a car - "<x> <z> <yaw>" (home coordinates; yaw in
//   radians as a parked car's, jeep_park: forward = (-sin yaw, 0, -cos yaw) - facing east is -1.5708, north 0,
//   NOT the player's yaw); '#' starts a comment. The first banger loaded
//   takes the first line, and so on; a banger without a line is parked in the launch site's car park like
//   every other players' car. The file is placement data only: whoever builds a place for them (the dirt
//   track) edits its lines, no code.
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace vibe::banger {

// Is segment `seg` ('a'..'g') of digit `pos` (0 tens, 1 units) painted for race number `number` (0..99)?
// A number under 10 has no tens digit; 0 paints nothing at all (the model's own car.json).
inline bool segment_on(int number, int pos, char seg) {
    static const char* const kSeg[10] = { "abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg" };
    if (number <= 0 || number > 99 || seg < 'a' || seg > 'g') return false;
    if (pos == 0 && number < 10) return false;
    const int d = pos == 0 ? number / 10 : number % 10;
    for (const char* c = kSeg[d]; *c; ++c) if (*c == seg) return true;
    return false;
}
// A mesh group's name -> (digit position, segment), or false when it is no segment's.
inline bool segment_of(const std::string& group, int& pos, char& seg) {
    if (group.size() != 7 || group.compare(0, 5, "s_seg") != 0) return false;
    if (group[5] != '0' && group[5] != '1') return false;
    if (group[6] < 'a' || group[6] > 'g') return false;
    pos = group[5] - '0'; seg = group[6];
    return true;
}

struct Spawn { float x = 0.0f, z = 0.0f, yaw = 0.0f; };
inline std::vector<Spawn> parse_spawns(const std::string& text) {
    std::vector<Spawn> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (const size_t h = line.find('#'); h != std::string::npos) line.erase(h);
        std::istringstream ls(line);
        Spawn s;
        if (ls >> s.x >> s.z >> s.yaw) out.push_back(s);
    }
    return out;
}
inline std::vector<Spawn> load_spawns(const char* path = "assets/banger/spawns.txt") {
    std::ifstream f(path);
    if (!f) return {};
    std::stringstream ss; ss << f.rdbuf();
    return parse_spawns(ss.str());
}
inline bool is_banger_dir(const std::string& dir) {
    const size_t s = dir.find_last_of("/\\");
    return dir.compare(s == std::string::npos ? 0 : s + 1, std::string::npos, "banger") == 0;
}

}  // namespace vibe::banger
