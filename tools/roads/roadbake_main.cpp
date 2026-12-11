// vibe_roadbake [--water <m>] [--out <file>]
// vibe_roadbake --check [--water <m>] [--out <file>]
//
// THE ROAD NETWORK, FOUND ONCE (2026-12-10; engine/highway_roadnet.h; docs/ARCHITECTURE.md "Highways as data: the bake").
// Runs the game's own road builder (highway.cpp: the searches over the land, the roads of the place packages, the
// junction records, the bridges) and writes everything it makes to assets/world/home.roadnet, with the signature of
// its inputs. It then reads the file back into a fresh network and compares the two bit for bit. The game reads the
// file at start-up instead of searching, as long as the inputs are the same (it says so in its log when they are not).
// Run it from the project root (or a staged release's root: tools/release/stage.sh does) after a change to the
// builder, the land's formula, home.places, a place package's places or roads, or the race track.
//
//   --water <m>   the water level to bake for (default: the settings' default, 20.9)
//   --out <file>  where to write (default: assets/world/home.roadnet)
//   --print       write nothing: every road of today's network as text - `road <id> width <m> points <n>`, then a
//                 line `<x> <y> <z> <chainage>` a point - and every junction record (`junction <kind> <x> <z> <way x>
//                 <way z> <width m> <road id>`). For whoever lays something out along a road at his desk (a place's
//                 model: tools/mall/make_mall.py reads it).
//   --at <file>   write nothing: the file holds `<x> <z>` a line; prints `<x> <z> <the land's own height> <the ground's
//                 height with the places' shapes and the roads>` for each
//   --check       write nothing: say whether the file is a bake of today's inputs and, if so, whether it is today's
//                 search bit for bit (exit 0 when it is)
// THE INTERCHANGE'S PAINT (2026-12-11; engine/road_paint.h): with the network it writes assets/world/home.paint (next to
// the bake: <out>'s folder) - the ramps' edge lines and the hatched gores where they leave and join the course and the
// south highway, in home coordinates. --check also says whether that file is today's.
#include "engine/highway.h"
#include "engine/highway_roadnet.h"
#include "engine/road_paint.h"
#include "engine/resource.h"
#include "engine/log.h"
#include "engine/terrain.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace vibe;

namespace {
// home.paint beside the bake
std::string paint_out(const std::string& bake) {
    const size_t sl = bake.find_last_of("/\\");
    return (sl == std::string::npos ? std::string() : bake.substr(0, sl + 1)) + "home.paint";
}
double ms_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
}

int main(int argc, char** argv) {
    float water = highway::roadnet::kWaterLevel;
    std::string out;
    bool check = false, print = false;
    std::string at_file;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--water") && i + 1 < argc) water = std::strtof(argv[++i], nullptr);
        else if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!std::strcmp(argv[i], "--check")) check = true;
        else if (!std::strcmp(argv[i], "--print")) print = true;
        else if (!std::strcmp(argv[i], "--at") && i + 1 < argc) at_file = argv[++i];
        else { std::fprintf(stderr, "usage: vibe_roadbake [--check | --print | --at <file>] [--water <m>] [--out <file>]\n"); return 2; }
    }
    if (out.empty()) out = res::where(highway::roadnet::kFile);

    if (print || !at_file.empty()) {
        highway::roadnet::search(water);
        if (print) {
            for (const std::string& id : highway::road_ids()) {
                const std::vector<glm::vec3>* p = highway::road_points(id);
                float s0 = 0.0f, s1 = 0.0f;
                if (!p || p->empty() || !highway::road_range(id, s0, s1)) continue;
                std::printf("road %s width %.3f points %zu\n", id.c_str(), double(2.0f * highway::kPaved * highway::road_width(id)), p->size());
                const int line = highway::road_line(id);
                for (const glm::vec3& q : *p) {
                    float d = 0.0f, h = 0.0f, s = 0.0f; int li = -1;
                    // (its chainage there: asked of the road itself - point_on's metres)
                    if (!(highway::nearest(q.x, q.z, 2.0f, d, h, s, li) && li == line)) s = -1.0f;
                    std::printf("%.3f %.3f %.3f %.2f\n", double(q.x), double(q.y), double(q.z), double(s));
                }
            }
            for (const highway::Junction& J : highway::junctions())
                if (J.on) std::printf("junction %d %.3f %.3f %.4f %.4f %.3f %s\n", J.kind, double(J.j.x), double(J.j.y), double(J.w.x), double(J.w.y), double(2.0f * highway::kPaved * J.k), J.line >= 0 ? highway::road_id(J.line).c_str() : "-");
        }
        if (!at_file.empty()) {
            std::ifstream f(at_file);
            float x = 0.0f, z = 0.0f;
            while (f >> x >> z) std::printf("%.3f %.3f %.3f %.3f\n", double(x), double(z), double(world_ground_height_natural(x, z, water, 9)), double(world_ground_height(x, z, water, 9)));
        }
        return 0;
    }

    if (check) {
        std::ifstream f(out, std::ios::binary);
        const std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string why;
        // (the place packages' records and home's level are read first, as the game has them before it builds the roads:
        //  what follows is timed as the game's start-up pays it)
        auto t = std::chrono::steady_clock::now();
        highway::roadnet::inputs(water);
        const double t_records = ms_since(t);
        t = std::chrono::steady_clock::now();
        highway::roadnet::inputs(water);
        const double t_sig = ms_since(t);
        t = std::chrono::steady_clock::now();
        if (!highway::roadnet::load(file, water, &why)) { std::printf("%s: NOT a bake of today's inputs - %s\n", out.c_str(), why.c_str()); return 1; }
        const double t_load = ms_since(t);
        const std::string baked = highway::roadnet::state();
        highway::roadnet::reset();
        t = std::chrono::steady_clock::now();
        highway::roadnet::search(water);
        const double t_search = ms_since(t);
        const bool same = highway::roadnet::state() == baked;
        std::printf("%s: a bake of today's inputs; read in %.1f ms (of which the inputs' signature %.1f ms), searched in %.1f ms: %s (the packages' records first: %.0f ms)\n", out.c_str(),
                    t_load, t_sig, t_search, same ? "the same network bit for bit" : "NOT the searched network - write it again", t_records);
        std::ifstream pf(paint_out(out), std::ios::binary);
        const std::string paint_file((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
        const bool paint_same = paint_file == highway::roadnet::paint_text();
        std::printf("%s: %s\n", paint_out(out).c_str(), paint_same ? "today's paint" : "NOT today's paint - write the bake again");
        return same && paint_same ? 0 : 1;
    }

    auto t = std::chrono::steady_clock::now();
    highway::roadnet::search(water);
    const double t_search = ms_since(t);
    const std::vector<uint8_t> file = highway::roadnet::save(water);
    if (file.empty()) { std::printf("no road network was built\n"); return 1; }
    const std::string searched = highway::roadnet::state();
    // (read back into a fresh network: the file must make the same state)
    highway::roadnet::reset();
    std::string why;
    t = std::chrono::steady_clock::now();
    if (!highway::roadnet::load(file, water, &why) || highway::roadnet::state() != searched) {
        std::printf("the bake does not read back as the network it was made from (%s) - not written\n", why.c_str());
        return 1;
    }
    const double t_load = ms_since(t);
    {
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
        if (!o) { std::printf("%s could not be written\n", out.c_str()); return 1; }
    }
    std::printf("%s: %zu bytes, %d roads (searched in %.1f ms; read back in %.1f ms, bit for bit; water %.2f m, inputs %016llx)\n", out.c_str(), file.size(),
                highway::line_count(), t_search, t_load, double(water), static_cast<unsigned long long>(highway::roadnet::inputs(water)));
    // the interchange's paint, from the network read back (the game's)
    highway::roadnet::PaintStats ps;
    const std::string paint = highway::roadnet::paint_text(&ps);
    {
        std::ofstream o(paint_out(out), std::ios::binary | std::ios::trunc);
        o << paint;
        if (!o) { std::printf("%s could not be written\n", paint_out(out).c_str()); return 1; }
    }
    std::printf("%s: %zu bytes - %d ramps, %d edge lines, %d hatched gores\n", paint_out(out).c_str(), paint.size(), ps.ramps, ps.edge_lines, ps.gores);
    return 0;
}
