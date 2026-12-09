#pragma once
// HOME'S LEVEL AS THE GAME READS IT (places::home()): assets/world/home.places, then every shipped place package's own
// blocks (assets/places/<id>/place.pkg `places <file>`), packages by id. For the tests that ask what stands where:
// since 2026-12-09 a package's blocks - its outline, its claims, its ground - are in its own folder.
#include "engine/place_package.h"
#include "engine/world_places.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/beach.h"

#include <fstream>
#include <sstream>
#include <string>

namespace vibe::test {

inline std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
// The texts in the order given by `reversed` (false: the game's - home's file first, packages by id). `without`: package
// ids (with spaces) left out - the tests that compare with the rules as code had them, before a place was added as data.
inline std::string home_level_text(bool reversed = false, const std::string& without = "") {
    std::vector<std::string> parts{ read_text(VIBE_SOURCE_DIR "/assets/world/home.places") };
    for (const std::string& folder : place_package::folders(VIBE_SOURCE_DIR "/assets/places")) {
        place_package::Package p;
        if (!place_package::parse(read_text(folder + "/place.pkg"), p) || p.places.empty()) continue;
        if ((" " + without + " ").find(" " + p.id + " ") != std::string::npos) continue;
        parts.push_back(read_text(folder + "/" + p.places));
    }
    std::string all;
    if (reversed) for (size_t i = parts.size(); i-- > 0;) all += parts[i] + "\n";
    else for (const std::string& t : parts) all += t + "\n";
    return all;
}
// A registry with the outlines and ground rules that are code, as places::home() gives them.
inline void home_rules(places::Registry& R) {
    R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
    R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
    R.feature("quarry_pit", 1, [](float h, float x, float z) { return quarry::ground(h, x, z); });
    R.feature("beach_shore", 2, [](float h, float x, float z) { return beach::shore_ground(h, x, z); });
}

}  // namespace vibe::test
