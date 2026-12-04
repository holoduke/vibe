#pragma once
// The engine's worker threads. Three kinds of work, three rules (docs/ARCHITECTURE.md "Threads"):
//
//   FRAME JOBS   short work (well under a millisecond each) that belongs to this frame.
//                  jobs::Group g;
//                  jobs::run(g, [&] { ... });        // queued, runs on a frame worker
//                  ... the main thread does other work ...
//                  jobs::wait(g);                    // helps with g's OWN jobs until g is done
//                  jobs::parallel_for(n, grain, [&](int begin, int end) { ... });
//                The calling thread always takes part (in wait and in parallel_for), so a job is
//                never slower than inline execution by more than the queueing overhead. It only
//                ever runs jobs of the group it waits for: a thread that waits for its own 50 us
//                job must not pick up somebody else's 20 ms one (that was a 25 ms hitch every few
//                seconds: the main thread "helping" with the far-shadow bake).
//
//   LONG JOBS    anything longer (a bake, a rebuild) that the frame does not wait for.
//                  jobs::run_long(g, [&] { ... });   // its own low-priority threads
//                  if (!g.busy()) ...                // poll; jobs::wait(g) blocks (shutdown only)
//                Never run by a helping thread, never on a frame worker.
//
//   STREAMING    work started with std::async or on a thread of its own (cells, tiles, models
//                made in the background). Put a jobs::Background at the top of its body:
//                  job = std::async(std::launch::async, [..] { jobs::Background bg; ... });
//                It lowers the thread's priority for as long as it lives and takes one of a few
//                slots, so however many loaders start at once, the frame's threads keep their
//                cores. A thread such a job starts itself uses jobs::LowPriority (no slot).
#include <atomic>
#include <functional>

namespace jobs {

struct Group {
    std::atomic<int> pending{0};
    bool busy() const { return pending.load(std::memory_order_acquire) > 0; }
};

void init();                 // starts the workers (idempotent)
void shutdown();             // joins them; queued jobs are finished first
int  worker_count();         // frame workers
int  long_worker_count();
int  background_slots();     // how many jobs::Background bodies run at once

void run(Group& g, std::function<void()> fn);
void run_long(Group& g, std::function<void()> fn);
void wait(Group& g);

// Splits [0, count) into chunks of at least `grain` items and runs
// fn(begin, end) on the workers plus the calling thread. Returns when done.
void parallel_for(int count, int grain, const std::function<void(int, int)>& fn);

// The calling thread runs below normal priority while this lives (and gets its old priority back).
struct LowPriority {
    LowPriority();
    ~LowPriority();
    LowPriority(const LowPriority&) = delete;
    LowPriority& operator=(const LowPriority&) = delete;
private:
    int  old_ = 0;
    bool set_ = false;
};

// True when the calling thread runs below normal priority (inside a LowPriority / Background): a job that
// starts helper threads asks, and gives them the same.
bool thread_is_low();

// A streaming job's body: low priority, and one of background_slots() running at a time
// (the others wait their turn). Not to be nested: a body that waits for another body's
// result could wait for ever.
struct Background {
    Background();
    ~Background();
    Background(const Background&) = delete;
    Background& operator=(const Background&) = delete;
private:
    LowPriority low_;
};

// Counters for the tests and the log: bodies running now, the most at once so far.
int background_running();
int background_peak();

}  // namespace jobs
