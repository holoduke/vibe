#pragma once

// A road sign's mesh, put together from the kit (2026-12-03).
//
// assets/signs/kit.mesh (tools/signs/make_signs.py) holds flat parts: every character of the
// sign font as triangles (capital height 1), and plates and pictograms about 1 across. A sign
// (engine/road_signs.h Sign: its kind, its lines of text, its number) is laid out here in its
// own plane - x to the reader's right, y up from the road's surface, layers a few millimetres
// apart toward the reader - and written into one mesh a colour, in the world's coordinates.
// Text is geometry: sharp at any distance, no texture. Used by highway_furniture.cpp, which
// streams the signs with the rest of the roadside.

#include "engine/road_signs.h"
#include "game/level.h"

#include <glm/glm.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace vibe::sign_kit {

enum Col : int { Steel = 0, White, Black, Red, Blue, Green, Yellow, kCols };
// tint, and how much of it the face gives back by itself (a sign's sheeting throws a headlamp's
// light back at the driver: here a little light of its own, so it reads at dusk and in shade)
inline const glm::vec3 kTint[kCols] = { { 0.50f, 0.52f, 0.54f }, { 0.88f, 0.88f, 0.86f }, { 0.016f, 0.016f, 0.018f }, { 0.66f, 0.035f, 0.03f },
                                        { 0.03f, 0.15f, 0.55f }, { 0.02f, 0.30f, 0.12f }, { 0.90f, 0.66f, 0.03f } };
constexpr float kGlow = 0.10f;

struct Kit {
    std::unordered_map<std::string, std::vector<glm::vec2>> part;      // triangles: three points each
    float adv[128] = {};
    bool  ok = false;
};
inline const Kit& kit() {
    static const Kit K = [] {
        Kit k;
        for (auto& g : game::load_mesh_groups("assets/signs/kit.mesh")) {
            if (g.name.size() > 2 && g.name[0] == 'a' && g.name[1] == '.') {
                const int c = std::atoi(g.name.c_str() + 2);
                float w = 0.0f;
                for (const auto& v : g.mesh.verts) w = std::max(w, v.p.x);
                if (c >= 0 && c < 128) k.adv[c] = w;
                continue;
            }
            std::vector<glm::vec2>& t = k.part[g.name];
            for (uint32_t i : g.mesh.idx) t.push_back(glm::vec2(g.mesh.verts[i].p.x, g.mesh.verts[i].p.y));
        }
        k.ok = !k.part.empty();
        return k;
    }();
    return K;
}
inline float text_width(const std::string& s) {
    const Kit& K = kit();
    float w = 0.0f;
    for (unsigned char c : s) w += c < 128 ? K.adv[c] : 0.6f;
    return w;
}

// Where a sign's parts go: the meshes, and the sign's frame in the world.
struct Pen {
    game::LevelMesh* m = nullptr;          // kCols of them
    glm::vec3 o{0.0f}, right{1.0f, 0.0f, 0.0f}, face{0.0f, 0.0f, 1.0f};
    glm::vec3 at(glm::vec2 p, float layer) const { return o + right * p.x + glm::vec3(0.0f, p.y, 0.0f) + face * (0.012f + 0.004f * layer); }
    void tri(int col, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 n) const {
        game::LevelMesh& q = m[col];
        const uint32_t base = uint32_t(q.verts.size());
        for (const glm::vec3& p : { a, b, c }) { q.verts.push_back({ p, n, 0.0f, 0.0f }); q.bmin = glm::min(q.bmin, p); q.bmax = glm::max(q.bmax, p); }
        if (glm::dot(glm::cross(b - a, c - a), n) < 0.0f) q.idx.insert(q.idx.end(), { base, base + 2, base + 1 });
        else q.idx.insert(q.idx.end(), { base, base + 1, base + 2 });
    }
    void quad(int col, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n) const { tri(col, a, b, c, n); tri(col, a, c, d, n); }
    // a kit part: scaled (sx, sy - a negative sx mirrors it), turned (degrees, anticlockwise), its middle at c
    void part(const char* name, int col, glm::vec2 c, float sx, float sy, float rot, float layer) const {
        const auto it = kit().part.find(name);
        if (it == kit().part.end()) return;
        const float cs = std::cos(glm::radians(rot)), sn = std::sin(glm::radians(rot));
        const std::vector<glm::vec2>& t = it->second;
        for (size_t i = 0; i + 2 < t.size(); i += 3) {
            glm::vec3 p[3];
            for (int k = 0; k < 3; ++k) { const glm::vec2 q(t[i + size_t(k)].x * sx, t[i + size_t(k)].y * sy); p[k] = at(c + glm::vec2(q.x * cs - q.y * sn, q.x * sn + q.y * cs), layer); }
            tri(col, p[0], p[1], p[2], face);
        }
    }
    // text: capital height h, its base line at y; align 0 from x, 0.5 centred on x, 1 ending at x
    void text(const std::string& s, int col, float x, float y, float h, float align, float layer) const {
        float pen = x - align * text_width(s) * h;
        for (unsigned char c : s) {
            if (c >= 128) { pen += 0.6f * h; continue; }
            if (c != ' ') { const std::string nm = "c." + std::to_string(int(c)); part(nm.c_str(), col, glm::vec2(pen, y), h, h, 0.0f, layer); }
            pen += kit().adv[c] * h;
        }
    }
    // a rectangle with rounded corners
    void rrect(int col, float x0, float y0, float x1, float y1, float r, float layer) const {
        r = std::min(r, 0.5f * std::min(x1 - x0, y1 - y0));
        std::vector<glm::vec2> p;
        const glm::vec2 cc[4] = { { x1 - r, y0 + r }, { x1 - r, y1 - r }, { x0 + r, y1 - r }, { x0 + r, y0 + r } };
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i <= 4; ++i) { const float a = glm::radians(-90.0f + 90.0f * float(c) + 22.5f * float(i)); p.push_back(cc[c] + r * glm::vec2(std::cos(a), std::sin(a))); }
        const glm::vec2 mid(0.5f * (x0 + x1), 0.5f * (y0 + y1));
        for (size_t i = 0; i < p.size(); ++i) tri(col, at(mid, layer), at(p[i], layer), at(p[(i + 1) % p.size()], layer), face);
    }
    // a board: a border and a ground inside it; its back (bare sheet)
    void board(int border, int ground, float x0, float y0, float x1, float y1, float edge, float r) const {
        rrect(border, x0, y0, x1, y1, r, 0.0f);
        rrect(ground, x0 + edge, y0 + edge, x1 - edge, y1 - edge, std::max(r - edge, 0.005f), 1.0f);
        const glm::vec3 b = -face * 0.014f;
        quad(Steel, at({ x1, y0 }, 0.0f) + b, at({ x0, y0 }, 0.0f) + b, at({ x0, y1 }, 0.0f) + b, at({ x1, y1 }, 0.0f) + b, -face);
    }
    // a round post behind the plane, from under the ground (y0) up to y1
    void post(float x, float y0, float y1, float r) const {
        const glm::vec3 c = o + right * x - face * (r + 0.004f);
        for (int i = 0; i < 8; ++i) {
            const float a0 = 0.785398f * float(i), a1 = 0.785398f * float(i + 1);
            const glm::vec3 n0 = right * std::cos(a0) + face * std::sin(a0), n1 = right * std::cos(a1) + face * std::sin(a1);
            const glm::vec3 lo(0.0f, y0, 0.0f), hi(0.0f, y1, 0.0f);
            game::LevelMesh& q = m[Steel];
            const uint32_t base = uint32_t(q.verts.size());
            const glm::vec3 P[4] = { c + n0 * r + lo, c + n1 * r + lo, c + n1 * r + hi, c + n0 * r + hi }, Nn[4] = { n0, n1, n1, n0 };
            for (int k = 0; k < 4; ++k) { q.verts.push_back({ P[k], Nn[k], 0.0f, 0.0f }); q.bmin = glm::min(q.bmin, P[k]); q.bmax = glm::max(q.bmax, P[k]); }
            if (glm::dot(glm::cross(P[1] - P[0], P[2] - P[0]), n0 + n1) < 0.0f) q.idx.insert(q.idx.end(), { base, base + 2, base + 1, base, base + 3, base + 2 });
            else q.idx.insert(q.idx.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
        }
    }
};

// What a sign measures: for its posts (their colliders too) and its place.
struct Layout {
    float w = 0.9f, h = 0.9f;        // the board or plate
    float y0 = 1.8f;                 // its lower edge over the road's surface
    float cap = 0.3f;                // the lettering's capital height
    int   posts = 1; float post_x[2] = { 0.0f, 0.0f };
    float col_text = 0.0f, col_dist = 0.0f;      // a board's columns: the widest text, the widest distance
    float plate_w = 0.0f, plate_h = 0.0f;        // the plate under it
};
inline bool is_triangle(road_signs::Kind k) {
    using K = road_signs::Kind;
    return k == K::BendLeft || k == K::BendRight || k == K::Rocks || k == K::Aircraft || k == K::Unpaved || k == K::Checkpoint || k == K::Warning || k == K::GiveWay;
}
inline Layout layout(const road_signs::Sign& s) {
    using K = road_signs::Kind;
    Layout L;
    const bool major = s.k > 0.8f;
    const float S = major ? 1.0f : 0.72f;
    L.cap = major ? 0.34f : 0.24f;       // (0.30 / 0.20 until signs round 2: a fingerpost's name broke up at 30 m)
    if (road_signs::is_board(s.kind) && s.kind != K::Services) {
        if (s.kind == K::Place) L.cap *= 1.25f;
        bool arrows = false;
        for (size_t i = 0; i < s.rows.size(); ++i) {
            const float c = (s.kind == K::Restricted && i > 0) ? 0.62f * L.cap : L.cap;
            L.col_text = std::max(L.col_text, text_width(s.rows[i].text) * c);
            L.col_dist = std::max(L.col_dist, text_width(s.rows[i].dist) * L.cap);
            arrows = arrows || s.rows[i].arrow != 0;
        }
        L.w = 1.4f * L.cap + (arrows ? 1.7f * L.cap : 0.0f) + L.col_text + (L.col_dist > 0.0f ? 1.1f * L.cap + L.col_dist : 0.0f);
        L.h = 1.3f * L.cap + 1.75f * L.cap * float(std::max<size_t>(s.rows.size(), 1)) - 0.75f * L.cap;
        if (s.kind == K::Restricted) L.h = 1.4f * L.cap + L.cap + 1.25f * L.cap * float(s.rows.size() > 1 ? s.rows.size() - 1 : 0);
        L.y0 = s.kind == K::Turn ? (major ? 1.25f : 1.15f) : (major ? 1.9f : 1.6f);
    } else if (s.kind == K::Services) {
        L.cap = 0.26f * S;
        const float tw = s.rows.empty() ? 0.0f : text_width(s.rows[0].text) * L.cap;
        L.w = std::max(2.3f * S, tw + 0.5f * S); L.h = 1.75f * S; L.y0 = major ? 1.9f : 1.6f;
    } else {
        const float d = (is_triangle(s.kind) ? 1.10f : s.kind == K::Speed || s.kind == K::Stop ? 0.90f : 0.80f) * S;
        L.w = d; L.h = is_triangle(s.kind) ? d * 0.866f : d;
        L.y0 = (major ? 2.0f : 1.75f);
        if (!s.plate.empty()) {
            L.cap = 0.21f * S;           // (0.15 until signs round 2: "60 km/h" under a bend sign could not be read from the lane)
            L.plate_w = text_width(s.plate) * L.cap + 0.24f * S; L.plate_h = L.cap + 0.20f * S;
            L.y0 += 0.15f;
        }
    }
    if (L.w > 1.7f) { L.posts = 2; L.post_x[0] = -0.5f * L.w + 0.32f; L.post_x[1] = 0.5f * L.w - 0.32f; }
    return L;
}

// The sign into the meshes. `o`: on the road's surface level under its middle; `ground`: how far
// under `o` the ground lies at each post (the posts go down into it).
inline void build(const road_signs::Sign& s, const Layout& L, glm::vec3 o, glm::vec3 face, glm::vec3 right, const float ground[2], game::LevelMesh* meshes) {
    using K = road_signs::Kind;
    Pen P; P.m = meshes; P.o = o; P.face = face; P.right = right;
    const bool major = s.k > 0.8f;
    const float S = major ? 1.0f : 0.72f;
    const float top = L.y0 + L.h + (L.plate_h > 0.0f ? 0.0f : 0.0f);
    for (int i = 0; i < L.posts; ++i) P.post(L.post_x[i], -ground[i] - 0.6f, top - 0.04f, L.posts == 2 ? 0.055f : 0.04f);
    const float cy = L.y0 + 0.5f * L.h;
    auto arrow = [&](int a, glm::vec2 c, float size, int col, float layer) { P.part("p.arrow", col, c, size, size, a == 2 ? 90.0f : a == 3 ? -90.0f : 0.0f, layer); };
    if (road_signs::is_board(s.kind) && s.kind != K::Services) {
        int border = White, ground_c = Blue, ink = White;
        if (s.kind == K::Confirm) ground_c = Green;
        else if (s.kind == K::Place || s.kind == K::Turn || (s.kind == K::Direction && !major)) { border = Black; ground_c = White; ink = Black; }
        else if (s.kind == K::Restricted) { border = Red; ground_c = White; ink = Black; }
        const float x0 = -0.5f * L.w, x1 = 0.5f * L.w, c = L.cap;
        P.board(border, ground_c, x0, L.y0, x1, L.y0 + L.h, (s.kind == K::Restricted ? 0.28f : 0.16f) * c, 0.5f * c);
        bool arrows = false;
        for (const road_signs::Row& r : s.rows) arrows = arrows || r.arrow != 0;
        float y = L.y0 + L.h - 0.65f * c;
        for (size_t i = 0; i < s.rows.size(); ++i) {
            const road_signs::Row& r = s.rows[i];
            if (s.kind == K::Restricted) {
                const float rc = i == 0 ? c : 0.62f * c;
                y -= rc;
                P.text(r.text, i == 0 ? Red : Black, 0.0f, y, rc, 0.5f, 2.0f);
                y -= i == 0 ? 0.62f * c : 0.63f * c;
                continue;
            }
            y -= c;
            float x = x0 + 0.7f * c;
            if (arrows) { if (r.arrow) arrow(r.arrow, glm::vec2(x + 0.6f * c, y + 0.5f * c), 1.15f * c, ink, 2.0f); x += 1.7f * c; }
            P.text(r.text, ink, x, y, c, 0.0f, 2.0f);
            if (!r.dist.empty()) P.text(r.dist, ink, x1 - 0.7f * c, y, c, 1.0f, 2.0f);
            y -= 0.75f * c;
        }
        return;
    }
    if (s.kind == K::Services) {
        const float x0 = -0.5f * L.w, x1 = 0.5f * L.w, q = 0.78f * S;
        P.board(White, Blue, x0, L.y0, x1, L.y0 + L.h, 0.04f * S, 0.08f * S);
        const float py = L.y0 + L.h - 0.14f * S - 0.5f * q;
        for (int i = 0; i < 2; ++i) {
            const float px = (i ? 0.5f : -0.5f) * (q + 0.16f * S);
            P.rrect(White, px - 0.5f * q, py - 0.5f * q, px + 0.5f * q, py + 0.5f * q, 0.05f * S, 2.0f);
            if (i == 0) { P.part("p.fuel", Black, { px, py }, 0.78f * q, 0.78f * q, 0.0f, 3.0f); P.part("p.fuel_w", White, { px, py }, 0.78f * q, 0.78f * q, 0.0f, 4.0f); }
            else P.part("p.food", Black, { px, py }, 0.78f * q, 0.78f * q, 0.0f, 3.0f);
        }
        if (!s.rows.empty()) P.text(s.rows[0].text, White, 0.0f, L.y0 + 0.20f * S, L.cap, 0.5f, 2.0f);
        return;
    }
    // ---- a plate on one post
    const float d = L.w;
    const glm::vec2 c(0.0f, cy);
    const glm::vec3 back = -face * 0.014f;
    if (is_triangle(s.kind)) {
        const bool give = s.kind == K::GiveWay;
        const glm::vec2 ct(0.0f, L.y0 + (give ? 0.577f : 0.289f) * d);          // (the triangle's own middle: a third of its height up - or down)
        const float rot = give ? 180.0f : 0.0f;
        P.part("p.tri", Red, ct, d, d, rot, 0.0f);
        P.part("p.tri", White, ct, 0.72f * d, 0.72f * d, rot, 1.0f);
        { const Pen B{ P.m, P.o + back, -P.right, -P.face }; B.part("p.tri", Steel, glm::vec2(-ct.x, ct.y), d, d, rot, 0.0f); }
        const glm::vec2 pc = ct + glm::vec2(0.0f, -0.035f * d);
        const float ps = 0.40f * d;
        switch (s.kind) {
        case K::BendRight: P.part("p.bend", Black, pc, ps, ps, 0.0f, 2.0f); break;
        case K::BendLeft:  P.part("p.bend", Black, pc, -ps, ps, 0.0f, 2.0f); break;
        case K::Rocks:     P.part("p.rocks", Black, pc, ps, ps, 0.0f, 2.0f); break;
        case K::Aircraft:  P.part("p.plane", Black, pc, ps, ps, 35.0f, 2.0f); break;
        case K::Checkpoint: P.part("p.barrier", Black, pc, ps, ps, 0.0f, 2.0f); P.part("p.barrier_s", Red, pc, ps, ps, 0.0f, 3.0f); break;
        case K::GiveWay: break;
        default:           P.part("p.excl", Black, pc, ps, ps, 0.0f, 2.0f); break;
        }
    } else if (s.kind == K::Speed) {
        P.part("p.disc", Red, c, d, d, 0.0f, 0.0f);
        P.part("p.disc", White, c, 0.76f * d, 0.76f * d, 0.0f, 1.0f);
        { const Pen B{ P.m, P.o + back, -P.right, -P.face }; B.part("p.disc", Steel, c, d, d, 0.0f, 0.0f); }
        const std::string n = std::to_string(s.value);
        const float h = (n.size() > 2 ? 0.27f : 0.34f) * d;
        P.text(n, Black, 0.0f, cy - 0.5f * h, h, 0.5f, 2.0f);
    } else if (s.kind == K::Stop) {
        P.part("p.oct", White, c, d, d, 0.0f, 0.0f);
        P.part("p.oct", Red, c, 0.93f * d, 0.93f * d, 0.0f, 1.0f);
        { const Pen B{ P.m, P.o + back, -P.right, -P.face }; B.part("p.oct", Steel, c, d, d, 0.0f, 0.0f); }
        P.text("STOP", White, 0.0f, cy - 0.125f * d, 0.25f * d, 0.5f, 2.0f);
    } else {
        P.board(White, Blue, -0.5f * d, L.y0, 0.5f * d, L.y0 + d, 0.035f * d, 0.08f * d);
        switch (s.kind) {
        case K::Parking:  P.text("P", White, 0.0f, cy - 0.29f * d, 0.58f * d, 0.5f, 2.0f); break;
        case K::Hospital: P.text("H", White, 0.0f, cy - 0.29f * d, 0.58f * d, 0.5f, 2.0f); break;
        case K::DeadEnd:  P.part("p.dead_stem", White, c, 0.9f * d, 0.9f * d, 0.0f, 2.0f); P.part("p.dead_bar", Red, c, 0.9f * d, 0.9f * d, 0.0f, 2.0f); break;
        case K::Bus:
            P.rrect(White, -0.36f * d, cy - 0.30f * d, 0.36f * d, cy + 0.30f * d, 0.05f * d, 2.0f);
            P.part("p.bus", Black, c, 0.62f * d, 0.62f * d, 0.0f, 3.0f); P.part("p.bus_w", White, c, 0.62f * d, 0.62f * d, 0.0f, 4.0f);
            break;
        default: P.part("p.excl", White, c, 0.6f * d, 0.6f * d, 0.0f, 2.0f); break;
        }
    }
    if (L.plate_h > 0.0f) {
        const float y1 = L.y0 - 0.06f, y0 = y1 - L.plate_h;
        P.board(Black, White, -0.5f * L.plate_w, y0, 0.5f * L.plate_w, y1, 0.02f, 0.03f);
        P.text(s.plate, Black, 0.0f, y0 + 0.5f * (L.plate_h - L.cap), L.cap, 0.5f, 2.0f);
    }
}

}  // namespace vibe::sign_kit
