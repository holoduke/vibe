#pragma once
// PACKED MODELS (.pmesh, 2026-12-01). A model from the Blender scripts is a .mesh text file: groups
// of "mesh <name> <triangles>", then three lines a triangle of eight numbers (position, normal,
// uv), every corner written out. Text is large (the service station 55 MB, all models 310 MB of a
// release) and slow to read. A .pmesh holds the same numbers, packed:
//   - each column as an integer at the text's own precision (the tool finds how many decimals
//     each column was written with: 4 for positions and uvs, 3 for normals) - so a packed model
//     reads back as the very numbers the text has (up to the last bit of a float);
//   - the corners that are the same written once, and an index list for the triangles;
//   - both through meshoptimizer's vertex and index codecs.
// A release ships only the .pmesh (tools/texpack/meshpack_main.cpp, vibe_meshpack); the game reads the text when it
// is there (a developer's tree, the Blender scripts write it) and the packed file when it is not.
#include <cstdint>
#include <string>
#include <vector>

namespace vibe::game::meshpack {

struct SoupGroup {
    std::string name;
    std::vector<float> v;     // 8 floats a corner (px py pz nx ny nz u v), 3 corners a triangle
};

// The text file. Stops at the first line it does not understand (the group being read is
// dropped, the ones before it kept - as the game's readers always did). False: nothing read.
// A model in parts (below, "a source in parts") SAYS HOW MANY in its first part: the text's first
// line "parts <n>", a packed copy's last 8 bytes. `parts`: that number, 0 when the file does not say.
bool read_text(const char* path, std::vector<SoupGroup>& out, int* parts = nullptr);
// How many decimals each of the eight columns was written with (the most seen, at most 6).
bool text_decimals(const char* path, int dec[8]);

// dec: decimals per column (the text's). A value too large for its column's precision lowers
// that column's precision (never seen with the game's models). False on a write failure.
bool write_packed(const char* path, const std::vector<SoupGroup>& groups, const int dec[8], int parts = 0);
bool read_packed(const char* path, std::vector<SoupGroup>& out, int* parts = nullptr);

// "dir/x.mesh" -> "dir/x.pmesh"
std::string packed_path(const char* text_path);
// The text when it is there, else the packed copy.
bool read_any(const char* text_path, std::vector<SoupGroup>& out);

}  // namespace vibe::game::meshpack

// ---------------------------------------------------------------------------------------------
// COOKED MODELS (.vmk, 2026-12-04; before: the unversioned .vmc of level.cpp). What the game
// loads at run time: a model's groups as they lie in memory - indexed, wound, with bounds -
// made from the text (or the release's .pmesh) the first time the model is asked for and kept
// in <cache>/mesh/<hash of the path>.vmk. The text stays the source: a cooked file is taken
// only when its VERSION is this build's and its KEY is the source's (size and time of writing
// of every part); anything else and the model is cooked again. Read with ONE read of the file.
//   header   magic "VMK2", version, key, group count, the file's own size
//   table    per group: name, vertex count, index count, bounds, where its arrays begin
//   arrays   vertices (8 floats), indices (u32)
// A SOURCE IN PARTS: "x.mesh" may go on in "x.2.mesh", "x.3.mesh" ... (a new part begins at a
// group's start, so that no file of the repository passes the host's 50 MB advice:
// tools/mesh/split_mesh.pl). meshpack::read_any reads all parts; the key covers all of them.
// THE FIRST PART SAYS HOW MANY PARTS THERE ARE ("parts <n>", its first line; both writers put it
// there). On 2026-12-09 `beach.2.mesh` was deleted as "an unused model": half the beach - the bar's
// floor, the pier, the stairway - was gone and nothing said so, because a missing part read as a
// shorter model. Now `parts_whole` tells (the loader reports it at every load, and
// tests/test_asset_pack.cpp checks every model of the repository), and parts beyond the number
// are not read (a stale part is no longer "more of the model").
namespace vibe::game::meshcook {

constexpr uint32_t kVersion = 2;

struct Key { uint64_t size = 0; int64_t time = 0; uint32_t parts = 0; };
struct Group {
    std::string name;
    std::vector<float> verts;        // 8 floats a vertex (px py pz nx ny nz u v)
    std::vector<uint32_t> idx;
    float bmin[3] = {}, bmax[3] = {};
};

// "dir/x.mesh", 2 -> "dir/x.2.mesh" (part 1 is the path itself).
std::string part_path(const char* text_path, int part);
// Are the parts the first part names all there, and is a model in parts named as one? False: `why`
// says what is wrong, in words for the log. A model that is not there at all: true (not its business).
bool parts_whole(const char* text_path, std::string* why = nullptr);
// Where a loader's complaint goes: stderr until the game points it at its log (main.cpp).
void set_report(void (*fn)(const char* line));
void report(const char* line);
// The source's key: the text's parts when the text is there, else the packed copy's. False: no source.
bool source_key(const char* text_path, Key& out);
// <cache>/mesh/<hash>.vmk
std::string cooked_path(const char* text_path);
// False: not there, another version, another key, or damaged (then: cook again).
bool read(const std::string& file, const Key& key, std::vector<Group>& out, uint32_t version = kVersion);
// Written whole under another name, then renamed.
bool write(const std::string& file, const Key& key, const std::vector<Group>& groups, uint32_t version = kVersion);

}  // namespace vibe::game::meshcook
