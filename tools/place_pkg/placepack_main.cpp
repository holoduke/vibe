// vibe_placepack <package folder> [--far <metres>] [--out <file>]
//
// A PLACE PACKAGE'S FAR STAND-IN, MADE WHEN THE PACKAGE IS MADE (2026-12-09; engine/place_package.h, engine/far_model.h;
// docs/ARCHITECTURE.md "Places as data"). Until now the game read every package's whole model at start-up to work out
// what it looks like from far away. This tool does that once, at the author's desk: it reads the package's models
// (its `model` lines, or the files its nearest `level` draws), dresses them by the manifest's materials, keeps of every
// group the coarsest level of detail within a thousandth of <metres> (the distance the stand-in is first shown
// from: under half a pixel), leaves out fine detail, glass and what is under about a pixel across, merges by
// material - and writes <id>_far.mesh, groups `far.<material>`, into the package. It prints the manifest lines that
// make the package streamed in two levels. The game then reads the megabytes of the model only when the eye comes near.
//
//   vibe_placepack assets/places/spotting --far 560
//
// vibe_placepack --index <folder of packages>
//
// THE PACKED INDEX (2026-12-09; engine/place_package.h "THE PACKED INDEX AND LAZY MANIFESTS"): one file,
// <folder>/places.index, with every package's record - id, version, folder, plot, reach, its level-file blocks and its
// roads. A game that finds it reads that one file at start-up and opens no package's folder until the player comes
// within reach. Run it again when a package of the folder changed, came or went: the game holds the index to the
// folder at start-up (place_package::index_fresh - the folders, each manifest's bytes, each places and roads file) and
// reads the folders one by one, with a line in the log, when it is out of date. tools/release/stage.sh writes it into
// a release.
//
// vibe_placepack --check <folder of packages>
//
// Says whether the folder's index is still what the folder holds, as the game asks at start-up, and how long asking took.
#include "engine/far_model.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include "game/level.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace vibe;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "vibe_placepack <package folder> [--far <metres>] [--out <file>]\nvibe_placepack --index <folder of packages>\nvibe_placepack --check <folder of packages>\n"); return 2; }
    if (!std::strcmp(argv[1], "--index")) {
        if (argc < 3) { std::fprintf(stderr, "vibe_placepack --index <folder of packages>\n"); return 2; }
        size_t n = 0;
        std::string err;
        if (!place_package::write_index(argv[2], &n, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s/%s written: %zu packages\n", argv[2], place_package::kIndexFile, n);
        return 0;
    }
    if (!std::strcmp(argv[1], "--check")) {      // is the folder's index still what the folder holds? (what the game asks at start-up)
        if (argc < 3) { std::fprintf(stderr, "vibe_placepack --check <folder of packages>\n"); return 2; }
        const std::string dir = argv[2];
        std::vector<place_package::Record> recs;
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        if (!place_package::read_index(dir + "/" + place_package::kIndexFile, dir, recs, &err)) { std::printf("%s/%s: not read - %s\n", dir.c_str(), place_package::kIndexFile, err.c_str()); return 1; }
        const auto t1 = std::chrono::steady_clock::now();
        const bool fresh = place_package::index_fresh(dir, recs, &err);
        const auto t2 = std::chrono::steady_clock::now();
        std::printf("%s/%s: %zu records read in %.1f ms, held to the folder in %.1f ms: %s\n", dir.c_str(), place_package::kIndexFile, recs.size(),
                    std::chrono::duration<double, std::milli>(t1 - t0).count(), std::chrono::duration<double, std::milli>(t2 - t1).count(), fresh ? "up to date" : err.c_str());
        return fresh ? 0 : 1;
    }
    const std::string folder = argv[1];
    float far_m = place_package::kModelFree;
    std::string out_name;
    for (int i = 2; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--far")) far_m = float(std::atof(argv[i + 1]));
        else if (!std::strcmp(argv[i], "--out")) out_name = argv[i + 1];
        else { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    place_package::Package p;
    std::string err;
    // (read without the check that every named file is there: the stand-in the manifest names may be the file made here)
    const res::Blob man = res::read("file:" + folder + "/place.pkg");
    if (!man.ok || !place_package::parse(man.text(), p, &err)) { std::fprintf(stderr, "%s: %s\n", folder.c_str(), man.ok ? err.c_str() : man.error.c_str()); return 1; }
    p.root = folder;
    res::mount(p.id, folder);
    if (out_name.empty()) out_name = p.id + "_far.mesh";
    // the files of the nearest level (a package with `model` lines: all of them)
    std::vector<std::string> files;
    if (!p.levels.empty())
        for (const place_package::DrawRef& d : p.levels[0].draw) {
            const std::string& f = p.streams[size_t(d.stream)].file;
            bool have = false;
            for (const std::string& g : files) have = have || g == f;
            if (!have && f != out_name) files.push_back(f);
        }
    if (files.empty()) { std::fprintf(stderr, "%s: no model\n", p.id.c_str()); return 1; }
    std::vector<game::LevelMesh> parts;
    std::map<int, std::string> mat_of;          // a dressed part's number -> its material's name
    std::vector<const place_package::Material*> mats;
    static const place_package::Material kPlain{ "plain", -1, glm::vec3(0.5f), glm::vec3(0.0f), 1.0f };
    for (const std::string& f : files) {
        for (game::MeshGroup& g : game::load_mesh_groups(res::resolve(p.uri(f)).c_str())) {
            if (g.mesh.idx.empty()) continue;
            // (only what the nearest level draws of the file)
            const size_t dot = g.name.find('.');
            const std::string set = dot == std::string::npos ? std::string() : g.name.substr(0, dot);
            bool drawn = false;
            for (const place_package::DrawRef& d : p.levels[0].draw) drawn = drawn || (p.streams[size_t(d.stream)].file == f && (d.set == "*" || d.set == set));
            if (!drawn) continue;
            std::string mat = dot == std::string::npos ? g.name : g.name.substr(dot + 1);
            game::LevelMesh& m = g.mesh;
            if (mat.rfind("sway_", 0) == 0) continue;      // (cloth in the wind: not in a far stand-in)
            if (const size_t at = mat.find('@'); at != std::string::npos) { m.show_m = float(std::atof(mat.c_str() + at + 1)); mat.resize(at); }
            else if (set.size() > 2 && set[0] == 'd' && set[1] >= '0' && set[1] <= '9') m.show_m = float(std::atof(set.c_str() + 1));
            const place_package::Material* mt = p.material(set, mat);
            if (mt && mt->near_m > 0.0f && m.show_m <= 0.0f) m.show_m = mt->near_m;      // (the material's `near`: fine detail - not in a far stand-in)
            if (!mt) { std::fprintf(stderr, "%s: group %s has no material in the manifest (plain grey)\n", p.id.c_str(), g.name.c_str()); mt = &kPlain; }
            // (the merge is by what a part looks like: give every material its own number so that two of the same
            //  colour stay two groups with their names)
            size_t k = 0;
            while (k < mats.size() && mats[k] != mt) ++k;
            if (k == mats.size()) mats.push_back(mt);
            m.tex_albedo = int(k); m.tex_normal = mt->tex;
            if (mt->tex == -3) m.tex_albedo = -3;                  // (glass: left out)
            m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
            for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
            parts.push_back(std::move(m));
        }
    }
    far_model::Stats st;
    const std::vector<game::LevelMesh> fm = far_model::build(parts, 0.001f * far_m, 0.0015f * far_m, &st);
    const std::string path = folder + "/" + out_name;
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); return 1; }
    size_t tris = 0;
    for (const game::LevelMesh& m : fm) {
        if (m.idx.size() < 3 || m.tex_albedo < 0 || size_t(m.tex_albedo) >= mats.size()) continue;
        std::fprintf(fp, "mesh far.%s %zu\n", mats[size_t(m.tex_albedo)]->name.c_str(), m.idx.size() / 3);
        for (const uint32_t i : m.idx) {
            const auto& v = m.verts[i];
            std::fprintf(fp, "%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n", double(v.p.x), double(v.p.y), double(v.p.z), double(v.n.x), double(v.n.y), double(v.n.z), double(v.u), double(v.v));
        }
        tris += m.idx.size() / 3;
    }
    std::fclose(fp);
    std::printf("%s: %s written - %zu of %zu groups, %zu of %zu triangles, in %zu parts (one a material), for %.0f m and beyond\n",
                p.id.c_str(), path.c_str(), st.groups_kept, st.groups_in, tris, st.tris_in, fm.size(), double(far_m));
    std::printf("In place.pkg (format 2), in place of its `model` lines:\n");
    std::printf("  stream far  %s read 6000 free 7000\n", out_name.c_str());
    for (size_t i = 0; i < files.size(); ++i) std::printf("  stream main%s %s read %.0f free %.0f\n", files.size() > 1 ? std::to_string(i).c_str() : "", files[i].c_str(), double(far_m) + 60.0, double(far_m) + 200.0);
    std::printf("  level near in %.0f out %.0f draw main:*\n  level far draw far:*\n", double(far_m) - 80.0, double(far_m));
    return 0;
}
