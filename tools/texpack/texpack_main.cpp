// vibe_texpack: a JPG/PNG texture -> a packed .vtex (BC7 with its whole mip chain, see
// src/engine/tex_pack.h). Used by tools/release/stage.sh for a release; a developer may also run
// it next to a source so the game loads the packed copy (it does while the source is unchanged).
//
//   vibe_texpack [--max N] [--srgb | --linear] [--uber 0..4] [--min-psnr dB] <source> [<out.vtex>]
//
// --max N   the largest side (default 4096 - what the game cut its 8K sources to at load; the
//           same box filter, so the packed copy is the image the game used to make)
// --srgb    a colour map: perceptual error weights, mips averaged in linear light (as the GPU's
//           blit did for an sRGB image). --linear: data (normal, height) - plain averages, equal
//           channel weights. Default: --srgb when the name says Color / albedo / basecolor / diff.
// --min-psnr  when a channel of the largest mip comes out of BC7 worse than this (default 35 dB:
//           noisy normal maps), the map is stored as plain RGBA8 mips instead.
// Prints the largest mip's PSNR against the uncompressed image.
#include "engine/tex_pack.h"

#include "bc7decomp.h"
#include "bc7enc.h"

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

float g_to_lin[256];
uint8_t lin_to_srgb(float l) {
    l = std::clamp(l, 0.0f, 1.0f);
    const float s = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
    return uint8_t(std::lround(s * 255.0f));
}

// Half size, 2 x 2 average (the last row / column repeated on an odd side).
Rgba half(const Rgba& s, bool srgb) {
    Rgba d; d.w = std::max(1, s.w / 2); d.h = std::max(1, s.h / 2); d.px.resize(size_t(d.w) * d.h * 4);
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x) {
            const int x0 = std::min(s.w - 1, x * 2), x1 = std::min(s.w - 1, x * 2 + 1);
            const int y0 = std::min(s.h - 1, y * 2), y1 = std::min(s.h - 1, y * 2 + 1);
            const uint8_t* p[4] = { &s.px[(size_t(y0) * s.w + x0) * 4], &s.px[(size_t(y0) * s.w + x1) * 4],
                                    &s.px[(size_t(y1) * s.w + x0) * 4], &s.px[(size_t(y1) * s.w + x1) * 4] };
            uint8_t* o = &d.px[(size_t(y) * d.w + x) * 4];
            for (int c = 0; c < 4; ++c) {
                if (srgb && c < 3) {
                    const float l = (g_to_lin[p[0][c]] + g_to_lin[p[1][c]] + g_to_lin[p[2][c]] + g_to_lin[p[3][c]]) * 0.25f;
                    o[c] = lin_to_srgb(l);
                } else {
                    o[c] = uint8_t((p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2) / 4);
                }
            }
        }
    return d;
}

std::vector<uint8_t> encode_bc7(const Rgba& img, const bc7enc_compress_block_params& prm) {
    const int bw = (img.w + 3) / 4, bh = (img.h + 3) / 4;
    std::vector<uint8_t> out(size_t(bw) * bh * 16);
    std::atomic<int> next{ 0 };
    auto work = [&]() {
        for (int by; (by = next.fetch_add(1)) < bh;)
            for (int bx = 0; bx < bw; ++bx) {
                uint8_t blk[64];
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        const int sx = std::min(img.w - 1, bx * 4 + x), sy = std::min(img.h - 1, by * 4 + y);
                        std::memcpy(&blk[(y * 4 + x) * 4], &img.px[(size_t(sy) * img.w + sx) * 4], 4);
                    }
                bc7enc_compress_block(&out[(size_t(by) * bw + bx) * 16], blk, &prm);
            }
    };
    const unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> th;
    for (unsigned i = 0; i < nt; ++i) th.emplace_back(work);
    for (auto& t : th) t.join();
    return out;
}

// PSNR of the whole and of each channel (r g b a), dB.
void psnr_bc7(const Rgba& img, const uint8_t* bc, double out[5]) {
    const int bw = (img.w + 3) / 4, bh = (img.h + 3) / 4;
    double se[4] = {}; size_t n = 0;
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            bc7decomp::color_rgba px[16];
            bc7decomp::unpack_bc7(bc + (size_t(by) * bw + bx) * 16, px);
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const int sx = bx * 4 + x, sy = by * 4 + y;
                    if (sx >= img.w || sy >= img.h) continue;
                    const uint8_t* s = &img.px[(size_t(sy) * img.w + sx) * 4];
                    for (int c = 0; c < 4; ++c) { const double e = double(s[c]) - double(px[y * 4 + x].m_comps[c]); se[c] += e * e; }
                    n += 1;
                }
        }
    auto db = [](double mse) { return mse <= 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse); };
    const double nn = double(std::max<size_t>(1, n));
    out[0] = db((se[0] + se[1] + se[2] + se[3]) / (4.0 * nn));
    for (int c = 0; c < 4; ++c) out[1 + c] = db(se[c] / nn);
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
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--max" && i + 1 < argc) max_dim = std::atoi(argv[++i]);
        else if (a == "--uber" && i + 1 < argc) uber = std::clamp(std::atoi(argv[++i]), 0, BC7ENC_MAX_UBER_LEVEL);
        else if (a == "--min-psnr" && i + 1 < argc) min_psnr = std::atof(argv[++i]);
        else if (a == "--jpg-quality" && i + 1 < argc) jpg_quality = std::clamp(std::atoi(argv[++i]), 50, 100);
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
    for (int i = 0; i < 256; ++i) { const float s = float(i) / 255.0f; g_to_lin[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); }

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

    bc7enc_compress_block_init();
    bc7enc_compress_block_params prm;
    bc7enc_compress_block_params_init(&prm);
    if (!srgb) bc7enc_compress_block_params_init_linear_weights(&prm);
    prm.m_uber_level = uint32_t(uber);

    texpack::Image out;
    out.width = uint32_t(img.w); out.height = uint32_t(img.h);
    out.mips = texpack::full_mip_count(out.width, out.height);
    out.flags = srgb ? texpack::kFlagSrgbMips : 0;
    texpack::source_key(src, out.src_size, out.src_time);
    double psnr0[5] = {};
    Rgba level = img;
    for (uint32_t m = 0; m < out.mips; ++m) {
        if (m > 0) level = half(level, srgb != 0);
        if (out.format == texpack::kFormatRGBA8) { out.data.insert(out.data.end(), level.px.begin(), level.px.end()); continue; }
        std::vector<uint8_t> bc = encode_bc7(level, prm);
        if (bc.size() != texpack::mip_bytes(out.width, out.height, m)) { std::fprintf(stderr, "vibe_texpack: mip %u size\n", m); return 1; }
        if (m == 0) {
            psnr_bc7(level, bc.data(), psnr0);
            // A channel BC7 keeps worse than min_psnr (a noisy normal map): plain RGBA8 mips instead.
            if (std::min({ psnr0[1], psnr0[2], psnr0[3], psnr0[4] }) < min_psnr) {
                out.format = texpack::kFormatRGBA8;
                out.data.insert(out.data.end(), level.px.begin(), level.px.end());
                continue;
            }
        }
        out.data.insert(out.data.end(), bc.begin(), bc.end());
    }
    if (!texpack::write(dst, out)) { std::fprintf(stderr, "vibe_texpack: cannot write %s\n", dst.c_str()); return 1; }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%s: %dx%d -> %ux%u %s %s, %u mips, %.1f MB, BC7 PSNR %.1f dB (r %.1f g %.1f b %.1f a %.1f), %.1f s\n", dst.c_str(), sw, sh, out.width, out.height,
                out.format == texpack::kFormatRGBA8 ? "RGBA8" : "BC7", srgb ? "srgb" : "linear", out.mips,
                double(out.data.size() + sizeof(texpack::Header)) / 1e6, psnr0[0], psnr0[1], psnr0[2], psnr0[3], psnr0[4], s);
    return 0;
}
