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
    struct GroundStmt { uint32_t place; int line; float h, blend; std::vector<std::string> with; };
    std::vector<GroundStmt> grounds;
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
        } else if (word == "ground") {
            GroundStmt g{ uint32_t(places.size() - 1), ln, 0.0f, 0.0f, {} };
            std::string kind, kw;
            if (!(ls >> kind) || kind != "flat") return fail(error, ln, "ground flat <h> blend <m> [with <place> ...]");
            if (!(ls >> g.h >> kw >> g.blend) || kw != "blend" || !(g.blend > 0.0f)) return fail(error, ln, "ground flat <h> blend <m> (m > 0) [with <place> ...]");
            if (ls >> kw) {
                if (kw != "with") return fail(error, ln, "'" + kw + "' after the blend: with <place> ...");
                std::string id;
                while (ls >> id) g.with.push_back(id);
                if (g.with.empty()) return fail(error, ln, "with: a place's name is missing");
            }
            for (const GroundStmt& o : grounds) if (o.place == g.place) return fail(error, ln, "place " + p.id + ": a second ground");
            grounds.push_back(std::move(g));
        } else if (word == "at") {
            if (p.has_at) return fail(error, ln, "place " + p.id + ": a second 'at'");
            if (!(ls >> p.at.x >> p.at.y >> p.at.z)) return fail(error, ln, "at <x> <y> <z>");
            p.has_at = true;
        } else return fail(error, ln, "'" + word + "' is not understood");
        if (std::string rest; ls >> rest) return fail(error, ln, "'" + rest + "' after the end of the statement");
    }
    for (const Place& p : places) if (p.shape == Shape::None) return fail(error, ln, "place " + p.id + " has no shape");
    // the ground shapes, in the file's order
    std::vector<Stamp> stamps;
    for (const GroundStmt& g : grounds) {
        Stamp st;
        st.place = g.place; st.h = g.h; st.blend = g.blend;
        std::vector<const Place*> of{ &places[g.place] };
        for (const std::string& id : g.with) {
            const Place* w = nullptr;
            for (const Place& q : places) if (q.id == id) w = &q;
            if (!w) return fail(error, g.line, "ground ... with " + id + ": no such place");
            of.push_back(w);
        }
        glm::vec2 lo(1e30f), hi(-1e30f);
        for (const Place* q : of) {
            StampShape sh;
            if (q->shape == Shape::Disc) { sh.c = glm::vec2(q->a.x, q->a.y); sh.round = q->a.z; }
            else if (q->shape == Shape::Rect) {
                // (the middle and the half-sizes as the code's terraces worked them out)
                sh.c = glm::vec2(0.5f * (q->a.x + q->a.z), 0.5f * (q->a.y + q->a.w));
                sh.e = glm::vec2(0.5f * (q->a.z - q->a.x), 0.5f * (q->a.w - q->a.y));
            } else return fail(error, g.line, "place " + q->id + ": the ground needs a disc or a rect outline");
            const glm::vec2 r = sh.e + glm::vec2(sh.round + g.blend);
            lo = glm::min(lo, sh.c - r); hi = glm::max(hi, sh.c + r);
            st.shapes.push_back(sh);
        }
        st.box = glm::vec4(lo, hi);
        stamps.push_back(std::move(st));
    }
    if (stamps.size() > 60000) return fail(error, ln, "more ground shapes than this build indexes (60000)");
    stamps_ = std::move(stamps);
    index_stamps();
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

void Registry::index_stamps() {
    sg_.clear(); sg_nx_ = sg_nz_ = 0;
    if (stamps_.empty()) return;
    glm::vec2 lo(1e30f), hi(-1e30f);
    for (const Stamp& s : stamps_) { lo = glm::min(lo, glm::vec2(s.box.x, s.box.y)); hi = glm::max(hi, glm::vec2(s.box.z, s.box.w)); }
    sg_box_ = glm::vec4(lo, hi);
    sg_cell_ = (std::max)(128.0f, (std::max)(hi.x - lo.x, hi.y - lo.y) / 256.0f);
    sg_nx_ = int(std::floor((hi.x - lo.x) / sg_cell_)) + 1;
    sg_nz_ = int(std::floor((hi.y - lo.y) / sg_cell_)) + 1;
    sg_.assign(size_t(sg_nx_) * size_t(sg_nz_), {});
    for (size_t i = 0; i < stamps_.size(); ++i) {
        const glm::vec4 b = stamps_[i].box;
        const int x0 = int(std::floor((b.x - lo.x) / sg_cell_)), x1 = (std::min)(sg_nx_ - 1, int(std::floor((b.z - lo.x) / sg_cell_)));
        const int z0 = int(std::floor((b.y - lo.y) / sg_cell_)), z1 = (std::min)(sg_nz_ - 1, int(std::floor((b.w - lo.y) / sg_cell_)));
        for (int z = (std::max)(z0, 0); z <= z1; ++z)
            for (int x = (std::max)(x0, 0); x <= x1; ++x) sg_[size_t(z) * size_t(sg_nx_) + size_t(x)].push_back(uint16_t(i));
    }
}

// (shaders/world_map.glsl wm_stamps: the same lines - keep in step. One rule for every shape, so
//  "in step" is this one function, not one per place.)
float Registry::ground(float h, float x, float z) const {
    if (sg_.empty() || x < sg_box_.x || z < sg_box_.y || x > sg_box_.z || z > sg_box_.w) return h;
    const int cx = (std::min)(sg_nx_ - 1, int((x - sg_box_.x) / sg_cell_)), cz = (std::min)(sg_nz_ - 1, int((z - sg_box_.y) / sg_cell_));
    for (const uint16_t i : sg_[size_t(cz) * size_t(sg_nx_) + size_t(cx)]) {
        const Stamp& s = stamps_[i];
        if (x < s.box.x || z < s.box.y || x > s.box.z || z > s.box.w) continue;
        const glm::vec2 p(x, z);
        float o = 1e9f;
        for (const StampShape& sh : s.shapes)
            o = (std::min)(o, (std::max)(glm::length(glm::max(glm::abs(p - sh.c) - sh.e, glm::vec2(0.0f))) - sh.round, 0.0f));
        const float t = std::clamp((std::min)(o / s.blend, 1.0f), 0.0f, 1.0f);
        h = glm::mix(s.h, h, t * t * (3.0f - 2.0f * t));
    }
    return h;
}

int Registry::fill_gpu(GpuStamps& out, glm::vec2 near_xz) const {
    out = GpuStamps{};
    // which fit: all, or the nearest (by their boxes) - then in the file's order again
    std::vector<uint32_t> pick(stamps_.size());
    for (uint32_t i = 0; i < pick.size(); ++i) pick[i] = i;
    auto dist = [&](uint32_t i) {
        const glm::vec4 b = stamps_[i].box;
        return glm::distance(near_xz, glm::clamp(near_xz, glm::vec2(b.x, b.y), glm::vec2(b.z, b.w)));
    };
    std::stable_sort(pick.begin(), pick.end(), [&](uint32_t a, uint32_t b) { return dist(a) < dist(b); });
    size_t n = 0, ns = 0;
    while (n < pick.size() && n < size_t(kGpuStamps) && ns + stamps_[pick[n]].shapes.size() <= size_t(kGpuShapes)) ns += stamps_[pick[n++]].shapes.size();
    const int left = int(pick.size() - n);
    pick.resize(n);
    std::sort(pick.begin(), pick.end());
    int k = 0, sk = 0;
    for (const uint32_t i : pick) {
        const Stamp& s = stamps_[i];
        out.hb[k] = glm::vec4(s.h, s.blend, float(sk), float(s.shapes.size()));
        out.box[k] = s.box;
        for (const StampShape& sh : s.shapes) { out.shape[sk] = glm::vec4(sh.c, sh.e); out.round[sk] = glm::vec4(sh.round, 0.0f, 0.0f, 0.0f); ++sk; }
        ++k;
    }
    out.info.x = float(k);
    return left;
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
        // (the working directory is the project's; a test or a tool may run from the build folder)
        std::string path = "assets/world/home.places", err;
        for (const char* p : { "assets/world/home.places", "../assets/world/home.places",
#ifdef VIBE_ASSET_ROOT
                               VIBE_ASSET_ROOT "/assets/world/home.places",
#endif
                             })
            if (std::ifstream(p).good()) { path = p; break; }
        if (!R.load(path, &err))
            log::errorf("[places] %s - %s. NO hand-made place is kept clear and none has its ground: rocks on the station, the tower standing in a hillside.", path.c_str(), err.c_str());
        else
            log::infof("[places] %s: %zu places, %zu ground shapes", path.c_str(), R.all().size(), R.stamps().size());
    });
    return R;
}

}  // namespace vibe::places
