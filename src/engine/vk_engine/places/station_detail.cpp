// THE SERVICE STATION'S FINE DETAIL AND ITS MUSIC (2026-12-03; "make some music in the restaurant", "add
// higher detail objects in the restaurant and fuelstation shop. also outside").
//
// THE DETAIL IS A PLACE PACKAGE since 2026-12-09: assets/places/service_station/ (place.pkg; made by
// tools/gasstation/make_station_detail.py) - the small things of the diner, the shop and the forecourt, a second
// layer on the station's own model, read within 170 m, each zone drawn within its own distance of its box (the
// sidecar's `zone` lines), its colliders the level's from the start. The one loader of all packages streams it
// (package_stream.cpp); nothing of it is here any more but where the jukebox and the radio stand (`sound` lines).
//
// THE MUSIC. assets/music (tools/music/make_music.py: every note synthesised, nothing recorded or copied):
// the jukebox in the diner plays its four records in turn, the radio behind the shop's counter loops one
// quiet tune. Each is ONE stream of the spatialiser (audio.h "A STREAM"; engine/station_music.h has the
// record player and the two shapes): loudness by the distance down to nothing, the air's low-pass, the
// room's echo - and what is between: outside the building the walls take 18 dB of the lows and 34 dB of the
// highs (sound_occlusion.h, a source in a room the listener is not in), which is what makes it "music
// behind a wall". `Use` at the jukebox: the next record. The samples (25 MB as 16 bit) are read on a worker
// within kMusicIn and let go beyond kMusicOut.
//
// Hooks: VIBE_NO_STATION_MUSIC=1, VIBE_LOG_STATION=1 (every second each stream's record, place in it, distance,
// gain in dB, low-pass, what is between, what it puts into an ear in dBFS), VIBE_TEST_JUKE_SKIP=<s> (the next record
// every s seconds). The detail's own: VIBE_NO_PLACE=service_station (none), VIBE_LOG_PLACE=service_station (streaming,
// zones going on and off), VIBE_PLACE_LOD=service_station:0 (every zone whatever the distance: to measure).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/jobs.h"
#include "engine/resource.h"
#include "engine/place_package.h"
#include "engine/world_places.h"
#include "engine/station_music.h"
#include "engine/net/net.h"
#include "engine/vk_engine/server_world.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include "engine/globe.h"
#include "engine/world_sound.h"
#include "game/level.h"
#include "game/collision.h"

#include <imgui.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

void dress_group(game::LevelMesh& m, const std::string& name);       // (rocket.cpp: a g_* material's look)

namespace sm = station_music;

struct VulkanEngine::StationDetailState {
    glm::vec3 base{0.0f};
    glm::vec3 plot_lo{0.0f}, plot_hi{0.0f};
    // the music
    glm::vec3 juke{0.0f}, radio{0.0f};
    bool has_juke = false, has_radio = false;
    enum MStage { MOut, MReading, MIn };
    MStage mstage = MOut;
    struct Music { std::vector<sm::Record> juke, radio; };
    std::future<std::shared_ptr<Music>> mjob;
    std::shared_ptr<Music> music;
    sm::RecordPlayer juke_player, radio_player;
    uint32_t juke_snd = 0, radio_snd = 0;
    AudioEngine::Heard juke_heard{}, radio_heard{};
    double last_t = 0.0, log_t = 0.0, skip_t = 0.0, shown_t = -100.0;
    double local_ms = 0.0, sync_t = 0.0;         // (the clock of a game alone; the next look at where the record should be)
    bool mwarned = false;
};

// THE JUKEBOX IS ONE FOR EVERYBODY (LAN, protocol 28): "record `rec` began at `start_ms` of the session's
// clock" (station_music.h spot_at makes the place in the record of it). The one who presses `Use` tells the
// others (net::Event::Juke); the host repeats it every 8 s (multiplayer.cpp), so that somebody who joins or
// comes near later hears the same record at the same place. A game alone counts its own clock.
namespace { struct JukeAnchor { uint32_t start_ms = 0; int rec = 0; bool news = false; }; JukeAnchor& juke_anchor() { static JukeAnchor a; return a; } }
void juke_told(uint32_t start_ms, int rec) {
    JukeAnchor& A = juke_anchor();
    if (A.start_ms == start_ms && A.rec == rec) return;
    A.start_ms = start_ms; A.rec = rec; A.news = true;
}
void juke_now(uint32_t& start_ms, int& rec) { start_ms = juke_anchor().start_ms; rec = juke_anchor().rec; }

namespace {
template <class S> uint32_t juke_clock(net::Session* n, const S& D) {      // (S: the engine's StationDetailState, private to it)
    return n && n->role() != net::Role::Off && n->clock_known() ? uint32_t(n->session_ms()) : uint32_t(D.local_ms);
}
// The next record, here and for everybody: the player fades the one that plays and begins the next.
template <class S> void juke_next(net::Session* n, S& D) {
    if (!D.music || D.music->juke.empty()) return;
    JukeAnchor& A = juke_anchor();
    A.rec = (D.juke_player.now() + 1) % int(D.music->juke.size());
    A.start_ms = juke_clock(n, D) + uint32_t((sm::kFadeS + sm::kGapS / 3.0f) * 1000.0f);
    D.juke_player.skip();
    D.sync_t = 0.0;
    if (n && n->role() != net::Role::Off) {
        net::Event e{}; e.kind = net::Event::Juke; e.from = n->id(); e.to = A.start_ms; e.v = float(A.rec);
        n->send_event(e);
    }
}
constexpr float kIn = 170.0f, kOut = 230.0f;               // the detail's file: read within / given back beyond (m from the plot)
constexpr float kMusicIn = 200.0f, kMusicOut = 320.0f;     // the records' samples
bool sd_mute()  { static const bool v = std::getenv("VIBE_NO_STATION_MUSIC") != nullptr; return v; }
bool sd_log()   { static const bool v = std::getenv("VIBE_LOG_STATION") != nullptr; return v; }
float box_distance(glm::vec3 p, glm::vec3 lo, glm::vec3 hi) { return glm::distance(p, glm::clamp(p, lo, hi)); }
size_t juke_read(void* u, float* out, size_t n) { return static_cast<sm::RecordPlayer*>(u)->read(out, n); }
float to_db(float g) { return 20.0f * std::log10(std::max(g, 1e-6f)); }
}  // namespace

void VulkanEngine::stdet_init() {
    if (stdet_) return;
    stdet_ = new StationDetailState();
    StationDetailState& D = *stdet_;
    D.base = places::home().origin("service_station", glm::vec3(kStationX, kStationH, kStationZ));
    D.plot_lo = D.base + glm::vec3(-28.0f, -1.0f, -36.0f); D.plot_hi = D.base + glm::vec3(26.0f, 8.0f, 36.0f);
    place_package::records();     // (the packages are mounted: pkg:service_station/)
    const res::Blob blob = res::read("pkg:service_station/detail.col");
    if (!blob.ok) { log::warnf("[station] the package service_station has no detail.col - no jukebox, no radio (blender -b --python tools/gasstation/make_station_detail.py)"); return; }
    const std::string_view t = blob.text();
    for (size_t a = 0; a < t.size();) {
        size_t e = t.find('\n', a);
        if (e == std::string_view::npos) e = t.size();
        const std::string ln(t.substr(a, e - a));
        a = e + 1;
        glm::vec3 p; char nm[48] = {};
        if (std::sscanf(ln.c_str(), "sound %47s %f %f %f", nm, &p.x, &p.y, &p.z) == 4) {
            if (std::strcmp(nm, "jukebox") == 0) { D.juke = D.base + p; D.has_juke = true; }
            else if (std::strcmp(nm, "radio") == 0) { D.radio = D.base + p; D.has_radio = true; }
        }
    }
    log::infof("[station] jukebox %s, radio %s (the music is streamed in within %.0f m; the fine detail is the package service_station)",
               D.has_juke ? "placed" : "none", D.has_radio ? "placed" : "none", double(kMusicIn));
}

void VulkanEngine::stdet_poll() {
    if (!stdet_) return;
    StationDetailState& D = *stdet_;
    const double now = glfwGetTime();
    const float dt = D.last_t > 0.0 ? float(std::min(now - D.last_t, 0.25)) : 0.0f;
    D.last_t = now;
    D.local_ms += double(dt) * 1000.0;
    const bool home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const float d = home ? box_distance(eye, D.plot_lo, D.plot_hi) : 1e9f;

    // ------------------------------------------------------------------ the music
    if (world_sound_ && !sd_mute() && (D.has_juke || D.has_radio)) {
        switch (D.mstage) {
        case StationDetailState::MOut:
            if (d < kMusicIn) {
                D.mjob = std::async(std::launch::async, []() { jobs::Background bg;
                    auto M = std::make_shared<StationDetailState::Music>();
                    for (int k = 0; k < 2; ++k) {
                        std::vector<sm::Record> list = sm::read_playlist("assets/music/playlist.txt", k == 0 ? "jukebox" : "radio");
                        for (sm::Record& r : list) {
                            if (!sm::read_wav(("assets/music/" + r.file).c_str(), r)) continue;
                            (k == 0 ? M->juke : M->radio).push_back(std::move(r));
                        }
                    }
                    return M;
                });
                D.mstage = StationDetailState::MReading;
            }
            break;
        case StationDetailState::MReading:
            if (D.mjob.valid() && D.mjob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                D.music = D.mjob.get();
                if (D.music->juke.empty() && D.music->radio.empty()) {
                    if (!D.mwarned) log::warnf("[station] assets/music/playlist.txt or its records missing - no music (blender -b --python tools/music/make_music.py)");
                    D.mwarned = true;
                } else {
                    size_t bytes = 0; float secs = 0.0f;
                    for (const auto* L : { &D.music->juke, &D.music->radio }) for (const sm::Record& r : *L) { bytes += r.pcm.size() * 2; secs += float(r.pcm.size()) / float(r.rate); }
                    if (!D.music->juke.empty()) { const int r = D.music->juke[0].rate; D.juke_player.set(&D.music->juke, size_t(sm::kGapS * float(r)), size_t(sm::kFadeS * float(r))); }
                    if (!D.music->radio.empty()) { const int r = D.music->radio[0].rate; D.radio_player.set(&D.music->radio, 0, size_t(sm::kFadeS * float(r))); }
                    log::infof("[station] music in: %zu records for the jukebox, %zu for the radio (%.0f s, %.1f MB)", D.music->juke.size(), D.music->radio.size(), double(secs), double(bytes) / 1e6);
                }
                D.mstage = StationDetailState::MIn;
            }
            break;
        case StationDetailState::MIn:
            if (d > kMusicOut) {
                if (D.juke_snd) { world_sound_->stream_stop(D.juke_snd); D.juke_snd = 0; }
                if (D.radio_snd) { world_sound_->stream_stop(D.radio_snd); D.radio_snd = 0; }
                D.music.reset();                      // (the streams are stopped: nobody reads the samples any more)
                D.mstage = StationDetailState::MOut;
                if (sd_log()) log::infof("[station] music given back (%.0f m from the plot)", double(d));
            }
            break;
        }
        if (D.mstage == StationDetailState::MIn && D.music) {
            const float dj = glm::distance(eye, D.juke), dr = glm::distance(eye, D.radio);
            if (D.has_juke && !D.music->juke.empty()) {
                if (!D.juke_snd && dj < sm::kJukeHear + 10.0f)
                    D.juke_snd = world_sound_->stream_start("jukebox", juke_read, &D.juke_player, D.music->juke[0].rate, sound_space::Shape{ sm::kJukeRef, sm::kJukeTop, sm::kJukeHear });
                if (D.juke_snd) {
                    D.juke_heard = world_sound_->stream_update(D.juke_snd, D.juke, glm::vec3(0.0f), sm::kJukeLevel);
                    if (dj > sm::kJukeHear + 40.0f) { world_sound_->stream_stop(D.juke_snd); D.juke_snd = 0; D.juke_heard = {}; }
                }
            }
            if (D.has_radio && !D.music->radio.empty()) {
                if (!D.radio_snd && dr < sm::kRadioHear + 10.0f)
                    D.radio_snd = world_sound_->stream_start("shop radio", juke_read, &D.radio_player, D.music->radio[0].rate, sound_space::Shape{ sm::kRadioRef, sm::kRadioTop, sm::kRadioHear });
                if (D.radio_snd) {
                    D.radio_heard = world_sound_->stream_update(D.radio_snd, D.radio, glm::vec3(0.0f), sm::kRadioLevel);
                    if (dr > sm::kRadioHear + 30.0f) { world_sound_->stream_stop(D.radio_snd); D.radio_snd = 0; D.radio_heard = {}; }
                }
            }
            static const float kSkip = [] { const char* e = std::getenv("VIBE_TEST_JUKE_SKIP"); return e ? float(std::atof(e)) : 0.0f; }();
            if (kSkip > 0.0f && D.juke_snd && (D.skip_t += dt) >= kSkip) { D.skip_t = 0.0; juke_next(net_, D); }
            // (where the record should be by the session's clock: looked at once a second and when somebody chose another)
            if (D.juke_snd && !D.music->juke.empty()) {
                JukeAnchor& A = juke_anchor();
                const uint32_t ms = juke_clock(net_, D);
                if (((D.sync_t += dt) >= 1.0 || A.news) && int32_t(ms - A.start_ms) >= 0) {
                    D.sync_t = 0.0; A.news = false;
                    const int rate = std::max(D.music->juke[0].rate, 1);
                    std::vector<size_t> len;
                    for (const sm::Record& r : D.music->juke) len.push_back(r.pcm.size());
                    const sm::Spot s = sm::spot_at(len, size_t(sm::kGapS * float(rate)), A.rec, uint64_t(ms - A.start_ms) * uint64_t(rate) / 1000u);
                    const float want = float(s.pos) / float(rate);
                    if (s.rec != D.juke_player.now() || std::fabs(D.juke_player.seconds() - want) > 0.75f) {
                        D.juke_player.seek(s);
                        if (sd_log() || std::getenv("VIBE_LOG_NET")) log::infof("[station] the jukebox is set to the session's: record %d at %.1f s", s.rec, double(want));
                    }
                }
            }
            if (sd_log() && (D.log_t += dt) >= 1.0) {
                D.log_t = 0.0;
                auto say = [&](const char* what, uint32_t snd, const AudioEngine::Heard& h, const sm::RecordPlayer& P, const std::vector<sm::Record>& L, float dist) {
                    if (!snd) { log::infof("[station] %s: no voice (%.0f m away)", what, double(dist)); return; }
                    const int k = std::clamp(P.now(), 0, int(L.size()) - 1);
                    log::infof("[station] %s: \"%s\" at %.0f s, %.1f m away: gain %.1f dB, low-pass %.0f Hz, blocked %.0f %% (between: 0x%x), reverb share %.1f dB, in the ear %.1f dBFS",
                               what, L[size_t(k)].title.c_str(), double(P.seconds()), double(dist), double(to_db(h.gain)), double(h.cutoff_hz), double(h.occlusion * 100.0f),
                               unsigned(h.between), double(to_db(h.send)), double(to_db(h.out_rms)));
                };
                if (D.has_juke && !D.music->juke.empty()) say("jukebox", D.juke_snd, D.juke_heard, D.juke_player, D.music->juke, dj);
                if (D.has_radio && !D.music->radio.empty()) say("radio", D.radio_snd, D.radio_heard, D.radio_player, D.music->radio, dr);
            }
        }
    }
}

void beach_music_stop(WorldSound* ws);      // (places/beach_music.cpp: the other music stream - stopped here too, before the sound engine goes)
void VulkanEngine::stdet_destroy() {
    beach_music_stop(world_sound_.get());
    if (!stdet_) return;
    StationDetailState& D = *stdet_;
    if (world_sound_) {
        if (D.juke_snd) world_sound_->stream_stop(D.juke_snd);
        if (D.radio_snd) world_sound_->stream_stop(D.radio_snd);
    }
    if (D.mjob.valid()) D.mjob.wait();
    delete stdet_;
    stdet_ = nullptr;
}

// The jukebox within reach and looked at: `Use` puts the next record on.
bool VulkanEngine::stdet_juke_in_reach() const {
    if (!stdet_ || !stdet_->has_juke || !stdet_->juke_snd) return false;
    const glm::vec3 eye = player_.eye_position();
    const glm::vec3 to = stdet_->juke - eye;
    const float d = glm::length(to);
    if (d > 2.4f) return false;
    const glm::vec3 fwd(std::sin(player_.yaw) * std::cos(player_.pitch), std::sin(player_.pitch), -std::cos(player_.yaw) * std::cos(player_.pitch));
    return d < 0.7f || glm::dot(to / d, fwd) > 0.5f;
}

bool VulkanEngine::stdet_use() {
    if (!stdet_juke_in_reach()) return false;
    juke_next(net_, *stdet_);
    stdet_->shown_t = glfwGetTime();
    log::info("[station] the jukebox: next record");
    return true;
}

void VulkanEngine::stdet_hud() {
    if (!stdet_ || state_ != State::Playing || !stdet_->music) return;
    StationDetailState& D = *stdet_;
    const bool reach = stdet_juke_in_reach();
    const double since = glfwGetTime() - D.shown_t;
    if (!reach && since > 5.0) return;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = hud::scale(H);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    auto text = [&](float px, ImVec2 p, ImU32 col, const char* t) { hud::text(dl, fs, px, p, col, t); };      // (the look: ui/hud_style.h)
    const ImU32 kDim = hud::kSoft;
    float y = H * 0.62f;
    if (reach) y += hud::key_prompt(dl, fs, s, W * 0.5f, y, bind_label(Action::Use).c_str(), "NEXT RECORD") + 10.0f * s;
    if (!D.music->juke.empty()) {         // what plays: at the jukebox, and for a few seconds after a record was chosen
        const int k = std::clamp(D.juke_player.now(), 0, int(D.music->juke.size()) - 1);
        char buf[160];
        std::snprintf(buf, sizeof(buf), "%d / %zu   %s", k + 1, D.music->juke.size(), D.music->juke[size_t(k)].title.c_str());
        const float px = 22.0f * s;
        const ImVec2 sz = fs->CalcTextSizeA(px, 1e9f, 0.0f, buf);
        text(px, ImVec2(W * 0.5f - sz.x * 0.5f, y), kDim, buf);
    }
}

}  // namespace vibe
