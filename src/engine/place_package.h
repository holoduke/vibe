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
//                                [near <m>] fine detail: its groups are drawn only within that distance (as a group's own
//                                `@<m>`), and a group of it wider than 256 m is cut into 128 m tiles by the reading worker -
//                                a fence round a field, the furniture of every room - so that a far tile is left out
//                                [blast] its triangles stop a falling bomb while its file is in (a building's shell)
//                                [point <k>] a small lamp seen from far: a glow sprite of that strength (an obstruction light)
//                                [relief <0..1>] its height texture's depth: parallax relief and standing-out stones (a stone wall)
//                                [ssdm <m>] screen-space displacement given outright, in metres (Material::relief)
//   roads <file>                 its roads into the road network (engine/place_roads.h: an access road as a centre
//                                line and a width class), built with the other roads at start-up
//   navmesh <file>               the navmesh people walk on (src/nav/nav_file.h), baked in the place's frame
//   paint <file>                 its painted markings (engine/paint.h, `vibe-paint 1`): lines, zebras, arrows, numbers,
//                                hatched areas, projected onto its surfaces by vk_engine/render/paint.cpp. While a package
//                                has none, markings it models as meshes are drawn as they are.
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
//   stream <name> <file> read <m> free <m> [from <box>] [after <stream>] [below <m>]
//                                a model file: read on a worker when the eye is within `read` of the box (default
//                                plot), given back beyond `free`; `after`: only while that stream is in;
//                                `below <m>` (its box needs a `top`): NOT READ FROM THE AIR - only while the eye is no
//                                more than <m> over the box's top (pkg_levels::read_distance); give it at least the
//                                `out` of what is drawn from the stream, so that nothing shown waits for it
//   level <name> [in <m> out <m>] draw <stream>:<set>[,<set>..] .. [cars] [carboxes]
//                                the levels, NEAREST FIRST; a level is drawn within `in` of the plot and left
//                                beyond `out` (slack: no flicker); the last has no distances. `*` = every set.
//                                `cars`: the parked cars as the game's car models; `carboxes`: as two boxes each
//   detail <name> in <m> out <m> [from <box>] with <level> draw <stream>:<set>..
//                                more on top of a level (a building's dressing), by the distance to its own box
//   parked take <far> <near> with <stream>
//                                parked cars on the sidecar's `bay x y z yaw toward` lines: the share of bays
//                                taken where `toward` is 0 and where it is 1; their models are read with <stream>
//                                `plots`: the designs on their plots, each by its own distance; `merged`: the plots' one far model
//   design <name> model <file> col <file> [rooms <file>] [doors <file>]
//                                DESIGNS ON PLOTS (engine/place_plots.h): a model with the sets shell / props / plain / box,
//                                its sidecar in the design's own frame, its rooms (a file of their own), its doors
//   plot <design> <mirror 0|1> <colours> <turns> <x> <y> <z> [<number>]
//                                one of that design there, turned by quarter turns (never an angle), mirrored or not, in
//                                that colour set; everything of the design's sidecar is carried to it
//   plots read <m> free <m> shell <set> <in> <out> props <set> <in> <out> plain <set> <in> <out> box <set>
//         [rooms <in> <out> <read> <free>]
//                                the designs' models are read within `read` of the package's plot. What is drawn of ONE plot
//                                goes by the distance to its own box, with slack: the shell within its `in`, the props on top
//                                within theirs, the rooms within theirs of its roofs (their files read within <read>), the
//                                plain model to its `out`, the box beyond. A level that says `merged` draws the boxes of
//                                all plots as one model merged by colour (made when the designs are read)
//   colour <set> <material> <slot> <r> <g> <b>
//                                colour set <set>: a plot in it has that material so (a tint per instance)
//   material .. night windows <group> <strength>
//                                a design's window group (0 .. 3): which groups a plot lights at night, and in which tone,
//                                is picked per plot (place_plots.h window_lit)
//   stream .. joins              the model's paving is fitted at the road joins it reaches (engine/road_joins.h)
//   parked .. within <in> <out>  each car is drawn by its own distance
// A design's sidecar also takes `park x y z` (a bay on its drive, nose to the building), `bed`, `mown`; every sidecar `mown x0 z0 x1 z1`
// (short grass) and `bed x y z x y z yaw` (where a player lies down).
//   lamps code                   the sidecar's `light` lines are not lanterns of the loader: the place's own code (hooked
//                                by its id) reads them and lights them its way
//   roomlights <fade0> <fade1> [from <box>] [night | day]
//                                the sidecar's `lightin x y z [strength]` lamps, day and night, while the nearest
//                                level is drawn: each fades out between the two distances
//                                (`night`: only at night, as lanterns within <fade1> - a yard's cabins, where nobody walks in by day)
//                                (`day`: room lights by day only; at night they are lamps in rooms - a lantern's light, kept low:
//                                the pavilion, the station, the tower's lobby, the hospital - 2026-12-10)
// A sidecar's `zone <set> x0 y0 z0 x1 y1 z1 <m>`: the groups of that set are drawn (and traced) only within <m> of that box
// (out again 15 % beyond) - a room's small things behind its glass, a forecourt's from further.
// A streamed package's sidecar also takes: `lightin` (with `spot ..`: a spot lamp - RoomLamp below), `bay`, `nograss x0 z0 x1 z1`, `planter` / `pot` / `plant`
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
    enum Night : int { kNone = 0, kWindow = 1, kRoom = 2, kLamp = 3, kPlotWindow = 4 };
    int   night = kNone;
    glm::vec3 night_v{0.0f};                // window, room: the light; lamp: x off, y on; windows: x the group, y the strength
    float near_m = 0.0f;                    // `near <m>`: its groups are fine detail, drawn only that near (cut into tiles by the loader)
    bool  blast = false;                    // `blast`: its triangles stop a falling bomb (engine/blast_solids.h) while its file is in
    float point = 0.0f;                     // `point <k>`: a small lamp seen from far (an obstruction light: its glow sprite, that strong)
    // RELIEF (2026-12-10: the chapel's stone). `relief <0..1>`: how deep the surface's own height texture is taken - the
    // parallax relief of masonry, and (for the wall textures that have a height picture) the screen-space displacement
    // that stands its stones out, about 16 cm at 1 (castle_mesh.cpp make_mesh_part). `ssdm <metres>`: that displacement
    // given outright, for a surface whose height is in its normal map's alpha. 0 / not given: flat, as every package was.
    float relief = 0.0f, ssdm = 0.0f;
};
struct Box { std::string name; float x0 = 0, z0 = 0, x1 = 0, z1 = 0; bool has_top = false; float top = 0; };
struct Stream {
    std::string name, file; float read = 0, free_m = 0; int box = 0, after = -1;
    float below = 0;                        // `below <m>`: read only while the eye is no more than this over the box's top (0: from any height)
    enum Kind : int { kFile = 0, kDesigns = 1, kDesignRooms = 2 };
    int  kind = kFile;                      // kDesigns / kDesignRooms: every design's model / rooms file (made by `plots`: no file of its own)
    bool joins = false;                     // `joins`: its paving is fitted at the road joins it reaches (engine/road_joins.h)
};
struct DrawRef { int stream = -1; std::string set; };      // set "*": every group of the file
struct Level { std::string name; float in = 0, out = 0; std::vector<DrawRef> draw; bool cars = false, carboxes = false, plots = false, merged = false; };
struct Detail { std::string name; float in = 0, out = 0; int box = 0, with = 0; std::vector<DrawRef> draw; };
struct Parked { bool on = false; float take_far = 0, take_near = 0; int stream = -1; float in = 0, out = 0; };      // (in / out: `within` - each car by its own distance; 0: every car while its level is drawn)
// DESIGNS ON PLOTS (engine/place_plots.h): a design is a model, a sidecar in its own frame and perhaps rooms and doors;
// a plot places one by quarter turns; the rules say what is drawn of a plot at which distance.
struct Design { std::string name, model, col, rooms, doors; };
struct Plot { int design = 0; bool mirror = false; int colours = 0, turns = 0; glm::vec3 at{0.0f}; int number = 0; };
struct PlotRules {
    bool on = false;
    float read = 0, free_m = 0;                       // the designs' models: read within, given back beyond (from the package's plot)
    std::string shell = "s", props = "p", plain = "l1", box = "l2";      // which set of a design's model is which
    float shell_in = 0, shell_out = 0, props_in = 0, props_out = 0, plain_in = 0, plain_out = 0;      // by the distance to the plot's own box
    float rooms_in = 0, rooms_out = 0, rooms_read = 0, rooms_free = 0;                                  // the rooms: shown by the distance to the plot's roofs; their files by the package's plot
};
struct Colour { int set = 0; std::string material; int tex = -1; glm::vec3 tint{1.0f}; };
struct FileSum { std::string path; uint64_t bytes = 0, sum = 0; };

struct Package {
    int format = 0;
    std::string id;
    int version = 0;
    std::string root;                       // the folder (a local path)
    std::string places;                     // its level-file block(s): a file of the package
    std::vector<std::string> models, cols;
    std::vector<Material> materials;
    std::vector<std::pair<std::string, std::string>> other;     // (kind, file): nav, navmesh, paint, roads, tex
    // format 2: the streamed form (boxes[0] is `plot`: the game takes it from the place's outline)
    std::vector<Box> boxes{ Box{ "plot" } };
    std::vector<Stream> streams;
    std::vector<Level> levels;
    std::vector<Detail> details;
    Parked parked;
    std::vector<Design> designs;
    std::vector<Plot> plots;
    PlotRules plot_rules;
    std::vector<Colour> colours;
    int colour_sets = 0;                                      // (the highest set named + 1)
    int design_at(std::string_view name) const;
    const Colour* colour(int set, std::string_view material) const;      // a plot's own colour of a material (nullptr: the material's)
    bool  lamps_code = false;                 // `lamps code`: the sidecar's `light` lines are lit by the place's own code, not as lanterns
    bool  roomlights = false, room_night = false, room_day = false; float room_fade0 = 60.0f, room_fade1 = 90.0f; int room_box = 0;
    bool plot_given = false;                                  // `box plot ..`: the manifest's own, not the outline's
    bool implicit = false;                                    // its streams were made from `model` lines (no far stand-in)
    bool streamed() const { return !streams.empty(); }
    bool is_model(std::string_view file) const {
        for (const Stream& s : streams) if (s.file == file) return true;
        for (const Design& d : designs) if (d.model == file || d.rooms == file) return true;
        return false;
    }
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

// A SIDECAR'S LAMP INSIDE (2026-12-10, agent "mallnight"; the owner: the shopping centre's black granite showed no
// pools of light at night - an all-round lamp lights a floor evenly):
//   lightin <x> <y> <z> [<strength>] [spot <dx> <dy> <dz> <inner> <outer>]
// `spot`: a SPOT LAMP - its axis (any length, made unit) and the half angles of its cone in degrees: full within
// <inner>, nothing beyond <outer> (0 < inner <= outer < 90). The lamp list's spot law (light_list.glsl vl_at: a
// smoothstep of the cosine between the two) applies it to the lamp's light before anything else - its shadow ray, the
// lamps' shadow filter's split, the pick's weight and the light tree's cones all see the coned light. Without `spot`
// the lamp shines all round, as before. A malformed `spot` refuses the line (false): a lamp aimed nowhere is a mistake.
struct RoomLamp {
    glm::vec3 pos{0.0f};
    float     strength = 0.8f;                       // (no number, or <= 0: 0.8)
    glm::vec3 dir{0.0f, -1.0f, 0.0f};                // the spot's axis (unit)
    float     cos_inner = 1.0f, cos_outer = -2.0f;   // cos of the half angles; cos_outer < -1: all round
    bool spot() const { return cos_outer >= -1.0f; }
};
bool parse_lightin(std::string_view line, RoomLamp& out);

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

// The packages of this run, every one opened (the first call reads each manifest: for the few callers that want them
// all; with a packed index a level of thousands asks records() and open() instead).
const std::vector<Package>& active();

// THE PACKED INDEX AND LAZY MANIFESTS (2026-12-09, step F; docs/ARCHITECTURE.md "The packed index"). What start-up
// needs of a package is little: its id and version, where its folder is, its plot and how far anything of it is kept
// from (the loader's index by sector), its level-file blocks (the ground is the whole level's from the start) and its
// roads (built with the network). A RECORD holds that. A folder of packages may carry ONE file, `places.index`, with
// the records of all of them (`vibe_placepack --index <folder>` writes it): then start-up reads that file and opens
// no package's folder at all - a manifest is read by open() when the package first comes within reach, on a worker.
// A folder without the file is scanned as before (each manifest read; a working copy being authored).
// VIBE_PLACE_INDEX=0: index files are not used (every folder scanned).
struct Record {
    std::string id;
    int version = 0;
    std::string root;                       // its folder
    bool has_box = false;                   // `box plot` of the manifest: x0 z0 x1 z1 in the place's own frame
    glm::vec4 box{0.0f};
    float reach = 0.0f;                     // the largest `free` of its streams
    bool doors = false;                     // it has designs with doors (they are hung at start-up: places/doors.cpp)
    std::string places_text, roads_text;    // its level-file blocks, its roads file ("" none)
    std::string places_file, roads_file;    // ... and the files they were read from, in its folder ("" none)
    uint64_t sig = 0;                       // its manifest's bytes as one number (FNV-1a): what index_fresh holds the folder to
    std::vector<std::string> far_files;     // the model files of its last level - its far stand-in (an index line's `far a.mesh,b.mesh`): what a remote's package is
                                            // seen by before its folder is here (engine/place_fetch.h, step 1). Empty: an index written before 2026-12-10
};
constexpr int kIndexFormat = 2;             // (1 until 2026-12-09: no signature, no file names - such a file is not used, the folders are read)
constexpr const char* kIndexFile = "places.index";
// Every package of this run, as records (once; any thread after).
const std::vector<Record>& records();
const Record* record(std::string_view id);
// Its manifest: read, checked (the small files of a sealed one) and kept when first asked for; nullptr when it is
// refused (logged once). Any thread.
const Package* open(std::string_view id);
size_t opened();                            // how many manifests have been read (the log, the tests)
// A record of the manifest in `folder` (a local path): what an index line holds. False: not a package.
bool make_record(const std::string& folder, Record& out, std::string* error = nullptr);
// `places_folder`/places.index from the package folders under it. False: it could not be written.
bool write_index(const std::string& places_folder, size_t* count = nullptr, std::string* error = nullptr);
bool read_index(const std::string& file, const std::string& places_folder, std::vector<Record>& out, std::string* error = nullptr);
// A STALE INDEX IS NOT USED (2026-12-09). Whether the records still say what the folder holds: the same package folders
// (none added, none gone), each manifest's bytes the ones the index was written from (its signature), each places and
// roads file the text the record carries. One to three small files a package are read as they are - no manifest is
// parsed, no model or sidecar is opened or checked. False, and what differs: the caller reads the folders one by one,
// as if there were no index - an out-of-date index costs start-up time and a line in the log, never a wrong level.
// (Before: only a manifest's VERSION was compared, and only when the package was opened - a level whose ground and
//  roads came from an old index stood until somebody read the log.)
bool index_fresh(const std::string& places_folder, const std::vector<Record>& recs, std::string* why = nullptr);
// A package that arrives while the game runs (a server's, fetched into `folder`): mounted, a record made and added.
// nullptr: refused, or its id is one of this run's already.
const Record* add_folder(const std::string& folder, std::string* error = nullptr);

}  // namespace vibe::place_package
