#include "engine/face_morph_data.h"
#include "engine/face_curve.h"          // (weight_index: the tongue weights' names)

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace vibe::facemorph {

const char* const kKeyNames[kFaceUnitKeys] = {
    "eyeBlinkLeft", "eyeLookDownLeft", "eyeLookInLeft", "eyeLookOutLeft", "eyeLookUpLeft", "eyeSquintLeft", "eyeWideLeft",
    "eyeBlinkRight", "eyeLookDownRight", "eyeLookInRight", "eyeLookOutRight", "eyeLookUpRight", "eyeSquintRight", "eyeWideRight",
    "jawForward", "jawLeft", "jawRight", "jawOpen", "mouthClose", "mouthFunnel", "mouthPucker", "mouthLeft", "mouthRight",
    "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft", "mouthFrownRight", "mouthDimpleLeft", "mouthDimpleRight",
    "mouthStretchLeft", "mouthStretchRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper",
    "mouthPressLeft", "mouthPressRight", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight",
    "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
    "cheekSquintRight", "noseSneerLeft", "noseSneerRight", "tongueOut",
};

int key_index(std::string_view name) {
    for (int i = 0; i < kFaceUnitKeys; ++i)
        if (name == kKeyNames[i]) return i;
    return -1;
}

namespace {
constexpr int kPairOf[kPairKeys][2] = { { JawOpen, MouthPucker }, { MouthFunnel, MouthPucker },
                                        { MouthSmileLeft, MouthStretchLeft }, { MouthSmileRight, MouthStretchRight } };
}
const char* const kPairNames[kPairKeys] = { "pair_jawOpen_mouthPucker", "pair_mouthFunnel_mouthPucker", "pair_smileL_stretchL",
                                            "pair_smileR_stretchR" };

int pair_index(std::string_view name) {
    for (int i = 0; i < kPairKeys; ++i)
        if (name == kPairNames[i]) return kPairBase + i;
    return -1;
}

void pair_weights(float w[kWeights]) {
    for (int i = 0; i < kPairKeys; ++i) w[kPairBase + i] = w[kPairOf[i][0]] * w[kPairOf[i][1]];
}

float half_to_float(uint16_t h) {
    const uint32_t s = uint32_t(h >> 15) << 31, e = (h >> 10) & 31u, m = h & 1023u;
    uint32_t bits;
    if (e == 0) {
        if (m == 0) bits = s;
        else { float f = std::ldexp(float(m), -24); return s ? -f : f; }       // (subnormal)
    } else if (e == 31) bits = s | 0x7F800000u | (m << 13);
    else bits = s | ((e + 112u) << 23) | (m << 13);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

uint16_t float_to_half(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    const uint16_t s = uint16_t((b >> 16) & 0x8000u);
    const float a = std::fabs(f);
    if (!(a == a)) return uint16_t(s | 0x7E00u);
    if (a >= 65520.0f) return uint16_t(s | 0x7C00u);
    if (a < 6.103515625e-05f) return uint16_t(s | uint16_t(std::lround(a * 16777216.0f)));   // (subnormal)
    int e;
    const float m = std::frexp(a, &e);                         // a = m * 2^e, m in [0.5, 1)
    uint32_t mant = uint32_t(std::lround((m * 2.0f - 1.0f) * 1024.0f));
    int he = e - 1 + 15;
    if (mant == 1024u) { mant = 0; ++he; }
    if (he >= 31) return uint16_t(s | 0x7C00u);
    return uint16_t(s | uint16_t(he << 10) | uint16_t(mant));
}

namespace {
uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint16_t rd16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
}

bool parse_qchar_face_shapes(const uint8_t* data, size_t size, HeadShapes& out, std::string* why) {
    out = HeadShapes{};
    if (why) why->clear();
    if (size < 16 || std::memcmp(data, "QCH1", 4) != 0) { if (why) *why = "not a character file"; return false; }
    const uint64_t nb = rd32(data + 4), nv = rd32(data + 8), ni = rd32(data + 12);
    const uint64_t at0 = 16 + nb * 60 + nv * 40 + ni * 4;          // (the bone table, the vertices, the indices - player_body.cpp load_skin_mesh)
    if (at0 > size) { if (why) *why = "truncated before the face shapes"; return false; }
    if (at0 == size) return false;                                  // (no section: an old file)
    return parse_face_shapes_section(data + at0, size_t(size - at0), uint32_t(nv), out, why);
}

bool parse_face_shapes_section(const uint8_t* data, size_t size, uint32_t nv, HeadShapes& out, std::string* why) {
    out = HeadShapes{};
    auto bad = [&](const char* w) { if (why) *why = w; return false; };
    if (why) why->clear();
    const uint64_t at0 = 0;
    if (size < 16 || std::memcmp(data, "QFM1", 4) != 0) return bad("unknown data after the indices");
    size_t at = size_t(at0) + 4;
    const uint32_t K = rd32(data + at); at += 4;
    if (K == 0 || K > 255 || size - at < size_t(K) * 32 + 8) return bad("bad key table");
    std::vector<int> map(K, -1);
    for (uint32_t k = 0; k < K; ++k) {
        char nm[33]{};
        std::memcpy(nm, data + at + size_t(k) * 32, 32);
        map[k] = weight_index(nm);       // (a face unit, or one of the 16 tongue weights: 52 .. 67)
        if (map[k] < 0) map[k] = pair_index(nm);      // (or a pair corrective: 68 .. 71)
    }
    at += size_t(K) * 32;
    const uint32_t fnv = rd32(data + at), E = rd32(data + at + 4);
    at += 8;
    if (fnv != nv) return bad("face shapes for another vertex count");
    if ((size - at) < (uint64_t(nv) + 1) * 4 + uint64_t(E) * 14) return bad("face shapes truncated");
    std::vector<uint32_t> off(nv + 1);
    std::memcpy(off.data(), data + at, (size_t(nv) + 1) * 4);
    at += (size_t(nv) + 1) * 4;
    if (off[0] != 0 || off[nv] != E) return bad("bad face shape offsets");
    for (uint64_t v = 0; v < nv; ++v) if (off[v + 1] < off[v]) return bad("bad face shape offsets");
    out.vertex_count = uint32_t(nv);
    out.offsets.assign(nv + 1, 0);
    out.packed.reserve(size_t(E) * 4);
    for (uint64_t v = 0; v < nv; ++v) {
        for (uint32_t e = off[v]; e < off[v + 1]; ++e) {
            const uint8_t* p = data + at + size_t(e) * 14;
            if (p[0] >= K || map[p[0]] < 0) continue;            // (a key this game does not know: dropped)
            const uint32_t key = uint32_t(map[p[0]]);
            out.packed.push_back(key | (uint32_t(rd16(p + 2)) << 16));
            out.packed.push_back(uint32_t(rd16(p + 4)) | (uint32_t(rd16(p + 6)) << 16));
            out.packed.push_back(uint32_t(rd16(p + 8)) | (uint32_t(rd16(p + 10)) << 16));
            out.packed.push_back(uint32_t(rd16(p + 12)));
        }
        out.offsets[v + 1] = uint32_t(out.packed.size() / 4);
    }
    return true;
}

bool parse_face_bind(const uint8_t* data, size_t size, uint32_t hair_nv, uint32_t head_nv, FaceBind& out, std::string* why) {
    out = FaceBind{};
    auto bad = [&](const char* w) { if (why) *why = w; return false; };
    if (why) why->clear();
    if (size < 20 || std::memcmp(data, "QFB1", 4) != 0) return bad("not a facial-hair binding");
    const uint32_t fnv = rd32(data + 4), fhead = rd32(data + 8), first = rd32(data + 12), n = rd32(data + 16);
    if (fnv != hair_nv || fhead != head_nv) return bad("made for other meshes (the hair or the head was cooked since)");
    if (first > fnv || n != fnv - first || size - 20 < uint64_t(n) * 4) return bad("bad facial-hair binding");
    out.first = first;
    out.bind.resize(n);
    std::memcpy(out.bind.data(), data + 20, size_t(n) * 4);
    for (uint32_t b : out.bind)
        if (b != kBindNone && (bind_own(b) >= head_nv || bind_root(b) >= head_nv)) { out = FaceBind{}; return bad("a binding past the head's vertices"); }
    return true;
}

void emotion_weights(const float f[8], float w[kWeights]) {
    const float smile = f[0], wide = f[1], furrow = f[2], cheek = f[3], nose = f[4], jaw = f[5], brow = f[6], lid = f[7];
    auto both = [&](int left, float v) { w[left] += v; w[right_of(left)] += v; };
    if (smile > 0.0f) both(MouthSmileLeft, smile); else both(MouthFrownLeft, -smile);
    if (wide > 0.0f) both(MouthStretchLeft, wide);
    else { w[MouthPucker] += -0.8f * wide; w[MouthFunnel] += -0.4f * wide; }
    if (furrow > 0.0f) both(BrowDownLeft, furrow); else w[BrowInnerUp] += -furrow;
    both(CheekSquintLeft, std::max(cheek, 0.0f));
    w[EyeSquintLeft] += 0.3f * std::max(cheek, 0.0f); w[EyeSquintRight] += 0.3f * std::max(cheek, 0.0f);
    both(NoseSneerLeft, std::max(nose, 0.0f));
    w[MouthUpperUpLeft] += 0.5f * std::max(nose, 0.0f); w[MouthUpperUpRight] += 0.5f * std::max(nose, 0.0f);
    w[JawOpen] += std::max(jaw, 0.0f) / kJawOpenRadians;
    if (brow > 0.0f) { w[BrowOuterUpLeft] += brow; w[BrowOuterUpRight] += brow; w[BrowInnerUp] += 0.6f * brow; }
    else { w[BrowDownLeft] += -0.6f * brow; w[BrowDownRight] += -0.6f * brow; }
    if (lid > 0.0f) { w[EyeBlinkLeft] += 0.55f * lid; w[EyeBlinkRight] += 0.55f * lid; }
    else { w[EyeWideLeft] += -lid; w[EyeWideRight] += -lid; }
}

namespace {
struct Vis { const char* name; struct { int k; float v; } u[6]; };
// (both sides of a paired key: listed by its Left; the Right is right_of it)
constexpr int kBoth = 1000;
const Vis kVisemes[] = {
    { "sil", { { -1, 0.0f } } },
    { "PP",  { { kBoth + MouthPressLeft, 0.55f }, { MouthRollLower, 0.18f }, { MouthRollUpper, 0.14f }, { JawOpen, 0.02f }, { -1, 0.0f } } },
    { "FF",  { { MouthRollLower, 0.75f }, { kBoth + MouthUpperUpLeft, 0.28f }, { JawOpen, 0.07f }, { kBoth + MouthStretchLeft, 0.12f }, { -1, 0.0f } } },
    { "TH",  { { JawOpen, 0.13f }, { kBoth + MouthStretchLeft, 0.12f }, { TongueOut, 0.35f }, { -1, 0.0f } } },
    { "DD",  { { JawOpen, 0.18f }, { kBoth + MouthStretchLeft, 0.18f }, { kBoth + MouthUpperUpLeft, 0.10f }, { -1, 0.0f } } },
    { "kk",  { { JawOpen, 0.22f }, { kBoth + MouthStretchLeft, 0.22f }, { -1, 0.0f } } },
    { "CH",  { { MouthFunnel, 0.45f }, { MouthPucker, 0.22f }, { JawOpen, 0.14f }, { kBoth + MouthUpperUpLeft, 0.15f }, { -1, 0.0f } } },
    { "SS",  { { JawOpen, 0.07f }, { kBoth + MouthStretchLeft, 0.38f }, { kBoth + MouthSmileLeft, 0.15f }, { -1, 0.0f } } },
    { "nn",  { { JawOpen, 0.15f }, { kBoth + MouthStretchLeft, 0.12f }, { -1, 0.0f } } },
    { "RR",  { { MouthFunnel, 0.35f }, { MouthPucker, 0.32f }, { JawOpen, 0.12f }, { -1, 0.0f } } },
    { "aa",  { { JawOpen, 0.55f }, { kBoth + MouthLowerDownLeft, 0.35f }, { kBoth + MouthUpperUpLeft, 0.15f }, { -1, 0.0f } } },
    { "E",   { { JawOpen, 0.25f }, { kBoth + MouthStretchLeft, 0.45f }, { kBoth + MouthSmileLeft, 0.2f }, { kBoth + MouthLowerDownLeft, 0.2f }, { -1, 0.0f } } },
    { "I",   { { JawOpen, 0.12f }, { kBoth + MouthStretchLeft, 0.6f }, { kBoth + MouthSmileLeft, 0.35f }, { -1, 0.0f } } },
    { "O",   { { JawOpen, 0.35f }, { MouthFunnel, 0.55f }, { MouthPucker, 0.25f }, { -1, 0.0f } } },
    { "U",   { { MouthPucker, 0.62f }, { MouthFunnel, 0.5f }, { JawOpen, 0.12f }, { -1, 0.0f } } },
};
}

bool viseme_weights(std::string_view name, float s, float w[kWeights]) {
    for (const Vis& v : kVisemes) {
        if (name != v.name) continue;
        for (const auto& u : v.u) {
            if (u.k < 0) break;
            if (u.k >= kBoth) { w[u.k - kBoth] += s * u.v; w[right_of(u.k - kBoth)] += s * u.v; }
            else w[u.k] += s * u.v;
        }
        return true;
    }
    return false;
}

std::vector<VisemeKey> parse_viseme_track(std::string_view text) {
    std::vector<VisemeKey> out;
    std::istringstream in{std::string(text)};
    std::string tok;
    float t = 0.0f;
    while (in >> tok) {
        const size_t c = tok.find(':');
        VisemeKey k;
        k.name = tok.substr(0, c);
        k.dur = c == std::string::npos ? 0.12f : std::max(float(std::atof(tok.c_str() + c + 1)), 0.01f);
        k.t0 = t;
        t += k.dur;
        out.push_back(std::move(k));
    }
    return out;
}

void track_weights(const std::vector<VisemeKey>& track, float t, float w[kWeights]) {
    auto ss = [](float a, float b, float x) { const float u = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return u * u * (3.0f - 2.0f * u); };
    constexpr float kIn = 0.07f, kOut = 0.08f;          // (seconds the lips reach ahead into the next sound / linger after)
    // (the lips MUST meet for p b m and touch the teeth for f v: while one of those is on, the open shapes around it give way)
    float other[kWeights] = {}, closure = 0.0f;
    for (const VisemeKey& k : track) {
        if (t < k.t0 - kIn || t > k.t0 + k.dur + kOut) continue;
        const float a = ss(k.t0 - kIn, k.t0 + std::min(0.04f, k.dur * 0.5f), t) * (1.0f - ss(k.t0 + k.dur - std::min(0.03f, k.dur * 0.3f), k.t0 + k.dur + kOut, t));
        const bool closes = k.name == "PP" || k.name == "FF";
        viseme_weights(k.name, a, closes ? w : other);
        if (closes) closure = std::max(closure, a);
    }
    for (int i = 0; i < kWeights; ++i) w[i] = std::min(w[i] + other[i] * (1.0f - 0.85f * closure), 1.0f);
}

}  // namespace vibe::facemorph
