// vibe_meshpack: a model's .mesh text -> its packed .pmesh (src/game/mesh_pack.h), then read back
// and compared with the text number for number. Used by tools/release/stage.sh.
//
//   vibe_meshpack <in.mesh> [<out.pmesh>]
//   vibe_meshpack <in.qchar | in.rockf> [<out.vpk>]   (a character / rock kit: engine/seg_pack.h,
//                                                      unpacked again and compared byte for byte)
//
// Exit 0 and one line (sizes, the largest difference from the text) when the copy is good; 1 when
// it could not be written or does not read back as the source.
#include "engine/seg_pack.h"
#include "game/mesh_pack.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace vibe::game;

static int pack_binary(const std::string& in, std::string out) {
    if (out.empty()) out = vibe::segpack::packed_path(in);
    std::vector<uint8_t> raw, packed, back;
    std::vector<vibe::segpack::Segment> segs;
    if (!vibe::segpack::read_whole(in, raw)) { std::fprintf(stderr, "vibe_meshpack: cannot read %s\n", in.c_str()); return 1; }
    const bool is_char = in.size() > 6 && in.compare(in.size() - 6, 6, ".qchar") == 0;
    const bool split = is_char ? vibe::segpack::split_qchar(raw, segs) : vibe::segpack::split_rockf(raw, segs);
    if (!split) { std::fprintf(stderr, "vibe_meshpack: %s is not understood\n", in.c_str()); return 1; }
    if (!vibe::segpack::pack(raw, segs, packed) || !vibe::segpack::unpack(packed.data(), packed.size(), back) || back != raw) {
        std::fprintf(stderr, "vibe_meshpack: %s does not pack and unpack to the same bytes\n", in.c_str());
        return 1;
    }
    FILE* fp = std::fopen(out.c_str(), "wb");
    const bool ok = fp && std::fwrite(packed.data(), 1, packed.size(), fp) == packed.size();
    if (fp) std::fclose(fp);
    if (!ok) { std::fprintf(stderr, "vibe_meshpack: cannot write %s\n", out.c_str()); return 1; }
    std::printf("%s: %zu segments, %.1f MB -> %.1f MB, the same bytes\n", out.c_str(), segs.size(),
                double(raw.size()) / 1e6, double(packed.size()) / 1e6);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) { std::fprintf(stderr, "usage: vibe_meshpack <in.mesh|in.qchar|in.rockf> [<out>]\n"); return 2; }
    {
        const std::string a = argv[1];
        const auto ends = [&](const char* e) { const size_t n = std::strlen(e); return a.size() > n && a.compare(a.size() - n, n, e) == 0; };
        if (ends(".qchar") || ends(".rockf")) return pack_binary(a, argc > 2 ? argv[2] : "");
    }
    const std::string in = argv[1], out = argc > 2 ? argv[2] : meshpack::packed_path(argv[1]);
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<meshpack::SoupGroup> text, back;
    int dec[8];
    int parts = 0;      // (a model in parts: the first part's count goes into its packed copy)
    if (!meshpack::read_text(in.c_str(), text, &parts) || !meshpack::text_decimals(in.c_str(), dec)) {
        std::fprintf(stderr, "vibe_meshpack: cannot read %s\n", in.c_str());
        return 1;
    }
    if (std::string why; !meshcook::parts_whole(in.c_str(), &why)) { std::fprintf(stderr, "vibe_meshpack: %s\n", why.c_str()); return 1; }
    if (!meshpack::write_packed(out.c_str(), text, dec, parts)) { std::fprintf(stderr, "vibe_meshpack: cannot write %s\n", out.c_str()); return 1; }
    const auto t1 = std::chrono::steady_clock::now();
    if (!meshpack::read_packed(out.c_str(), back) || back.size() != text.size()) { std::fprintf(stderr, "vibe_meshpack: %s does not read back\n", out.c_str()); return 1; }
    const auto t2 = std::chrono::steady_clock::now();
    double worst = 0.0; size_t corners = 0;
    for (size_t g = 0; g < text.size(); ++g) {
        if (back[g].name != text[g].name || back[g].v.size() != text[g].v.size()) { std::fprintf(stderr, "vibe_meshpack: group %zu differs\n", g); return 1; }
        for (size_t i = 0; i < text[g].v.size(); ++i) worst = std::max(worst, std::fabs(double(back[g].v[i]) - double(text[g].v[i])));
        corners += text[g].v.size() / 8;
    }
    // (half the last decimal: the text's own rounding; more is an error)
    double tol = 1.0;
    for (int c = 0; c < 8; ++c) tol = std::min(tol, 0.5 * std::pow(10.0, -dec[c]));
    std::error_code ec;
    const double a = double(std::filesystem::file_size(in, ec)) / 1e6, b = double(std::filesystem::file_size(out, ec)) / 1e6;
    std::printf("%s: %zu groups, %zu corners, %.1f MB -> %.1f MB, decimals %d %d %d / %d %d %d / %d %d, largest difference %.2g, pack %.1f s, read %.0f ms\n",
                out.c_str(), text.size(), corners, a, b, dec[0], dec[1], dec[2], dec[3], dec[4], dec[5], dec[6], dec[7], worst,
                std::chrono::duration<double>(t1 - t0).count(), std::chrono::duration<double, std::milli>(t2 - t1).count());
    if (worst > tol) { std::fprintf(stderr, "vibe_meshpack: %s differs from the text by %.3g\n", out.c_str(), worst); return 1; }
    return 0;
}
