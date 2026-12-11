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
//   --junctions   write nothing: every junction's arm measured (engine/junction_check.h) - one line each with its
//                 numbers, and what it breaks; with --strict the exit code is 1 when any arm breaks a limit
//   --picture <x> <z> <half> <px> <file.png> [<x> <z> <half> <px> <file.png> ..]
//                 write nothing to the bake: a picture of the roads from straight above, from the builder's own data -
//                 the paving as highway::distance has it (asphalt, dirt, verge), the surface lit from the north-west
//                 with a contour every 10 cm (a twisting edge, a seam in the shelf show as bent or crowded lines),
//                 the centre lines (yellow), the junction records (red: J and its way) and the arms that break a
//                 limit (magenta). Centre (x, z), half its side in metres, its side in pixels.
//   --baked       with --junctions / --picture / --print / --at: the shipped bake as it is (not today's search) - before and after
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
#include "engine/junction_check.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <algorithm>
#include <cmath>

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
// --picture: the roads from above (see the top). One picture: centre, half side (m), side (px).
void picture(float wl, float cx, float cz, float half, int N, const std::string& file, const std::vector<highway::junction_check::Arm>& arms) {
    const float m = 2.0f * half / float(N);
    auto X = [&](int i) { return cx - half + (float(i) + 0.5f) * m; };
    auto Z = [&](int j) { return cz - half + (float(j) + 0.5f) * m; };
    std::vector<float> H(size_t(N) * N), D(size_t(N) * N);
    std::vector<uint8_t> dirt(size_t(N) * N, 0);
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const float x = X(i), z = Z(j);
            float h = 0.0f;
            if (!highway::deck(x, z, h)) h = world_ground_height(x, z, wl, 9);
            H[size_t(j) * N + i] = h;
            D[size_t(j) * N + i] = highway::distance(x, z);
            float d = 0, hh = 0, s = 0; int li = -1;
            if (highway::nearest(x, z, 12.0f, d, hh, s, li)) { const float k = highway::line_width(li); dirt[size_t(j) * N + i] = (std::abs(k - highway::kDirtK) < 0.01f || std::abs(k - highway::kCutK) < 0.01f || std::abs(k - highway::kTrackK) < 0.01f) ? 1 : 0; }
        }
    std::vector<uint8_t> px(size_t(N) * N * 3);
    auto put = [&](int i, int j, glm::vec3 c, float a) {
        if (i < 0 || j < 0 || i >= N || j >= N) return;
        uint8_t* p = &px[(size_t(j) * N + i) * 3];
        for (int k = 0; k < 3; ++k) p[k] = uint8_t(std::clamp(glm::mix(float(p[k]) / 255.0f, c[k], a), 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const size_t q = size_t(j) * N + i;
            const float h = H[q];
            const float hx = H[size_t(j) * N + (std::min)(i + 1, N - 1)] - H[size_t(j) * N + (std::max)(i - 1, 0)];
            const float hz = H[size_t((std::min)(j + 1, N - 1)) * N + i] - H[size_t((std::max)(j - 1, 0)) * N + i];
            const glm::vec3 nrm = glm::normalize(glm::vec3(-hx, 2.0f * m, -hz));
            const float lit = std::clamp(0.35f + 0.75f * glm::dot(nrm, glm::normalize(glm::vec3(-1.0f, 1.6f, -1.0f))), 0.0f, 1.2f);
            const float d = D[q];
            glm::vec3 c = d <= highway::kPaved ? (dirt[q] ? glm::vec3(0.55f, 0.43f, 0.30f) : glm::vec3(0.30f, 0.31f, 0.33f))
                        : d <= highway::kVerge ? glm::vec3(0.62f, 0.58f, 0.50f) : glm::vec3(0.36f, 0.50f, 0.27f);
            c *= lit;
            // (a contour every 10 cm, darker every metre; on the paving and its verge brighter)
            const float f = h / 0.1f, g = std::abs(f - std::round(f));
            const float w = 0.5f * (std::max)(std::abs(hx), std::abs(hz)) / (2.0f * m) * m / 0.1f;      // (the line's width in contour units: a pixel)
            if (g < (std::max)(w, 0.02f) && w < 0.5f) c *= (std::abs(std::fmod(std::round(f), 10.0f)) < 0.5f ? 0.45f : (d <= highway::kVerge ? 0.72f : 0.88f));
            px[q * 3 + 0] = uint8_t(std::clamp(c.x, 0.0f, 1.0f) * 255.0f);
            px[q * 3 + 1] = uint8_t(std::clamp(c.y, 0.0f, 1.0f) * 255.0f);
            px[q * 3 + 2] = uint8_t(std::clamp(c.z, 0.0f, 1.0f) * 255.0f);
        }
    auto pix = [&](glm::vec2 p) { return glm::vec2((p.x - (cx - half)) / m, (p.y - (cz - half)) / m); };
    auto seg = [&](glm::vec2 a, glm::vec2 b, glm::vec3 c, float al) {
        const glm::vec2 pa = pix(a), pb = pix(b);
        const int n = (std::max)(1, int(glm::distance(pa, pb) * 2.0f));
        for (int k = 0; k <= n; ++k) { const glm::vec2 p = glm::mix(pa, pb, float(k) / float(n)); put(int(p.x), int(p.y), c, al); }
    };
    for (const std::string& id : highway::road_ids()) {
        const std::vector<glm::vec3>* p = highway::road_points(id);
        if (!p) continue;
        for (size_t i = 0; i + 1 < p->size(); ++i) seg(glm::vec2((*p)[i].x, (*p)[i].z), glm::vec2((*p)[i + 1].x, (*p)[i + 1].z), glm::vec3(1.0f, 0.85f, 0.1f), 0.8f);
    }
    for (const highway::Junction& J : highway::junctions()) {
        if (!J.on) continue;
        seg(J.j, J.j + J.w * 10.0f, glm::vec3(1.0f, 0.1f, 0.1f), 1.0f);
        for (float a = 0.0f; a < 6.3f; a += 0.1f) seg(J.j + glm::vec2(std::cos(a), std::sin(a)) * 1.2f, J.j + glm::vec2(std::cos(a + 0.1f), std::sin(a + 0.1f)) * 1.2f, glm::vec3(1.0f, 0.1f, 0.1f), 1.0f);
    }
    for (const highway::junction_check::Arm& a : arms) {
        if (a.breaches.empty()) continue;
        const glm::vec2 c = a.at + a.way * (a.foot + a.worst_at);
        for (float r : { 3.0f, 3.4f }) for (float t = 0.0f; t < 6.3f; t += 0.05f) seg(c + glm::vec2(std::cos(t), std::sin(t)) * r, c + glm::vec2(std::cos(t + 0.05f), std::sin(t + 0.05f)) * r, glm::vec3(1.0f, 0.0f, 1.0f), 1.0f);
    }
    if (!stbi_write_png(file.c_str(), N, N, 3, px.data(), N * 3)) std::fprintf(stderr, "could not write %s\n", file.c_str());
    else std::printf("%s: (%.0f, %.0f) +-%.0f m, %d px\n", file.c_str(), double(cx), double(cz), double(half), N);
}
double ms_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
}

int main(int argc, char** argv) {
    float water = highway::roadnet::kWaterLevel;
    std::string out;
    bool check = false, print = false;
    std::string at_file;
    bool junctions = false, strict = false, baked = false;
    struct Pic { float x, z, half; int px; std::string file; };
    std::vector<Pic> pics;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--water") && i + 1 < argc) water = std::strtof(argv[++i], nullptr);
        else if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!std::strcmp(argv[i], "--check")) check = true;
        else if (!std::strcmp(argv[i], "--print")) print = true;
        else if (!std::strcmp(argv[i], "--at") && i + 1 < argc) at_file = argv[++i];
        else if (!std::strcmp(argv[i], "--junctions")) junctions = true;
        else if (!std::strcmp(argv[i], "--strict")) strict = true;
        else if (!std::strcmp(argv[i], "--baked")) baked = true;
        else if (!std::strcmp(argv[i], "--picture") && i + 5 < argc) {
            while (i + 5 < argc && std::strncmp(argv[i + 1], "--", 2) != 0) { Pic p{ std::strtof(argv[i + 1], nullptr), std::strtof(argv[i + 2], nullptr), std::strtof(argv[i + 3], nullptr), std::atoi(argv[i + 4]), argv[i + 5] }; pics.push_back(p); i += 5; }
        }
        else { std::fprintf(stderr, "usage: vibe_roadbake [--check | --print | --at <file> | --junctions [--strict] | --picture <x> <z> <half> <px> <file.png> ..] [--water <m>] [--out <file>]\n"); return 2; }
    }
    if (out.empty()) out = res::where(highway::roadnet::kFile);

    // (the network to look at: today's search, or with --baked the bake in <out> as it is - before / after)
    auto network = [&] {
        if (baked) {
            std::ifstream f(out, std::ios::binary);
            const std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            std::string why;
            highway::roadnet::inputs(water);
            if (!highway::roadnet::load(file, water, &why, true)) { std::fprintf(stderr, "%s: not read (%s) - searched instead\n", out.c_str(), why.c_str()); highway::roadnet::search(water); }
        } else highway::roadnet::search(water);
    };
    if (junctions || !pics.empty()) {
        network();
        const std::vector<highway::junction_check::Arm> arms = highway::junction_check::measure(water);
        int bad = 0;
        if (junctions) {
            for (const highway::junction_check::Arm& a : arms) { std::printf("%s\n", highway::junction_check::describe(a).c_str()); bad += a.breaches.empty() ? 0 : 1; }
            std::printf("%zu arms measured, %d break a limit\n", arms.size(), bad);
        }
        for (const Pic& p : pics) picture(water, p.x, p.z, p.half, p.px, p.file, arms);
        return strict && bad ? 1 : 0;
    }

    if (print || !at_file.empty()) {
        network();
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
