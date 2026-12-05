#pragma once
// PACKED TEXTURES (.vtex, 2026-12-01): a texture as the GPU samples it - block-compressed (BC7,
// 16 bytes a 4 x 4 block, a quarter of RGBA8) with its whole mip chain made offline - so a
// release ships no JPG/PNG source and no decoded .qtc cache, the game decodes nothing at start
// and the texture takes a quarter of the video memory.
//
// A packed file sits next to its source with ".vtex" appended ("Foo_Color.jpg.vtex"). It is
// made by tools/texpack (vibe_texpack) from the source, at most 4096 texels a side (the size the
// game already cut 8K sources to at load). The game takes it (engine/texture.cpp) when the
// source is not there (a release) or when the source's size and time of writing are the ones the
// packed file was made from; a source edited since is read as before.
//
// Layout: Header (48 bytes), then the mips from the largest down, each (ceil(w/4) * ceil(h/4))
// blocks of 16 bytes (8 for BC1 and BC4), rows of blocks top to bottom. No CPU decoder in the game:
// every caller samples it as RGBA (engine/texture.cpp packed_vk_format / packed_swizzle).
// WHICH FORMAT (2026-12-05) is engine/tex_format.h's rule: BC5 for a normal map (x, y; the shaders
// rebuild z), BC4 for one channel, BC1 for opaque colour that passes its bar, else BC7; a map no block
// format keeps well enough is stored as plain RGBA8 mips (kFormatRGBA8) - still no decode, no mip
// making at load. Header::cook says which cook made the file (kCookVersion).
#include <cstdint>
#include <string>
#include <vector>

namespace vibe::texpack {

constexpr uint32_t kFormatBC7 = 1;     // 16 bytes a 4 x 4 block
constexpr uint32_t kFormatRGBA8 = 2;   // 4 bytes a texel: the maps BC7 cannot keep (vibe_texpack --min-psnr)
constexpr uint32_t kFormatBC1 = 3;     // 8 bytes a block: opaque colour that passes the bar (engine/tex_format.h)
constexpr uint32_t kFormatBC4 = 4;     // 8 bytes a block: one channel (heights, masks)
constexpr uint32_t kFormatBC5 = 5;     // 16 bytes a block: two channels (a normal map's x and y; z is rebuilt in the shaders)
// THE COOK'S VERSION (Header::cook, 2026-12-05). 5: the format is chosen by engine/tex_format.h with the bars
// measured that day (2 - 4: the same rule with other bars, a few hours on the development machine only).
// RAISE IT whenever the rule or a bar in tex_format.h changes: the run-time cache's file names carry it too. A file of
// an older cook (0: everything BC7 / RGBA8) is still read as what it says it is - but next to a source
// that is there it counts as stale (usable_packed), so the game makes it again; a release, where there
// is no source, plays what it ships.
constexpr uint32_t kCookVersion = 5;
constexpr uint32_t kFlagSrgbMips = 1;     // mips were averaged in linear light (a colour map)

struct Header {
    char     magic[4];        // 'V','T','X','1'
    uint32_t width, height;   // the largest mip
    uint32_t mips;
    uint32_t format;          // kFormat*
    uint32_t flags;
    uint64_t src_size;        // the source file it was made from (0 = not known)
    int64_t  src_time;        //   and its time of writing (file_time_type ticks)
    uint32_t cook;            // kCookVersion of the cook that made it (0: before 2026-12-05)
    uint32_t reserved;
};
static_assert(sizeof(Header) == 48, "vtex header layout");

struct Image {
    uint32_t width = 0, height = 0, mips = 0, format = kFormatBC7, flags = 0;
    uint32_t cook = kCookVersion;
    uint64_t src_size = 0;
    int64_t  src_time = 0;
    std::vector<uint8_t> data;    // every mip, largest first
};

// Bytes of mip `level` of a w x h texture.
size_t mip_bytes(uint32_t w, uint32_t h, uint32_t level, uint32_t format = kFormatBC7);
// Offset of mip `level` in Image::data.
size_t mip_offset(uint32_t w, uint32_t h, uint32_t level, uint32_t format = kFormatBC7);
// Mips down to 1 x 1.
uint32_t full_mip_count(uint32_t w, uint32_t h);

bool write(const std::string& path, const Image& img);
// Reads a packed file. max_dim > 0: the mips larger than that are skipped (not read).
bool read(const std::string& path, Image& out, uint32_t max_dim = 0);
bool read_header(const std::string& path, Header& out);

std::string packed_path(const std::string& source);
// The source file's size and time of writing; false when it is not there.
bool source_key(const std::string& source, uint64_t& size, int64_t& time);
// The packed file to read for `source`, or "" (none, made from another version of the source, or - the
// source being there - by an older cook).
std::string usable_packed(const std::string& source);
// The packed file of `source` when it was made from this very source by an OLDER cook, or "": good to
// show (it is what its header says) while the new copy is made (engine/tex_cache.h recook_file).
std::string stale_packed(const std::string& source);
// <source>.next.vtex (a new cook's copy, made while the old one was in use) takes the old copy's place.
// The loader calls it before it looks for the packed file.
void promote_next(const std::string& source);
// The source or its packed copy is there (the resolvers that probe several roots use it).
bool source_or_packed_exists(const std::string& source);

}  // namespace vibe::texpack
