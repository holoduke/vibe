#pragma once
// WHERE THE GAME KEEPS WHAT IT MAKES FOR ITSELF (2026-12-04). Everything a start can make again -
// models' binary copies (cache/mesh), packed textures (cache/tex), level-of-detail and cluster
// files, the driver's compiled pipelines - lives under one folder: "cache" next to the game.
// VIBE_CACHE_DIR=<folder> puts ALL of it somewhere else, and the pipeline cache files with it:
// a test of a FIRST-EVER start points it at an empty folder (with VIBE_TEST_COLD_COMPILE=1 for
// the driver's own cache) and the player's caches are never touched. The region tiles keep
// their own hook too (VIBE_REGION_DIR); settings are not a cache and stay where VIBE_CFG says.
#include <cstdlib>
#include <string>

namespace vibe {

inline const std::string& cache_root() {
    static const std::string r = [] {
        const char* e = std::getenv("VIBE_CACHE_DIR");
        std::string s = (e && *e) ? e : "cache";
        while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
        return s;
    }();
    return r;
}
// cache_path("mesh/x.vmc") -> "cache/mesh/x.vmc"
inline std::string cache_path(const char* rel) { return cache_root() + "/" + rel; }
// A file that sits NEXT to the game (the pipeline cache, its times): there as always, or in the
// throw-away folder when one is given.
inline std::string cache_sibling(const char* name) {
    static const bool moved = [] { const char* e = std::getenv("VIBE_CACHE_DIR"); return e && *e; }();
    return moved ? cache_root() + "/" + name : std::string(name);
}

}  // namespace vibe
