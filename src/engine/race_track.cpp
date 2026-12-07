#include "engine/race_track.h"

#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>

namespace vibe::race_track {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kPavedK = 5.5f;          // (highway.h kPaved: the firm part's half-width in a road's own measure)
constexpr float kGridCell = 32.0f;       // nearest(): the line's segments by cell
constexpr float kGridReach = 64.0f;      // ... every cell a segment comes within this of (the most `reach` answered)

float sstep(float a, float b, float x) {
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// metres from a to b round a loop of length L (-L/2 .. L/2)
float wrap_d(float a, float b, float L) {
    float d = std::fmod(b - a, L);
    if (d > 0.5f * L) d -= L;
    if (d < -0.5f * L) d += L;
    return d;
}
// how far s lies inside [a, b] (the loop's metres; a stretch may run over the start), ramped in and out over r:
// 0 outside, 1 inside by r
float inside(float s, float a, float b, float r, float L) {
    const float len = std::fmod(b - a + 2.0f * L, L);
    const float x = std::fmod(s - a + 2.0f * L, L);
    if (x > len + r && x < L - r) return 0.0f;
    const float xs = x > len + r ? x - L : x;           // (just before a: negative)
    return sstep(-r, 0.0f, xs) * (1.0f - sstep(len, len + r, xs));
}
glm::vec3 catmull(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3, float t) {
    const float t2 = t * t, t3 = t2 * t;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
}

}  // namespace

float half_width(const Track& t) { return kPavedK * t.width; }

bool parse(std::string_view text, Track& out, std::string* error) {
    Track t;
    std::istringstream in{std::string(text)};
    std::string raw;
    int ln = 0;
    auto fail = [&](const std::string& why) { if (error) *error = "line " + std::to_string(ln) + ": " + why; return false; };
    while (std::getline(in, raw)) {
        ++ln;
        const size_t hash = raw.find('#');
        if (hash != std::string::npos) raw.resize(hash);
        std::istringstream ls(raw);
        std::string w;
        if (!(ls >> w)) continue;
        const int np = int(t.pts.size());
        auto idx_ok = [&](int i) { return i >= 0 && i < np; };
        if (w == "track") { if (!(ls >> t.name)) return fail("track <name>"); }
        else if (w == "width") { if (!(ls >> t.width) || t.width < 0.3f || t.width > 0.99f) return fail("width <k> (0.3 .. 0.99)"); }
        else if (w == "p") {
            float x, z, h; if (!(ls >> x >> z >> h)) return fail("p <x> <z> <h> [name]");
            std::string nm; ls >> nm;
            t.pts.push_back({ x, h, z }); t.names.push_back(nm);
        } else if (w == "bank" || w == "berm") {
            Feature f; f.kind = w == "bank" ? Feature::Bank : Feature::Berm;
            if (!(ls >> f.i0 >> f.i1 >> f.a) || !idx_ok(f.i0) || !idx_ok(f.i1)) return fail(w + " <i0> <i1> <value> (points given above)");
            t.feats.push_back(f);
        } else if (w == "jump") {
            Feature f; f.kind = Feature::Jump;
            if (!(ls >> f.i0 >> f.a >> f.b >> f.c) || !idx_ok(f.i0) || f.b <= 0.0f || f.c <= 0.5f) return fail("jump <i> <ahead> <height> <run>");
            t.feats.push_back(f);
        } else if (w == "table") {
            Feature f; f.kind = Feature::Table;
            if (!(ls >> f.i0 >> f.a >> f.b >> f.c >> f.d >> f.e) || !idx_ok(f.i0) || f.b <= 0.0f || f.c <= 0.5f || f.d < 0.0f || f.e <= 0.5f) return fail("table <i> <ahead> <height> <run> <top> <land>");
            t.feats.push_back(f);
        } else if (w == "ramp") {
            Feature f; f.kind = Feature::Ramp; std::string side;
            if (!(ls >> f.i0 >> f.a >> f.b >> f.c >> f.d >> f.e >> side) || !idx_ok(f.i0) || f.b <= 0.0f || f.c <= 0.5f || f.d < 0.0f || f.e < 0.0f || (side != "left" && side != "right"))
                return fail("ramp <i> <ahead> <height> <run> <top> <land> <left|right>");
            f.side = side == "left" ? -1 : 1;
            t.feats.push_back(f);
        } else if (w == "mound") {
            Feature f; f.kind = Feature::Mound; std::string side;
            if (!(ls >> f.i0 >> f.i1 >> side >> f.a >> f.b) || !idx_ok(f.i0) || !idx_ok(f.i1) || (side != "left" && side != "right")) return fail("mound <i0> <i1> <left|right> <height> <offset>");
            f.side = side == "left" ? -1 : 1;
            t.feats.push_back(f);
        } else if (w == "start") { if (!(ls >> t.start_i >> t.start_ahead) || !idx_ok(t.start_i)) return fail("start <i> <ahead>"); }
        else if (w == "grid") { if (!(ls >> t.grid_n >> t.grid_step >> t.grid_apart) || t.grid_n < 0 || t.grid_n > 64) return fail("grid <n> <step> <apart>"); }
        else if (w == "access") { float x, z, h; if (!(ls >> x >> z >> h)) return fail("access <x> <z> <h>"); t.access.push_back({ x, h, z }); }
        else if (w == "pit") {
            if (!(ls >> t.pit_from >> t.pit_to >> t.pit_off >> t.pit_in >> t.pit_out) || t.pit_to <= t.pit_from || std::abs(t.pit_off) < kPitEnd + 1.0f || t.pit_in < 5.0f || t.pit_out < 5.0f)
                return fail("pit <from> <to> <offset> <in> <out> (to > from, |offset| > " + std::to_string(kPitEnd + 1.0f) + ", in and out 5 m or more)");
            t.has_pit = true;
        }
        else if (w == "paddock") { if (!(ls >> t.paddock.x >> t.paddock.y >> t.paddock.z >> t.paddock.w)) return fail("paddock <x0> <z0> <x1> <z1>"); }
        else if (w == "prop") { Prop p; if (!(ls >> p.kind >> p.p.x >> p.p.y >> p.yaw)) return fail("prop <kind> <x> <z> <yaw>"); p.yaw *= kPi / 180.0f; t.props.push_back(p); }
        else return fail("not understood: '" + w + "'");
        std::string extra;
        if (w != "p" && (ls >> extra)) return fail("more than '" + w + "' takes: '" + extra + "'");
    }
    if (t.pts.size() < 4) { ln = 0; return fail("a track needs 4 points or more"); }
    make(t);
    out = std::move(t);
    return true;
}

bool load(const std::string& path, Track& out, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (error) *error = "cannot open"; return false; }
    std::stringstream ss; ss << f.rdbuf();
    return parse(ss.str(), out, error);
}

void make(Track& t) {
    const int n = int(t.pts.size());
    // the closed Catmull-Rom curve, finely, then every kStep metres
    std::vector<glm::vec3> fine;
    std::vector<int> fine_knot(static_cast<size_t>(n));
    constexpr int kSub = 48;
    for (int i = 0; i < n; ++i) {
        fine_knot[size_t(i)] = int(fine.size());
        const glm::vec3& p0 = t.pts[size_t((i - 1 + n) % n)], &p1 = t.pts[size_t(i)], &p2 = t.pts[size_t((i + 1) % n)], &p3 = t.pts[size_t((i + 2) % n)];
        for (int k = 0; k < kSub; ++k) fine.push_back(catmull(p0, p1, p2, p3, float(k) / float(kSub)));
    }
    fine.push_back(fine.front());
    std::vector<float> fs(fine.size(), 0.0f);
    for (size_t i = 1; i < fine.size(); ++i) fs[i] = fs[i - 1] + glm::distance(glm::vec2(fine[i].x, fine[i].z), glm::vec2(fine[i - 1].x, fine[i - 1].z));
    t.length = fs.back();
    t.knot.resize(size_t(n));
    for (int i = 0; i < n; ++i) t.knot[size_t(i)] = fs[size_t(fine_knot[size_t(i)])];
    const int m = std::max(8, int(std::round(t.length / kStep)));
    const float ds = t.length / float(m);
    t.line.clear(); t.s.clear();
    size_t j = 0;
    for (int i = 0; i <= m; ++i) {
        const float s = std::min(float(i) * ds, t.length);
        while (j + 2 < fs.size() && fs[j + 1] < s) ++j;
        const float f = std::clamp((s - fs[j]) / std::max(fs[j + 1] - fs[j], 1e-5f), 0.0f, 1.0f);
        t.line.push_back(glm::mix(fine[j], fine[j + 1], f));
        t.s.push_back(s);
    }
    t.line.back() = t.line.front();
    // signed curvature (+ bends right): the turn of the direction over +-3 m
    const int L = int(t.line.size()) - 1;
    t.curv.assign(t.line.size(), 0.0f);
    auto dir_at = [&](int i) {
        const int a = ((i % L) + L) % L, b = (a + 1) % L;
        return glm::normalize(glm::vec2(t.line[size_t(b)].x - t.line[size_t(a)].x, t.line[size_t(b)].z - t.line[size_t(a)].z));
    };
    for (int i = 0; i <= L; ++i) {
        const glm::vec2 a = dir_at(i - 3), b = dir_at(i + 2);
        const float turn = std::atan2(a.x * b.y - a.y * b.x, glm::dot(a, b));
        t.curv[size_t(i)] = turn / (5.0f * ds);
    }
    // each bank's and berm's outside: where the stretch bends on the whole
    for (Feature& f : t.feats) {
        if (f.kind != Feature::Bank && f.kind != Feature::Berm) continue;
        const float a = t.knot[size_t(f.i0)], b = t.knot[size_t(f.i1)];
        float turn = 0.0f;
        for (int i = 0; i < L; ++i) if (inside(t.s[size_t(i)], a, b, 0.0f, t.length) > 0.5f) turn += t.curv[size_t(i)] * ds;
        f.side = turn > 0.0f ? -1 : 1;           // (a right-hand bend's outside is its left: d < 0)
    }
    // the box: the loop and what delta() reaches, 70 m round
    glm::vec4 box(1e9f, 1e9f, -1e9f, -1e9f);
    for (const glm::vec3& p : t.line) box = glm::vec4(std::min(box.x, p.x), std::min(box.y, p.z), std::max(box.z, p.x), std::max(box.w, p.z));
    t.box = box + glm::vec4(-70.0f, -70.0f, 70.0f, 70.0f);
    // THE PIT LANE: its middle every kPitStep m, at the track's height beside it
    t.pit_line.clear(); t.pit_s.clear();
    if (t.has_pit) {
        const float a = start_s(t) + t.pit_from - t.pit_in, b = start_s(t) + t.pit_to + t.pit_out;
        const int np = std::max(2, int(std::ceil((b - a) / kPitStep)));
        for (int i = 0; i <= np; ++i) {
            const float s = a + (b - a) * float(i) / float(np);
            glm::vec2 dir; const glm::vec3 c = at(t, s, &dir);
            const float o = pit_offset(t, std::fmod(s + t.length, t.length));
            t.pit_line.push_back(glm::vec3(c.x - dir.y * o, c.y, c.z + dir.x * o));
            t.pit_s.push_back(std::fmod(s + 2.0f * t.length, t.length));
        }
        for (const glm::vec3& p : t.pit_line) t.box = glm::vec4(std::min(t.box.x, p.x - 70.0f), std::min(t.box.y, p.z - 70.0f), std::max(t.box.z, p.x + 70.0f), std::max(t.box.w, p.z + 70.0f));
    }
    // the segments by cell
    t.g0 = glm::vec2(t.box.x, t.box.y);
    t.gnx = int(std::ceil((t.box.z - t.box.x) / kGridCell)); t.gnz = int(std::ceil((t.box.w - t.box.y) / kGridCell));
    t.grid.assign(size_t(t.gnx * t.gnz), {});
    for (int i = 0; i < L; ++i) {
        const glm::vec3 a = t.line[size_t(i)], b = t.line[size_t(i + 1)];
        const int x0 = std::max(0, int(std::floor((std::min(a.x, b.x) - kGridReach - t.g0.x) / kGridCell))), x1 = std::min(t.gnx - 1, int(std::floor((std::max(a.x, b.x) + kGridReach - t.g0.x) / kGridCell)));
        const int z0 = std::max(0, int(std::floor((std::min(a.z, b.z) - kGridReach - t.g0.y) / kGridCell))), z1 = std::min(t.gnz - 1, int(std::floor((std::max(a.z, b.z) + kGridReach - t.g0.y) / kGridCell)));
        for (int cz = z0; cz <= z1; ++cz) for (int cx = x0; cx <= x1; ++cx) t.grid[size_t(cz * t.gnx + cx)].push_back(uint32_t(i));
    }
}

bool nearest(const Track& t, float x, float z, float reach, Near& out) {
    if (t.grid.empty()) return false;
    const int cx = int(std::floor((x - t.g0.x) / kGridCell)), cz = int(std::floor((z - t.g0.y) / kGridCell));
    if (cx < 0 || cz < 0 || cx >= t.gnx || cz >= t.gnz) return false;
    const glm::vec2 q(x, z);
    float best = std::min(reach, kGridReach); best *= best;
    int bi = -1; float bt = 0.0f;
    for (uint32_t i : t.grid[size_t(cz * t.gnx + cx)]) {
        const glm::vec2 a(t.line[i].x, t.line[i].z), ab = glm::vec2(t.line[i + 1].x, t.line[i + 1].z) - a;
        const float tt = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        const glm::vec2 dv = q - (a + ab * tt);
        const float d2 = glm::dot(dv, dv);
        if (d2 < best) { best = d2; bi = int(i); bt = tt; }
    }
    if (bi < 0) return false;
    const glm::vec3 a = t.line[size_t(bi)], b = t.line[size_t(bi + 1)];
    const glm::vec2 dir = glm::normalize(glm::vec2(b.x - a.x, b.z - a.z)), right(-dir.y, dir.x);
    const glm::vec2 p = glm::mix(glm::vec2(a.x, a.z), glm::vec2(b.x, b.z), bt);
    out.s = glm::mix(t.s[size_t(bi)], t.s[size_t(bi + 1)], bt);
    out.d = glm::dot(q - p, right);
    out.h = glm::mix(a.y, b.y, bt);
    out.dir = dir;
    out.curv = glm::mix(t.curv[size_t(bi)], t.curv[size_t(bi + 1)], bt);
    return true;
}

glm::vec3 at(const Track& t, float s, glm::vec2* dir) {
    if (t.line.size() < 2) return glm::vec3(0.0f);
    s = std::fmod(s, t.length); if (s < 0.0f) s += t.length;
    size_t i = size_t(std::upper_bound(t.s.begin(), t.s.end(), s) - t.s.begin());
    i = std::clamp<size_t>(i, 1, t.s.size() - 1);
    const float f = std::clamp((s - t.s[i - 1]) / std::max(t.s[i] - t.s[i - 1], 1e-5f), 0.0f, 1.0f);
    if (dir) *dir = glm::normalize(glm::vec2(t.line[i].x - t.line[i - 1].x, t.line[i].z - t.line[i - 1].z));
    return glm::mix(t.line[i - 1], t.line[i], f);
}

float delta_at(const Track& t, float s, float d) {
    const float hw = half_width(t), L = t.length;
    float sum = 0.0f;
    for (const Feature& f : t.feats) {
        switch (f.kind) {
        case Feature::Bank: {
            const float w = inside(s, t.knot[size_t(f.i0)], t.knot[size_t(f.i1)], kRamp, L);
            if (w <= 0.0f) break;
            // the raised side: the outside (+ degrees) or the inside (-); u = metres from the low edge toward it
            const float up = float(f.side) * (f.a >= 0.0f ? 1.0f : -1.0f);
            const float u = d * up + hw;
            const float span = 2.0f * hw, g = std::tan(std::abs(f.a) * kPi / 180.0f);
            float h = g * std::clamp(u, 0.0f, span);
            if (u > span) h *= 1.0f - sstep(0.0f, 10.0f, u - span);         // (behind the raised edge: back to the shelf as an earth bank)
            sum += w * h;
            break;
        }
        case Feature::Berm: {
            const float w = inside(s, t.knot[size_t(f.i0)], t.knot[size_t(f.i1)], kRamp, L);
            if (w <= 0.0f) break;
            const float u = d * float(f.side) - hw;                        // (metres beyond the firm part's outside edge)
            sum += w * f.a * sstep(-2.0f, 1.5f, u) * (1.0f - sstep(1.5f, 7.5f, u));
            break;
        }
        case Feature::Jump: case Feature::Table: {
            const float lip = t.knot[size_t(f.i0)] + f.a;
            const float x = wrap_d(lip, s, L);                              // (metres past the lip)
            const float run = f.c, top = f.kind == Feature::Table ? f.d : 0.0f, land = f.kind == Feature::Table ? f.e : kBack;
            if (x < -run || x > top + land) break;
            float h;
            if (x <= 0.0f) {                                                // (the face: steeper toward the lip - a kicker's lip at 2 h / run, a tabletop's at 1.5 h / run)
                const float r = (x + run) / run;
                h = f.kind == Feature::Table ? f.b * (0.5f * r + 0.5f * r * r) : f.b * r * r;
            }
            else if (x <= top) h = f.b;
            else if (f.kind == Feature::Table) h = f.b * (1.0f - (x - top) / land);     // (a tabletop's landing: one even slope - a car lands on it anywhere)
            else h = f.b * (1.0f - sstep(0.0f, 1.0f, (x - top) / land));
            const float across = 1.0f - sstep(hw + 0.5f, hw + 3.5f, std::abs(d));          // (its sides fall away over 3 m)
            sum += h * across;
            break;
        }
        case Feature::Ramp: {
            const float lip = t.knot[size_t(f.i0)] + f.a;
            const float x = wrap_d(lip, s, L);                              // (metres past the lip)
            const float run = f.c, top = f.d, land = f.e > 0.0f ? f.e : kBack;
            if (x < -run || x > top + land) break;
            float h;
            if (x <= 0.0f) { const float r = (x + run) / run; h = f.b * (0.5f * r + 0.5f * r * r); }      // (the face: 1.5 h / run at the lip, as a tabletop's)
            else if (x <= top) h = f.b;
            else if (f.e > 0.0f) h = f.b * (1.0f - (x - top) / land);       // (a landing ramp: one even slope)
            else h = f.b * (1.0f - sstep(0.0f, 1.0f, (x - top) / land));
            const float u = d * float(f.side);                              // (metres from the centre line toward its side)
            sum += h * sstep(kRampIn, kRampIn + kRampSide, u) * (1.0f - sstep(hw + 0.5f, hw + 3.5f, u));
            break;
        }
        case Feature::Mound: {
            const float w = inside(s, t.knot[size_t(f.i0)], t.knot[size_t(f.i1)], 20.0f, L);
            if (w <= 0.0f) break;
            const float e = std::abs(d * float(f.side) - f.b);
            if (e < 9.0f) sum += w * f.a * 0.5f * (1.0f + std::cos(kPi * e / 9.0f));
            break;
        }
        default: break;
        }
    }
    return sum;
}

float delta(const Track& t, float x, float z) {
    if (x < t.box.x || x > t.box.z || z < t.box.y || z > t.box.w) return 0.0f;
    Near nr;
    if (!nearest(t, x, z, 40.0f, nr)) return 0.0f;
    return delta_at(t, nr.s, nr.d);
}

float surface(const Track& t, float s, float d) { return at(t, s).y + delta_at(t, s, d); }

float start_s(const Track& t) {
    if (t.knot.empty()) return 0.0f;
    return std::fmod(t.knot[size_t(t.start_i)] + t.start_ahead + t.length, t.length);
}

std::vector<Slot> grid_slots(const Track& t) {
    std::vector<Slot> out;
    const float s0 = start_s(t);
    for (int k = 0; k < t.grid_n; ++k) {
        const int row = k / 2, col = k % 2;
        const float s = s0 - 6.0f - float(row) * t.grid_step - float(col) * 0.5f * t.grid_step;
        const float d = (col == 0 ? -0.5f : 0.5f) * t.grid_apart;
        glm::vec2 dir;
        const glm::vec3 c = at(t, s, &dir);
        const glm::vec2 right(-dir.y, dir.x);
        Slot sl;
        sl.p = glm::vec3(c.x + right.x * d, surface(t, s, d), c.z + right.y * d);
        sl.yaw = std::atan2(dir.x, -dir.y);
        out.push_back(sl);
    }
    return out;
}

std::vector<Corner> corners(const Track& t, float r_max) {
    std::vector<Corner> out;
    const int L = int(t.line.size()) - 1;
    if (L < 8) return out;
    const float k0 = 1.0f / r_max;
    // start where the line is straight, so no corner is cut in two by the loop's seam
    int i0 = 0;
    for (int i = 0; i < L; ++i) if (std::abs(t.curv[size_t(i)]) < 0.5f * k0) { i0 = i; break; }
    Corner c; bool in = false; int sign = 0;
    for (int n = 0; n <= L; ++n) {
        const int i = (i0 + n) % L;
        const float k = t.curv[size_t(i)];
        const bool hot = std::abs(k) > k0 && (!in || (k > 0.0f) == (sign > 0));
        if (hot && !in) { in = true; sign = k > 0.0f ? 1 : -1; c = Corner{}; c.s0 = t.s[size_t(i)]; c.r = 1e9f; c.dir = sign; }
        if (in && hot) { c.s1 = t.s[size_t(i)]; if (1.0f / std::abs(k) < c.r) { c.r = 1.0f / std::abs(k); c.s = t.s[size_t(i)]; } }
        if (in && !hot) { in = false; if (wrap_d(c.s0, c.s1, t.length) > 4.0f) out.push_back(c); }
    }
    return out;
}

std::vector<Lip> lips(const Track& t) {
    std::vector<Lip> out;
    for (const Feature& f : t.feats)
        if (f.kind == Feature::Jump || f.kind == Feature::Table)
            out.push_back({ std::fmod(t.knot[size_t(f.i0)] + f.a + t.length, t.length), f.kind, f.b });
    return out;
}

std::vector<Ramp> ramps(const Track& t) {
    std::vector<Ramp> out;
    const float hw = half_width(t);
    for (const Feature& f : t.feats) {
        if (f.kind != Feature::Ramp) continue;
        Ramp r;
        r.s = std::fmod(t.knot[size_t(f.i0)] + f.a + t.length, t.length);
        r.s0 = r.s - f.c; r.s1 = r.s + f.d + (f.e > 0.0f ? f.e : kBack);
        r.height = f.b; r.side = f.side; r.table = f.e > 0.0f;
        r.mid_d = float(f.side) * 0.5f * (kRampIn + kRampSide + hw);
        out.push_back(r);
    }
    return out;
}

float way_round(const Track& t, float s) {
    float d = 0.0f;
    for (const Feature& f : t.feats) {
        if (f.kind != Feature::Ramp) continue;
        const float lip = t.knot[size_t(f.i0)] + f.a;
        const float x = wrap_d(lip, s, t.length);
        const float a = -f.c, b = f.d + (f.e > 0.0f ? f.e : kBack);
        const float w = sstep(a - 40.0f, a - 10.0f, x) * (1.0f - sstep(b + 2.0f, b + 22.0f, x));
        d -= float(f.side) * kRoundD * w;
    }
    return std::clamp(d, -kRoundD, kRoundD);
}

float pit_half_width() { return kPavedK * kPitK; }
float pit_offset(const Track& t, float s) {
    if (!t.has_pit) return 0.0f;
    const float x = wrap_d(start_s(t), s, t.length);       // (metres past the start line)
    if (x < t.pit_from - t.pit_in || x > t.pit_to + t.pit_out) return 0.0f;
    const float full = std::abs(t.pit_off), side = t.pit_off < 0.0f ? -1.0f : 1.0f;
    const float w = sstep(t.pit_from - t.pit_in, t.pit_from, x) * (1.0f - sstep(t.pit_to, t.pit_to + t.pit_out, x));
    return side * (kPitEnd + (full - kPitEnd) * w);
}
float pit_distance(const Track& t, float x, float z) {
    float best = 1e9f;
    const glm::vec2 q(x, z);
    for (size_t i = 0; i + 1 < t.pit_line.size(); ++i) {
        const glm::vec2 a(t.pit_line[i].x, t.pit_line[i].z), ab = glm::vec2(t.pit_line[i + 1].x, t.pit_line[i + 1].z) - a;
        const float u = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        best = std::min(best, glm::distance(q, a + ab * u));
    }
    return best;
}
float pit_entry_s(const Track& t) { return t.pit_s.empty() ? 0.0f : t.pit_s.front(); }
float pit_exit_s(const Track& t) { return t.pit_s.empty() ? 0.0f : t.pit_s.back(); }

const Track* home() {
    static Track T;
    static bool ok = false;
    static std::once_flag once;
    std::call_once(once, [] {
        if (const char* e = std::getenv("VIBE_NO_TRACK"); e && e[0] == '1') { log::infof("[track] VIBE_NO_TRACK=1: no race track"); return; }      // VIBE_NO_TRACK=1: the home level without its dirt race track
        std::string path = "assets/world/home.track", err;
        for (const char* p : { "assets/world/home.track", "../assets/world/home.track",
#ifdef VIBE_ASSET_ROOT
                               VIBE_ASSET_ROOT "/assets/world/home.track",
#endif
                             })
            if (std::ifstream(p).good()) { path = p; break; }
        if (!std::ifstream(path).good()) return;
        if (!load(path, T, &err)) { log::errorf("[track] %s - %s: no race track", path.c_str(), err.c_str()); return; }
        ok = true;
        log::infof("[track] %s: '%s', %zu points, %.0f m a lap, %zu features", path.c_str(), T.name.c_str(), T.pts.size(), double(T.length), T.feats.size());
    });
    return ok ? &T : nullptr;
}

}  // namespace vibe::race_track
