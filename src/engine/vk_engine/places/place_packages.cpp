// THE PLACE PACKAGES in the game (2026-12-07, the engine round; engine/place_package.h says what a package is).
//
//   place_packages     at start-up, after the beach (rocket.cpp place_launch_site): every package of this run
//                      (place_package::active(), the same set places::home() took the outlines and ground from) -
//                      its models read on workers through the resource layer (pkg:<id>/<file>), dressed by the
//                      manifest's materials, placed at the place's `at` and handed to the level's meshes. From there
//                      nothing is the package's own: THE PLACES STREAM (state/place_stream.h) gives every part its far
//                      version and its levels of detail and streams it in and out by distance, the far cards
//                      (part_impostor.cpp) group what is far by 64 m cell. Its sidecars: colliders into the level's
//                      list (collision before the picture: static_cells.h), lamps into the lanterns' list, roofs, walks
//                      (no grass on them: engine/ground_cover.h).
// A group of a model is `<zone>.<material>`, as the beach's: a zone `d<metres>_<name>` is fine detail drawn within that
// distance; a material the manifest does not name is drawn plain grey and logged.
// Hooks: VIBE_PLACE_PACKAGES=<folder>[;...] (packages from outside assets/: engine/place_package.cpp), VIBE_NO_PLACE_PACKAGES=1.
#include "engine/vk_engine/internal.h"
#include "engine/ground_cover.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include "engine/terrain.h"
#include "engine/world_places.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <string>
#include <vector>

namespace vibe {

void VulkanEngine::place_packages() {
    // (a worker's read through the resource layer runs as a streaming job: engine/jobs.h)
    res::set_worker_wrap([](const std::function<void()>& f) { jobs::Background bg; f(); });
    if (std::getenv("VIBE_NO_PLACE_PACKAGES")) return;      // VIBE_NO_PLACE_PACKAGES=1: no place package's model or sidecar is placed (their outlines and ground are in the level file all the same)
    const auto& pk = place_package::active();
    if (pk.empty()) return;
    pkg_stream_init();                                      // (the packages in several streamed levels: package_stream.cpp - nothing of their models is read here)
    const auto t0 = std::chrono::steady_clock::now();
    struct Job { const place_package::Package* p; std::string file; std::future<std::vector<game::MeshGroup>> f; };
    std::vector<Job> jobs_list;
    for (const place_package::Package& p : pk)
        for (const std::string& m : p.models) {
            const std::string path = res::resolve(p.uri(m));
            if (path.empty()) { log::warnf("[packages] %s: %s not there", p.id.c_str(), m.c_str()); continue; }
            jobs_list.push_back({ &p, m, std::async(std::launch::async, [path]() { jobs::Background bg; return game::load_mesh_groups(path.c_str()); }) });
        }
    for (Job& j : jobs_list) {
        const place_package::Package& p = *j.p;
        const places::Place* pl = places::home().find(p.id);
        if (!pl || !pl->has_at) { log::warnf("[packages] %s: no place `%s` with an `at` in its places file - its model is not placed", p.id.c_str(), p.id.c_str()); j.f.wait(); continue; }
        const glm::vec3 base = pl->at;
        std::vector<game::MeshGroup> groups = j.f.get();
        // (for its author: the land round it without the place - is `at` a sensible height?)
        log::infof("[packages] %s: the natural ground at its `at` %.2f m, 45 m to each side %.2f %.2f %.2f %.2f; its `at` is at %.2f", p.id.c_str(),
                   double(world_ground_height_natural(base.x, base.z, rt_.water_level, rt_.terrain_raymarch_octaves)),
                   double(world_ground_height_natural(base.x - 45.0f, base.z, rt_.water_level, rt_.terrain_raymarch_octaves)), double(world_ground_height_natural(base.x + 45.0f, base.z, rt_.water_level, rt_.terrain_raymarch_octaves)),
                   double(world_ground_height_natural(base.x, base.z - 45.0f, rt_.water_level, rt_.terrain_raymarch_octaves)), double(world_ground_height_natural(base.x, base.z + 45.0f, rt_.water_level, rt_.terrain_raymarch_octaves)), double(base.y));
        size_t tris = 0, parts = 0, unknown = 0;
        for (game::MeshGroup& g : groups) {
            if (g.mesh.idx.empty()) continue;
            game::LevelMesh& m = g.mesh;
            const size_t dot = g.name.find('.');
            const std::string mat = dot == std::string::npos ? g.name : g.name.substr(dot + 1);
            if (dot != std::string::npos && g.name.size() > 2 && g.name[0] == 'd' && g.name[1] >= '0' && g.name[1] <= '9') m.show_m = float(std::atof(g.name.c_str() + 1));
            const place_package::Material* mt = p.material(mat);
            static const place_package::Material kPlain{ "", -1, glm::vec3(0.5f), glm::vec3(0.0f), 1.0f };
            if (!mt) { ++unknown; mt = &kPlain; log::warnf("[packages] %s: no material `%s` in its manifest (group %s): plain grey", p.id.c_str(), mat.c_str(), g.name.c_str()); }
            m.tex_albedo = m.tex_normal = mt->tex;
            m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
            m.emissive = mt->glow; m.full_emissive = mt->full; m.lit_by_day = mt->by_day;
            m.relief = 0.0f;
            m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
            for (auto& v : m.verts) { v.p += base; v.u /= mt->tile; v.v /= mt->tile; m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
            tris += m.idx.size() / 3; ++parts;
            world_.meshes.push_back(std::move(m));
        }
        log::infof("[packages] %s: %s placed at (%.1f, %.2f, %.1f) - %zu parts, %zu triangles%s (the places stream makes its far version and levels)",
                   p.id.c_str(), j.file.c_str(), double(base.x), double(base.y), double(base.z), parts, tris, unknown ? " - SOME GROUPS WITHOUT A MATERIAL" : "");
    }
    for (const place_package::Package& p : pk) {
        if (p.streamed()) continue;
        const places::Place* pl = places::home().find(p.id);
        if (!pl || !pl->has_at) continue;
        const glm::vec3 base = pl->at;
        int boxes = 0, lamps = 0, roofs = 0, pads = 0;
        std::vector<cover::Strip> decks;
        for (const std::string& c : p.cols) {
            const res::Blob b = res::read(p.uri(c));
            if (!b.ok) { log::warnf("[packages] %s: %s", p.id.c_str(), b.error.c_str()); continue; }
            size_t a = 0;
            const std::string_view t = b.text();
            while (a < t.size()) {
                size_t e = t.find('\n', a);
                if (e == std::string_view::npos) e = t.size();
                const std::string line(t.substr(a, e - a));
                a = e + 1;
                glm::vec3 p0, p1; float top = 0.0f, h0 = 0.0f, h1 = 0.0f;
                if (std::sscanf(line.c_str(), "box %f %f %f %f %f %f", &p0.x, &p0.y, &p0.z, &p1.x, &p1.y, &p1.z) == 6) { world_.aabbs.push_back({ base + glm::min(p0, p1), base + glm::max(p0, p1) }); ++boxes; }
                else if (std::sscanf(line.c_str(), "light %f %f %f", &p0.x, &p0.y, &p0.z) == 3) { lamp_lights_.push_back(base + p0); ++lamps; }
                // PAVING A CAR DRIVES AND STANDS ON (2026-12-07, the owner: "saw some cars in the spotting place parked inside the
                // concrete"): `pad x0 z0 x1 z1 h0 h1` - its top from h0 at x0 to h1 at x1 - as the airfield's and the quarter's
                // sidecars have it. A package's ground is sunk under its paving (the places' `ground sink`); without the pad
                // the cars stood on that sunk ground, 45 cm into the gravel. car_ground / the drive patch take the pads.
                else if (std::sscanf(line.c_str(), "pad %f %f %f %f %f %f", &p0.x, &p0.z, &p1.x, &p1.z, &h0, &h1) == 6) {
                    drive_pads_.push_back({ base.x + p0.x, base.z + p0.z, base.x + p1.x, base.z + p1.z, base.y + h0, base.y + h1 });
                    paved_colliders(world_.aabbs, base, p0.x, p0.z, p1.x, p1.z, h0, h1, -0.7f);      // (solid, as every paving: rocket.cpp paved_colliders)
                    ++pads;
                }
                else if (std::sscanf(line.c_str(), "shelter %f %f %f %f %f", &p0.x, &p0.z, &p1.x, &p1.z, &top) == 5) {
                    shelters_.push_back({ glm::vec2(base.x + p0.x, base.z + p0.z), glm::vec2(base.x + p1.x, base.z + p1.z), base.y + top, 0.0f }); ++roofs;
                } else if (cover::Strip st; cover::parse_line(line.c_str(), base, st)) decks.push_back(st);
            }
        }
        if (!decks.empty()) cover::home().set(p.id, decks);
        log::infof("[packages] %s: %d colliders, %d lamps, %d roofs, %zu walks, %d pads", p.id.c_str(), boxes, lamps, roofs, decks.size(), pads);
    }
    log::infof("[packages] %zu package(s) placed in %.0f ms", pk.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

}  // namespace vibe
