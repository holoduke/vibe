#pragma once
// THE LEVEL'S HAND-MADE PLACES, AS DATA (docs/ARCHITECTURE.md "A level is a file").
//
// The world is made of four things, in this order:
//   1. the FORMULA   - the planet's ground, woods and water by rule (code; the same everywhere)
//   2. the PLACES    - what somebody put there: a castle, a station, an airfield. Each is a block
//                      in the level's file (assets/world/<level>.places): where it is, its outline,
//                      and its CLAIMS - what it asks of the rules round it ("no rocks within 12 m")
//   3. the RULES     - procedural placement (rocks, trees, props, grass). A rule never names a
//                      place: it asks this registry "is something here that claims my layer?"
//   4. the CONTENT   - the models and their sidecar files, named by the place's block
//
// Before this, each rule carried its own list of the places to keep clear of (seven such lists,
// each naming the castle, the station, the airfield ... by constant): a new place meant editing
// every rule, a new rule meant listing every place. Now a place is added in ONE file and a rule
// asks ONE question. Queries go through a grid, so a thousand places cost what ten do.
//
// The file (one statement a line, '#' starts a comment, lengths in metres, home coordinates):
//   place <id>
//     shape disc <x> <z> <radius>
//     shape rect <x0> <z0> <x1> <z1>
//     shape code <name>            an outline still given by a function in code (code_shape)
//     clear <layer> <margin>       the rule <layer> keeps <margin> m clear of the outline
//     at <x> <y> <z>               where its content stands: its model's origin (x east, y up, z south)
//     ground flat <h> blend <m> [with <place> ...]
//                                  THE GROUND UNDER IT: level at <h> on the outline (and on the
//                                  outlines of the places named after `with`: one terrace), the
//                                  formula's ground back <m> out. A disc or a rect, not `code`.
//     ground slope <h0> at <x0> <z0> to <h1> at <x1> <z1> blend <m> [with ...]
//                                  the same, its level running from h0 at the first point to h1
//                                  at the second along the line between them (held beyond its
//                                  ends): a runway's strip rising 1 % to the west
//     ground sink <d> feather <e0> <e1>
//                                  the ground <d> m lower inside the outline: all of <d> from
//                                  e0 m inside its edge (negative: inside), none at e1 - the
//                                  ground under paving, so nothing of it shows through the slab
//     ground feature <name>        ground made by a RULE OF ITS OWN inside the outline - a quarry's
//                                  pit with its benches and ramp is not a shape laid on the land
//                                  but a little generator. The rule is code, known by its name
//                                  (Registry::feature; the shader: its number in wm_stamps); the
//                                  file says that it is there, where, and in which order.
//     ... blend <m> [west <m>] [east <m>] [north <m>] [south <m>] [unseen]
//                                  a flat ground's blend may differ by side (a plot whose east
//                                  side meets a road within 5 m); `unseen`: the ground the game
//                                  walks and builds on, NOT the drawn one - a place that stands
//                                  on its own retaining walls over the natural slope (the
//                                  service station) shows the slope, and has its floor's level
//     woods <d0> <d1> [west|east|north|south <m> ...]
//                                  NO WOODS on the place: none within d0 m of its outline, all
//                                  of the formula's woods back at d1 (a side's own distance in
//                                  place of d1 there)
//     order <n>                    WHEN its shapes are laid among all the level's: lower first (a whole number, 0 when
//                                  not given; the same number: as written, a package's blocks after the level's own,
//                                  packages by id). A shape is laid over what those before it made - a paving's sink
//                                  goes on its terrace, a beach's sand on the quarter's bench above it - so the
//                                  sequence is part of the level. With the key it does not hang on file position: a
//                                  block may move into its package's own file and the ground stays as it was.
//     ground stored blend <m>      THE GROUND FROM THE LEVEL'S STORED HEIGHTS (2026-12-10): the place stands where the ground
//                                  is a height tile, not the formula (the home tile's 2 km of sculpted land). Nothing is
//                                  laid over the formula; the place's outline is LEVELLED IN THE STORED HEIGHTS when they
//                                  are made (at the mean height under its middle, eased back over <m> - the same rule
//                                  as `ground flat`), so the drawn ground, the physics and the plants agree. A package
//                                  with this note relies on the tile: `at <x> stored <z>` stands its model on it.
//     at <x> stored <z>            its model stands on the stored heights' ground there (the height is the tile's: the
//                                  engine reads it when the place is first asked for - Place::at_stored)
//   A place may have SEVERAL `shape` lines (discs and rects): its outline is all of them.
//     tag <word>                   a name a caller can leave shapes out by ("the ground as it was
//                                  before the roadside places": Registry::ground's skip)
//
// THE GROUND SHAPES ("stamps"). The world's ground is the formula's; a place lays a shape over
// it. A shape is a few numbers, not a grid of samples: it is exact at any distance and any
// detail (a far view and a near one read the same numbers - there is no coarse copy to make or
// to keep in step), it costs nothing where nobody looks (it is only worked out for a point
// somebody asks about), and every thread can ask for any point of the world at any time (the
// traffic at the tower needs its car park's ground while the player is at the castle - a
// streamed grid would not be loaded there). Free-form ground - sculpting, craters - is the
// other kind: stored samples (engine/region_tile.h), streamed round the viewer.
// The CPU's rule (Registry::ground) and the shader's (shaders/world_map.glsl wm_stamps) are the
// same lines over the same numbers (GpuGround: what the shader gets - the shapes by cell round the camera).
// No engine types here: the logic is unit-tested (tests/test_world_places.cpp).

#include <glm/glm.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vibe::places {

enum class Shape { None, Disc, Rect, Code };

struct Claim { int layer = -1; float margin = 0.0f; };

// One outline of a ground shape: a box with rounded corners (a rect: round = 0; a disc: e = 0).
struct StampShape { glm::vec2 c{0.0f}, e{0.0f}; float round = 0.0f; };
// A ground shape: level at `h` on its outlines, the ground under it back `blend` m out.
struct Stamp {
    enum Kind : int { Flat = 0, Slope = 1, Sink = 2, Woods = 3, Feature = 4 };      // (Woods: not ground - how much of the formula's woods is left; h = d0, blend = d1)
    uint32_t place = 0;
    int      kind = Flat;
    uint32_t tags = 0;              // the place's tags (Registry::tag)
    float    h = 0.0f, blend = 1.0f;        // Flat, Slope: the level (at `a`), the blend. Sink: the depth, -
    float    h1 = 0.0f;                     // Slope: the level at `b`
    glm::vec2 a{0.0f}, b{0.0f};             // Slope: the line
    float    e0 = 0.0f, e1 = 0.0f;          // Sink: the feather (metres from the edge, negative inside)
    std::string feature;                    // Feature: the rule's name
    int      feature_at = -1;               // ... and where it is in the registry's list (-1: no such rule given)
    glm::vec4 side{0.0f};                   // Flat, Woods: the blend toward west, east, north, south when they differ (all 0: `blend` all round)
    float    rough = 0.0f;                  // Flat, Slope: the level reaches up to this far out unevenly, the blend 0.6 - 1.4 x (ground_rough; 0: a clean edge)
    bool     unseen = false;                // not in the shader's list (the drawn ground does not have it)
    std::vector<StampShape> shapes;
    glm::vec4 box{0.0f};            // x0, z0, x1, z1: outside it the stamp changes nothing
};
// What the shader reads: THE GROUND SHAPES IN CELLS (2026-12-09; shaders/world_map.glsl GroundShapes, scene binding 78).
// Until then the shader had a list in the scene constants - the nearest 40 shapes of 104 outlines - and walked ALL of
// it at EVERY height it worked out (each march step, each shadow step, each texel of the bake): the cost of a height
// grew with the list, and a level with more places than the list held had the farthest flat on the GPU.
// Now: a storage buffer with
//   - two WINDOWS of kGgWin x kGgWin cells round the camera, in home coordinates, the cells world-anchored (cell
//     number = floor(position / cell size), the sizes powers of two: the same number on the CPU and in the shader to
//     the last bit, whatever the float): 64 m cells (reach 3.3 - 4.6 km) and 512 m cells (26 - 37 km). A cell is one
//     word: where its list starts and how many entries it has;
//   - the cells' LISTS: the shapes whose box touches the cell, in the level's laying order (stamps() is in that
//     order: `order`, then as written) - a shape changes nothing outside its box, so the cell's list gives exactly
//     what the walk over all shapes gives;
//   - the shapes' RECORDS, one for each shape within the coarse window, shared by both windows' lists.
// A height asks one cell (the fine window's when the point is inside it, else the coarse one's) and walks its few
// shapes; open country is one look-up. A far place keeps its terrace: the coarse window holds the same exact shapes,
// only more of them a cell. Beyond the coarse window (26 km and more) the ground is the formula's: a 100 m terrace is
// a few pixels there and its level differs from the land's by metres.
// The windows move in steps of kGgSnap cells, when the camera is more than kGgHold cells from the middle; the buffer
// is written only then (and when the level's registry is swapped: a package that arrived).
constexpr int   kGgWin = 128, kGgLevels = 2, kGgSnap = 16, kGgHold = 12;
constexpr float kGgCell[kGgLevels] = { 64.0f, 512.0f };
constexpr int   kGgCellMost = 255;                  // a cell's list holds this many shapes (8 bits of its word)
struct GpuGround {
    // (as the shader's block, std430: org, lvl, cell, v - Registry::fill_gpu_grid writes them, gpu_bytes packs them)
    // THE WINDOWS' OWN ORIGIN (2026-12-10: ground shapes in any chart). Everything in the block - the cells' numbers,
    // the records' boxes, lines and outlines - is counted from `o` (home coordinates, in whole coarse cells of 512 m:
    // taking it off a float is exact), so the numbers a height works with are small wherever on the planet the
    // windows are; a query point is given from `o` too (LOCAL). At home o = 0: the block as it always was. In another
    // chart the shader gets a chart point's local place through `lvl[0].yzw` / `lvl[1].yzw` (local = (dot(lvl[0].yz, p)
    // + lvl[0].w, dot(lvl[1].yz, p) + lvl[1].w): engine/place_frame.h ground_frame) - never home coordinates in a float.
    glm::ivec4 org[kGgLevels]{};            // xy: the window's first cell (in cells of that level, from o); zw: o, in cells of 512 m
    glm::vec4  lvl[kGgLevels]{};            // x: 1 / the cell's size (0: this window is empty); yzw: a row of chart -> local
    glm::vec2  o_m() const { return glm::vec2(org[0].z, org[0].w) * kGgCell[kGgLevels - 1]; }
    glm::vec2  local(glm::vec2 chart) const { return glm::vec2(lvl[0].y * chart.x + lvl[0].z * chart.y + lvl[0].w, lvl[1].y * chart.x + lvl[1].z * chart.y + lvl[1].w); }
    void       set_frame(glm::vec4 row0, glm::vec4 row1) { lvl[0].y = row0.x; lvl[0].z = row0.y; lvl[0].w = row0.z; lvl[1].y = row1.x; lvl[1].z = row1.y; lvl[1].w = row1.z; }
    std::vector<uint32_t>  cell;            // kGgLevels x kGgWin x kGgWin: (first entry in v, counted in floats) << 8 | entries
    std::vector<glm::vec4> v;               // the lists (a float an entry: its record's place in v), then the records:
                                            //   box; h (Sink: depth), blend, first outline (its place in v), outlines;
                                            //   p0: kind, then Slope: h1, a.x, a.z; Sink: e0, e1; Feature: its number;
                                            //   p1: Slope: b - a (x, z), 1 / |b - a|^2. Woods, Flat with sides: 1 / the blend toward w, e, n, s;
                                            //   then per outline: c.x, c.z, e.x, e.z; the corners' radius, its stamp's `rough`
    int   shapes = 0;                       // records written
    int   dropped = 0;                      // list entries left out (a cell with more than kGgCellMost shapes)
    int   left_out = 0;                     // 0: all; 1: the coarse window did not fit `max_v`; 2: nothing did
    const void* of = nullptr;               // the registry it was made from
    static constexpr size_t kHeadBytes = 32 * kGgLevels, kCellBytes = size_t(kGgLevels) * kGgWin * kGgWin * 4;
    size_t bytes() const { return kHeadBytes + kCellBytes + v.size() * 16; }
    void   pack(void* to) const;            // the block's bytes
};
// THE BROKEN EDGE (`rough <m>`, 2026-12-08; the owner: "the corner of mountains near the hangar and landing strip is
// very straight ... it looks unrealistic"). A terrace's blend was a band of one width parallel to its outline, so the
// foot and the crest of a cut into a hill were ruled lines and a concave corner a mitre. With `rough`: two smooth
// fields over the land (three sines each at 25 - 90 m, directions off the axes) - n1 pushes the level ground out by up to
// `rough` m (the outline itself never moves: the terrace stays level and drivable), n2 makes the blend 0.6 - 1.4 x its
// width (a steep rocky cut here - steep ground is drawn as rock and gets cliff walls and scree - a long grassy one
// there). shaders/world_map.glsl wm_rough - KEEP IN STEP.
inline glm::vec2 ground_rough(glm::vec2 p) {
    const float n1 = 0.5f + 0.5f * (0.5f * std::sin(p.x * 0.0389f + p.y * 0.0225f + 1.3f) + 0.3f * std::sin(p.x * -0.0437f + p.y * 0.0671f + 4.1f) +
                                    0.2f * std::sin(p.x * 0.1193f + p.y * -0.0910f + 2.2f));
    const float n2 = 0.5f + 0.5f * (0.5f * std::sin(p.x * -0.0178f + p.y * 0.0243f + 0.7f) + 0.3f * std::sin(p.x * 0.0616f + p.y * 0.0333f + 5.3f) +
                                    0.2f * std::sin(p.x * -0.0771f + p.y * -0.0920f + 3.6f));
    return glm::vec2(n1, n2);
}

struct Place {

    std::string id;
    Shape       shape = Shape::None;
    glm::vec4   a{0.0f};            // disc: x, z, radius; rect: x0, z0, x1, z1
    std::string code;               // Shape::Code: the outline's name
    std::vector<Claim> claims;
    std::vector<std::pair<Shape, glm::vec4>> more;      // further outlines (a place may have several `shape` lines)
    uint32_t    tags = 0;
    bool        has_at = false;     // `at`: where its model stands
    bool        at_stored = false;  // `at <x> stored <z>`: at.y is the stored heights' ground there (the engine reads it: 0 here)
    float       stored_blend = 0.0f;        // `ground stored blend <m>` (> 0): its outline is levelled in the level's stored heights, eased back over this
    int         order = 0;          // `order`: when its ground and woods shapes are laid among all the level's (lower first)
    bool        has_order = false;
    glm::vec3   at{0.0f};
};

// "Is (x, z) within `reach` of the outline?" - for outlines not yet described in the file.
using CodeShape = std::function<bool(float x, float z, float reach)>;
// A ground feature's rule: the ground h at (x, z) -> the ground with the feature.
using FeatureRule = std::function<float(float h, float x, float z)>;

class Registry {
public:
    // Reads the text of a level's file. False (and what was wrong, with its line) when a line
    // is not understood: nothing of the file is taken then - half a level is worse than none.
    bool parse(std::string_view text, std::string* error = nullptr);
    bool load(const std::string& path, std::string* error = nullptr);

    // An outline given in code (before or after parse; a place that names one not given blocks nothing).
    void code_shape(const std::string& name, CodeShape fn);

    // A ground feature's rule (`ground feature <name>`); `shader_number`: what the terrain shader
    // knows it by (world_map.glsl wm_stamps). A place that names a rule not given changes nothing.
    void feature(const std::string& name, int shader_number, FeatureRule fn);

    // A layer's number for the queries (-1: no place claims that layer - nothing is ever blocked).
    int layer(std::string_view name) const;

    // Whether anything that claims `layer` lies within its margin + r of (x, z).
    bool blocked(int layer, float x, float z, float r = 0.0f) const;
    // ... and which (nullptr: nothing).
    const Place* blocking(int layer, float x, float z, float r = 0.0f) const;

    const std::vector<Place>& all() const { return places_; }
    const Place* find(std::string_view id) const;
    // Where a place's content stands (`at`); `fallback` when the level has no such place or it has no `at`.
    glm::vec3 origin(std::string_view id, glm::vec3 fallback) const;
    bool loaded() const { return loaded_; }

    // The ground with the level's shapes laid over it: `h` the formula's ground at (x, z).
    // `skip`: shapes of places with one of these tags are left out; `only` (if not 0): only
    // shapes of places with one of those. `drawn`: the ground AS DRAWN - the `unseen` shapes (walked on, not
    // drawn: the station's terrace on its walls) left out, as the shader's list leaves them out (fill_gpu).
    float ground(float h, float x, float z, uint32_t skip = 0, uint32_t only = 0, bool drawn = false) const;
    // How much of the formula's woods is left at (x, z): 0 on a place that wants none .. 1.
    float woods(float x, float z) const;
    // A tag's bit (0: no place has that tag).
    uint32_t tag(std::string_view name) const;
    const std::vector<Stamp>& stamps() const { return stamps_; }
    // THE SHADER'S COPY (GpuGround above). Whether the windows of `g` must be made again for a camera at `cam`
    // (home coordinates): another registry, or the camera has left the windows' middle.
    bool gpu_grid_stale(const GpuGround& g, glm::vec2 cam) const;
    // Makes it. `max_v`: how many vec4 the buffer holds - when the records and lists do not fit, the coarse window is
    // left out, then everything (g.left_out says which).
    // `o`: the windows' origin in coarse cells (GpuGround; 0 at home). `cam` is in home coordinates either way.
    void fill_gpu_grid(GpuGround& g, glm::vec2 cam, size_t max_v = ~size_t(0), glm::ivec2 o = glm::ivec2(0)) const;
    // THE SHADER'S WALK ON THE CPU, over the same words (wm_stamps, wm_level_woods line by line): what the GPU draws.
    // For the tests - the game asks ground() / woods().
    float ground_gpu(const GpuGround& g, float h, float x, float z) const;      // (x, z: home coordinates)
    float woods_gpu(const GpuGround& g, float x, float z) const;
    float ground_gpu_l(const GpuGround& g, float h, glm::vec2 local) const;     // (a point from the windows' origin: wm_stamps_l)
    float woods_gpu_l(const GpuGround& g, glm::vec2 local) const;

private:
    struct Entry { uint32_t place; float margin; };            // one claim of one place
    struct Layer {
        std::string name;
        std::vector<Entry> codes;                               // outlines in code: asked every time (few)
        std::vector<Entry> big;                                 // outlines too big for the grid: asked every time
        std::unordered_map<uint64_t, std::vector<Entry>> grid;  // cell -> the claims whose box (+ kReach) touches it
    };
    bool hit(const Entry& e, float x, float z, float r) const;
    void index();

    std::vector<Place> places_;
    std::unordered_map<std::string, uint32_t> by_id_;      // (find: a level of thousands is asked for each of its packages' places)
    std::vector<Stamp> stamps_;
    std::vector<std::string> tag_names_;
    struct Feat { std::string name; int number = 0; FeatureRule fn; };
    std::vector<Feat> features_;
    void resolve_features();
    // (which stamps reach a cell of a grid over all of them, in the file's order: one array look-up a query)
    glm::vec4 sg_box_{0.0f};
    float     sg_cell_ = 1.0f;
    int       sg_nx_ = 0, sg_nz_ = 0;
    std::vector<std::vector<uint32_t>> sg_;
    void index_stamps();
    std::vector<Layer> layers_;
    std::unordered_map<std::string, CodeShape> codes_;
    bool loaded_ = false;
};

// Home's places (assets/world/home.places), read at the first call; the outlines still in
// code (the airfield's, the quarry's) are given to it there. Any thread once it has returned.
const Registry& home();
// A PACKAGE THAT ARRIVES WHILE THE GAME RUNS: its blocks join home's level - the whole text is parsed again with them
// and the registry is swapped (home() answers with the new one from then on; do not keep a reference to it across
// frames). `changed`: the boxes (x0, z0, x1, z1) of the ground and woods shapes its places lay - the caller tells
// what stands on that ground. False, and why: its blocks do not parse; the level stays as it was.
bool home_add(const std::string& text, std::vector<glm::vec4>* changed = nullptr, std::string* error = nullptr);
// The same in two halves (2026-12-10: an arrival into a level of thousands - the parse is 0.1 s there - is not made on
// the frame thread): home_prepare parses on any thread and swaps nothing; home_commit puts it in place on the frame
// thread, in microseconds. False from home_commit: the level changed between the two (another arrival) - prepare again.
// One arrival in flight at a time.
struct Prepared {
    Registry* reg = nullptr;                // (owned until committed)
    std::string all;                        // the level's whole text with the new blocks
    size_t base = 0;                        // the length of the text it was prepared on
    std::vector<glm::vec4> changed;
    std::string error;
    ~Prepared();
};
bool home_prepare(const std::string& text, Prepared& out);
bool home_commit(Prepared& p);

}  // namespace vibe::places
