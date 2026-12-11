// GUNSHOTS HEARD (2026-12-11, agent "gunsfx"; docs/ARCHITECTURE.md "Weapon sounds").
//
// Every shot in the game comes here: the player's own (combat.cpp fire_projectile), another player's
// (multiplayer.cpp), an armed NPC's (wanted_world.cpp - on the host and as the host's event on a client).
//
//   the player's own    the CLOSE layer at the ear, dry and at once (no delay, no distance); among hills
//                       or buildings the surroundings' rolling echoes come back as well (rate-limited).
//   anybody else's      from where the gun is: the layers engine/gun_sound.h picks for the distance and the
//                       surroundings (sound_env.cpp: land, walls, hills -> echo_amount), each a fire-and-forget
//                       effect (WorldSound::play_effect: panned, what is between, its own low-pass) delayed by
//                       the speed of sound and darkened by the air. The long rolling-echo layer at most once in
//                       kHillsGapS (a burst's echoes run together anyway; the others' rounds get the open far
//                       layer in its place) - a burst never holds dozens of 5 s voices.
//   a bullet going by   somebody else's bullet whose step passes the listener within gun_sound::kPassRadiusM
//                       (combat.cpp update_projectiles -> bullet_passby): a crack (nearer than 2.2 m) or a whiz
//                       from the nearest point, one in kPassGapS at most, at a moderate level.
//
// The files are assets/sounds/weapons/*.wav (engine/gunfire_synth.h writes any that are missing on the first shot).
// VIBE_LOG_GUNSFX=1: every shot heard (distance, echo, the layers' gains), every pass-by, the surroundings each second.
// VIBE_TEST_GUNSFX=<frame>: the demonstration (below): bursts at 10, 80, 400 m, then 400 m among the hills, then bullets
// going past - for a recording (VIBE_AUDIO_RECORD).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/sound_env.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/gun_sound.h"
#include "engine/gunfire_synth.h"
#include "engine/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace vibe {

namespace {
namespace gs = gun_sound;

constexpr int kFiles = int(ClipID::BulletPass4) - int(ClipID::GunRifleClose1) + 1;
static_assert(kFiles == 21, "audio.h's gun clips and gunfire_synth::files() are one list");

// Levels (play_effect's volume; the files are loudness-matched, gunfire_synth.h finish()).
constexpr float kLocalLevel   = 0.80f;   // the player's own report at the ear
constexpr float kRemoteLevel  = 1.30f;   // somebody else's, x gun_sound::level(d) (at 10 m: 1.1 - a burst there reaches the output limiter; set by the demo recording against the wind on a hilltop)
constexpr float kLayerTrim[gs::kLayers] = { 1.0f, 1.4f, 1.7f, 2.4f };      // (the dull layers heard as loud as the bright close one: +3, +4.6, +7.6 dB - by the demo recording; the hills' echoes have to stand over the wind)
constexpr float kPistolLevel  = 0.75f;   // the service pistol against the rifle
constexpr float kPistolFarPitch = 1.12f; // ... its far layers are the rifle's, a little higher
constexpr float kOwnEchoLevel = 0.30f;   // the surroundings answering one's own shot (among hills / buildings)
constexpr float kOwnEchoSkipS = 0.20f;   // ... the far-hills layer from here on (its crack is the gun's own, already heard)
constexpr float kHillsGapS    = 0.30f;   // one rolling-echo voice in this long, at most
constexpr float kCrackMissM   = 2.2f;    // a bullet nearer than this cracks; further out it whizzes

int  g_state = 0;                        // 0 not tried, 1 ready, -1 no files
uint32_t g_turn = 0;
gs::PassGate g_pass, g_hills;
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool lg() { static const bool l = std::getenv("VIBE_LOG_GUNSFX") != nullptr; return l; }      // VIBE_LOG_GUNSFX=1: each shot heard (distance, echo, the layers' gains, level, delay, what is between), each pass-by, the surroundings each second; =2 also, once, the hills measure on a 400 m grid 2.4 km round the player

struct Set { ClipID first; int n; };
Set set_of(bool pistol, int layer) {
    switch (layer) {
    case gs::Close:   return pistol ? Set{ ClipID::GunPistolClose1, 3 } : Set{ ClipID::GunRifleClose1, 4 };
    case gs::Mid:     return pistol ? Set{ ClipID::GunPistolMid1, 2 } : Set{ ClipID::GunRifleMid1, 3 };
    case gs::FarOpen: return { ClipID::GunFarOpen1, 2 };
    default:          return { ClipID::GunFarHills1, 3 };
    }
}
ClipID pick(Set s) { return ClipID(int(s.first) + int(g_turn++ % uint32_t(s.n))); }

// THE DEMONSTRATION (VIBE_TEST_GUNSFX): a list of rounds, each fired at its time from a place round the listener.
struct TestRound { float t; glm::vec3 from, dir; bool bullet; };
struct TestGo { float t; float x, z, yaw; };
struct Test { bool on = false, built = false; float clock = 0.0f; double t0 = 0.0; size_t next = 0, next_go = 0; std::vector<TestRound> rounds; std::vector<TestGo> goes; };
Test g_test;
}  // namespace

static bool gun_ready(AudioEngine& audio) {
    if (g_state != 0) return g_state > 0;
    const int made = gunfire_synth::make_missing();
    if (made > 0) log::infof("[gunsfx] %d sound file(s) made now under %s (engine/gunfire_synth.h)", made, gunfire_synth::kDir);
    size_t n = 0; const gunfire_synth::File* f = gunfire_synth::files(n);
    g_state = made < 0 || int(n) != kFiles ? -1 : 1;
    for (size_t i = 0; g_state > 0 && i < n; ++i) audio.load_clip(ClipID(int(ClipID::GunRifleClose1) + int(i)), std::string(gunfire_synth::kDir) + "/" + f[i].name);
    if (g_state < 0) log::warnf("[gunsfx] the gunshot files could not be made under %s: the old shot sound", gunfire_synth::kDir);
    return g_state > 0;
}

void VulkanEngine::play_rifle_shot(glm::vec3 at, bool local, bool pistol) {
    if (!audio_ || !world_sound_) return;
    if (!gun_ready(*audio_)) { world_sound_->play_at(ClipID::Shot, at, 0.8f); return; }
    const float echo = sound_env_ ? gs::echo_amount(sound_env_->echo_land, sound_env_->echo_walls, sound_env_->echo_hills) : 0.0f;
    const float wl = pistol ? kPistolLevel : 1.0f;
    const float jit = 1.0f + 0.03f * (frand(spawn_rng_state_) - 0.5f);
    if (local) {
        audio_->play_local(pick(set_of(pistol, gs::Close)), kLocalLevel * wl, 0.02f, 0.05f);
        const float e = gs::smooth(gs::kEchoFrom, gs::kEchoFull, echo);
        if (e > 0.05f && g_hills.allow(now_s(), kHillsGapS))
            world_sound_->play_effect(pick(set_of(false, gs::FarHills)), at, kOwnEchoLevel * e * wl, jit * (pistol ? kPistolFarPitch : 1.0f), 0.0f, 0.0f, 2, kOwnEchoSkipS, false);
        return;
    }
    const float d = glm::distance(at, audio_->ear());
    if (d >= gs::kHearM) return;
    gs::Mix m = gs::layers(d, echo);
    if (m.g[gs::FarHills] > 0.0f && !g_hills.allow(now_s(), kHillsGapS)) {        // (its echoes are still rolling: this round's far crack in the open layer)
        m.g[gs::FarOpen] = std::sqrt(m.g[gs::FarOpen] * m.g[gs::FarOpen] + m.g[gs::FarHills] * m.g[gs::FarHills]);
        m.g[gs::FarHills] = 0.0f;
    }
    // what is between: asked once for the shot, softened (gun_sound.h occ_gain: a shot carries over a rise)
    const sound_occl::Result oc = audio_->occlusion_at(at);
    const float level = gs::level(d) * kRemoteLevel * wl * gs::occ_gain(oc.gain), delay = gs::delay_s(d);
    const float air = (std::min)(gs::air_cutoff_hz(d), gs::occ_cutoff_hz(oc.cutoff_hz));
    for (int L = 0; L < gs::kLayers; ++L) {
        if (m.g[L] < 0.03f) continue;
        const bool far_layer = L >= gs::FarOpen;
        const float lp = far_layer ? (std::min)(air * 2.0f, 18000.0f) : air;            // (the far layers are dull already)
        world_sound_->play_effect(pick(set_of(pistol, L)), at, level * m.g[L] * kLayerTrim[L], jit * (pistol && far_layer ? kPistolFarPitch : 1.0f), delay, lp, 2, 0.0f, false);
    }
    if (lg()) {
        log::infof("[gunsfx] shot %s at %.0f m, echo %.2f: close %.2f mid %.2f far-open %.2f far-hills %.2f, level %.3f, after %.2f s, air %.0f Hz; between: gain %.2f, %.0f Hz (what 0x%x: land at %.1f m, %d trees)",
                   pistol ? "pistol" : "rifle", double(d), double(echo), double(m.g[0]), double(m.g[1]), double(m.g[2]), double(m.g[3]), double(level), double(delay), double(air), double(oc.gain), double(oc.cutoff_hz), unsigned(oc.what), double(oc.land_z), oc.trees); }
}

void VulkanEngine::bullet_passby(glm::vec3 a, glm::vec3 b, glm::vec3 muzzle) {
    if (!audio_ || !world_sound_ || g_state <= 0) return;
    const glm::vec3 ear = audio_->ear();
    float t = 0.0f, miss = 0.0f;
    if (!gs::closest(a, b, ear, t, miss)) return;
    const glm::vec3 p = a + (b - a) * t;
    if (!gs::pass_heard(miss, glm::distance(p, muzzle))) { if (lg() && miss < 10.0f) log::infof("[gunsfx] a bullet %.1f m from the ear, %.0f m from its gun: no pass-by", double(miss), double(glm::distance(p, muzzle))); return; }
    if (!g_pass.allow(now_s())) { if (lg()) log::infof("[gunsfx] pass-by at %.1f m: held back (one in %.1f s)", double(miss), double(gs::kPassGapS)); return; }
    const int k = (miss < kCrackMissM ? 0 : 2) + int(g_turn++ & 1u);
    world_sound_->play_effect(ClipID(int(ClipID::BulletPass1) + k), p, gs::pass_level(miss), 1.0f + 0.06f * (frand(spawn_rng_state_) - 0.5f), gs::delay_s(miss), 0.0f, 2, 0.0f, false);
    if (lg()) log::infof("[gunsfx] pass-by at %.1f m: %s", double(miss), k < 2 ? "crack" : "whiz");
}

// Once a frame (combat.cpp): the demonstration's rounds.
void VulkanEngine::tick_rifle_sounds(float dt) {
    if (static bool scanned = false; !scanned && frame_number_ > 200) {     // VIBE_LOG_GUNSFX=2: also, once, the hills measure on a 400 m grid 2.4 km round the player (to find open land and hills)
        scanned = true;
        if (const char* l = std::getenv("VIBE_LOG_GUNSFX"); l && std::atoi(l) >= 2) {
            const glm::vec3 c = player_.position;
            for (int j = -6; j <= 6; ++j) {
                char row[512]; int at = 0;
                for (int i = -6; i <= 6 && at < 480; ++i) {
                    const float x = c.x + 400.0f * float(i), z = c.z + 400.0f * float(j), y = car_ground(x, z) + 1.7f;
                    at += std::snprintf(row + at, sizeof(row) - size_t(at), " %4.2f", double(gs::hills_measure(x, y, z, rt_.water_level, [this](float a, float b) { return sample_terrain_height(a, b); })));
                }
                log::infof("[gunsfx] hills z %+6.0f (x %+.0f .. %+.0f by 400 m):%s", double(c.z + 400.0f * float(j)), double(c.x - 2400.0f), double(c.x + 2400.0f), row);
            }
        }
    }
    static const char* tg = std::getenv("VIBE_TEST_GUNSFX");      // VIBE_TEST_GUNSFX=<frame>: the gunshot demonstration from that frame - bursts at 10, 80 and 400 m from where the player stands, then (VIBE_TEST_GUNSFX_HILLS=<x>,<z>[,<yaw>]: put there) 400 m among the hills, then bullets going past; about 40 s, then the run ends
    if (!tg || !audio_) return;
    Test& T = g_test;
    if (!T.built) {
        if (int64_t(frame_number_) < std::atoll(tg)) return;
        T.built = true; T.on = true;
        // a burst of n rounds from `right` m to the right and `ahead` m ahead of the listener as he stands when it fires;
        // `miss` > 0: real bullets, aimed that far beside his ear
        auto burst = [&](float t0, float right, float ahead, int n, float miss = 0.0f) {
            for (int i = 0; i < n; ++i) T.rounds.push_back({ t0 + float(i) / kRifleRps, glm::vec3(right, 0.0f, ahead), glm::vec3(miss, 0.0f, 0.0f), miss > 0.0f });
        };
        float ox = 0.0f, oz = 0.0f, oyaw = player_.yaw;
        if (const char* o = std::getenv("VIBE_TEST_GUNSFX_OPEN"); o && std::sscanf(o, "%f,%f,%f", &ox, &oz, &oyaw) >= 2) T.goes.push_back({ 0.1f, ox, oz, oyaw });   // VIBE_TEST_GUNSFX_OPEN=<x>,<z>[,<yaw>]: where the demonstration's first part (open land) is heard
        burst(1.0f, 3.0f, 10.0f, 6);          // 10 m
        burst(4.5f, 10.0f, 80.0f, 6);         // 80 m
        burst(8.0f, 60.0f, 400.0f, 6);        // 400 m, here (open land)
        for (int b = 0; b < 3; ++b) burst(12.0f + 2.5f * float(b), 25.0f, 120.0f, 6, 1.5f + float(b));     // bullets going past, 1.5 .. 3.5 m (open land: nothing in their way)
        float x = 0.0f, z = 0.0f, yaw = player_.yaw;
        if (const char* h = std::getenv("VIBE_TEST_GUNSFX_HILLS"); h && std::sscanf(h, "%f,%f,%f", &x, &z, &yaw) >= 2) T.goes.push_back({ 20.5f, x, z, yaw });   // VIBE_TEST_GUNSFX_HILLS=<x>,<z>[,<yaw>]: where the demonstration's hills part is heard
        burst(22.5f, 60.0f, 400.0f, 6);       // 400 m among the hills
        burst(28.5f, 10.0f, 80.0f, 6);        // 80 m among the hills
        log::infof("[gunsfx] test: the demonstration starts at frame %llu (%zu rounds)", static_cast<unsigned long long>(frame_number_), T.rounds.size());
    }
    if (!T.on) return;
    (void)dt;
    if (T.t0 == 0.0) T.t0 = now_s();
    T.clock = float(now_s() - T.t0);      // (the wall clock: a test run's frame time may be fixed, the sound is not)
    while (T.next_go < T.goes.size() && T.goes[T.next_go].t <= T.clock) {
        const TestGo& g = T.goes[T.next_go++];
        player_.position = glm::vec3(g.x, car_ground(g.x, g.z) + game::Player::kHalfExtents.y + 0.15f, g.z);
        player_.velocity = glm::vec3(0.0f); prev_player_position_ = player_.position; player_.yaw = g.yaw; player_.pitch = 0.0f;
        log::infof("[gunsfx] test: the listener put at (%.0f, %.1f, %.0f)", double(g.x), double(player_.position.y), double(g.z));
    }
    while (T.next < T.rounds.size() && T.rounds[T.next].t <= T.clock) {
        const TestRound& R = T.rounds[T.next++];
        const glm::vec3 eye = player_.eye_position();
        const glm::vec3 f(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw)), r(-f.z, 0.0f, f.x);
        glm::vec3 from = eye + r * R.from.x + f * R.from.z;
        from.y = car_ground(from.x, from.z) + 1.6f;
        if (R.bullet) from.y = (std::max)(from.y, eye.y + 12.0f);      // (as from a rise: the bullets clear the ground between)
        if (R.bullet) {
            const glm::vec3 aim = eye + r * R.dir.x;               // (beside the ear, on the shooter's side)
            mp_->remote_shot = true;
            fire_projectile(from, glm::normalize(aim - from), true);
            mp_->remote_shot = false;
        }
        play_rifle_shot(from, false);
    }
    if (T.next >= T.rounds.size() && T.clock > T.rounds.back().t + 6.0f) { T.on = false; log::info("[gunsfx] test: the demonstration is over - the run ends"); opts_.max_frames = int(frame_number_) + 2; }
}

}  // namespace vibe
