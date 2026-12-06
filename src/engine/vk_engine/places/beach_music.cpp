// THE BEACH BAR'S MUSIC (2026-12-06, second pass; the service station's is the pattern: station_detail.cpp,
// engine/station_music.h). One tune - assets/music/low_tide_bossa.wav, every note made by
// tools/music/make_music.py (`-- beach`), nothing recorded or copied; its line in assets/music/playlist.txt is
// `beachbar` - loops from the stage's speakers (assets/beach/beach.col `sound`) while the bar is open
// (npc/beach_day.h: kBarOpens .. kBarCloses, the bartender's hours). It is ONE stream of the spatialiser:
// loudness by the distance down to nothing, the air's low-pass, what stands in the way. The samples (4 MB)
// are read on a worker within kIn of the speakers and let go beyond kOut; it fades in 2 s when the bar opens
// or closes. Each player's game plays it from its own beginning (not sent over the network).
// Hooks: VIBE_NO_BEACH_MUSIC=1; VIBE_LOG_BEACH=1 says when it is read, begins and ends.
#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/station_music.h"
#include "engine/world_sound.h"
#include "npc/beach_day.h"

#include <glm/glm.hpp>

#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <vector>

namespace vibe {
namespace {
namespace sm = station_music;
// heard: full within 4 m of the speakers (the bar's stools are 6 m off: -2 dB), bright, gone by 110 m - on the sand
// it is the bar's music, at the water's edge a little of it over the surf, on the bluff's top barely there
constexpr float kRef = 4.0f, kTop = 7500.0f, kHear = 110.0f, kLevel = 0.8f;
constexpr float kIn = 150.0f, kOut = 190.0f, kFade = 2.0f;
struct BeachMusic {
    enum { Out, Reading, In } stage = Out;
    std::future<std::shared_ptr<std::vector<sm::Record>>> job;
    std::shared_ptr<std::vector<sm::Record>> recs;
    sm::RecordPlayer player;
    uint32_t snd = 0;
    float level = 0.0f;
    bool warned = false;
};
BeachMusic& bm() { static BeachMusic m; return m; }
size_t bm_read(void* u, float* out, size_t n) { return static_cast<sm::RecordPlayer*>(u)->read(out, n); }
}  // namespace

// Every frame (npc_world.cpp, beside the beach people's hours). `place`: the speakers; `there`: the beach is in
// this world (home, placed); `hours`: the clock the beach's people keep.
void beach_music_tick(WorldSound* ws, bool there, glm::vec3 place, glm::vec3 eye, float hours, float dt) {
    static const bool off = std::getenv("VIBE_NO_BEACH_MUSIC") != nullptr, lg = std::getenv("VIBE_LOG_BEACH") != nullptr;
    BeachMusic& M = bm();
    if (!ws || off) return;
    const float d = there ? glm::distance(eye, place) : 1e9f;
    const bool open = hours >= npc::beachday::kBarOpens && hours < npc::beachday::kBarCloses;
    switch (M.stage) {
    case BeachMusic::Out:
        if (d < kIn && open) {
            M.job = std::async(std::launch::async, []() { jobs::Background bg;
                auto R = std::make_shared<std::vector<sm::Record>>();
                for (sm::Record& r : sm::read_playlist("assets/music/playlist.txt", "beachbar"))
                    if (sm::read_wav(("assets/music/" + r.file).c_str(), r)) R->push_back(std::move(r));
                return R;
            });
            M.stage = BeachMusic::Reading;
        }
        break;
    case BeachMusic::Reading:
        if (M.job.valid() && M.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            M.recs = M.job.get();
            if (M.recs->empty()) {
                if (!M.warned) log::warnf("[beach] no `beachbar` record in assets/music/playlist.txt - the bar has no music (blender -b --python tools/music/make_music.py -- beach)");
                M.warned = true; M.recs.reset(); M.stage = BeachMusic::Out;
                if (M.warned) return;
            } else {
                M.player.set(M.recs.get(), 0, size_t(sm::kFadeS * float((*M.recs)[0].rate)));
                if (lg) log::infof("[beach] the bar's music in: %s, %.0f s", (*M.recs)[0].title.c_str(), double((*M.recs)[0].pcm.size()) / double((*M.recs)[0].rate));
                M.stage = BeachMusic::In;
            }
        }
        break;
    case BeachMusic::In:
        if (d > kOut || (!open && M.level <= 0.0f && !M.snd)) {
            if (M.snd) { ws->stream_stop(M.snd); M.snd = 0; }
            M.recs.reset(); M.level = 0.0f;              // (the stream is stopped: nobody reads the samples any more)
            M.stage = BeachMusic::Out;
            if (lg) log::infof("[beach] the bar's music given back (%.0f m off, the bar %s)", double(d), open ? "open" : "closed");
        }
        break;
    }
    if (M.stage != BeachMusic::In || !M.recs) return;
    M.level = glm::clamp(M.level + (open ? dt : -dt) / kFade, 0.0f, 1.0f);
    if (!M.snd && open && d < kHear + 10.0f) {
        M.snd = ws->stream_start("beach bar", bm_read, &M.player, (*M.recs)[0].rate, sound_space::Shape{ kRef, kTop, kHear });
        if (lg) log::infof("[beach] the bar's music plays (%.0f m off)", double(d));
    }
    if (M.snd) {
        ws->stream_update(M.snd, place, glm::vec3(0.0f), kLevel * M.level);
        if (d > kHear + 30.0f || (!open && M.level <= 0.0f)) { ws->stream_stop(M.snd); M.snd = 0; }
    }
}
// (shutdown: the stream must not outlive the samples)
void beach_music_stop(WorldSound* ws) {
    BeachMusic& M = bm();
    if (M.snd && ws) ws->stream_stop(M.snd);
    M.snd = 0;
}
}  // namespace vibe
