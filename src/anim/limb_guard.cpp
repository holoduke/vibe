// Limbs never inside a body or what it touches: limb_guard.h says what and why.
#include "anim/limb_guard.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace vibe::anim::limb {

Shape capsule(glm::vec3 a, glm::vec3 b, float r) {
    Shape s;
    s.c = (a + b) * 0.5f;
    const glm::vec3 d = b - a;
    const float l = glm::length(d);
    const glm::vec3 y = l > 1e-6f ? d / l : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 x = std::abs(y.x) < 0.9f ? glm::normalize(glm::cross(y, glm::vec3(0.0f, 0.0f, 1.0f))) * -1.0f : glm::normalize(glm::cross(y, glm::vec3(0.0f, 1.0f, 0.0f)));
    s.u[0] = x; s.u[1] = y; s.u[2] = glm::cross(x, y);
    s.h[0] = 0.0f; s.h[1] = l * 0.5f; s.h[2] = 0.0f;
    s.r = r;
    return s;
}

Shape box(glm::vec3 c, glm::vec3 half, const glm::mat3& axes, float r) {
    Shape s;
    s.c = c;
    for (int i = 0; i < 3; ++i) { s.u[i] = glm::normalize(axes[i]); s.h[i] = std::max(half[i], 0.0f); }
    s.r = r;
    return s;
}

float distance(const Shape& s, glm::vec3 p, glm::vec3& dir) {
    const glm::vec3 d = p - s.c;
    float q[3];
    glm::vec3 cl = s.c;
    for (int i = 0; i < 3; ++i) {
        q[i] = glm::dot(d, s.u[i]);
        cl += s.u[i] * std::clamp(q[i], -s.h[i], s.h[i]);
    }
    const glm::vec3 v = p - cl;
    const float l2 = glm::dot(v, v);
    if (l2 > 1e-12f) {
        const float l = std::sqrt(l2);
        dir = v / l;
        return l - s.r;
    }
    // inside the core box: out through its nearest face
    int best = -1;
    float m = 1e9f;
    for (int i = 0; i < 3; ++i)
        if (s.h[i] > 0.0f && s.h[i] - std::abs(q[i]) < m) { m = s.h[i] - std::abs(q[i]); best = i; }
    if (best < 0) { dir = glm::vec3(0.0f, 1.0f, 0.0f); return -s.r; }
    dir = s.u[best] * (q[best] >= 0.0f ? 1.0f : -1.0f);
    return -m - s.r;
}

float top_distance(const Shape& s, glm::vec3 p, float r, glm::vec3& dir) {
    const glm::vec3 d = p - s.c;
    const float q0 = glm::dot(d, s.u[0]), q1 = glm::dot(d, s.u[1]), q2 = glm::dot(d, s.u[2]);
    const float ox = std::max(std::abs(q0) - s.h[0], 0.0f), oz = std::max(std::abs(q2) - s.h[2], 0.0f);
    const float R = std::max(r + s.r, 1e-4f), o2 = (ox * ox + oz * oz) / (R * R);
    dir = s.u[1];
    if (o2 >= 1.0f) return R;                                        // (beside it)
    const float under = s.h[1] - q1;                                 // (the point's depth under the top face)
    const float need = (under + R) * std::sqrt(1.0f - o2);           // (to lie on it; less over its edge, none beside it)
    if (need <= 0.0f) return -need;
    // (how far under the board's own UNDERSIDE: a hand under a table is in the lap)
    const float k = std::clamp((under - 2.0f * s.h[1] - kTopFull) / (kTopNone - kTopFull), 0.0f, 1.0f);
    return -need * (1.0f - k * k * (3.0f - 2.0f * k));
}

void ease_correction(std::span<const glm::mat3> R_in, std::span<const glm::vec3> P_in, std::span<glm::mat3> R, std::span<glm::vec3> P,
                     std::span<const int> parents, Eased& e, float alpha) {
    const size_t n = std::min({ R_in.size(), P_in.size(), R.size(), P.size(), parents.size() });
    if (n == 0) return;
    const glm::vec3 shift = P[0] - P_in[0];
    if (!e.have || e.dq.size() != n) {                               // (the first pose: as the guard has it)
        e.dq.resize(n);
        for (size_t j = 0; j < n; ++j) e.dq[j] = glm::normalize(glm::quat_cast(R[j] * glm::transpose(R_in[j])));
        e.shift = shift;
        e.have = true;
        return;
    }
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    e.shift = glm::mix(e.shift, shift, alpha);
    for (size_t j = 0; j < n; ++j) {
        glm::quat now = glm::normalize(glm::quat_cast(R[j] * glm::transpose(R_in[j])));
        if (glm::dot(now, e.dq[j]) < 0.0f) now = -now;
        e.dq[j] = glm::normalize(glm::slerp(e.dq[j], now, alpha));
    }
    // the pose again, from the eased turns: every bone carried by its parent's (rigid, as the guard's own pose is)
    for (size_t j = 0; j < n; ++j) {
        const int p = parents[j];
        R[j] = glm::mat3_cast(e.dq[j]) * R_in[j];
        P[j] = p >= 0 && size_t(p) < j ? P[size_t(p)] + glm::mat3_cast(e.dq[size_t(p)]) * (P_in[j] - P_in[size_t(p)]) : P_in[j] + e.shift;
    }
}

// ---------------------------------------------------------------------------------------------- the spec

static bool group_of(std::string_view w, Group& g) {
    if (w == "trunk") g = Group::Trunk; else if (w == "head") g = Group::Head;
    else if (w == "arm_l") g = Group::ArmL; else if (w == "arm_r") g = Group::ArmR;
    else if (w == "leg_l") g = Group::LegL; else if (w == "leg_r") g = Group::LegR;
    else return false;
    return true;
}

bool parse_spec(std::string_view text, BodySpec& out, std::string* why) {
    out = BodySpec{};
    std::istringstream in{std::string(text)};
    std::string line;
    int no = 0;
    auto fail = [&](const std::string& s) { if (why) *why = "line " + std::to_string(no) + ": " + s; return false; };
    while (std::getline(in, line)) {
        ++no;
        if (const size_t h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string w;
        if (!(ls >> w)) continue;
        if (w == "inside") { if (!(ls >> out.inside) || out.inside <= 0.3f || out.inside > 1.2f) return fail("inside: a share 0.3 .. 1.2"); }
        else if (w == "part") {
            PartSpec p;
            std::string kind, grp;
            if (!(ls >> p.name >> kind >> grp >> p.from >> p.to)) return fail("part <name> capsule|slab <group> <from> <to|-> <bone>...");
            if (kind != "capsule" && kind != "slab") return fail("part kind: capsule or slab");
            p.slab = kind == "slab";
            if (!group_of(grp, p.group)) return fail("unknown group " + grp);
            if (p.to == "-") p.to.clear();
            for (std::string b; ls >> b;) p.bones.push_back(b);
            if (p.bones.empty()) return fail("part " + p.name + " has no bones");
            out.parts.push_back(std::move(p));
        } else if (w == "arm" || w == "leg") {
            ChainSpec c;
            std::string side;
            c.leg = w == "leg";
            if (!(ls >> side >> c.part[0] >> c.part[1] >> c.part[2] >> c.joint[0] >> c.joint[1] >> c.joint[2])) return fail(w + " <L|R> <3 parts> <3 joints>");
            if (side != "L" && side != "R") return fail("side: L or R");
            c.group = c.leg ? (side == "L" ? Group::LegL : Group::LegR) : (side == "L" ? Group::ArmL : Group::ArmR);
            out.chains.push_back(std::move(c));
        } else if (w == "ignore") {
            std::string grp, part;
            Group g;
            if (!(ls >> grp >> part) || !group_of(grp, g)) return fail("ignore <group> <part>");
            out.ignore.push_back({ g, part });
        } else return fail("unknown word " + w);
    }
    if (out.parts.empty() || out.chains.empty()) { no = 0; return fail("no parts or no limbs"); }
    if (int(out.parts.size()) > kMaxParts || int(out.chains.size()) > kMaxChains) { no = 0; return fail("too many parts or limbs"); }
    return true;
}

// ---------------------------------------------------------------------------------------------- the fit

static float percentile(std::vector<float>& v, float q) {
    if (v.empty()) return 0.0f;
    const size_t k = std::min(v.size() - 1, size_t(q * float(v.size() - 1) + 0.5f));
    std::nth_element(v.begin(), v.begin() + ptrdiff_t(k), v.end());
    return v[k];
}

bool fit_body(const BodySpec& spec, std::span<const MeshView> meshes, const Skeleton& skel, Body& out, std::string* why) {
    out = Body{};
    const int nj = int(skel.names.size());
    auto fail = [&](const std::string& s) { if (why) *why = s; out.ok = false; return false; };
    auto joint = [&](const std::string& n) { for (int i = 0; i < nj; ++i) if (skel.names[size_t(i)] == n) return i; return -1; };
    out.joints = nj;
    out.parts = int(spec.parts.size());
    std::vector<float> a, b, c;
    for (int pi = 0; pi < out.parts; ++pi) {
        const PartSpec& ps = spec.parts[size_t(pi)];
        std::vector<char> mine(size_t(nj), 0);
        for (const std::string& bn : ps.bones) {
            const int j = joint(bn);
            if (j < 0) return fail("part " + ps.name + ": no bone " + bn);
            mine[size_t(j)] = 1;
        }
        const int j0 = joint(ps.from);
        if (j0 < 0) return fail("part " + ps.name + ": no joint " + ps.from);
        float ext = 1.0f;          // ("Name*1.6": the point 1.6 times as far from `from` as that joint)
        std::string to = ps.to;
        if (const size_t st = to.find('*'); st != std::string::npos) { ext = std::stof(to.substr(st + 1)); to.resize(st); }
        const glm::vec3 pa = skel.head[size_t(j0)];
        glm::vec3 pb;
        if (to.empty()) pb = skel.tail[size_t(j0)];
        else {
            const int j1 = joint(to);
            if (j1 < 0) return fail("part " + ps.name + ": no joint " + to);
            pb = skel.head[size_t(j1)];
        }
        pb = pa + (pb - pa) * ext;
        out.bone[pi] = joint(ps.bones[0]);
        out.group[pi] = ps.group;
        out.slab[pi] = ps.slab;
        const glm::vec3 ax = pb - pa;
        const float len = glm::length(ax);
        if (len < 1e-4f) return fail("part " + ps.name + ": no length");
        const glm::vec3 y = ax / len;
        // (the slab's width across the body: the model's x made square to the core)
        glm::vec3 x = glm::vec3(1.0f, 0.0f, 0.0f) - y * y.x;
        x = glm::dot(x, x) > 1e-6f ? glm::normalize(x) : glm::vec3(0.0f, 0.0f, 1.0f);
        const glm::vec3 z = glm::cross(x, y);
        a.clear(); b.clear(); c.clear();
        for (const MeshView& m : meshes)
            for (size_t v = 0; v < m.pos.size() && v < m.bone.size(); ++v) {
                if (m.bone[v] >= nj || !mine[m.bone[v]]) continue;
                const glm::vec3 d = m.pos[v] - pa;
                const float t = glm::dot(d, y) / len;
                if (ps.slab ? (t < -0.15f || t > 1.15f) : (t < 0.15f || t > 0.85f)) continue;
                if (ps.slab) { a.push_back(glm::dot(d, x)); b.push_back(glm::dot(d, z)); }
                else a.push_back(glm::length(d - y * glm::dot(d, y)));
            }
        if (a.size() < 12) return fail("part " + ps.name + ": " + std::to_string(a.size()) + " vertices - too few to measure");
        if (!ps.slab) {
            const float r = percentile(a, 0.5f) * spec.inside;
            const float in = std::min(r, len * 0.45f);          // (the core shortened by the radius: the ends round off AT the joints)
            out.rest[pi] = capsule(pa + y * in, pb - y * in, r);
        } else {
            const float x0 = percentile(a, 0.06f), x1 = percentile(a, 0.94f);
            const float z0 = percentile(b, 0.06f), z1 = percentile(b, 0.94f);
            const float r = 0.5f * (z1 - z0) * spec.inside;
            const float hx = std::max(0.5f * (x1 - x0) * spec.inside - r, 0.0f);
            Shape s;
            s.c = pa + y * (len * 0.5f) + x * (0.5f * (x0 + x1)) + z * (0.5f * (z0 + z1));
            s.u[0] = x; s.u[1] = y; s.u[2] = z;
            s.h[0] = hx; s.h[1] = std::max(len * 0.5f - r * 0.5f, 0.0f); s.h[2] = 0.0f;
            s.r = r;
            out.rest[pi] = s;
        }
    }
    auto part = [&](const std::string& n) { for (int i = 0; i < out.parts; ++i) if (spec.parts[size_t(i)].name == n) return i; return -1; };
    out.chains = int(spec.chains.size());
    for (int ci = 0; ci < out.chains; ++ci) {
        const ChainSpec& cs = spec.chains[size_t(ci)];
        Body::Chain& ch = out.chain[ci];
        ch.leg = cs.leg; ch.group = cs.group;
        for (int k = 0; k < 3; ++k) {
            ch.part[k] = part(cs.part[k]);
            ch.joint[k] = joint(cs.joint[k]);
            if (ch.part[k] < 0) return fail("limb: no part " + cs.part[k]);
            if (ch.joint[k] < 0) return fail("limb: no joint " + cs.joint[k]);
            std::vector<char> in(size_t(nj), 0);
            in[size_t(ch.joint[k])] = 1;
            ch.below[k].push_back(ch.joint[k]);
            for (int j = ch.joint[k] + 1; j < nj; ++j) {
                const int p = skel.parents[size_t(j)];
                if (p >= 0 && in[size_t(p)]) { in[size_t(j)] = 1; ch.below[k].push_back(j); }
            }
            ch.ignore |= 1u << ch.part[k];
        }
        if (skel.parents[size_t(ch.joint[1])] < 0) return fail("limb: a middle joint without a parent");
        for (const auto& [g, pn] : spec.ignore)
            if (g == cs.group) { const int p = part(pn); if (p < 0) return fail("ignore: no part " + pn); ch.ignore |= 1u << p; }
    }
    out.rest_head.assign(skel.head.begin(), skel.head.end());
    out.ok = true;
    return true;
}

// ---------------------------------------------------------------------------------------------- the guard

namespace {

Shape posed(const Body& body, int i, std::span<const glm::mat3> R, std::span<const glm::vec3> P) {
    const int b = body.bone[i];
    Shape s = body.rest[i];
    const glm::mat3& M = R[size_t(b)];
    s.c = M * (s.c - body.rest_head[size_t(b)]) + P[size_t(b)];
    for (glm::vec3& u : s.u) u = M * u;
    return s;
}

// The core segment of a capsule part (its ends).
void ends(const Shape& s, glm::vec3& a, glm::vec3& b) { a = s.c - s.u[1] * s.h[1]; b = s.c + s.u[1] * s.h[1]; }

struct Obst { const Shape* s[kMaxParts + World::kMax]; bool top[kMaxParts + World::kMax]; int n = 0; };

// What a limb must be moved by: its middle joint (from the upper bone and the joint itself) and its end (from
// the lower bone, the joint at its end and the hand / foot), each the sum over the things it is in of the
// deepest push into each, scaled by the lever (a point half way along a bone moves half as far as its end).
struct Push { glm::vec3 mid{0.0f}, end{0.0f}; float deep = 0.0f; int tests = 0; const Shape* in = nullptr; };

Push measure(const Body& body, const Body::Chain& ch, const Shape* parts, const Obst& ob, std::span<const glm::vec3> P) {
    Push r;
    const glm::vec3 S = P[size_t(ch.joint[0])], E = P[size_t(ch.joint[1])], W = P[size_t(ch.joint[2])];
    const float ru = parts[ch.part[0]].r, rl = parts[ch.part[1]].r, re = parts[ch.part[2]].r;
    glm::vec3 ea, eb;
    ends(parts[ch.part[2]], ea, eb);
    // (a point along the lower bone - a forearm, a shin - at t from the middle joint is taken out by moving BOTH: the end by
    //  its depth, the middle joint by min(1, 2 (1 - t)) of it - the bone carried out nearly whole. Until 2026-12-08 the end
    //  alone took it, by depth / t: a forearm lying in the belly near its elbow - crossed arms on a full belly - threw the
    //  wrist up to 3 times as far as it was deep, the hands far out in front.)
    struct Smp { glm::vec3 p; float r, lever; bool end; float t = -1.0f; };
    const Smp smp[9] = {
        { S + (E - S) * 0.55f, ru, 0.55f, false }, { S + (E - S) * 0.8f, ru, 0.8f, false }, { E, rl * 1.1f, 1.0f, false },
        { E + (W - E) * 0.35f, rl, 1.0f, true, 0.35f }, { E + (W - E) * 0.7f, rl, 1.0f, true, 0.7f }, { W, rl * 0.9f, 1.0f, true },
        { ea, re, 1.0f, true }, { (ea + eb) * 0.5f, re, 1.0f, true }, { eb, re, 1.0f, true } };
    (void)body;
    for (int o = 0; o < ob.n; ++o) {
        float dm = 0.0f, de = 0.0f;
        glm::vec3 vm(0.0f), ve(0.0f);
        for (const Smp& s : smp) {
            glm::vec3 dir;
            const float d = ob.top[o] ? top_distance(*ob.s[o], s.p, s.r, dir) : distance(*ob.s[o], s.p, dir) - s.r;
            ++r.tests;
            if (d >= 0.0f) continue;
            if (-d > r.deep) { r.deep = -d; r.in = ob.s[o]; }
            if (s.t >= 0.0f) {
                const float ne = -d, nm = -d * std::min(1.0f, 2.0f * (1.0f - s.t));
                if (ne > de) { de = ne; ve = dir; }
                if (nm > dm) { dm = nm; vm = dir; }
                continue;
            }
            const float need = -d / std::max(s.lever, 0.35f);
            if (s.end) { if (need > de) { de = need; ve = dir; } }
            else if (need > dm) { dm = need; vm = dir; }
        }
        r.mid += vm * dm;
        r.end += ve * de;
    }
    return r;
}

void turn(std::span<glm::mat3> R, std::span<glm::vec3> P, const std::vector<int>& js, glm::vec3 pivot, const glm::quat& q) {
    const glm::mat3 M = glm::mat3_cast(q);
    for (int j : js) { R[size_t(j)] = M * R[size_t(j)]; P[size_t(j)] = pivot + M * (P[size_t(j)] - pivot); }
}

glm::quat from_to(glm::vec3 a, glm::vec3 b) {
    const float la = glm::length(a), lb = glm::length(b);
    if (la < 1e-6f || lb < 1e-6f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    a /= la; b /= lb;
    const float c = glm::dot(a, b);
    if (c > 0.999999f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (c < -0.9999f) {
        glm::vec3 ax = glm::cross(a, glm::vec3(1.0f, 0.0f, 0.0f));
        if (glm::dot(ax, ax) < 1e-4f) ax = glm::cross(a, glm::vec3(0.0f, 1.0f, 0.0f));
        return glm::angleAxis(3.14159265f, glm::normalize(ax));
    }
    const glm::vec3 v = glm::cross(a, b);
    return glm::normalize(glm::quat(1.0f + c, v.x, v.y, v.z));
}

glm::vec3 cap(glm::vec3 v, float m) { const float l = glm::length(v); return l > m ? v * (m / l) : v; }

// The limb's middle joint out: swung round the root-to-end line (the end stays), or - nearly straight - the limb
// turned at its root. The end's own turn is kept.
void fix_mid(const Body::Chain& ch, std::span<glm::mat3> R, std::span<glm::vec3> P, glm::vec3 push, bool may_move_end) {
    const glm::vec3 S = P[size_t(ch.joint[0])], E = P[size_t(ch.joint[1])], W = P[size_t(ch.joint[2])];
    const glm::vec3 axis = W - S;
    const float L = glm::length(axis);
    if (L < 1e-4f) return;
    const glm::vec3 n = axis / L;
    const glm::vec3 e0 = (E - S) - n * glm::dot(E - S, n);
    glm::quat q;
    if (glm::length(e0) > 0.03f) {
        const glm::vec3 e1 = e0 + (push - n * glm::dot(push, n));
        const float ang = std::atan2(glm::dot(glm::cross(e0, e1), n), glm::dot(e0, e1));
        q = glm::angleAxis(ang, n);
    } else {
        if (!may_move_end) return;
        q = from_to(E - S, E - S + push);
    }
    turn(R, P, ch.below[0], S, q);
    turn(R, P, ch.below[2], P[size_t(ch.joint[2])], glm::inverse(q));
}

// The limb's end moved by `push`: a two-bone fit in the limb's own bend plane; the end's turn is kept.
void fix_end(const Body::Chain& ch, std::span<glm::mat3> R, std::span<glm::vec3> P, glm::vec3 push) {
    const glm::vec3 S = P[size_t(ch.joint[0])], E = P[size_t(ch.joint[1])], W = P[size_t(ch.joint[2])];
    const float a = glm::length(E - S), b = glm::length(W - E);
    if (a < 1e-4f || b < 1e-4f) return;
    const glm::vec3 D = W + push - S;
    const float dl = glm::length(D);
    if (dl < 1e-4f) return;
    const glm::vec3 n = D / dl;
    const float d = std::clamp(dl, std::abs(a - b) + 1e-3f, a + b - 1e-3f);
    glm::vec3 pole = (E - S) - n * glm::dot(E - S, n);
    if (glm::dot(pole, pole) < 1e-10f) return;
    pole = glm::normalize(pole);
    const float ca = std::clamp((a * a + d * d - b * b) / (2.0f * a * d), -1.0f, 1.0f);
    const glm::vec3 E1 = S + n * (a * ca) + pole * (a * std::sqrt(1.0f - ca * ca));
    const glm::quat q1 = from_to(E - S, E1 - S);
    turn(R, P, ch.below[0], S, q1);
    const glm::vec3 Wn = P[size_t(ch.joint[2])], Et = P[size_t(ch.joint[1])];
    const glm::quat q2 = from_to(Wn - Et, S + n * d - Et);
    turn(R, P, ch.below[1], Et, q2);
    turn(R, P, ch.below[2], P[size_t(ch.joint[2])], glm::inverse(q2 * q1));
}

void pose_parts(const Body& body, std::span<const glm::mat3> R, std::span<const glm::vec3> P, Shape* out) {
    for (int i = 0; i < body.parts; ++i) out[i] = posed(body, i, R, P);
}

Obst obstacles(const Body& body, const Body::Chain& ch, const Shape* parts, const World& w) {
    Obst ob;
    for (int i = 0; i < body.parts; ++i) if (!(ch.ignore & (1u << i))) { ob.top[ob.n] = false; ob.s[ob.n++] = &parts[i]; }
    const uint8_t want = ch.leg ? kLegs : kArms;
    static const bool kNoTop = std::getenv("VIBE_NO_TABLE_TOP") != nullptr;      // VIBE_NO_TABLE_TOP=1: a table's, counter's or desk's top is a plain box for the arms too - out through its nearest face, the underside included (as before 2026-12-09, to compare)
    for (int i = 0; i < w.n; ++i) if (w.touch[i] & want) { ob.top[ob.n] = !kNoTop && !ch.leg && (w.touch[i] & kTop); ob.s[ob.n++] = &w.shape[i]; }      // (kTop: an arm only comes up out of it)
    return ob;
}

}  // namespace

void guard_pose(const Body& body, std::span<glm::mat3> R, std::span<glm::vec3> P, const World& world, Stats* stats) {
    if (!body.ok || world.weight <= 0.0f || int(R.size()) < body.joints || int(P.size()) < body.joints) return;
    const float wgt = std::min(world.weight, 1.0f);
    Shape parts[kMaxParts];
    // 1. what carries the body (a seat, a mattress): the trunk and the head out of it, the whole body moved
    {
        pose_parts(body, R, P, parts);
        glm::vec3 lift(0.0f);
        for (int o = 0; o < world.n; ++o) {
            if (!(world.touch[o] & kCarry)) continue;
            float deep = 0.0f;
            glm::vec3 dir(0.0f);
            for (int i = 0; i < body.parts; ++i) {
                if (body.group[i] != Group::Trunk && body.group[i] != Group::Head) continue;
                // (the part's lowest points: the core's ends and middle, at the part's radius)
                glm::vec3 a, b;
                ends(parts[i], a, b);
                for (const glm::vec3& p : { a, b, parts[i].c }) {
                    glm::vec3 dv;
                    const float d = distance(world.shape[o], p, dv) - parts[i].r;
                    if (stats) ++stats->tests;
                    if (d < -deep) { deep = -d; dir = dv; }
                }
            }
            lift += dir * deep;
        }
        lift = cap(lift * wgt, 0.2f);
        if (glm::dot(lift, lift) > 1e-8f) {
            for (int j = 0; j < body.joints; ++j) P[size_t(j)] += lift;
            if (stats) { ++stats->moved; stats->deepest = std::max(stats->deepest, glm::length(lift)); }
        }
    }
    // 2. each limb, the legs first (they make the lap the hands lie on); twice over (one limb moved can be in another)
    // (a third pass where the second still found a limb in deep - 1 .. 2 cm and more: fading in with that depth, so the
    //  pose stays a smooth function; the light corrections of most people never run it)
    float deep_now = 0.0f;      // (the deepest the pass found)
    for (int pass = 0; pass < 3; ++pass) {
        float pw = wgt;
        if (pass == 2) {
            const float k = std::clamp((deep_now - 0.006f) / 0.014f, 0.0f, 1.0f);
            pw *= k * k * (3.0f - 2.0f * k);
            if (pw <= 0.0f) break;
        }
        deep_now = 0.0f;
        for (int leg = 1; leg >= 0; --leg)
            for (int ci = 0; ci < body.chains; ++ci) {
                const Body::Chain& ch = body.chain[ci];
                if (ch.leg != (leg == 1)) continue;
                if (!ch.leg && (world.skip_arms & (ch.group == Group::ArmL ? 1 : 2))) continue;
                pose_parts(body, R, P, parts);
                const Obst ob = obstacles(body, ch, parts, world);
                Push p = measure(body, ch, parts, ob, P);
                if (stats) {
                    stats->tests += p.tests;
                    if (p.deep > stats->deepest) {
                        stats->deepest = p.deep; stats->what_limb = ci;
                        stats->what_in = p.in >= parts && p.in < parts + body.parts ? int(p.in - parts) : p.in ? 100 + int(p.in - world.shape) : -1;
                    }
                }
                deep_now = std::max(deep_now, p.deep);
                if (p.deep <= 0.0f) continue;
                const glm::vec3 mid = cap(p.mid * pw, 0.25f), end = cap(p.end * pw, 0.25f);
                const bool end_free = !ch.leg || world.free_feet;
                if (glm::dot(mid, mid) > 1e-8f) fix_mid(ch, R, P, mid, end_free);
                if (end_free && glm::dot(end, end) > 1e-8f) fix_end(ch, R, P, end);
                if (stats) ++stats->moved;
            }
    }
    // 3. AT REST THE HANDS LIE ON SOMETHING (World::settle; 2026-12-10, the owner: "people on beach chairs are lying, but some
    // have their hands half in the air"). Steps 1 and 2 only take a limb OUT of things; a hand whose place was made for
    // another body's belly, or for a mattress this body was lifted off, was left a hand's breadth over it. An arm named
    // in `settle` is let DOWN (World::down: the way things fall, in the pose's space): its hand - wrist, palm, knuckles -
    // travels that way until the first of them lies on something that is UNDER it (a surface facing up: the body's own
    // belly or thigh, the bed; a hip it merely passes beside does not hold a hand up). Further than kSettleMost over
    // everything it is left alone, fading out from kSettleNear, so the result is a smooth function of the pose.
    if (world.settle && glm::dot(world.down, world.down) > 0.5f) {
        const glm::vec3 down = glm::normalize(world.down);
        for (int ci = 0; ci < body.chains; ++ci) {
            const Body::Chain& ch = body.chain[ci];
            const uint8_t bit = ch.group == Group::ArmL ? 1 : 2;
            if (ch.leg || !(world.settle & bit) || (world.skip_arms & bit)) continue;
            pose_parts(body, R, P, parts);
            const Obst ob = obstacles(body, ch, parts, world);
            glm::vec3 ea, eb;
            ends(parts[ch.part[2]], ea, eb);
            const float rl = parts[ch.part[1]].r, re = parts[ch.part[2]].r;
            const struct { glm::vec3 p; float r; } smp[4] = { { P[size_t(ch.joint[2])], rl * 0.9f }, { ea, re }, { (ea + eb) * 0.5f, re }, { eb, re } };
            float fall = kSettleMost;                              // (how far the hand can come down)
            for (const auto& s : smp) {
                float t = 0.0f;
                for (int it = 0; it < 24 && t < fall; ++it) {      // (sphere tracing: the distances are true ones)
                    float step = fall - t;
                    bool lies = false;
                    for (int o = 0; o < ob.n; ++o) {
                        glm::vec3 dir;
                        const float d = distance(*ob.s[o], s.p + down * t, dir) - s.r;
                        if (stats) ++stats->tests;
                        if (glm::dot(dir, down) > -0.35f) continue;          // (not under it)
                        if (d <= 1e-3f) { lies = true; break; }
                        step = std::min(step, d);
                    }
                    if (lies) break;
                    t += step;
                }
                fall = std::min(fall, t);
            }
            if (fall <= 1e-3f || fall >= kSettleMost) continue;
            const float k = std::clamp((kSettleMost - fall) / (kSettleMost - kSettleNear), 0.0f, 1.0f);
            fix_end(ch, R, P, down * (fall * k * k * (3.0f - 2.0f * k) * wgt));
            if (stats) ++stats->moved;
        }
    }
}

float deepest(const Body& body, std::span<const glm::mat3> R, std::span<const glm::vec3> P, const World& world) {
    if (!body.ok) return 0.0f;
    Shape parts[kMaxParts];
    pose_parts(body, R, P, parts);
    float d = 0.0f;
    for (int ci = 0; ci < body.chains; ++ci) {
        const Obst ob = obstacles(body, body.chain[ci], parts, world);
        d = std::max(d, measure(body, body.chain[ci], parts, ob, P).deep);
    }
    return d;
}

}  // namespace vibe::anim::limb
