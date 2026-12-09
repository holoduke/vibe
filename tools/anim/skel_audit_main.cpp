// vibe_skelaudit: ARE THE BONES WHERE THE BODY IS? (2026-12-08, the skeleton audit)
//
//   vibe_skelaudit <soldier.qanim> <out dir>       (run from the repo root)
//
// Every body the game draws on the canonical skeleton - the soldier, the MakeHuman builds (state/people.h 1..6) and
// every MetaHuman of assets/people_mh/cast.txt - read from its files (mesh, weights, its own joints), and:
//   pictures  <out>/skel_<who>.png: the mesh (shaded, half see-through) with the skeleton over it, at rest front and
//             side and in three clips (walk, sit, arms up), posed as player_body.cpp body_push_pose poses a build
//             (the pose on the build's joints, build_fit's feet, the joint ranges, a MetaHuman's extra joints);
//             green crosses: where the mesh's cross-section says the joint should be. <out>/skel_overview.png: all
//             bodies at rest, front, at their drawn size, women then men, by height.
//   numbers   <out>/skel_audit_tables.md: each joint against the centre of the mesh's cross-section round it, left/right
//             symmetry, joints outside the skin, the clips' elbow / knee hinge against each body's bones and mesh,
//             limb lengths against the mesh; flags over the tolerances (2 cm off centre, 1 cm off the middle or
//             between the sides, 5 degrees of axis).
// Sizes are as DRAWN: a MetaHuman's file is at the soldier's scale and drawn at engine/mh_people.h drawn_scale (player_body.cpp
// people_look); the MakeHuman builds and the soldier at 1.
#include "anim/character_animator.h"
#include "anim/joint_limits.h"
#include "engine/mh_people.h"
#include "engine/build_fit.h"
#include "game/player.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include <stb_image_write.h>

using namespace vibe;

namespace {

// ---------------------------------------------------------------- files
struct Mesh {
    std::vector<std::string> names;
    std::vector<int> parents;
    std::vector<glm::vec3> head;                       // bone heads (the joints)
    std::vector<glm::vec3> pos;
    std::vector<std::array<uint8_t, 4>> bi, bw;
    std::vector<uint32_t> idx;
    std::vector<uint8_t> dom;                          // the strongest bone, as a canonical joint
};

bool read_mesh(const std::string& path, float scale, Mesh& m) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) b.insert(b.end(), buf, buf + n);
    std::fclose(f);
    if (b.size() < 16 || std::memcmp(b.data(), "QCH1", 4) != 0) return false;
    uint32_t nb = 0, nv = 0, ni = 0;
    std::memcpy(&nb, b.data() + 4, 4); std::memcpy(&nv, b.data() + 8, 4); std::memcpy(&ni, b.data() + 12, 4);
    if (b.size() < 16 + size_t(nb) * 60 + size_t(nv) * 40 + size_t(ni) * 4) return false;
    for (uint32_t i = 0; i < nb; ++i) {
        const uint8_t* p = b.data() + 16 + size_t(i) * 60;
        char name[33]{};
        std::memcpy(name, p, 32);
        std::string s = name;
        if (const size_t c = s.find(':'); c != std::string::npos) s = s.substr(c + 1);
        int32_t par; float h[3];
        std::memcpy(&par, p + 32, 4); std::memcpy(h, p + 36, 12);
        m.names.push_back(s); m.parents.push_back(par); m.head.push_back(glm::vec3(h[0], h[1], h[2]) * scale);
    }
    size_t at = 16 + size_t(nb) * 60;
    for (uint32_t i = 0; i < nv; ++i, at += 40) {
        float p[3]; std::memcpy(p, b.data() + at, 12);
        m.pos.push_back(glm::vec3(p[0], p[1], p[2]) * scale);
        std::array<uint8_t, 4> bi, bw;
        std::memcpy(bi.data(), b.data() + at + 32, 4); std::memcpy(bw.data(), b.data() + at + 36, 4);
        m.bi.push_back(bi); m.bw.push_back(bw);
    }
    m.idx.resize(ni);
    std::memcpy(m.idx.data(), b.data() + at, size_t(ni) * 4);
    return true;
}

std::string read_text(const std::string& path) {
    std::string t;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) t.append(buf, n);
        std::fclose(f);
    }
    return t;
}

// ---------------------------------------------------------------- people
struct Person {
    std::string who, group;        // group: "soldier", "MakeHuman", "MetaHuman"
    bool female = false, mh = false, ok = false;
    float eye_m = 1.73f, s = 1.0f; // s: file -> drawn
    Mesh body, head;
    std::vector<glm::vec3> g;      // canonical joints at rest (file units)
    mhp::Rig rig;
    float stature = 0.0f;          // drawn metres (top of the head mesh)
};

struct Skel {
    const anim::IAnimationRuntime* rt = nullptr;
    int J = 0;
    std::vector<int> parents;
    std::vector<std::string> names;
    std::vector<glm::vec3> rest;
    int bone(const char* n) const { for (int j = 0; j < J; ++j) if (names[size_t(j)] == n) return j; return -1; }
    bool under(int j, int a) const { for (int x = j; x >= 0; x = parents[size_t(x)]) if (x == a) return true; return false; }
};

// a file's bone index as the canonical joint it counts as (MetaHuman extras: the joint they ride on)
int canon(const Person& p, int v, int J) {
    if (v < J) return v;
    if (p.mh) for (const mhp::Extra& e : p.rig.extras) if (e.row == v) return e.kind == mhp::Kind::Slerp && e.t > 0.5f ? e.b : e.a;
    return -1;
}

void set_dom(const Person& p, Mesh& m, int J) {
    m.dom.resize(m.pos.size());
    for (size_t v = 0; v < m.pos.size(); ++v) {
        int best = 0;
        for (int k = 1; k < 4; ++k) if (m.bw[v][k] > m.bw[v][best]) best = k;
        const int c = canon(p, m.bi[v][best], J);
        m.dom[v] = uint8_t(c < 0 ? 255 : c);
    }
}

bool load_person(const Skel& sk, Person& p, const std::string& body, const std::string& head, float scale) {
    if (!read_mesh(body, scale, p.body) || !read_mesh(head, scale, p.head)) { std::fprintf(stderr, "%s: %s / %s not read\n", p.who.c_str(), body.c_str(), head.c_str()); return false; }
    if (int(p.body.head.size()) < sk.J) { std::fprintf(stderr, "%s: %zu bones\n", p.who.c_str(), p.body.head.size()); return false; }
    p.g.assign(p.body.head.begin(), p.body.head.begin() + sk.J);
    if (p.mh) for (mhp::Extra& e : p.rig.extras) if (size_t(e.row) < p.body.head.size()) e.rest = p.body.head[size_t(e.row)];
    set_dom(p, p.body, sk.J);
    set_dom(p, p.head, sk.J);
    float top = -1e9f;
    for (const glm::vec3& v : p.head.pos) top = std::max(top, v.y);
    for (const glm::vec3& v : p.body.pos) top = std::max(top, v.y);
    p.stature = top * p.s;
    p.ok = true;
    return true;
}

// ---------------------------------------------------------------- posing (player_body.cpp body_push_pose)
struct Pose { std::vector<glm::mat3> R; std::vector<glm::vec3> P; std::vector<glm::vec4> rows; };

// THE SEAT RULE (engine/build_fit.h seat_shift, player_body.cpp body_push_pose): seated, the whole body is moved so that
// its drawn hips are where the pose's are. g_seat_fix off: the pose as it was before the rule (to compare).
bool g_seat_fix = false;

void pose_person(const Skel& sk, const Person& p, std::span<const glm::mat3> Rc, std::span<const glm::vec3> Pc, Pose& out, float hand_w = 0.0f) {
    const int J = sk.J;
    out.R.assign(Rc.begin(), Rc.end());
    out.P.resize(size_t(J));
    for (int j = 0; j < J; ++j) {
        const int q = sk.parents[size_t(j)];
        if (q < 0) { out.P[size_t(j)] = Pc[size_t(j)] + Rc[size_t(j)] * (p.g[size_t(j)] - sk.rest[size_t(j)]); continue; }
        const glm::vec3 beyond = Pc[size_t(j)] - Pc[size_t(q)] - Rc[size_t(q)] * (sk.rest[size_t(j)] - sk.rest[size_t(q)]);
        out.P[size_t(j)] = out.P[size_t(q)] + Rc[size_t(q)] * (p.g[size_t(j)] - p.g[size_t(q)]) + beyond;
    }
    if (g_seat_fix && p.group != "soldier") {
        const size_t h = size_t(sk.bone("Hips"));
        const glm::vec3 d = build_fit::seat_shift(Pc[h], out.P[h], p.s, 1.0f);
        for (glm::vec3& x : out.P) x += d;
    }
    if (p.group != "soldier") {
        build_fit::Limbs L;
        static std::vector<int> below[4];
        L.legs[0] = { sk.bone("LeftUpLeg"), sk.bone("LeftLeg"), sk.bone("LeftFoot") };
        L.legs[1] = { sk.bone("RightUpLeg"), sk.bone("RightLeg"), sk.bone("RightFoot") };
        L.arms[0] = { sk.bone("LeftArm"), sk.bone("LeftForeArm"), sk.bone("LeftHand") };
        L.arms[1] = { sk.bone("RightArm"), sk.bone("RightForeArm"), sk.bone("RightHand") };
        for (int k = 0; k < 4; ++k) {
            below[k].clear();
            const int e = k < 2 ? L.legs[k].end : L.arms[k - 2].end;
            for (int j = 0; j < J; ++j) if (j != e && sk.under(j, e)) below[k].push_back(j);
            L.below[k] = below[k];
        }
        const float hw[2] = { hand_w, hand_w };
        build_fit::fit_pose(out.R, out.P, Pc, sk.rest, p.g, L, hw, g_seat_fix ? p.s : 1.0f, g_seat_fix ? 1.0f : 0.0f);
    }
    {      // the human joint ranges (the last step on the drawn pose)
        static const anim::limits::Table T = anim::limits::runtime_table();
        static anim::limits::Scratch scratch;
        const anim::limits::Joints jt = anim::limits::joints_of(sk.rt->rig());
        std::vector<glm::quat> q(static_cast<size_t>(J));
        for (int j = 0; j < J; ++j) q[size_t(j)] = glm::normalize(glm::quat_cast(out.R[size_t(j)]));
        if (anim::limits::clamp_pose(q, out.P, sk.parents, jt, T, scratch))
            for (int j = 0; j < J; ++j) out.R[size_t(j)] = glm::mat3_cast(q[size_t(j)]);
    }
    out.rows.assign(256 * 3, glm::vec4(0.0f));
    for (int r = 0; r < 256; ++r) { out.rows[size_t(r) * 3] = glm::vec4(1, 0, 0, 0); out.rows[size_t(r) * 3 + 1] = glm::vec4(0, 1, 0, 0); out.rows[size_t(r) * 3 + 2] = glm::vec4(0, 0, 1, 0); }
    for (int j = 0; j < J; ++j) {
        const glm::mat3& R = out.R[size_t(j)];
        const glm::vec3 T = out.P[size_t(j)] - R * p.g[size_t(j)];
        out.rows[size_t(j) * 3 + 0] = glm::vec4(R[0][0], R[1][0], R[2][0], T.x);
        out.rows[size_t(j) * 3 + 1] = glm::vec4(R[0][1], R[1][1], R[2][1], T.y);
        out.rows[size_t(j) * 3 + 2] = glm::vec4(R[0][2], R[1][2], R[2][2], T.z);
    }
    if (p.mh) mhp::extra_rows(p.rig, out.R, out.P, p.g, sk.parents, out.rows);
}

glm::vec3 skin(const Mesh& m, size_t v, const std::vector<glm::vec4>& rows) {
    glm::vec3 o(0.0f);
    const glm::vec4 x(m.pos[v], 1.0f);
    float ws = 0.0f;
    for (int k = 0; k < 4; ++k) {
        const float w = float(m.bw[v][k]) / 255.0f;
        if (w <= 0.0f) continue;
        const glm::vec4* r = &rows[size_t(m.bi[v][k]) * 3];
        o += w * glm::vec3(glm::dot(r[0], x), glm::dot(r[1], x), glm::dot(r[2], x));
        ws += w;
    }
    return ws > 0.0f ? o / ws : m.pos[v];
}

// ---------------------------------------------------------------- pictures
struct Img {
    int W = 0, H = 0;
    std::vector<uint8_t> px;
    std::vector<float> zb;
    Img(int w, int h) : W(w), H(h), px(size_t(w) * size_t(h) * 3, 236), zb(size_t(w) * size_t(h), 1e9f) {}
    void put(int x, int y, const uint8_t* c, float a = 1.0f) {
        if (x < 0 || y < 0 || x >= W || y >= H) return;
        uint8_t* p = &px[(size_t(y) * size_t(W) + size_t(x)) * 3];
        for (int i = 0; i < 3; ++i) p[i] = uint8_t(float(p[i]) * (1.0f - a) + float(c[i]) * a);
    }
    void line(float x0, float y0, float x1, float y1, const uint8_t* c, int th) {
        const int n = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
        for (int i = 0; i <= n; ++i) {
            const float t = float(i) / float(n);
            const int x = int(x0 + (x1 - x0) * t), y = int(y0 + (y1 - y0) * t);
            for (int a = -th; a <= th; ++a) for (int b = -th; b <= th; ++b) put(x + a, y + b, c);
        }
    }
    void dot(float x, float y, int r, const uint8_t* c) {
        for (int a = -r; a <= r; ++a) for (int b = -r; b <= r; ++b) if (a * a + b * b <= r * r) put(int(x) + a, int(y) + b, c);
    }
};

const std::map<char, const char*>& font() {
    static const std::map<char, const char*> f = {
        { '0', "111101101101111" }, { '1', "010110010010111" }, { '2', "111001111100111" }, { '3', "111001111001111" }, { '4', "101101111001001" },
        { '5', "111100111001111" }, { '6', "111100111101111" }, { '7', "111001001001001" }, { '8', "111101111101111" }, { '9', "111101111001111" },
        { 'A', "010101111101101" }, { 'B', "110101110101110" }, { 'C', "011100100100011" }, { 'D', "110101101101110" }, { 'E', "111100110100111" },
        { 'F', "111100110100100" }, { 'G', "011100101101011" }, { 'H', "101101111101101" }, { 'I', "111010010010111" }, { 'J', "001001001101010" },
        { 'K', "101101110101101" }, { 'L', "100100100100111" }, { 'M', "101111111101101" }, { 'N', "110101101101101" }, { 'O', "010101101101010" },
        { 'P', "110101110100100" }, { 'Q', "010101101110011" }, { 'R', "110101110101101" }, { 'S', "011100010001110" }, { 'T', "111010010010010" },
        { 'U', "101101101101111" }, { 'V', "101101101101010" }, { 'W', "101101111111101" }, { 'X', "101101010101101" }, { 'Y', "101101010010010" },
        { 'Z', "111001010100111" }, { '.', "000000000000010" }, { '-', "000000111000000" }, { ':', "000010000010000" }, { '/', "001001010100100" },
        { '%', "101001010100101" }, { '+', "000010111010000" }, { '(', "001010010010001" }, { ')', "100010010010100" }, { '=', "000111000111000" },
        { ',', "000000000010100" },
    };
    return f;
}
void text(Img& im, int x, int y, const std::string& s, int sc, const uint8_t* c) {
    for (char ch : s) {
        const char u = char(std::toupper(static_cast<unsigned char>(ch)));
        auto it = font().find(u);
        if (it != font().end())
            for (int r = 0; r < 5; ++r) for (int q = 0; q < 3; ++q)
                if (it->second[r * 3 + q] == '1') for (int a = 0; a < sc; ++a) for (int b = 0; b < sc; ++b) im.put(x + q * sc + a, y + r * sc + b, c);
        x += 4 * sc;
    }
}

struct Panel { int x0, y0, w, h; float ppm; int view; };     // view 0: front (from in front), 1: side (from his left)

glm::vec3 proj(const Panel& pn, glm::vec3 v) {      // x, y on the image, depth (smaller = nearer)
    const float cx = float(pn.x0) + float(pn.w) * 0.5f, fy = float(pn.y0 + pn.h - 16);
    if (pn.view == 0) return glm::vec3(cx - v.x * pn.ppm, fy - v.y * pn.ppm, v.z);
    return glm::vec3(cx + v.z * pn.ppm, fy - v.y * pn.ppm, v.x);
}

void raster(Img& im, const Panel& pn, const std::vector<glm::vec3>& P, const Mesh& m, glm::vec3 tone) {
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        const glm::vec3 w0 = P[m.idx[t]], w1 = P[m.idx[t + 1]], w2 = P[m.idx[t + 2]];
        const glm::vec3 n = glm::cross(w1 - w0, w2 - w0);
        const float nl = glm::length(n);
        if (nl < 1e-12f) continue;
        const glm::vec3 cam = pn.view == 0 ? glm::vec3(0, 0, -1) : glm::vec3(-1, 0, 0);
        const float sh = 0.35f + 0.65f * std::fabs(glm::dot(n / nl, glm::normalize(cam + glm::vec3(0, 0.4f, 0))));
        const glm::vec3 a = proj(pn, w0), b = proj(pn, w1), c = proj(pn, w2);
        const int x0 = std::max(pn.x0, int(std::floor(std::min({ a.x, b.x, c.x })))), x1 = std::min(pn.x0 + pn.w - 1, int(std::ceil(std::max({ a.x, b.x, c.x }))));
        const int y0 = std::max(pn.y0, int(std::floor(std::min({ a.y, b.y, c.y })))), y1 = std::min(pn.y0 + pn.h - 1, int(std::ceil(std::max({ a.y, b.y, c.y }))));
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::fabs(area) < 1e-6f) continue;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                const float l0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
                const float l1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
                const float l2 = 1.0f - l0 - l1;
                if (l0 < 0 || l1 < 0 || l2 < 0) continue;
                const float z = l0 * a.z + l1 * b.z + l2 * c.z;
                float& zb = im.zb[size_t(y) * size_t(im.W) + size_t(x)];
                if (z >= zb) continue;
                zb = z;
                uint8_t* p = &im.px[(size_t(y) * size_t(im.W) + size_t(x)) * 3];
                // (half see-through: the shaded skin over the page)
                for (int i = 0; i < 3; ++i) p[i] = uint8_t(std::min(255.0f, 236.0f * 0.45f + 255.0f * tone[i] * sh * 0.55f));
            }
    }
}

const uint8_t kL[3] = { 30, 80, 220 }, kR[3] = { 220, 40, 30 }, kC[3] = { 20, 20, 20 }, kGreen[3] = { 0, 170, 40 }, kMag[3] = { 230, 0, 200 },
              kInk[3] = { 30, 30, 30 }, kFloor[3] = { 140, 130, 110 };

bool skip_joint(const std::string& n) {
    for (const char* s : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw" }) if (n.find(s) != std::string::npos) return true;
    return false;
}

struct Mark { glm::vec3 at; bool bad; };      // a cross-section centre (drawn at rest)

void draw_body(Img& im, const Panel& pn, const Skel& sk, const Person& p, const Pose& ps, const std::vector<Mark>* marks, const std::vector<int>* bad_joints) {
    std::vector<glm::vec3> Vb(p.body.pos.size()), Vh(p.head.pos.size());
    for (size_t v = 0; v < Vb.size(); ++v) Vb[v] = skin(p.body, v, ps.rows) * p.s;
    for (size_t v = 0; v < Vh.size(); ++v) Vh[v] = skin(p.head, v, ps.rows) * p.s;
    raster(im, pn, Vb, p.body, glm::vec3(0.80f, 0.70f, 0.62f));
    raster(im, pn, Vh, p.head, glm::vec3(0.86f, 0.74f, 0.66f));
    {
        const glm::vec3 a = proj(pn, glm::vec3(0)), l = proj(pn, glm::vec3(-0.6f, 0, -0.6f)), r = proj(pn, glm::vec3(0.6f, 0, 0.6f));
        im.line(std::min(l.x, r.x), a.y, std::max(l.x, r.x), a.y, kFloor, 0);
    }
    auto side_of = [&](int j) { const std::string& n = sk.names[size_t(j)]; return n.rfind("Left", 0) == 0 ? 0 : n.rfind("Right", 0) == 0 ? 1 : 2; };
    for (int j = 1; j < sk.J; ++j) {
        const int q = sk.parents[size_t(j)];
        if (q <= 0 || skip_joint(sk.names[size_t(j)])) continue;      // (not the root's line from the floor)
        const glm::vec3 a = proj(pn, ps.P[size_t(q)] * p.s), b = proj(pn, ps.P[size_t(j)] * p.s);
        const int sd = side_of(j);
        im.line(a.x, a.y, b.x, b.y, sd == 0 ? kL : sd == 1 ? kR : kC, 1);
    }
    for (int j = 0; j < sk.J; ++j) {
        if (skip_joint(sk.names[size_t(j)])) continue;
        const glm::vec3 a = proj(pn, ps.P[size_t(j)] * p.s);
        im.dot(a.x, a.y, 2, kC);
    }
    if (bad_joints) for (int j : *bad_joints) { const glm::vec3 a = proj(pn, ps.P[size_t(j)] * p.s); im.dot(a.x, a.y, 4, kMag); }
    if (marks)
        for (const Mark& mk : *marks) {
            const glm::vec3 a = proj(pn, mk.at * p.s);
            const uint8_t* c = mk.bad ? kMag : kGreen;
            im.line(a.x - 4, a.y, a.x + 4, a.y, c, 0);
            im.line(a.x, a.y - 4, a.x, a.y + 4, c, 0);
        }
}

// ---------------------------------------------------------------- measuring
struct Sel { std::vector<uint8_t> on; };
Sel sel_of(const Skel& sk, std::initializer_list<int> js, bool with_children = false) {
    Sel s; s.on.assign(256, 0);
    for (int j : js) {
        if (j < 0) continue;
        s.on[size_t(j)] = 1;
        if (with_children) for (int k = 0; k < sk.J; ++k) if (sk.under(k, j)) s.on[size_t(k)] = 1;
    }
    return s;
}

struct Slab {
    bool ok = false;
    glm::vec3 c{ 0 };      // the cross-section's centre (mid of its extents in the plane), file units
    float w1 = 0, w2 = 0;  // its half extents
    float gap = 0;         // largest angle round the joint with no skin, degrees (> 180: the joint is outside)
    int n = 0;
    glm::vec3 lo{ 0 }, hi{ 0 };   // extents in the plane basis
};

void basis(glm::vec3 axis, glm::vec3& u1, glm::vec3& u2) {
    const glm::vec3 ref = std::fabs(axis.y) < 0.8f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, -1);
    u1 = glm::normalize(glm::cross(axis, ref));
    u2 = glm::cross(axis, u1);
    // (prefer u1 = sideways for a vertical axis, u1 = up-ish for a sideways one: only the extents' centre is used)
}

Slab slab(const Person& p, glm::vec3 at, glm::vec3 axis, const Sel& s, float h, float rad, bool use_head = true) {
    Slab r;
    axis = glm::normalize(axis);
    glm::vec3 u1, u2;
    basis(axis, u1, u2);
    float a1 = 1e9f, b1 = -1e9f, a2 = 1e9f, b2 = -1e9f;
    std::vector<float> ang;
    auto take = [&](const Mesh& m) {
        for (size_t v = 0; v < m.pos.size(); ++v) {
            if (m.dom[v] == 255 || !s.on[m.dom[v]]) continue;
            const glm::vec3 d = m.pos[v] - at;
            if (std::fabs(glm::dot(d, axis)) > h) continue;
            const float x = glm::dot(d, u1), y = glm::dot(d, u2);
            if (x * x + y * y > rad * rad) continue;
            a1 = std::min(a1, x); b1 = std::max(b1, x); a2 = std::min(a2, y); b2 = std::max(b2, y);
            if (x * x + y * y > 1e-6f) ang.push_back(std::atan2(y, x) * 57.29578f);
            ++r.n;
        }
    };
    take(p.body);
    if (use_head) take(p.head);
    if (r.n < 6) return r;
    r.ok = true;
    r.c = at + u1 * (0.5f * (a1 + b1)) + u2 * (0.5f * (a2 + b2));
    r.w1 = 0.5f * (b1 - a1); r.w2 = 0.5f * (b2 - a2);
    r.lo = glm::vec3(a1, a2, 0); r.hi = glm::vec3(b1, b2, 0);
    std::sort(ang.begin(), ang.end());
    float gap = ang.empty() ? 360.0f : 360.0f - (ang.back() - ang.front());
    for (size_t i = 1; i < ang.size(); ++i) gap = std::max(gap, ang[i] - ang[i - 1]);
    r.gap = gap;
    return r;
}

// the mesh's centre line along a segment (cross-sections at 25..75 %): a point on it and its direction
struct Line { bool ok = false; glm::vec3 o{ 0 }, d{ 0 }; };
Line centre_line(const Person& p, glm::vec3 a, glm::vec3 b, const Sel& s, float rad) {
    Line L;
    const glm::vec3 ax = glm::normalize(b - a);
    std::vector<glm::vec3> cs;
    for (float t = 0.25f; t <= 0.751f; t += 0.125f) {
        const Slab sl = slab(p, glm::mix(a, b, t), ax, s, 0.008f, rad, false);
        if (sl.ok) cs.push_back(sl.c);
    }
    if (cs.size() < 3) return L;
    glm::vec3 m(0); for (const glm::vec3& c : cs) m += c; m /= float(cs.size());
    // (direction: least squares through the centres, by their order along the bone)
    glm::vec3 d(0);
    for (size_t i = 0; i < cs.size(); ++i) d += (cs[i] - m) * (float(i) - 0.5f * float(cs.size() - 1));
    if (glm::dot(d, d) < 1e-12f) return L;
    L.ok = true; L.o = m; L.d = glm::normalize(d);
    if (glm::dot(L.d, ax) < 0) L.d = -L.d;
    return L;
}
glm::vec3 off_line(const Line& L, glm::vec3 x) { const glm::vec3 r = x - L.o; return r - L.d * glm::dot(r, L.d); }   // the joint's offset from the line

float deg(glm::vec3 a, glm::vec3 b) { return std::acos(std::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.0f, 1.0f)) * 57.29578f; }

// the clips' hinge (elbow / knee): the mean axis of the child's turn against the parent, in the rest frame
glm::vec3 clip_hinge(const Skel& sk, int par, int child, int end, std::span<const int> clips) {
    const glm::vec3 bone_ax = glm::normalize(sk.rest[size_t(end)] - sk.rest[size_t(child)]);      // (the roll about the lower bone is not the hinge: only the swing counts)
    auto ctx = sk.rt->create_context(1);
    std::vector<anim::Transform> local(size_t(sk.J));
    std::vector<glm::mat4> model(size_t(sk.J));
    glm::vec3 acc(0), ref(0);
    for (int c : clips) {
        const anim::ClipInfo& ci = sk.rt->clip(c);
        const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
        for (int f = 0; f < F; f += 3) {
            sk.rt->sample(*ctx, 0, c, std::min(float(f) / ci.sample_rate, ci.duration), local);
            sk.rt->local_to_model(*ctx, local, model);
            const glm::quat rel = glm::normalize(glm::quat_cast(glm::transpose(glm::mat3(model[size_t(par)])) * glm::mat3(model[size_t(child)])));
            const glm::quat q = glm::normalize(rel * glm::inverse(mhp::twist_about(rel, bone_ax)));
            const float s = std::sqrt(std::max(0.0f, 1.0f - q.w * q.w));
            const float ang = 2.0f * std::atan2(s, std::fabs(q.w));
            if (ang < 0.35f || s < 1e-4f) continue;          // (bent 20 degrees or more)
            glm::vec3 ax = glm::vec3(q.x, q.y, q.z) / s * (q.w < 0 ? -1.0f : 1.0f);
            // (the axis in the parent's frame -> the rest frame: R_par^T R_child is a turn of the rest frame already)
            if (glm::dot(ref, ref) < 1e-9f) ref = ax;
            if (glm::dot(ax, ref) < 0) ax = -ax;
            acc += ax * ang;
        }
    }
    return glm::dot(acc, acc) > 1e-9f ? glm::normalize(acc) : glm::vec3(0);
}

// ---------------------------------------------------------------- the report
struct Row { std::string joint; std::string l, r; float worst = 0; bool flag = false; };
std::string cm3(glm::vec3 v, float s, bool left) {      // out / up / fwd, cm
    char b[96];
    const float out = left ? -v.x : v.x;
    std::snprintf(b, sizeof(b), "%+.1f/%+.1f/%+.1f", double(out * s * 100), double(v.y * s * 100), double(-v.z * s * 100));
    return b;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: vibe_skelaudit <soldier.qanim> <out dir>   (from the repo root)\n"); return 2; }
    const std::string out = argv[2];
    anim::AnimationSet set;
    std::string why;
    if (!set.load(argv[1], &why)) { std::fprintf(stderr, "%s: %s\n", argv[1], why.c_str()); return 1; }
    Skel sk;
    sk.rt = set.runtime.get();
    const anim::SkeletonDef& sd = sk.rt->skeleton();
    sk.J = sd.size(); sk.parents = sd.parents; sk.names = sd.names;
    auto ctx = sk.rt->create_context(1);
    std::vector<anim::Transform> local(size_t(sk.J));
    std::vector<glm::mat4> model(size_t(sk.J));
    sk.rt->rest_pose(local);
    sk.rt->local_to_model(*ctx, local, model);
    sk.rest.resize(size_t(sk.J));
    for (int j = 0; j < sk.J; ++j) sk.rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    const int J = sk.J;
    const int hips = sk.bone("Hips"), spine[3] = { sk.bone("Spine"), sk.bone("Spine1"), sk.bone("Spine2") }, neck = sk.bone("Neck"), headj = sk.bone("Head");
    int sh[2], arm[2], fore[2], hand[2], up[2], leg[2], foot[2], toe[2];
    for (int k = 0; k < 2; ++k) {
        const std::string s = k ? "Right" : "Left";
        sh[k] = sk.bone((s + "Shoulder").c_str()); arm[k] = sk.bone((s + "Arm").c_str()); fore[k] = sk.bone((s + "ForeArm").c_str()); hand[k] = sk.bone((s + "Hand").c_str());
        up[k] = sk.bone((s + "UpLeg").c_str()); leg[k] = sk.bone((s + "Leg").c_str()); foot[k] = sk.bone((s + "Foot").c_str()); toe[k] = sk.bone((s + "ToeBase").c_str());
    }
    for (int x : { hips, spine[0], spine[1], spine[2], neck, headj, sh[0], arm[0], fore[0], hand[0], up[0], leg[0], foot[0] })
        if (x < 0) { std::fprintf(stderr, "a canonical joint is missing\n"); return 1; }

    // ---- the people
    std::vector<Person> people;
    Mesh sold;
    if (!read_mesh("assets/character/soldier_fp.qchar", 1.0f, sold)) { std::fprintf(stderr, "no soldier file (run from the repo root)\n"); return 1; }
    const float scale = sk.rest[size_t(hips)].y / std::max(sold.head[size_t(hips)].y, 0.1f);
    {
        Person p; p.who = "soldier"; p.group = "soldier";
        if (load_person(sk, p, "assets/character/soldier_fp.qchar", "assets/character/soldier_head.qchar", scale)) people.push_back(std::move(p));
        float d = 0; for (int j = 0; j < J; ++j) d = std::max(d, glm::distance(people.back().g[size_t(j)], sk.rest[size_t(j)]));
        std::printf("soldier: file joints vs the clips' rest: largest %.2f cm\n", double(d) * 100);
    }
    static const char* kB[7] = { "", "mk_slim", "mk_heavy", "mk_woman", "mk_slender", "mk_curvy", "mk_average" };
    for (int b = 1; b <= 6; ++b) {
        Person p; p.who = kB[b]; p.group = "MakeHuman"; p.female = b >= 3 && b <= 5;
        const std::string body = std::string("assets/character/people_body_") + (p.female ? "bikini" : "swim") + "_b" + std::to_string(b) + ".qchar";
        if (load_person(sk, p, body, p.female ? "assets/character/people_head_8.qchar" : "assets/character/soldier_head.qchar", scale)) people.push_back(std::move(p));
    }
    {
        const std::string cast = read_text("assets/people_mh/cast.txt");
        size_t i = 0;
        while (i < cast.size()) {
            size_t e = cast.find('\n', i); if (e == std::string::npos) e = cast.size();
            const std::string line = cast.substr(i, e - i); i = e + 1;
            char w[16]{}, name[64]{}; int id = -1;
            if (std::sscanf(line.c_str(), "%15s %d %63s", w, &id, name) != 3 || std::string(w) != "mh") continue;
            Person p; p.who = name; p.group = "MetaHuman"; p.mh = true;
            const std::string dir = "assets/people_mh/mh_" + p.who;
            if (!mhp::parse_rig(read_text(dir + ".rig"), p.rig, &why)) { std::fprintf(stderr, "%s.rig: %s\n", dir.c_str(), why.c_str()); continue; }
            p.female = p.rig.female; p.eye_m = p.rig.eye_m; p.s = mhp::drawn_scale(p.rig.eye_m, mhp::kPlayerEyeMade, game::Player::kBodyScale, game::Player::kBodyEyeHeight);      // (as people_look draws it)
            if (load_person(sk, p, dir + "_body_lod0.qchar", dir + "_head_lod0.qchar", scale)) people.push_back(std::move(p));
        }
    }
    std::printf("%zu bodies\n", people.size());
    if (argc > 4 && std::string(argv[3]) == "joints") {      // (vibe_skelaudit <qanim> - joints <who>: its joints in file units against the soldier's)
        for (const Person& p : people)
            if (p.who == argv[4])
                for (int j = 0; j < sk.J; ++j)
                        std::printf("%-16s %2d %7.3f %7.3f %7.3f   soldier %7.3f %7.3f %7.3f\n", sk.names[size_t(j)].c_str(), sk.parents[size_t(j)], double(p.g[size_t(j)].x),
                                    double(p.g[size_t(j)].y), double(p.g[size_t(j)].z), double(sk.rest[size_t(j)].x), double(sk.rest[size_t(j)].y), double(sk.rest[size_t(j)].z));
        return 0;
    }

    // ---- the clips
    if (argc > 3 && std::string(argv[3]) == "clips") { for (int c = 0; c < sk.rt->num_clips(); ++c) std::printf("%s\n", sk.rt->clip(c).name.c_str()); return 0; }
    auto find = [&](std::initializer_list<const char*> ns) { for (const char* n : ns) { const int c = sk.rt->find_clip(n); if (c >= 0) return c; } return -1; };
    const int c_walk = find({ "walk", "walk_relaxed" }), c_sit = find({ "sit_idle", "table_talk", "sit" }), c_up = find({ "st_stretch_yawn", "st_reach", "ex_stretch" });
    struct Shot { int clip; float t; const char* name; float hands = 0.0f; std::string only; };
    std::vector<Shot> shots;
    auto best_t = [&](int c, int mode) {      // 0: the widest step, 1: the middle, 2: the hands highest
        const anim::ClipInfo& ci = sk.rt->clip(c);
        float bt = ci.duration * 0.5f, bv = -1e9f;
        if (mode == 1) return bt;
        for (int f = 0; f < 60; ++f) {
            const float t = ci.duration * float(f) / 60.0f;
            sk.rt->sample(*ctx, 0, c, t, local);
            sk.rt->local_to_model(*ctx, local, model);
            const float v = mode == 0 ? std::fabs(model[size_t(foot[0])][3].z - model[size_t(foot[1])][3].z)
                                      : std::min(model[size_t(hand[0])][3].y, model[size_t(hand[1])][3].y);
            if (v > bv) { bv = v; bt = t; }
        }
        return bt;
    };
    if (c_walk >= 0) shots.push_back({ c_walk, best_t(c_walk, 0), "walk" });
    if (c_sit >= 0) shots.push_back({ c_sit, best_t(c_sit, 1), "sit" });
    if (c_up >= 0) shots.push_back({ c_up, best_t(c_up, 2), "arms up" });
    // (the bartender, identity 22: her bar clips, hands held where the clip has them - the animator's hand_pin at a counter)
    for (const char* bc : { "wk_mix", "wk_slice", "till" }) if (const int c = sk.rt->find_clip(bc); c >= 0) shots.push_back({ c, best_t(c, 1), bc, 1.0f, "nadia" });
    std::printf("shots:"); for (const Shot& s : shots) std::printf(" %s=%s@%.2f", s.name, sk.rt->clip(s.clip).name.c_str(), double(s.t)); std::printf("\n");

    // ---- the clips' hinges (all clips)
    std::vector<int> all;
    for (int c = 0; c < sk.rt->num_clips(); ++c) all.push_back(c);
    glm::vec3 hinge_el[2], hinge_kn[2];
    for (int k = 0; k < 2; ++k) { hinge_el[k] = clip_hinge(sk, arm[k], fore[k], hand[k], all); hinge_kn[k] = clip_hinge(sk, up[k], leg[k], foot[k], all); }
    std::printf("clip hinges: elbow L (%.2f %.2f %.2f) R (%.2f %.2f %.2f), knee L (%.2f %.2f %.2f) R (%.2f %.2f %.2f)\n",
                double(hinge_el[0].x), double(hinge_el[0].y), double(hinge_el[0].z), double(hinge_el[1].x), double(hinge_el[1].y), double(hinge_el[1].z),
                double(hinge_kn[0].x), double(hinge_kn[0].y), double(hinge_kn[0].z), double(hinge_kn[1].x), double(hinge_kn[1].y), double(hinge_kn[1].z));

    // ---- measure everybody
    const Sel S_torso = sel_of(sk, { hips, spine[0], spine[1], spine[2] });
    const Sel S_pelvis = sel_of(sk, { hips, up[0], up[1] });
    const Sel S_neck = sel_of(sk, { neck, spine[2], headj });
    std::string md_sum, md_j, md_h, md_len, md_sym;
    char ln[1024];
    struct Res { std::string who; float worst = 0; std::string worst_what; int flags = 0; std::vector<std::string> notes; };
    std::vector<Res> res;
    for (const Person& p : people) {
        Res R; R.who = p.who;
        const float s = p.s;
        const std::vector<glm::vec3>& g = p.g;
        std::vector<Mark> marks;
        std::vector<int> bad;
        auto flag = [&](float v_cm, float tol, const std::string& what, int joint) {
            if (v_cm > tol) { ++R.flags; R.notes.push_back(what); if (joint >= 0) bad.push_back(joint); }
            if (v_cm / tol > R.worst) { R.worst = v_cm / tol; R.worst_what = what; }
        };
        std::string row = "| " + p.who + " |";
        // limbs, per side
        std::string cells[2][8];
        float stretch[2][8] = {};
        for (int k = 0; k < 2; ++k) {
            const bool left = k == 0;
            const char* sn = left ? "L" : "R";
            // shoulder: the upper arm's centre line, at the shoulder joint
            const Line la = centre_line(p, g[size_t(arm[k])], g[size_t(fore[k])], sel_of(sk, { arm[k] }), 0.10f);
            const Line lf = centre_line(p, g[size_t(fore[k])], g[size_t(hand[k])], sel_of(sk, { fore[k] }), 0.07f);
            const Line lt = centre_line(p, g[size_t(up[k])], g[size_t(leg[k])], sel_of(sk, { up[k] }), 0.14f);
            const Line ls = centre_line(p, g[size_t(leg[k])], g[size_t(foot[k])], sel_of(sk, { leg[k] }), 0.10f);
            if (la.ok) {
                const glm::vec3 o = off_line(la, g[size_t(arm[k])]);
                cells[k][0] = cm3(o, s, left);
                marks.push_back({ g[size_t(arm[k])] - o, glm::length(o) * s * 100 > 2.0f });
                flag(glm::length(o) * s * 100, 2.0f, std::string("shoulder ") + sn + " off the upper arm's axis " + cells[k][0] + " cm", arm[k]);
            }
            auto at_joint = [&](int j, int pa, int ch, std::initializer_list<int> bones, float rad, int col, const char* what, bool all_children) {
                const glm::vec3 d0 = glm::normalize(g[size_t(j)] - g[size_t(pa)]);
                const glm::vec3 d1 = ch >= 0 ? glm::normalize(g[size_t(ch)] - g[size_t(j)]) : d0;
                const Slab sl = slab(p, g[size_t(j)], d0 + d1, sel_of(sk, bones, all_children), 0.008f, rad, false);
                if (!sl.ok) { cells[k][col] = "-"; return; }
                const glm::vec3 o = g[size_t(j)] - sl.c;
                char b[160];
                std::snprintf(b, sizeof(b), "%s%s", cm3(o, s, left).c_str(), sl.gap > 180 ? " OUT" : "");
                cells[k][col] = b;
                marks.push_back({ sl.c, glm::length(o) * s * 100 > 2.0f || sl.gap > 180 });
                flag(glm::length(o) * s * 100, 2.0f, std::string(what) + " " + sn + " off centre " + cm3(o, s, left) + " cm", j);
                if (sl.gap > 180) { ++R.flags; R.notes.push_back(std::string(what) + " " + sn + " outside the skin"); bad.push_back(j); }
            };
            at_joint(fore[k], arm[k], hand[k], { arm[k], fore[k] }, 0.09f, 1, "elbow", false);
            at_joint(hand[k], fore[k], -1, { fore[k], hand[k] }, 0.07f, 2, "wrist", false);
            at_joint(leg[k], up[k], foot[k], { up[k], leg[k] }, 0.12f, 4, "knee", false);
            at_joint(foot[k], leg[k], -1, { leg[k], foot[k] }, 0.08f, 5, "ankle", false);
            // hip: in the pelvis' horizontal cross-section: how far out (share of the half width) and from the back
            {
                const Slab sl = slab(p, glm::vec3(0, g[size_t(up[k])].y, g[size_t(up[k])].z), glm::vec3(0, 1, 0), S_pelvis, 0.01f, 0.40f, false);
                if (sl.ok) {
                    // (plane basis for a vertical axis: u1 = cross(y, -z) = -x ... use world numbers directly)
                    float xmin = 1e9f, xmax = -1e9f, zmin = 1e9f, zmax = -1e9f;
                    for (size_t v = 0; v < p.body.pos.size(); ++v) {
                        if (p.body.dom[v] == 255 || !S_pelvis.on[p.body.dom[v]] || std::fabs(p.body.pos[v].y - g[size_t(up[k])].y) > 0.01f) continue;
                        xmin = std::min(xmin, p.body.pos[v].x); xmax = std::max(xmax, p.body.pos[v].x);
                        zmin = std::min(zmin, p.body.pos[v].z); zmax = std::max(zmax, p.body.pos[v].z);
                    }
                    const float cx = 0.5f * (xmin + xmax), hw = 0.5f * (xmax - xmin);
                    const float out = std::fabs(g[size_t(up[k])].x - cx) / std::max(hw, 1e-3f);
                    const float back = (zmax - g[size_t(up[k])].z) / std::max(zmax - zmin, 1e-3f);
                    char b[96]; std::snprintf(b, sizeof(b), "out %.2f, from back %.2f", double(out), double(back));
                    cells[k][3] = b;
                    stretch[k][3] = out;
                }
            }
            // hinges: the clips' axis against the build's bones (perpendicular?) and the mesh's bend plane
            {
                const glm::vec3 ua = g[size_t(fore[k])] - g[size_t(arm[k])], fa = g[size_t(hand[k])] - g[size_t(fore[k])];
                const float perp_u = std::fabs(90.0f - deg(hinge_el[k], ua)), perp_f = std::fabs(90.0f - deg(hinge_el[k], fa));
                const float bend = deg(ua, fa);
                float plane_bone = -1, plane_mesh = -1;
                if (bend > 8.0f) {
                    glm::vec3 nb = glm::normalize(glm::cross(ua, fa));
                    plane_bone = deg(nb, hinge_el[k]); plane_bone = std::min(plane_bone, 180.0f - plane_bone);
                }
                float mesh_bend = -1;
                if (la.ok && lf.ok) {
                    mesh_bend = deg(la.d, lf.d);
                    if (mesh_bend > 8.0f) { glm::vec3 nm = glm::normalize(glm::cross(la.d, lf.d)); plane_mesh = deg(nm, hinge_el[k]); plane_mesh = std::min(plane_mesh, 180.0f - plane_mesh); }
                }
                const glm::vec3 ta = g[size_t(leg[k])] - g[size_t(up[k])], sa = g[size_t(foot[k])] - g[size_t(leg[k])];
                const float kperp_t = std::fabs(90.0f - deg(hinge_kn[k], ta)), kperp_s = std::fabs(90.0f - deg(hinge_kn[k], sa));
                // the foot's forward (ankle to the farthest toe point, level): a knee's hinge goes across it
                float foot_vs = -1;
                {
                    const Sel sf = sel_of(sk, { foot[k] }, true);
                    float best = -1; glm::vec3 tip(0);
                    for (size_t v = 0; v < p.body.pos.size(); ++v) {
                        if (p.body.dom[v] == 255 || !sf.on[p.body.dom[v]]) continue;
                        glm::vec3 d = p.body.pos[v] - g[size_t(foot[k])]; d.y = 0;
                        if (glm::length(d) > best) { best = glm::length(d); tip = d; }
                    }
                    if (best > 0.05f) { glm::vec3 hk = hinge_kn[k]; hk.y = 0; foot_vs = std::fabs(90.0f - deg(hk, tip)); }
                }
                snprintf(ln, sizeof(ln), "| %s %s | %.1f / %.1f | %.0f | %s | %s | %.1f / %.1f | %s |\n", p.who.c_str(), sn, double(perp_u), double(perp_f), double(bend),
                         plane_bone < 0 ? "-" : (std::to_string(int(std::lround(plane_bone)))).c_str(),
                         plane_mesh < 0 ? (mesh_bend < 0 ? "-" : "straight") : (std::to_string(int(std::lround(plane_mesh))) + " (mesh bend " + std::to_string(int(std::lround(mesh_bend))) + ")").c_str(),
                         double(kperp_t), double(kperp_s), foot_vs < 0 ? "-" : (std::to_string(int(std::lround(foot_vs)))).c_str());
                md_h += ln;
                flag(std::max(perp_u, perp_f), 5.0f, std::string("elbow ") + sn + " hinge not across the arm bones (" + std::to_string(int(std::lround(std::max(perp_u, perp_f)))) + " deg)", fore[k]);
                if (plane_mesh >= 0) flag(plane_mesh, 10.0f, std::string("elbow ") + sn + " clip hinge vs the mesh's bend plane " + std::to_string(int(std::lround(plane_mesh))) + " deg", -1);
                flag(std::max(kperp_t, kperp_s), 5.0f, std::string("knee ") + sn + " hinge not across the leg bones (" + std::to_string(int(std::lround(std::max(kperp_t, kperp_s)))) + " deg)", leg[k]);
            }
            // lengths against the mesh
            {
                const float H = p.stature / s;        // (file units)
                const float lu = glm::distance(g[size_t(arm[k])], g[size_t(fore[k])]), lfo = glm::distance(g[size_t(fore[k])], g[size_t(hand[k])]);
                const float lth = glm::distance(g[size_t(up[k])], g[size_t(leg[k])]), lsh = glm::distance(g[size_t(leg[k])], g[size_t(foot[k])]);
                // fingertip: the hand's farthest skin from the wrist
                float tip = 0; { const Sel sh_ = sel_of(sk, { hand[k] }, true); for (size_t v = 0; v < p.body.pos.size(); ++v) if (p.body.dom[v] != 255 && sh_.on[p.body.dom[v]]) tip = std::max(tip, glm::distance(p.body.pos[v], g[size_t(hand[k])])); }
                // the sole under the ankle, the heel and the toe tip along the foot
                float sole = 1e9f; { const Sel sf = sel_of(sk, { foot[k] }, true); for (size_t v = 0; v < p.body.pos.size(); ++v) if (p.body.dom[v] != 255 && sf.on[p.body.dom[v]]) sole = std::min(sole, p.body.pos[v].y); }
                // the elbow along the arm: where the mesh's two centre lines cross (if the rest arm bends enough)
                std::string el_along = "-";
                if (la.ok && lf.ok && deg(la.d, lf.d) > 12.0f) {
                    const glm::vec3 w0 = la.o - lf.o; const float a = 1, b = glm::dot(la.d, lf.d), c = 1, d = glm::dot(la.d, w0), e = glm::dot(lf.d, w0);
                    const float den = a * c - b * b;
                    if (std::fabs(den) > 1e-4f) {
                        const float sc = (b * e - c * d) / den;
                        const glm::vec3 cp = la.o + la.d * sc;
                        const float along = glm::dot(g[size_t(fore[k])] - cp, glm::normalize(g[size_t(fore[k])] - g[size_t(arm[k])]));
                        char b2[32]; std::snprintf(b2, sizeof(b2), "%+.1f", double(along * s * 100)); el_along = b2;
                        flag(std::fabs(along) * s * 100, 3.0f, std::string("elbow ") + sn + " " + b2 + " cm along the arm from the mesh's bend", fore[k]);
                    }
                }

                // the shoulder's pivot against the side of the chest 10 cm under it (+: the pivot outside the chest wall; an arm swung in turns about it)
                float chest = 0; int cn = 0;
                for (size_t v = 0; v < p.body.pos.size(); ++v) {
                    if (p.body.dom[v] == 255 || !S_torso.on[p.body.dom[v]] || std::fabs(p.body.pos[v].y - (g[size_t(arm[k])].y - 0.10f)) > 0.01f) continue;
                    chest = std::max(chest, left ? -p.body.pos[v].x : p.body.pos[v].x); ++cn;
                }
                const float pivot_out = cn > 10 ? std::fabs(g[size_t(arm[k])].x) - chest : 0.0f;
                snprintf(ln, sizeof(ln), "| %s %s | %.1f (%.1f) | %.1f (%.1f) | %.1f | %+.1f | %s | %.1f (%.1f) | %.1f (%.1f) | %.1f (%.1f) | %.1f |\n", p.who.c_str(), sn,
                         double(lu * s * 100), double(100 * lu / H), double(lfo * s * 100), double(100 * lfo / H), double(tip * s * 100), double(pivot_out * s * 100), el_along.c_str(),
                         double(lth * s * 100), double(100 * lth / H), double(lsh * s * 100), double(100 * lsh / H), double((g[size_t(foot[k])].y - sole) * s * 100),
                         double(100 * (g[size_t(foot[k])].y - sole) / H), double(100 * g[size_t(leg[k])].y / H));
                md_len += ln;
            }
        }
        // the middle: spine, neck, head
        std::string mid[6];
        const int mids[4] = { hips, spine[0], spine[1], spine[2] };
        for (int m = 0; m < 4; ++m) {
            const int j = mids[m];
            float xmin = 1e9f, xmax = -1e9f, zmin = 1e9f, zmax = -1e9f; int n = 0;
            for (size_t v = 0; v < p.body.pos.size(); ++v) {
                if (p.body.dom[v] == 255 || !S_torso.on[p.body.dom[v]] || std::fabs(p.body.pos[v].y - g[size_t(j)].y) > 0.01f) continue;
                xmin = std::min(xmin, p.body.pos[v].x); xmax = std::max(xmax, p.body.pos[v].x); zmin = std::min(zmin, p.body.pos[v].z); zmax = std::max(zmax, p.body.pos[v].z); ++n;
            }
            if (n < 30) { mid[m] = "-"; continue; }
            const float lat = (g[size_t(j)].x - 0.5f * (xmin + xmax)) * s * 100, back = (zmax - g[size_t(j)].z) / (zmax - zmin);
            char b[128]; std::snprintf(b, sizeof(b), "%+.1f (joint x %+.1f) / %.2f (%.0f cm deep)", double(lat), double(g[size_t(j)].x * s * 100), double(back), double((zmax - zmin) * s * 100));
            mid[m] = b;
            flag(std::fabs(g[size_t(j)].x) * s * 100, 0.5f, sk.names[size_t(j)] + " joint off the body's middle line (x = 0) " + std::to_string(lat).substr(0, 5) + " cm", j);
            marks.push_back({ glm::vec3(0.5f * (xmin + xmax), g[size_t(j)].y, g[size_t(j)].z), false });
        }
        {      // the neck's base, across the neck bone
            const Slab sl = slab(p, g[size_t(neck)], g[size_t(headj)] - g[size_t(neck)], S_neck, 0.008f, 0.09f, true);
            if (sl.ok) {
                const glm::vec3 o = g[size_t(neck)] - sl.c;
                char b[96]; std::snprintf(b, sizeof(b), "%+.1f lat, %+.1f fwd%s", double(o.x * s * 100), double(-o.z * s * 100), sl.gap > 180 ? " OUT" : "");
                mid[4] = b;
                flag(std::fabs(o.x) * s * 100, 1.0f, "neck off the middle", neck);
                if (sl.gap > 180) { ++R.flags; R.notes.push_back("neck outside the skin"); bad.push_back(neck); }
            }
        }
        float head_fwd = 0, head_lat = 0, head_h = 0, head_ht = 0;
        {      // the head joint against the skull: the head mesh above the joint
            glm::vec3 lo(1e9f), hi(-1e9f); float chin = 1e9f; int n = 0;
            for (size_t v = 0; v < p.head.pos.size(); ++v) {
                if (p.head.dom[v] != uint8_t(headj)) continue;
                chin = std::min(chin, p.head.pos[v].y);
                if (p.head.pos[v].y < g[size_t(headj)].y) continue;
                lo = glm::min(lo, p.head.pos[v]); hi = glm::max(hi, p.head.pos[v]); ++n;
            }
            if (n > 10) {
                const glm::vec3 c = 0.5f * (lo + hi);
                head_lat = (g[size_t(headj)].x - c.x) * s * 100; head_fwd = -(g[size_t(headj)].z - c.z) * s * 100;
                head_h = (hi.y - g[size_t(headj)].y) * s * 100;      // crown over the joint
                head_ht = (g[size_t(headj)].y - chin) / std::max(hi.y - chin, 1e-3f);
                char b[128]; std::snprintf(b, sizeof(b), "%+.1f lat, %+.1f fwd of skull centre, crown %.1f over, %.2f chin..crown%s", double(head_lat), double(head_fwd), double(head_h), double(head_ht),
                                           slab(p, g[size_t(headj)], g[size_t(headj)] - g[size_t(neck)], sel_of(sk, { neck, headj }), 0.008f, 0.12f, true).gap > 180 ? " OUT" : "");
                mid[5] = b;
                // the eyes: each eye joint's depth behind the most forward skin in front of it (an eyeball's centre is ~1.2 cm behind the cornea)
                for (int e = 0; e < 2; ++e) {
                    const int ej = sk.bone(e ? "RightEye" : "LeftEye");
                    if (ej < 0) continue;
                    const glm::vec3 E = g[size_t(ej)];
                    float front = 1e9f;
                    for (const glm::vec3& v : p.head.pos)
                        if (std::fabs(v.x - E.x) < 0.006f && std::fabs(v.y - E.y) < 0.006f && v.z < E.z + 0.01f) front = std::min(front, v.z);
                    if (front > 1e8f) continue;
                    const float depth = (E.z - front) * s * 100;
                    char eb[64]; std::snprintf(eb, sizeof(eb), "; eye %s %.1f behind the cornea", e ? "R" : "L", double(depth));
                    mid[5] += eb;
                    if (depth < 0.8f || depth > 3.0f) { ++R.flags; R.notes.push_back(std::string("eye joint ") + (e ? "R" : "L") + " " + std::to_string(depth).substr(0, 4) + " cm behind the cornea (an eyeball's centre: ~1.2)"); bad.push_back(ej); }
                }
                flag(std::fabs(head_lat), 1.0f, "head joint off the skull's middle", headj);
                marks.push_back({ glm::vec3(c.x, g[size_t(headj)].y, c.z), std::fabs(head_lat) > 1.0f });
            }
        }
        // symmetry: each left joint against the mirrored right
        float sym = 0; std::string sym_worst;
        for (int j = 0; j < J; ++j) {
            const std::string& n = sk.names[size_t(j)];
            if (n.rfind("Left", 0) != 0 || skip_joint(n)) continue;
            const int r = sk.bone(("Right" + n.substr(4)).c_str());
            if (r < 0) continue;
            const glm::vec3 m = g[size_t(r)] * glm::vec3(-1, 1, 1);
            const float d = glm::distance(g[size_t(j)], m) * s * 100;
            if (d > sym) { sym = d; sym_worst = n.substr(4); }
        }
        flag(sym, 1.0f, "left/right differ by " + std::to_string(sym).substr(0, 4) + " cm at " + sym_worst, -1);

        snprintf(ln, sizeof(ln), "| %s | %s | %s | %.3f | %.0f | %s | %s | %s | %s | %s | %s | %s | %s |\n", p.who.c_str(), p.group.c_str(), p.female ? "f" : "m", double(p.s),
                 double(p.stature * 100), cells[0][0].c_str(), cells[1][0].c_str(), cells[0][1].c_str(), cells[1][1].c_str(), cells[0][2].c_str(), cells[1][2].c_str(), cells[0][3].c_str(), cells[1][3].c_str());
        md_j += ln;
        snprintf(ln, sizeof(ln), "| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %.1f (%s) |\n", p.who.c_str(), cells[0][4].c_str(), cells[1][4].c_str(), cells[0][5].c_str(), cells[1][5].c_str(),
                 mid[0].c_str(), mid[1].c_str(), mid[2].c_str(), mid[3].c_str(), mid[4].c_str(), mid[5].c_str(), double(sym), sym_worst.c_str());
        md_sym += ln;
        std::sort(bad.begin(), bad.end()); bad.erase(std::unique(bad.begin(), bad.end()), bad.end());

        // ---- the sheet: rest front / side, then each shot front / side
        const int PW = 300, PH = 470, HDR = 34;
        int nshots = 0; for (const Shot& x : shots) nshots += x.only.empty() || x.only == p.who;
        const int cols = 4, rows_ = (2 + 2 * nshots + cols - 1) / cols;
        Img im(PW * cols, HDR + PH * rows_);
        std::vector<glm::mat3> Rc(size_t(J), glm::mat3(1.0f));
        Pose ps;
        pose_person(sk, p, Rc, sk.rest, ps);
        std::string head = p.who + "  " + p.group + " " + (p.female ? "F" : "M") + "  " + std::to_string(int(std::lround(p.stature * 100))) + " CM DRAWN";
        if (p.mh) head += "  EYE " + std::to_string(p.eye_m).substr(0, 5) + " M";
        head += "  FLAGS " + std::to_string(R.flags);
        text(im, 8, 8, head, 3, kInk);
        int slot = 0;
        auto panel = [&](int view) { Panel pn{ (slot % cols) * PW, HDR + (slot / cols) * PH, PW, PH, 200.0f, view }; ++slot; return pn; };
        for (int v = 0; v < 2; ++v) {
            const Panel pn = panel(v);
            draw_body(im, pn, sk, p, ps, &marks, &bad);
            text(im, pn.x0 + 6, pn.y0 + 4, std::string("REST ") + (v ? "SIDE" : "FRONT"), 2, kInk);
        }
        for (const Shot& sh_ : shots) {
            if (!sh_.only.empty() && sh_.only != p.who) continue;
            sk.rt->sample(*ctx, 0, sh_.clip, sh_.t, local);
            local[0].t.x = local[0].t.z = 0.0f;
            sk.rt->local_to_model(*ctx, local, model);
            std::vector<glm::mat3> R0(static_cast<size_t>(J)); std::vector<glm::vec3> P0(static_cast<size_t>(J));
            for (int j = 0; j < J; ++j) { R0[size_t(j)] = glm::mat3(model[size_t(j)]); P0[size_t(j)] = glm::vec3(model[size_t(j)][3]); }
            Pose pq;
            pose_person(sk, p, R0, P0, pq, sh_.hands);
            for (int v = 0; v < 2; ++v) {
                const Panel pn = panel(v);
                draw_body(im, pn, sk, p, pq, nullptr, nullptr);
                text(im, pn.x0 + 6, pn.y0 + 4, std::string(sh_.name) + " " + (v ? "SIDE" : "FRONT"), 2, kInk);
            }
        }
        for (int c = 1; c < cols; ++c) im.line(float(c * PW), float(HDR), float(c * PW), float(im.H - 1), kFloor, 0);
        const std::string path = out + "/skel_" + p.who + ".png";
        if (!stbi_write_png(path.c_str(), im.W, im.H, 3, im.px.data(), im.W * 3)) std::fprintf(stderr, "could not write %s\n", path.c_str());
        res.push_back(R);
        std::printf("%-12s %2d flags, worst: %s\n", p.who.c_str(), R.flags, R.worst_what.c_str());
    }

    // ---- SEATED: the lowest skin of the pelvis and thighs against the soldier's in the same seated pose (file scale: what a
    // seat under the clip's hips meets), as the game poses it (before the limb guard, which lifts a body out of a seat it
    // knows of, near the camera) and with the proposed seat rule (skel_fixes.patch: seated, the root does not carry the
    // build's own hip height difference). Drawn: times the drawn scale about the floor.
    std::string md_seat;
    {
        const Sel S_seat = sel_of(sk, { hips, up[0], up[1] });
        const Sel S_feet = sel_of(sk, { foot[0], foot[1] }, true);
        std::vector<float> sole_s(8, 0.0f);
        std::vector<int> seat_clips;
        for (const char* n : { "sit_idle", "bar_sit", "table_talk" }) if (const int c = sk.rt->find_clip(n); c >= 0) seat_clips.push_back(c);
        std::vector<float> low_s(seat_clips.size(), 0.0f);
        for (size_t i = 0; i < people.size(); ++i) {
            const Person& p = people[i];
            std::string row = "| " + p.who + " | " + std::to_string(int(std::lround(p.stature * 100))) + " | ";
            char b[64];
            for (size_t c = 0; c < seat_clips.size(); ++c) {
                const anim::ClipInfo& ci = sk.rt->clip(seat_clips[c]);
                sk.rt->sample(*ctx, 0, seat_clips[c], ci.duration * 0.5f, local);
                local[0].t.x = local[0].t.z = 0.0f;
                sk.rt->local_to_model(*ctx, local, model);
                std::vector<glm::mat3> R0(static_cast<size_t>(J)); std::vector<glm::vec3> P0(static_cast<size_t>(J));
                for (int j = 0; j < J; ++j) { R0[size_t(j)] = glm::mat3(model[size_t(j)]); P0[size_t(j)] = glm::vec3(model[size_t(j)][3]); }
                for (int fix = 0; fix < 2; ++fix) {
                    g_seat_fix = fix == 1;
                    Pose pq;
                    pose_person(sk, p, R0, P0, pq);
                    float low = 1e9f, sole = 1e9f;
                    for (size_t v = 0; v < p.body.pos.size(); ++v)
                        if (p.body.dom[v] != 255 && S_feet.on[p.body.dom[v]]) sole = std::min(sole, skin(p.body, v, pq.rows).y);
                    if (i == 0 && !fix) sole_s[c] = sole;
                    for (size_t v = 0; v < p.body.pos.size(); ++v)
                        if (p.body.dom[v] != 255 && S_seat.on[p.body.dom[v]]) low = std::min(low, skin(p.body, v, pq.rows).y);
                    if (i == 0 && !fix) low_s[c] = low;
                    std::snprintf(b, sizeof(b), "%+.1f (sole %+.1f) | ", double((low * p.s - low_s[c]) * 100), double((sole * p.s - sole_s[c]) * 100));
                    row += b;
                }
                g_seat_fix = false;
            }
            std::snprintf(b, sizeof(b), "%+.1f |\n", double((p.g[size_t(hips)].y - sk.rest[size_t(hips)].y) * 100));
            md_seat += row + b;
        }
        std::string head = "| body | height cm |", sep = "|---|---:|";
        for (int c : seat_clips) { head += " " + sk.rt->clip(c).name + " before | " + sk.rt->clip(c).name + " with the seat rule |"; sep += "---|---|"; }
        md_seat = head + " hip joint vs soldier's |\n" + sep + "---:|\n" + md_seat;
    }

    // ---- the overview: at rest, front, drawn size; women then men, by height
    {
        std::vector<size_t> ord(people.size());
        for (size_t i = 0; i < ord.size(); ++i) ord[i] = i;
        std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) {
            if (people[a].female != people[b].female) return people[a].female;
            return people[a].stature < people[b].stature;
        });
        const int PW = 170, PH = 370, n = int(ord.size()), per = 12;
        Img im(PW * std::min(n, per), (PH + 24) * ((n + per - 1) / per));
        std::vector<glm::mat3> Rc(size_t(J), glm::mat3(1.0f));
        for (int i = 0; i < n; ++i) {
            const Person& p = people[ord[size_t(i)]];
            Pose ps; pose_person(sk, p, Rc, sk.rest, ps);
            const Panel pn{ (i % per) * PW, (i / per) * (PH + 24), PW, PH, 165.0f, 0 };
            draw_body(im, pn, sk, p, ps, nullptr, nullptr);
            text(im, pn.x0 + 4, pn.y0 + PH + 2, p.who, 2, kInk);
            text(im, pn.x0 + 4, pn.y0 + PH + 13, std::to_string(int(std::lround(p.stature * 100))) + (p.group == "MetaHuman" ? " MH" : p.group == "MakeHuman" ? " MK" : " SOLDIER"), 2, kInk);
        }
        const std::string path = out + "/skel_overview.png";
        stbi_write_png(path.c_str(), im.W, im.H, 3, im.px.data(), im.W * 3);
    }

    // ---- the tables
    std::string md;
    md += "<!-- written by vibe_skelaudit (tools/anim/skel_audit_main.cpp) -->\n";
    md += "## Flags per body (worst first)\n\nTolerances: joint off the mesh's cross-section centre > 2 cm, mid joints off the middle > 1 cm, left/right > 1 cm, hinge > 5 deg (bones) / 10 deg (mesh bend plane), elbow along the arm > 3 cm. Sizes as drawn.\n\n";
    md += "| body | flags | worst (x tolerance) | all flags |\n|---|---:|---|---|\n";
    std::vector<size_t> ord(res.size());
    for (size_t i = 0; i < ord.size(); ++i) ord[i] = i;
    std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) { return res[a].worst > res[b].worst; });
    for (size_t i : ord) {
        std::string all_;
        for (size_t k = 0; k < res[i].notes.size(); ++k) all_ += (k ? "; " : "") + res[i].notes[k];
        snprintf(ln, sizeof(ln), "| %s | %d | %s (%.1fx) | ", res[i].who.c_str(), res[i].flags, res[i].worst_what.c_str(), double(res[i].worst));
        md += ln + all_ + " |\n";
    }
    md += "\n## Joints against the mesh (cm, out / up / fwd: the joint minus the cross-section's centre; OUT = outside the skin)\n\n";
    md += "Shoulder: off the upper arm's mesh centre line (sections at 25..75 % of the bone), at the joint. Elbow, wrist: off the centre of the section across the limb at the joint. Hip: share of the pelvis' half width out from its middle, and share of its depth from the back.\n\n";
    md += "| body | group | sex | drawn scale | height cm | shoulder L | shoulder R | elbow L | elbow R | wrist L | wrist R | hip L | hip R |\n|---|---|---|---:|---:|---|---|---|---|---|---|---|---|\n" + md_j;
    md += "\n| body | knee L | knee R | ankle L | ankle R | Hips: off the section's middle cm (joint x) / share of depth from the back | Spine | Spine1 | Spine2 | neck base | head vs skull | left/right worst cm |\n|---|---|---|---|---|---|---|---|---|---|---|---|\n" + md_sym;
    md += "\n## Hinges (degrees)\n\nThe clips' elbow / knee axis (mean over every clip, bent 20 degrees or more) against each body: how far from square it is to the upper arm / forearm (thigh / shin) bones - off square, a bend swings the limb sideways; the rest arm's bend and the angle between the clips' axis and the bones' bend plane / the mesh's bend plane; the knee's axis against square across the foot.\n\n";
    md += "| body side | elbow axis off square to upper arm / forearm | rest bend | axis vs bones' plane | axis vs mesh's plane | knee axis off square to thigh / shin | knee axis vs across the foot |\n|---|---|---:|---|---|---|---|\n" + md_h;
    md += "\n## Lengths (cm drawn, in brackets % of height)\n\nShoulder pivot vs chest: the shoulder joint's distance from the middle minus the chest's half width 10 cm under it (+: the pivot is outside the chest wall). Elbow along: the joint against where the mesh's upper arm and forearm centre lines cross (+ toward the hand). Ankle over sole: the joint's height over the lowest skin of the foot. Knee height: % of height.\n\n";
    md += "| body side | upper arm | forearm | wrist to fingertip | shoulder pivot vs chest | elbow along | thigh | shin | ankle over sole | knee height % |\n|---|---|---|---:|---:|---|---|---|---|---:|\n" + md_len;
    md += "\n## Seated (cm): the lowest skin of the pelvis and thighs against the soldier's in the same seated pose (+ = higher, over the seat; - = sunk in)\n\n"
          "All numbers as DRAWN (the body times its drawn scale about the model's origin, the floor in these clips), before the limb guard. Before: the pose carried onto the build with its own hip height and the drawn scale (until 2026-12-08). With the seat rule (build_fit.h seat_shift): the drawn hips on the seat, the legs bent to the floor. Sole: the lowest skin of the feet against the soldier's (+ = over the floor, - = in it).\n\n" + md_seat;
    const std::string path = out + "/skel_audit_tables.md";
    if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(md.data(), 1, md.size(), f); std::fclose(f); }
    std::printf("wrote %s and %zu sheets\n", path.c_str(), people.size());
    return 0;
}
