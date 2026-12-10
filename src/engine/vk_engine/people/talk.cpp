// TALKING TO PEOPLE (2026-12-07, the owner: "walk up to the barkeeper at the beach bar, press E, she says 'Hello
// stranger, how can I help you?', then 3 options ... on each line the camera cuts film-style in front of the NPC.
// Make it feel cinematic and polished").
//
// The rules are game/dialog.h (the text format, the runner, the mouth from the text) and game/film_shot.h (the shots,
// the 180-degree line, framing on the thirds, the handheld drift); the words are assets/world/*.dialog. Here:
//   talk_use    E within kReach of somebody a dialogue belongs to ("who") and looked at: the talk begins. She is held
//               by the NPC world (npc::World::hold: she stops, turns to the player, her day waits), the weapon goes
//               away, the third-person body is shown (tps.cpp) and the camera blends to the first shot (0.8 s).
//   talk_input  while it runs the game gets no keys: E / Enter / Space / left click / pad A finish the line's
//               typing or go on; the choices by up / down (keys, stick, D-pad), 1 - 4, the mouse (the cursor is
//               free while they are shown) and A / Enter / a click; Esc / pad B end the talk. After the end the
//               keys that ended it are swallowed until let go (E would begin it again, Esc would open the menu).
//   talk_tick   the runner's phases -> the camera's shot (her lines: the shot the line asks for, a close-up by
//               default; the choices and the player's answer: the reverse over her shoulder; the serve: the
//               two-shot), the shots kept clear of walls and the counter (a ray from the head framed to the
//               camera), the cut told to the upscaler, the blend back at the end; what she does (TalkPerson,
//               read by npc_world.cpp): eyes on the player, the line's gesture at its start (a nod, the talking
//               hand, a point, a shrug, a wave, a laugh), the face of the line's mood, the jaw and lips following
//               the letters (dialog.h mouth_at), the serve (to the back bar mixing, back with the glass, the hand
//               out to the counter, the glass stays there); the world's sound a little lower; a soft key and fill
//               light on her face.
//   talk_hud    the [E] TALK prompt; in a talk the letterbox bars, the subtitles (speaker's name, the line typed
//               out on the mouth's clock), the choices in the pause menu's look, cash paid.
// MULTIPLAYER: the talk is the local player's own. On the host the person is held (the others see her stand and
// turn to him); on a client the host's NPC world goes on - she may walk off (the talk then ends). Not sent: the
// host is not told that she is busy (no message for it exists yet).
// Hooks: VIBE_TEST_TALK=<frame> (starts a talk with the nearest talkable person within 8 m), VIBE_TEST_TALK_PICK=2,1
// (the choices taken in turn, 1 = the first; when they run out the first), VIBE_TEST_TALK_SHOTS=<tag> (pictures
// build/trshot/talk_<tag>_NN_<what>.png at each line, choice, answer, the serve and the end - with the HUD - and the
// game closes after the end), VIBE_LOG_TALK=1 (the camera each second), VIBE_TEST_TALK_CLOSE=1 (every line a close-up),
// VIBE_NO_VOICE=1 (the recordings are not played: the mouth follows the text).
//
// VOICES (2026-12-07): a node's `sound` (assets/voice/<who>/<node>.ogg) is played from her mouth through ONE stream of
// the spatialiser for the whole talk (a stream starting rises over ~0.1 s: started with the talk, the lines' first
// syllables are not swallowed); the line's length is the recording's (dialog.h line_hold / text_clock), a key during
// it stops it and goes on. Her face follows the curve baked from the recording (<node>.face, engine/face_curve.h:
// the audio-to-face network's 52 face units, added to the line's mood - talk_face_add, read by people/face_morph.cpp);
// a face without shapes (not among the nearest full-detail ones) gets the curve's jaw and lips on the bones. The
// recordings are decoded on a worker when the [E] prompt first shows, and let go 30 s after the last talk.
//
// THE PLAYER SPEAKS (2026-12-10, the owner: "this time I also want that our player speaks"): a choice taken is SAID
// (Phase::Answer). Its words are the choice's `line` (else its text), its recording the choice's `voice` - the man's
// body's; the woman's body plays the same name from the folder beside it (dialog.h player_voice_file: voice/hero ->
// voice/heroine). The talk's one stream moves to HIS mouth for it; the camera cuts to the reverse shot (over her
// shoulder onto his face, kept clear by the same rays), the key and fill light go to his face, the subtitle is typed
// to the recording, and his face follows the curve baked from it: the own body's head is given a face-shape slot
// while a talk runs (face_morph.cpp asks talk_face_own; player_body.cpp draws the head with it). While the choices
// are shown the camera stays on HER (over his shoulder), so the cut to him is his line. No recording (no file,
// VIBE_NO_VOICE): the words alone for a reading time.
// LIP SYNC (the same date; "more with closed lips ... super realistic"): the curve is sampled kFaceLead ahead of the
// line's clock (the lips move a frame or two before the sound, as they do), shaped by facemorph::talk_gain_mh (less
// jaw, sealed p / b / m, shut in the pauses - face_curve.h) and a live face is laid over it: blinks, small eye
// darts, the brows and cheeks lifting a little on a stressed syllable (engine/talk_calm.h "A LIVE FACE").
// VIBE_LOG_TALK prints the sound's position against the face's clock once a second.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/talk.h"
#include "engine/talk_calm.h"
#include "engine/vk_engine/state/tps.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/physics_world.h"
#include "engine/window.h"
#include "engine/log.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/face_curve.h"
#include "engine/jobs.h"
#include "game/collision.h"
#include "npc/npc.h"
#include "anim/person_style.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

long long& player_cash();      // (race_game.cpp: the one wallet)

namespace {
namespace dlg = game::dialog;
namespace film = game::film;

constexpr float kReach = 2.6f;           // metres (on the ground) from the player to somebody he can talk to
constexpr float kLookCos = 0.80f;        // ... and looked at: within 37 degrees of the view
constexpr float kBlendS = 0.8f;          // the camera's way in and out
constexpr float kServeS = 5.6f;          // the serve, from the line's end to the glass on the counter and her back
constexpr float kFaceLead = 0.02f;       // seconds the face is sampled ahead of the line's clock: a drawn frame is on screen a frame later, the curve itself already leads the sound as lips do (bake: 1 - 5 frames)

float g_duck = 1.0f;                     // the world's sound (pilot.cpp multiplies the mix by it)
struct TalkLight { bool on = false; glm::vec3 face{0.0f}, key{0.0f}, fill{0.0f}; float k = 0.0f; };
TalkLight g_light;

// ---- voices (see the head of the file)
constexpr int kVoiceRate = 48000;
constexpr float kVoiceLead = 0.3f;       // the stream's first seconds: silence (its gain rises), the first line waits for them
const sound_space::Shape kVoiceShape{ 4.0f, 16000.0f, 40.0f, 0.0f, sound_space::kAirHalfM };      // (full loudness within 4 m: every shot of the talk hears her the same)
struct VoiceClip {
    std::vector<int16_t> pcm;            // mono at kVoiceRate
    float seconds = 0.0f;
    facemorph::FaceCurve face;           // empty: none baked
};
struct VoiceReader {                     // what the audio thread reads: the line's clip from its start, a gain
    std::atomic<const VoiceClip*> clip{ nullptr };
    std::atomic<uint32_t> seq{ 0 };
    std::atomic<float> gain{ 1.0f };
    std::atomic<uint64_t> at{ 0 };       // samples played of the clip (the log's check)
    uint32_t seen = 0; size_t pos = 0; float g = 1.0f;
    // AUDIO THREAD
    size_t read(float* out, size_t n) {
        const uint32_t sq = seq.load(std::memory_order_acquire);
        if (sq != seen) { seen = sq; pos = 0; }
        const VoiceClip* c = clip.load(std::memory_order_acquire);
        const float tg = gain.load(std::memory_order_relaxed);
        const float k = 1.0f - std::exp(-1.0f / (0.012f * float(kVoiceRate)));      // (a stopped line fades in ~30 ms)
        for (size_t i = 0; i < n; ++i) {
            g += (tg - g) * k;
            out[i] = c && pos < c->pcm.size() ? float(c->pcm[pos++]) * (g / 32768.0f) : 0.0f;
        }
        at.store(pos, std::memory_order_relaxed);
        return n;
    }
};
size_t voice_read(void* u, float* out, size_t n) { return static_cast<VoiceReader*>(u)->read(out, n); }
struct Voices {
    std::map<std::string, std::shared_ptr<VoiceClip>> clips;                        // by the node's `sound`; null: could not be read
    std::map<std::string, std::future<std::shared_ptr<VoiceClip>>> loading;
    VoiceReader rd;
    uint32_t snd = 0;                    // the talk's stream (0: none)
    float age = 0.0f;                    // seconds it has run
    const VoiceClip* line = nullptr;     // this line's recording (nullptr: the line has none)
    bool playing = false;                // it has been started
    float idle = 0.0f;                   // seconds without a talk or a prompt (the clips are let go after 30)
    // the face this frame (talk_face_add)
    bool face_on = false;
    uint16_t face_view = 0xFFFF;
    float face[facemorph::kWeights] = {};
    // the player's own face this frame (talk_face_own): his line's curve, and the live face over it
    bool own_on = false;                 // a talk runs: the own head wants a face-shape slot
    float own_face[facemorph::kWeights] = {};
    float stress = 0.0f, own_stress = 0.0f;      // the speaker's stress, eased (brows and cheeks; talk_calm.h)
};
Voices& V() { static Voices v; return v; }
bool voice_off() { static const bool off = std::getenv("VIBE_NO_VOICE") != nullptr; return off; }      // VIBE_NO_VOICE=1: a talk's recorded lines are not played (the mouth follows the text, as before the voices)

// (a worker) a recording and its face's curve
std::shared_ptr<VoiceClip> voice_load(std::string sound) {
    jobs::Background bg;
    int rate = 0, ch = 0;
    std::vector<int16_t> all;
    const std::string path = "assets/" + sound;
    if (!AudioEngine::decode_file(path.c_str(), rate, ch, all) || ch < 1 || rate < 8000) { log::warnf("[talk] voice %s could not be read", path.c_str()); return nullptr; }
    auto c = std::make_shared<VoiceClip>();
    const size_t fr = all.size() / size_t(ch);
    const size_t out_n = size_t(double(fr) * double(kVoiceRate) / double(rate));
    c->pcm.resize(out_n);
    for (size_t i = 0; i < out_n; ++i) {      // (mono; another rate stepped through linearly)
        const double p = double(i) * double(rate) / double(kVoiceRate);
        const size_t a = std::min(size_t(p), fr - 1), b = std::min(a + 1, fr - 1);
        const float x = float(p - double(a));
        float sa = 0.0f, sb = 0.0f;
        for (int k = 0; k < ch; ++k) { sa += float(all[a * size_t(ch) + size_t(k)]); sb += float(all[b * size_t(ch) + size_t(k)]); }
        c->pcm[i] = int16_t(std::clamp((sa + (sb - sa) * x) / float(ch), -32767.0f, 32767.0f));
    }
    c->seconds = float(out_n) / float(kVoiceRate);
    std::string fp = path;
    if (const size_t dot = fp.rfind('.'); dot != std::string::npos) fp.resize(dot);
    fp += ".face";
    if (std::ifstream f(fp, std::ios::binary); f) {
        std::stringstream ss; ss << f.rdbuf();
        std::string err;
        if (!facemorph::parse_face_curve(ss.str(), c->face, err)) { log::warnf("[talk] %s: %s", fp.c_str(), err.c_str()); c->face = {}; }
    }
    return c;
}
// Every recording of a dialogue: loading begun (on workers).
void voice_prefetch(const dlg::Dialog& d, bool woman) {
    if (voice_off()) return;
    Voices& S = V();
    S.idle = 0.0f;
    auto want = [&](const std::string& sound) {
        if (!sound.empty() && !S.clips.count(sound) && !S.loading.count(sound))
            S.loading[sound] = std::async(std::launch::async, voice_load, sound);
    };
    for (const dlg::Node& n : d.nodes) {
        want(n.sound);
        for (const dlg::Choice& c : n.choices) want(dlg::player_voice_file(c, woman));      // (the player's own lines, for his body)
    }
}
// A line's face from its recording's curve at `lt` seconds into the line: sampled kFaceLead ahead, faded in and out
// at the recording's ends (the network's first and last frames are not quite at rest). Returns the fade (0: nothing).
float voice_face(const VoiceClip& vc, float lt, float* w) {
    for (int k = 0; k < facemorph::kWeights; ++k) w[k] = 0.0f;
    const float g = glm::smoothstep(0.0f, 0.05f, lt + kFaceLead) * (1.0f - glm::smoothstep(vc.seconds - 0.04f, vc.seconds + 0.09f, lt));
    if (g > 0.0f) vc.face.add(lt + kFaceLead, w, g);
    return g;
}
// A recording now (waits for its worker if it is not done yet). nullptr: none / not readable.
const VoiceClip* voice_get(const std::string& sound, bool wait) {
    Voices& S = V();
    if (auto it = S.clips.find(sound); it != S.clips.end()) return it->second.get();
    auto lt = S.loading.find(sound);
    if (lt == S.loading.end()) return nullptr;
    if (!wait && lt->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
    S.clips[sound] = lt->second.get();
    S.loading.erase(lt);
    return S.clips[sound].get();
}

// The kinds of person a dialogue's `who` can name.
bool is_who(const std::string& who, const npc::View& v) {
    if (v.kind != npc::Kind::Person || v.hidden) return false;
    if (who == "beach_bartender") return npc::dress_of(v.look) == npc::Dress::Beach && (v.look & 0x88u) == 0x88u;
    return false;
}
bool can_talk_now(const npc::View& v) {
    return v.act == npc::Act::None && npc::mood_of(v.mood) == npc::Mood::Calm &&
           (v.pose == npc::Pose::Stand || v.pose == npc::Pose::Work || (v.pose == npc::Pose::Walk && std::abs(v.speed) < 0.8f));
}
int drink_kind(const std::string& what) {
    if (what.find("Lime") != std::string::npos) return 1;
    if (what.find("Sling") != std::string::npos) return 2;
    if (what.find("Lemonade") != std::string::npos) return 3;
    return 0;
}
float env(float t, float a, float b) {      // 0 -> 1 -> 0 over [a, b]
    if (t <= a || t >= b) return 0.0f;
    return std::sin(3.14159265f * (t - a) / (b - a));
}
std::string upper(std::string s) { for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c))); return s; }
}  // namespace

float talk_world_duck_() { return g_duck; }

// (people/face_morph.cpp, per shaped face) The spoken line's face-unit weights added for the person talked to.
// `person`: MpAvatar::person (1 + view id x 256 + ...).
void talk_face_add_(uint32_t person, float* w) {
    const Voices& S = V();
    if (!S.face_on || !person || ((person - 1u) >> 8) != uint32_t(S.face_view)) return;
    for (int k = 0; k < facemorph::kWeights; ++k) w[k] += S.face[k];
}

// (people/face_morph.cpp) The local player's own face in a talk: false when no talk runs (his head needs no slot).
bool talk_face_own_(float* w) {
    const Voices& S = V();
    if (!S.own_on) return false;
    for (int k = 0; k < facemorph::kWeights; ++k) w[k] += S.own_face[k];
    return true;
}

// (lights.cpp light_list_gather) A soft key from the camera's side and above, a dimmer fill from the other side:
// diffuse light sprites with a cone, so they light her face and little else.
void talk_lights_add_() {
    if (!g_light.on || g_light.k < 0.01f) return;
    const float k = g_light.k;
    LightIn key;
    key.pos = g_light.key; key.reach = 3.2f; key.falloff = 2.0f; key.size = 0.35f; key.flags = kVlSprite;
    key.col = glm::vec3(1.0f, 0.90f, 0.78f) * (1.1f * k);
    key.dir = glm::normalize(g_light.face - g_light.key); key.cos_outer = std::cos(glm::radians(32.0f)); key.cos_inner = std::cos(glm::radians(14.0f));
    light_list_add(key);
    LightIn fill = key;
    fill.pos = g_light.fill; fill.col = glm::vec3(0.80f, 0.88f, 1.0f) * (0.45f * k);
    fill.dir = glm::normalize(g_light.face - g_light.fill);
    light_list_add(fill);
}

// ---------------------------------------------------------------------------------------------
// Who can be talked to, and where her head is.
// ---------------------------------------------------------------------------------------------
namespace {
template <class TS> void talk_load(TS& T) {
    T.loaded = true;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator("assets/world", ec)) {
        if (e.path().extension() != ".dialog") continue;
        std::ifstream f(e.path(), std::ios::binary);
        std::stringstream ss; ss << f.rdbuf();
        std::string err;
        const size_t n0 = T.dialogs.size();
        if (!dlg::parse(ss.str(), T.dialogs, err)) { T.dialogs.resize(n0); log::errorf("[talk] %s: %s", e.path().string().c_str(), err.c_str()); continue; }
        log::infof("[talk] %s: %d dialogue(s)", e.path().string().c_str(), int(T.dialogs.size() - n0));
    }
}
}  // namespace

// The free length of the segment a -> b (the physics' bodies, the player's static boxes).
static float talk_free(const PhysicsWorld* ph, const std::vector<collision::AABB>& boxes, size_t n_static, glm::vec3 a, glm::vec3 b) {
    const glm::vec3 d = b - a;
    const float len = glm::length(d);
    if (len < 1e-3f) return 0.0f;
    float best = len;
    if (ph) { const PhysicsWorld::RayHit h = ph->raycast(a, d / len, len); if (h.hit) best = std::min(best, h.distance); }
    for (size_t i = 0; i < std::min(n_static, boxes.size()); ++i) {
        float t;
        if (collision::segment_aabb(a, b, boxes[i].min, boxes[i].max, t) && t > 0.0f) best = std::min(best, t * len);
    }
    return best;
}

// The place's triangles within the box lo .. hi (what can stand between the film camera and a face: the counter's
// things, posts, the roof's edge) - film_shot.h "A CLEAR VIEW OF THE FACE".
static void talk_sight_gather(const std::vector<game::LevelMesh>& meshes, glm::vec3 lo, glm::vec3 hi, std::vector<glm::vec3>& out) {
    out.clear();
    for (const game::LevelMesh& m : meshes) {
        if (m.idx.empty() || m.verts.empty() || glm::any(glm::greaterThan(m.bmin, hi)) || glm::any(glm::lessThan(m.bmax, lo))) continue;
        for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
            const glm::vec3 a = m.verts[m.idx[i]].p, b = m.verts[m.idx[i + 1]].p, c = m.verts[m.idx[i + 2]].p;
            const glm::vec3 tmin = glm::min(a, glm::min(b, c)), tmax = glm::max(a, glm::max(b, c));
            if (glm::any(glm::greaterThan(tmin, hi)) || glm::any(glm::lessThan(tmax, lo))) continue;
            out.push_back(a); out.push_back(b); out.push_back(c);
        }
    }
}
// The first of those triangles (its first corner's index) the segment a -> b passes through; -1: none.
static long talk_sight_hit(const std::vector<glm::vec3>& tris, glm::vec3 a, glm::vec3 b) {
    const glm::vec3 smin = glm::min(a, b), smax = glm::max(a, b);
    for (size_t i = 0; i + 2 < tris.size(); i += 3) {
        const glm::vec3 &t0 = tris[i], &t1 = tris[i + 1], &t2 = tris[i + 2];
        if (glm::any(glm::greaterThan(glm::min(t0, glm::min(t1, t2)), smax)) || glm::any(glm::lessThan(glm::max(t0, glm::max(t1, t2)), smin))) continue;
        if (game::film::segment_hits_tri(a, b, t0, t1, t2)) return long(i);
    }
    return -1;
}
static bool talk_sight_clear(const std::vector<glm::vec3>& tris, glm::vec3 a, glm::vec3 b) { return talk_sight_hit(tris, a, b) < 0; }

// (player_body.cpp / src/anim: the player's body language while he speaks) Is the player saying his line, and how
// strongly right now - 0 .. 1, the eased stress of the line's face curve (0 on an unvoiced line).
bool VulkanEngine::talk_player_speaking(float* energy) const {
    const bool on = talk_ && talk_->run.active() && !talk_->leaving && talk_->run.phase == dlg::Phase::Answer && talk_->line_t >= 0.0f;
    if (energy) *energy = on ? V().own_stress : 0.0f;
    return on;
}

const TalkPerson* VulkanEngine::talk_person(uint16_t view_id) const {
    if (!talk_ || talk_->person.id == 0xFFFF || talk_->person.id != view_id) return nullptr;
    return &talk_->person;
}

bool VulkanEngine::talk_active() const { return talk_ && (talk_->run.active() || talk_->blend > 0.0f); }

float VulkanEngine::talk_dof(float& focus) const {
    if (!talk_active()) return 0.0f;
    const TalkState& T = *talk_;
    const float k = film::ease(T.blend);
    // (sharp on the face framed; how shallow by the lens: the close-up most)
    const glm::vec3 subj = T.cam.subject;
    focus = std::max(glm::distance(T.cam.eye, subj), 0.6f);
    const float amount = T.shot == dlg::Shot::Close ? 0.9f : T.shot == dlg::Shot::Two || T.shot == dlg::Shot::Wide ? 0.45f : 0.7f;
    return amount * k;
}

bool VulkanEngine::talk_glass(glm::mat4& at, int& kind) const {
    if (!talk_ || !talk_->glass_on) return false;
    at = glm::translate(glm::mat4(1.0f), talk_->glass_at);
    kind = talk_->glass_kind;
    return true;
}

// The head of somebody drawn (the posed head joint), or where it would be.
template <class Bodies, class People, class Bones>
static bool talk_head_of(const Bodies& bodies, const People* people, const Bones& bones, int head, uint16_t id, glm::vec3& out) {
    for (const auto& a : bodies) {
        if (!a.id || !a.drawn || !a.person || ((a.person - 1u) >> 8) != uint32_t(id)) continue;
        if (head < 0 || a.pose_rows.size() < size_t(head + 1) * 3) return false;
        const PersonLook L = people_look(a.person, a.dress);
        const glm::mat4 bm = a.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
        const glm::vec4* r = &a.pose_rows[size_t(head) * 3];
        const bool built = a.build > 0 && a.build < kPeopleBuilds && people && people->build_joints[a.build].size() > size_t(head);
        const glm::vec3 rest = built ? people->build_joints[a.build][size_t(head)] : bones[size_t(head)].head;
        const glm::vec3 posed(glm::dot(glm::vec3(r[0]), rest) + r[0].w, glm::dot(glm::vec3(r[1]), rest) + r[1].w, glm::dot(glm::vec3(r[2]), rest) + r[2].w);
        out = glm::vec3(bm * glm::vec4(posed, 1.0f)) + glm::vec3(0.0f, 0.07f, 0.0f);      // (the joint is at the skull's base: the eyes a little over it)
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Starting and ending.
// ---------------------------------------------------------------------------------------------
namespace {
// The talkable person nearest in front of the player (need_look: within the view's cone too). -1: none.
int talk_find(const std::vector<npc::View>& views, const std::vector<dlg::Dialog>& dialogs, glm::vec3 feet, glm::vec3 eye, glm::vec3 fwd,
              float reach, bool need_look, int& dialog_out) {
    int best = -1; float bd = 1e9f;
    for (size_t i = 0; i < views.size(); ++i) {
        const npc::View& v = views[i];
        if (v.kind != npc::Kind::Person || v.hidden || !can_talk_now(v)) continue;
        const float d = glm::length(glm::vec2(v.pos.x - feet.x, v.pos.z - feet.z));
        if (d > reach || std::abs(v.pos.y - feet.y) > 1.6f) continue;
        int di = -1;
        for (size_t k = 0; k < dialogs.size() && di < 0; ++k) if (is_who(dialogs[k].who, v)) di = int(k);
        if (di < 0) continue;
        const glm::vec3 head = v.pos + glm::vec3(0.0f, 1.55f, 0.0f);
        const float c = glm::dot(glm::normalize(head - eye), fwd);
        if (need_look && c < kLookCos) continue;
        const float score = d - 2.0f * c;
        if (score < bd) { bd = score; best = int(i); dialog_out = di; }
    }
    return best;
}
}  // namespace

bool VulkanEngine::talk_use() {
    if (!talk_) talk_ = new TalkState();
    TalkState& T = *talk_;
    if (!T.loaded) talk_load(T);
    if (talk_active() || T.dialogs.empty() || state_ != State::Playing) return false;
    if (jeep_driving() || jeep_ride_ >= 0 || pilot_flying() || car_entry_busy() || sleep_busy() || seat_busy() || fly_mode_) return false;      // (on a seat: E gets him up - player/seat.cpp)
    int di = -1;
    const int vi = talk_find(npc_views_, T.dialogs, player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f), player_.eye_position(), player_.forward(),
                             T.test_force ? 8.0f : kReach, !T.test_force, di);      // (the test hook: within 8 m, wherever he looks)
    if (vi < 0) return false;
    const npc::View& v = npc_views_[size_t(vi)];
    T.dlg = di; T.who = v.id;
    // ROOM AT THE COUNTER: somebody else standing or sitting within kElbow of the player (a guest on the next stool)
    // would stand in him in the film's shots - he steps aside from them by what is missing, if the way is free.
    {
        constexpr float kElbow = 0.75f;
        for (const npc::View& o : npc_views_) {
            if (o.kind != npc::Kind::Person || o.hidden || o.id == v.id || std::abs(o.pos.y - (player_.position.y - game::Player::kHalfExtents.y)) > 1.2f) continue;
            glm::vec3 d(player_.position.x - o.pos.x, 0.0f, player_.position.z - o.pos.z);
            const float l = glm::length(d);
            if (l >= kElbow) continue;
            // (aside: along the counter - across the line to her - on the side away from the guest)
            const glm::vec3 ax = film::axis(v.pos, player_.position);
            glm::vec3 side = glm::cross(ax, glm::vec3(0.0f, 1.0f, 0.0f));
            if (glm::dot(side, d) < 0.0f) side = -side;
            const float need = kElbow - l + 0.05f;
            const glm::vec3 to = player_.position + side * need;
            if (talk_free(physics_.get(), tick_aabbs_, tick_static_count_, player_.position, to + side * 0.3f) >= need + 0.29f) {
                log::infof("[talk] a guest %.2f m from the player: he steps %.2f m aside", double(l), double(need));
                player_.position = to;
            } else log::infof("[talk] a guest %.2f m from the player, no room to step aside", double(l));
            break;
        }
    }
    const dlg::Dialog& D = T.dialogs[size_t(di)];
    T.name = D.name; T.role = D.role;
    T.run = dlg::Runner{};
    T.run.start(D, player_cash());
    T.t = 0.0; T.line_t = 0.0f; T.calm_seq = 0; T.calm_at = -100.0; T.seen_entered = -1; T.seen_phase = dlg::Phase::Done;
    T.blend = 0.0f; T.leaving = false; T.heads_set = false; T.cut = false;
    T.was_tps = tps_ && tps_->on;
    T.start_eye = T.was_tps ? tps_->cam : player_.eye_position();
    T.start_fwd = player_.forward(); T.start_fov = view_fov_deg_;
    T.was_holstered = holstered_; holstered_ = true; flashlight_on_ = false;
    T.player_yaw0 = player_.yaw;
    T.sel = 0; for (float& a : T.sel_anim) a = 0.0f;
    T.serve_t = -1.0f; T.paid_t = -10.0f;
    T.prev_e = true; T.prev_esc = false; T.prev_fire = false; T.prev_nav = InputFrame::Nav{};
    // the 180-degree line's side: the one with more room for the over-the-shoulder and the close-up
    {
        const glm::vec3 N = v.pos + glm::vec3(0.0f, 1.58f, 0.0f), P = player_.eye_position();
        const float aspect = float(swapchain_extent_.width) / float(std::max(1u, swapchain_extent_.height));
        float room[2] = { 0.0f, 0.0f };
        for (int s = 0; s < 2; ++s) {
            const float side = s ? -1.0f : 1.0f;
            for (dlg::Shot sh : { dlg::Shot::Ots, dlg::Shot::Close, dlg::Shot::Reverse }) {
                const film::Pose p = film::shot(sh, N, P, side, aspect);
                const float full = glm::distance(p.pivot, p.eye);
                room[s] += talk_free(physics_.get(), tick_aabbs_, tick_static_count_, p.pivot, p.eye) / std::max(full, 1e-3f);
            }
        }
        T.side = room[1] > room[0] + 0.05f ? -1.0f : 1.0f;
        // what could stand between the lens and her face: the place's triangles round the two, from below the
        // counter's top to over the wide shot's lens (film_shot.h "A CLEAR VIEW OF THE FACE")
        const auto t0 = std::chrono::steady_clock::now();
        talk_sight_gather(world_.meshes, glm::min(N, P) - glm::vec3(3.8f, 0.7f, 3.8f), glm::max(N, P) + glm::vec3(3.8f, 1.1f, 3.8f), T.sight_tris);
        // (a streamed place - the beach and its bar since 2026-12-10 - has no triangles in world_.meshes: its own come
        //  from its model files on a worker and are added when they are in, the shot fitted again then)
        T.sight_job = pkg_triangles_near(glm::min(N, P) - glm::vec3(3.8f, 0.7f, 3.8f), glm::max(N, P) + glm::vec3(3.8f, 1.1f, 3.8f));
        T.fix = {}; T.refit = true;
        // VIBE_TALK_SIGHT_SWEEP=1: which plain shots would see her face blocked if the player stood elsewhere along the
        // counter (standing and crouched, both sides of the line), and by what (the blocking triangle's middle)
        if (std::getenv("VIBE_TALK_SIGHT_SWEEP")) {      // VIBE_TALK_SIGHT_SWEEP=1: at a talk's start, the plain shots' view of her face from player stands along the counter, and what blocks it
            const glm::vec3 feet_p = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
            for (float eye_h : { 1.65f, 0.98f })
                for (float dz = -2.5f; dz <= 2.51f; dz += 0.5f)
                    for (float dx : { 1.4f, 1.8f }) {
                        const glm::vec3 Pq(N.x + dx, feet_p.y + eye_h, N.z + dz);
                        if (glm::length(glm::vec2(Pq.x - N.x, Pq.z - N.z)) > kReach) continue;
                        std::string row;
                        for (float sd : { 1.0f, -1.0f })
                            for (dlg::Shot sh : { dlg::Shot::Ots, dlg::Shot::Close, dlg::Shot::Two, dlg::Shot::Wide }) {
                                const film::Pose p = film::shot(sh, N, Pq, sd, aspect);
                                const long h = talk_sight_hit(T.sight_tris, p.eye, p.eye + (N - p.eye) * (1.0f - 0.10f / std::max(glm::distance(N, p.eye), 0.2f)));
                                char b[96];
                                if (h < 0) std::snprintf(b, sizeof(b), " %d%c:ok", int(sh), sd > 0 ? '+' : '-');
                                else {
                                    const glm::vec3 c = (T.sight_tris[size_t(h)] + T.sight_tris[size_t(h) + 1] + T.sight_tris[size_t(h) + 2]) / 3.0f;
                                    std::snprintf(b, sizeof(b), " %d%c:HIT(%.2f %.2f %.2f)", int(sh), sd > 0 ? '+' : '-', double(c.x), double(c.y - feet_p.y), double(c.z));
                                }
                                row += b;
                            }
                        log::infof("[talk] sweep player at +%.1f %+.1f, eye %.2f:%s", double(dx), double(dz), double(eye_h), row.c_str());
                    }
        }
        log::infof("[talk] %zu triangles near the two for the camera's view (%.1f ms)", T.sight_tris.size() / 3,
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    if (npc_ && !npc_->replica()) npc_->hold(int(v.id), true, player_.eye_position());
    // her voice: the recordings (loading since the prompt showed), one stream for the whole talk
    T.player_woman = player_build_ >= kBuildMh && people_ && people_->mh_rig[player_build_ - kBuildMh].female;
    voice_prefetch(D, T.player_woman);
    if (Voices& S = V(); world_sound_ && !voice_off() && !S.snd) {
        S.rd.clip.store(nullptr, std::memory_order_release);
        S.snd = world_sound_->stream_start("talk voice", voice_read, &S.rd, kVoiceRate, kVoiceShape);
        S.age = 0.0f; S.line = nullptr; S.playing = false;
    }
    log::infof("[talk] begins: '%s' with %s (view %d) at (%.1f %.1f %.1f), %.1f m away; the line's side %+.0f", D.id.c_str(), D.name.c_str(), int(v.id),
               double(v.pos.x), double(v.pos.y), double(v.pos.z), double(glm::length(glm::vec2(v.pos.x - player_.position.x, v.pos.z - player_.position.z))), double(T.side));
    return true;
}

// ---------------------------------------------------------------------------------------------
// The keys.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::talk_input(InputFrame& in, float /*dt*/) {
    if (!talk_) return;
    TalkState& T = *talk_;
    auto blank = [&]() {
        const InputFrame::Nav nav = in.nav;
        const bool pad = in.using_pad, padc = in.pad_connected, shot = in.screenshot;
        in = InputFrame{};
        in.nav = nav; in.using_pad = pad; in.pad_connected = padc; in.screenshot = shot;
    };
    if (!talk_active()) {
        if (T.swallow) {      // (what ended the talk is still held: not the game's yet)
            if (in.edit_key || in.menu_key || in.fire_held || in.nav.accept || in.nav.back || in.weapon1 || in.weapon2 || in.weapon3) {
                in.edit_key = in.menu_key = in.fire = in.fire_held = in.jump = in.crawl = in.weapon1 = in.weapon2 = in.weapon3 = false;
            } else T.swallow = false;
        }
        return;
    }
    const bool e_edge = in.edit_key && !T.prev_e;
    const bool esc_edge = in.menu_key && !T.prev_esc;
    const bool click = in.fire_held && !T.prev_fire;
    const bool acc = in.nav.accept && !T.prev_nav.accept;
    const bool back = in.nav.back && !T.prev_nav.back && in.using_pad;      // (pad B; on the keyboard Backspace is not an end)
    const bool up = in.nav.up && !T.prev_nav.up, down = in.nav.down && !T.prev_nav.down;
    const bool num[3] = { in.weapon1 && !T.prev_n[0], in.weapon2 && !T.prev_n[1], in.weapon3 && !T.prev_n[2] };
    T.prev_e = in.edit_key; T.prev_esc = in.menu_key; T.prev_fire = in.fire_held; T.prev_nav = in.nav;
    T.prev_n[0] = in.weapon1; T.prev_n[1] = in.weapon2; T.prev_n[2] = in.weapon3;
    blank();
    if (T.leaving || !T.run.active()) return;
    long long& cash = player_cash();
    if (esc_edge || back) {
        log::info("[talk] ended by the player (Esc)");
        T.run.stop();
        return;
    }
    switch (T.run.phase) {
    case dlg::Phase::Line: {
        if (e_edge || click || acc) {
            if (V().line) {                                    // (a recorded line: it stops, the talk goes on)
                V().rd.gain.store(0.0f, std::memory_order_relaxed);
                V().face_on = false;
                log::infof("[talk] the line skipped at %.2f s of %.2f", double(T.line_t), double(V().line->seconds));
                T.run.line_done(cash);
                break;
            }
            const float said = dlg::speak_length(T.run.at().say);
            if (T.line_t < said) T.line_t = said;              // (first press: the whole line at once)
            else T.run.line_done(cash);
        }
        break; }
    case dlg::Phase::Choices: {
        const int n = int(T.run.at().choices.size());
        if (T.choices_t < 0.25f) break;                       // (a press that ended the line is not a choice)
        if (up) T.sel = (T.sel + n - 1) % n;
        if (down) T.sel = (T.sel + 1) % n;
        // the mouse: the entry under it (the cursor is free while the choices are shown: talk_hud keeps their boxes)
        if (!in.using_pad && imgui_initialized_) {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            if (mp.x != T.mouse_x || mp.y != T.mouse_y) {
                T.mouse_x = mp.x; T.mouse_y = mp.y;
                for (int i = 0; i < n; ++i) if (T.sel_box[i][3] > T.sel_box[i][1] && mp.x >= T.sel_box[i][0] && mp.x <= T.sel_box[i][2] && mp.y >= T.sel_box[i][1] && mp.y <= T.sel_box[i][3]) T.sel = i;
            }
        }
        int pick = -1;
        for (int i = 0; i < 3; ++i) if (num[i] && i < n) pick = i;
        if (acc || e_edge) pick = T.sel;
        if (click && !in.using_pad && imgui_initialized_) {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            for (int i = 0; i < n; ++i) if (mp.x >= T.sel_box[i][0] && mp.x <= T.sel_box[i][2] && mp.y >= T.sel_box[i][1] && mp.y <= T.sel_box[i][3]) pick = i;
        }
        if (pick >= 0) { T.sel = pick; T.run.choose(pick); log::infof("[talk] the player chose %d: '%s'", pick + 1, T.run.at().choices[size_t(pick)].text.c_str()); }
        break; }
    case dlg::Phase::Answer:
        if ((e_edge || click || acc) && T.line_t > 0.35f) {
            if (V().line) { V().rd.gain.store(0.0f, std::memory_order_relaxed); V().own_on = false; }      // (his recorded line stops)
            T.run.answer_done(cash);
        }
        break;
    default: break;
    }
}

// ---------------------------------------------------------------------------------------------
// The talk, every frame.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::talk_tick(float dt) {
    if (!talk_) talk_ = new TalkState();
    TalkState& T = *talk_;
    if (!T.loaded) talk_load(T);
    dt = glm::clamp(dt, 0.0f, 0.1f);
    long long& cash = player_cash();
    // ROOM AT THE COUNTER, BEFORE THE TALK (2026-12-10; the owner: a guest sat on the stool right beside the player
    // and overlapped his arm in the reverse shot): the stools within kKeep of where the player stands are kept free
    // (npc.h keep_stools) while a talk runs - and already while he stands still within reach of somebody he can
    // talk to, so the guest beside him has got up and gone to another seat before the first shot. They are let go
    // when the talk ends or he walks on. (The host's: a client's guests are the host's to move.)
    if (npc_ && !npc_->replica()) {
        constexpr float kKeep = 1.35f;
        const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
        bool keep = talk_active();
        int who = keep ? int(T.who) : -1;
        if (!keep && state_ == State::Playing && !T.dialogs.empty() && !jeep_driving() && jeep_ride_ < 0 && !fly_mode_ && !seat_busy() && glm::length(glm::vec2(player_.velocity.x, player_.velocity.z)) < 1.0f) {
            int di = -1;
            const int vi = talk_find(npc_views_, T.dialogs, feet, player_.eye_position(), player_.forward(), 3.0f, false, di);
            keep = vi >= 0;
            if (keep) who = int(npc_views_[size_t(vi)].id);
        }
        static bool kept = false;
        if (keep != kept) log::infof("[talk] the stools within %.2f m of the player are %s", double(kKeep), keep ? "kept free: a guest on one gets up" : "let go");
        kept = keep;
        if (const int n = npc_->keep_stools(feet, keep ? kKeep : 0.0f, who); n > 0) log::infof("[talk] %d guest(s) on the stools beside the player asked to move to another seat", n);
    }
    // ---- the test hook
    static bool test_read = false;
    if (!test_read) {
        test_read = true;
        if (const char* e = std::getenv("VIBE_TEST_TALK")) T.test_at = std::max(1, std::atoi(e));      // VIBE_TEST_TALK=<frame>: a talk begins at that frame with the nearest talkable person within 8 m (the player turned to her)
        if (const char* e = std::getenv("VIBE_TEST_TALK_PICK")) {      // VIBE_TEST_TALK_PICK=2,1: the choices taken in turn (1 = the first), 1.8 s after they show; when the list runs out, the first
            for (const char* p = e; *p; ) { T.test_picks.push_back(std::atoi(p)); while (*p && *p != ',') ++p; if (*p == ',') ++p; }
        }
        if (const char* e = std::getenv("VIBE_TEST_TALK_SHOTS")) T.test_shots = e;      // VIBE_TEST_TALK_SHOTS=<tag>: pictures build/trshot/talk_<tag>_NN_<what>.png of the talk (with its HUD); the game closes after the end
    }
    auto shoot = [&](const char* what) {
        if (T.test_shots.empty() || !pending_screenshot_path_.empty()) return false;
        char b[256];
        std::snprintf(b, sizeof(b), "build/trshot/talk_%s_%02d_%s.png", T.test_shots.c_str(), ++T.test_shot_n, what);
        pending_screenshot_path_ = b; pending_shot_ui_ = true;
        log::infof("[talk] picture %s", b);
        return true;
    };
    if (T.test_at > 0 && !T.run.active() && T.blend <= 0.0f) {
        const int f = int(frame_number_);
        if (f == T.test_at - 50 || f == T.test_at - 49) {      // (the player turned to her, then the approach's picture with the prompt)
            int di = -1;
            const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
            const int vi = talk_find(npc_views_, T.dialogs, feet, player_.eye_position(), player_.forward(), 8.0f, false, di);
            if (vi >= 0) {
                const glm::vec3 d = npc_views_[size_t(vi)].pos + glm::vec3(0.0f, 1.45f, 0.0f) - player_.eye_position();
                player_.yaw = std::atan2(d.x, -d.z);
                player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            } else if (f == T.test_at - 50) log::error("[talk] test: nobody to talk to within 8 m");
        }
        if (f == T.test_at - 12) shoot("approach");
        if (f == T.test_at) {
            int di = -1;
            const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
            const int vi = talk_find(npc_views_, T.dialogs, feet, player_.eye_position(), player_.forward(), 8.0f, false, di);
            if (vi >= 0) {
                const glm::vec3 d = npc_views_[size_t(vi)].pos + glm::vec3(0.0f, 1.45f, 0.0f) - player_.eye_position();
                player_.yaw = std::atan2(d.x, -d.z);
                player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
                T.test_force = true;
                talk_use();
                T.test_force = false;
                if (!talk_active()) log::error("[talk] test: the talk did not begin");
            } else log::error("[talk] test: nobody to talk to within 8 m");
        }
    }
    // ---- the glass on the counter stays until the player has gone
    if (T.glass_on) {
        T.glass_t += dt;
        if (glm::distance(T.glass_at, player_.position) > 7.0f || T.glass_t > 240.0f) T.glass_on = false;
    }
    const float duck_want = T.run.active() ? 0.62f : 1.0f;
    g_duck += (duck_want - g_duck) * (1.0f - std::exp(-dt / 0.45f));
    g_light.on = false;
    T.person = TalkPerson{};
    V().face_on = false;
    V().own_on = false;
    if (!talk_active()) {
        // (the recordings let go 30 s after the last talk or prompt - a worker still reading is waited for)
        if (Voices& Vo = V(); !Vo.snd && (!Vo.clips.empty() || !Vo.loading.empty()) && (Vo.idle += dt) > 30.0f) {
            bool busy = false;
            for (auto& [k, f] : Vo.loading) busy |= f.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
            if (!busy) { Vo.loading.clear(); Vo.clips.clear(); Vo.line = nullptr; log::info("[talk] voices let go"); }
        }
        if (T.test_shot_wait >= 0.0f && !T.test_shots.empty()) {      // (after the end: its picture, then the game closes)
            T.test_shot_wait += dt;
            if (T.test_shot_wait > 1.2f && T.test_shot_n < 90 && T.test_shot_tag != "end") { if (shoot("end")) T.test_shot_tag = "end"; }
            if (T.test_shot_wait > 2.6f && window_) { log::info("[talk] test: done, closing"); window_->request_close(); }
        }
        return;
    }
    T.t += dt; T.line_t += dt;
    if (T.sight_job.valid() && T.sight_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::vector<glm::vec3> more = T.sight_job.get();
        T.sight_tris.insert(T.sight_tris.end(), more.begin(), more.end());
        T.refit = true;
        log::infof("[talk] %zu triangles of streamed places near the two, %.1f s into the talk (%zu in all)", more.size() / 3, T.t, T.sight_tris.size() / 3);
    }
    // ---- she is still there?
    const npc::View* v = nullptr;
    for (const npc::View& o : npc_views_) if (o.id == T.who && o.kind == npc::Kind::Person) { v = &o; break; }
    if (T.run.active() && (!v || v->hidden || npc::mood_of(v->mood) != npc::Mood::Calm)) { log::info("[talk] she is gone (or frightened): the talk ends"); T.run.stop(); }
    // ---- the two heads, eased (the camera follows a nod softly, not every jolt)
    {
        glm::vec3 N(0.0f);
        if (!talk_head_of(npc_bodies_, people_, body_bones_, body_bone("Head"), T.who, N)) N = (v ? v->pos : T.npc_eye - glm::vec3(0.0f, 1.58f, 0.0f)) + glm::vec3(0.0f, 1.58f, 0.0f);
        const glm::vec3 P = player_.eye_position();
        if (!T.heads_set) { T.npc_eye = N; T.player_eye = P; T.heads_set = true; }
        const float k = 1.0f - std::exp(-dt / 0.30f);
        T.npc_eye += (N - T.npc_eye) * k; T.player_eye += (P - T.player_eye) * k;
    }
    const glm::vec3 N = T.npc_eye, P = T.player_eye;
    const glm::vec3 a = film::axis(N, P), S = film::side_vec(a, T.side);
    const glm::vec3 feet_n = v ? v->pos : N - glm::vec3(0.0f, 1.58f, 0.0f);
    // ---- a new line, choice or answer: its shot, its timers
    if (T.run.active() && (T.run.entered != T.seen_entered || T.run.phase != T.seen_phase)) {
        T.seen_entered = T.run.entered; T.seen_phase = T.run.phase; T.line_t = 0.0f;
        dlg::Shot want = T.shot;
        const dlg::Node& n = T.run.at();
        switch (T.run.phase) {
        case dlg::Phase::Line:
            want = n.shot == dlg::Shot::Auto ? dlg::Shot::Close : n.shot;
            if (static const bool kClose = std::getenv("VIBE_TEST_TALK_CLOSE") != nullptr; kClose) want = dlg::Shot::Close;      // VIBE_TEST_TALK_CLOSE=1: every line of a talk in the close-up (pictures of her mouth)
            if (static const bool kTwo = std::getenv("VIBE_TEST_TALK_TWO") != nullptr; kTwo) want = dlg::Shot::Two;      // VIBE_TEST_TALK_TWO=1: every line of a talk in the two-shot (her arms in the picture)
            // her recording of it: it begins once the talk's stream has run kVoiceLead (the first line waits that long)
            {
                Voices& Vo = V();
                Vo.line = (!n.sound.empty() && !voice_off() && Vo.snd) ? voice_get(n.sound, true) : nullptr;
                Vo.playing = false;
                if (Vo.line && Vo.age < kVoiceLead) T.line_t = -(kVoiceLead - Vo.age);
                if (!n.sound.empty() && !voice_off() && !Vo.line) log::warnf("[talk] node %s: no voice (%s)", n.id.c_str(), n.sound.c_str());
            }
            if (T.run.paid != 0) {
                char b[64]; std::snprintf(b, sizeof(b), "%s$%lld", T.run.paid > 0 ? "-" : "+", std::llabs(T.run.paid));
                T.paid_text = b; T.paid_t = 0.0f;
            }
            log::infof("[talk] %s: \"%s\" (node %s, mood %s)", T.name.c_str(), n.say.c_str(), n.id.c_str(), n.mood.c_str());
            break;
        case dlg::Phase::Serve: {
            want = dlg::Shot::Two; T.serve_t = 0.0f; T.serve_what = n.serve;
            // where the glass goes: on the counter between them, within her reach (a ray down onto it)
            const float d = glm::length(glm::vec2(P.x - feet_n.x, P.z - feet_n.z));
            const glm::vec3 c = feet_n - a * std::min(0.62f, 0.45f * d) - S * 0.10f;      // (a runs from the player to her)
            glm::vec3 top(c.x, feet_n.y + 1.02f, c.z);
            if (physics_) {
                const glm::vec3 from(c.x, feet_n.y + 1.6f, c.z);
                const PhysicsWorld::RayHit h = physics_->raycast(from, glm::vec3(0.0f, -1.0f, 0.0f), 1.2f);
                if (h.hit && h.distance > 0.2f && h.distance < 1.0f) top.y = from.y - h.distance;
            }
            T.counter_at = top;
            log::infof("[talk] serves %s: the counter at (%.2f %.2f %.2f), %.2f m over her feet", n.serve.c_str(), double(top.x), double(top.y), double(top.z), double(top.y - feet_n.y));
            break; }
        case dlg::Phase::Choices:
            want = dlg::Shot::Ots; T.sel = 0; T.choices_t = 0.0f; T.mouse_x = T.mouse_y = -1.0f;      // (on her, over his shoulder: the cut to him is his line)
            V().line = nullptr; V().playing = false;
            for (auto& b : T.sel_box) b[0] = b[1] = b[2] = b[3] = 0.0f;
            if (window_ && !in_using_pad_) window_->set_cursor_captured(false);
            break;
        case dlg::Phase::Answer:
            want = dlg::Shot::Reverse;
            if (window_) window_->set_cursor_captured(true);
            // THE PLAYER SPEAKS: his recording of the line, for his body (none: the words alone)
            {
                Voices& Vo = V();
                const dlg::Choice& c = n.choices[size_t(std::clamp(T.run.answer, 0, int(n.choices.size()) - 1))];
                const std::string file = dlg::player_voice_file(c, T.player_woman);
                Vo.line = (!file.empty() && !voice_off() && Vo.snd) ? voice_get(file, true) : nullptr;
                Vo.playing = false;
                if (Vo.line) T.line_t = -0.12f;      // (a beat after the cut before he speaks)
                log::infof("[talk] the player: \"%s\" (%s%s)", c.said().c_str(), file.empty() ? "no recording" : file.c_str(), !file.empty() && !Vo.line ? ": NOT READ" : "");
            }
            break;
        default: break;
        }
        if (want != T.shot) { T.shot = want; T.cut = T.blend >= 0.999f; }
        T.refit = true;      // (the clear view of her face found again for this line: the heads may have moved)
        if (T.run.phase == dlg::Phase::Line || T.run.phase == dlg::Phase::Choices || T.run.phase == dlg::Phase::Answer || T.run.phase == dlg::Phase::Serve) T.test_shot_wait = 0.0f;
        T.test_shot_tag.clear();
    }
    // ---- her voice: the line's recording starts when its time comes; the stream from her mouth
    {
        Voices& Vo = V();
        if (Vo.snd) Vo.age += dt;
        const bool his = T.run.phase == dlg::Phase::Answer;
        if (Vo.line && !Vo.playing && T.run.active() && (T.run.phase == dlg::Phase::Line || his) && T.line_t >= 0.0f) {
            Vo.rd.gain.store(1.0f, std::memory_order_relaxed);
            Vo.rd.clip.store(Vo.line, std::memory_order_release);
            Vo.rd.seq.fetch_add(1, std::memory_order_acq_rel);
            Vo.playing = true;
            log::infof("[talk] voice %s: %.2f s, face %d frames, from frame %llu", his ? "(the player's)" : T.run.at().sound.c_str(), double(Vo.line->seconds), Vo.line->face.frames(),
                       static_cast<unsigned long long>(frame_number_));
        }
        if (Vo.snd && world_sound_)      // (the speaker's mouth; the world is ducked in a talk, the voice is not: x 1 / duck)
            world_sound_->stream_update(Vo.snd, (his ? P : N) - glm::vec3(0.0f, 0.09f, 0.0f), glm::vec3(0.0f), 1.0f / std::max(g_duck, 0.2f));
        // VIBE_LOG_TALK: is the face in step with the sound? The recording's position as the audio thread has read it
        // against the line's clock (the face is drawn kFaceLead ahead of that clock, and a frame or two later on screen)
        if (static const bool lg = std::getenv("VIBE_LOG_TALK") != nullptr; lg && Vo.line && Vo.playing && frame_number_ % 20 == 0 && T.line_t < Vo.line->seconds)
            log::infof("[talk] sync: line clock %.3f s, sound read to %.3f s (the mixer reads a block ahead of what is heard)", double(T.line_t),
                       double(Vo.rd.at.load(std::memory_order_relaxed)) / double(kVoiceRate));
    }
    const float voice_s = V().line ? V().line->seconds : 0.0f;      // (this line's recording; 0: none)
    // ---- the phase's time
    if (T.run.active()) {
        switch (T.run.phase) {
        case dlg::Phase::Line:
            if (T.line_t >= dlg::line_hold(T.run.at(), voice_s)) T.run.line_done(cash);
            break;
        case dlg::Phase::Serve:
            T.serve_t += dt;
            if (T.serve_t >= kServeS) { T.run.serve_done(cash); T.serve_t = -1.0f; }
            break;
        case dlg::Phase::Choices: {
            T.choices_t += dt;
            const int n = int(T.run.at().choices.size());
            for (int i = 0; i < dlg::kMaxChoices; ++i) T.sel_anim[i] += ((i == T.sel ? 1.0f : 0.0f) - T.sel_anim[i]) * std::min(1.0f, dt * 16.0f);
            if (T.test_at > 0 && T.choices_t > 1.8f) {
                int pick = T.test_pick_i < T.test_picks.size() ? T.test_picks[T.test_pick_i] - 1 : 0;
                ++T.test_pick_i;
                pick = std::clamp(pick, 0, n - 1);
                T.sel = pick;
                T.run.choose(pick);
                log::infof("[talk] test: chose %d: '%s'", pick + 1, T.run.at().choices[size_t(pick)].text.c_str());
            }
            break; }
        case dlg::Phase::Answer:
            {
                const dlg::Node& n = T.run.at();
                if (T.line_t >= dlg::answer_hold(n.choices[size_t(std::clamp(T.run.answer, 0, int(n.choices.size()) - 1))], voice_s)) T.run.answer_done(cash);
            }
            break;
        default: break;
        }
    }
    // ---- the test's pictures: a line when it is all said, the choices when they are in, the answer, the serve
    if (!T.test_shots.empty() && T.run.active() && T.test_shot_wait >= 0.0f && T.test_shot_tag.empty()) {
        const char* what = nullptr;
        switch (T.run.phase) {
        case dlg::Phase::Line: {
            const dlg::Node& n = T.run.at();
            const float said = dlg::said_length(n, voice_s);
            if (T.line_t > std::min(said + 0.25f, dlg::line_hold(n, voice_s) - 0.25f) && T.blend >= 0.999f) what = "line";
            break; }
        case dlg::Phase::Choices: if (T.choices_t > 1.0f) what = "choices"; break;
        case dlg::Phase::Answer: if (T.line_t > (voice_s > 0.0f ? std::min(0.55f * voice_s, 1.1f) : 0.8f)) what = "answer"; break;
        case dlg::Phase::Serve: if (T.serve_t > 4.1f) what = "serve"; break;
        default: break;
        }
        if (what) {
            std::string tag = what;
            if (T.run.phase == dlg::Phase::Line) tag += "_" + T.run.at().id;
            if (shoot(tag.c_str())) T.test_shot_tag = tag;
        }
    }
    // ---- the end: the camera's way back, her day goes on, the player has his weapon and his keys again
    if (!T.run.active() && !T.leaving) {
        T.leaving = true;
        T.out_eye = T.cam.eye; T.out_fwd = T.cam.fwd; T.out_fov = T.cam.fov;
        if (npc_ && !npc_->replica()) npc_->hold(int(T.who), false);
        holstered_ = T.was_holstered;
        if (window_) window_->set_cursor_captured(true);
        T.swallow = true;
        T.test_shot_wait = 0.0f; T.test_shot_tag.clear();
        if (Voices& Vo = V(); Vo.snd) {      // (her voice: the stream ends; the recordings stay a while for the next talk)
            if (world_sound_) world_sound_->stream_stop(Vo.snd);
            Vo.snd = 0; Vo.rd.clip.store(nullptr, std::memory_order_release); Vo.line = nullptr; Vo.playing = false; Vo.idle = 0.0f;
        }
        log::infof("[talk] ends after %.1f s; cash %lld", T.t, cash);
    }
    // ---- the camera: in, the shots, out
    T.blend = T.leaving ? std::max(0.0f, T.blend - dt / kBlendS) : std::min(1.0f, T.blend + dt / kBlendS);
    {
        const float aspect = float(swapchain_extent_.width) / float(std::max(1u, swapchain_extent_.height));
        film::Pose plain = film::shot(T.shot, N, P, T.side, aspect);
        // (his line: the reverse shot with a longer lens - his face fills the picture as hers does in her close-up,
        //  her shoulder still at the edge)
        if (T.shot == dlg::Shot::Reverse && T.run.active() && T.run.phase == dlg::Phase::Answer) { plain.fov = film::kSpeakerFov; film::reframe(plain, aspect); }
        auto pulled
 = [&](film::Pose p) {      // (kept in front of walls and the counter: a ray from the head framed to the lens)
            const float full = glm::distance(p.pivot, p.eye);
            const float fr = talk_free(physics_.get(), tick_aabbs_, tick_static_count_, p.pivot, p.eye);
            if (fr < full - 1e-3f) {
                p.eye = p.pivot + (p.eye - p.pivot) / std::max(full, 1e-3f) * std::max(fr - 0.18f, 0.28f);
                film::reframe(p, aspect);
            }
            return p;
        };
        // A CLEAR VIEW OF HER FACE (film_shot.h): at a cut or a new line, the nearest move of the shot from which
        // nothing on the counter stands between the lens and her eyes and mouth (the reverse: his face; the
        // over-the-shoulder: his shoulder too)
        static const bool kNoUnblock = std::getenv("VIBE_TALK_NO_UNBLOCK") != nullptr;      // VIBE_TALK_NO_UNBLOCK=1: the talk's shots as placed, never moved for a clear view of the face (before / after pictures)
        if (T.refit && !T.leaving && !kNoUnblock) {
            T.refit = false;
            const film::Fix before = T.fix;
            const glm::vec3 up(0.0f, 1.0f, 0.0f);
            const bool rev = T.shot == dlg::Shot::Reverse;
            const glm::vec3 face = rev ? P : N;
            auto blocked = [&](const film::Pose& p) {
                auto seg = [&](glm::vec3 to, float short_m, bool body = true) {
                    const glm::vec3 d = to - p.eye; const float l = glm::length(d);
                    if (l <= short_m + 0.05f) return false;
                    const glm::vec3 end = p.eye + d * ((l - short_m) / l);
                    // (and his own head and shoulders, for her face: the over-the-shoulder swung round her can put them in front of it)
                    if (body && !rev && (film::segment_hits_sphere(p.eye, end, P - up * 0.03f, 0.14f) || film::segment_hits_sphere(p.eye, end, P - up * 0.36f, 0.22f))) return true;
                    return !talk_sight_clear(T.sight_tris, p.eye, end);
                };
                // (the whole face: brow, eyes, mouth, chin, and either cheek a hand's width out - `face` is the head
                //  joint + 7 cm; a blender lid at her chin hides the face as much in the picture as one at her eyes)
                const glm::vec3 r = glm::normalize(glm::cross(face - p.eye, up) + glm::vec3(1e-6f)) * 0.10f;
                int n = 0;
                for (float dy : { 0.04f, -0.04f, -0.12f, -0.20f }) n += int(seg(face + up * dy, 0.10f));
                n += int(seg(face - up * 0.08f + r, 0.10f)) + int(seg(face - up * 0.08f - r, 0.10f));
                if (T.shot == dlg::Shot::Ots) n += int(seg(P - up * 0.22f, 0.18f, false));
                return n;
            };
            // (how close the lens may come: in the over-the-shoulder and the reverse it stays behind the near head)
            const float min_near = (T.shot == dlg::Shot::Ots || rev) ? 0.82f : 0.5f;
            static const std::vector<film::Fix> kCands = film::fix_candidates();
            const auto t0 = std::chrono::steady_clock::now();
            T.fix = {};
            int tried = 0;
            const int blocked0 = blocked(pulled(plain));
            if (static const bool lg = std::getenv("VIBE_LOG_TALK") != nullptr; lg) {      // (VIBE_LOG_TALK: what the plain shot sees)
                const film::Pose q = pulled(plain);
                log::infof("[talk] shot %d: eye (%.2f %.2f %.2f), face (%.2f %.2f %.2f), %d of the face's rays blocked", int(T.shot), double(q.eye.x), double(q.eye.y), double(q.eye.z),
                           double(face.x), double(face.y), double(face.z), blocked0);
            }
            if (blocked0 > 0) {
                bool found = false;
                for (const film::Fix& f : kCands) {
                    if (f.closer < min_near) continue;
                    const film::Pose q = film::fix_apply(plain, f, aspect);
                    if (!film::fix_keeps_side(plain, q, S) || glm::distance(q.eye, N) < 0.45f || glm::distance(q.eye, P) < 0.3f) continue;
                    ++tried;
                    if (blocked(pulled(q)) == 0) { T.fix = f; found = true; break; }
                }
                log::infof("[talk] shot %d: the view of the face was blocked - %s (swing %.0f deg, up %.2f m, x%.2f; %d tried, %.1f ms)", int(T.shot),
                           found ? "moved" : "NO CLEAR VIEW, as it was", double(glm::degrees(T.fix.swing)), double(T.fix.raise), double(T.fix.closer), tried,
                           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
            if ((T.fix.swing != before.swing || T.fix.raise != before.raise || T.fix.closer != before.closer) && T.blend >= 0.999f) T.cut = true;
        }
        const film::Pose p = pulled(film::fix_apply(plain, T.fix, aspect));
        T.cam = p;
        if (T.cut) { prev_view_proj_valid_ = false; T.cut = false; }      // (a cut: the upscaler and TAA start their history again)
    }
    if (T.blend <= 0.0f && T.leaving) {
        T.leaving = false;
        T.who = 0xFFFF;
        return;
    }
    // ---- the player turns to her (the body in the picture, and the view he will have when it ends)
    if (!T.leaving) {
        const glm::vec3 d = N - player_.eye_position();
        const float want_yaw = std::atan2(d.x, -d.z), want_pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
        const float k = 1.0f - std::exp(-dt / 0.35f);
        player_.yaw += std::remainder(want_yaw - player_.yaw, 6.2831853f) * k;
        player_.pitch += (want_pitch - player_.pitch) * k;
        if (tps_) { tps_->body_yaw = player_.yaw; tps_->body_yaw_v = 0.0f; tps_->body_yaw_set = true; }
    }
    // ---- what she does (TalkPerson: npc_world.cpp)
    if (T.who != 0xFFFF && !T.leaving) {
        TalkPerson& tp = T.person;
        tp.id = T.who;
        tp.look = P; tp.look_w = 50.0f; tp.look_id = 4242u;
        tp.clip = nullptr;
        tp.emotion = dlg::mood_index("content");
        glm::vec3 face_to = P;
        const float lt = T.line_t;
        switch (T.run.phase) {
        case dlg::Phase::Line: {
            const dlg::Node& n = T.run.at();
            tp.emotion = std::max(0, dlg::mood_index(n.mood));
            const VoiceClip* vc = V().line;
            if (vc && !vc->face.empty()) {
                // A RECORDED LINE: the face's curve at the line's time, faded in and out at its ends (the network's
                // first and last frames are not quite at rest), added to the mood's face (talk_face_add); a face
                // without shapes gets its jaw and lips on the bones from it.
                Voices& Vo = V();
                const float g = voice_face(*vc, lt, Vo.face);
                Vo.face_on = g > 0.0f; Vo.face_view = T.who;
                // A LIVE FACE (talk_calm.h): the brows and cheeks lift a little on a stressed syllable, the head dips with it
                Vo.stress += (talkcalm::stress_of(Vo.face[facemorph::JawOpen]) - Vo.stress) * (1.0f - std::exp(-dt / talkcalm::kStressEase));
                talkcalm::stress_face(Vo.stress, Vo.face[facemorph::BrowInnerUp], Vo.face[facemorph::BrowOuterUpLeft], Vo.face[facemorph::BrowOuterUpRight],
                                      Vo.face[facemorph::CheekSquintLeft], Vo.face[facemorph::CheekSquintRight]);
                tp.look.y -= talkcalm::kStressNod * Vo.stress;
                bool shaped = false;
                for (const auto& av : npc_bodies_)
                    if (av.id && av.drawn && av.person && ((av.person - 1u) >> 8) == uint32_t(T.who)) { shaped = face_morph_drives(av.id); break; }
                if (!shaped) {
                    namespace fm = facemorph;
                    const float* w = Vo.face;
                    tp.jaw = 0.38f * (w[fm::JawOpen] + 0.35f * (w[fm::MouthLowerDownLeft] + w[fm::MouthLowerDownRight]) * 0.5f);
                    tp.wide = std::clamp(0.6f * ((w[fm::MouthStretchLeft] + w[fm::MouthStretchRight] + w[fm::MouthSmileLeft] + w[fm::MouthSmileRight]) * 0.5f
                                                 - w[fm::MouthPucker] - w[fm::MouthFunnel]), -1.0f, 1.0f);
                }
                tp.brow = 0.35f * env(lt, 0.0f, 1.1f);
            } else {
                const float tl = dlg::text_clock(n, lt, vc ? vc->seconds : 0.0f);
                const dlg::Mouth m = dlg::mouth_at(n.say, tl);
                const bool speaking = tl < dlg::speak_length(n.say);
                tp.jaw = (speaking ? 0.02f : 0.0f) + 0.16f * m.open;
                tp.wide = 0.45f * m.wide;
                tp.brow = 0.35f * env(lt, 0.0f, 1.1f) + 0.12f * m.open * (speaking ? 1.0f : 0.0f);
            }
            const uint32_t seq = 9000u + uint32_t(T.run.entered) * 4u;
            switch (n.gesture) {
            case dlg::Gesture::Nod: tp.look.y -= 0.17f * env(lt, 0.05f, 0.62f); break;
            case dlg::Gesture::Talk:
            case dlg::Gesture::Point: {
                if (talkcalm::off()) {      // (as before 2026-12-08)
                    if (n.gesture == dlg::Gesture::Talk) { tp.gesture = int(anim::Gesture::Talk); tp.gesture_seq = seq + (lt > 2.8f ? 1u : 0u); }
                    else { tp.gesture = int(anim::Gesture::Point); tp.gesture_seq = seq; tp.point_at = N - S * 2.5f + a * 0.6f - glm::vec3(0.0f, 0.15f, 0.0f); }
                    break;
                }
                // CALM TALK (engine/talk_calm.h, 2026-12-08): one small, slow arm gesture a line - a little after its first
                // word, none within talkcalm::kMinGap of the last - the hand lifted part of the way, in and out over 1.5 s;
                // the head nods with it. (Before: the talking hand went up at once and stirred at full size and pace.)
                const bool talk = n.gesture == dlg::Gesture::Talk;
                const talkcalm::GestureStyle gs = talkcalm::line_gesture(talk ? talkcalm::kTalk : talkcalm::kPoint);
                tp.gesture_amp = gs.amp; tp.gesture_rate = gs.rate; tp.gesture_blend = gs.blend;
                if (T.calm_seq != seq && talkcalm::line_gesture_due(lt, T.t, T.calm_at)) { T.calm_seq = seq; T.calm_at = T.t; }
                if (T.calm_seq == seq) {
                    tp.hand_env = talkcalm::hand_env(float(T.t - T.calm_at));
                    tp.gesture = int(talk ? anim::Gesture::Talk : anim::Gesture::Point); tp.gesture_seq = seq;
                    if (!talk) tp.point_at = N - S * 2.5f + a * 0.6f - glm::vec3(0.0f, 0.15f, 0.0f);
                }
                if (talk) tp.look.y -= 0.10f * env(lt, 0.25f, 0.95f);
                break; }
            case dlg::Gesture::Shrug: tp.gesture = int(anim::Gesture::Shift); tp.gesture_seq = seq; tp.brow += 0.55f * env(lt, 0.1f, 1.4f); break;
            case dlg::Gesture::Wave:      // (no one-armed wave: the owner, 2026-12-07 - "super bad"; a nod instead)
                tp.look.y -= 0.17f * env(lt, 0.05f, 0.62f); break;
            case dlg::Gesture::Laugh:
                tp.look.y += 0.16f * env(lt, 0.1f, 1.3f);
                if (vc) break;      // (a recorded line: the voice laughs or not - the mouth is the recording's)
                tp.jaw += 0.07f * env(lt, 0.1f, 1.3f) * (0.6f + 0.4f * std::sin(lt * 38.0f));
                tp.emotion = std::max(tp.emotion, dlg::mood_index("laughing") * (lt < 1.4f ? 1 : 0));
                break;
            default: break;
            }
            break; }
        case dlg::Phase::Choices:
            tp.emotion = dlg::mood_index("content");
            tp.brow = 0.15f;
            break;
        case dlg::Phase::Answer:
            tp.emotion = dlg::mood_index("content");
            {
                // (she listens: a nod when he has said it)
                const dlg::Node& n = T.run.at();
                const float len = dlg::answer_hold(n.choices[size_t(std::clamp(T.run.answer, 0, int(n.choices.size()) - 1))], voice_s);
                tp.look.y -= 0.12f * talkcalm::listen_nod(lt, len);
            }
            break;
        case dlg::Phase::Serve: {
            const float st = std::max(T.serve_t, 0.0f);
            if (st < 2.3f) {                                   // to the back bar, mixing
                face_to = feet_n + a * 2.0f + glm::vec3(0.0f, 1.5f, 0.0f);
                tp.clip = "wk_mix";
                tp.look = feet_n + a * 1.2f + glm::vec3(0.0f, 1.0f, 0.0f);
                tp.look_w = 6.0f;
                tp.emotion = dlg::mood_index("focused");
            } else if (st < 3.4f) {                            // back, the glass in the hand
                tp.cup = true;
                tp.emotion = dlg::mood_index("content");
            } else if (st < 4.7f) {                            // the hand out: the glass on the counter
                tp.reach = true;
                tp.reach_at = T.counter_at + glm::vec3(0.0f, 0.07f, 0.0f);
                tp.look = T.counter_at;
                tp.look_w = 8.0f;
                tp.emotion = dlg::mood_index("happy");
                if (st > 3.85f && !T.glass_on) { T.glass_on = true; T.glass_at = T.counter_at; T.glass_t = 0.0f; T.glass_kind = drink_kind(T.serve_what); }
            } else {
                tp.emotion = dlg::mood_index("happy");
                tp.look.y -= 0.12f * env(st, 4.8f, 5.3f);
            }
            break; }
        default: break;
        }
        if (npc_ && !npc_->replica()) npc_->hold(int(T.who), true, face_to);
    }
    // ---- the player's own face (talk_face_own; face_morph.cpp gives his head a slot while this is on): his line's
    // curve shaped as hers is (face_curve.h talk_gain_mh), and a live face all through the talk - blinks, small eye
    // darts, the brows on a stressed syllable (talk_calm.h)
    if (!T.leaving) {
        namespace fm = facemorph;
        Voices& Vo = V();
        float* w = Vo.own_face;
        for (int k = 0; k < fm::kWeights; ++k) w[k] = 0.0f;
        float speak = 0.0f;
        if (const VoiceClip* vc = Vo.line; vc && !vc->face.empty() && T.run.active() && T.run.phase == dlg::Phase::Answer) {
            if (voice_face(*vc, T.line_t, w) > 0.0f) { fm::talk_gain_mh(w); speak = w[fm::JawOpen]; }
        }
        Vo.own_stress += (talkcalm::stress_of(speak) - Vo.own_stress) * (1.0f - std::exp(-dt / talkcalm::kStressEase));
        talkcalm::stress_face(Vo.own_stress, w[fm::BrowInnerUp], w[fm::BrowOuterUpLeft], w[fm::BrowOuterUpRight], w[fm::CheekSquintLeft], w[fm::CheekSquintRight]);
        const float bl = talkcalm::blink(T.t, 0x51u);
        w[fm::EyeBlinkLeft] += bl; w[fm::EyeBlinkRight] += bl;
        const talkcalm::Dart d = talkcalm::eye_dart(T.t, 0x51u);      // (x > 0: to his left)
        w[fm::EyeLookOutLeft] += std::max(d.x, 0.0f); w[fm::EyeLookInRight] += std::max(d.x, 0.0f);
        w[fm::EyeLookInLeft] += std::max(-d.x, 0.0f); w[fm::EyeLookOutRight] += std::max(-d.x, 0.0f);
        w[fm::EyeLookUpLeft] += std::max(d.y, 0.0f); w[fm::EyeLookUpRight] += std::max(d.y, 0.0f);
        w[fm::EyeLookDownLeft] += std::max(-d.y, 0.0f); w[fm::EyeLookDownRight] += std::max(-d.y, 0.0f);
        Vo.own_on = true;
    }
    // ---- the light on the speaker's face (hers; his while he says his line)
    const glm::vec3 lit = (T.run.active() && T.run.phase == dlg::Phase::Answer) ? P : N;
    g_light.on = true;
    g_light.k = film::ease(T.blend);
    g_light.face = lit;
    {
        glm::vec3 to_cam = T.cam.eye - lit; to_cam.y = 0.0f;
        to_cam = glm::length(to_cam) > 1e-3f ? glm::normalize(to_cam) : -a;
        const glm::vec3 r = glm::normalize(glm::cross(to_cam, glm::vec3(0.0f, 1.0f, 0.0f)));
        g_light.key = lit + to_cam * 0.85f + r * 0.45f + glm::vec3(0.0f, 0.42f, 0.0f);
        g_light.fill = lit + to_cam * 0.9f - r * 0.75f + glm::vec3(0.0f, 0.05f, 0.0f);
    }
    if (static const bool lg = std::getenv("VIBE_LOG_TALK") != nullptr; lg && frame_number_ % 60 == 0)      // VIBE_LOG_TALK=1: the talk's camera once a second
        log::infof("[talk] shot %d blend %.2f: camera (%.2f %.2f %.2f) fov %.0f, her eyes (%.2f %.2f %.2f) %.2f m, his (%.2f %.2f %.2f)", int(T.shot), double(T.blend),
                   double(T.cam.eye.x), double(T.cam.eye.y), double(T.cam.eye.z), double(T.cam.fov), double(N.x), double(N.y), double(N.z),
                   double(glm::distance(T.cam.eye, N)), double(P.x), double(P.y), double(P.z));
}

// ---------------------------------------------------------------------------------------------
// The camera (tps.cpp tps_camera and world_render.cpp ask).
// ---------------------------------------------------------------------------------------------
bool VulkanEngine::talk_view(glm::vec3& eye, glm::mat4& view, float& fov) {
    if (!talk_active()) return false;
    const TalkState& T = *talk_;
    // the film's camera, handheld
    const film::Drift dr = film::drift(float(T.t), 1.0f);
    glm::vec3 fe = T.cam.eye + dr.shift;
    glm::vec3 ff = film::forward_of(film::yaw_of(T.cam.fwd) + dr.yaw, film::pitch_of(T.cam.fwd) + dr.pitch);
    float ffov = T.cam.fov;
    float roll = dr.roll;
    if (T.leaving) { fe = T.out_eye + dr.shift; ff = T.out_fwd; ffov = T.out_fov; }
    // the game's camera: where it was when the talk began / where it will be (the eye, or the shoulder camera)
    const glm::vec3 ge = T.leaving ? (T.was_tps ? eye : player_.eye_position()) : T.start_eye;
    const glm::vec3 gf = T.leaving ? player_.forward() : T.start_fwd;
    const float gfov = T.leaving ? rt_.fov_vertical_deg() : T.start_fov;
    const float k = film::ease(T.blend);
    eye = glm::mix(ge, fe, k);
    glm::vec3 f = glm::mix(gf, ff, k);
    f = glm::length(f) > 1e-4f ? glm::normalize(f) : ff;
    fov = glm::mix(gfov, ffov, k);
    roll *= k;
    const glm::dvec3 c(eye);
    view = glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f)) * glm::mat4(glm::lookAt(c, c + glm::dvec3(f), glm::dvec3(0.0, 1.0, 0.0)));
    return true;
}

// ---------------------------------------------------------------------------------------------
// The HUD: the prompt; the letterbox, subtitles, choices.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::talk_hud() {
    if (!talk_) talk_ = new TalkState();
    TalkState& T = *talk_;
    if (!T.loaded) talk_load(T);
    if (state_ != State::Playing && !talk_active()) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float W = disp.x, H = disp.y, s = hud::scale(H);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* fb = font_hud_big_ ? font_hud_big_ : fs;
    if (!talk_active()) {
        // ---- the prompt (the doors' and the jukebox's look): within reach and looked at
        if (T.dialogs.empty() || jeep_driving() || jeep_ride_ >= 0 || pilot_flying() || car_entry_busy() || sleep_busy() || seat_busy() || fly_mode_) return;
        int di = -1;
        const int vi = talk_find(npc_views_, T.dialogs, player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f), player_.eye_position(), player_.forward(), kReach, true, di);
        if (vi < 0) return;
        voice_prefetch(T.dialogs[size_t(di)], player_build_ >= kBuildMh && people_ && people_->mh_rig[player_build_ - kBuildMh].female);      // (the recordings decoded now, on workers: the first line has them)
        const float y = H * 0.62f;
        const float h = hud::key_prompt(dl, fs, s, W * 0.5f, y, bind_label(Action::Use).c_str(), "TALK");
        const std::string who = upper(T.dialogs[size_t(di)].name);
        if (!who.empty()) {
            const float px = 15.0f * s, w = hud::spaced_w(fs, px, who.c_str());
            hud::spaced(dl, fs, px, ImVec2(W * 0.5f - 0.5f * w, y + h + 8.0f * s), hud::kMute, who.c_str());
        }
        return;
    }
    const float k = film::ease(T.blend);
    // ---- the letterbox: 2.39 : 1 at full, sliding in with the camera
    const float bar = std::max(0.0f, 0.5f * (H - W / 2.39f)) * k;
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, bar), IM_COL32(0, 0, 0, 255));
    dl->AddRectFilled(ImVec2(0.0f, H - bar), ImVec2(W, H), IM_COL32(0, 0, 0, 255));
    if (!T.run.active() || T.blend < 0.35f) return;
    const float A = glm::smoothstep(0.35f, 0.9f, T.blend);
    const ImU32 kAmber = IM_COL32(255, 150, 40, 255);
    const float wrap = std::min(W * 0.62f, 1180.0f * s);
    const float sub_px = 30.0f * s;
    // a subtitle: the speaker's name small and spaced, the line under it (typed out to `shown` characters; the last
    // few fade in), centred over the lower bar. Returns its top.
    auto subtitle = [&](const std::string& who, ImU32 who_col, const std::string& line, size_t shown, float frac, float alpha, float bottom) {
        const std::string txt = line.substr(0, std::min(shown, line.size()));
        const ImVec2 full = fs->CalcTextSizeA(sub_px, 1e9f, wrap, line.c_str());
        const float x = W * 0.5f - 0.5f * full.x;
        const float top = bottom - full.y;
        // (a soft dark band behind it: readable over sky and sand)
        const ImU32 z = IM_COL32(0, 0, 0, 0), d = IM_COL32(0, 0, 0, int(110.0f * alpha));
        dl->AddRectFilledMultiColor(ImVec2(0.0f, top - 60.0f * s), ImVec2(W, bottom + 18.0f * s), z, z, d, d);
        const float o = std::max(1.0f, 0.05f * sub_px);
        // (the typed part; the character being typed fades in)
        if (!txt.empty()) {
            const std::string done = txt.substr(0, txt.size() - 1);
            dl->AddText(fs, sub_px, ImVec2(x + o, top + o), hud::fade(IM_COL32(0, 0, 0, 170), alpha), txt.c_str(), nullptr, wrap);
            dl->AddText(fs, sub_px, ImVec2(x, top), hud::fade(hud::kText, alpha), done.c_str(), nullptr, wrap);
            dl->AddText(fs, sub_px, ImVec2(x, top), hud::fade(hud::kText, alpha * frac), txt.c_str(), nullptr, wrap);
        }
        if (!who.empty()) {
            const float px = 16.0f * s;
            hud::spaced(dl, fs, px, ImVec2(x, top - 30.0f * s), who_col, who.c_str(), alpha);
            dl->AddRectFilled(ImVec2(x, top - 8.0f * s), ImVec2(x + 26.0f * s, top - 5.5f * s), hud::fade(who_col, alpha));
        }
        return top - 30.0f * s;
    };
    const float bottom = H - std::max(bar, 0.04f * H) - 22.0f * s;
    const dlg::Node& n = T.run.at();
    switch (T.run.phase) {
    case dlg::Phase::Line: {
        const float said = dlg::speak_length(n.say);
        const float tc = dlg::text_clock(n, T.line_t, V().line ? V().line->seconds : 0.0f);      // (a recorded line: typed to the recording)
        const size_t shown = dlg::chars_shown(n.say, tc);
        float frac = 1.0f;
        if (shown < n.say.size()) {
            const float t0 = dlg::char_start(n.say, shown > 0 ? shown - 1 : 0);
            frac = glm::clamp((tc - t0) / std::max(dlg::char_time(n.say[shown > 0 ? shown - 1 : 0]), 1e-3f), 0.0f, 1.0f);
        }
        const size_t show_n = std::min(n.say.size(), shown + (shown < n.say.size() ? 1 : 0));
        const float fade_in = glm::smoothstep(0.0f, 0.15f, tc);
        if (tc >= 0.0f) subtitle(upper(T.name), kAmber, n.say, show_n, shown >= n.say.size() ? 1.0f : frac, A * fade_in, bottom);
        // (all said: a small mark that a key goes on)
        if (tc > said + 0.4f) {
            const float p = 0.5f + 0.5f * std::sin(float(T.t) * 4.0f);
            dl->AddTriangleFilled(ImVec2(W * 0.5f - 6.0f * s, bottom + 10.0f * s), ImVec2(W * 0.5f + 6.0f * s, bottom + 10.0f * s), ImVec2(W * 0.5f, bottom + 17.0f * s), hud::fade(hud::kSoft, A * (0.35f + 0.4f * p)));
        }
        break; }
    case dlg::Phase::Serve: {
        // (what is made, small and spaced, over the lower bar)
        const std::string what = upper(T.serve_what);
        const float px = 18.0f * s, w = hud::spaced_w(fs, px, what.c_str());
        const float a2 = A * glm::smoothstep(0.0f, 0.4f, T.serve_t) * (1.0f - glm::smoothstep(kServeS - 0.5f, kServeS, T.serve_t));
        hud::spaced(dl, fs, px, ImVec2(W * 0.5f - 0.5f * w, bottom - 20.0f * s), hud::kSoft, what.c_str(), a2);
        dl->AddRectFilled(ImVec2(W * 0.5f - 13.0f * s, bottom + 6.0f * s), ImVec2(W * 0.5f + 13.0f * s, bottom + 8.5f * s), hud::fade(kAmber, a2));
        break; }
    case dlg::Phase::Choices: {
        // (her line is not kept over the choices: it has been said and heard - it read as clutter over the list;
        //  the list stands a little higher so the keys' hint under it is clear of the lower bar)
        const int cn = int(n.choices.size());
        const float ent_h = 46.0f * s, gap = 6.0f * s;
        const float list_h = float(cn) * ent_h + float(cn - 1) * gap;
        const float list_bottom = bottom - 10.0f * s;
        const float list_top = list_bottom - list_h;
        const float lw = std::min(W * 0.46f, 760.0f * s);
        const float x0 = W * 0.5f - 0.5f * lw;
        const float ct = T.choices_t;
        for (int i = 0; i < cn; ++i) {
            const dlg::Choice& c = n.choices[size_t(i)];
            const float st = film::ease((ct - 0.05f * float(i)) / 0.22f);      // (they come in one after the other)
            const float off = (1.0f - st) * 24.0f * s;
            const ImVec2 p0(x0 - off, list_top + float(i) * (ent_h + gap)), p1(x0 + lw - off, p0.y + ent_h);
            T.sel_box[i][0] = p0.x; T.sel_box[i][1] = p0.y; T.sel_box[i][2] = p1.x; T.sel_box[i][3] = p1.y;
            const float an = T.sel_anim[i];
            const float al = A * st;
            const float lean = 10.0f * s;
            // (the ground of every entry: a dark slanted panel; the chosen one an amber bar that grows, a white tick before it)
            dl->AddQuadFilled(ImVec2(p0.x + lean, p0.y), ImVec2(p1.x + lean, p0.y), ImVec2(p1.x, p1.y), ImVec2(p0.x, p1.y), hud::fade(IM_COL32(10, 12, 16, 200), al));
            if (an > 0.01f) {
                const float gw = (p1.x - p0.x) * (0.55f + 0.45f * film::ease(an));
                dl->AddQuadFilled(ImVec2(p0.x + lean, p0.y), ImVec2(p0.x + gw + lean, p0.y), ImVec2(p0.x + gw, p1.y), ImVec2(p0.x, p1.y), hud::fade(kAmber, an * al));
                dl->AddQuadFilled(ImVec2(p0.x - 12.0f * s + lean, p0.y), ImVec2(p0.x - 5.0f * s + lean, p0.y), ImVec2(p0.x - 5.0f * s, p1.y), ImVec2(p0.x - 12.0f * s, p1.y), hud::fade(hud::kText, an * al));
            }
            const ImU32 ink = hud::mix(IM_COL32(176, 182, 192, 255), IM_COL32(14, 15, 18, 255), an);
            char num[8]; std::snprintf(num, sizeof(num), "%d", i + 1);
            const float px = 25.0f * s;
            const ImVec2 ns = fb->CalcTextSizeA(px * 0.8f, 1e9f, 0.0f, num);
            dl->AddText(fb, px * 0.8f, ImVec2(p0.x + 20.0f * s + lean * 0.5f, p0.y + 0.5f * (ent_h - ns.y)), hud::fade(hud::mix(hud::kMute, IM_COL32(14, 15, 18, 200), an), al), num);
            const ImVec2 ts = fb->CalcTextSizeA(px, 1e9f, 0.0f, c.text.c_str());
            const ImVec2 tp(p0.x + 48.0f * s + lean * 0.5f + 8.0f * s * an, p0.y + 0.5f * (ent_h - ts.y));
            if (an < 0.6f) dl->AddText(fb, px, ImVec2(tp.x + 0.05f * px, tp.y + 0.05f * px), hud::fade(IM_COL32(0, 0, 0, 150), al * (1.0f - an)), c.text.c_str());
            dl->AddText(fb, px, tp, hud::fade(ink, al), c.text.c_str());
            if (!c.note.empty()) {
                const float rpx = px * 0.78f;
                const ImVec2 rs = fs->CalcTextSizeA(rpx, 1e9f, 0.0f, c.note.c_str());
                const long long price = std::atoll(c.note.c_str() + (c.note[0] == '$' ? 1 : 0));
                const bool short_of = c.note[0] == '$' && price > player_cash();
                dl->AddText(fs, rpx, ImVec2(p1.x - rs.x - 22.0f * s, p0.y + 0.5f * (ent_h - rs.y)), hud::fade(short_of && an < 0.5f ? hud::kBad : ink, al * 0.95f), c.note.c_str());
            }
        }
        // (the keys, small, under the list - the device last touched)
        {
            const char* keys = in_using_pad_ ? "A  CHOOSE     B  LEAVE" : "1 - 4 / CLICK  CHOOSE     ESC  LEAVE";
            const float px = 13.0f * s, w = hud::spaced_w(fs, px, keys);
            hud::spaced(dl, fs, px, ImVec2(W * 0.5f - 0.5f * w, list_bottom + 12.0f * s), hud::kMute, keys, A * glm::smoothstep(0.2f, 0.6f, ct));
        }
        break; }
    case dlg::Phase::Answer: {
        const dlg::Choice& c = n.choices[size_t(std::clamp(T.run.answer, 0, int(n.choices.size()) - 1))];
        const std::string& say = c.said();
        const float tc = dlg::text_clock(say, T.line_t, V().line ? V().line->seconds : 0.0f);      // (typed to his recording; unvoiced: at once)
        const size_t shown = V().line ? std::min(say.size(), dlg::chars_shown(say, tc) + 1) : say.size();
        if (T.line_t >= 0.0f) subtitle("YOU", hud::kSoft, say, shown, 1.0f, A * glm::smoothstep(0.0f, 0.12f, T.line_t), bottom);
        break; }
    default: break;
    }
    // ---- cash paid: top right, inside the bar, for a few seconds (the HUD's own cash is hidden in a talk)
    T.paid_t += ImGui::GetIO().DeltaTime;
    if (T.paid_t >= 0.0f && T.paid_t < 3.2f) {
        const float a2 = A * glm::smoothstep(0.0f, 0.2f, T.paid_t) * (1.0f - glm::smoothstep(2.6f, 3.2f, T.paid_t));
        char b[96]; std::snprintf(b, sizeof(b), "%s   $%lld LEFT", T.paid_text.c_str(), player_cash());
        const float px = 20.0f * s, w = hud::spaced_w(fs, px, b);
        hud::spaced(dl, fs, px, ImVec2(W - w - 40.0f * s, std::max(bar, 20.0f * s) - 30.0f * s + 4.0f * s), T.paid_text[0] == '-' ? hud::kSoft : hud::kGood, b, a2);
    }
}

}  // namespace vibe

// (declared where they are used - pilot.cpp, lights.cpp - in a block, which names the global namespace)
float talk_world_duck() { return vibe::talk_world_duck_(); }
void talk_lights_add() { vibe::talk_lights_add_(); }
void talk_face_add(uint32_t person, float* w) { vibe::talk_face_add_(person, w); }
bool talk_face_own(float* w) { return vibe::talk_face_own_(w); }

namespace vibe {
// The [E] TALK prompt shows now (talk_hud's test): player/seat.cpp offers no seat then - a talk takes the key first.
bool VulkanEngine::talk_offered() const {
    if (!talk_ || talk_->dialogs.empty() || talk_active() || state_ != State::Playing) return false;
    if (jeep_driving() || jeep_ride_ >= 0 || pilot_flying() || car_entry_busy() || sleep_busy() || seat_busy() || fly_mode_) return false;
    int di = -1;
    return talk_find(npc_views_, talk_->dialogs, player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f), player_.eye_position(), player_.forward(), kReach, true, di) >= 0;
}
}  // namespace vibe
