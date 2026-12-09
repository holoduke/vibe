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
//   vibe-place <format>          the manifest's format: 1 or 2. A newer one is refused (an old build does not guess)
//   id <word>                    the package's name (letters, digits, _ -): its files are pkg:<id>/<path>
//   version <n>                  the content's version: of two copies of one id the higher stands (a fetched copy in
//                                cache: replaces a shipped one by being newer)
//   places <file>                its block(s) of the level file: outline, claims, ground, `at` (where the model stands)
//   model <file>                 a model (.mesh, or its packed copy) placed at the place's `at`, groups `<zone>.<material>`
//   col <file>                   its sidecar at the same `at`: box / light / shelter / deck / pad lines (pad: paving cars drive and stand on)
//   material <name> <slot> <r> <g> <b> [tile <m>] [glow <r> <g> <b>]
//                                how the model's groups of that material are dressed: a texture slot (negative: a
//                                finish of cube_surface_helpers.glsl, -1 painted), a tint, metres a repeat, a glow
//                                [own <r> <g> <b>] a little light of its own (a lit room's wall), not a lamp
//                                [day] as bright by day (a sign indoors) [nolod] no coarser levels (thin strips)
//                                [night window <r> <g> <b> | room <r> <g> <b> | lamp <off> <on>] what the night does:
//                                a coarse model's glass lights up, a room's walls gain that light, a lamp's glow
//                                goes from <off> x to <on> x its own.
//                                The name may be `<set>.<material>`: that set's groups only (looked up first).
//   roads <file>                 its roads into the road network (engine/place_roads.h: an access road as a centre
//                                line and a width class), built with the other roads at start-up
//   nav <file> | tex <file>      further content, named for the systems that will read it (kept; not read yet)
//
// FORMAT 2 (2026-12-09): A PLACE IN SEVERAL DETAIL LEVELS, STREAMED (vk_engine/places/package_stream.cpp). A package
// with `stream` lines is not put into the level's meshes: nothing of its models is read at start-up. A group of a
// streamed model is `<set>.<material>[@<metres>]` (`@`: fine detail, drawn only that near).
//   box <name> <x0> <z0> <x1> <z1> [top <y>]
//                                a box on the ground in the place's own frame (from its `at`; `top`: its roof, so
//                                that the distance counts height over it). `plot` is always there: the outline's box
//                                (`box plot ..` in a manifest replaces it: a place whose outline is a rule in code - a
//                                pit, an airfield - says the box its distances count from)
//   stream <name> <file> read <m> free <m> [from <box>] [after <stream>]
//                                a model file: read on a worker when the eye is within `read` of the box (default
//                                plot), given back beyond `free`; `after`: only while that stream is in
//   level <name> [in <m> out <m>] draw <stream>:<set>[,<set>..] .. [cars] [carboxes]
//                                the levels, NEAREST FIRST; a level is drawn within `in` of the plot and left
//                                beyond `out` (slack: no flicker); the last has no distances. `*` = every set.
//                                `cars`: the parked cars as the game's car models; `carboxes`: as two boxes each
//   detail <name> in <m> out <m> [from <box>] with <level> draw <stream>:<set>..
//                                more on top of a level (a building's dressing), by the distance to its own box
//   parked take <far> <near> with <stream>
//                                parked cars on the sidecar's `bay x y z yaw toward` lines: the share of bays
//                                taken where `toward` is 0 and where it is 1; their models are read with <stream>
//   lamps code                   the sidecar's `light` lines are not lanterns of the loader: the place's own code (hooked
//                                by its id) reads them and lights them its way
//   roomlights <fade0> <fade1> [from <box>] [night]
//                                the sidecar's `lightin x y z [strength]` lamps, day and night, while the nearest
//                                level is drawn: each fades out between the two distances
//                                (`night`: only at night, as lanterns within <fade1> - a yard's cabins, where nobody walks in by day)
// A streamed package's sidecar also takes: `lightin`, `bay`, `nograss x0 z0 x1 z1`, `planter` / `pot` / `plant`
// (garden.h), and a sixth number on `shelter` (metres of paving round it kept clear of snow).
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

constexpr int kFormat = 2;
// A package with `model` lines: each model is read within kModelRead of its plot and given back beyond kModelFree
// (what the places stream did for them until 2026-12-09: 420 / 560 m).
constexpr float kModelRead = 480.0f, kModelFree = 620.0f;

struct Material {
    std::string name;
    int tex = -1;
    glm::vec3 tint{1.0f}, glow{0.0f};
    float tile = 1.0f;
    bool  full = false;                     // `glow`: self-lit all over (a sign, a lamp's lens)
    bool  by_day = false, nolod = false;
    enum Night : int { kNone = 0, kWindow = 1, kRoom = 2, kLamp = 3 };
    int   night = kNone;
    glm::vec3 night_v{0.0f};                // window, room: the light; lamp: x off, y on
};
struct Box { std::string name; float x0 = 0, z0 = 0, x1 = 0, z1 = 0; bool has_top = false; float top = 0; };
struct Stream { std::string name, file; float read = 0, free_m = 0; int box = 0, after = -1; };
struct DrawRef { int stream = -1; std::string set; };      // set "*": every group of the file
struct Level { std::string name; float in = 0, out = 0; std::vector<DrawRef> draw; bool cars = false, carboxes = false; };
struct Detail { std::string name; float in = 0, out = 0; int box = 0, with = 0; std::vector<DrawRef> draw; };
struct Parked { bool on = false; float take_far = 0, take_near = 0; int stream = -1; };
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
    // format 2: the streamed form (boxes[0] is `plot`: the game takes it from the place's outline)
    std::vector<Box> boxes{ Box{ "plot" } };
    std::vector<Stream> streams;
    std::vector<Level> levels;
    std::vector<Detail> details;
    Parked parked;
    bool  lamps_code = false;                 // `lamps code`: the sidecar's `light` lines are lit by the place's own code, not as lanterns
    bool  roomlights = false, room_night = false; float room_fade0 = 60.0f, room_fade1 = 90.0f; int room_box = 0;
    bool plot_given = false;                                  // `box plot ..`: the manifest's own, not the outline's
    bool implicit = false;                                    // its streams were made from `model` lines (no far stand-in)
    bool streamed() const { return !streams.empty(); }
    bool is_model(std::string_view file) const { for (const Stream& s : streams) if (s.file == file) return true; return false; }
    int box_at(std::string_view name) const;
    int stream_at(std::string_view name) const;
    std::string file_of(std::string_view kind) const;         // `roads` / `nav` / `tex`: its file ("" none)
    // A group's material: `<set>.<material>` first, then `<material>`.
    const Material* material(std::string_view set, std::string_view name) const;
    std::vector<FileSum> files;
    bool sealed() const { return !files.empty(); }
    std::string uri(const std::string& file) const { return "pkg:" + id + "/" + file; }
    const Material* material(std::string_view name) const;
    std::vector<std::string> named_files() const;      // every file the manifest names (not counting `file` lines)
};

// The manifest's text -> a package (false, and why with its line, when a line is not understood).
bool parse(std::string_view text, Package& out, std::string* error = nullptr);
// The manifest in `folder` (a local path): read, parsed, mounted as pkg:<id>/, and - if sealed - every file checked.
// `models_too` false: the models' checksums are left to the worker that reads each (verify_file) - they must only be there.
bool load(const std::string& folder, Package& out, std::string* error = nullptr, bool models_too = true);
std::future<bool> load_async(const std::string& folder, Package& out, std::string* error);
// Every file of a sealed package against its size and checksum (false: the first that is missing or differs).
bool verify(const Package& p, std::string* error = nullptr, bool models_too = true);
// One file of it against the manifest's size and checksum (true for a working copy: it has none).
bool verify_file(const Package& p, const std::string& file, std::string* error = nullptr);
// The text of its level-file block(s) ("" when it has none).
std::string level_text(const Package& p);

// Whether a hook's value (a list of ids with commas; `all` or `1`: every package) names this package, and the number
// after `<id>:` in such a list (VIBE_NO_PLACE=mall,spotting   VIBE_PLACE_LOD=mall:1).
bool hook_names(const char* value, std::string_view id);
int  hook_value(const char* value, std::string_view id, int fallback);

// The package folders under `dir` (a folder that holds place.pkg itself counts as one).
std::vector<std::string> folders(const std::string& dir);
// Every package found (see above), loaded and checked; of one id the newest. Logged: what was taken, what refused.
std::vector<Package> discover();

// The packages of this run (discover's, once: places::home() and the engine's loader read the same set).
const std::vector<Package>& active();

}  // namespace vibe::place_package
