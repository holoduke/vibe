#pragma once
// A PLACE AS A PACKAGE OF DATA (2026-12-07, the engine round; docs/ARCHITECTURE.md "The engine round").
//
// The owner: "make sure our custom non-procedural stuff can be loaded in the future from external resources, so we
// can have a massive world". A place - what somebody built on the procedural planet - is a FOLDER with a manifest,
// `place.pkg`, and the files it names. Nothing in code names the place: its outline, claims and ground are blocks of
// the level file's syntax (engine/world_places.h), its model goes into the level's meshes and so through the places
// stream (state/place_stream.h: a far version, levels of detail, far cards by 64 m cell - by the pipeline, not by hand),
// its colliders, lamps, roofs and walkways come from a sidecar of the .col syntax. Every file is read through the
// resource layer (engine/resource.h) as pkg:<id>/<file>, so where the folder lies - shipped, fetched into the cache, a
// test's temporary folder - does not matter.
//
// THE MANIFEST (one statement a line, '#' starts a comment):
//   vibe-place <format>          the manifest's format: 1. A newer one is refused (an old build does not guess)
//   id <word>                    the package's name (letters, digits, _ -): its files are pkg:<id>/<path>
//   version <n>                  the content's version: of two copies of one id the higher stands (a fetched copy in
//                                cache: replaces a shipped one by being newer)
//   places <file>                its block(s) of the level file: outline, claims, ground, `at` (where the model stands)
//   model <file>                 a model (.mesh, or its packed copy) placed at the place's `at`, groups `<zone>.<material>`
//   col <file>                   its sidecar at the same `at`: box / light / shelter / deck / pad lines (pad: paving cars drive and stand on)
//   material <name> <slot> <r> <g> <b> [tile <m>] [glow <r> <g> <b>]
//                                how the model's groups of that material are dressed: a texture slot (negative: a
//                                finish of cube_surface_helpers.glsl, -1 painted), a tint, metres a repeat, a glow
//   nav <file> | roads <file> | tex <file>
//                                further content, named for the systems that will read it (kept; not read yet)
//   file <path> <bytes> <fnv1a64>
//                                a file of the package with its size and checksum (resource.h fnv1a64, 16 hex digits).
//                                A package with file lines is SEALED: every file it names must be listed, and every
//                                listed file must match - else nothing of it is used (a half-fetched place is worse
//                                than none). Without file lines it is a working copy (a shipped place being authored).
//
// WHERE PACKAGES ARE FOUND (discover): every folder under asset:places/ and cache:places/, and the folders named in
// VIBE_PLACE_PACKAGES (';' between them; a folder that holds place.pkg itself, or holds such folders). Of one id the
// highest version wins; on a tie the cache's (fetched) copy. A server client plugs in through res::set_fetch: it is
// told the URI of a missing file and puts it into cache:places/<id>/; the next discover finds it (nothing in the
// engine downloads; "How a server would plug in" in ARCHITECTURE.md).
// No engine types: tests/test_place_package.cpp.

#include "engine/resource.h"

#include <glm/glm.hpp>

#include <future>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::place_package {

constexpr int kFormat = 1;

struct Material {
    std::string name;
    int tex = -1;
    glm::vec3 tint{1.0f}, glow{0.0f};
    float tile = 1.0f;
};
struct FileSum { std::string path; uint64_t bytes = 0, sum = 0; };

struct Package {
    int format = 0;
    std::string id;
    int version = 0;
    std::string root;                       // the folder (a local path)
    std::string places;                     // its level-file block(s): a file of the package
    std::vector<std::string> models, cols;
    std::vector<Material> materials;
    std::vector<std::pair<std::string, std::string>> other;     // (kind, file): nav, roads, tex
    std::vector<FileSum> files;
    bool sealed() const { return !files.empty(); }
    std::string uri(const std::string& file) const { return "pkg:" + id + "/" + file; }
    const Material* material(std::string_view name) const;
    std::vector<std::string> named_files() const;      // every file the manifest names (not counting `file` lines)
};

// The manifest's text -> a package (false, and why with its line, when a line is not understood).
bool parse(std::string_view text, Package& out, std::string* error = nullptr);
// The manifest in `folder` (a local path): read, parsed, mounted as pkg:<id>/, and - if sealed - every file checked.
bool load(const std::string& folder, Package& out, std::string* error = nullptr);
std::future<bool> load_async(const std::string& folder, Package& out, std::string* error);
// Every file of a sealed package against its size and checksum (false: the first that is missing or differs).
bool verify(const Package& p, std::string* error = nullptr);
// The text of its level-file block(s) ("" when it has none).
std::string level_text(const Package& p);

// The package folders under `dir` (a folder that holds place.pkg itself counts as one).
std::vector<std::string> folders(const std::string& dir);
// Every package found (see above), loaded and checked; of one id the newest. Logged: what was taken, what refused.
std::vector<Package> discover();

// The packages of this run (discover's, once: places::home() and the engine's loader read the same set).
const std::vector<Package>& active();

}  // namespace vibe::place_package
