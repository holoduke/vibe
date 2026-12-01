#pragma once
// PACKED BINARY FILES (.vpk, 2026-12-01): a binary asset whose bulk is vertex and index arrays
// (.qchar characters, .rockf rock kits) shipped smaller, losslessly. The packer (vibe_meshpack,
// which knows each format's layout) cuts the file into segments - plain bytes, a vertex array
// (count x stride bytes), a 32-bit index list - and runs the arrays through meshoptimizer's
// vertex / index codecs; unpacking gives back the original file byte for byte, so the game's
// readers parse the same bytes as before (from memory instead of from the file).
//
// "<file>.vpk" sits where "<file>" would; read_file_or_packed() takes the file when it is there
// (a developer's tree) and the packed copy when it is not (a release).
#include <cstdint>
#include <string>
#include <vector>

namespace vibe::segpack {

enum class Kind : uint8_t { Raw = 0, Vertex = 1, Index = 2 };
struct Segment {
    Kind kind = Kind::Raw;
    size_t offset = 0, bytes = 0;    // where in the original file
    uint32_t stride = 0;             // Vertex: bytes a vertex (a multiple of 4, <= 256)
};

// Packs `raw` cut into `segs` (they must cover it in order, without gaps). False when a segment
// does not fit its kind (then pack it all Raw).
bool pack(const std::vector<uint8_t>& raw, const std::vector<Segment>& segs, std::vector<uint8_t>& out);
bool unpack(const uint8_t* data, size_t size, std::vector<uint8_t>& raw);

std::string packed_path(const std::string& file);
bool read_whole(const std::string& path, std::vector<uint8_t>& out);
// The file's bytes, or its packed copy's unpacked; false when neither is there (or it is damaged).
bool read_file_or_packed(const std::string& path, std::vector<uint8_t>& out);
// The file or its packed copy is there.
bool file_or_packed_exists(const std::string& path);

// The segments of the game's formats (false: not that format / damaged):
bool split_qchar(const std::vector<uint8_t>& raw, std::vector<Segment>& segs);   // QCH1
bool split_rockf(const std::vector<uint8_t>& raw, std::vector<Segment>& segs);   // RKF2

}  // namespace vibe::segpack
