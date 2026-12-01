#pragma once
// THE LEVEL'S HAND-MADE PLACES, AS DATA (docs/ARCHITECTURE.md "A level is a file").
//
// The world is made of four things, in this order:
//   1. the FORMULA   - the planet's ground, woods and water by rule (code; the same everywhere)
//   2. the PLACES    - what somebody put there: a castle, a station, an airfield. Each is a block
//                      in the level's file (assets/world/<level>.places): where it is, its outline,
//                      and its CLAIMS - what it asks of the rules round it ("no rocks within 12 m")
//   3. the RULES     - procedural placement (rocks, trees, props, grass). A rule never names a
//                      place: it asks this registry "is something here that claims my layer?"
//   4. the CONTENT   - the models and their sidecar files, named by the place's block
//
// Before this, each rule carried its own list of the places to keep clear of (seven such lists,
// each naming the castle, the station, the airfield ... by constant): a new place meant editing
// every rule, a new rule meant listing every place. Now a place is added in ONE file and a rule
// asks ONE question. Queries go through a grid, so a thousand places cost what ten do.
//
// The file (one statement a line, '#' starts a comment, lengths in metres, home coordinates):
//   place <id>
//     shape disc <x> <z> <radius>
//     shape rect <x0> <z0> <x1> <z1>
//     shape code <name>            an outline still given by a function in code (code_shape)
//     clear <layer> <margin>       the rule <layer> keeps <margin> m clear of the outline
//     at <x> <y> <z>               where its content stands: its model's origin (x east, y up, z south)
// No engine types here: the logic is unit-tested (tests/test_world_places.cpp).

#include <glm/glm.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vibe::places {

enum class Shape { None, Disc, Rect, Code };

struct Claim { int layer = -1; float margin = 0.0f; };

struct Place {
    std::string id;
    Shape       shape = Shape::None;
    glm::vec4   a{0.0f};            // disc: x, z, radius; rect: x0, z0, x1, z1
    std::string code;               // Shape::Code: the outline's name
    std::vector<Claim> claims;
    bool        has_at = false;     // `at`: where its model stands
    glm::vec3   at{0.0f};
};

// "Is (x, z) within `reach` of the outline?" - for outlines not yet described in the file.
using CodeShape = std::function<bool(float x, float z, float reach)>;

class Registry {
public:
    // Reads the text of a level's file. False (and what was wrong, with its line) when a line
    // is not understood: nothing of the file is taken then - half a level is worse than none.
    bool parse(std::string_view text, std::string* error = nullptr);
    bool load(const std::string& path, std::string* error = nullptr);

    // An outline given in code (before or after parse; a place that names one not given blocks nothing).
    void code_shape(const std::string& name, CodeShape fn);

    // A layer's number for the queries (-1: no place claims that layer - nothing is ever blocked).
    int layer(std::string_view name) const;

    // Whether anything that claims `layer` lies within its margin + r of (x, z).
    bool blocked(int layer, float x, float z, float r = 0.0f) const;
    // ... and which (nullptr: nothing).
    const Place* blocking(int layer, float x, float z, float r = 0.0f) const;

    const std::vector<Place>& all() const { return places_; }
    const Place* find(std::string_view id) const;
    // Where a place's content stands (`at`); `fallback` when the level has no such place or it has no `at`.
    glm::vec3 origin(std::string_view id, glm::vec3 fallback) const;
    bool loaded() const { return loaded_; }

private:
    struct Entry { uint32_t place; float margin; };            // one claim of one place
    struct Layer {
        std::string name;
        std::vector<Entry> codes;                               // outlines in code: asked every time (few)
        std::vector<Entry> big;                                 // outlines too big for the grid: asked every time
        std::unordered_map<uint64_t, std::vector<Entry>> grid;  // cell -> the claims whose box (+ kReach) touches it
    };
    bool hit(const Entry& e, float x, float z, float r) const;
    void index();

    std::vector<Place> places_;
    std::vector<Layer> layers_;
    std::unordered_map<std::string, CodeShape> codes_;
    bool loaded_ = false;
};

// Home's places (assets/world/home.places), read at the first call; the outlines still in
// code (the airfield's, the quarry's) are given to it there. Any thread once it has returned.
const Registry& home();

}  // namespace vibe::places
