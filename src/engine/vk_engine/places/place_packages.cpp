// THE PLACE PACKAGES in the game (2026-12-07, the engine round; engine/place_package.h says what a package is).
//
//   place_packages     at start-up, after the beach (rocket.cpp place_launch_site): hands every package of this run
//                      (place_package::active(), the same set places::home() took the outlines and ground from) to
//                      the one loader, vk_engine/places/package_stream.cpp. Since 2026-12-09 NO MODEL IS READ HERE:
//                      every package is streamed - its files read on workers when the eye comes within their reach,
//                      found through the places' index (engine/place_index.h) - and only its sidecar (colliders,
//                      lamps, roofs, pads: a few kilobytes) is read at start-up. A package with plain `model` lines
//                      is streamed as one level without a far stand-in (place_package.h kModelRead).
//                      (Until then a package's models went into the level's meshes here, and the places stream -
//                      state/place_stream.h - read each one at start-up to make its far version.)
// Hooks: VIBE_PLACE_PACKAGES=<folder>[;...] (packages from outside assets/: engine/place_package.cpp),
// VIBE_NO_PLACE_PACKAGES=1, VIBE_NO_PLACE=<id>[,..] (place_package.cpp), and package_stream.cpp's.
#include "engine/vk_engine/internal.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include "engine/terrain.h"
#include "engine/world_places.h"

#include <chrono>
#include <cstdlib>

namespace vibe {

void VulkanEngine::place_packages() {
    // (a worker's read through the resource layer runs as a streaming job: engine/jobs.h)
    res::set_worker_wrap([](const std::function<void()>& f) { jobs::Background bg; f(); });
    if (std::getenv("VIBE_NO_PLACE_PACKAGES")) return;      // VIBE_NO_PLACE_PACKAGES=1: no place package's model or sidecar is placed (their outlines and ground are in the level file all the same)
    const auto t0 = std::chrono::steady_clock::now();
    const auto& pk = place_package::records();
    // (for a package's author, with VIBE_LOG_PLACE: the land round it without the place - is `at` a sensible height?)
    for (const place_package::Record& p : pk)
        if (const places::Place* pl = places::home().find(p.id); pl && pl->has_at && place_package::hook_names(std::getenv("VIBE_LOG_PLACE"), p.id)) {
            const glm::vec3 b = pl->at;
            auto nat = [&](float x, float z) { return double(world_ground_height_natural(x, z, rt_.water_level, rt_.terrain_raymarch_octaves)); };
            log::infof("[packages] %s: the natural ground at its `at` %.2f m, 45 m to each side %.2f %.2f %.2f %.2f; its `at` is at %.2f", p.id.c_str(),
                       nat(b.x, b.z), nat(b.x - 45.0f, b.z), nat(b.x + 45.0f, b.z), nat(b.x, b.z - 45.0f), nat(b.x, b.z + 45.0f), double(b.y));
        }
    pkg_stream_init();
    log::infof("[packages] %zu package(s), %zu manifests read: the index, and the sidecars of those within reach, in %.1f ms - no model read", pk.size(), place_package::opened(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

}  // namespace vibe
