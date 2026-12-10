// vibe_navbake <package folder> [<package folder> ...] | --all [<folder of packages>]
//
// A PLACE PACKAGE'S NAVMESH, BAKED INTO THE PACKAGE (2026-12-10; src/nav/nav_file.h; docs/ARCHITECTURE.md "Navigation").
// Reads the package's manifest and its sidecars (`col`: boxes and flat pads), builds every navmesh tile of them in the
// package's own frame (src/nav/nav_build.h: the voxels, the layers, the cover points), writes <id>.navtiles into the
// package and adds `navmesh <id>.navtiles` to its manifest when that line is not there yet. Run it again whenever the
// package's colliders change (the script that makes the place, then this); the packed index notices a new bake
// (place_package::index_fresh) - write it again with vibe_placepack --index.
//
//   vibe_navbake assets/places/mall
//   vibe_navbake --all            (every package under assets/places that has a `col`)
//
// Designs on plots (a quarter of houses): every plot's copy of its design's sidecar - boxes and flat pads carried by
// its quarter turns, a pad at the plot's level - as package_stream.cpp puts them in the game (engine/place_plots.h).
#include "engine/place_package.h"
#include "engine/place_plots.h"
#include "engine/resource.h"
#include "nav/nav_file.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace vibe;
namespace fs = std::filesystem;

namespace {
std::string read_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int bake(const std::string& folder) {
    place_package::Package p;
    std::string err;
    const std::string manifest = read_text(folder + "/place.pkg");
    if (manifest.empty() || !place_package::parse(manifest, p, &err)) { std::printf("%s: not a place package (%s)\n", folder.c_str(), err.c_str()); return 1; }
    std::vector<nav::Box> boxes;
    for (const std::string& c : p.cols) nav::col_boxes(read_text(folder + "/" + c), boxes);
    // designs on plots: each plot's copy of its design's boxes and flat pads (package_stream.cpp does the same)
    size_t plotted = 0;
    for (const place_package::Plot& pp : p.plots) {
        if (pp.design < 0 || size_t(pp.design) >= p.designs.size() || p.designs[size_t(pp.design)].col.empty()) continue;
        std::vector<nav::Box> d;
        nav::col_boxes(read_text(folder + "/" + p.designs[size_t(pp.design)].col), d);
        const plots::Placement L{ pp.at, pp.turns, pp.mirror };
        for (nav::Box b : d) {
            const bool pad = b.lo.y == -0.7f;                          // (a flat pad: a slab at the plot's level)
            glm::vec3 lo, hi;
            plots::box_to_site(L, b.lo, b.hi, lo, hi);
            if (pad) { lo.y = -0.7f; hi.y = pp.at.y + b.hi.y; }
            boxes.push_back({ lo, hi, b.area });
            ++plotted;
        }
    }
    if (boxes.empty()) { std::printf("%s (%s): no colliders - nothing to bake\n", folder.c_str(), p.id.c_str()); return 0; }
    float ms = 0.0f;
    const nav::Baked bk = nav::bake_boxes(boxes, &ms);
    const std::string name = p.id + ".navtiles";
    std::string why;
    if (!nav::write_baked(folder + "/" + name, bk, &why)) { std::printf("%s: %s\n", folder.c_str(), why.c_str()); return 1; }
    size_t layers = 0, bytes = 0, cover = 0;
    for (const nav::TileLayers& t : bk.tiles) { layers += t.layers.size(); for (const auto& l : t.layers) bytes += l.size(); cover += t.cover.size(); }
    if (plotted) std::printf("  (%zu of them from %zu plots)\n", plotted, p.plots.size());
    std::printf("%s: %zu boxes -> %zu tiles, %zu layers, %zu cover points, %.0f KB, in %.0f ms (%.1f ms a tile on %u threads)\n",
                p.id.c_str(), boxes.size(), bk.tiles.size(), layers, cover, double(fs::file_size(folder + "/" + name)) / 1024.0, double(ms),
                bk.tiles.empty() ? 0.0 : double(ms) / double(bk.tiles.size()), 8u);
    if (p.file_of("navmesh").empty()) {
        std::ofstream m(folder + "/place.pkg", std::ios::binary | std::ios::app);
        m << (manifest.empty() || manifest.back() == '\n' ? "" : "\n")
          << "# The navmesh people walk on (vibe_navbake, src/nav/nav_file.h): baked from the colliders above, in the place's frame.\n"
          << "navmesh " << name << "\n";
        std::printf("  added `navmesh %s` to %s/place.pkg\n", name.c_str(), folder.c_str());
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("vibe_navbake <package folder> ... | --all [<folder of packages>]\n"); return 2; }
    int bad = 0;
    if (!std::strcmp(argv[1], "--all")) {
        const std::string root = argc > 2 ? argv[2] : "assets/places";
        for (const auto& e : fs::directory_iterator(root))
            if (e.is_directory() && fs::exists(e.path() / "place.pkg")) bad += bake(e.path().generic_string());
    } else {
        for (int i = 1; i < argc; ++i) bad += bake(argv[i]);
    }
    return bad ? 1 : 0;
}
