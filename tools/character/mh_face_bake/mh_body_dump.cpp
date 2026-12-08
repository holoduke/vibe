// mh_body_dump: a MetaHuman's WHOLE body out of its body.dna (OpenRigLogic, MIT), for the made garments
// (tools/character/garments/sew.py, make_mh_people.py "MADE GARMENTS"; docs/ARCHITECTURE.md "Made garments").
// The build's body FBX has the skin under the bought outfit cut away; a garment of our own covers other places, so the
// cloth simulation and the cook need the body as the DNA has it.
//
//   mh_body_dump <body.dna> <lod> <out.bin>
//
// out.bin (little endian): "MHBD", u32 version 1, u32 joints, u32 positions, u32 layouts, u32 faces;
//   joints x char[48] name; positions x f32[3] (the DNA's units and axes: cm);
//   layouts x { u32 position, f32 u, f32 v }; faces x { u32 n, u32 layout[n] };
//   positions x { u32 n, n x { u32 joint, f32 weight } }
#include <riglogic/RigLogic.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace rl4;

static void put_u32(std::FILE* f, std::uint32_t v) { std::fwrite(&v, 4, 1, f); }
static void put_f32(std::FILE* f, float v) { std::fwrite(&v, 4, 1, f); }

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: mh_body_dump <body.dna> <lod> <out.bin>\n"); return 1; }
    const std::uint16_t lod = std::uint16_t(std::atoi(argv[2]));
    auto stream = makeScoped<FileStream>(argv[1], FileStream::AccessMode::Read, FileStream::OpenMode::Binary);
    auto reader = makeScoped<BinaryStreamReader>(stream.get(), dna::DataLayer::All);
    reader->read();
    if (!Status::isOk()) { std::fprintf(stderr, "read error: %s\n", Status::get().message); return 1; }
    const auto meshes = reader->getMeshIndicesForLOD(lod);
    if (meshes.size() == 0) { std::fprintf(stderr, "no mesh at lod %d\n", int(lod)); return 1; }
    const std::uint16_t m = meshes[0];
    std::FILE* f = std::fopen(argv[3], "wb");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", argv[3]); return 1; }
    const std::uint32_t nj = reader->getJointCount(), nv = reader->getVertexPositionCount(m), nl = reader->getVertexLayoutCount(m),
                        nf = reader->getFaceCount(m);
    std::fwrite("MHBD", 1, 4, f);
    put_u32(f, 1); put_u32(f, nj); put_u32(f, nv); put_u32(f, nl); put_u32(f, nf);
    for (std::uint16_t j = 0; j < nj; ++j) {
        char b[48] = {};
        const auto s = reader->getJointName(j);
        std::strncpy(b, std::string(s.data(), s.size()).c_str(), sizeof(b) - 1);
        std::fwrite(b, 1, sizeof(b), f);
    }
    const auto xs = reader->getVertexPositionXs(m), ys = reader->getVertexPositionYs(m), zs = reader->getVertexPositionZs(m);
    for (std::uint32_t v = 0; v < nv; ++v) { put_f32(f, xs[v]); put_f32(f, ys[v]); put_f32(f, zs[v]); }
    const auto lp = reader->getVertexLayoutPositionIndices(m);
    const auto lt = reader->getVertexLayoutTextureCoordinateIndices(m);
    const auto us = reader->getVertexTextureCoordinateUs(m), vs = reader->getVertexTextureCoordinateVs(m);
    for (std::uint32_t l = 0; l < nl; ++l) { put_u32(f, lp[l]); put_f32(f, us[lt[l]]); put_f32(f, vs[lt[l]]); }
    for (std::uint32_t i = 0; i < nf; ++i) {
        const auto fl = reader->getFaceVertexLayoutIndices(m, i);
        put_u32(f, std::uint32_t(fl.size()));
        for (auto x : fl) put_u32(f, x);
    }
    for (std::uint32_t v = 0; v < nv; ++v) {
        const auto w = reader->getSkinWeightsValues(m, v);
        const auto ji = reader->getSkinWeightsJointIndices(m, v);
        put_u32(f, std::uint32_t(w.size()));
        for (std::size_t k = 0; k < w.size(); ++k) { put_u32(f, ji[k]); put_f32(f, w[k]); }
    }
    std::fclose(f);
    std::printf("mh_body_dump: lod %d mesh %d: %u positions, %u layouts, %u faces, %u joints\n", int(lod), int(m), nv, nl, nf, nj);
    return 0;
}
