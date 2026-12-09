#include "server/level.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>

namespace vibe::server {
namespace {
// (a name is one word in the file)
std::string word(std::string s) { for (char& c : s) if (c == ' ' || c == '\t') c = '_'; return s.empty() ? std::string("-") : s; }
std::string name(std::string s) { for (char& c : s) if (c == '_') c = ' '; return s == "-" ? std::string() : s; }
// A FILE'S PATH as one word: a space is written %20 and nothing else is touched. (Until 2026-12-09 a path went through
// word() / name() as a name does - every `_` came back a space, and `assets/places/works_depot/depot.nav` was
// "works depot": the server could not start once a place's folder had an underscore.)
std::string path_word(const std::string& s) { std::string o; for (char c : s) { if (c == ' ') o += "%20"; else o += c; } return o.empty() ? std::string("-") : o; }
std::string path_name(const std::string& s) { if (s == "-") return {}; std::string o; for (size_t i = 0; i < s.size(); ++i) { if (s.compare(i, 3, "%20") == 0) { o += ' '; i += 2; } else o += s[i]; } return o; }
}  // namespace

Level level_of(const npc::World& npcw, const World& w, float water_level) {
    Level l;
    const npc::Road& road = npcw.road();
    l.water_level = water_level;
    if (road.at && road.length > 1.0f) {
        const int n = std::max(8, int(std::lround(road.length / l.road_step)));
        l.road_step = road.length / float(n);
        for (int i = 0; i < n; ++i) {
            glm::vec3 p(0.0f); glm::vec2 d(0.0f, 1.0f);
            if (!road.at(float(i) * l.road_step, p, d)) { l.road.clear(); break; }
            l.road.push_back(p);
        }
    }
    l.sites = npcw.source().sites;
    l.run = npcw.source().run;
    l.junctions = w.centre.junctions();
    l.lights = w.lights;
    l.gates = w.gates;
    return l;
}

bool save_level(const Level& l, const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "vibe-server-level 1\n");
    std::fprintf(f, "water %.3f\n", double(l.water_level));
    std::fprintf(f, "road %zu %.5f\n", l.road.size(), double(l.road_step));
    for (const glm::vec3& p : l.road) std::fprintf(f, "%.3f %.3f %.3f\n", double(p.x), double(p.y), double(p.z));
    for (const auto& s : l.sites) std::fprintf(f, "site %s %.3f %.3f %.3f\n", path_word(s.first).c_str(), double(s.second.x), double(s.second.y), double(s.second.z));
    std::fprintf(f, "run %zu\n", l.run.size());
    for (const glm::vec3& p : l.run) std::fprintf(f, "%.3f %.3f %.3f\n", double(p.x), double(p.y), double(p.z));
    for (const npc::TcJunction& j : l.junctions) {
        std::fprintf(f, "junction %s %.3f %.3f %.3f %d %.3f\n", word(j.name).c_str(), double(j.centre.x), double(j.centre.y), double(j.box_r), j.n_phase, double(j.max_green));
        for (const npc::TcApproach& a : j.app)
            std::fprintf(f, "approach %s %.3f %.3f %.5f %.5f %d\n", word(a.name).c_str(), double(a.stop.x), double(a.stop.y), double(a.dir.x), double(a.dir.y), a.phase);
    }
    for (const LightHead& h : l.lights)
        std::fprintf(f, "head %d %d %.3f %.3f %.3f %.3f %.3f %.3f %.5f\n", h.junction, h.approach, double(h.foot.x), double(h.foot.y), double(h.foot.z),
                     double(h.bar.x), double(h.bar.y), double(h.bar.z), double(h.yaw));
    for (const GateBar& g : l.gates)
        std::fprintf(f, "gate %s %.3f %.3f %.5f %.5f %.3f %.3f %.3f %.3f %d %d %d %.3f %.3f %.3f %.5f\n", word(g.name).c_str(),
                     double(g.g.at.x), double(g.g.at.y), double(g.g.dir.x), double(g.g.dir.y), double(g.g.half_w), double(g.g.check_s), double(g.g.approach),
                     double(g.g.beyond), int(g.g.need_clear), int(g.g.tailgate), g.g.after, double(g.bar.x), double(g.bar.y), double(g.bar.z), double(g.yaw));
    std::fprintf(f, "end %zu\n", l.road.size() + l.sites.size() + l.run.size() + l.junctions.size() + l.lights.size() + l.gates.size());
    return std::fclose(f) == 0;
}

bool load_level(Level& l, const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    l = Level{};
    std::string line, key;
    if (!std::getline(f, line) || line.rfind("vibe-server-level 1", 0) != 0) return false;
    auto points = [&](size_t n, std::vector<glm::vec3>& out) {
        for (size_t i = 0; i < n; ++i) {
            if (!std::getline(f, line)) return false;
            glm::vec3 p(0.0f);
            if (std::sscanf(line.c_str(), "%f %f %f", &p.x, &p.y, &p.z) != 3) return false;
            out.push_back(p);
        }
        return true;
    };
    bool ended = false;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        if (!(in >> key)) continue;
        if (key == "water") in >> l.water_level;
        else if (key == "road") { size_t n = 0; in >> n >> l.road_step; if (n > 4000000 || !points(n, l.road)) return false; }
        else if (key == "run") { size_t n = 0; in >> n; if (n > 4000000 || !points(n, l.run)) return false; }
        else if (key == "site") { std::string nav; glm::vec3 p(0.0f); in >> nav >> p.x >> p.y >> p.z; l.sites.push_back({ path_name(nav), p }); }
        else if (key == "junction") {
            npc::TcJunction j; std::string nm;
            in >> nm >> j.centre.x >> j.centre.y >> j.box_r >> j.n_phase >> j.max_green;
            j.name = name(nm); l.junctions.push_back(j);
        } else if (key == "approach") {
            if (l.junctions.empty()) return false;
            npc::TcApproach a; std::string nm;
            in >> nm >> a.stop.x >> a.stop.y >> a.dir.x >> a.dir.y >> a.phase;
            a.name = name(nm); l.junctions.back().app.push_back(a);
        } else if (key == "head") {
            LightHead h;
            in >> h.junction >> h.approach >> h.foot.x >> h.foot.y >> h.foot.z >> h.bar.x >> h.bar.y >> h.bar.z >> h.yaw;
            l.lights.push_back(h);
        } else if (key == "gate") {
            GateBar g; std::string nm; int need = 0, tail = 0;
            in >> nm >> g.g.at.x >> g.g.at.y >> g.g.dir.x >> g.g.dir.y >> g.g.half_w >> g.g.check_s >> g.g.approach >> g.g.beyond >> need >> tail >> g.g.after
               >> g.bar.x >> g.bar.y >> g.bar.z >> g.yaw;
            g.g.need_clear = need != 0; g.g.tailgate = tail != 0; g.name = name(nm);
            l.gates.push_back(g);
        } else if (key == "end") {
            size_t n = 0; in >> n;
            ended = n == l.road.size() + l.sites.size() + l.run.size() + l.junctions.size() + l.lights.size() + l.gates.size();
        }
        if (in.fail()) return false;
    }
    for (const LightHead& h : l.lights)
        if (h.junction < 0 || h.junction >= int(l.junctions.size()) || h.approach < 0 || h.approach >= int(l.junctions[size_t(h.junction)].app.size())) return false;
    return ended && l.road_step > 0.01f;
}

npc::Road level_road(const Level& l) {
    npc::Road r;
    if (l.road.size() < 8) return r;
    auto pts = std::make_shared<std::vector<glm::vec3>>(l.road);
    const float step = l.road_step;
    r.length = step * float(pts->size());
    const float len = r.length;
    auto at = [pts, step, len](float s) {
        s = std::fmod(s, len); if (s < 0.0f) s += len;
        const float u = s / step;
        const size_t n = pts->size(), i = size_t(u) % n, k = (i + 1) % n;
        return glm::mix((*pts)[i], (*pts)[k], u - std::floor(u));
    };
    r.at = [at](float s, glm::vec3& pos, glm::vec2& dir) {
        pos = at(s);
        const glm::vec3 a = at(s - 5.0f), b = at(s + 5.0f);
        const glm::vec2 ab(b.x - a.x, b.z - a.z);
        dir = glm::dot(ab, ab) > 1e-4f ? glm::normalize(ab) : glm::vec2(0.0f, 1.0f);
        return true;
    };
    return r;
}

bool build_level(const Level& l, npc::World& npcw, World& w, std::string* why) {
    for (size_t i = 0; i < l.sites.size(); ++i) {
        const bool ok = i == 0 ? npcw.load_site(l.sites[i].first, l.sites[i].second) : npcw.add_site(l.sites[i].first, l.sites[i].second);
        if (!ok) { if (why) *why = l.sites[i].first + " did not load"; return false; }
        if (i == 0) npcw.set_road(level_road(l));      // (as the engine: the road after the first site, before the others)
    }
    if (l.sites.empty()) npcw.set_road(level_road(l));
    if (!l.run.empty()) npcw.set_run_path(l.run);
    for (const npc::TcJunction& j : l.junctions) {
        npc::TcJunction c; c.name = j.name; c.centre = j.centre; c.box_r = j.box_r; c.n_phase = j.n_phase; c.max_green = j.max_green;
        for (const npc::TcApproach& a : j.app) { npc::TcApproach x; x.name = a.name; x.stop = a.stop; x.dir = a.dir; x.phase = a.phase; c.app.push_back(x); }
        w.centre.add(c);
    }
    for (LightHead h : l.lights) { h.barred = false; w.lights.push_back(h); }
    for (const GateBar& g : l.gates) {
        GateBar b; b.name = g.name; b.bar = g.bar; b.yaw = g.yaw;
        b.g.at = g.g.at; b.g.dir = g.g.dir; b.g.half_w = g.g.half_w; b.g.check_s = g.g.check_s; b.g.approach = g.g.approach; b.g.beyond = g.g.beyond;
        b.g.need_clear = g.g.need_clear; b.g.tailgate = g.g.tailgate; b.g.after = g.g.after;
        w.gates.push_back(b);
    }
    return true;
}

}  // namespace vibe::server
