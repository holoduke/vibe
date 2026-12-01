#include "engine/jobs.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

// The rules of engine/jobs.h, each one a hitch or a stall when it is broken.

namespace {
// (the workers are joined before the test ends: a thread still running at exit ends the process)
struct Pool { Pool() { jobs::init(); } ~Pool() { jobs::shutdown(); } };
}  // namespace

TEST_CASE("jobs: a waiting thread helps with its own group only", "[jobs]") {
    Pool pool;
    REQUIRE(jobs::worker_count() >= 1);
    // every frame worker is held up, so whatever is queued now stays queued
    std::atomic<bool> release{false};
    std::atomic<int> held{0};
    jobs::Group hold;
    for (int i = 0; i < jobs::worker_count(); ++i)
        jobs::run(hold, [&] { ++held; while (!release.load()) std::this_thread::yield(); });
    while (held.load() < jobs::worker_count()) std::this_thread::yield();

    const std::thread::id me = std::this_thread::get_id();
    std::atomic<bool> foreign_ran{false}, foreign_on_me{false};
    jobs::Group foreign, own;
    jobs::run(foreign, [&] { foreign_on_me = std::this_thread::get_id() == me; foreign_ran = true; });   // queued FIRST
    int own_done = 0;
    for (int i = 0; i < 3; ++i) jobs::run(own, [&] { ++own_done; });

    jobs::wait(own);                       // the workers are held: this thread ran all three itself ...
    REQUIRE(own_done == 3);
    REQUIRE(!foreign_ran.load());          // ... and did not touch the other group's job in front of them

    release = true;
    jobs::wait(hold);
    jobs::wait(foreign);
    REQUIRE(foreign_ran.load());
    REQUIRE(!foreign_on_me.load());
}

TEST_CASE("jobs: a long job runs on its own threads, whatever the frame workers do", "[jobs]") {
    Pool pool;
    REQUIRE(jobs::long_worker_count() >= 1);
    // the frame workers are all busy: a long job still starts
    std::atomic<bool> release{false};
    std::atomic<int> held{0};
    jobs::Group hold;
    for (int i = 0; i < jobs::worker_count(); ++i)
        jobs::run(hold, [&] { ++held; while (!release.load()) std::this_thread::yield(); });
    while (held.load() < jobs::worker_count()) std::this_thread::yield();

    const std::thread::id me = std::this_thread::get_id();
    std::atomic<bool> on_me{true};
    jobs::Group lg;
    jobs::run_long(lg, [&] { on_me = std::this_thread::get_id() == me; });
    jobs::wait(lg);                        // (blocks; never runs it here)
    REQUIRE(!lg.busy());
    REQUIRE(!on_me.load());

    // and a parallel_for on this thread finishes with every worker held: the caller does the work
    std::atomic<int> sum{0};
    jobs::parallel_for(1000, 10, [&](int b, int e) { for (int i = b; i < e; ++i) sum += i; });
    REQUIRE(sum.load() == 999 * 1000 / 2);

    release = true;
    jobs::wait(hold);
}

TEST_CASE("jobs: streaming bodies run a few at a time", "[jobs]") {
    Pool pool;
    const int slots = jobs::background_slots();
    REQUIRE(slots >= 2);
    REQUIRE(slots <= 4);
    std::atomic<int> now{0}, peak{0}, done{0};
    std::vector<std::thread> th;
    for (int i = 0; i < 16; ++i)
        th.emplace_back([&] {
            jobs::Background bg;
            const int n = ++now;
            int p = peak.load();
            while (n > p && !peak.compare_exchange_weak(p, n)) {}
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            --now;
            ++done;
        });
    for (std::thread& t : th) t.join();
    REQUIRE(done.load() == 16);
    REQUIRE(peak.load() <= slots);
    REQUIRE(peak.load() >= 2);             // (and they do overlap: it is a limit, not a lock)
    REQUIRE(jobs::background_running() == 0);
    REQUIRE(jobs::background_peak() <= slots);
}
