#pragma once
// A SPOKEN LINE'S FACE (2026-12-07, agent "voice"): the face-unit weights of a recorded line over time, baked offline
// from the audio by an audio-to-face network (tools/voice/README.md: the recipe; docs/ARCHITECTURE.md "Voices").
// Played by vk_engine/people/talk.cpp in step with the line's sound and added to the line's mood. No engine types:
// unit-tested in tests/test_face_curve.cpp [voice].
//
// THE FILE (assets/voice/<who>/<node>.face, beside the line's .ogg): text, '#' starts a comment.
//   face 1                       the format's version
//   fps 60                       frames a second
//   keys jawOpen mouthClose ...  the columns: face-unit names (engine/face_morph_data.h kKeyNames) or the tongue's
//                                (kTongueNames below); a name the game does not know is read and ignored
//   0.05 0.13 ...                one line a frame, one weight (0..1) a column; frame 0 is the sound's first sample
// Weights between frames are interpolated linearly; before the first and after the last frame: the first / last.
#include "engine/face_morph_data.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::facemorph {

// The 16 tongue weights in their usual order (the audio-to-face network's tongue rig): weights 52 .. 67.
inline const char* const kTongueNames[kTongueKeys] = {
    "tongueTipUp", "tongueTipDown", "tongueTipLeft", "tongueTipRight", "tongueRollUp", "tongueRollDown", "tongueRollLeft",
    "tongueRollRight", "tongueUp", "tongueDown", "tongueLeft", "tongueRight", "tongueIn", "tongueStretch", "tongueWide", "tongueNarrow",
};
// A face unit's or a tongue weight's place in the 72 (-1: none).
inline int weight_index(std::string_view name) {
    const int k = key_index(name);
    if (k >= 0) return k;
    for (int i = 0; i < kTongueKeys; ++i) if (name == kTongueNames[i]) return kFaceUnitKeys + i;
    return -1;
}

struct FaceCurve {
    float fps = 60.0f;
    std::vector<int> cols;          // per column: its weight's index (-1: ignored)
    std::vector<float> v;           // frames x cols
    int frames() const { return cols.empty() ? 0 : int(v.size() / cols.size()); }
    float seconds() const { return frames() > 0 ? float(frames() - 1) / fps : 0.0f; }
    bool empty() const { return frames() == 0; }

    // The weights at t seconds, ADDED into w[kWeights] x gain.
    void add(float t, float w[kWeights], float gain = 1.0f) const {
        const int n = frames();
        if (n == 0) return;
        const float f = std::clamp(t * fps, 0.0f, float(n - 1));
        const int a = std::min(int(f), n - 1), b = std::min(a + 1, n - 1);
        const float x = f - float(a);
        const size_t c = cols.size();
        for (size_t k = 0; k < c; ++k) {
            if (cols[k] < 0) continue;
            const float va = v[size_t(a) * c + k], vb = v[size_t(b) * c + k];
            w[cols[k]] += gain * (va + (vb - va) * x);
        }
    }
    // One weight at t (0 when the curve has no column of it): for the bones' fallback (a face without shapes).
    float at(float t, int index) const {
        float w[kWeights] = {};
        add(t, w);
        return index >= 0 && index < kWeights ? w[index] : 0.0f;
    }
};

// A RECORDED LINE ON A METAHUMAN'S FACE (2026-12-08, agent "nadia"; again 2026-12-10). The curves are solved on the
// network's own face ("Claire"); a MetaHuman's shapes (tools/character/mh_face_shapes.py) are each unit at the rig's
// full range. First the jaw was LIFTED for them (0.1 -> 0.19, 0.3 -> 0.46, 0.6 -> 0.80) - the owner, 2026-12-10:
// "make sure that the lip sync is a bit more with closed lips. It's overly open now." So, for both speakers of a talk
// (the person talked to and the player: vk_engine/people/face_morph.cpp, talk.cpp):
//   - THE JAW about a third less than that (0.1 -> 0.12, 0.3 -> 0.30, 0.6 -> 0.52), and nothing at all under a small
//     opening (kShutUnder: a mouth that hangs a hair open reads as slack - it is shut);
//   - the lips' own opening (lower lip down, upper lip up) a little less than the curve's, with the same small threshold;
//   - P / B / M ARE SEALED (`seal`): where the curve closes the lips over the jaw (its mouthClose at or over its
//     jawOpen) or presses them, the jaw goes nearly shut, mouthClose covers ALL that is left of it, the lips' opening
//     and the funnel go to nothing and the lips are pressed. A rounded, nearly shut mouth (w, oo: pucker) is not a seal;
//   - F / V: THE LOWER LIP TO THE TEETH (`fv`): the curve rolls the lower lip in for them - rolled further, the lower
//     lip not pulled down meanwhile, the jaw a little higher, the upper lip lifted a touch off the teeth;
//   - width and rounding stay readable: stretch and smile as baked, funnel and pucker a little more.
// The pauses (the mouth at rest between sentences) are in the curve itself (tools/voice/bake_face.py "SHUT IN THE
// PAUSES"). `w`: the line's own weights (the curve alone, not the mood's), changed in place.
constexpr float kShutUnder = 0.06f;        // a jaw / lip opening of the curve under this goes to nothing (soft from a quarter of it)
inline float talk_seal(const float w[kWeights]) {
    auto sst = [](float a, float b, float x) { x = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); };
    const float press = 0.5f * (w[MouthPressLeft] + w[MouthPressRight]);
    return sst(0.06f, 0.22f, w[MouthClose] - 0.7f * w[JawOpen] + 0.8f * press) * (1.0f - 0.6f * sst(0.25f, 0.5f, w[MouthPucker]));
}
inline void talk_gain_mh(float w[kWeights]) {
    auto sst = [](float a, float b, float x) { x = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); };
    auto knee = [&](float x) { return sst(0.25f * kShutUnder, kShutUnder, x); };
    const float j = w[JawOpen], c = w[MouthClose];
    const float seal = talk_seal(w);
    const float fv = sst(0.12f, 0.35f, w[MouthRollLower]) * (1.0f - seal);
    // the jaw
    const float jn = std::min(1.0f, 0.78f * std::pow(std::max(j, 0.0f), 0.8f)) * knee(j) * (1.0f - 0.75f * seal) * (1.0f - 0.35f * fv);
    w[JawOpen] = jn;
    // the lips over the jaw: mouthClose keeps its share of the jaw; sealed, it covers all of it
    const float cn = j > 1e-4f ? std::min(c * (jn / j), jn) : 0.0f;
    w[MouthClose] = cn + (jn - cn) * seal;
    for (int k : { MouthLowerDownLeft, MouthLowerDownRight }) w[k] = w[k] * 0.85f * knee(w[k]) * (1.0f - seal) * (1.0f - 0.7f * fv);
    for (int k : { MouthUpperUpLeft, MouthUpperUpRight }) w[k] = std::min(1.0f, w[k] * 0.85f * knee(w[k]) * (1.0f - seal) + 0.12f * fv);
    w[MouthFunnel] = std::min(1.0f, w[MouthFunnel] * 1.1f) * (1.0f - 0.8f * seal);
    w[MouthPucker] = std::min(1.0f, w[MouthPucker] * 1.1f);
    for (int k : { MouthPressLeft, MouthPressRight }) w[k] = std::min(1.0f, w[k] + 0.6f * seal);
    w[MouthRollLower] = std::min(1.0f, w[MouthRollLower] * (1.0f + 0.5f * fv));
}

// The file's text -> a curve. False and `err` (the line and why) when it cannot be read.
inline bool parse_face_curve(std::string_view text, FaceCurve& out, std::string& err) {
    out = FaceCurve{};
    std::istringstream in{ std::string(text) };
    std::string raw;
    int ln = 0;
    bool head = false;
    while (std::getline(in, raw)) {
        ++ln;
        if (const size_t h = raw.find('#'); h != std::string::npos) raw.resize(h);
        std::istringstream ls(raw);
        std::string w;
        if (!(ls >> w)) continue;
        if (w == "face") {
            int ver = 0;
            if (!(ls >> ver) || ver != 1) { err = "line " + std::to_string(ln) + ": face version 1 expected"; return false; }
            head = true;
        } else if (w == "fps") {
            if (!(ls >> out.fps) || !(out.fps > 0.0f) || out.fps > 1000.0f) { err = "line " + std::to_string(ln) + ": bad fps"; return false; }
        } else if (w == "keys") {
            if (!head) { err = "line " + std::to_string(ln) + ": 'face 1' must come first"; return false; }
            std::string k;
            while (ls >> k) out.cols.push_back(weight_index(k));
            if (out.cols.empty()) { err = "line " + std::to_string(ln) + ": no keys"; return false; }
        } else {
            if (out.cols.empty()) { err = "line " + std::to_string(ln) + ": a frame before 'keys'"; return false; }
            const size_t c0 = out.v.size();
            const char* p = raw.c_str();
            for (size_t k = 0; k < out.cols.size(); ++k) {
                char* e = nullptr;
                const float x = std::strtof(p, &e);
                if (e == p || !std::isfinite(x)) { out.v.resize(c0); err = "line " + std::to_string(ln) + ": " + std::to_string(out.cols.size()) + " weights expected"; return false; }
                out.v.push_back(std::clamp(x, 0.0f, 1.0f));
                p = e;
            }
        }
    }
    if (!head) { err = "not a face curve (no 'face 1')"; return false; }
    if (out.frames() == 0) { err = "no frames"; return false; }
    return true;
}

}  // namespace vibe::facemorph
