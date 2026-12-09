// A PLACE AS A PACKAGE OF DATA: place_package.h says what and why.
#include "engine/place_package.h"

#include "engine/log.h"

#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <sstream>

namespace vibe::place_package {

const Material* Package::material(std::string_view name) const {
    for (const Material& m : materials) if (m.name == name) return &m;
    return nullptr;
}

const Material* Package::material(std::string_view set, std::string_view name) const {
    if (!set.empty()) {
        std::string full(set); full += '.'; full += name;
        if (const Material* m = material(full)) return m;
    }
    return material(name);
}
int Package::box_at(std::string_view name) const { for (size_t i = 0; i < boxes.size(); ++i) if (boxes[i].name == name) return int(i); return -1; }
int Package::stream_at(std::string_view name) const { for (size_t i = 0; i < streams.size(); ++i) if (streams[i].name == name) return int(i); return -1; }
int Package::design_at(std::string_view name) const { for (size_t i = 0; i < designs.size(); ++i) if (designs[i].name == name) return int(i); return -1; }
const Colour* Package::colour(int set, std::string_view material) const {
    if (colour_sets <= 0) return nullptr;
    set = ((set % colour_sets) + colour_sets) % colour_sets;
    for (const Colour& c : colours) if (c.set == set && c.material == material) return &c;
    return nullptr;
}
std::string Package::file_of(std::string_view kind) const { for (const auto& o : other) if (o.first == kind) return o.second; return {}; }

std::vector<std::string> Package::named_files() const {
    std::vector<std::string> v;
    if (!places.empty()) v.push_back(places);
    v.insert(v.end(), models.begin(), models.end());
    for (const Stream& s : streams) if (!s.file.empty()) v.push_back(s.file);
    for (const Design& d : designs) for (const std::string* f : { &d.model, &d.col, &d.rooms, &d.doors }) if (!f->empty()) v.push_back(*f);
    v.insert(v.end(), cols.begin(), cols.end());
    for (const auto& o : other) v.push_back(o.second);
    return v;
}

namespace {
bool word_ok(const std::string& w) {
    if (w.empty() || w.size() > 64) return false;
    for (char c : w) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}
// A file of the package: a relative path inside its folder (no "..", no drive, no leading slash).
bool path_ok(const std::string& p) {
    if (p.empty() || p[0] == '/' || p[0] == '\\' || p.find(':') != std::string::npos) return false;
    return p.find("..") == std::string::npos;
}
// A material's name: a word, or `<set>.<word>`.
bool mat_ok(const std::string& w) {
    const size_t d = w.find('.');
    return d == std::string::npos ? word_ok(w) : word_ok(w.substr(0, d)) && word_ok(w.substr(d + 1));
}
// `<stream>:<set>[,<set>..]` of a `draw`: one DrawRef a set.
bool draw_word(const Package& p, const std::string& w, std::vector<DrawRef>& out) {
    const size_t c = w.find(':');
    if (c == std::string::npos || c == 0 || c + 1 >= w.size()) return false;
    const int s = p.stream_at(w.substr(0, c));
    if (s < 0) return false;
    size_t a = c + 1;
    while (a <= w.size()) {
        const size_t b = w.find(',', a);
        const std::string set = w.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (set.empty()) return false;
        out.push_back({ s, set });
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return true;
}
}  // namespace

bool parse(std::string_view text, Package& out, std::string* error) {
    Package p;
    std::istringstream in{ std::string(text) };
    std::string line;
    int n = 0;
    const auto fail = [&](const std::string& why) { if (error) *error = "line " + std::to_string(n) + ": " + why; return false; };
    while (std::getline(in, line)) {
        ++n;
        if (const size_t h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string kw;
        if (!(ls >> kw)) continue;
        if (kw == "vibe-place") {
            if (!(ls >> p.format) || p.format < 1) return fail("vibe-place <format>");
            if (p.format > kFormat) return fail("format " + std::to_string(p.format) + " is newer than this build reads (" + std::to_string(kFormat) + ")");
        } else if (p.format == 0) {
            return fail("the first statement must be `vibe-place <format>`");
        } else if (kw == "id") {
            if (!(ls >> p.id) || !word_ok(p.id)) return fail("id <word>");
        } else if (kw == "version") {
            if (!(ls >> p.version) || p.version < 0) return fail("version <n>");
        } else if (kw == "places" || kw == "model" || kw == "col" || kw == "nav" || kw == "roads" || kw == "tex") {
            std::string f;
            if (!(ls >> f) || !path_ok(f)) return fail(kw + " <file inside the package>");
            if (kw == "places") { if (!p.places.empty()) return fail("one places file"); p.places = f; }
            else if (kw == "model") p.models.push_back(f);
            else if (kw == "col") p.cols.push_back(f);
            else p.other.push_back({ kw, f });
        } else if (kw == "material") {
            Material m;
            if (!(ls >> m.name >> m.tex >> m.tint.x >> m.tint.y >> m.tint.z)) return fail("material <name> <slot> <r> <g> <b> [tile <m>] [glow <r> <g> <b>]");
            std::string w;
            while (ls >> w) {
                if (w == "tile") { if (!(ls >> m.tile) || !(m.tile > 0.0f)) return fail("tile <metres>"); }
                else if (w == "glow") { if (!(ls >> m.glow.x >> m.glow.y >> m.glow.z)) return fail("glow <r> <g> <b>"); m.full = true; }
                else if (w == "own") { if (!(ls >> m.glow.x >> m.glow.y >> m.glow.z)) return fail("own <r> <g> <b>"); m.full = false; }
                else if (w == "day") m.by_day = true;
                else if (w == "nolod") m.nolod = true;
                else if (w == "night") {
                    std::string k;
                    if (!(ls >> k)) return fail("night window|room|lamp ...");
                    if (k == "window" || k == "room") { m.night = k == "window" ? Material::kWindow : Material::kRoom; if (!(ls >> m.night_v.x >> m.night_v.y >> m.night_v.z)) return fail("night " + k + " <r> <g> <b>"); }
                    else if (k == "windows") { m.night = Material::kPlotWindow; m.night_v.y = 1.0f; if (!(ls >> m.night_v.x) || m.night_v.x < 0.0f || m.night_v.x > 3.0f) return fail("night windows <group 0..3> <strength>"); ls >> m.night_v.y; }
                    else if (k == "lamp") { m.night = Material::kLamp; if (!(ls >> m.night_v.x >> m.night_v.y)) return fail("night lamp <off> <on>"); }
                    else return fail("night: `" + k + "` is not known");
                }
                else return fail("material: `" + w + "` is not known");
            }
            if (!mat_ok(m.name)) return fail("material: `" + m.name + "` is not a name (a word, or <set>.<word>)");
            if (p.material(m.name)) return fail("material " + m.name + " given twice");
            p.materials.push_back(m);
        } else if (kw == "lamps") {
            std::string w;
            if (!(ls >> w) || w != "code") return fail("lamps code");
            p.lamps_code = true;
        } else if (kw == "design" || kw == "plot" || kw == "plots" || kw == "colour") {
            if (p.format < 2) return fail("`" + kw + "` needs `vibe-place 2`");
            std::string w;
            if (kw == "design") {
                Design d;
                if (!(ls >> d.name) || !word_ok(d.name)) return fail("design <name> model <file> col <file> [rooms <file>] [doors <file>]");
                if (p.design_at(d.name) >= 0) return fail("design " + d.name + " given twice");
                while (ls >> w) {
                    std::string* f = w == "model" ? &d.model : w == "col" ? &d.col : w == "rooms" ? &d.rooms : w == "doors" ? &d.doors : nullptr;
                    if (!f || !(ls >> *f) || !path_ok(*f)) return fail("design: model | col | rooms | doors <file inside the package>");
                }
                if (d.model.empty()) return fail("design " + d.name + ": no model");
                p.designs.push_back(std::move(d));
            } else if (kw == "plot") {
                Plot q; std::string dn; int mir = 0;
                if (!(ls >> dn >> mir >> q.colours >> q.turns >> q.at.x >> q.at.y >> q.at.z) || (q.design = p.design_at(dn)) < 0 || (mir != 0 && mir != 1) || q.colours < 0)
                    return fail("plot <design given above> <mirror 0|1> <colours> <quarter turns> <x> <y> <z> [<number>]");
                ls >> q.number;
                q.mirror = mir != 0; q.turns = ((q.turns % 4) + 4) % 4;
                p.plots.push_back(q);
            } else if (kw == "plots") {
                PlotRules& r = p.plot_rules;
                while (ls >> w) {
                    bool ok = false;
                    if (w == "read") ok = bool(ls >> r.read);
                    else if (w == "free") ok = bool(ls >> r.free_m);
                    else if (w == "shell") ok = bool(ls >> r.shell >> r.shell_in >> r.shell_out) && r.shell_out > r.shell_in;
                    else if (w == "props") ok = bool(ls >> r.props >> r.props_in >> r.props_out) && r.props_out > r.props_in;
                    else if (w == "plain") ok = bool(ls >> r.plain >> r.plain_in >> r.plain_out) && r.plain_out > r.plain_in;
                    else if (w == "box") ok = bool(ls >> r.box);
                    else if (w == "rooms") ok = bool(ls >> r.rooms_in >> r.rooms_out >> r.rooms_read >> r.rooms_free) && r.rooms_out > r.rooms_in && r.rooms_free > r.rooms_read && r.rooms_read > r.rooms_out;
                    if (!ok) return fail("plots read <m> free <m> shell <set> <in> <out> props <set> <in> <out> plain <set> <in> <out> box <set> [rooms <in> <out> <read> <free>]");
                }
                if (!(r.read > 0.0f) || !(r.free_m > r.read) || !(r.shell_in > 0.0f) || !(r.plain_in > r.shell_out) || !(r.read > r.plain_out)) return fail("plots: read, free beyond it; the shell, the plain model beyond the shell's `out`, all within `read`");
                r.on = true;
            } else {
                Colour c;
                if (!(ls >> c.set >> c.material >> c.tex >> c.tint.x >> c.tint.y >> c.tint.z) || c.set < 0 || c.set > 15 || !word_ok(c.material)) return fail("colour <set 0..15> <material> <slot> <r> <g> <b>");
                p.colour_sets = std::max(p.colour_sets, c.set + 1);
                p.colours.push_back(c);
            }
        } else if (kw == "box" || kw == "stream" || kw == "level" || kw == "detail" || kw == "parked" || kw == "roomlights") {
            if (p.format < 2) return fail("`" + kw + "` needs `vibe-place 2`");
            std::string w;
            if (kw == "box") {
                Box b;
                if (!(ls >> b.name >> b.x0 >> b.z0 >> b.x1 >> b.z1) || !word_ok(b.name) || !(b.x1 >= b.x0) || !(b.z1 >= b.z0)) return fail("box <name> <x0> <z0> <x1> <z1> [top <y>]");
                const bool plot = b.name == "plot" && !p.plot_given;      // (`box plot`: the manifest's own plot, once)
                if (!plot && p.box_at(b.name) >= 0) return fail("box " + b.name + " given twice");
                while (ls >> w) { if (w == "top" && (ls >> b.top)) b.has_top = true; else return fail("box: `" + w + "` is not known"); }
                if (plot) { p.boxes[0] = b; p.plot_given = true; } else p.boxes.push_back(b);
            } else if (kw == "stream") {
                Stream s;
                if (!(ls >> s.name >> s.file) || !word_ok(s.name) || !path_ok(s.file)) return fail("stream <name> <file> read <m> free <m> [from <box>] [after <stream>]");
                if (p.stream_at(s.name) >= 0) return fail("stream " + s.name + " given twice");
                while (ls >> w) {
                    std::string v;
                    if (w == "read") { if (!(ls >> s.read)) return fail("read <m>"); }
                    else if (w == "free") { if (!(ls >> s.free_m)) return fail("free <m>"); }
                    else if (w == "from") { if (!(ls >> v) || (s.box = p.box_at(v)) < 0) return fail("from <box>: no such box (give it above)"); }
                    else if (w == "after") { if (!(ls >> v) || (s.after = p.stream_at(v)) < 0) return fail("after <stream>: no such stream (give it above)"); }
                    else if (w == "joins") s.joins = true;
                    else return fail("stream: `" + w + "` is not known");
                }
                if (!(s.read > 0.0f) || !(s.free_m > s.read)) return fail("stream " + s.name + ": read <m> free <m>, free beyond read");
                if (p.streams.size() >= 16) return fail("at most 16 streams");
                p.streams.push_back(s);
            } else if (kw == "level" || kw == "detail") {
                Level l; Detail d;
                std::string name;
                if (!(ls >> name) || !word_ok(name)) return fail(kw + " <name> ...");
                bool has_d = false, drawing = false;
                std::vector<DrawRef> draw;
                float in = 0.0f, out = 0.0f;
                while (ls >> w) {
                    std::string v;
                    if (w == "draw") drawing = true;
                    else if (w == "in") { if (!(ls >> in)) return fail("in <m>"); has_d = true; drawing = false; }
                    else if (w == "out") { if (!(ls >> out)) return fail("out <m>"); drawing = false; }
                    else if (kw == "detail" && w == "from") { if (!(ls >> v) || (d.box = p.box_at(v)) < 0) return fail("from <box>: no such box"); drawing = false; }
                    else if (kw == "detail" && w == "with") {
                        if (!(ls >> v)) return fail("with <level>");
                        d.with = -1;
                        for (size_t i = 0; i < p.levels.size(); ++i) if (p.levels[i].name == v) d.with = int(i);
                        if (d.with < 0) return fail("with <level>: no such level (give it above)");
                        drawing = false;
                    }
                    else if (kw == "level" && w == "cars") { l.cars = true; drawing = false; }
                    else if (kw == "level" && w == "carboxes") { l.carboxes = true; drawing = false; }
                    else if (kw == "level" && w == "plots") { l.plots = true; drawing = false; }
                    else if (kw == "level" && w == "merged") { l.merged = true; drawing = false; }
                    else if (drawing) { if (!draw_word(p, w, draw)) return fail("draw <stream>:<set>[,<set>..]: `" + w + "` names no stream given above"); }
                    else return fail(kw + ": `" + w + "` is not known");
                }
                if (has_d && !(in > 0.0f && out > in)) return fail(kw + " " + name + ": in <m> out <m>, out beyond in");
                if (kw == "level") {
                    if (!p.levels.empty() && p.levels.back().out == 0.0f) return fail("level " + name + ": the level before it has no distances (only the last may)");
                    if (!p.levels.empty() && has_d && in <= p.levels.back().out) return fail("level " + name + ": levels are given nearest first, each `in` beyond the one before's `out`");
                    for (const Level& o : p.levels) if (o.name == name) return fail("level " + name + " given twice");
                    if (p.levels.size() >= 8) return fail("at most 8 levels");
                    l.name = name; l.in = in; l.out = out; l.draw = std::move(draw);
                    p.levels.push_back(std::move(l));
                } else {
                    if (!has_d) return fail("detail " + name + ": in <m> out <m>");
                    if (p.levels.empty()) return fail("detail " + name + ": give the levels first");
                    if (p.details.size() >= 8) return fail("at most 8 details");
                    d.name = name; d.in = in; d.out = out; d.draw = std::move(draw);
                    p.details.push_back(std::move(d));
                }
            } else if (kw == "parked") {
                std::string t, wi, sn;
                if (!(ls >> t >> p.parked.take_far >> p.parked.take_near >> wi >> sn) || t != "take" || wi != "with" || (p.parked.stream = p.stream_at(sn)) < 0)
                    return fail("parked take <far> <near> with <stream> [within <in> <out>]");
                if (ls >> t) { if (t != "within" || !(ls >> p.parked.in >> p.parked.out) || !(p.parked.out > p.parked.in)) return fail("parked .. within <in> <out>"); }
                p.parked.on = true;
            } else {
                if (!(ls >> p.room_fade0 >> p.room_fade1) || !(p.room_fade1 > p.room_fade0)) return fail("roomlights <fade0> <fade1> [from <box>] [night]");
                std::string v;
                while (ls >> w) {
                    if (w == "night") p.room_night = true;
                    else if (w != "from" || !(ls >> v) || (p.room_box = p.box_at(v)) < 0) return fail("roomlights: from <box> | night");
                }
                p.roomlights = true;
            }
        } else if (kw == "file") {
            FileSum f;
            std::string hx;
            if (!(ls >> f.path >> f.bytes >> hx) || !path_ok(f.path) || !res::parse_hex64(hx, f.sum)) return fail("file <path> <bytes> <fnv1a64 in hex>");
            p.files.push_back(f);
        } else {
            return fail("`" + kw + "` is not a statement of the manifest");
        }
    }
    if (p.format == 0) { n = 0; return fail("not a place manifest (no `vibe-place`)"); }
    if (p.id.empty()) { n = 0; return fail("no id"); }
    if (!p.designs.empty() || !p.plots.empty() || p.plot_rules.on) {
        n = 0;
        if (p.designs.empty() || !p.plot_rules.on) return fail("designs on plots: `design`, `plot` and `plots` lines go together");
        bool drawn = false, rooms = false;
        for (size_t i = 0; i < p.levels.size(); ++i) {
            drawn = drawn || p.levels[i].plots;
            if (p.levels[i].plots && i + 1 < p.levels.size() && p.plot_rules.read <= p.levels[i].in) return fail("level " + p.levels[i].name + ": the designs must be read from beyond the level's `in` (plots read <m>)");
        }
        if (!drawn) return fail("designs, but no level says `plots`");
        for (const Design& d : p.designs) rooms = rooms || !d.rooms.empty();
        if (p.streams.size() + 2 > 16) return fail("at most 16 streams (the designs take two)");
        // (every design's model is one stream of the loader, their rooms another that waits for it)
        Stream s; s.name = "plots"; s.read = p.plot_rules.read; s.free_m = p.plot_rules.free_m; s.kind = Stream::kDesigns;
        p.streams.push_back(s);
        if (rooms && p.plot_rules.rooms_read > 0.0f) {
            Stream r; r.name = "plotrooms"; r.read = p.plot_rules.rooms_read; r.free_m = p.plot_rules.rooms_free; r.kind = Stream::kDesignRooms; r.after = int(p.streams.size()) - 1;
            p.streams.push_back(r);
        }
    }
    if (p.streamed()) {
        n = 0;
        if (p.levels.empty()) return fail("streams, but no level draws them");
        if (!p.models.empty()) return fail("a package in levels names its models by `stream`, not `model`");
        // (what a level draws must be in before the level is asked for: its file read from beyond the level's reach)
        for (size_t i = 0; i < p.levels.size(); ++i) {
            const float reach = i == 0 ? 0.0f : p.levels[i - 1].out;       // (a level is first wanted where the one before it ends)
            for (const DrawRef& d : p.levels[i].draw)
                if (i + 1 < p.levels.size() && p.streams[size_t(d.stream)].read <= std::max(reach, p.levels[i].in)) return fail("level " + p.levels[i].name + ": its stream " + p.streams[size_t(d.stream)].name + " must be read from beyond the level's `in`");
        }
        for (const Detail& d : p.details)
            for (const DrawRef& r : d.draw)
                if (p.streams[size_t(r.stream)].read <= d.out) return fail("detail " + d.name + ": its stream " + p.streams[size_t(r.stream)].name + " must be read from beyond the detail's `out`");
    }
    // A PACKAGE WITH `model` LINES (format 1, or a simple place): streamed all the same - each model a file read within
    // kModelRead of the plot and given back beyond kModelFree, one level that draws all of them. It has no far
    // stand-in: beyond that it is not there (tools/place_pkg: vibe_placepack writes one and says the lines to add).
    if (!p.streamed() && !p.models.empty()) {
        Level l; l.name = "near";
        for (size_t i = 0; i < p.models.size(); ++i) {
            p.streams.push_back({ "model" + std::to_string(i), p.models[i], kModelRead, kModelFree, 0, -1 });
            l.draw.push_back({ int(i), "*" });
        }
        p.levels.push_back(std::move(l));
        p.implicit = true;
    }
    if (p.sealed())
        for (const std::string& f : p.named_files()) {
            bool listed = false;
            for (const FileSum& s : p.files) listed = listed || s.path == f;
            if (!listed) { n = 0; return fail("sealed, but " + f + " has no `file` line"); }
        }
    out = std::move(p);
    return true;
}

bool verify_file(const Package& p, const std::string& file, std::string* error) {
    for (const FileSum& f : p.files) {
        if (f.path != file) continue;
        const res::Blob b = res::read(p.uri(f.path));
        if (!b.ok) { if (error) *error = f.path + ": not there"; return false; }
        if (b.bytes.size() != f.bytes || res::fnv1a64(b.bytes.data(), b.bytes.size()) != f.sum) { if (error) *error = f.path + ": not the file the manifest was sealed with"; return false; }
        return true;
    }
    return !p.sealed();      // (a sealed package lists every file)
}

bool verify(const Package& p, std::string* error, bool models_too) {
    for (const FileSum& f : p.files) {
        if (!models_too && p.is_model(f.path)) {      // (a model is checked by the worker that reads it: verify_file - nothing of a far place's megabytes is read at start-up)
            if (!res::exists(p.uri(f.path))) { if (error) *error = f.path + ": not there"; return false; }
            continue;
        }
        const res::Blob b = res::read(p.uri(f.path));
        if (!b.ok) { if (error) *error = f.path + ": not there"; return false; }
        if (b.bytes.size() != f.bytes) { if (error) *error = f.path + ": " + std::to_string(b.bytes.size()) + " bytes, the manifest says " + std::to_string(f.bytes); return false; }
        const uint64_t s = res::fnv1a64(b.bytes.data(), b.bytes.size());
        if (s != f.sum) { if (error) *error = f.path + ": checksum " + res::hex64(s) + ", the manifest says " + res::hex64(f.sum); return false; }
    }
    if (!p.sealed())      // (a working copy: at least what it names must be there)
        for (const std::string& f : p.named_files())
            if (!res::exists(p.uri(f))) { if (error) *error = f + ": not there"; return false; }
    return true;
}

bool load(const std::string& folder, Package& out, std::string* error, bool models_too) {
    const res::Blob m = res::read("file:" + folder + "/place.pkg");
    if (!m.ok) { if (error) *error = m.error; return false; }
    Package p;
    if (!parse(m.text(), p, error)) return false;
    p.root = folder;
    const std::string was = res::mounted(p.id);
    res::mount(p.id, folder);
    if (!verify(p, error, models_too)) {
        if (was.empty()) res::unmount(p.id); else res::mount(p.id, was);
        return false;
    }
    out = std::move(p);
    return true;
}

std::future<bool> load_async(const std::string& folder, Package& out, std::string* error) {
    return std::async(std::launch::async, [folder, &out, error]() { return load(folder, out, error, true); });
}

std::string level_text(const Package& p) {
    if (p.places.empty()) return {};
    const res::Blob b = res::read(p.uri(p.places));
    return b.ok ? std::string(b.text()) : std::string();
}

// Whether a hook's value names this package: a list of ids with commas, or `all` / `1`.
bool hook_names(const char* value, std::string_view id) {
    if (!value || !*value) return false;
    std::string_view s(value);
    if (s == "all" || s == "1") return true;
    size_t a = 0;
    while (a <= s.size()) {
        const size_t b = s.find(',', a);
        std::string_view w = s.substr(a, b == std::string_view::npos ? std::string_view::npos : b - a);
        if (const size_t c = w.find(':'); c != std::string_view::npos) w = w.substr(0, c);      // (`<id>:<value>`: hook_value)
        if (w == id) return true;
        if (b == std::string_view::npos) break;
        a = b + 1;
    }
    return false;
}
// `<id>:<n>` in such a list: n (`fallback` when the id is not named or has no number).
int hook_value(const char* value, std::string_view id, int fallback) {
    if (!value) return fallback;
    std::string_view s(value);
    size_t a = 0;
    while (a <= s.size()) {
        const size_t b = s.find(',', a);
        const std::string_view w = s.substr(a, b == std::string_view::npos ? std::string_view::npos : b - a);
        const size_t c = w.find(':');
        if (c != std::string_view::npos && w.substr(0, c) == id) return std::atoi(std::string(w.substr(c + 1)).c_str());
        if (b == std::string_view::npos) break;
        a = b + 1;
    }
    return fallback;
}

std::vector<std::string> folders(const std::string& dir) {
    std::vector<std::string> v;
    std::error_code ec;
    namespace fs = std::filesystem;
    if (dir.empty() || !fs::is_directory(fs::u8path(dir), ec)) return v;
    if (fs::is_regular_file(fs::u8path(dir) / "place.pkg", ec)) { v.push_back(dir); return v; }
    for (const auto& e : fs::directory_iterator(fs::u8path(dir), ec))
        if (e.is_directory(ec) && fs::is_regular_file(e.path() / "place.pkg", ec)) v.push_back(e.path().generic_string());
    std::sort(v.begin(), v.end());
    return v;
}

std::vector<Package> discover() {
    std::vector<std::pair<std::string, int>> where;      // folder, rank (0 shipped, 1 fetched, 2 named by the hook)
    for (const std::string& f : folders(res::where("asset:places"))) where.push_back({ f, 0 });
    for (const std::string& f : folders(res::where("cache:places"))) where.push_back({ f, 1 });
    if (const char* e = std::getenv("VIBE_PLACE_PACKAGES")) {      // VIBE_PLACE_PACKAGES=<folder>[;<folder>...]: place packages from outside assets/ (engine/place_package.h)
        std::string s = e;
        size_t a = 0;
        while (a <= s.size()) {
            const size_t b = s.find(';', a);
            const std::string d = s.substr(a, b == std::string::npos ? std::string::npos : b - a);
            if (!d.empty()) for (const std::string& f : folders(d)) where.push_back({ f, 2 });
            if (b == std::string::npos) break;
            a = b + 1;
        }
    }
    std::map<std::string, std::pair<Package, int>> best;
    for (const auto& [folder, rank] : where) {
        Package p;
        std::string err;
        // (read without mounting first: two copies of one id must not take each other's files)
        const res::Blob m = res::read("file:" + folder + "/place.pkg");
        if (!m.ok || !parse(m.text(), p, &err)) { log::warnf("[packages] %s: refused - %s", folder.c_str(), m.ok ? err.c_str() : m.error.c_str()); continue; }
        if (hook_names(std::getenv("VIBE_NO_PLACE"), p.id)) { log::infof("[packages] %s: left out (VIBE_NO_PLACE)", p.id.c_str()); continue; }      // VIBE_NO_PLACE=<id>[,<id>..]: those place packages are not there at all - no ground shape, no model, no road (`all`: none)
        const auto it = best.find(p.id);
        if (it != best.end() && (it->second.first.version > p.version || (it->second.first.version == p.version && it->second.second > rank))) continue;
        if (!load(folder, p, &err, false)) {
            log::warnf("[packages] %s (%s, version %d): refused - %s", folder.c_str(), p.id.c_str(), p.version, err.c_str());
            if (it != best.end()) res::mount(it->first, it->second.first.root);      // (the copy that was taken keeps its files)
            continue;
        }
        const std::string id = p.id;
        best[id] = { std::move(p), rank };
    }
    std::vector<Package> out;
    for (auto& kv : best) {
        res::mount(kv.first, kv.second.first.root);
        log::infof("[packages] %s, version %d, from %s (%s): %zu model(s), %zu sidecar(s), %zu material(s)", kv.first.c_str(), kv.second.first.version,
                   kv.second.first.root.c_str(), kv.second.first.sealed() ? "sealed: every file checked" : "a working copy", kv.second.first.models.size(),
                   kv.second.first.cols.size(), kv.second.first.materials.size());
        out.push_back(std::move(kv.second.first));
    }
    return out;
}

const std::vector<Package>& active() {
    static std::vector<Package> v;
    static std::once_flag once;
    std::call_once(once, [] { v = discover(); });
    return v;
}

}  // namespace vibe::place_package
