// Which block format a texture is kept in, and the encoders (see tex_format.h).
#include "engine/tex_format.h"

#include "engine/tex_pack.h"

#include "bc7decomp.h"
#include "bc7enc.h"
#include "rgbcx.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace vibe::texfmt {

namespace {

float g_to_lin[256];
std::once_flag g_init;
void init_once() {
    std::call_once(g_init, [] {
        for (int i = 0; i < 256; ++i) {
            const float s = float(i) / 255.0f;
            g_to_lin[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        bc7enc_compress_block_init();
        rgbcx::init(rgbcx::bc1_approx_mode::cBC1Ideal);
    });
}
uint8_t lin_to_srgb(float l) {
    l = std::clamp(l, 0.0f, 1.0f);
    const float s = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
    return uint8_t(std::lround(s * 255.0f));
}

// Half size, 2 x 2 average (the last row / column repeated on an odd side) - what the GPU's linear
// blit made (in linear light for an sRGB image).
void half(const std::vector<uint8_t>& s, int sw, int sh, std::vector<uint8_t>& d, int& dw, int& dh, bool srgb) {
    dw = std::max(1, sw / 2); dh = std::max(1, sh / 2);
    d.resize(size_t(dw) * dh * 4);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            const int x0 = std::min(sw - 1, x * 2), x1 = std::min(sw - 1, x * 2 + 1);
            const int y0 = std::min(sh - 1, y * 2), y1 = std::min(sh - 1, y * 2 + 1);
            const uint8_t* p[4] = { &s[(size_t(y0) * sw + x0) * 4], &s[(size_t(y0) * sw + x1) * 4],
                                    &s[(size_t(y1) * sw + x0) * 4], &s[(size_t(y1) * sw + x1) * 4] };
            uint8_t* o = &d[(size_t(y) * dw + x) * 4];
            for (int c = 0; c < 4; ++c) {
                if (srgb && c < 3) o[c] = lin_to_srgb((g_to_lin[p[0][c]] + g_to_lin[p[1][c]] + g_to_lin[p[2][c]] + g_to_lin[p[3][c]]) * 0.25f);
                else o[c] = uint8_t((p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2) / 4);
            }
        }
}

// A level of a normal map, halved: the average of four unit vectors is shorter than one, and its blue
// no longer what x and y leave. BC5 keeps x and y only, so nothing to do for it - but the plain average
// of x and y IS what the GPU's blit made, so the levels match the uncompressed ones' x and y.

size_t block_bytes(uint32_t format) { return (format == texpack::kFormatBC1 || format == texpack::kFormatBC4) ? 8 : 16; }

void fetch_block(const uint8_t* px, int w, int h, int bx, int by, uint8_t blk[64]) {
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const int sx = std::min(w - 1, bx * 4 + x), sy = std::min(h - 1, by * 4 + y);
            std::memcpy(&blk[(y * 4 + x) * 4], &px[(size_t(sy) * w + sx) * 4], 4);
        }
}

void encode_level(const uint8_t* px, int w, int h, uint32_t format, bool srgb, int effort, uint8_t* out, int threads) {
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t bb = block_bytes(format);
    bc7enc_compress_block_params prm;
    bc7enc_compress_block_params_init(&prm);
    if (!srgb) bc7enc_compress_block_params_init_linear_weights(&prm);
    prm.m_uber_level = uint32_t(std::clamp(effort, 0, BC7ENC_MAX_UBER_LEVEL));
    const uint32_t bc1_level = effort >= 2 ? 18u : 10u;
    std::atomic<int> next{ 0 };
    auto work = [&]() {
        for (int by; (by = next.fetch_add(1)) < bh;)
            for (int bx = 0; bx < bw; ++bx) {
                uint8_t blk[64];
                fetch_block(px, w, h, bx, by, blk);
                uint8_t* dst = &out[(size_t(by) * bw + bx) * bb];
                switch (format) {
                    case texpack::kFormatBC1: rgbcx::encode_bc1(bc1_level, dst, blk, true, false); break;
                    case texpack::kFormatBC4: rgbcx::encode_bc4_hq(dst, blk, 4); break;
                    case texpack::kFormatBC5: rgbcx::encode_bc5_hq(dst, blk, 0, 1, 4); break;
                    default: bc7enc_compress_block(dst, blk, &prm); break;
                }
            }
    };
    const int nt = std::max(1, std::min(threads, bh));
    std::vector<std::thread> th;
    for (int i = 1; i < nt; ++i) th.emplace_back(work);
    work();
    for (auto& t : th) t.join();
}

// The channels a format holds.
int channels_of(uint32_t format) {
    switch (format) {
        case texpack::kFormatBC1: return 3;
        case texpack::kFormatBC4: return 1;
        case texpack::kFormatBC5: return 2;
        default: return 4;
    }
}

void decode_block(uint32_t format, const uint8_t* src, uint8_t d[64]) {
    switch (format) {
        case texpack::kFormatBC1: rgbcx::unpack_bc1(src, d, true); break;
        case texpack::kFormatBC4: std::memset(d, 255, 64); rgbcx::unpack_bc4(src, d, 4); break;
        case texpack::kFormatBC5: std::memset(d, 255, 64); rgbcx::unpack_bc5(src, d, 0, 1, 4); break;
        default: {
            bc7decomp::color_rgba c[16];
            bc7decomp::unpack_bc7(src, c);
            for (int i = 0; i < 16; ++i) std::memcpy(&d[i * 4], c[i].m_comps, 4);
        }
    }
}

Quality measure(const uint8_t* px, int w, int h, uint32_t format, const uint8_t* bc) {
    const int bw = (w + 3) / 4, bh = (h + 3) / 4, nc = channels_of(format), ncol = std::min(nc, 3);
    const size_t bb = block_bytes(format);
    double se[4] = {}, smooth_se = 0.0;
    size_t n = 0, smooth_n = 0, smooth_blocks = 0;
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            uint8_t d[64];
            decode_block(format, bc + (size_t(by) * bw + bx) * bb, d);
            int lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
            double bse = 0.0; int bn = 0;
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const int sx = bx * 4 + x, sy = by * 4 + y;
                    if (sx >= w || sy >= h) continue;
                    const uint8_t* s = &px[(size_t(sy) * w + sx) * 4];
                    for (int c = 0; c < nc; ++c) {
                        const double e = double(s[c]) - double(d[(y * 4 + x) * 4 + c]);
                        se[c] += e * e;
                        if (c < 3) { bse += e * e; ++bn; lo[c] = std::min(lo[c], int(s[c])); hi[c] = std::max(hi[c], int(s[c])); }
                    }
                    ++n;
                }
            bool smooth = bn > 0;
            for (int c = 0; c < ncol; ++c) smooth = smooth && hi[c] - lo[c] <= kSmoothRange;
            if (smooth) { smooth_se += bse; smooth_n += size_t(bn); ++smooth_blocks; }
        }
    Quality q;
    for (int c = 0; c < nc; ++c) {
        const double mse = se[c] / double(std::max<size_t>(1, n));
        q.psnr[c] = mse <= 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
        q.worst = std::min(q.worst, q.psnr[c]);
    }
    q.smooth_rms = smooth_n ? std::sqrt(smooth_se / double(smooth_n)) : 0.0;
    q.smooth_share = double(smooth_blocks) / double(std::max(1, bw * bh));
    return q;
}

std::string lower(const char* s) {
    std::string l = s ? s : "";
    for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    return l;
}

}  // namespace

static void unit_normals(std::vector<uint8_t>& px) {
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        const float x = float(px[i]) * (2.0f / 255.0f) - 1.0f, y = float(px[i + 1]) * (2.0f / 255.0f) - 1.0f;
        const float z = (std::max)(float(px[i + 2]) * (2.0f / 255.0f) - 1.0f, 0.0f);
        const float l = std::sqrt(x * x + y * y + z * z);
        if (l < 1e-4f) { px[i] = px[i + 1] = 128; px[i + 2] = 255; continue; }
        px[i]     = uint8_t(std::lround((x / l * 0.5f + 0.5f) * 255.0f));
        px[i + 1] = uint8_t(std::lround((y / l * 0.5f + 0.5f) * 255.0f));
        px[i + 2] = uint8_t(std::lround((z / l * 0.5f + 0.5f) * 255.0f));
    }
}

Traits analyse(const unsigned char* rgba, int w, int h) {
    Traits t;
    const size_t n = size_t(w) * size_t(h);
    if (!rgba || n == 0) return t;
    bool opaque = true, grey = true;
    size_t off = 0;            // texels whose blue says z <= 0: no normal of a surface
    double dev = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char* p = rgba + i * 4;
        if (p[3] != 255) { opaque = false; break; }
        if (p[0] != p[1] || p[1] != p[2]) grey = false;
        const float x = float(p[0]) * (2.0f / 255.0f) - 1.0f, y = float(p[1]) * (2.0f / 255.0f) - 1.0f;
        const float z = (normal_z(x, y) * 0.5f + 0.5f) * 255.0f;
        const float e = std::abs(z - float(p[2]));
        dev += e;
        if (p[2] < 128) ++off;
    }
    t.opaque = opaque;
    t.grey = opaque && grey;
    // (JPG noise and the shortening that comes of averaging 8K down are let through - the scans measure
    //  2 - 20 levels; a map whose blue is something else - a constant, a flattened z - measures 50 and up)
    t.z_off_share = double(off) / double(n); t.z_mean_dev = dev / double(n);
    t.unit_normal = opaque && !t.grey && t.z_off_share <= 0.01 && t.z_mean_dev <= kMaxNormalDev;
    return t;
}

bool label_says_normal(const char* label) {
    std::string l = lower(label);
    const size_t slash = l.find_last_of("/\\");
    if (slash != std::string::npos) l = l.substr(slash + 1);
    for (const char* k : { "normal", "_nor", "_nrm" })
        if (l.find(k) != std::string::npos) return true;
    const size_t dot = l.find_last_of('.');
    if (dot != std::string::npos && dot > 0) l = l.substr(0, dot);
    return l.size() >= 2 && l.compare(l.size() - 2, 2, "_n") == 0;
}

uint32_t first_choice(const Traits& t, bool srgb, bool label_normal) {
    if (!srgb && t.grey) return texpack::kFormatBC4;
    if (!srgb && label_normal && t.unit_normal) return texpack::kFormatBC5;
    if (srgb && t.opaque) return texpack::kFormatBC1;
    return texpack::kFormatBC7;
}

double min_psnr_for(const char* label, bool /*srgb*/) {
    const std::string l = lower(label);
    for (const char* k : { "height", "displacement", "ssdm", "_disp", "depth" })
        if (l.find(k) != std::string::npos) return 46.0;
    return 35.0;   // (what the release packer keeps: tools/texpack --min-psnr)
}

bool passes(uint32_t format, const Quality& q, const char* label, bool srgb) {
    switch (format) {
        case texpack::kFormatBC5: return q.worst >= kMinPsnrNormal;
        case texpack::kFormatBC1: return q.worst >= kMinPsnrBc1 && (q.smooth_share < kSmoothShare || q.smooth_rms <= kMaxSmoothRms);
        case texpack::kFormatRGBA8: return true;
        default: return q.worst >= min_psnr_for(label, srgb);      // BC4, BC7
    }
}

std::vector<uint8_t> encode_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t format,
                                 uint32_t& mips, Quality& q, int threads, int effort) {
    init_once();
    if (threads <= 0) threads = std::max(1, int(std::thread::hardware_concurrency()));
    mips = texpack::full_mip_count(uint32_t(w), uint32_t(h));
    std::vector<uint8_t> out(texpack::mip_offset(uint32_t(w), uint32_t(h), mips, format));
    std::vector<uint8_t> lvl(rgba, rgba + size_t(w) * h * 4), nxt, unit;
    int lw = w, lh = h;
    q = Quality{};
    for (uint32_t m = 0; m < mips; ++m) {
        if (m > 0) { int nw, nh; half(lvl, lw, lh, nxt, nw, nh, srgb); lvl.swap(nxt); lw = nw; lh = nh; }
        uint8_t* dst = out.data() + texpack::mip_offset(uint32_t(w), uint32_t(h), m, format);
        if (format == texpack::kFormatRGBA8) { std::memcpy(dst, lvl.data(), lvl.size()); continue; }
        if (format == texpack::kFormatBC5) {
            // x and y of the UNIT normal are what is kept (the level itself stays as averaged: the next
            // one is made from it): the shader's rebuilt z then gives the direction the stored texel had.
            unit = lvl;
            unit_normals(unit);
            encode_level(unit.data(), lw, lh, format, srgb, effort, dst, threads);
            if (m == 0) q = measure(unit.data(), lw, lh, format, dst);
            continue;
        }
        encode_level(lvl.data(), lw, lh, format, srgb, effort, dst, threads);
        if (m == 0) q = measure(lvl.data(), lw, lh, format, dst);
    }
    return out;
}

Cooked cook(const char* label, const unsigned char* rgba, int w, int h, bool srgb, int threads, int effort, bool rgba_levels) {
    Cooked c;
    const uint32_t first = first_choice(analyse(rgba, w, h), srgb, label_says_normal(label));
    if (first != texpack::kFormatBC7) {
        c.data = encode_mips(rgba, w, h, srgb, first, c.mips, c.q, threads, effort);
        if (passes(first, c.q, label, srgb)) { c.format = first; return c; }
        c.tried = first; c.tried_q = c.q;
    }
    c.data = encode_mips(rgba, w, h, srgb, texpack::kFormatBC7, c.mips, c.q, threads, effort);
    if (passes(texpack::kFormatBC7, c.q, label, srgb)) { c.format = texpack::kFormatBC7; return c; }
    c.format = texpack::kFormatRGBA8;
    c.data.clear();
    if (rgba_levels) { Quality none; c.data = encode_mips(rgba, w, h, srgb, texpack::kFormatRGBA8, c.mips, none, threads, effort); }
    return c;
}

float normal_z(float x, float y) {
    return std::sqrt(std::max(0.0f, 1.0f - x * x - y * y));
}

void nm_unpack(const float texel[3], float out[3]) {
    out[0] = texel[0] * 2.0f - 1.0f;
    out[1] = texel[1] * 2.0f - 1.0f;
    out[2] = texel[2] < 0.25f ? normal_z(out[0], out[1]) : texel[2] * 2.0f - 1.0f;
}

std::vector<uint8_t> decode_level(uint32_t format, const uint8_t* data, int w, int h) {
    init_once();
    std::vector<uint8_t> out(size_t(w) * h * 4);
    if (format == texpack::kFormatRGBA8) { std::memcpy(out.data(), data, out.size()); return out; }
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t bb = block_bytes(format);
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            uint8_t d[64];
            decode_block(format, data + (size_t(by) * bw + bx) * bb, d);
            for (int y = 0; y < 4 && by * 4 + y < h; ++y)
                for (int x = 0; x < 4 && bx * 4 + x < w; ++x)
                    std::memcpy(&out[(size_t(by * 4 + y) * w + bx * 4 + x) * 4], &d[(y * 4 + x) * 4], 4);
        }
    return out;
}

const char* format_name(uint32_t format) {
    switch (format) {
        case texpack::kFormatBC7: return "BC7";
        case texpack::kFormatRGBA8: return "RGBA8";
        case texpack::kFormatBC1: return "BC1";
        case texpack::kFormatBC4: return "BC4";
        case texpack::kFormatBC5: return "BC5";
        default: return "?";
    }
}

void split_normal_height(const unsigned char* rgba, int w, int h, std::vector<uint8_t>& nrm, std::vector<uint8_t>& hgt) {
    const size_t n = size_t(std::max(w, 0)) * size_t(std::max(h, 0));
    nrm.assign(rgba, rgba + n * 4);
    hgt.resize(n * 4);
    for (size_t i = 0; i < n; ++i) {
        const uint8_t a = rgba[i * 4 + 3];
        nrm[i * 4 + 3] = 255;
        hgt[i * 4 + 0] = hgt[i * 4 + 1] = hgt[i * 4 + 2] = a;
        hgt[i * 4 + 3] = 255;
    }
}

}  // namespace vibe::texfmt
