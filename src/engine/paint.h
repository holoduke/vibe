#pragma once
// PAINTED MARKINGS (2026-12-11; docs/ARCHITECTURE.md "Painted markings"). The owner: "some road markings like lines and
// numbers are like meshes. shouldnt it be just paint?" - bay lines, stop lines, zebras, arrows, numbers and the hatched
// gores are now paint: boxes projected down onto whatever the G-buffer holds there (vk_engine/render/paint.cpp,
// shaders/paint.vert/.frag), not triangles of a model.
//
// THE FILE (`vibe-paint 1`, plain text; one per place package, named by its manifest's `paint <file>` line, in the
// PACKAGE's frame - from its `at`, as the .col marks; and one world file assets/world/home.paint in home coordinates):
//   vibe-paint 1
//   wear_seed <n>
//   line     x0 y0 z0  x1 y1 z1  width colour [dash ON OFF] ...
//   polyline width colour [dash ON OFF] ... n  x y z  x y z ...
//   fill     colour ... n  x y z ...
//   hatch    width spacing angle_deg colour ... n  x y z ...
//   zebra    x y z  yaw  length width stripe gap colour ...
//   arrow    x y z  yaw  kind length colour ...           kind: ahead | left | right | ahead_left | ahead_right | uturn
//   text     x y z  yaw  height colour ... "STRING"        A-Z 0-9 - . / and spaces
//   symbol   x y z  yaw  size kind colour ...             kind: wheelchair | bus | taxi | ev | parent
// colour: white | yellow | blue | red | green | black | rgb R G B (sRGB 0..1). After the required fields, in any order:
// [wear W] (0..1, default 0.15) [order N] (default 0: higher over lower; equal: the later line over the earlier)
// [surface any] (default: faces turned up only, normal.y > 0.7) [range R] (metres it is drawn to; default: by its size,
// auto_range) [anchor X Z] (a hatch: the middle of one of its stripes passes through that point - two hatches side by
// side with one anchor and mirrored angles meet stripe on stripe: chevrons; 2026-12-12).
// For polyline/fill/hatch they come before `n`, for text before the string. y is the surface's height near there: the projection looks 0.5 m above and below it.
// What the numbers mean (metres; yaw as everywhere: forward = (sin yaw, ., -cos yaw)):
//   line / polyline  a stripe `width` wide along the points; dash: ON m painted, OFF m bare, from the first point on
//   fill             the polygon (x, z; the points in order, either way round)
//   hatch            stripes `width` wide, `spacing` apart (middle to middle) inside the polygon, running at angle_deg
//                    from the frame's +x toward +z (0: east-west; 90: north-south)
//   zebra            its middle; the bars REPEAT ALONG yaw: each bar lies across yaw, `width` long, `stripe` deep
//                    (along yaw) with `gap` between, laid out from the middle; `length` the whole along yaw. For a
//                    crossing whose bars run with the walk, yaw is ALONG THE ROAD (length: the crossing's width
//                    along the road, width: the road's width)
//   arrow            its middle; points along yaw; `length` along it, 0.6 x length wide
//   text             its middle; read by somebody looking along yaw (the letters' tops toward yaw); `height` the
//                    letters' (along yaw), each 4/7 of it wide, 5/7 of it from one letter to the next
//   symbol           its middle; its top toward yaw; a square `size` a side
//
// THE BAKE: every item becomes boxes (Decal): a stripe or a zebra is a rectangle the shader draws by itself (dashes and
// bars by a repeat along it); a polygon gets a tile of signed distances of the package's own (fill; hatch = the tile
// AND the stripes the shader draws); letters, arrows and symbols point at the shared glyph tiles. Tiles are 64 x 64
// bytes of signed distance, so edges stay sharp close up and blur no worse than a pixel far off.
// No engine types: tests/test_paint.cpp.

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::paint {

constexpr int   kFormat = 1;
constexpr float kDefaultWear = 0.15f;
constexpr float kReach = 0.5f;            // the projection looks this far above and below an item's y
// DRAW RANGE (2026-12-11): `range R` sets it; without it it grows with the item's finest feature (a stripe's width,
// a letter's stroke): kRangePerMetre x that, at least kRangeMin, at most kRangeAutoMax (the near range: past it the
// far stand-ins have no paint). A long runway centre line 0.9 m wide draws to 1.35 km, a bay line 0.1 m wide to 320 m.
constexpr float kRangeMin = 320.0f, kRangeAutoMax = 2500.0f, kRangeMax = 20000.0f, kRangePerMetre = 1500.0f;

enum class Kind : uint8_t { kLine, kPolyline, kFill, kHatch, kZebra, kArrow, kText, kSymbol };
enum class Arrow : uint8_t { kAhead, kLeft, kRight, kAheadLeft, kAheadRight, kUturn };
enum class Symbol : uint8_t { kWheelchair, kBus, kTaxi, kEv, kParent };

struct Item {
    Kind      kind = Kind::kLine;
    glm::vec3 colour{1.0f};               // sRGB 0..1
    float     wear = kDefaultWear;
    int       order = 0;
    bool      any = false;                // `surface any`
    std::vector<glm::vec3> pts;           // line: 2; polyline 2+, fill / hatch 3+; zebra, arrow, text, symbol: 1 (the middle)
    float     width = 0.0f;               // line, polyline, hatch (a stripe's), zebra (across the walk)
    float     dash_on = 0.0f, dash_off = 0.0f;
    float     spacing = 0.0f, angle_deg = 0.0f;      // hatch
    float     yaw = 0.0f;
    float     length = 0.0f;              // zebra, arrow
    float     stripe = 0.0f, gap = 0.0f;  // zebra
    float     height = 0.0f;              // text
    float     size = 0.0f;                // symbol
    int       sub = 0;                    // Arrow / Symbol
    std::string text;                     // upper case
    float     range = 0.0f;               // `range R`; 0: auto_range
    bool      has_anchor = false;         // `anchor X Z`: a hatch's stripes pass through it
    glm::vec2 anchor{0.0f};
    int       line = 0;                   // in the file
};

struct File {
    int      format = 0;
    uint32_t wear_seed = 0;
    std::vector<Item> items;
};

// The whole file or nothing: false with "line N: why" on the first mistake.
bool parse(std::string_view text, File& out, std::string* error = nullptr);
bool colour_named(std::string_view name, glm::vec3& srgb);
// The item's finest feature in metres (a stripe's width, a bar's depth, a letter's stroke, a fill's smaller side) and
// the distance it is drawn to: its `range`, else kRangePerMetre x the feature in [kRangeMin, kRangeAutoMax].
float feature_size(const Item& it);
float draw_range(const Item& it);

// ---------------------------------------------------------------------------------------------------- the bake
constexpr int kTile = 64;                 // a tile's side in texels
constexpr float kSdfRange = 6.0f;         // a byte's 0..255 spans this many texels either side of the edge
struct Tile { std::array<uint8_t, size_t(kTile) * kTile> sdf{}; };     // 128 + inside, row 0 at the box's -v side

enum : int { kShapeRect = 0, kShapeTile = 1 };

// One box, projected straight down. u, v: unit axes in the ground (u along, v across); hu, hv their half lengths;
// hy: half its height round c.y; slope: how much its middle rises per metre along u (a stripe on a slope).
// A tile maps x along u (-hu .. hu) and y along v (-hv .. hv).
struct Decal {
    glm::vec3 c{0.0f}; float hy = kReach;
    glm::vec3 u{1.0f, 0.0f, 0.0f}; float hu = 0.0f;
    glm::vec3 v{0.0f, 0.0f, 1.0f}; float hv = 0.0f;
    float slope = 0.0f;
    int   shape = kShapeRect;
    glm::vec4 s{0.0f};                    // rect: dash on, off, phase at -hu; tile: the hatch's direction in (u, v), spacing, stripe width (0: filled)
    int   tile = -1;                      // tile: < kGlyphTiles a glyph's; else kGlyphTiles + the package's own tile
    glm::vec3 colour{1.0f};               // linear
    float wear = kDefaultWear;
    bool  any = false;
    int   order = 0;
    uint32_t seq = 0;                     // the item it came from (the file's order)
    float seed = 0.0f;
    float range = kRangeMin;              // drawn within this many metres (draw_range)
    float feature = 0.1f;                 // its finest feature, metres (feature_size): culled below a fraction of a pixel
};

// The shared tiles: letters A-Z 0-9 - . /, then the six arrows, then the five symbols.
constexpr int kGlyphTiles = 64;           // (room in the atlas's first layer: 8 x 8 tiles of 64)
const std::vector<Tile>& glyph_tiles();
int glyph_of(char c);                     // -1: none (a space)
int arrow_tile(Arrow a);
int symbol_tile(Symbol s);

// Everything of a file as boxes, sorted for drawing (order, then the file's order); `tiles` its polygons' own tiles.
void bake(const File& f, std::vector<Decal>& out, std::vector<Tile>& tiles);

// A tile's signed distance at a point of its box (x, y in 0..1), in texels (> 0 outside) - what the shader reads.
float tile_distance(const Tile& t, float x, float y);

}  // namespace vibe::paint
