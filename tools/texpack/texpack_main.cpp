// vibe_texpack: a JPG/PNG texture -> a packed .vtex (block-compressed with its whole mip chain, see
// src/engine/tex_pack.h; WHICH format - BC5 for a normal map, BC4 for one channel, BC1 for opaque colour
// that passes its bar, else BC7, else RGBA8 - is engine/tex_format.h's rule, the game's own). Used by tools/release/stage.sh for a release; a developer may also run
// it next to a source so the game loads the packed copy (it does while the source is unchanged).
//
//   vibe_texpack [--max N] [--srgb | --linear] [--uber 0..4] [--min-psnr dB] <source> [<out.vtex>]
//
// --max N   the largest side (default 4096 - what the game cut its 8K sources to at load; the
//           same box filter, so the packed copy is the image the game used to make)
// --srgb    a colour map: perceptual error weights, mips averaged in linear light (as the GPU's
//           blit did for an sRGB image). --linear: data (normal, height) - plain averages, equal
//           channel weights. Default: --srgb when the name says Color / albedo / basecolor / diff.
// --force N  format N whatever the bars say (1 BC7, 3 BC1, 4 BC4, 5 BC5); --decode <png>: the largest
//           level as the GPU will show it - to LOOK at what a format does to a map.
// --bc7     BC7 or RGBA8 only, as before 2026-12-05 (--min-psnr: BC7's limit then, default 35 dB).
// Prints the format kept and the largest mip's PSNR against the uncompressed image; " RGBA8 " in the
// line means no block format kept it well enough (tools/release/stage.sh ships the source then).
#include "engine/tex_format.h"
#include "engine/tex_pack.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;

namespace {

struct Rgba { int w = 0, h = 0; std::vector<uint8_t> px; };

// The game's own cut (engine/texture.cpp downsample_rgba8) - kept the same on purpose.
Rgba downsample_like_game(const Rgba& s, int dw, int dh) {
    Rgba d; d.w = dw; d.h = dh; d.px.resize(size_t(dw) * dh * 4);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            const float sx0f = float(x) * float(s.w) / float(dw), sx1f = float(x + 1) * float(s.w) / float(dw);
            const float sy0f = float(y) * float(s.h) / float(dh), sy1f = float(y + 1) * float(s.h) / float(dh);
            const int sx0 = int(sx0f), sx1 = (std::min)(s.w - 1, int(sx1f));
            const int sy0 = int(sy0f), sy1 = (std::min)(s.h - 1, int(sy1f));
            int n = 0; uint32_t r = 0, g = 0, b = 0, a = 0;
            for (int yy = sy0; yy <= sy1; ++yy)
                for (int xx = sx0; xx <= sx1; ++xx) {
                    const uint8_t* p = &s.px[(size_t(yy) * s.w + xx) * 4];
                    r += p[0]; g += p[1]; b += p[2]; a += p[3]; ++n;
                }
            if (n == 0) n = 1;
            uint8_t* o = &d.px[(size_t(y) * dw + x) * 4];
            o[0] = uint8_t(r / n); o[1] = uint8_t(g / n); o[2] = uint8_t(b / n); o[3] = uint8_t(a / n);
        }
    return d;
}

bool name_says_colour(const std::string& p) {
    std::string l = p;
    for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    const size_t slash = l.find_last_of("/\\");
    if (slash != std::string::npos) l = l.substr(slash + 1);
    for (const char* k : { "color", "colour", "albedo", "basecolor", "diff", "loading_bg", "icons" })
        if (l.find(k) != std::string::npos) return true;
    return false;
}

// <out>.jpg: the source written again as a JPG at `quality` (4:4:4 above 90), same size, and
// read back for its PSNR against the source - for the JPG/PNG maps the game reads itself (its
// own CPU work on them), which cannot ship packed.
int write_jpg(const Rgba& img, const std::string& src, const std::string& dst, int quality) {
    const std::string tmp = dst + ".tmp.jpg";
    if (!stbi_write_jpg(tmp.c_str(), img.w, img.h, 4, img.px.data(), quality)) { std::fprintf(stderr, "vibe_texpack: cannot write %s\n", tmp.c_str()); return 1; }
    int w = 0, h = 0, c = 0;
    unsigned char* back = stbi_load(tmp.c_str(), &w, &h, &c, 4);
    if (!back || w != img.w || h != img.h) { std::fprintf(stderr, "vibe_texpack: %s does not read back\n", tmp.c_str()); return 1; }
    double se[3] = {};
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (int k = 0; k < 3; ++k) { const double e = double(img.px[i * 4 + k]) - double(back[i * 4 + k]); se[k] += e * e; }
    stbi_image_free(back);
    double worst = 99.0;
    for (double s : se) worst = std::min(worst, s <= 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 * double(w) * h / s));
    std::error_code ec;
    std::filesystem::remove(dst, ec);
    std::filesystem::rename(tmp, dst, ec);
    if (ec) { std::fprintf(stderr, "vibe_texpack: cannot write %s\n", dst.c_str()); return 1; }
    std::printf("%s: %dx%d JPG q%d, %.1f MB -> %.1f MB, PSNR %.1f dB (the worst channel)\n", dst.c_str(), w, h, quality,
                double(std::filesystem::file_size(src, ec)) / 1e6, double(std::filesystem::file_size(dst, ec)) / 1e6, worst);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    int max_dim = 4096, uber = 2, srgb = -1;
    double min_psnr = 35.0;
    int jpg_quality = 95;
    bool bc7_only = false;
    int force = 0;                // --force <format id>: that format whatever the bars say (looking at what a format does)
    std::string decode_png;       // --decode <png>: the largest level as the GPU will show it, as a picture
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--max" && i + 1 < argc) max_dim = std::atoi(argv[++i]);
        else if (a == "--uber" && i + 1 < argc) uber = std::clamp(std::atoi(argv[++i]), 0, 4);
        else if (a == "--min-psnr" && i + 1 < argc) min_psnr = std::atof(argv[++i]);
        else if (a == "--jpg-quality" && i + 1 < argc) jpg_quality = std::clamp(std::atoi(argv[++i]), 50, 100);
        else if (a == "--bc7") bc7_only = true;
        else if (a == "--force" && i + 1 < argc) force = std::atoi(argv[++i]);
        else if (a == "--decode" && i + 1 < argc) decode_png = argv[++i];
        else if (a == "--srgb") srgb = 1;
        else if (a == "--linear") srgb = 0;
        else files.push_back(a);
    }
    if (files.empty() || files.size() > 2) {
        std::fprintf(stderr, "usage: vibe_texpack [--max N] [--srgb|--linear] [--uber 0..4] <source> [<out.vtex>]\n");
        return 2;
    }
    const std::string src = files[0], dst = files.size() > 1 ? files[1] : texpack::packed_path(src);
    if (srgb < 0) srgb = name_says_colour(src) ? 1 : 0;

    const auto t0 = std::chrono::steady_clock::now();
    Rgba img; int comps = 0;
    unsigned char* px = stbi_load(src.c_str(), &img.w, &img.h, &comps, 4);
    if (!px) { std::fprintf(stderr, "vibe_texpack: cannot read %s\n", src.c_str()); return 1; }
    img.px.assign(px, px + size_t(img.w) * img.h * 4);
    stbi_image_free(px);
    const int sw = img.w, sh = img.h;
    if (dst.size() > 4 && dst.compare(dst.size() - 4, 4, ".jpg") == 0) return write_jpg(img, src, dst, jpg_quality);
    if (max_dim > 0 && (img.w > max_dim || img.h > max_dim)) {
        int dw, dh;
        if (img.w >= img.h) { dw = max_dim; dh = std::max(1, img.h * max_dim / img.w); }
        else                { dh = max_dim; dw = std::max(1, img.w * max_dim / img.h); }
        img = downsample_like_game(img, dw, dh);
    }

    {
        const texfmt::Traits t = texfmt::analyse(img.px.data(), img.w, img.h);
        std::printf("traits: opaque %d grey %d normal-like %d (blue under 0.5 in %.1f %% of the texels, %.1f levels from a unit normal's z on average); name says normal %d\n", int(t.opaque), int(t.grey), int(t.unit_normal),
                    t.z_off_share * 100.0, t.z_mean_dev, int(texfmt::label_says_normal(src.c_str())));
    }
    texpack::Image out;
    out.width = uint32_t(img.w); out.height = uint32_t(img.h);
    out.flags = srgb ? texpack::kFlagSrgbMips : 0;
    texpack::source_key(src, out.src_size, out.src_time);
    texfmt::Quality q;
    std::string refused;
    if (force > 0) {
        out.format = uint32_t(force);
        out.data = texfmt::encode_mips(img.px.data(), img.w, img.h, srgb != 0, out.format, out.mips, q, 0, uber);
    } else if (bc7_only) {
        out.format = texpack::kFormatBC7;
        out.data = texfmt::encode_mips(img.px.data(), img.w, img.h, srgb != 0, texpack::kFormatBC7, out.mips, q, 0, uber);
        if (q.worst < min_psnr) {
            texfmt::Quality none;
            out.format = texpack::kFormatRGBA8;
            out.data = texfmt::encode_mips(img.px.data(), img.w, img.h, srgb != 0, texpack::kFormatRGBA8, out.mips, none, 0, uber);
        }
    } else {
        // (the label the rule reads is the file's name: "..._NormalGL.jpg", "..._Displacement.jpg")
        texfmt::Cooked c = texfmt::cook(src.c_str(), img.px.data(), img.w, img.h, srgb != 0, 0, uber, true);
        out.format = c.format; out.mips = c.mips; out.data = std::move(c.data); q = c.q;
        if (c.tried) {
            char b[160];
            std::snprintf(b, sizeof(b), "; %s refused: %.1f dB, smooth blocks %.0f %% at %.2f rms", texfmt::format_name(c.tried), c.tried_q.worst,
                          c.tried_q.smooth_share * 100.0, c.tried_q.smooth_rms);
            refused = b;
        }
    }
    if (!decode_png.empty()) {
        std::vector<uint8_t> px = texfmt::decode_level(out.format, out.data.data(), img.w, img.h);
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
        stbi_write_png(decode_png.c_str(), img.w, img.h, 4, px.data(), img.w * 4);
    }
    if (!texpack::write(dst, out)) { std::fprintf(stderr, "vibe_texpack: cannot write %s\n", dst.c_str()); return 1; }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%s: %dx%d -> %ux%u %s %s, %u mips, %.1f MB, PSNR %.1f dB (r %.1f g %.1f b %.1f a %.1f; smooth blocks %.0f %% at %.2f rms%s), %.1f s\n", dst.c_str(), sw, sh, out.width, out.height,
                texfmt::format_name(out.format), srgb ? "srgb" : "linear", out.mips,
                double(out.data.size() + sizeof(texpack::Header)) / 1e6, q.worst, q.psnr[0], q.psnr[1], q.psnr[2], q.psnr[3], q.smooth_share * 100.0, q.smooth_rms,
                refused.c_str(), s);
    return 0;
}
