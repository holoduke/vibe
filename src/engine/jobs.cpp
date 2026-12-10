#include "engine/jobs.h"
#include "engine/log.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <immintrin.h>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace jobs {

namespace {

struct Job {
    std::function<void()> fn;
    Group*                group = nullptr;
};

// One queue per kind of work: a frame worker never takes a long job, a long worker never a frame job.
struct Lane {
    std::mutex               mutex;
    std::condition_variable  cv;
    std::deque<Job>          queue;
    std::vector<std::thread> workers;
};

Lane       g_frame, g_long;
std::mutex g_state;                 // init / shutdown
bool       g_stop = false;
bool       g_started = false;

// The streaming slots (jobs::Background).
std::mutex              g_bg_mutex;
std::condition_variable g_bg_cv;
int                     g_bg_slots = 4;
int                     g_bg_running = 0;
int                     g_bg_peak = 0;

// A job that throws is logged and counted as done: on a worker the exception used to end the
// process (std::terminate, nothing in the log); on the main thread (helping in wait) `pending`
// was never counted down and the next wait on that group spun for ever.
void execute(Job& j) {
    try {
        j.fn();
    } catch (const std::exception& e) {
        vibe::log::errorf("[jobs] a job threw: %s", e.what());
    } catch (...) {
        vibe::log::errorf("[jobs] a job threw (not a std::exception)");
    }
    j.group->pending.fetch_sub(1, std::memory_order_acq_rel);
}

// A queued frame job of THIS group (the helping thread takes no other).
bool try_pop_own(Group& g, Job& out) {
    std::lock_guard<std::mutex> lk(g_frame.mutex);
    for (auto it = g_frame.queue.begin(); it != g_frame.queue.end(); ++it)
        if (it->group == &g) {
            out = std::move(*it);
            g_frame.queue.erase(it);
            return true;
        }
    return false;
}

void worker_loop(Lane* lane, bool low) {
    std::optional<LowPriority> lp;
    if (low) lp.emplace();
    // A FRAME WORKER RUNS ABOVE NORMAL PRIORITY (2026-12-10): the frame thread waits for its jobs, so a worker that
    // another program's threads keep off its core (a compiler on every core) holds the whole frame up for as long as
    // Windows leaves it waiting - the people's animation, 8 jobs a batch, took 12 - 90 ms a frame in a crowd while
    // builds ran. A frame worker only ever runs short jobs and sleeps between them, so it takes nothing from anybody.
    // VIBE_JOBS_NORMAL_PRIORITY=1: at normal priority, as before (to compare).
#ifdef _WIN32
    static const bool normal = std::getenv("VIBE_JOBS_NORMAL_PRIORITY") != nullptr;      // VIBE_JOBS_NORMAL_PRIORITY=1: the frame's job workers at normal priority, as before 2026-12-10 (to compare)
    if (!low && !normal) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(lane->mutex);
            lane->cv.wait(lk, [lane] { return g_stop || !lane->queue.empty(); });
            if (lane->queue.empty()) break;   // stop requested and drained
            j = std::move(lane->queue.front());
            lane->queue.pop_front();
        }
        execute(j);
    }
}

void push(Lane& lane, Group& g, std::function<void()>&& fn) {
    g.pending.fetch_add(1, std::memory_order_acq_rel);
    if (lane.workers.empty()) {             // pool not running: do it now
        Job j{ std::move(fn), &g };
        execute(j);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(lane.mutex);
        lane.queue.push_back(Job{ std::move(fn), &g });
    }
    lane.cv.notify_one();
}

}  // namespace

void init() {
    std::lock_guard<std::mutex> lk(g_state);
    if (g_started) return;
    g_started = true;
    g_stop = false;
    // Leave the main thread and one core for the driver / audio / OS; more
    // than 6 workers does not pay for jobs this small.
    const int hc = static_cast<int>(std::thread::hardware_concurrency());
    const int n = std::clamp(hc - 2, 1, 6);
    g_frame.workers.reserve(n);
    for (int i = 0; i < n; ++i) g_frame.workers.emplace_back(worker_loop, &g_frame, false);
    // Long jobs are rare and do not wait for each other's result: two threads.
    const int nl = hc >= 8 ? 2 : 1;
    g_long.workers.reserve(nl);
    for (int i = 0; i < nl; ++i) g_long.workers.emplace_back(worker_loop, &g_long, true);
    // Streaming bodies at once: a quarter of the machine, 2 .. 4 (each may use several threads of its own).
    {
        std::lock_guard<std::mutex> bl(g_bg_mutex);
        g_bg_slots = std::clamp(hc / 4, 2, 4);
    }
}

void shutdown() {
    {
        std::lock_guard<std::mutex> lk(g_state);
        if (!g_started) return;
    }
    {   // (the flag is read under each lane's mutex)
        std::scoped_lock lk(g_frame.mutex, g_long.mutex);
        g_stop = true;
    }
    g_frame.cv.notify_all();
    g_long.cv.notify_all();
    for (auto& t : g_frame.workers) t.join();
    for (auto& t : g_long.workers) t.join();
    g_frame.workers.clear();
    g_long.workers.clear();
    std::lock_guard<std::mutex> lk(g_state);
    g_started = false;
}

int worker_count() { return static_cast<int>(g_frame.workers.size()); }
int long_worker_count() { return static_cast<int>(g_long.workers.size()); }
int background_slots() { std::lock_guard<std::mutex> lk(g_bg_mutex); return g_bg_slots; }
int background_running() { std::lock_guard<std::mutex> lk(g_bg_mutex); return g_bg_running; }
int background_peak() { std::lock_guard<std::mutex> lk(g_bg_mutex); return g_bg_peak; }

void run(Group& g, std::function<void()> fn) { push(g_frame, g, std::move(fn)); }
void run_long(Group& g, std::function<void()> fn) { push(g_long, g, std::move(fn)); }

void wait(Group& g) {
    // Help with the group's own queued jobs instead of sleeping; once none is queued the rest are already on
    // workers, and frame jobs finish within microseconds - so the waiting thread KEEPS ITS CORE (2026-12-10): it
    // spins (pause) for up to 2 ms since it last had something to do before it gives the core away. It used to
    // yield after 64 empty turns, a few hundred nanoseconds: on a machine whose cores are all taken (a build
    // beside the game) the yield hands the frame thread's core to another program for a whole time slice, and the
    // sleep after it lasts to the next timer tick - the people's animation (a batch of 8 on the workers, 1 ms of
    // work a frame in all) took 10 - 50 ms a frame in a crowd, every recording section the same way.
    // A long job (shutdown waits for one) is slept on, as before. VIBE_JOBS_OLD_WAIT=1: the old wait (to compare).
    static const bool old_wait = std::getenv("VIBE_JOBS_OLD_WAIT") != nullptr;      // VIBE_JOBS_OLD_WAIT=1: a thread that waits for its frame jobs yields after 64 turns, as before 2026-12-10 (to compare)
    int spins = 0;
    auto idle_since = std::chrono::steady_clock::now();
    while (g.busy()) {
        Job j;
        if (try_pop_own(g, j)) { execute(j); spins = 0; idle_since = std::chrono::steady_clock::now(); continue; }
        if (old_wait) {
            if (++spins < 64) { /* spin */ }
            else if (spins < 4096) std::this_thread::yield();
            else std::this_thread::sleep_for(std::chrono::microseconds(200));
            continue;
        }
        const auto idle = std::chrono::steady_clock::now() - idle_since;
        if (idle < std::chrono::milliseconds(2)) { for (int k = 0; k < 16 && g.busy(); ++k) _mm_pause(); }
        else if (idle < std::chrono::milliseconds(20)) std::this_thread::yield();
        else std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

void parallel_for(int count, int grain, const std::function<void(int, int)>& fn) {
    if (count <= 0) return;
    grain = std::max(grain, 1);
    const int max_chunks = static_cast<int>(g_frame.workers.size()) + 1;
    const int chunks = std::clamp(count / grain, 1, max_chunks);
    if (chunks == 1) { fn(0, count); return; }
    Group g;
    const int per = (count + chunks - 1) / chunks;
    for (int c = 1; c < chunks; ++c) {
        const int b = c * per, e = std::min(count, b + per);
        if (b >= e) break;
        run(g, [&fn, b, e] { fn(b, e); });
    }
    fn(0, std::min(count, per));         // the caller takes the first chunk
    wait(g);
}

LowPriority::LowPriority() {
#ifdef _WIN32
    // (VIBE_NO_LOW_PRIORITY=1: the loaders at normal priority, as before 2026-12-01 - to compare)
    static const bool off = std::getenv("VIBE_NO_LOW_PRIORITY") != nullptr;
    if (off) return;
    const HANDLE t = GetCurrentThread();
    old_ = GetThreadPriority(t);
    if (old_ != THREAD_PRIORITY_ERROR_RETURN && old_ > THREAD_PRIORITY_BELOW_NORMAL)
        set_ = SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL) != 0;
#endif
}

LowPriority::~LowPriority() {
#ifdef _WIN32
    if (set_) SetThreadPriority(GetCurrentThread(), old_);
#endif
}

bool thread_is_low() {
#ifdef _WIN32
    const int p = GetThreadPriority(GetCurrentThread());
    return p != THREAD_PRIORITY_ERROR_RETURN && p < THREAD_PRIORITY_NORMAL;
#else
    return false;
#endif
}

Background::Background() {
    std::unique_lock<std::mutex> lk(g_bg_mutex);
    g_bg_cv.wait(lk, [] { return g_bg_running < g_bg_slots; });
    ++g_bg_running;
    g_bg_peak = std::max(g_bg_peak, g_bg_running);
}

Background::~Background() {
    {
        std::lock_guard<std::mutex> lk(g_bg_mutex);
        --g_bg_running;
    }
    g_bg_cv.notify_one();
}

}  // namespace jobs
