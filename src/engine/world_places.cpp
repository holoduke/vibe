#include "engine/world_places.h"

#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>

namespace vibe::places {

namespace {
constexpr float kCell = 64.0f;       // the grid's cell
constexpr float kReach = 64.0f;      // a query's r up to this is answered from one cell
constexpr int   kBigCells = 4096;    // an outline over this many cells is not put in the grid

uint64_t cell_key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }
int cell_of(float v) { return int(std::floor(v / kCell)); }

bool fail(std::string* error, int line, const std::string& what) {
    if (error) *error = "line " + std::to_string(line) + ": " + what;
    return false;
}
}  // namespace

bool Registry::parse(std::string_view text, std::string* error) {
    std::vector<Place> places;
    std::vector<std::string> layer_names;
    auto layer_id = [&](const std::string& n) {
        for (size_t i = 0; i < layer_names.size(); ++i) if (layer_names[i] == n) return int(i);
        layer_names.push_back(n);
        return int(layer_names.size()) - 1;
    };
    std::istringstream in{ std::string(text) };
    std::string line;
    int ln = 0;
    while (std::getline(in, line)) {
        ++ln;
        if (const size_t h = line.find('#'); h != std::string::npos) line.erase(h);
        std::istringstream ls(line);
        std::string word;
        if (!(ls >> word)) continue;
        if (word == "place") {
            Place p;
            if (!(ls >> p.id)) return fail(error, ln, "place: a name is missing");
            for (const Place& q : places) if (q.id == p.id) return fail(error, ln, "place " + p.id + ": there are two of that name");
            places.push_back(std::move(p));
            continue;
        }
        if (places.empty()) return fail(error, ln, "'" + word + "' before the first place");
        Place& p = places.back();
        if (word == "shape") {
            std::string kind;
            if (!(ls >> kind)) return fail(error, ln, "shape: disc, rect or code?");
            if (p.shape != Shape::None) return fail(error, ln, "place " + p.id + ": a second shape");
            if (kind == "disc") {
                if (!(ls >> p.a.x >> p.a.y >> p.a.z) || p.a.z < 0.0f) return fail(error, ln, "shape disc <x> <z> <radius>");
                p.shape = Shape::Disc;
            } else if (kind == "rect") {
                if (!(ls >> p.a.x >> p.a.y >> p.a.z >> p.a.w) || p.a.z < p.a.x || p.a.w < p.a.y) return fail(error, ln, "shape rect <x0> <z0> <x1> <z1>, x0 <= x1, z0 <= z1");
                p.shape = Shape::Rect;
            } else if (kind == "code") {
                if (!(ls >> p.code)) return fail(error, ln, "shape code <name>");
                p.shape = Shape::Code;
            } else return fail(error, ln, "shape '" + kind + "': disc, rect or code");
        } else if (word == "clear") {
            std::string layer;
            Claim c;
            if (!(ls >> layer >> c.margin)) return fail(error, ln, "clear <layer> <margin>");
            c.layer = layer_id(layer);
            p.claims.push_back(c);
        } else if (word == "at") {
            if (p.has_at) return fail(error, ln, "place " + p.id + ": a second 'at'");
            if (!(ls >> p.at.x >> p.at.y >> p.at.z)) return fail(error, ln, "at <x> <y> <z>");
            p.has_at = true;
        } else return fail(error, ln, "'" + word + "' is not understood");
        if (std::string rest; ls >> rest) return fail(error, ln, "'" + rest + "' after the end of the statement");
    }
    for (const Place& p : places) if (p.shape == Shape::None) return fail(error, ln, "place " + p.id + " has no shape");
    places_ = std::move(places);
    layers_.clear();
    layers_.resize(layer_names.size());
    for (size_t i = 0; i < layer_names.size(); ++i) layers_[i].name = layer_names[i];
    index();
    loaded_ = true;
    return true;
}

bool Registry::load(const std::string& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (error) *error = path + ": not there"; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    return parse(ss.str(), error);
}

void Registry::code_shape(const std::string& name, CodeShape fn) { codes_[name] = std::move(fn); }

void Registry::index() {
    for (Layer& L : layers_) { L.codes.clear(); L.big.clear(); L.grid.clear(); }
    for (uint32_t i = 0; i < places_.size(); ++i) {
        const Place& p = places_[i];
        for (const Claim& c : p.claims) {
            Layer& L = layers_[size_t(c.layer)];
            const Entry e{ i, c.margin };
            if (p.shape == Shape::Code) { L.codes.push_back(e); continue; }
            // the outline's box, grown by its margin and by the largest r one cell answers
            const float g = (std::max)(c.margin, 0.0f) + kReach;
            const float x0 = (p.shape == Shape::Disc ? p.a.x - p.a.z : p.a.x) - g, x1 = (p.shape == Shape::Disc ? p.a.x + p.a.z : p.a.z) + g;
            const float z0 = (p.shape == Shape::Disc ? p.a.y - p.a.z : p.a.y) - g, z1 = (p.shape == Shape::Disc ? p.a.y + p.a.z : p.a.w) + g;
            const int cx0 = cell_of(x0), cx1 = cell_of(x1), cz0 = cell_of(z0), cz1 = cell_of(z1);
            if (int64_t(cx1 - cx0 + 1) * int64_t(cz1 - cz0 + 1) > kBigCells) { L.big.push_back(e); continue; }
            for (int cz = cz0; cz <= cz1; ++cz)
                for (int cx = cx0; cx <= cx1; ++cx) L.grid[cell_key(cx, cz)].push_back(e);
        }
    }
}

int Registry::layer(std::string_view name) const {
    for (size_t i = 0; i < layers_.size(); ++i) if (layers_[i].name == name) return int(i);
    return -1;
}

const Place* Registry::find(std::string_view id) const {
    for (const Place& p : places_) if (p.id == id) return &p;
    return nullptr;
}

glm::vec3 Registry::origin(std::string_view id, glm::vec3 fallback) const {
    const Place* p = find(id);
    return p && p->has_at ? p->at : fallback;
}

// (the comparisons are written as the rules wrote them when the places were constants in code:
//  a rect is "x > x0 - margin - r && ...", a disc "distance < radius + margin + r" - so moving a
//  rule onto the registry moves nothing in the world)
bool Registry::hit(const Entry& e, float x, float z, float r) const {
    const Place& p = places_[e.place];
    switch (p.shape) {
    case Shape::Rect:
        return x > p.a.x - e.margin - r && x < p.a.z + e.margin + r && z > p.a.y - e.margin - r && z < p.a.w + e.margin + r;
    case Shape::Disc:
        return glm::distance(glm::vec2(x, z), glm::vec2(p.a.x, p.a.y)) < p.a.z + e.margin + r;
    case Shape::Code: {
        const auto it = codes_.find(p.code);
        return it != codes_.end() && it->second(x, z, e.margin + r);
    }
    default: return false;
    }
}

const Place* Registry::blocking(int layer, float x, float z, float r) const {
    if (layer < 0 || size_t(layer) >= layers_.size()) return nullptr;
    const Layer& L = layers_[size_t(layer)];
    for (const Entry& e : L.codes) if (hit(e, x, z, r)) return &places_[e.place];
    for (const Entry& e : L.big) if (hit(e, x, z, r)) return &places_[e.place];
    if (L.grid.empty()) return nullptr;
    if (r <= kReach) {
        const auto it = L.grid.find(cell_key(cell_of(x), cell_of(z)));
        if (it == L.grid.end()) return nullptr;
        for (const Entry& e : it->second) if (hit(e, x, z, r)) return &places_[e.place];
        return nullptr;
    }
    // (a reach larger than the grid answers from one cell: the cells it covers)
    const float g = r - kReach;
    for (int cz = cell_of(z - g); cz <= cell_of(z + g); ++cz)
        for (int cx = cell_of(x - g); cx <= cell_of(x + g); ++cx) {
            const auto it = L.grid.find(cell_key(cx, cz));
            if (it == L.grid.end()) continue;
            for (const Entry& e : it->second) if (hit(e, x, z, r)) return &places_[e.place];
        }
    return nullptr;
}

bool Registry::blocked(int layer, float x, float z, float r) const { return blocking(layer, x, z, r) != nullptr; }

const Registry& home() {
    static Registry R;
    static std::once_flag once;
    std::call_once(once, [] {
        // (outlines still in code: their plans are functions - engine/airfield.h, engine/quarry.h)
        R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
        R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
        const char* path = "assets/world/home.places";
        std::string err;
        if (!R.load(path, &err))
            log::errorf("[places] %s - %s. NO hand-made place is kept clear: rocks and props will stand on the station, the airfield, the castle.", path, err.c_str());
        else
            log::infof("[places] %s: %zu places", path, R.all().size());
    });
    return R;
}

}  // namespace vibe::places
