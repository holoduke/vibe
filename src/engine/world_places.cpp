#include "engine/world_places.h"

#include "engine/place_index.h"     // (VIBE_BENCH_PLACES: the made-up packages' spots)
#include "engine/place_package.h"
#include "engine/resource.h"

#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/beach.h"
#include "engine/log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_set>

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
    std::unordered_set<std::string> seen_ids;
    std::vector<std::string> layer_names;
    struct GroundStmt { uint32_t place; int line; int kind; float h, blend, h1; glm::vec2 a, b; float e0, e1; std::vector<std::string> with; glm::vec4 side{0.0f}; bool unseen = false; std::string feature; float rough = 0.0f; };
    // (`west 5` .. after a blend: that side's own distance; `rough 20`: the broken edge, world_places.h ground_rough)
    const auto side_words = [](std::istringstream& ls, GroundStmt& g, std::string& kw, bool& more) {
        more = bool(ls >> kw);
        while (more && (kw == "west" || kw == "east" || kw == "north" || kw == "south" || kw == "unseen" || kw == "rough")) {
            if (kw == "unseen") g.unseen = true;
            else if (kw == "rough") { if (!(ls >> g.rough) || !(g.rough >= 0.0f)) return false; }
            else {
                float m = 0.0f;
                if (!(ls >> m) || !(m > 0.0f)) return false;
                g.side[kw == "west" ? 0 : kw == "east" ? 1 : kw == "north" ? 2 : 3] = m;
            }
            more = bool(ls >> kw);
        }
        return true;
    };
    std::vector<std::string> tag_names;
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
            if (!seen_ids.insert(p.id).second) return fail(error, ln, "place " + p.id + ": there are two of that name");      // (a set: walking all before it was 12 million comparisons for 5 000 places)
            places.push_back(std::move(p));
            continue;
        }
        if (places.empty()) return fail(error, ln, "'" + word + "' before the first place");
        Place& p = places.back();
        if (word == "shape") {
            std::string kind;
            if (!(ls >> kind)) return fail(error, ln, "shape: disc, rect or code?");
            Shape sk = Shape::None;
            glm::vec4 sa(0.0f);
            if (kind == "disc") {
                if (!(ls >> sa.x >> sa.y >> sa.z) || sa.z < 0.0f) return fail(error, ln, "shape disc <x> <z> <radius>");
                sk = Shape::Disc;
            } else if (kind == "rect") {
                if (!(ls >> sa.x >> sa.y >> sa.z >> sa.w) || sa.z < sa.x || sa.w < sa.y) return fail(error, ln, "shape rect <x0> <z0> <x1> <z1>, x0 <= x1, z0 <= z1");
                sk = Shape::Rect;
            } else if (kind == "code") {
                if (!(ls >> p.code)) return fail(error, ln, "shape code <name>");
                sk = Shape::Code;
            } else return fail(error, ln, "shape '" + kind + "': disc, rect or code");
            if (p.shape == Shape::None) { p.shape = sk; p.a = sa; }
            else if (p.shape == Shape::Code || sk == Shape::Code) return fail(error, ln, "place " + p.id + ": an outline in code is the only one a place has");
            else p.more.emplace_back(sk, sa);
        } else if (word == "clear") {
            std::string layer;
            Claim c;
            if (!(ls >> layer >> c.margin)) return fail(error, ln, "clear <layer> <margin>");
            c.layer = layer_id(layer);
            p.claims.push_back(c);
        } else if (word == "ground") {
            GroundStmt g{ uint32_t(places.size() - 1), ln, Stamp::Flat, 0.0f, 1.0f, 0.0f, glm::vec2(0.0f), glm::vec2(0.0f), 0.0f, 0.0f, {} };
            std::string kind, kw, k2, k3, k4;
            if (!(ls >> kind)) return fail(error, ln, "ground flat | slope | sink ...");
            if (kind == "stored") {      // (a note, not a shape: the level's stored heights hold this place's ground - world_places.h)
                if (!(ls >> kw >> p.stored_blend) || kw != "blend" || !(p.stored_blend > 0.0f)) return fail(error, ln, "ground stored blend <m> (m > 0)");
                if (std::string rest; ls >> rest) return fail(error, ln, "'" + rest + "' after the end of the statement");
                continue;
            }
            if (kind == "flat") {
                if (!(ls >> g.h >> kw >> g.blend) || kw != "blend" || !(g.blend > 0.0f)) return fail(error, ln, "ground flat <h> blend <m> (m > 0) [with <place> ...]");
            } else if (kind == "slope") {
                g.kind = Stamp::Slope;
                if (!(ls >> g.h >> kw >> g.a.x >> g.a.y >> k2 >> g.h1 >> k3 >> g.b.x >> g.b.y >> k4 >> g.blend) || kw != "at" || k2 != "to" || k3 != "at" || k4 != "blend" ||
                    !(g.blend > 0.0f) || g.a == g.b)
                    return fail(error, ln, "ground slope <h0> at <x0> <z0> to <h1> at <x1> <z1> blend <m> (two different points, m > 0)");
            } else if (kind == "sink") {
                g.kind = Stamp::Sink;
                if (!(ls >> g.h >> kw >> g.e0 >> g.e1) || kw != "feather" || !(g.e0 < g.e1) || g.e1 > 0.0f) return fail(error, ln, "ground sink <d> feather <e0> <e1> (e0 < e1 <= 0: metres from the edge, inside)");
            } else if (kind == "feature") {
                g.kind = Stamp::Feature;
                if (!(ls >> g.feature)) return fail(error, ln, "ground feature <name>");
            } else return fail(error, ln, "ground '" + kind + "': flat, slope, sink or feature");
            bool more = false;
            if (!side_words(ls, g, kw, more)) return fail(error, ln, "west | east | north | south <m> (m > 0), rough <m> (m >= 0)");
            if ((g.side != glm::vec4(0.0f)) && g.kind != Stamp::Flat) return fail(error, ln, "a side's own blend: for `ground flat` only");
            if (g.rough > 0.0f && (g.kind != Stamp::Flat && g.kind != Stamp::Slope)) return fail(error, ln, "rough: for `ground flat` and `ground slope` only");
            if (g.rough > 0.0f && g.side != glm::vec4(0.0f)) return fail(error, ln, "rough and a side's own blend: one or the other");
            if (more) {
                if (kw != "with") return fail(error, ln, "'" + kw + "' after the blend: with <place> ...");
                std::string id;
                while (ls >> id) g.with.push_back(id);
                if (g.with.empty()) return fail(error, ln, "with: a place's name is missing");
            }
            for (const GroundStmt& o : grounds) if (o.place == g.place && o.kind != Stamp::Woods) return fail(error, ln, "place " + p.id + ": a second ground");
            grounds.push_back(std::move(g));
        } else if (word == "woods") {
            GroundStmt g{ uint32_t(places.size() - 1), ln, Stamp::Woods, 0.0f, 1.0f, 0.0f, glm::vec2(0.0f), glm::vec2(0.0f), 0.0f, 0.0f, {} };
            std::string kw;
            bool more = false;
            if (!(ls >> g.h >> g.blend) || g.h < 0.0f || !(g.blend > g.h)) return fail(error, ln, "woods <d0> <d1> (0 <= d0 < d1)");
            if (!side_words(ls, g, kw, more) || g.unseen || g.rough > 0.0f || (more && kw != "with")) return fail(error, ln, "woods <d0> <d1> [west | east | north | south <m> ...] [with <place> ...]");
            if (more) {
                std::string id;
                while (ls >> id) g.with.push_back(id);
                if (g.with.empty()) return fail(error, ln, "with: a place's name is missing");
            }
            for (const GroundStmt& o : grounds) if (o.place == g.place && o.kind == Stamp::Woods) return fail(error, ln, "place " + p.id + ": a second woods");
            grounds.push_back(std::move(g));
            continue;
        } else if (word == "tag") {
            std::string t;
            if (!(ls >> t)) return fail(error, ln, "tag <word>");
            size_t ti = 0;
            while (ti < tag_names.size() && tag_names[ti] != t) ++ti;
            if (ti == tag_names.size()) { if (ti >= 32) return fail(error, ln, "more tags than a level may have (32)"); tag_names.push_back(t); }
            p.tags |= 1u << ti;
        } else if (word == "order") {
            if (p.has_order) return fail(error, ln, "place " + p.id + ": a second 'order'");
            if (!(ls >> p.order)) return fail(error, ln, "order <whole number>");
            p.has_order = true;
        } else if (word == "at") {
            if (p.has_at) return fail(error, ln, "place " + p.id + ": a second 'at'");
            std::string ys;
            if (!(ls >> p.at.x >> ys >> p.at.z)) return fail(error, ln, "at <x> <y> <z>");
            if (ys == "stored") { p.at_stored = true; p.at.y = 0.0f; }      // (the stored heights' ground there: the engine reads it)
            else { char* end = nullptr; p.at.y = std::strtof(ys.c_str(), &end); if (end == ys.c_str() || *end) return fail(error, ln, "at <x> <y> <z> (or: at <x> stored <z>)"); }
            p.has_at = true;
        } else return fail(error, ln, "'" + word + "' is not understood");
        if (std::string rest; ls >> rest) return fail(error, ln, "'" + rest + "' after the end of the statement");
    }
    for (const Place& p : places) if (p.shape == Shape::None) return fail(error, ln, "place " + p.id + " has no shape");
    // THE GROUND SHAPES, BY THEIR PLACES' `order` (lower first; the same key: as written). A shape is laid over what the
    // shapes before it made, so the sequence is part of the level - and with the key it no longer hangs on which file a
    // block stands in or where: a package's blocks, in its own file, are laid where their key says.
    std::stable_sort(grounds.begin(), grounds.end(), [&](const GroundStmt& a, const GroundStmt& b) { return places[a.place].order < places[b.place].order; });
    std::vector<Stamp> stamps;
    for (const GroundStmt& g : grounds) {
        Stamp st;
        st.place = g.place; st.h = g.h; st.blend = g.blend;
        st.kind = g.kind; st.h1 = g.h1; st.a = g.a; st.b = g.b; st.e0 = g.e0; st.e1 = g.e1;
        st.tags = places[g.place].tags;
        st.unseen = g.unseen;
        st.feature = g.feature;
        st.rough = g.rough;
        // (a side without its own distance has the blend's)
        if (g.side != glm::vec4(0.0f)) for (int q = 0; q < 4; ++q) st.side[q] = g.side[q] > 0.0f ? g.side[q] : g.blend;
        std::vector<const Place*> of{ &places[g.place] };
        for (const std::string& id : g.with) {
            const Place* w = nullptr;
            for (const Place& q : places) if (q.id == id) w = &q;
            if (!w) return fail(error, g.line, "ground ... with " + id + ": no such place");
            of.push_back(w);
        }
        glm::vec2 lo(1e30f), hi(-1e30f);
        float grow = (g.kind == Stamp::Sink || g.kind == Stamp::Feature) ? 0.0f : g.blend;      // (a sink and a feature change nothing outside their outline)
        if (g.rough > 0.0f) grow = g.rough + 1.4f * g.blend;      // (the broken edge: the level up to `rough` out, then up to 1.4 blends)
        for (int q = 0; q < 4; ++q) grow = (std::max)(grow, st.side[q]);
        for (const Place* q : of) {
            std::vector<std::pair<Shape, glm::vec4>> outs{ { q->shape, q->a } };
            outs.insert(outs.end(), q->more.begin(), q->more.end());
            for (const auto& o : outs) {
                StampShape sh;
                if (o.first == Shape::Disc) { sh.c = glm::vec2(o.second.x, o.second.y); sh.round = o.second.z; }
                else if (o.first == Shape::Rect) {
                    // (the middle and the half-sizes as the code's terraces worked them out)
                    sh.c = glm::vec2(0.5f * (o.second.x + o.second.z), 0.5f * (o.second.y + o.second.w));
                    sh.e = glm::vec2(0.5f * (o.second.z - o.second.x), 0.5f * (o.second.w - o.second.y));
                } else return fail(error, g.line, "place " + q->id + ": the ground needs a disc or a rect outline");
                const glm::vec2 r = sh.e + glm::vec2(sh.round + grow);
                lo = glm::min(lo, sh.c - r); hi = glm::max(hi, sh.c + r);
                st.shapes.push_back(sh);
            }
        }
        if (st.side != glm::vec4(0.0f)) for (const StampShape& sh : st.shapes) if (sh.round > 0.0f) return fail(error, g.line, "a side's own blend: for rect outlines only");
        st.box = glm::vec4(lo, hi);
        stamps.push_back(std::move(st));
    }
    if (stamps.size() > 60000) return fail(error, ln, "more ground shapes than this build indexes (60000)");
    stamps_ = std::move(stamps);
    tag_names_ = std::move(tag_names);
    resolve_features();
    index_stamps();
    places_ = std::move(places);
    by_id_.clear();
    by_id_.reserve(places_.size());
    for (uint32_t i = 0; i < places_.size(); ++i) by_id_.emplace(places_[i].id, i);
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

void Registry::feature(const std::string& name, int shader_number, FeatureRule fn) {
    for (Feat& f : features_) if (f.name == name) { f.number = shader_number; f.fn = std::move(fn); resolve_features(); return; }
    features_.push_back({ name, shader_number, std::move(fn) });
    resolve_features();
}

void Registry::resolve_features() {
    for (Stamp& s : stamps_) {
        s.feature_at = -1;
        if (s.kind != Stamp::Feature) continue;
        for (size_t i = 0; i < features_.size(); ++i) if (features_[i].name == s.feature) s.feature_at = int(i);
    }
}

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
            float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
            const auto grow = [&](Shape k, const glm::vec4& a) {
                x0 = (std::min)(x0, (k == Shape::Disc ? a.x - a.z : a.x) - g); x1 = (std::max)(x1, (k == Shape::Disc ? a.x + a.z : a.z) + g);
                z0 = (std::min)(z0, (k == Shape::Disc ? a.y - a.z : a.y) - g); z1 = (std::max)(z1, (k == Shape::Disc ? a.y + a.z : a.w) + g);
            };
            grow(p.shape, p.a);
            for (const auto& m : p.more) grow(m.first, m.second);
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
            for (int x = (std::max)(x0, 0); x <= x1; ++x) sg_[size_t(z) * size_t(sg_nx_) + size_t(x)].push_back(uint32_t(i));
    }
}

// How far outside a shape's outlines p lies, in blends (0 on them, 1 where the blend ends): by
// the blend all round, or by each side's own distance.
static float out_of(const Stamp& s, const glm::vec2& p) {
    float o = 1e9f;
    if (s.side == glm::vec4(0.0f)) {
        for (const StampShape& sh : s.shapes)
            o = (std::min)(o, (std::max)(glm::length(glm::max(glm::abs(p - sh.c) - sh.e, glm::vec2(0.0f))) - sh.round, 0.0f));
        if (s.rough > 0.0f && s.kind != Stamp::Woods) {      // (the broken edge: world_places.h ground_rough)
            const glm::vec2 n = ground_rough(p);
            return (std::max)(o - s.rough * n.x, 0.0f) / (s.blend * (0.6f + 0.8f * n.y));
        }
        return o / s.blend;
    }
    for (const StampShape& sh : s.shapes) {
        const glm::vec2 q = glm::max(glm::abs(p - sh.c) - sh.e, glm::vec2(0.0f));
        const float dx = q.x / (p.x > sh.c.x ? s.side[1] : s.side[0]), dz = q.y / (p.y > sh.c.y ? s.side[3] : s.side[2]);
        o = (std::min)(o, std::sqrt(dx * dx + dz * dz));
    }
    return o;
}

// (shaders/world_map.glsl wm_stamps: the same lines - keep in step. One rule for every shape, so
//  "in step" is this one function, not one per place.)
float Registry::ground(float h, float x, float z, uint32_t skip, uint32_t only, bool drawn) const {
    if (sg_.empty() || x < sg_box_.x || z < sg_box_.y || x > sg_box_.z || z > sg_box_.w) return h;
    const int cx = (std::min)(sg_nx_ - 1, int((x - sg_box_.x) / sg_cell_)), cz = (std::min)(sg_nz_ - 1, int((z - sg_box_.y) / sg_cell_));
    for (const uint32_t i : sg_[size_t(cz) * size_t(sg_nx_) + size_t(cx)]) {
        const Stamp& s = stamps_[i];
        if (x < s.box.x || z < s.box.y || x > s.box.z || z > s.box.w) continue;
        if (s.kind == Stamp::Woods || (s.tags & skip) != 0u || (only != 0u && (s.tags & only) == 0u) || (drawn && s.unseen)) continue;
        const glm::vec2 p(x, z);
        if (s.kind == Stamp::Feature) {
            if (s.feature_at >= 0) h = features_[size_t(s.feature_at)].fn(h, x, z);
            continue;
        }
        if (s.kind == Stamp::Sink) {
            // (metres to the nearest outline's edge, negative inside: the deepest inside of all)
            float sd = 1e9f;
            for (const StampShape& sh : s.shapes) {
                const glm::vec2 q = glm::abs(p - sh.c) - sh.e;
                const float m = (std::max)(q.x, q.y);
                sd = (std::min)(sd, (m > 0.0f ? glm::length(glm::max(q, glm::vec2(0.0f))) : m) - sh.round);
            }
            const float t = std::clamp((sd - s.e0) / (s.e1 - s.e0), 0.0f, 1.0f);
            h -= s.h * (1.0f - t * t * (3.0f - 2.0f * t));
            continue;
        }
        const float t = std::clamp((std::min)(out_of(s, p), 1.0f), 0.0f, 1.0f);
        float lv = s.h;
        if (s.kind == Stamp::Slope) {
            const glm::vec2 ab = s.b - s.a;
            lv = s.h + (s.h1 - s.h) * std::clamp(glm::dot(p - s.a, ab) / glm::dot(ab, ab), 0.0f, 1.0f);
        }
        h = glm::mix(lv, h, t * t * (3.0f - 2.0f * t));
    }
    return h;
}

// (shaders/world_map.glsl wm_level_woods: the same lines - keep in step)
float Registry::woods(float x, float z) const {
    if (sg_.empty() || x < sg_box_.x || z < sg_box_.y || x > sg_box_.z || z > sg_box_.w) return 1.0f;
    const int cx = (std::min)(sg_nx_ - 1, int((x - sg_box_.x) / sg_cell_)), cz = (std::min)(sg_nz_ - 1, int((z - sg_box_.y) / sg_cell_));
    float w = 1.0f;
    for (const uint32_t i : sg_[size_t(cz) * size_t(sg_nx_) + size_t(cx)]) {
        const Stamp& s = stamps_[i];
        if (s.kind != Stamp::Woods || x < s.box.x || z < s.box.y || x > s.box.z || z > s.box.w) continue;
        const float k0 = s.h / s.blend;
        const float t = std::clamp(((std::min)(out_of(s, glm::vec2(x, z)), 1.0f) - k0) / (1.0f - k0), 0.0f, 1.0f);
        w *= t * t * (3.0f - 2.0f * t);
    }
    return w;
}

uint32_t Registry::tag(std::string_view name) const {

    for (size_t i = 0; i < tag_names_.size(); ++i) if (tag_names_[i] == name) return 1u << i;
    return 0u;
}

// ---- THE SHADER'S COPY: the shapes by cell round the camera (world_places.h GpuGround) ----
namespace {
// (a cell's number: floor(position / size), the sizes powers of two - exact in floats, the shader's line)
inline int gg_cell_of(float x, float inv) { return int(std::floor(x * inv)); }
inline int gg_snap(int c) { return int(std::floor(float(c) / float(kGgSnap) + 0.5f)) * kGgSnap - kGgWin / 2; }
}  // namespace

void GpuGround::pack(void* to) const {
    unsigned char* p = static_cast<unsigned char*>(to);
    std::memcpy(p, org, sizeof(org)); std::memcpy(p + sizeof(org), lvl, sizeof(lvl));
    if (cell.size() * 4 == kCellBytes) std::memcpy(p + kHeadBytes, cell.data(), kCellBytes);
    else std::memset(p + kHeadBytes, 0, kCellBytes);
    if (!v.empty()) std::memcpy(p + kHeadBytes + kCellBytes, v.data(), v.size() * 16);
}

bool Registry::gpu_grid_stale(const GpuGround& g, glm::vec2 cam) const {
    if (g.of != this) return true;
    cam -= g.o_m();      // (from the windows' own origin)
    for (int l = 0; l < kGgLevels; ++l) {
        const float inv = 1.0f / kGgCell[l];
        const int dx = gg_cell_of(cam.x, inv) - (g.org[l].x + kGgWin / 2), dz = gg_cell_of(cam.y, inv) - (g.org[l].y + kGgWin / 2);
        if (std::abs(dx) > kGgHold || std::abs(dz) > kGgHold) return true;
    }
    return false;
}

void Registry::fill_gpu_grid(GpuGround& g, glm::vec2 cam, size_t max_v, glm::ivec2 o) const {
    const size_t kCells = size_t(kGgWin) * size_t(kGgWin);
    // (everything below is counted from the windows' origin O - world_places.h GpuGround; O is a whole number of coarse
    //  cells, so a cell's number from O is its number in home coordinates less O's, and taking O off a float is exact)
    const glm::vec2 O = glm::vec2(o) * kGgCell[kGgLevels - 1];
    const glm::vec4 O4(O, O);
    cam -= O;
    g.of = this;
    g.shapes = g.dropped = g.left_out = 0;
    for (int l = 0; l < kGgLevels; ++l) {
        const float inv = 1.0f / kGgCell[l];
        g.org[l] = glm::ivec4(gg_snap(gg_cell_of(cam.x, inv)), gg_snap(gg_cell_of(cam.y, inv)), o.x, o.y);
        g.lvl[l] = glm::vec4(inv, l == 0 ? 1.0f : 0.0f, l == 0 ? 0.0f : 1.0f, 0.0f);      // (yzw: chart -> local; here the identity - set_frame gives another chart's)
    }
    // WHICH SHAPES: those whose box touches the widest window, found through the registry's grid; in the laying order.
    std::vector<uint32_t> cand;
    if (!sg_.empty()) {
        glm::vec2 lo(1e30f), hi(-1e30f);
        for (int l = 0; l < kGgLevels; ++l) {
            lo = glm::min(lo, glm::vec2(g.org[l]) * kGgCell[l]);
            hi = glm::max(hi, glm::vec2(g.org[l] + kGgWin) * kGgCell[l]);
        }
        lo += O; hi += O;      // (the registry's own grid is in home coordinates)
        const int x0 = (std::max)(0, int(std::floor((lo.x - sg_box_.x) / sg_cell_))), x1 = (std::min)(sg_nx_ - 1, int(std::floor((hi.x - sg_box_.x) / sg_cell_)));
        const int z0 = (std::max)(0, int(std::floor((lo.y - sg_box_.y) / sg_cell_))), z1 = (std::min)(sg_nz_ - 1, int(std::floor((hi.y - sg_box_.y) / sg_cell_)));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x)
                for (const uint32_t i : sg_[size_t(z) * size_t(sg_nx_) + size_t(x)])
                    if (!stamps_[i].unseen) cand.push_back(i);
        std::sort(cand.begin(), cand.end());
        cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
    }
    // (the cells of level l a box touches, cut to the window: x0, z0, x1, z1 - nothing when x1 < x0)
    const auto span = [&](const glm::vec4& hb, int l) {
        const glm::vec4 b = hb - O4;
        const float inv = 1.0f / kGgCell[l];
        return glm::ivec4((std::max)(gg_cell_of(b.x, inv) - g.org[l].x, 0), (std::max)(gg_cell_of(b.y, inv) - g.org[l].y, 0),
                          (std::min)(gg_cell_of(b.z, inv) - g.org[l].x, kGgWin - 1), (std::min)(gg_cell_of(b.w, inv) - g.org[l].y, kGgWin - 1));
    };
    for (int levels = kGgLevels; ; --levels) {      // (all windows; when that does not fit the buffer, without the coarse one; then nothing)
        g.cell.assign(size_t(kGgLevels) * kCells, 0u);
        g.v.clear();
        g.shapes = g.dropped = 0;
        g.left_out = kGgLevels - levels;
        for (int l = levels; l < kGgLevels; ++l) g.lvl[l].x = 0.0f;
        if (levels == 0) return;
        // 1. how many shapes a cell
        std::vector<uint32_t> used;          // the shapes that reach a window that is kept
        size_t rec = 0;
        for (const uint32_t i : cand) {
            bool any = false;
            for (int l = 0; l < levels; ++l) {
                const glm::ivec4 s = span(stamps_[i].box, l);
                if (s.z < s.x || s.w < s.y) continue;
                any = true;
                for (int z = s.y; z <= s.w; ++z)
                    for (int x = s.x; x <= s.z; ++x) ++g.cell[size_t(l) * kCells + size_t(z) * kGgWin + size_t(x)];
            }
            if (any) { used.push_back(i); rec += 4 + 2 * stamps_[i].shapes.size(); }
        }
        // 2. each cell's run in the list (a float an entry), the records after the lists
        size_t entries = 0;
        for (uint32_t& c : g.cell) {
            const uint32_t n = (std::min)(c, uint32_t(kGgCellMost));
            g.dropped += int(c - n);
            c = uint32_t(entries) << 8;           // (the count is put back as the entries are written)
            entries += n;
        }
        const size_t lists = (entries + 3) / 4;
        if (lists + rec > max_v || lists + rec >= (size_t(1) << 22)) continue;      // (a cell's word has 24 bits for the entry's place)
        g.v.assign(lists + rec, glm::vec4(0.0f));
        // 3. the records, and each into the lists of the cells its box touches
        size_t at = lists;
        for (const uint32_t i : used) {
            const Stamp& s = stamps_[i];
            const size_t b = at;
            g.v[b] = s.box - O4;
            g.v[b + 1] = glm::vec4(s.h, s.blend, float(b + 4), float(s.shapes.size()));
            glm::vec4 p0(0.0f), p1(0.0f);
            if (s.kind == Stamp::Slope) {
                const glm::vec2 ab = s.b - s.a;
                p0 = glm::vec4(1.0f, s.h1, s.a.x - O.x, s.a.y - O.y);
                p1 = glm::vec4(ab, 1.0f / glm::dot(ab, ab), 0.0f);
            } else if (s.kind == Stamp::Sink) p0 = glm::vec4(2.0f, s.e0, s.e1, 0.0f);
            else if (s.kind == Stamp::Feature) p0 = glm::vec4(4.0f, s.feature_at >= 0 ? float(features_[size_t(s.feature_at)].number) : 0.0f, 0.0f, 0.0f);
            else if (s.kind == Stamp::Woods) {
                p0 = glm::vec4(3.0f, s.h / s.blend, 0.0f, 0.0f);
                p1 = glm::vec4(1.0f) / (s.side == glm::vec4(0.0f) ? glm::vec4(s.blend) : s.side);
            } else if (s.kind == Stamp::Flat && s.side != glm::vec4(0.0f))      // (2026-12-08: the shader had no sides - it drew such a
                p1 = glm::vec4(1.0f) / s.side;                                   //  plot's blend at `blend` all round where the CPU stood on the side's own)
            g.v[b + 2] = p0; g.v[b + 3] = p1;
            at += 4;
            for (const StampShape& sh : s.shapes) { g.v[at] = glm::vec4(sh.c - O, sh.e); g.v[at + 1] = glm::vec4(sh.round, s.rough, 0.0f, 0.0f); at += 2; }
            for (int l = 0; l < levels; ++l) {
                const glm::ivec4 sp = span(s.box, l);
                for (int z = sp.y; z <= sp.w; ++z)
                    for (int x = sp.x; x <= sp.z; ++x) {
                        uint32_t& c = g.cell[size_t(l) * kCells + size_t(z) * kGgWin + size_t(x)];
                        const uint32_t n = c & 255u;
                        if (n >= uint32_t(kGgCellMost)) continue;
                        const size_t e = size_t(c >> 8) + n;
                        g.v[e >> 2][int(e & 3)] = float(b);
                        ++c;
                    }
            }
            ++g.shapes;
        }
        return;
    }
}

namespace {
// (the shader's wm_gs_cell: the cell's word at a point - the fine window's when the point is in it, else the coarse one's)
uint32_t gg_word(const GpuGround& g, glm::vec2 wp) {
    if (g.cell.empty()) return 0u;
    for (int l = 0; l < kGgLevels; ++l) {
        const glm::ivec2 c = glm::ivec2(glm::floor(wp * g.lvl[l].x)) - glm::ivec2(g.org[l]);
        if (c.x < 0 || c.y < 0 || c.x >= kGgWin || c.y >= kGgWin) continue;
        return g.cell[(size_t(l) * kGgWin + size_t(c.y)) * kGgWin + size_t(c.x)];
    }
    return 0u;
}
}  // namespace

// (shaders/world_map.glsl wm_stamps, line by line over the buffer's words)
float Registry::ground_gpu(const GpuGround& g, float h, float x, float z) const { return ground_gpu_l(g, h, glm::vec2(x, z) - g.o_m()); }
float Registry::woods_gpu(const GpuGround& g, float x, float z) const { return woods_gpu_l(g, glm::vec2(x, z) - g.o_m()); }
// (wm_stamps_l: wp is counted from the windows' origin)
float Registry::ground_gpu_l(const GpuGround& g, float h, glm::vec2 wp) const {
    const glm::vec2 O = g.o_m();
    const uint32_t cw = gg_word(g, wp), n = cw & 255u, f = cw >> 8;
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t e = f + k;
        const int i = int(g.v[e >> 2][int(e & 3u)]);
        const glm::vec4 b = g.v[size_t(i)];
        if (wp.x < b.x || wp.y < b.y || wp.x > b.z || wp.y > b.w) continue;
        const glm::vec4 hb = g.v[size_t(i) + 1], p0 = g.v[size_t(i) + 2];
        if (p0.x > 3.5f) {
            const int num = int(p0.y + 0.5f);
            for (const Feat& ft : features_) if (ft.number == num) { h = ft.fn(h, wp.x + O.x, wp.y + O.y); break; }
            continue;
        }
        if (p0.x > 2.5f) continue;
        const int s0 = int(hb.z), s1 = s0 + 2 * int(hb.w);
        if (p0.x > 1.5f) {
            float sd = 1e9f;
            for (int s = s0; s < s1; s += 2) {
                const glm::vec4 sh = g.v[size_t(s)];
                const glm::vec2 q = glm::abs(wp - glm::vec2(sh.x, sh.y)) - glm::vec2(sh.z, sh.w);
                const float m = (std::max)(q.x, q.y);
                sd = (std::min)(sd, (m > 0.0f ? glm::length(glm::max(q, glm::vec2(0.0f))) : m) - g.v[size_t(s) + 1].x);
            }
            const float ts = std::clamp((sd - p0.y) / (p0.z - p0.y), 0.0f, 1.0f);
            h -= hb.x * (1.0f - ts * ts * (3.0f - 2.0f * ts));
            continue;
        }
        float o = 1e9f, t;
        const glm::vec4 p1 = g.v[size_t(i) + 3];
        if (p0.x < 0.5f && p1.x > 0.0f) {
            for (int s = s0; s < s1; s += 2) {
                const glm::vec4 sh = g.v[size_t(s)];
                const glm::vec2 q = glm::max(glm::abs(wp - glm::vec2(sh.x, sh.y)) - glm::vec2(sh.z, sh.w), glm::vec2(0.0f));
                o = (std::min)(o, glm::length(q * glm::vec2(wp.x > sh.x ? p1.y : p1.x, wp.y > sh.y ? p1.w : p1.z)));
            }
            t = std::clamp(o, 0.0f, 1.0f);
        } else {
            for (int s = s0; s < s1; s += 2) {
                const glm::vec4 sh = g.v[size_t(s)];
                o = (std::min)(o, (std::max)(glm::length(glm::max(glm::abs(wp - glm::vec2(sh.x, sh.y)) - glm::vec2(sh.z, sh.w), glm::vec2(0.0f))) - g.v[size_t(s) + 1].x, 0.0f));
            }
            const float rough = g.v[size_t(s0) + 1].y;
            if (rough > 0.0f) {
                const glm::vec2 nz = ground_rough(wp + O);
                t = std::clamp((std::max)(o - rough * nz.x, 0.0f) / (hb.y * (0.6f + 0.8f * nz.y)), 0.0f, 1.0f);
            } else t = std::clamp((std::min)(o / hb.y, 1.0f), 0.0f, 1.0f);
        }
        float lv = hb.x;
        if (p0.x > 0.5f) lv = hb.x + (p0.y - hb.x) * std::clamp(glm::dot(wp - glm::vec2(p0.z, p0.w), glm::vec2(p1.x, p1.y)) * p1.z, 0.0f, 1.0f);
        h = glm::mix(lv, h, t * t * (3.0f - 2.0f * t));
    }
    return h;
}

// (shaders/world_map.glsl wm_level_woods, line by line)
float Registry::woods_gpu_l(const GpuGround& g, glm::vec2 wp) const {
    const uint32_t cw = gg_word(g, wp), n = cw & 255u, f = cw >> 8;
    float w = 1.0f;
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t e = f + k;
        const int i = int(g.v[e >> 2][int(e & 3u)]);
        const glm::vec4 b = g.v[size_t(i)];
        if (wp.x < b.x || wp.y < b.y || wp.x > b.z || wp.y > b.w) continue;
        const glm::vec4 p0 = g.v[size_t(i) + 2];
        if (p0.x < 2.5f || p0.x > 3.5f) continue;
        const glm::vec4 hb = g.v[size_t(i) + 1], p1 = g.v[size_t(i) + 3];
        float o = 1e9f;
        const int s0 = int(hb.z), s1 = s0 + 2 * int(hb.w);
        for (int s = s0; s < s1; s += 2) {
            const glm::vec4 sh = g.v[size_t(s)];
            const float rd = g.v[size_t(s) + 1].x;
            if (rd > 0.0f) o = (std::min)(o, (std::max)(glm::length(glm::max(glm::abs(wp - glm::vec2(sh.x, sh.y)) - glm::vec2(sh.z, sh.w), glm::vec2(0.0f))) - rd, 0.0f) * p1.x);
            else {
                const glm::vec2 q = glm::max(glm::abs(wp - glm::vec2(sh.x, sh.y)) - glm::vec2(sh.z, sh.w), glm::vec2(0.0f));
                o = (std::min)(o, glm::length(q * glm::vec2(wp.x > sh.x ? p1.y : p1.x, wp.y > sh.y ? p1.w : p1.z)));
            }
        }
        const float t = std::clamp(((std::min)(o, 1.0f) - p0.y) / (1.0f - p0.y), 0.0f, 1.0f);
        w *= t * t * (3.0f - 2.0f * t);
    }
    return w;
}

int Registry::layer(std::string_view name) const {

    for (size_t i = 0; i < layers_.size(); ++i) if (layers_[i].name == name) return int(i);
    return -1;
}

const Place* Registry::find(std::string_view id) const {
    const auto it = by_id_.find(std::string(id));
    return it == by_id_.end() ? nullptr : &places_[it->second];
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
    const auto one = [&](Shape k, const glm::vec4& a) {
        if (k == Shape::Rect) return x > a.x - e.margin - r && x < a.z + e.margin + r && z > a.y - e.margin - r && z < a.w + e.margin + r;
        return k == Shape::Disc && glm::distance(glm::vec2(x, z), glm::vec2(a.x, a.y)) < a.z + e.margin + r;
    };
    for (const auto& m : p.more) if (one(m.first, m.second)) return true;
    switch (p.shape) {
    case Shape::Rect:
    case Shape::Disc:
        return one(p.shape, p.a);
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

namespace {
// HOME'S REGISTRY CAN BE SWAPPED (2026-12-09, step F): home() answers with the one that stands now. A package that
// arrives while the game runs (home_add) makes a new registry from the whole level's text with its blocks and puts it
// in place; the one before stays alive - a thread in the middle of a query still reads it - and is never freed (a
// few kilobytes an arrival).
std::atomic<const Registry*> g_home{ nullptr };
std::string g_home_text;
std::mutex g_home_m;
void home_rules(Registry& R) {
    // (outlines still in code: their plans are functions - engine/airfield.h, engine/quarry.h)
    R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
    R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
    // (ground features: rules of their own, named by the file - `ground feature quarry_pit`;
    //  the number is the shader's: shaders/world_map.glsl wm_stamps)
    R.feature("quarry_pit", 1, [](float h, float x, float z) { return quarry::ground(h, x, z); });
    R.feature("beach_shore", 2, [](float h, float x, float z) { return beach::shore_ground(h, x, z); });      // (Shoreside beach's bed curving away into the deep: engine/beach.h)
}
}  // namespace

Prepared::~Prepared() { delete reg; }
bool home_prepare(const std::string& text, Prepared& out) {
    home();
    {
        std::lock_guard<std::mutex> lk(g_home_m);
        out.base = g_home_text.size();
        out.all = g_home_text + "\n# ---- a package that arrived while the game ran\n" + text;
    }
    delete out.reg;
    out.reg = new Registry;
    home_rules(*out.reg);
    out.changed.clear();
    if (!out.reg->parse(out.all, &out.error)) { delete out.reg; out.reg = nullptr; return false; }
    // (the boxes of the shapes its places lay: what stands on that ground is told)
    std::vector<std::string> ids;
    std::istringstream in(text);
    std::string line, w, id;
    while (std::getline(in, line)) { std::istringstream ls(line); if ((ls >> w >> id) && w == "place") ids.push_back(id); }
    for (const Stamp& s : out.reg->stamps())
        if (std::find(ids.begin(), ids.end(), out.reg->all()[s.place].id) != ids.end()) out.changed.push_back(s.box);
    return true;
}
bool home_commit(Prepared& p) {
    if (!p.reg) return false;
    std::lock_guard<std::mutex> lk(g_home_m);
    if (g_home_text.size() != p.base) return false;      // (another arrival came first: prepare again)
    g_home_text = std::move(p.all);
    g_home.store(p.reg, std::memory_order_release);
    p.reg = nullptr;
    return true;
}
bool home_add(const std::string& text, std::vector<glm::vec4>* changed, std::string* error) {
    Prepared p;
    for (int tries = 0; tries < 4; ++tries) {
        if (!home_prepare(text, p)) { if (error) *error = p.error; return false; }
        if (changed) *changed = p.changed;
        if (home_commit(p)) return true;
    }
    if (error) *error = "the level kept changing";
    return false;
}

const Registry& home() {
    static std::once_flag once;
    std::call_once(once, [] {
        Registry& R = *new Registry;
        home_rules(R);
        // (read through the resource layer, engine/resource.h: asset: finds the project's assets from the build folder too)
        const res::Blob lvl = res::read("asset:world/home.places");
        const std::string path = lvl.ok ? lvl.path : res::where("asset:world/home.places");
        std::string err, text(lvl.text());
        // THE PLACE PACKAGES (engine/place_package.h, 2026-12-07): each package's own blocks of the level file come after
        // home's - one registry, one parse (a block that is not understood refuses the whole file, as before). A
        // package whose blocks do not parse is left out, and the rest stand.
        // (2026-12-09: ALL of them are tried in one parse first - probing each on top of what stood, a parse of
        //  everything before it a package, made a level of thousands of places a matter of minutes. Only when that one
        //  parse fails are they probed one by one, to find and leave out the package that is wrong.)
        const auto t0 = std::chrono::steady_clock::now();
        size_t pkgs = 0;
        {
            std::string all = text;
            std::vector<std::pair<const place_package::Record*, std::string>> blocks;
            for (const place_package::Record& p : place_package::records()) {      // (a record's own copy of the text: no package's folder is opened for it)
                std::string t = p.places_text;
                if (t.empty()) continue;
                all += "\n# ---- package " + p.id + "\n" + t;
                blocks.emplace_back(&p, std::move(t));
            }
            Registry probe;
            if (blocks.empty() || probe.parse(all, &err)) { text = std::move(all); pkgs = blocks.size(); }
            else for (const auto& b : blocks) {
                Registry one;
                if (!one.parse(text + "\n" + b.second, &err)) { log::warnf("[places] package %s: its places do not parse (%s) - left out", b.first->id.c_str(), err.c_str()); continue; }
                text += "\n# ---- package " + b.first->id + "\n" + b.second;
                ++pkgs;
            }
        }
        // VIBE_BENCH_PLACES (engine/place_index.h): the made-up packages' places - each a 60 m plot whose ground lies
        // 2 cm lower: a ground shape like any place's, that changes nothing one can see.
        if (const int n = place_index::bench_count(); n > 0) {
            std::string b;
            b.reserve(size_t(n) * 110);
            char line[160];
            for (int i = 0; i < n; ++i) {
                const glm::vec2 c = place_index::bench_spot(i);
                std::snprintf(line, sizeof(line), "place bench_%d\n  shape rect %.1f %.1f %.1f %.1f\n  ground sink 0.02 feather -2 -1\n", i, double(c.x - 30.0f), double(c.y - 30.0f), double(c.x + 30.0f), double(c.y + 30.0f));
                b += line;
            }
            text += "\n# ---- VIBE_BENCH_PLACES\n" + b;
        }
        if (!lvl.ok || !R.parse(text, &err))
            log::errorf("[places] %s - %s. NO hand-made place is kept clear and none has its ground: rocks on the station, the tower standing in a hillside.", path.c_str(), lvl.ok ? err.c_str() : lvl.error.c_str());
        else
            log::infof("[places] %s: %zu places, %zu ground shapes (%zu place packages) - read and indexed in %.1f ms", path.c_str(), R.all().size(), R.stamps().size(), pkgs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        g_home_text = text;
        g_home.store(&R, std::memory_order_release);
    });
    return *g_home.load(std::memory_order_acquire);
}

}  // namespace vibe::places
