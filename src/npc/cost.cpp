// WHAT THE NPC WORLD COSTS, PER SYSTEM - see cost.h.
#include "npc/cost.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace vibe::npc::cost {

namespace {
bool   g_on = false;
int    g_cur = -1;                       // the scope that is open now (-1: none)
int64_t* g_cur_child = nullptr;          // ... and where a scope inside it leaves its time
int64_t g_frame[kCount] = {};            // this frame, ns
double g_sum[kCount] = {}, g_worst[kCount] = {};      // the window, us
double g_tot_sum = 0.0, g_tot_worst = 0.0, g_step_sum = 0.0;
int    g_frames = 0, g_step_frames = 0;
bool   g_stepped = false;
int    g_lv[5] = { 0, 0, 0, 0, 0 };
bool   g_lv_set = false;
Window g_last;

int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

const char* name(Sys s) {
    static const char* k[kCount] = { "people", "crowd", "traffic", "commuters", "planner", "space", "hits", "security", "taxi",
                                     "sharks", "works", "doors", "lights", "medic", "quarry", "replication", "brain" };
    return (s >= 0 && s < kCount) ? k[s] : "?";
}

void enable(bool on_) { g_on = on_; }
bool on() { return g_on; }

Scope::Scope(Sys s) : sys_(g_on ? int(s) : -1), parent_(-1), t0_(0), child_(0) {
    if (sys_ < 0) return;
    parent_ = g_cur;
    prev_child_ = g_cur_child;
    g_cur = sys_; g_cur_child = &child_;
    t0_ = now_ns();
}
Scope::~Scope() {
    if (sys_ < 0) return;
    const int64_t all = now_ns() - t0_;
    g_frame[sys_] += all - child_;
    g_cur = parent_; g_cur_child = prev_child_;
    if (g_cur_child) *g_cur_child += all;
}

void note_step() { g_stepped = true; }
void note_levels(int full, int medium, int far_, int asleep, int full_unseen) {
    g_lv[0] = full; g_lv[1] = medium; g_lv[2] = far_; g_lv[3] = asleep; g_lv[4] = full_unseen; g_lv_set = true;
}

bool end_frame(std::string& line, int every) {
    if (!g_on) return false;
    double tot = 0.0;
    for (int i = 0; i < kCount; ++i) {
        const double us = double(g_frame[i]) * 1e-3;
        g_frame[i] = 0;
        g_sum[i] += us; g_worst[i] = std::max(g_worst[i], us);
        tot += us;
    }
    g_tot_sum += tot; g_tot_worst = std::max(g_tot_worst, tot);
    if (g_stepped) { g_step_sum += tot; ++g_step_frames; g_stepped = false; }
    if (++g_frames < std::max(every, 1)) return false;
    Window w;
    w.frames = g_frames; w.step_frames = g_step_frames;
    w.mean_us = g_tot_sum / g_frames; w.worst_us = g_tot_worst;
    w.mean_step_us = g_step_frames ? g_step_sum / g_step_frames : 0.0;
    char b[160];
    line = "[npc-cost] us/frame mean (worst):";
    for (int i = 0; i < kCount; ++i) {
        w.sys_mean_us[i] = g_sum[i] / g_frames; w.sys_worst_us[i] = g_worst[i];
        if (g_worst[i] < 0.5) continue;                       // (a system that did nothing is left out)
        std::snprintf(b, sizeof(b), " %s %.0f (%.0f)", name(Sys(i)), w.sys_mean_us[i], w.sys_worst_us[i]);
        line += b;
    }
    std::snprintf(b, sizeof(b), " | total %.0f, a frame with a step %.0f (%d of %d frames), worst %.0f", w.mean_us, w.mean_step_us, w.step_frames, w.frames, w.worst_us);
    line += b;
    if (g_lv_set) {
        std::snprintf(b, sizeof(b), " | levels: full %d, medium %d, far %d, asleep %d; full where nobody sees it %d", g_lv[0], g_lv[1], g_lv[2], g_lv[3], g_lv[4]);
        line += b;
    }
    g_last = w;
    for (int i = 0; i < kCount; ++i) { g_sum[i] = 0.0; g_worst[i] = 0.0; }
    g_tot_sum = g_tot_worst = g_step_sum = 0.0; g_frames = g_step_frames = 0;
    return true;
}

const Window& last() { return g_last; }

}  // namespace vibe::npc::cost
