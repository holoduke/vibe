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
bool read_text(const char* path, std::vector<SoupGroup>& out);
// How many decimals each of the eight columns was written with (the most seen, at most 6).
bool text_decimals(const char* path, int dec[8]);

// dec: decimals per column (the text's). A value too large for its column's precision lowers
// that column's precision (never seen with the game's models). False on a write failure.
bool write_packed(const char* path, const std::vector<SoupGroup>& groups, const int dec[8]);
bool read_packed(const char* path, std::vector<SoupGroup>& out);

// "dir/x.mesh" -> "dir/x.pmesh"
std::string packed_path(const char* text_path);
// The text when it is there, else the packed copy.
bool read_any(const char* text_path, std::vector<SoupGroup>& out);

}  // namespace vibe::game::meshpack
