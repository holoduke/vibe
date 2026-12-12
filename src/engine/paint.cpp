// PAINTED MARKINGS: the file, the bake, the shared glyph tiles (paint.h says what and why).
#include "engine/paint.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace vibe::paint {

namespace {

// ------------------------------------------------------------------------------------------------ the file
struct Tok { std::string s; bool quoted = false; };

// A line's words: a "..." is one word (spaces kept); `#` outside quotes ends the line.
bool split(const std::string& line, std::vector<Tok>& out, std::string& why) {
    out.clear();
    size_t i = 0;
    while (i < line.size()) {
        const char c = line[i];
        if (c == '#') break;
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        if (c == '"') {
            const size_t e = line.find('"', i + 1);
            if (e == std::string::npos) { why = "a string without its closing quote"; return false; }
            out.push_back({ line.substr(i + 1, e - i - 1), true });
            i = e + 1;
            continue;
        }
        size_t e = i;
        while (e < line.size() && line[e] != ' ' && line[e] != '\t' && line[e] != '\r' && line[e] != '#' && line[e] != '"') ++e;
        out.push_back({ line.substr(i, e - i), false });
        i = e;
    }
    return true;
}

bool num(const Tok& t, float& v) {
    if (t.quoted || t.s.empty()) return false;
    char* end = nullptr;
    v = std::strtof(t.s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(v);
}
bool whole(const Tok& t, long& v) {
    if (t.quoted || t.s.empty()) return false;
    char* end = nullptr;
    v = std::strtol(t.s.c_str(), &end, 10);
    return end && *end == '\0';
}

const char* kArrowNames[] = { "ahead", "left", "right", "ahead_left", "ahead_right", "uturn" };
const char* kSymbolNames[] = { "wheelchair", "bus", "taxi", "ev", "parent" };
constexpr const char* kGlyphChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-./";

glm::vec3 to_linear(glm::vec3 c) {
    for (int i = 0; i < 3; ++i) { const float x = std::clamp(c[i], 0.0f, 1.0f); c[i] = x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); }
    return c;
}

// ------------------------------------------------------------------------------------------------ shapes -> tiles
float seg_dist(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float l2 = glm::dot(ab, ab);
    const float t = l2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}
// signed distance to a polygon (even-odd inside: < 0)
float poly_dist(glm::vec2 p, const std::vector<glm::vec2>& P) {
    float d = 1e30f;
    bool in = false;
    for (size_t i = 0, j = P.size() - 1; i < P.size(); j = i++) {
        d = std::min(d, seg_dist(p, P[j], P[i]));
        if (((P[i].y > p.y) != (P[j].y > p.y)) && p.x < (P[j].x - P[i].x) * (p.y - P[i].y) / (P[j].y - P[i].y) + P[i].x) in = !in;
    }
    return in ? -d : d;
}

// A shape in its own units: strokes (polylines of a half width), filled polygons, disks, rings - their union.
struct Shape {
    glm::vec2 lo{0.0f}, hi{1.0f};                      // the tile's box in these units
    struct Stroke { std::vector<glm::vec2> p; float hw; };
    std::vector<Stroke> strokes;
    std::vector<std::vector<glm::vec2>> polys;
    std::vector<glm::vec3> disks;                      // x, y, r
    std::vector<glm::vec4> rings;                      // x, y, r, half width
    float dist(glm::vec2 q) const {
        float d = 1e30f;
        for (const Stroke& s : strokes) for (size_t i = 0; i + 1 < s.p.size(); ++i) d = std::min(d, seg_dist(q, s.p[i], s.p[i + 1]) - s.hw);
        for (const auto& P : polys) d = std::min(d, poly_dist(q, P));
        for (const glm::vec3& c : disks) d = std::min(d, glm::length(q - glm::vec2(c)) - c.z);
        for (const glm::vec4& r : rings) d = std::min(d, std::abs(glm::length(q - glm::vec2(r)) - r.z) - r.w);
        return d;
    }
};

uint8_t sdf_byte(float d_texels) { return uint8_t(std::clamp(0.5f - d_texels / (2.0f * kSdfRange), 0.0f, 1.0f) * 255.0f + 0.5f); }

// The tile of a shape: texel (i, j)'s middle at lo + (i + 0.5, j + 0.5) / kTile x (hi - lo); its distance in texels of
// the box's longer side (the shader only needs the edge and the rate the distance changes at).
Tile make_tile(const Shape& s) {
    Tile t;
    const glm::vec2 ext = s.hi - s.lo;
    const float per = float(kTile) / std::max(ext.x, ext.y);
    for (int j = 0; j < kTile; ++j)
        for (int i = 0; i < kTile; ++i) {
            const glm::vec2 q = s.lo + glm::vec2((float(i) + 0.5f) / float(kTile), (float(j) + 0.5f) / float(kTile)) * ext;
            t.sdf[size_t(j) * kTile + size_t(i)] = sdf_byte(s.dist(q) * per);
        }
    return t;
}

// "x,y x,y | x,y ..." -> strokes
void strokes(Shape& s, const char* spec, float hw, glm::vec2 off = glm::vec2(0.0f), float scale = 1.0f) {
    std::istringstream in(spec);
    std::string w;
    Shape::Stroke cur{ {}, hw };
    while (in >> w) {
        if (w == "|") { if (cur.p.size() > 0) s.strokes.push_back(cur); cur.p.clear(); continue; }
        float x = 0.0f, y = 0.0f;
        if (std::sscanf(w.c_str(), "%f,%f", &x, &y) == 2) cur.p.push_back(off + glm::vec2(x, y) * scale);
    }
    if (!cur.p.empty()) { if (cur.p.size() == 1) cur.p.push_back(cur.p[0]); s.strokes.push_back(cur); }
}

// The letters: strokes on a grid 4 wide and 7 tall (y down), a stroke 0.9 thick.
const char* glyph_spec(char c) {
    switch (c) {
    case 'A': return "0,7 0,2 2,0 4,2 4,7 | 0,4.2 4,4.2";
    case 'B': return "0,3.5 0,0 3,0 4,1 4,2.5 3,3.5 0,3.5 0,7 3,7 4,6 4,4.5 3,3.5";
    case 'C': return "4,1 3,0 1,0 0,1 0,6 1,7 3,7 4,6";
    case 'D': return "0,0 0,7 2.5,7 4,5.5 4,1.5 2.5,0 0,0";
    case 'E': return "4,0 0,0 0,7 4,7 | 0,3.5 3,3.5";
    case 'F': return "4,0 0,0 0,7 | 0,3.5 3,3.5";
    case 'G': return "4,1 3,0 1,0 0,1 0,6 1,7 3,7 4,6 4,4 2.2,4";
    case 'H': return "0,0 0,7 | 4,0 4,7 | 0,3.5 4,3.5";
    case 'I': return "2,0 2,7 | 0.8,0 3.2,0 | 0.8,7 3.2,7";
    case 'J': return "4,0 4,6 3,7 1,7 0,6";
    case 'K': return "0,0 0,7 | 4,0 0,4.5 | 1.4,3.1 4,7";
    case 'L': return "0,0 0,7 4,7";
    case 'M': return "0,7 0,0 2,3.5 4,0 4,7";
    case 'N': return "0,7 0,0 4,7 4,0";
    case 'O': case '0': return "1,0 3,0 4,1 4,6 3,7 1,7 0,6 0,1 1,0";
    case 'P': return "0,7 0,0 3,0 4,1 4,2.5 3,3.5 0,3.5";
    case 'Q': return "1,0 3,0 4,1 4,6 3,7 1,7 0,6 0,1 1,0 | 2.4,5 4,7";
    case 'R': return "0,7 0,0 3,0 4,1 4,2.5 3,3.5 0,3.5 | 1.6,3.5 4,7";
    case 'S': return "4,1 3,0 1,0 0,1 0,2.5 1,3.5 3,3.5 4,4.5 4,6 3,7 1,7 0,6";
    case 'T': return "0,0 4,0 | 2,0 2,7";
    case 'U': return "0,0 0,6 1,7 3,7 4,6 4,0";
    case 'V': return "0,0 2,7 4,0";
    case 'W': return "0,0 1,7 2,3 3,7 4,0";
    case 'X': return "0,0 4,7 | 4,0 0,7";
    case 'Y': return "0,0 2,3.5 4,0 | 2,3.5 2,7";
    case 'Z': return "0,0 4,0 0,7 4,7";
    case '1': return "0.8,1.5 2.4,0 2.4,7 | 0.8,7 4,7";
    case '2': return "0,1 1,0 3,0 4,1 4,2.5 0,7 4,7";
    case '3': return "0,1 1,0 3,0 4,1 4,2.5 3,3.5 1.5,3.5 | 3,3.5 4,4.5 4,6 3,7 1,7 0,6";
    case '4': return "3,7 3,0 0,5 4,5";
    case '5': return "4,0 0,0 0,3 3,3 4,4 4,6 3,7 1,7 0,6";
    case '6': return "3.5,0 1,0 0,1 0,6 1,7 3,7 4,6 4,4.5 3,3.5 1,3.5 0,4.5";
    case '7': return "0,0 4,0 1.5,7";
    case '8': return "1,3.5 0,2.5 0,1 1,0 3,0 4,1 4,2.5 3,3.5 1,3.5 0,4.5 0,6 1,7 3,7 4,6 4,4.5 3,3.5";
    case '9': return "4,2.5 3,3.5 1,3.5 0,2.5 0,1 1,0 3,0 4,1 4,6 3,7 0.5,7";
    case '-': return "0.6,3.5 3.4,3.5";
    case '.': return "2,6.55 2,6.6";
    case '/': return "0.4,7 3.6,0";
    default: return nullptr;
    }
}
constexpr float kLetterHW = 0.45f;

// an arrow head: a triangle with its point at `tip`, pointing along `d`
std::vector<glm::vec2> head(glm::vec2 tip, glm::vec2 d, float len = 1.7f, float half = 0.9f) {
    d = glm::normalize(d);
    const glm::vec2 n(-d.y, d.x), b = tip - d * len;
    return { tip, b + n * half, b - n * half };
}
// Arrows: 3 across, 5 along (y = 0 the forward end, the tip), shafts 0.4 wide.
Shape arrow_shape(Arrow a) {
    Shape s; s.lo = glm::vec2(-0.4f); s.hi = glm::vec2(3.4f, 5.4f);
    const float hw = 0.2f;
    switch (a) {
    case Arrow::kAhead:
        s.strokes.push_back({ { { 1.5f, 1.5f }, { 1.5f, 5.0f } }, hw }); s.polys.push_back(head({ 1.5f, 0.0f }, { 0.0f, -1.0f })); break;
    case Arrow::kLeft: case Arrow::kRight: {
        const float m = a == Arrow::kLeft ? 1.0f : -1.0f;
        auto X = [&](float v) { return m > 0.0f ? v : 3.0f - v; };
        s.strokes.push_back({ { { X(2.2f), 5.0f }, { X(2.2f), 2.6f }, { X(1.6f), 2.6f } }, hw });
        s.polys.push_back(head({ X(0.0f), 2.6f }, { -m, 0.0f }, 1.6f, 0.9f));
        break; }
    case Arrow::kAheadLeft: case Arrow::kAheadRight: {
        const float m = a == Arrow::kAheadLeft ? 1.0f : -1.0f;
        auto X = [&](float v) { return m > 0.0f ? v : 3.0f - v; };
        s.strokes.push_back({ { { X(2.1f), 1.4f }, { X(2.1f), 5.0f } }, hw });
        s.polys.push_back(head({ X(2.1f), 0.0f }, { 0.0f, -1.0f }, 1.5f, 0.75f));
        s.strokes.push_back({ { { X(2.1f), 3.6f }, { X(1.1f), 2.6f } }, hw });
        s.polys.push_back(head({ X(0.05f), 1.55f }, { -m, -1.0f }, 1.3f, 0.75f));
        break; }
    case Arrow::kUturn: {
        std::vector<glm::vec2> p{ { 2.3f, 5.0f }, { 2.3f, 1.6f } };
        for (int k = 1; k <= 8; ++k) { const float t = 3.14159265f * float(k) / 8.0f; p.push_back({ 1.6f + 0.7f * std::cos(t), 1.6f - 0.7f * std::sin(t) }); }
        p.push_back({ 0.9f, 2.6f });
        s.strokes.push_back({ p, hw });
        s.polys.push_back(head({ 0.9f, 4.3f }, { 0.0f, 1.0f }, 1.6f, 0.85f));
        break; }
    }
    return s;
}
// Symbols: a square 6 a side, its top at y = 0.
Shape symbol_shape(Symbol k) {
    Shape s; s.lo = glm::vec2(-0.4f); s.hi = glm::vec2(6.4f);
    switch (k) {
    case Symbol::kWheelchair:
        s.disks.push_back({ 3.3f, 0.8f, 0.65f });
        strokes(s, "3.1,1.9 2.9,3.7 4.3,3.7 4.9,5.5 5.5,5.3 | 3.0,2.7 4.3,2.7", 0.3f);
        s.rings.push_back({ 2.6f, 4.0f, 1.55f, 0.25f });
        break;
    case Symbol::kBus:
        strokes(s, "0.4,1.2 5.6,1.2 5.6,4.4 0.4,4.4 0.4,1.2 | 0.9,2.6 5.1,2.6 | 2.3,1.2 2.3,2.6 | 3.7,1.2 3.7,2.6", 0.22f);
        s.disks.push_back({ 1.6f, 4.7f, 0.65f }); s.disks.push_back({ 4.4f, 4.7f, 0.65f });
        break;
    case Symbol::kTaxi: {      // the four letters, small, in a frame
        const char* t = "TAXI";
        for (int i = 0; i < 4; ++i) strokes(s, glyph_spec(t[i]), kLetterHW * 0.27f, glm::vec2(0.35f + 1.4f * float(i), 2.0f), 0.27f);
        strokes(s, "0,1.3 6,1.3 6,4.7 0,4.7 0,1.3", 0.15f);
        break; }
    case Symbol::kEv:
        s.polys.push_back({ { 3.6f, 0.2f }, { 1.4f, 3.4f }, { 2.9f, 3.4f }, { 2.2f, 5.8f }, { 4.7f, 2.4f }, { 3.2f, 2.4f }, { 4.2f, 0.2f } });
        break;
    case Symbol::kParent:
        s.disks.push_back({ 2.0f, 0.8f, 0.6f });
        strokes(s, "2.0,1.7 2.0,3.8 | 2.0,3.8 1.4,5.8 | 2.0,3.8 2.6,5.8 | 1.0,2.4 2.0,1.9 3.4,2.9", 0.3f);
        s.disks.push_back({ 4.3f, 2.5f, 0.45f });
        strokes(s, "4.3,3.2 4.3,4.6 | 4.3,4.6 3.9,5.8 | 4.3,4.6 4.7,5.8 | 3.4,2.9 4.3,3.5", 0.24f);
        break;
    }
    return s;
}

// the boxes of the glyph tiles, in their units (what one unit is: letters height / 7, arrows length / 5, symbols size / 6)
const glm::vec2 kLetterLo(-1.0f, -1.0f), kLetterHi(5.0f, 8.0f);

uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }

}  // namespace

bool colour_named(std::string_view n, glm::vec3& c) {
    if (n == "white")  { c = glm::vec3(0.92f, 0.92f, 0.89f); return true; }
    if (n == "yellow") { c = glm::vec3(0.95f, 0.74f, 0.12f); return true; }
    if (n == "blue")   { c = glm::vec3(0.12f, 0.32f, 0.78f); return true; }
    if (n == "red")    { c = glm::vec3(0.80f, 0.12f, 0.10f); return true; }
    if (n == "green")  { c = glm::vec3(0.16f, 0.55f, 0.26f); return true; }
    if (n == "black")  { c = glm::vec3(0.05f, 0.05f, 0.05f); return true; }
    return false;
}

bool parse(std::string_view text, File& out, std::string* error) {
    File f;
    std::istringstream in{ std::string(text) };
    std::string line;
    int n = 0;
    std::string why;
    const auto fail = [&](const std::string& w) { if (error) *error = "line " + std::to_string(n) + ": " + w; return false; };
    std::vector<Tok> t;
    while (std::getline(in, line)) {
        ++n;
        if (!split(line, t, why)) return fail(why);
        if (t.empty()) continue;
        const std::string& kw = t[0].s;
        size_t i = 1;
        const auto nums = [&](std::initializer_list<float*> vs) { for (float* v : vs) { if (i >= t.size() || !num(t[i], *v)) return false; ++i; } return true; };
        if (kw == "vibe-paint") {
            long fm = 0;
            if (t.size() != 2 || !whole(t[1], fm) || fm < 1) return fail("vibe-paint <format>");
            if (fm > kFormat) return fail("format " + std::to_string(fm) + " is newer than this build reads (" + std::to_string(kFormat) + ")");
            f.format = int(fm);
            continue;
        }
        if (f.format == 0) return fail("the first statement must be `vibe-paint <format>`");
        if (kw == "wear_seed") {
            long s = 0;
            if (t.size() != 2 || !whole(t[1], s)) return fail("wear_seed <n>");
            f.wear_seed = uint32_t(s);
            continue;
        }
        Item it;
        it.line = n;
        // the colour: a name, or rgb R G B
        const auto colour = [&]() {
            if (i >= t.size()) return false;
            if (t[i].s == "rgb") {
                ++i;
                if (!nums({ &it.colour.x, &it.colour.y, &it.colour.z })) return false;
                return it.colour.x >= 0.0f && it.colour.x <= 1.0f && it.colour.y >= 0.0f && it.colour.y <= 1.0f && it.colour.z >= 0.0f && it.colour.z <= 1.0f;
            }
            if (t[i].quoted || !colour_named(t[i].s, it.colour)) return false;
            ++i;
            return true;
        };
        // the optional words, until `n` (stop_n) or the string (stop_str) or the end; `dash` only where `dash_ok`
        const auto options = [&](bool dash_ok, bool stop_n, bool stop_str) -> std::string {
            while (i < t.size()) {
                const Tok& w = t[i];
                if (stop_str && w.quoted) return {};
                if (w.quoted) return "a string where none belongs";
                if (stop_n && w.s == "n") return {};
                ++i;
                if (w.s == "wear") { if (i >= t.size() || !num(t[i], it.wear) || it.wear < 0.0f || it.wear > 1.0f) return "wear <0..1>"; ++i; }
                else if (w.s == "order") { long o = 0; if (i >= t.size() || !whole(t[i], o) || o < -1000 || o > 1000) return "order <whole number>"; it.order = int(o); ++i; }
                else if (w.s == "surface") { if (i >= t.size() || t[i].s != "any") return "surface any"; it.any = true; ++i; }
                else if (w.s == "range") { if (i >= t.size() || !num(t[i], it.range) || !(it.range > 0.0f) || it.range > kRangeMax) return "range <metres, 0 .. " + std::to_string(int(kRangeMax)) + ">"; ++i; }
                else if (w.s == "anchor") { if (!nums({ &it.anchor.x, &it.anchor.y })) return "anchor <x> <z>"; it.has_anchor = true; }
                else if (w.s == "dash" && dash_ok) { if (!nums({ &it.dash_on, &it.dash_off }) || !(it.dash_on > 0.0f) || it.dash_off < 0.0f) return "dash <on m> <off m>"; }
                else return "`" + w.s + "` is not known here";
            }
            return {};
        };
        // `n` and its points
        const auto points = [&](size_t least) -> std::string {
            long cnt = 0;
            if (i >= t.size() || t[i].s != "n") return "n <count> then the points";
            ++i;
            if (i >= t.size() || !whole(t[i], cnt) || cnt < long(least) || cnt > 4096) return "n <count>: at least " + std::to_string(least);
            ++i;
            if (t.size() - i != size_t(cnt) * 3) return std::to_string(cnt) + " points (x y z each) after n, and nothing more";
            for (long k = 0; k < cnt; ++k) { glm::vec3 p; if (!nums({ &p.x, &p.y, &p.z })) return "a point's x y z"; it.pts.push_back(p); }
            return {};
        };
        std::string e;
        if (kw == "line") {
            it.kind = Kind::kLine;
            glm::vec3 a, b;
            if (!nums({ &a.x, &a.y, &a.z, &b.x, &b.y, &b.z, &it.width }) || !(it.width > 0.0f) || !colour()) return fail("line x0 y0 z0 x1 y1 z1 width colour [dash ON OFF] [wear W] [order N] [surface any]");
            it.pts = { a, b };
            if (!(e = options(true, false, false)).empty()) return fail("line: " + e);
        } else if (kw == "polyline") {
            it.kind = Kind::kPolyline;
            if (!nums({ &it.width }) || !(it.width > 0.0f) || !colour()) return fail("polyline width colour [dash ON OFF] ... n x y z x y z ...");
            if (!(e = options(true, true, false)).empty() || !(e = points(2)).empty()) return fail("polyline: " + e);
        } else if (kw == "fill") {
            it.kind = Kind::kFill;
            if (!colour()) return fail("fill colour ... n x y z ...");
            if (!(e = options(false, true, false)).empty() || !(e = points(3)).empty()) return fail("fill: " + e);
        } else if (kw == "hatch") {
            it.kind = Kind::kHatch;
            if (!nums({ &it.width, &it.spacing, &it.angle_deg }) || !(it.width > 0.0f) || !(it.spacing > it.width) || !colour()) return fail("hatch width spacing angle_deg colour ... n x y z ... (spacing more than width)");
            if (!(e = options(false, true, false)).empty() || !(e = points(3)).empty()) return fail("hatch: " + e);
        } else if (kw == "zebra") {
            it.kind = Kind::kZebra;
            glm::vec3 p;
            if (!nums({ &p.x, &p.y, &p.z, &it.yaw, &it.length, &it.width, &it.stripe, &it.gap }) || !(it.length > 0.0f) || !(it.width > 0.0f) || !(it.stripe > 0.0f) || it.gap < 0.0f || !colour())
                return fail("zebra x y z yaw length width stripe gap colour ...");
            it.pts = { p };
            if (!(e = options(false, false, false)).empty()) return fail("zebra: " + e);
        } else if (kw == "arrow" || kw == "symbol") {
            const bool arrow = kw == "arrow";
            it.kind = arrow ? Kind::kArrow : Kind::kSymbol;
            glm::vec3 p;
            float& sz = arrow ? it.length : it.size;
            const std::string usage = arrow ? "arrow x y z yaw kind length colour ... (kind: ahead | left | right | ahead_left | ahead_right | uturn)"
                                            : "symbol x y z yaw size kind colour ... (kind: wheelchair | bus | taxi | ev | parent)";
            if (!nums({ &p.x, &p.y, &p.z, &it.yaw })) return fail(usage);
            if (!arrow && !nums({ &sz })) return fail(usage);
            if (i >= t.size()) return fail(usage);
            it.sub = -1;
            const char* const* names = arrow ? kArrowNames : kSymbolNames;
            const int count = arrow ? 6 : 5;
            for (int k = 0; k < count; ++k) if (t[i].s == names[k]) it.sub = k;
            if (it.sub < 0) return fail((arrow ? "arrow: `" : "symbol: `") + t[i].s + "` is not a kind - " + usage);
            ++i;
            if (arrow && !nums({ &sz })) return fail(usage);
            if (!(sz > 0.0f) || !colour()) return fail(usage);
            it.pts = { p };
            if (!(e = options(false, false, false)).empty()) return fail(kw + ": " + e);
        } else if (kw == "text") {
            it.kind = Kind::kText;
            glm::vec3 p;
            if (!nums({ &p.x, &p.y, &p.z, &it.yaw, &it.height }) || !(it.height > 0.0f) || !colour()) return fail("text x y z yaw height colour ... \"STRING\"");
            it.pts = { p };
            if (!(e = options(false, false, true)).empty()) return fail("text: " + e);
            if (i + 1 != t.size() || !t[i].quoted) return fail("text: the string, in quotes, last");
            for (char c : t[i].s) {
                if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
                if (c != ' ' && glyph_of(c) < 0) return fail(std::string("text: `") + c + "` cannot be painted (A-Z 0-9 - . / and spaces)");
                it.text.push_back(c);
            }
            if (it.text.find_first_not_of(' ') == std::string::npos) return fail("text: nothing to paint");
            ++i;
        } else {
            return fail("`" + kw + "` is not a paint item (line, polyline, fill, hatch, zebra, arrow, text, symbol)");
        }
        f.items.push_back(std::move(it));
    }
    if (f.format == 0) { n = 0; return fail("not a paint file (no `vibe-paint`)"); }
    out = std::move(f);
    return true;
}

// ------------------------------------------------------------------------------------------------ draw range
float feature_size(const Item& it) {
    switch (it.kind) {
    case Kind::kLine: case Kind::kPolyline: case Kind::kHatch: return it.width;
    case Kind::kZebra: return it.stripe;
    case Kind::kArrow: return it.length * 0.08f;               // (a shaft: 0.4 of the 5 units)
    case Kind::kText: return it.height * (2.0f * kLetterHW / 7.0f);
    case Kind::kSymbol: return it.size * 0.07f;                // (its strokes: about 0.45 of the 6 units)
    case Kind::kFill: {
        glm::vec2 lo(1e30f), hi(-1e30f);
        for (const glm::vec3& p : it.pts) { lo = glm::min(lo, glm::vec2(p.x, p.z)); hi = glm::max(hi, glm::vec2(p.x, p.z)); }
        return it.pts.empty() ? 0.0f : std::min(hi.x - lo.x, hi.y - lo.y); }
    }
    return 0.0f;
}
float draw_range(const Item& it) {
    if (it.range > 0.0f) return std::min(it.range, kRangeMax);
    return std::clamp(kRangePerMetre * feature_size(it), kRangeMin, kRangeAutoMax);
}

// ------------------------------------------------------------------------------------------------ glyph tiles
int glyph_of(char c) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    const char* p = std::strchr(kGlyphChars, c);
    return (c != '\0' && p) ? int(p - kGlyphChars) : -1;
}
int arrow_tile(Arrow a) { return int(std::strlen(kGlyphChars)) + int(a); }
int symbol_tile(Symbol s) { return int(std::strlen(kGlyphChars)) + 6 + int(s); }

const std::vector<Tile>& glyph_tiles() {
    static const std::vector<Tile> tiles = [] {
        std::vector<Tile> v;
        for (const char* c = kGlyphChars; *c; ++c) {
            Shape s; s.lo = kLetterLo; s.hi = kLetterHi;
            strokes(s, glyph_spec(*c), kLetterHW);
            v.push_back(make_tile(s));
        }
        for (int a = 0; a < 6; ++a) v.push_back(make_tile(arrow_shape(Arrow(a))));
        for (int k = 0; k < 5; ++k) v.push_back(make_tile(symbol_shape(Symbol(k))));
        return v;
    }();
    return tiles;
}

float tile_distance(const Tile& t, float x, float y) {
    const float fx = std::clamp(x * float(kTile) - 0.5f, 0.0f, float(kTile - 1)), fy = std::clamp(y * float(kTile) - 0.5f, 0.0f, float(kTile - 1));
    const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, kTile - 1), y1 = std::min(y0 + 1, kTile - 1);
    const float ax = fx - float(x0), ay = fy - float(y0);
    const auto at = [&](int i, int j) { return float(t.sdf[size_t(j) * kTile + size_t(i)]) / 255.0f; };
    const float s = (at(x0, y0) * (1.0f - ax) + at(x1, y0) * ax) * (1.0f - ay) + (at(x0, y1) * (1.0f - ax) + at(x1, y1) * ax) * ay;
    return (0.5f - s) * 2.0f * kSdfRange;
}

// ------------------------------------------------------------------------------------------------ the bake
void bake(const File& f, std::vector<Decal>& out, std::vector<Tile>& tiles) {
    out.clear(); tiles.clear();
    for (size_t idx = 0; idx < f.items.size(); ++idx) {
        const Item& it = f.items[idx];
        Decal base;
        base.colour = to_linear(it.colour);
        base.wear = it.wear; base.any = it.any; base.order = it.order; base.seq = uint32_t(idx);
        base.range = draw_range(it); base.feature = std::max(feature_size(it), 0.01f);
        base.seed = float(hash32(f.wear_seed * 7919u + uint32_t(idx) * 104729u + 1u) % 10007u) * 0.137f;
        const glm::vec3 fw(std::sin(it.yaw), 0.0f, -std::cos(it.yaw)), rt(std::cos(it.yaw), 0.0f, std::sin(it.yaw));
        // a stripe from a to b; ext_a / ext_b: how far it runs on past them (a polyline's joints); acc: the dashes' metres at a
        const auto stripe = [&](glm::vec3 a, glm::vec3 b, float width, float ext_a, float ext_b, float acc) {
            const glm::vec2 d(b.x - a.x, b.z - a.z);
            const float len = glm::length(d);
            if (len < 1e-4f) return;
            Decal D = base;
            D.u = glm::vec3(d.x / len, 0.0f, d.y / len);
            D.v = glm::vec3(-D.u.z, 0.0f, D.u.x);
            D.slope = (b.y - a.y) / len;
            D.hu = 0.5f * len + 0.5f * (ext_a + ext_b);
            D.hv = 0.5f * width;
            const float shift = 0.5f * (ext_b - ext_a);
            D.c = 0.5f * (a + b) + D.u * shift;
            D.c.y += D.slope * shift;
            D.shape = kShapeRect;
            if (it.dash_on > 0.0f && it.dash_off > 0.0f) D.s = glm::vec4(it.dash_on, it.dash_off, acc - ext_a, 0.0f);
            out.push_back(D);
        };
        switch (it.kind) {
        case Kind::kLine: stripe(it.pts[0], it.pts[1], it.width, 0.0f, 0.0f, 0.0f); break;
        case Kind::kPolyline: {
            float acc = 0.0f;
            for (size_t k = 0; k + 1 < it.pts.size(); ++k) {
                const float e = 0.5f * it.width;
                stripe(it.pts[k], it.pts[k + 1], it.width, k > 0 ? e : 0.0f, k + 2 < it.pts.size() ? e : 0.0f, acc);
                acc += glm::length(glm::vec2(it.pts[k + 1].x - it.pts[k].x, it.pts[k + 1].z - it.pts[k].z));
            }
            break; }
        case Kind::kFill: case Kind::kHatch: {
            glm::vec2 lo(1e30f), hi(-1e30f);
            float ylo = 1e30f, yhi = -1e30f, ysum = 0.0f;
            std::vector<glm::vec2> P;
            for (const glm::vec3& p : it.pts) { P.push_back({ p.x, p.z }); lo = glm::min(lo, P.back()); hi = glm::max(hi, P.back()); ylo = std::min(ylo, p.y); yhi = std::max(yhi, p.y); ysum += p.y; }
            const glm::vec2 ext = glm::max(hi - lo, glm::vec2(0.01f));
            const glm::vec2 m = glm::max(ext * (4.0f / float(kTile - 8)), glm::vec2(0.05f));      // (4 texels of room round it)
            lo -= m; hi += m;
            // (`anchor`: a stripe's middle through that point. The shader counts the stripes from the box's middle, so the box
            //  is made longer on one side until its middle lies a whole number of spacings from the anchor, across the stripes)
            if (it.kind == Kind::kHatch && it.has_anchor) {
                const float a = glm::radians(it.angle_deg);
                const glm::vec2 nrm(-std::sin(a), std::cos(a));
                float r = glm::dot(0.5f * (lo + hi) - it.anchor, nrm);
                r -= it.spacing * std::round(r / it.spacing);
                const int ax = std::abs(nrm.x) > std::abs(nrm.y) ? 0 : 1;
                const float d = -r / nrm[ax];                     // (the middle moves this far along that axis)
                if (d > 0.0f) hi[ax] += 2.0f * d; else lo[ax] += 2.0f * d;
            }
            // its tile: the distance in texels of the tile, each axis its own (a long thin gore keeps its 64 texels across)
            Tile T;
            const glm::vec2 E = hi - lo;
            std::vector<glm::vec2> Q;
            for (const glm::vec2& p : P) Q.push_back((p - lo) / E * float(kTile));
            for (int j = 0; j < kTile; ++j)
                for (int i = 0; i < kTile; ++i)
                    T.sdf[size_t(j) * kTile + size_t(i)] = sdf_byte(poly_dist(glm::vec2(float(i) + 0.5f, float(j) + 0.5f), Q));
            Decal D = base;
            D.shape = kShapeTile;
            D.tile = kGlyphTiles + int(tiles.size());
            tiles.push_back(T);
            D.c = glm::vec3(0.5f * (lo.x + hi.x), ysum / float(it.pts.size()), 0.5f * (lo.y + hi.y));
            D.hy = kReach + 0.5f * (yhi - ylo);
            D.u = glm::vec3(1.0f, 0.0f, 0.0f); D.v = glm::vec3(0.0f, 0.0f, 1.0f);
            D.hu = 0.5f * E.x; D.hv = 0.5f * E.y;
            if (it.kind == Kind::kHatch) {
                const float a = glm::radians(it.angle_deg);
                D.s = glm::vec4(-std::sin(a), std::cos(a), it.spacing, it.width);      // (the stripes' normal: they run along (cos a, sin a))
            }
            out.push_back(D);
            break; }
        case Kind::kZebra: {
            Decal D = base;
            D.c = it.pts[0];
            D.u = fw; D.v = rt;
            D.hu = 0.5f * it.length; D.hv = 0.5f * it.width;
            const float P = it.stripe + it.gap;
            const float k = std::floor((it.length + it.gap) / P);
            if (k >= 1.0f && it.gap > 0.0f) {
                const float used = k * P - it.gap;
                D.s = glm::vec4(it.stripe, it.gap, -0.5f * (it.length - used), 0.0f);      // (laid out from the middle: the same bare edge at both ends)
            }
            out.push_back(D);
            break; }
        case Kind::kArrow: case Kind::kSymbol: {
            const bool arrow = it.kind == Kind::kArrow;
            const float unit = arrow ? it.length / 5.0f : it.size / 6.0f;
            const glm::vec2 blo = arrow ? glm::vec2(-0.4f) : glm::vec2(-0.4f), bhi = arrow ? glm::vec2(3.4f, 5.4f) : glm::vec2(6.4f);
            const glm::vec2 mid = arrow ? glm::vec2(1.5f, 2.5f) : glm::vec2(3.0f);
            Decal D = base;
            D.shape = kShapeTile;
            D.tile = arrow ? arrow_tile(Arrow(it.sub)) : symbol_tile(Symbol(it.sub));
            D.u = rt; D.v = -fw;      // (the tile's x to the reader's right, its y toward the reader: its top is toward yaw)
            const glm::vec2 bc = 0.5f * (blo + bhi) - mid;
            D.c = it.pts[0] + (D.u * bc.x + D.v * bc.y) * unit;
            D.hu = 0.5f * (bhi.x - blo.x) * unit; D.hv = 0.5f * (bhi.y - blo.y) * unit;
            out.push_back(D);
            break; }
        case Kind::kText: {
            const float unit = it.height / 7.0f;
            const float n = float(it.text.size());
            for (size_t k = 0; k < it.text.size(); ++k) {
                const int g = glyph_of(it.text[k]);
                if (g < 0) continue;
                Decal D = base;
                D.shape = kShapeTile;
                D.tile = g;
                D.u = rt; D.v = -fw;
                const float x = float(k) * 5.0f - 0.5f * (5.0f * n - 1.0f) + 0.5f * (kLetterLo.x + kLetterHi.x);
                const float y = 0.5f * (kLetterLo.y + kLetterHi.y) - 3.5f;
                D.c = it.pts[0] + (D.u * x + D.v * y) * unit;
                D.hu = 0.5f * (kLetterHi.x - kLetterLo.x) * unit; D.hv = 0.5f * (kLetterHi.y - kLetterLo.y) * unit;
                out.push_back(D);
            }
            break; }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Decal& a, const Decal& b) { return a.order < b.order; });
}

}  // namespace vibe::paint
