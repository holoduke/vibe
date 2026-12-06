// THE SERVICE STATION'S FINE DETAIL AND ITS MUSIC (2026-12-03; "make some music in the restaurant", "add
// higher detail objects in the restaurant and fuelstation shop. also outside").
//
// THE DETAIL. tools/gasstation/make_station_detail.py -> assets/gasstation/detail.mesh + detail.col: the
// small things of the diner, the shop and the forecourt (a jukebox, napkin holders, menus, a pie case, heat
// lamps, the menu boards' lettering, a neon sign; a magazine rack, a lottery stand, the cigarette wall, a
// mirror and cameras; pump price displays, squeegee buckets, a payphone, vending machines, kerb stops ...).
// The station's own model (gasstation.mesh, rocket.cpp place_gasstation) is the level's and is always there;
// this is a second layer on it that costs nothing from afar:
//   * every group in detail.mesh is `<zone>.<material>`; detail.col names each zone's box and the distance
//     from that box within which it is shown (`zone <name> x0 y0 z0 x1 y1 z1 show_m`): the rooms' things from
//     a few dozen metres (they are behind glass), the forecourt's from further;
//   * the file is read on a worker when the eye comes within kIn of the plot, made into GPU parts a few a
//     frame (make_mesh_part: each gets its coarser index levels and takes part in the contribution cull like
//     any mesh part), and given back beyond kOut;
//   * a zone that is not shown is not drawn AND not in the ray-tracing structure (stdet_parts leaves it out;
//     hw_gen_ counts the change).
// Its colliders (`box`) are the level's from the start (stdet_init), as the station's own.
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
// Hooks: VIBE_NO_STATION_DETAIL=1 (no second layer), VIBE_NO_STATION_MUSIC=1, VIBE_LOG_STATION=1 (streaming,
// zones going on and off with triangle counts; every second each stream's record, place in it, distance,
// gain in dB, low-pass, what is between, what it puts into an ear in dBFS), VIBE_STATION_DETAIL_ALL=1 (every
// zone shown whatever the distance: to measure), VIBE_TEST_JUKE_SKIP=<s> (the next record every s seconds).
#include "engine/vk_engine/internal.h"
#include "engine/jobs.h"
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
    // zones (detail.col)
    struct Zone { std::string name; glm::vec3 lo, hi; float show = 60.0f; bool on = false; size_t tris = 0; };
    std::vector<Zone> zones;
    // the model, streamed
    enum Stage { Out, Reading, Building, In };
    Stage stage = Out;
    struct Item { game::LevelMesh mesh; int zone = -1; };
    std::future<std::vector<Item>> job;
    std::vector<Item> items;
    size_t next = 0;
    struct Part { CastleMeshGpu g; int zone = -1; };
    std::vector<Part> parts, building;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    bool warned = false;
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
bool sd_off()   { static const bool v = std::getenv("VIBE_NO_STATION_DETAIL") != nullptr; return v; }
bool sd_mute()  { static const bool v = std::getenv("VIBE_NO_STATION_MUSIC") != nullptr; return v; }
bool sd_log()   { static const bool v = std::getenv("VIBE_LOG_STATION") != nullptr; return v; }
bool sd_all()   { static const bool v = std::getenv("VIBE_STATION_DETAIL_ALL") != nullptr; return v; }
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
    FILE* fp = std::fopen("assets/gasstation/detail.col", "r");
    if (!fp) { log::warnf("[station] assets/gasstation/detail.col missing - no fine detail, no jukebox (blender -b --python tools/gasstation/make_station_detail.py)"); return; }
    char line[240];
    int boxes = 0;
    while (std::fgets(line, sizeof(line), fp)) {
        glm::vec3 a, b; float show = 0.0f; char nm[48] = {};
        if (std::sscanf(line, "zone %47s %f %f %f %f %f %f %f", nm, &a.x, &a.y, &a.z, &b.x, &b.y, &b.z, &show) == 8) {
            D.zones.push_back({ nm, D.base + glm::min(a, b), D.base + glm::max(a, b), show, false, 0 });
        } else if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
            if (!sd_off()) { world_.aabbs.push_back({ D.base + glm::min(a, b), D.base + glm::max(a, b) }); ++boxes; }
        } else if (std::sscanf(line, "sound %47s %f %f %f", nm, &a.x, &a.y, &a.z) == 4) {
            if (std::strcmp(nm, "jukebox") == 0) { D.juke = D.base + a; D.has_juke = true; }
            else if (std::strcmp(nm, "radio") == 0) { D.radio = D.base + a; D.has_radio = true; }
        }
    }
    std::fclose(fp);
    log::infof("[station] fine detail: %zu zones, %d colliders; jukebox %s, radio %s (the model is streamed in within %.0f m, the music within %.0f m)",
               D.zones.size(), boxes, D.has_juke ? "placed" : "none", D.has_radio ? "placed" : "none", double(kIn), double(kMusicIn));
}

void VulkanEngine::stdet_poll() {
    if (!stdet_) return;
    StationDetailState& D = *stdet_;
    for (auto it = D.retired.begin(); it != D.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = D.retired.erase(it);
    }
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

    // ------------------------------------------------------------------ the detail's model
    if (sd_off() || D.zones.empty() || !scene_desc_set_) return;
    switch (D.stage) {
    case StationDetailState::Out:
        if (d < kIn) {
            std::vector<std::string> names;
            for (const auto& z : D.zones) names.push_back(z.name);
            D.job = std::async(std::launch::async, [base = D.base, names]() { jobs::Background bg;
                std::vector<StationDetailState::Item> out;
                std::vector<game::MeshGroup> g = game::load_mesh_groups("assets/gasstation/detail.mesh");
                for (auto& m : g) {
                    const size_t dot = m.name.find('.');
                    if (dot == std::string::npos || m.mesh.idx.empty()) continue;
                    const std::string zone = m.name.substr(0, dot);
                    int zi = -1;
                    for (size_t i = 0; i < names.size(); ++i) if (names[i] == zone) zi = int(i);
                    if (zi < 0) continue;
                    dress_group(m.mesh, m.name.substr(dot + 1));
                    for (auto& v : m.mesh.verts) v.p += base;
                    m.mesh.bmin += base; m.mesh.bmax += base;
                    out.push_back({ std::move(m.mesh), zi });
                }
                return out;
            });
            D.stage = StationDetailState::Reading;
            if (sd_log()) log::infof("[station] reading the fine detail (%.0f m from the plot)", double(d));
        }
        break;
    case StationDetailState::Reading:
        if (D.job.valid() && D.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            D.items = D.job.get();
            if (D.items.empty()) {
                if (!D.warned) log::warnf("[station] assets/gasstation/detail.mesh missing or empty - no fine detail (blender -b --python tools/gasstation/make_station_detail.py)");
                D.warned = true;
                D.stage = StationDetailState::In;
                break;
            }
            D.next = 0; D.building.clear();
            D.stage = StationDetailState::Building;
        }
        break;
    case StationDetailState::Building: {
        auto drop = [&]() { std::vector<CastleMeshGpu> g; for (auto& p : D.building) g.push_back(p.g); D.building.clear(); destroy_mesh_parts(g); };
        if (d > kOut) { drop(); D.items.clear(); D.stage = StationDetailState::Out; break; }
        for (int k = 0; k < 4 && D.next < D.items.size(); ++k, ++D.next) {
            const StationDetailState::Item& it = D.items[D.next];
            std::vector<CastleMeshGpu> one;
            one.push_back(make_mesh_part(it.mesh));
            build_mesh_part_blas(one);
            D.building.push_back({ one[0], it.zone });
        }
        if (D.next < D.items.size()) break;
        D.parts = std::move(D.building); D.building.clear(); D.items.clear(); D.items.shrink_to_fit();
        size_t tris = 0;
        for (auto& z : D.zones) { z.tris = 0; z.on = false; }
        for (const auto& p : D.parts) { D.zones[size_t(p.zone)].tris += p.g.mesh.index_count / 3; tris += p.g.mesh.index_count / 3; }
        D.stage = StationDetailState::In;
        log::infof("[station] the fine detail is in: %zu parts, %zu triangles in %zu zones (%.0f m from the plot)", D.parts.size(), tris, D.zones.size(), double(d));
        break; }
    case StationDetailState::In:
        if (d > kOut) {
            if (!D.parts.empty()) {
                std::vector<CastleMeshGpu> g; for (auto& p : D.parts) g.push_back(p.g);
                D.parts.clear(); D.retired.emplace_back(12, std::move(g)); ++hw_gen_;
            }
            for (auto& z : D.zones) z.on = false;
            D.stage = StationDetailState::Out;
            if (sd_log()) log::infof("[station] the fine detail given back (%.0f m from the plot)", double(d));
        }
        break;
    }
    if (D.stage != StationDetailState::In || D.parts.empty()) return;
    // what is shown now: each zone by the distance to its box (in at show, out at show x 1.15)
    bool changed = false;
    for (auto& z : D.zones) {
        const float zd = box_distance(eye, z.lo, z.hi);
        const bool on = sd_all() || zd < (z.on ? z.show * 1.15f : z.show);
        if (on != z.on) { z.on = on; changed = true; }
    }
    if (changed) {
        ++hw_gen_;
        if (sd_log()) {
            std::string s; size_t tris = 0;
            for (const auto& z : D.zones) if (z.on) { s += " " + z.name; tris += z.tris; }
            log::infof("[station] fine detail shown:%s (%zu triangles)", s.empty() ? " none" : s.c_str(), tris);
        }
    }
}

void VulkanEngine::stdet_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!stdet_ || stdet_->stage != StationDetailState::In || !globe::current().home) return;
    for (const auto& p : stdet_->parts) if (stdet_->zones[size_t(p.zone)].on) out.push_back(&p.g);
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
    if (D.job.valid()) D.job.wait();
    if (D.mjob.valid()) D.mjob.wait();
    std::vector<CastleMeshGpu> g;
    for (auto& p : D.parts) g.push_back(p.g);
    for (auto& p : D.building) g.push_back(p.g);
    destroy_mesh_parts(g);
    for (auto& r : D.retired) destroy_mesh_parts(r.second);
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
    const float s = glm::clamp(H / 1080.0f, 0.6f, 2.5f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    const ImU32 kAccent = IM_COL32(255, 150, 40, 255), kPanel = IM_COL32(10, 12, 16, 175), kWhite = IM_COL32(245, 247, 250, 255), kDim = IM_COL32(190, 196, 205, 220);
    auto text = [&](float px, ImVec2 p, ImU32 col, const char* t) {
        dl->AddText(fs, px, ImVec2(p.x + 0.06f * px, p.y + 0.06f * px), IM_COL32(0, 0, 0, 170), t);
        dl->AddText(fs, px, p, col, t);
    };
    float y = H * 0.62f;
    if (reach) {
        const char* t = "NEXT RECORD";
        const float px = 30.0f * s;
        const ImVec2 sz = fs->CalcTextSizeA(px, 1e9f, 0.0f, t);
        const std::string key = bind_label(Action::Use);
        const float kw = std::max(40.0f * s, fs->CalcTextSizeA(px, 1e9f, 0.0f, key.c_str()).x + 18.0f * s);
        const float kh = 40.0f * s, x0 = W * 0.5f - (kw + 14.0f * s + sz.x) * 0.5f;
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + kw, y + kh), kPanel, 6.0f * s);
        dl->AddRect(ImVec2(x0, y), ImVec2(x0 + kw, y + kh), kAccent, 6.0f * s, 0, 2.0f * s);
        const ImVec2 ks = fs->CalcTextSizeA(px, 1e9f, 0.0f, key.c_str());
        text(px, ImVec2(x0 + (kw - ks.x) * 0.5f, y + 4.0f * s), kWhite, key.c_str());
        text(px, ImVec2(x0 + kw + 14.0f * s, y + 4.0f * s), kWhite, t);
        y += kh + 10.0f * s;
    }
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
