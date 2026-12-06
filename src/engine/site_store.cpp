#include "engine/site_store.h"

#include <cmath>
#include <fstream>
#include <set>
#include <sstream>

namespace vibe {

namespace {
// (an id is a plain name, never a path: the index names files - cache/sites/<id>.site - that a
//  downloader may write one day)
bool plain_id(const std::string& id) { return !id.empty() && id.size() <= 64 && id.find_first_of("/\\.:") == std::string::npos; }
// (a number a file may give a place: finite and within a chart - sites are drawn in near charts)
bool sane(double v, double lim = 1e5) { return std::isfinite(v) && std::abs(v) <= lim; }
constexpr size_t kMaxObjects = 512, kMaxRoadPoints = 256;

std::string strip_comment(const std::string& line) {
    const size_t h = line.find('#');
    return h == std::string::npos ? line : line.substr(0, h);
}
bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
} // namespace

bool SiteStore::parse_index_line(const std::string& raw, SiteHeader& out) {
    std::istringstream is(strip_comment(raw));
    std::string id, east, south;
    if (!(is >> id >> east >> south)) return false;
    if (!plain_id(id)) return false;
    SiteHeader h;
    h.id = id;
    if (east == "auto") {
        h.auto_place = true;
    } else {
        try { h.east_m = std::stod(east) * 1000.0; h.south_m = std::stod(south) * 1000.0; }
        catch (...) { return false; }
        if (!sane(h.east_m, 4.1e7) || !sane(h.south_m, 4.1e7)) return false;      // (stod takes "nan" and "inf"; the planet is 40 000 km round)
    }
    if (!(is >> h.flat >> h.slope >> h.rise >> h.clearing)) return false;
    if (!sane(h.flat) || !sane(h.slope) || !sane(h.rise) || !sane(h.clearing)) return false;
    if (h.flat < 10.0f || h.slope <= h.flat) return false;
    std::string word;
    while (is >> word) h.name += (h.name.empty() ? "" : " ") + word;
    if (h.name.empty()) h.name = id;
    out = h;
    return true;
}

std::vector<SiteHeader> SiteStore::load_index() const {
    std::vector<SiteHeader> all;
    std::set<std::string> seen;
    for (const std::string& dir : { local_dir, cache_dir }) {
        std::ifstream f(dir + "/index.txt");
        std::string line;
        while (std::getline(f, line)) {
            SiteHeader h;
            if (!parse_index_line(line, h) || !seen.insert(h.id).second) continue;
            all.push_back(std::move(h));
        }
    }
    return all;
}

bool SiteStore::parse_site(const std::string& text, SiteData& out) {
    std::istringstream all(text);
    std::string raw;
    bool any = false;
    while (std::getline(all, raw)) {
        std::istringstream is(strip_comment(raw));
        std::string kind;
        if (!(is >> kind)) continue;
        if (kind == "road") {
            float x, z;
            while (is >> x >> z) if (sane(x) && sane(z) && out.road.size() < kMaxRoadPoints) out.road.push_back(glm::vec2(x, z));
            any = true;
            continue;
        }
        if (kind == "deck") {
            cover::Strip st;
            if (cover::parse_line(strip_comment(raw).c_str(), glm::vec3(0.0f), st) && sane(st.a.x) && sane(st.a.y) && sane(st.b.x) && sane(st.b.y) &&
                st.half <= 500.0f && out.decks.size() < kMaxObjects) { out.decks.push_back(st); any = true; }
            continue;
        }
        SiteObject o;
        o.kind = kind;
        if (!(is >> o.x >> o.z) || !sane(o.x) || !sane(o.z)) continue;
        if (out.objects.size() >= kMaxObjects) continue;     // (a file with no end of objects would build meshes, BLAS and bodies for all of them)
        if (kind == "tower") {
            std::string seed;
            is >> o.a >> seed;
            try { o.seed = seed.empty() ? 0u : uint32_t(std::stoul(seed, nullptr, 16)); } catch (...) { o.seed = 0; }
        } else if (kind == "lamp") {
            is >> o.a >> o.b;
        } else if (kind != "house" && kind != "chapel") {
            continue;                   // (a kind this build does not know: left out, the rest still stands)
        }
        if (!sane(o.a) || !sane(o.b)) continue;
        out.objects.push_back(o);
        any = true;
    }
    return any;
}

bool SiteStore::load(const std::string& id, SiteData& out) const {
    if (!plain_id(id)) return false;
    for (const std::string& dir : { local_dir, cache_dir }) {
        std::string text;
        if (!read_file(dir + "/" + id + ".site", text)) continue;
        SiteData d;
        d.id = id;
        if (!parse_site(text, d)) continue;
        out = std::move(d);
        return true;
    }
    return false;
}

} // namespace vibe
