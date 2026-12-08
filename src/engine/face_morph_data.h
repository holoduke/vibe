#pragma once
// FACE SHAPES (2026-12-07): the sparse per-vertex deltas of a full-detail head (people_head_<n>.qchar) and the
// weights that drive them - no Vulkan here (unit-tested: tests/test_face_morph.cpp). The GPU part is
// vk_engine/people/face_morph.cpp + shaders/face_morph.comp; docs/ARCHITECTURE.md "Face shapes".
//
// THE FILE. A head's .qchar may end in a section after its indices (tools/character/make_people.py 4c):
//   "QFM1", u32 K, K x char[32] key names, u32 vertex count (the file's), u32 entry count E,
//   u32 offsets[vertex count + 1] (CSR: vertex v's entries are offsets[v] .. offsets[v + 1]),
//   E x { u8 key (into the file's names), u8 0, half dpos[3], half dnormal[3] }   (14 bytes; game axes, the model's metres)
// A file without it loads as before (no face shapes: bones and the shader's pushes only). Key names are the 52 face units
// and the 16 tongue weights (face_curve.h kTongueNames: weights 52 .. 67); an unknown name's entries are dropped.
//
// THE KEYS are the 52 standard face units in their usual order (what a face tracker or an audio-to-face
// network gives), then 16 for the tongue (the old heads have no shapes for them; the MetaHumans' do), then 4 unused - 72 weights a face.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::facemorph {

constexpr int kFaceUnitKeys = 52;
constexpr int kTongueKeys = 16;
constexpr int kWeights = 72;            // 52 + 16 + 4: 18 vec4 a face

enum Key : int {
    EyeBlinkLeft, EyeLookDownLeft, EyeLookInLeft, EyeLookOutLeft, EyeLookUpLeft, EyeSquintLeft, EyeWideLeft,
    EyeBlinkRight, EyeLookDownRight, EyeLookInRight, EyeLookOutRight, EyeLookUpRight, EyeSquintRight, EyeWideRight,
    JawForward, JawLeft, JawRight, JawOpen, MouthClose, MouthFunnel, MouthPucker, MouthLeft, MouthRight,
    MouthSmileLeft, MouthSmileRight, MouthFrownLeft, MouthFrownRight, MouthDimpleLeft, MouthDimpleRight,
    MouthStretchLeft, MouthStretchRight, MouthRollLower, MouthRollUpper, MouthShrugLower, MouthShrugUpper,
    MouthPressLeft, MouthPressRight, MouthLowerDownLeft, MouthLowerDownRight, MouthUpperUpLeft, MouthUpperUpRight,
    BrowDownLeft, BrowDownRight, BrowInnerUp, BrowOuterUpLeft, BrowOuterUpRight, CheekPuff, CheekSquintLeft,
    CheekSquintRight, NoseSneerLeft, NoseSneerRight, TongueOut,
};
extern const char* const kKeyNames[kFaceUnitKeys];
int key_index(std::string_view name);   // the key's number, or -1
// The Right of a paired key given its Left: the eyes' keys are seven apart (all Left, then all Right), every other pair is
// Left, Right side by side. (2026-12-07: "Left + 1" everywhere closed one eye and looked down with it.)
constexpr int right_of(int left) { return left < JawForward ? left + (EyeBlinkRight - EyeBlinkLeft) : left + 1; }

// PAIR CORRECTIVES (2026-12-08, MetaHumans stage 5; tools/character/mh_face_shapes.py PAIRS): weights 68 .. 71 - the rig's own
// result for two units at once less the two alone, driven by the product of the two weights. In a .qfm under the names
// below (an old head has none: those weights move nothing). pair_weights() sets them from the units' weights (after clamping).
constexpr int kPairKeys = 4;
constexpr int kPairBase = kFaceUnitKeys + kTongueKeys;      // 68
extern const char* const kPairNames[kPairKeys];             // "pair_jawOpen_mouthPucker", "pair_mouthFunnel_mouthPucker", "pair_smileL_stretchL", "pair_smileR_stretchR" (at most 31 characters)
int pair_index(std::string_view name);                      // its weight (68 .. 71), or -1
void pair_weights(float w[kWeights]);

// The jaw's opening in radians that jawOpen = 1 gives (the pack's chin comes down 39 mm, ~0.10 m from the hinge).
constexpr float kJawOpenRadians = 0.38f;

// One head's shapes, as the GPU takes them: per vertex [offsets[v], offsets[v + 1]) into `packed`, four u32 an entry:
//   x = key | half(dp.x) << 16, y = half(dp.y) | half(dp.z) << 16, z = half(dn.x) | half(dn.y) << 16, w = half(dn.z)
// (key: the canonical number above - the file's names are mapped; an unknown name's entries are dropped).
struct HeadShapes {
    uint32_t vertex_count = 0;
    std::vector<uint32_t> offsets;          // vertex_count + 1
    std::vector<uint32_t> packed;           // 4 per entry
    size_t entries() const { return packed.size() / 4; }
    bool empty() const { return packed.empty(); }
};

// The section of a whole .qchar file's bytes. false and `why` empty: the file has none (an old file);
// false and `why` set: a bad section (the head is then drawn without shapes).
bool parse_qchar_face_shapes(const uint8_t* data, size_t size, HeadShapes& out, std::string* why);
// The section alone ("QFM1" at data[0]) for a mesh of `vertex_count` vertices: a MetaHuman head's shapes are a file of their own
// beside its .qchar (assets/people_mh/mh_<who>_head_lod<n>.qfm, tools/character/mh_face_shapes.py). false and `why` set: bad.
bool parse_face_shapes_section(const uint8_t* data, size_t size, uint32_t vertex_count, HeadShapes& out, std::string* why);

// FACIAL HAIR ON THE SHAPES (2026-12-08, MetaHumans stage 5): which head vertices each facial-hair card vertex follows -
// assets/people_mh/mh_<who>_hair_lod<n>.qfb (tools/character/mh_beard.py), beside the hair file whose LAST vertices are the cards:
//   "QFB1", u32 hair vertices, u32 head vertices, u32 first, u32 count (= hair - first), count x u32:
//   bits 0..13 the head vertex the card vertex lies on, 14..27 the one its card's root lies on, 28..31 t / 15 (root's share);
//   0xFFFFFFFF follows nothing. cube_skin.vert: delta = mix(delta[own], delta[root], t) of the head's shaped output.
struct FaceBind {
    uint32_t first = 0;
    std::vector<uint32_t> bind;             // per hair vertex from `first`
    bool empty() const { return bind.empty(); }
};
constexpr uint32_t kBindNone = 0xFFFFFFFFu;
inline uint32_t bind_own(uint32_t b) { return b & 16383u; }
inline uint32_t bind_root(uint32_t b) { return (b >> 14) & 16383u; }
inline float bind_t(uint32_t b) { return float(b >> 28) / 15.0f; }
// false and `why` set: a bad file, or one made for other meshes (hair / head vertex counts differ: a cook since)
bool parse_face_bind(const uint8_t* data, size_t size, uint32_t hair_vertices, uint32_t head_vertices, FaceBind& out, std::string* why);

float half_to_float(uint16_t h);
uint16_t float_to_half(float f);

// THE EXPRESSION'S EIGHT CHANNELS (npc_world.cpp kEmotions: smile, wide, furrow, cheek, nose, jaw (radians),
// brow, lid) as face-unit weights, added into w (which the caller zeroes): smile -> mouthSmile (its negative:
// mouthFrown), wide -> mouthStretch (negative: pucker + funnel), furrow -> browDown (negative: browInnerUp),
// cheek -> cheekSquint, nose -> noseSneer + mouthUpperUp, jaw -> jawOpen, brow -> browOuterUp + browInnerUp
// (negative: browDown), lid -> eyeBlink part way (negative: eyeWide).
void emotion_weights(const float face[8], float w[kWeights]);

// VISEMES as face units (the mouth shapes of speech; for the talk demo and a text-driven talk until audio drives
// the face): "sil", "PP" (p b m), "FF" (f v), "TH", "DD" (t d), "kk" (k g), "CH" (ch j sh), "SS" (s z), "nn" (n l),
// "RR" (r), "aa", "E", "I", "O", "U". Adds strength x the viseme into w; false for an unknown name.
bool viseme_weights(std::string_view name, float strength, float w[kWeights]);

// A spoken line as visemes in time: "aa:0.12 PP:0.08 ..." (name:seconds, blanks between). The demo's input.
struct VisemeKey { std::string name; float t0 = 0.0f, dur = 0.0f; };
std::vector<VisemeKey> parse_viseme_track(std::string_view text);
// The weights at time t of a track (each viseme eased in and out over its neighbours, as lips move: co-articulation).
void track_weights(const std::vector<VisemeKey>& track, float t, float w[kWeights]);

}  // namespace vibe::facemorph
