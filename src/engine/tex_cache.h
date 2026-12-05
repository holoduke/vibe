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
