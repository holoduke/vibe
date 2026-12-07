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

std::vector<std::string> Package::named_files() const {
    std::vector<std::string> v;
    if (!places.empty()) v.push_back(places);
    v.insert(v.end(), models.begin(), models.end());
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
                else if (w == "glow") { if (!(ls >> m.glow.x >> m.glow.y >> m.glow.z)) return fail("glow <r> <g> <b>"); }
                else return fail("material: `" + w + "` is not known");
            }
            if (p.material(m.name)) return fail("material " + m.name + " given twice");
            p.materials.push_back(m);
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
    if (p.sealed())
        for (const std::string& f : p.named_files()) {
            bool listed = false;
            for (const FileSum& s : p.files) listed = listed || s.path == f;
            if (!listed) { n = 0; return fail("sealed, but " + f + " has no `file` line"); }
        }
    out = std::move(p);
    return true;
}

bool verify(const Package& p, std::string* error) {
    for (const FileSum& f : p.files) {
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

bool load(const std::string& folder, Package& out, std::string* error) {
    const res::Blob m = res::read("file:" + folder + "/place.pkg");
    if (!m.ok) { if (error) *error = m.error; return false; }
    Package p;
    if (!parse(m.text(), p, error)) return false;
    p.root = folder;
    const std::string was = res::mounted(p.id);
    res::mount(p.id, folder);
    if (!verify(p, error)) {
        if (was.empty()) res::unmount(p.id); else res::mount(p.id, was);
        return false;
    }
    out = std::move(p);
    return true;
}

std::future<bool> load_async(const std::string& folder, Package& out, std::string* error) {
    return std::async(std::launch::async, [folder, &out, error]() { return load(folder, out, error); });
}

std::string level_text(const Package& p) {
    if (p.places.empty()) return {};
    const res::Blob b = res::read(p.uri(p.places));
    return b.ok ? std::string(b.text()) : std::string();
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
        const auto it = best.find(p.id);
        if (it != best.end() && (it->second.first.version > p.version || (it->second.first.version == p.version && it->second.second > rank))) continue;
        if (!load(folder, p, &err)) {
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
