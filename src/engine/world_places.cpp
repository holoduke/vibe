#include "engine/world_places.h"

#include "engine/place_package.h"
#include "engine/resource.h"

#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/beach.h"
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
            for (const Place& q : places) if (q.id == p.id) return fail(error, ln, "place " + p.id + ": there are two of that name");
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
            for (int x = (std::max)(x0, 0); x <= x1; ++x) sg_[size_t(z) * size_t(sg_nx_) + size_t(x)].push_back(uint16_t(i));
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
    for (const uint16_t i : sg_[size_t(cz) * size_t(sg_nx_) + size_t(cx)]) {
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
    for (const uint16_t i : sg_[size_t(cz) * size_t(sg_nx_) + size_t(cx)]) {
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

int Registry::fill_gpu(GpuStamps& out, glm::vec2 near_xz) const {
    out = GpuStamps{};
    // which fit: all, or the nearest (by their boxes) - then in the file's order again
    std::vector<uint32_t> pick;
    for (uint32_t i = 0; i < stamps_.size(); ++i) if (!stamps_[i].unseen) pick.push_back(i);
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
        if (s.kind == Stamp::Slope) {
            const glm::vec2 ab = s.b - s.a;
            out.p0[k] = glm::vec4(1.0f, s.h1, s.a.x, s.a.y);
            out.p1[k] = glm::vec4(ab, 1.0f / glm::dot(ab, ab), 0.0f);
        } else if (s.kind == Stamp::Sink) out.p0[k] = glm::vec4(2.0f, s.e0, s.e1, 0.0f);
        else if (s.kind == Stamp::Feature) out.p0[k] = glm::vec4(4.0f, s.feature_at >= 0 ? float(features_[size_t(s.feature_at)].number) : 0.0f, 0.0f, 0.0f);
        else if (s.kind == Stamp::Woods) {
            out.p0[k] = glm::vec4(3.0f, s.h / s.blend, 0.0f, 0.0f);
            const glm::vec4 sd = s.side == glm::vec4(0.0f) ? glm::vec4(s.blend) : s.side;
            out.p1[k] = glm::vec4(1.0f) / sd;
        } else if (s.kind == Stamp::Flat && s.side != glm::vec4(0.0f))      // (2026-12-08: the shader had no sides - it drew such a
            out.p1[k] = glm::vec4(1.0f) / s.side;                            //  plot's blend at `blend` all round where the CPU stood on the side's own)
        out.box[k] = s.box;
        for (const StampShape& sh : s.shapes) { out.shape[sk] = glm::vec4(sh.c, sh.e); out.round[sk] = glm::vec4(sh.round, s.rough, 0.0f, 0.0f); ++sk; }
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

const Registry& home() {
    static Registry R;
    static std::once_flag once;
    std::call_once(once, [] {
        // (outlines still in code: their plans are functions - engine/airfield.h, engine/quarry.h)
        R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
        R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
        // (ground features: rules of their own, named by the file - `ground feature quarry_pit`;
        //  the number is the shader's: shaders/world_map.glsl wm_stamps)
        R.feature("quarry_pit", 1, [](float h, float x, float z) { return quarry::ground(h, x, z); });
        R.feature("beach_shore", 2, [](float h, float x, float z) { return beach::shore_ground(h, x, z); });      // (Shoreside beach's bed curving away into the deep: engine/beach.h)
        // (read through the resource layer, engine/resource.h: asset: finds the project's assets from the build folder too)
        const res::Blob lvl = res::read("asset:world/home.places");
        const std::string path = lvl.ok ? lvl.path : res::where("asset:world/home.places");
        std::string err, text(lvl.text());
        // THE PLACE PACKAGES (engine/place_package.h, 2026-12-07): each package's own blocks of the level file come after
        // home's - one registry, one parse (a block that is not understood refuses the whole file, as before). A
        // package whose blocks do not parse is left out, and the rest stand.
        size_t pkgs = 0;
        for (const place_package::Package& p : place_package::active()) {
            const std::string t = place_package::level_text(p);
            if (t.empty()) continue;
            Registry probe;
            if (!probe.parse(text + "\n" + t, &err)) { log::warnf("[places] package %s: its places do not parse (%s) - left out", p.id.c_str(), err.c_str()); continue; }
            text += "\n# ---- package " + p.id + "\n" + t;
            ++pkgs;
        }
        if (!lvl.ok || !R.parse(text, &err))
            log::errorf("[places] %s - %s. NO hand-made place is kept clear and none has its ground: rocks on the station, the tower standing in a hillside.", path.c_str(), lvl.ok ? err.c_str() : lvl.error.c_str());
        else
            log::infof("[places] %s: %zu places, %zu ground shapes (%zu from place packages)", path.c_str(), R.all().size(), R.stamps().size(), pkgs);
    });
    return R;
}

}  // namespace vibe::places
