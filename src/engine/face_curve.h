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

// A RECORDED LINE ON A METAHUMAN'S FACE (2026-12-08, agent "nadia"). The curves are solved on the network's own face
// ("Claire"); on a MetaHuman's shapes (tools/character/mh_face_shapes.py: each unit at the rig's full range) the mouth
// read small - a soft line ("Hello stranger", jawOpen 0.33 at most, 0.08 on average) hardly parted the lips. The jaw is
// lifted on a curve, the soft part most (0.1 -> 0.19, 0.3 -> 0.46, 0.6 -> 0.80), and mouthClose with it in the same
// ratio (the rig's mouthClose is "lips together over an open jaw": a p / b / m stays sealed); the lips' own opening
// (lower lip down, upper lip up) and the rounding of o / u a little. `w`: the line's own weights (the curve alone, not
// the mood's), changed in place.
inline void talk_gain_mh(float w[kWeights]) {
    const float j = w[JawOpen];
    if (j > 1e-4f) {
        const float jn = std::min(1.0f, 1.2f * std::pow(j, 0.8f));
        w[JawOpen] = jn;
        w[MouthClose] = std::min(w[MouthClose] * (jn / j), jn);
    }
    for (int k : { MouthLowerDownLeft, MouthLowerDownRight }) w[k] = std::min(1.0f, w[k] * 1.25f);
    for (int k : { MouthUpperUpLeft, MouthUpperUpRight }) w[k] = std::min(1.0f, w[k] * 1.15f);
    for (int k : { MouthFunnel, MouthPucker }) w[k] = std::min(1.0f, w[k] * 1.15f);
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
