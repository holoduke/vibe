#pragma once
// RUN-TIME TEXTURE CACHE (2026-12-01): the textures the game makes or decodes itself as RGBA8
// (office / station / shop / rocket sets, the terrain's PBR sets, foliage and soldier atlases, tree
// impostors, file textures without a .vtex) are kept block-compressed in video memory.
//
// WHICH FORMAT: engine/tex_format.h (2026-12-05) - BC5 for normal maps, BC4 for one channel, BC1 for
// opaque colour that passes its bar, else BC7, else RGBA8. "BC7" below reads as "its block format".
// The cook's version is in the copies' names (-v<n>) and in a packed file's header (texpack::kCookVersion):
// an older cook's copy is used once more while the new one is made in the background - never misread,
// never a run in RGBA8 because the rule changed.
//
// The first time a texture's pixels are seen it is uploaded as RGBA8 as before and its BC7 copy
// (every mip, engine/tex_pack.h layout) is made on a background thread and written to
// cache/tex/<label>-<hash>.vtex; every later start finds it by the pixels' hash and uploads the
// BC7 copy: a quarter of the video memory, no mip blits. A texture whose pixels change from run to
// run is simply never found (copies not used for 30 days are removed).
//
// A map BC7 keeps badly (a channel's PSNR below the limit: 35 dB, 46 dB for height /
// displacement maps) is not compressed: a marker file remembers that, it stays RGBA8.
// VIBE_NO_TEX_CACHE=1: off (every texture RGBA8 as before). VIBE_LOG_TEX_CACHE=1: each hit / miss.
// VIBE_TEX_CACHE_SYNC=1: a missing copy is made right away at upload (start-up slower; to fill the
// cache in one run).
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe::texcache {

// Looks for the cached copy of these pixels. true: `data` holds the mips (largest first),
// `mips` how many, `format` a texpack::kFormat*. `max_dim` > 0: mips larger than that skipped
// (w / h then come back smaller). `stale` given: a copy made by an older cook (before the format rule
// of engine/tex_format.h) is taken too and *stale set - the caller uses it and calls schedule.
bool find(const char* label, const unsigned char* rgba, int& w, int& h, bool srgb,
          std::vector<uint8_t>& data, int& mips, uint32_t& format, uint32_t max_dim = 0, std::string* path_out = nullptr,
          bool* stale = nullptr);

// Queues the BC7 encoding of these pixels (copied) for the next start. Skipped when the queue holds
// too much already (it is then made on a later start) or the texture was found to keep badly.
// `source`: the file the pixels are (unchanged) - its copy is then written next to it as
// <source>.vtex (engine/tex_pack.h, keyed by the file's size and time), which the loader reads
// without decoding the file at all.
void schedule(const char* label, const unsigned char* rgba, int w, int h, bool srgb, const char* source = nullptr);

bool enabled();

// For the unit test: BC7 mips of an RGBA8 image (`srgb`: mips averaged in linear light), and the
// worst channel's PSNR of the largest mip in dB.
std::vector<uint8_t> encode_bc7_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t& mips,
                                     double& worst_psnr, int threads = 0);
// The PSNR limit for a texture of this label / kind.
double min_psnr_for(const char* label, bool srgb);

}  // namespace vibe::texcache

namespace vibe::texcache {
// A cached copy found for a file's unchanged pixels: written next to the file as <source>.vtex
// too (once), so later starts read it without decoding the file.
void keep_next_to(const char* source, const std::vector<uint8_t>& data, int w, int h, int mips, bool srgb, uint32_t format = 1);
// The same from the cache's file (when only some of its levels were read).
void keep_file_next_to(const char* source, const std::string& cache_file);
// A file whose packed copy next to it was made by an older cook (texpack::stale_packed): the copy is made
// again on the background thread, which reads the file itself through `decode` (the file's pixels at
// want_w x want_h - the size the old copy has - as RGBA8). Once a run for a file. Any thread.
using FileDecoder = bool (*)(const std::string& path, int want_w, int want_h, std::vector<uint8_t>& px, int& w, int& h);
void recook_file(const std::string& source, int w, int h, bool srgb, FileDecoder decode);
// false with VIBE_NO_VTEX_WRITE=1: no <source>.vtex is written, a file's copy is kept in the cache folder.
bool writes_next_to_source();
}  // namespace vibe::texcache

namespace vibe::texcache {
// A cache file's name in parts: "<label>-<16 hex>[-v<cook>].<ext>". cook 0: the unversioned names of
// before 2026-12-05. False: not a copy's or a marker's name.
struct NameParts { std::string base; int cook = 0; std::string ext; };
bool parse_name(const std::string& file_name, NameParts& out);     // (inline below: the unit tests link without tex_cache.cpp)
// The start-up clean-up's rule for one file (2026-12-06; the 30-day rule beside it is for textures
// no longer made): a copy of an OLDER cook that nobody used for kOldCookHours goes - at once when its
// name carries a version (only a build of that cook reads it, and using it renews its time), an
// unversioned one only when this cook's copy or marker of the same pixels is there (it is what a
// texture is drawn from while its new copy is being made). Measured in the shared tree: 2.9 GB of
// 4.3 GB were copies of cooks 0, 2 and 3.
constexpr int kOldCookHours = 72;
bool old_cook_copy_goes(const NameParts& n, int current_cook, double hours_unused, bool current_sibling);

inline bool parse_name(const std::string& file_name, NameParts& out) {
    const size_t dot = file_name.rfind('.');
    if (dot == std::string::npos) return false;
    out.ext = file_name.substr(dot + 1);
    if (out.ext != "vtex" && out.ext != "keep") return false;
    std::string stem = file_name.substr(0, dot);
    out.cook = 0;
    const size_t v = stem.rfind("-v");
    if (v != std::string::npos && v + 2 < stem.size() && stem.find_first_not_of("0123456789", v + 2) == std::string::npos) {
        out.cook = std::atoi(stem.c_str() + v + 2);
        stem.resize(v);
    }
    // "<label>-<16 hex>"
    if (stem.size() < 18 || stem[stem.size() - 17] != '-') return false;
    if (stem.find_first_not_of("0123456789abcdef", stem.size() - 16) != std::string::npos) return false;
    out.base = stem;
    return true;
}

inline bool old_cook_copy_goes(const NameParts& n, int current_cook, double hours_unused, bool current_sibling) {
    if (n.cook >= current_cook || hours_unused < double(kOldCookHours)) return false;
    return n.cook > 0 || current_sibling;
}
}  // namespace vibe::texcache
