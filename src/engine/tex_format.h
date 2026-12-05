#pragma once
// WHICH BLOCK FORMAT A TEXTURE IS KEPT IN (2026-12-05), and the encoders for it. One rule for the
// run-time cache (engine/tex_cache.cpp) and the release packer (tools/texpack): `cook`.
//
// Before: BC7 for everything (8 bits a texel), plain RGBA8 (32 bits) where BC7 lost too much - which
// was most of the noisy normal maps. Now, by what the texture IS (read from its pixels and its name):
//
//   a NORMAL MAP   - linear, opaque, the name says "normal" (or ends in _n), and its blue is near what x
//                    and y leave for a unit vector: BC5, x and y alone at 8 bits a texel, each with its
//                    own endpoints (better than BC7's shared ones, and never RGBA8). The shaders rebuild
//                    z (shaders/normal_map.glsl nm_unpack; `normal_z` here is the same sum for the tests).
//                    What is kept is x, y of the texel MADE UNIT (every level): a scan's normals are a
//                    little short (JPG noise, 8K averaged down), and the shaders that light with them
//                    normalise - so the direction they get is the one they got. A map whose blue is NOT
//                    a normal's z (a constant, a flattened z: mean distance over kMaxNormalDev) keeps
//                    all its channels: its readers may use x and y as stored.
//   ONE CHANNEL    - linear, opaque, r = g = b in every texel (heights, displacement, masks): BC4,
//                    4 bits a texel; the image view repeats the channel in g and b, so no shader changes.
//   OPAQUE COLOUR  - sRGB, opaque: BC1, 4 bits a texel, ONLY where it passes the bar below; else BC7.
//   everything else, and whatever fails its bar: BC7 as before, RGBA8 when BC7 fails too.
//
// THE BARS (measured on the largest level, against the uncompressed pixels):
//   BC5: x and y each at kMinPsnrNormal dB or better (35, BC7's own limit - what fails it would be RGBA8).
//   BC4: the channel at the label's limit (min_psnr_for: 46 dB for heights / displacement, else 35).
//   BC1: the worst colour channel at kMinPsnrBc1 dB or better, AND in the SMOOTH blocks (every channel
//        within kSmoothRange levels across the block: skies, skin, paint, plaster) an RMS error of at
//        most kMaxSmoothRms levels when such blocks are kSmoothShare of the picture or more - BC1's
//        5:6:5 endpoints band a slow gradient long before the PSNR of a busy picture shows it.
//        (Measured 2026-12-05 on the game's own maps, docs/ARCHITECTURE.md: BC7 itself shows 0.4 - 1.0 rms
//        in smooth blocks and is accepted from 35 dB, so BC1 is taken only where it is no worse than
//        that; photo scans of brick, wood, rock and the soldier's skin come out of BC1 at 38 - 39 dB and
//        1.6 - 1.7 rms and stay BC7.)
//   BC7: the worst channel at the label's limit (as before).
//
// No Vulkan here. Tests: tests/test_tex_format.cpp, tag [texformat].
#include <cstdint>
#include <vector>

namespace vibe::texfmt {

constexpr double kMinPsnrNormal = 35.0;     // (the limit BC7 has always had here: a noisy scan BC7 kept at 23 - 32 dB comes out of BC5 at 39 - 44)
constexpr double kMaxNormalDev = 24.0;     // levels: how far blue may lie from a unit normal's z, on average (Traits::unit_normal)
constexpr double kMinPsnrBc1 = 40.0;
constexpr int    kSmoothRange = 12;        // a block is smooth when max - min of every channel is at most this
constexpr double kMaxSmoothRms = 1.0;      // levels of 255
constexpr double kSmoothShare = 0.02;

// What the pixels say.
struct Traits {
    bool opaque = false;        // alpha 255 everywhere
    bool grey = false;          // opaque and r = g = b everywhere
    bool unit_normal = false;   // opaque, blue >= 0.5 nearly everywhere and near the z that x, y leave (kMaxNormalDev)
    double z_off_share = 0.0;   // the share of texels whose blue is under 0.5 (z <= 0)
    double z_mean_dev = 0.0;    // the mean distance of blue from the z of a unit normal, levels
};
Traits analyse(const unsigned char* rgba, int w, int h);

// The name says it is a normal map ("normal", "_nor", "_nrm", or "_n" at the end of the stem / before the hash).
bool label_says_normal(const char* label);

// The format to try first (a texpack::kFormat* id) - the choice rule, before any measuring.
uint32_t first_choice(const Traits& t, bool srgb, bool label_normal);

// The quality of an encoded largest level against its source.
struct Quality {
    double psnr[4] = { 99.0, 99.0, 99.0, 99.0 };   // per channel (the ones the format holds), dB
    double worst = 99.0;                           // the least of them
    double smooth_rms = 0.0;                       // RMS error in the smooth blocks, levels of 255 (colour channels)
    double smooth_share = 0.0;                     // the smooth blocks' share of all blocks
};
// The label's PSNR limit for BC7 / BC4 (46 dB for height / displacement maps, else 35).
double min_psnr_for(const char* label, bool srgb);
// Does a texture encoded in `format` with this quality pass its bar?
bool passes(uint32_t format, const Quality& q, const char* label, bool srgb);

// Every level of an RGBA8 image in `format` (texpack layout: the largest first), and the largest
// level's quality. `srgb`: the levels are averaged in linear light. `effort`: 0 the run-time cache's
// (fast), 2 the packer's. kFormatRGBA8 gives the plain levels.
std::vector<uint8_t> encode_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t format,
                                 uint32_t& mips, Quality& q, int threads = 0, int effort = 0);

// The whole rule: the first choice, measured; BC7 when it fails; RGBA8 when BC7 fails too.
struct Cooked {
    uint32_t format = 0;             // texpack::kFormat*
    uint32_t mips = 0;
    std::vector<uint8_t> data;       // empty when format is kFormatRGBA8 and `rgba_levels` was false
    Quality q;                       // of the format kept (of BC7 when RGBA8 was kept)
    uint32_t tried = 0;              // the first choice, when it was refused (0: it was kept or was BC7)
    Quality tried_q;
};
Cooked cook(const char* label, const unsigned char* rgba, int w, int h, bool srgb, int threads = 0, int effort = 0,
            bool rgba_levels = true);

// z of a unit normal from its x and y (-1..1): shaders/normal_map.glsl nm_unpack does the same sum.
float normal_z(float x, float y);
// A stored normal texel (0..1 each) as the shader reads it: z from the texel unless blue is under a
// quarter - what a two-channel (BC5) image samples as - then rebuilt. Returns x, y, z in -1..1.
void nm_unpack(const float texel[3], float out[3]);

const char* format_name(uint32_t format);
// One encoded level back as RGBA8 (the packer's --decode picture, tests): what the GPU would sample,
// before the view's channel mapping (BC4: the channel in r; BC5: x, y in r, g).
std::vector<uint8_t> decode_level(uint32_t format, const uint8_t* data, int w, int h);

// A normal map with its HEIGHT IN THE ALPHA cut in two pictures the rule above can each keep well (2026-12-05;
// vk_engine/nheight.h): `nrm` the same texels with alpha 255 (opaque: a unit normal map, BC5), `hgt` the height as a grey
// picture (r = g = b = the alpha, alpha 255: BC4). Four unrelated channels kept RGBA8 (4 bytes a texel); the two
// cost 1.5.
void split_normal_height(const unsigned char* rgba, int w, int h, std::vector<uint8_t>& nrm, std::vector<uint8_t>& hgt);

}  // namespace vibe::texfmt
