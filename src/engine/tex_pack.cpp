#include "engine/tex_pack.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace vibe::texpack {

size_t mip_bytes(uint32_t w, uint32_t h, uint32_t level, uint32_t format) {
    uint32_t mw = w >> level, mh = h >> level;
    if (mw < 1) mw = 1;
    if (mh < 1) mh = 1;
    if (format == kFormatRGBA8) return size_t(mw) * size_t(mh) * 4;
    if (format == kFormatBC1 || format == kFormatBC4) return size_t((mw + 3) / 4) * size_t((mh + 3) / 4) * 8;
    return size_t((mw + 3) / 4) * size_t((mh + 3) / 4) * 16;
}

size_t mip_offset(uint32_t w, uint32_t h, uint32_t level, uint32_t format) {
    size_t o = 0;
    for (uint32_t m = 0; m < level; ++m) o += mip_bytes(w, h, m, format);
    return o;
}

uint32_t full_mip_count(uint32_t w, uint32_t h) {
    uint32_t m = 1, d = w > h ? w : h;
    while (d > 1) { d >>= 1; ++m; }
    return m;
}

static bool header_ok(const Header& h) {
    return std::memcmp(h.magic, "VTX1", 4) == 0 && h.format >= kFormatBC7 && h.format <= kFormatBC5 && h.width >= 1 && h.height >= 1 &&
           h.width <= 16384 && h.height <= 16384 && h.mips >= 1 && h.mips <= full_mip_count(h.width, h.height);
}

bool write(const std::string& path, const Image& img) {
    if (img.mips < 1 || img.data.size() != mip_offset(img.width, img.height, img.mips, img.format)) return false;
    Header h{};
    std::memcpy(h.magic, "VTX1", 4);
    h.width = img.width; h.height = img.height; h.mips = img.mips; h.format = img.format; h.flags = img.flags;
    h.src_size = img.src_size; h.src_time = img.src_time; h.cook = img.cook;
    if (!header_ok(h)) return false;
    // (written whole under another name, then renamed: a tool stopped mid-write leaves no half file)
    const std::string tmp = path + ".tmp";
    FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) return false;
    bool ok = std::fwrite(&h, sizeof(h), 1, fp) == 1 && std::fwrite(img.data.data(), 1, img.data.size(), fp) == img.data.size();
    ok = (std::fclose(fp) == 0) && ok;
    std::error_code ec;
    if (ok) { std::filesystem::remove(path, ec); std::filesystem::rename(tmp, path, ec); ok = !ec; }
    else std::filesystem::remove(tmp, ec);
    return ok;
}

bool read_header(const std::string& path, Header& out) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    const bool ok = std::fread(&out, sizeof(out), 1, fp) == 1 && header_ok(out);
    std::fclose(fp);
    return ok;
}

bool read(const std::string& path, Image& out, uint32_t max_dim) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    Header h{};
    bool ok = std::fread(&h, sizeof(h), 1, fp) == 1 && header_ok(h);
    if (ok) {
        uint32_t skip = 0;
        if (max_dim > 0)
            while (skip + 1 < h.mips && std::max(h.width >> skip, h.height >> skip) > max_dim) ++skip;
        const size_t at = mip_offset(h.width, h.height, skip, h.format);
        const size_t total = mip_offset(h.width, h.height, h.mips, h.format);
        out.width = std::max(1u, h.width >> skip);
        out.height = std::max(1u, h.height >> skip);
        out.mips = h.mips - skip;
        out.format = h.format; out.flags = h.flags; out.src_size = h.src_size; out.src_time = h.src_time; out.cook = h.cook;
        out.data.resize(total - at);
        ok = mip_offset(out.width, out.height, out.mips, out.format) == out.data.size() &&
             _fseeki64(fp, static_cast<long long>(sizeof(h) + at), SEEK_SET) == 0 &&
             std::fread(out.data.data(), 1, out.data.size(), fp) == out.data.size();
    }
    std::fclose(fp);
    if (!ok) out = Image{};
    return ok;
}

std::string packed_path(const std::string& source) { return source + ".vtex"; }

bool source_key(const std::string& source, uint64_t& size, int64_t& time) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(source, ec);
    if (ec) return false;
    const auto tm = std::filesystem::last_write_time(source, ec);
    if (ec) return false;
    size = uint64_t(sz);
    time = int64_t(tm.time_since_epoch().count());
    return true;
}

std::string usable_packed(const std::string& source) {
    static const bool off = std::getenv("VIBE_NO_VTEX") != nullptr;
    if (off) return {};
    const std::string p = packed_path(source);
    Header h{};
    if (!read_header(p, h)) return {};
    uint64_t size = 0; int64_t time = 0;
    if (!source_key(source, size, time)) return p;                  // a release: only the packed file
    return (h.src_size == size && h.src_time == time && h.cook >= kCookVersion) ? p : std::string();      // (an older cook's file: made again)
}

void promote_next(const std::string& source) {
    const std::string p = packed_path(source), n = packed_path(source + ".next");
    std::error_code ec;
    if (!std::filesystem::exists(n, ec)) return;
    Header h{};
    uint64_t size = 0; int64_t time = 0;
    // (made from another version of the source, or not whole: away with it)
    if (!read_header(n, h) || !source_key(source, size, time) || h.src_size != size || h.src_time != time) { std::filesystem::remove(n, ec); return; }
    std::filesystem::remove(p, ec);
    std::filesystem::rename(n, p, ec);
}

std::string stale_packed(const std::string& source) {
    static const bool off = std::getenv("VIBE_NO_VTEX") != nullptr;
    if (off) return {};
    const std::string p = packed_path(source);
    Header h{};
    uint64_t size = 0; int64_t time = 0;
    if (!read_header(p, h) || !source_key(source, size, time)) return {};
    return (h.src_size == size && h.src_time == time && h.cook < kCookVersion) ? p : std::string();
}

bool source_or_packed_exists(const std::string& source) {
    std::error_code ec;
    return std::filesystem::exists(source, ec) || std::filesystem::exists(packed_path(source), ec);
}

}  // namespace vibe::texpack
