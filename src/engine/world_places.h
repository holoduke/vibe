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
// same lines over the same numbers (GpuStamps: what the shader gets).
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
// What the shader reads (the scene constants' stamp_* fields; std140: every member a vec4).
// (2026-12-06: 24 / 48 -> 32 / 96. Home's file had grown to 57 outlines - a `woods` line counts its place's outlines
//  again - and the farthest places were silently not drawn. tests/test_world_places.cpp asks that home's file fits.)
constexpr float kGpuStride = 16.0f;       // fill_gpu picks the nearest shapes again when the camera has moved this far (m)
constexpr int kGpuStamps = 48, kGpuShapes = 112;      // (40 / 104 until 2026-12-09: the tow yard did not fit with a test's pavilion; 32 / 96 until 2026-12-07: the beach's shoreface and the car park's north end with the place packages did not fit - shaders/scene_ubo.glsl stamp_* in step)
struct GpuStamps {
    glm::vec4 info{0.0f};                    // x: how many
    glm::vec4 hb[kGpuStamps];                // h (Sink: depth), blend, first shape, shapes
    glm::vec4 p0[kGpuStamps];                // kind, then Slope: h1, a.x, a.z; Sink: e0, e1; Feature: its number
    glm::vec4 p1[kGpuStamps];                // Slope: b - a (x, z), 1 / |b - a|^2. Woods, Flat with sides: 1 / the blend toward w, e, n, s (Flat all round: 0)
    glm::vec4 box[kGpuStamps];
    glm::vec4 shape[kGpuShapes];             // c.x, c.z, e.x, e.z
    glm::vec4 round[kGpuShapes];             // x: the corners' radius, y: its stamp's `rough`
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
    // The shapes for the shader: all of them while they fit, else the nearest to `near_xz`
    // (in the file's order either way). Returns how many were left out.
    int fill_gpu(GpuStamps& out, glm::vec2 near_xz) const;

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
    int       seen_stamps_ = 0, seen_shapes_ = 0;      // the stamps the shader may get (not `unseen`), and their outlines
    // (fill_gpu's last answer: asked every frame from the camera, worked out again when it has moved kGpuStride - one thread)
    mutable glm::vec2 gpu_at_{1e30f};
    mutable std::vector<uint32_t> gpu_pick_;
    mutable int gpu_left_ = 0;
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

}  // namespace vibe::places
