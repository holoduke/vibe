// mh_face_bake: a MetaHuman head (head.dna) posed through RigLogic (OpenRigLogic, MIT), for the face shapes of the game's
// MetaHuman heads (tools/character/mh_face_shapes.py runs it; docs/ARCHITECTURE.md "MetaHuman faces").
//
//   mh_face_bake <head.dna> <lod> <poses.txt> <out.bin> [--order nd|dn]
//
// poses.txt: one pose a line - "<name> <raw control>:<value> ..." (control names as the DNA's, case ignored; a pose with no
// controls is the neutral one). For every pose the rig's raw controls are set, RigLogic works out the joints (its PSDs,
// RBFs and twists with them) at that level of detail, and every mesh of the level is skinned with the DNA's own weights.
//
// out.bin (little endian): "MHFB", u32 version 1, u32 lod, u32 meshes, u32 poses, u32 joints;
//   poses x char[48] name; joints x { char[48] name, f32 neutral world position[3] };
//   per mesh: char[48] name, u32 vertices, u32 triangles, f32 neutral[v*3] (the DNA's), u32 tris[t*3] (position indices),
//             u32 layouts, layouts x { u32 position index, f32 u, f32 v },
//             then per pose f32 posed[v*3]
// All in the DNA's own units and axes (cm, y up).
#include <riglogic/RigLogic.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace rl4;

namespace {

std::string sv(StringView s) { return std::string(s.data(), s.size()); }
// (names compared lower case, "." as "_": the DNA says CTRL_expressions.jawOpen, a UE curve ctrl_expressions_jawopen)
std::string lower(std::string s) { for (char& c : s) c = c == '.' ? '_' : char(std::tolower(static_cast<unsigned char>(c))); return s; }

struct Q { double x = 0, y = 0, z = 0, w = 1; };
Q mul(const Q& a, const Q& b) {
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
// 3x4 affine, column vectors: p' = M p (m[r][c], c = 3 the translation)
struct M { double m[3][4] = {}; };
M compose(const double t[3], const Q& q0, const double s[3]) {
    Q q = q0;
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    q.x /= n; q.y /= n; q.z /= n; q.w /= n;
    const double xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z, wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    const double r[3][3] = { { 1 - 2 * (yy + zz), 2 * (xy - wz), 2 * (xz + wy) },
                             { 2 * (xy + wz), 1 - 2 * (xx + zz), 2 * (yz - wx) },
                             { 2 * (xz - wy), 2 * (yz + wx), 1 - 2 * (xx + yy) } };
    M o;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) o.m[i][j] = r[i][j] * s[j];
        o.m[i][3] = t[i];
    }
    return o;
}
M mul(const M& a, const M& b) {
    M o;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            double v = 0;
            for (int k = 0; k < 3; ++k) v += a.m[i][k] * b.m[k][j];
            o.m[i][j] = v + (j == 3 ? a.m[i][3] : 0.0);
        }
    }
    return o;
}
M inverse(const M& a) {
    const double (*m)[4] = a.m;
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    M o;
    const double id = 1.0 / det;
    o.m[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * id;
    o.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id;
    o.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
    o.m[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * id;
    o.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id;
    o.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
    o.m[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * id;
    o.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id;
    o.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
    for (int i = 0; i < 3; ++i) o.m[i][3] = -(o.m[i][0] * m[0][3] + o.m[i][1] * m[1][3] + o.m[i][2] * m[2][3]);
    return o;
}

void put_name(std::FILE* f, const std::string& s) {
    char b[48] = {};
    std::strncpy(b, s.c_str(), sizeof(b) - 1);
    std::fwrite(b, 1, sizeof(b), f);
}
void put_u32(std::FILE* f, std::uint32_t v) { std::fwrite(&v, 4, 1, f); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: mh_face_bake <head.dna> <lod> <poses.txt> <out.bin> [--order nd|dn]\n"); return 1; }
    const std::uint16_t lod = std::uint16_t(std::atoi(argv[2]));
    bool neutral_first = true;      // local rotation = neutral x delta (the delta turns about the joint's own axes)
    for (int i = 5; i + 1 < argc; ++i) if (!std::strcmp(argv[i], "--order")) neutral_first = std::strcmp(argv[i + 1], "dn") != 0;

    auto stream = makeScoped<FileStream>(argv[1], FileStream::AccessMode::Read, FileStream::OpenMode::Binary);
    auto reader = makeScoped<BinaryStreamReader>(stream.get(), dna::DataLayer::All);
    reader->read();
    if (!Status::isOk()) { std::fprintf(stderr, "read error: %s\n", Status::get().message); return 1; }
    Configuration cfg;
    cfg.calculationType = CalculationType::Scalar;
    cfg.floatingPointType = FloatingPointType::Float;
    cfg.rotationType = RotationType::Quaternions;
    auto rig = makeScoped<RigLogic>(reader.get(), cfg);
    auto inst = makeScoped<RigInstance>(rig.get());
    inst->setLOD(lod);

    // ---- the poses
    std::map<std::string, std::uint16_t> raw;
    for (std::uint16_t i = 0; i < reader->getRawControlCount(); ++i) raw[lower(sv(reader->getRawControlName(i)))] = i;
    struct Pose { std::string name; std::vector<std::pair<std::uint16_t, float>> set; };
    std::vector<Pose> poses;
    {
        std::ifstream pf(argv[3]);
        std::string line;
        while (std::getline(pf, line)) {
            std::istringstream ls(line);
            Pose p;
            if (!(ls >> p.name) || p.name[0] == '#') continue;
            std::string tok;
            while (ls >> tok) {
                const size_t c = tok.rfind(':');
                const std::string n = lower(tok.substr(0, c));
                const auto it = raw.find(n);
                if (it == raw.end()) { std::fprintf(stderr, "pose %s: no raw control '%s'\n", p.name.c_str(), n.c_str()); continue; }
                p.set.push_back({ it->second, float(std::atof(tok.c_str() + c + 1)) });
            }
            poses.push_back(std::move(p));
        }
    }

    const std::uint16_t nj = reader->getJointCount();
    const std::uint32_t attrs = 10;    // t3, q4, s3 (Quaternions)
    const auto neutral = rig->getNeutralJointValues();
    if (neutral.size() != std::size_t(nj) * attrs) { std::fprintf(stderr, "unexpected joint value layout %zu\n", neutral.size()); return 1; }
    auto world = [&](const float* delta) {
        std::vector<M> W(nj);
        std::vector<char> done(nj, 0);
        // (parents come before children in a DNA, but do not count on it)
        std::vector<std::uint16_t> order;
        for (std::uint16_t j = 0; j < nj; ++j) order.push_back(j);
        std::function<void(std::uint16_t)> solve = [&](std::uint16_t j) {
            if (done[j]) return;
            const float* n = neutral.data() + std::size_t(j) * attrs;
            const float* d = delta ? delta + std::size_t(j) * attrs : nullptr;
            double t[3] = { n[0], n[1], n[2] }, s[3] = { n[7], n[8], n[9] };
            Q qn{ n[3], n[4], n[5], n[6] }, q = qn;
            if (d) {
                for (int k = 0; k < 3; ++k) { t[k] += d[k]; s[k] += d[7 + k]; }
                const Q qd{ d[3], d[4], d[5], d[6] };
                q = neutral_first ? mul(qn, qd) : mul(qd, qn);
            }
            const M L = compose(t, q, s);
            const std::uint16_t p = reader->getJointParentIndex(j);
            if (p == j) W[j] = L;
            else { solve(p); W[j] = mul(W[p], L); }
            done[j] = 1;
        };
        for (std::uint16_t j : order) solve(j);
        return W;
    };
    const std::vector<M> W0 = world(nullptr);
    std::vector<M> B(nj);
    for (std::uint16_t j = 0; j < nj; ++j) B[j] = inverse(W0[j]);

    // ---- the outputs at rest must be "no change" (deltas)
    {
        rig->calculate(inst.get());
        const auto out = inst->getJointOutputs();
        double worst = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const std::size_t a = i % attrs;
            const double rest = (a == 6) ? 1.0 : 0.0;      // (the quaternion's w)
            worst = std::max(worst, std::fabs(double(out[i]) - rest));
        }
        std::fprintf(stderr, "joint outputs at rest: largest change %.6f (expected 0: deltas)\n", worst);
    }

    const auto meshes = reader->getMeshIndicesForLOD(lod);
    std::FILE* f = std::fopen(argv[4], "wb");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", argv[4]); return 1; }
    std::fwrite("MHFB", 1, 4, f);
    put_u32(f, 1); put_u32(f, lod); put_u32(f, std::uint32_t(meshes.size())); put_u32(f, std::uint32_t(poses.size())); put_u32(f, nj);
    for (const Pose& p : poses) put_name(f, p.name);
    for (std::uint16_t j = 0; j < nj; ++j) {
        put_name(f, sv(reader->getJointName(j)));
        const float p[3] = { float(W0[j].m[0][3]), float(W0[j].m[1][3]), float(W0[j].m[2][3]) };
        std::fwrite(p, 4, 3, f);
    }
    // per pose the joints' skinning matrices
    std::vector<std::vector<M>> skin(poses.size());
    for (std::size_t pi = 0; pi < poses.size(); ++pi) {
        auto rc = inst->getRawControlValues();
        std::fill(rc.begin(), rc.end(), 0.0f);
        for (const auto& [c, v] : poses[pi].set) inst->setRawControl(c, v);
        rig->calculate(inst.get());
        const auto out = inst->getJointOutputs();
        const std::vector<M> Wp = world(out.data());
        skin[pi].resize(nj);
        for (std::uint16_t j = 0; j < nj; ++j) skin[pi][j] = mul(Wp[j], B[j]);
    }
    for (std::uint16_t m : meshes) {
        const std::uint32_t nv = reader->getVertexPositionCount(m);
        const auto xs = reader->getVertexPositionXs(m), ys = reader->getVertexPositionYs(m), zs = reader->getVertexPositionZs(m);
        const auto lp = reader->getVertexLayoutPositionIndices(m);
        std::vector<std::uint32_t> tris;
        for (std::uint32_t fi = 0; fi < reader->getFaceCount(m); ++fi) {
            const auto fl = reader->getFaceVertexLayoutIndices(m, fi);
            for (std::size_t k = 1; k + 1 < fl.size(); ++k) { tris.push_back(lp[fl[0]]); tris.push_back(lp[fl[k]]); tris.push_back(lp[fl[k + 1]]); }
        }
        put_name(f, sv(reader->getMeshName(m)));
        put_u32(f, nv); put_u32(f, std::uint32_t(tris.size() / 3));
        std::vector<float> buf(std::size_t(nv) * 3);
        for (std::uint32_t v = 0; v < nv; ++v) { buf[v * 3] = xs[v]; buf[v * 3 + 1] = ys[v]; buf[v * 3 + 2] = zs[v]; }
        std::fwrite(buf.data(), 4, buf.size(), f);
        std::fwrite(tris.data(), 4, tris.size(), f);
        {   // the layout vertices: their position and uv (the cooked mesh is matched by both)
            const auto lt = reader->getVertexLayoutTextureCoordinateIndices(m);
            const auto us = reader->getVertexTextureCoordinateUs(m), vs = reader->getVertexTextureCoordinateVs(m);
            put_u32(f, std::uint32_t(lp.size()));
            for (std::size_t k = 0; k < lp.size(); ++k) {
                put_u32(f, lp[k]);
                const float uv[2] = { us[lt[k]], vs[lt[k]] };
                std::fwrite(uv, 4, 2, f);
            }
        }
        double worst_rest = 0;
        for (std::size_t pi = 0; pi < poses.size(); ++pi) {
            for (std::uint32_t v = 0; v < nv; ++v) {
                const auto w = reader->getSkinWeightsValues(m, v);
                const auto ji = reader->getSkinWeightsJointIndices(m, v);
                double p[3] = { 0, 0, 0 }, tot = 0;
                const double x[3] = { xs[v], ys[v], zs[v] };
                for (std::size_t k = 0; k < w.size(); ++k) {
                    const M& S = skin[pi][ji[k]];
                    for (int r = 0; r < 3; ++r) p[r] += w[k] * (S.m[r][0] * x[0] + S.m[r][1] * x[1] + S.m[r][2] * x[2] + S.m[r][3]);
                    tot += w[k];
                }
                if (tot <= 1e-9) { p[0] = x[0]; p[1] = x[1]; p[2] = x[2]; tot = 1.0; }
                for (int r = 0; r < 3; ++r) buf[v * 3 + r] = float(p[r] / tot);
                if (poses[pi].set.empty())
                    for (int r = 0; r < 3; ++r) worst_rest = std::max(worst_rest, std::fabs(double(buf[v * 3 + r]) - x[r]));
            }
            std::fwrite(buf.data(), 4, buf.size(), f);
        }
        std::fprintf(stderr, "mesh %-24s %6u vertices %6zu triangles  (neutral pose off the DNA by %.5f cm at most)\n",
                     sv(reader->getMeshName(m)).c_str(), nv, tris.size() / 3, worst_rest);
    }
    std::fclose(f);
    std::fprintf(stderr, "%zu poses at LOD %u -> %s\n", poses.size(), unsigned(lod), argv[4]);
    return 0;
}
