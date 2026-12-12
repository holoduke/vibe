#include "engine/log.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>

#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace vibe::log {

namespace {
std::mutex g_mu;
std::ofstream g_file;

const char* level_str(int level) {
    switch (level) {
        case 0: return "INFO ";
        case 1: return "WARN ";
        case 2: return "ERROR";
        default: return "?????";
    }
}

// THE CONSOLE'S COPY OF A LINE IS WRITTEN BY A THREAD OF ITS OWN (2026-12-12, agent "perf4"). A write to a console window
// is a call into another process (conhost.exe) and returns when THAT process has run: on a machine whose cores are busy
// it took 20 - 100 ms a line, on the thread that logged - the frame thread, for the four lines it writes every second and
// for every [hitch] line (which then made the next frame late: a chain). Measured in the owner's own sessions' logs
// (the block "player pos .. gpu-passes": median 21 ms, mean 84 ms, worst 1.2 s on 2026-12-11; test runs, whose output
// goes to a file, never showed it: 0 - 2 ms). The FILE is still written and flushed by the caller, before this returns:
// a crash loses nothing of the log. The console may lag, and loses lines only when more than kMirrorMax wait.
struct Mirror {
    std::mutex mu;
    std::condition_variable cv, idle;
    std::deque<std::pair<int, std::string>> q;
    bool started = false, busy = false;
};
constexpr size_t kMirrorMax = 4096;
Mirror& mirror() { static Mirror* m = new Mirror; return *m; }      // (never destroyed: its thread may run until the process ends)

void mirror_run() {
    Mirror& M = mirror();
    std::unique_lock<std::mutex> lk(M.mu);
    for (;;) {
        M.cv.wait(lk, [&] { return !M.q.empty(); });
        std::deque<std::pair<int, std::string>> take;
        take.swap(M.q);
        M.busy = true;
        lk.unlock();
        bool out_pending = false;
        for (const auto& e : take) {            // (in the order logged: stdout is flushed before a line goes to stderr)
            if (e.first >= 1) { if (out_pending) { std::cout.flush(); out_pending = false; } std::cerr << e.second; std::cerr.flush(); }
            else { std::cout << e.second; out_pending = true; }
        }
        if (out_pending) std::cout.flush();
        lk.lock();
        M.busy = false;
        if (M.q.empty()) M.idle.notify_all();
    }
}

void mirror_push(int level, std::string line) {
    Mirror& M = mirror();
    {
        std::lock_guard<std::mutex> lk(M.mu);
        if (!M.started) { M.started = true; std::thread(mirror_run).detach(); }
        if (M.q.size() >= kMirrorMax) return;
        M.q.emplace_back(level, std::move(line));
    }
    M.cv.notify_one();
}

// What waits for the console is written (at most `ms` milliseconds: the end of a run, a crash's last lines).
void mirror_drain(int ms) {
    Mirror& M = mirror();
    std::unique_lock<std::mutex> lk(M.mu);
    if (!M.started) return;
    M.idle.wait_for(lk, std::chrono::milliseconds(ms), [&] { return M.q.empty() && !M.busy; });
}

void write_line(int level, std::string_view msg) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto now = std::chrono::system_clock::now();
    auto t = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()) % 1000;
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char ts[32];
    std::snprintf(ts, sizeof(ts), "%02d:%02d:%02d.%03lld",
                  tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<long long>(ms.count()));

    std::string line;
    line.reserve(msg.size() + 24);
    line.append(ts).append(" ").append(level_str(level)).append(" ").append(msg).append("\n");
    if (!g_file.is_open()) { std::cerr << line; std::cerr.flush(); return; }      // (no file: the tests, the first lines of a start)
    g_file << line;
    g_file.flush();
    // Mirror to stdout/stderr too so the user sees something live - not on this thread (above).
    mirror_push(level, std::move(line));
}

std::string vformat(const char* fmt, std::va_list ap) {
    std::va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(nullptr, 0, fmt, ap2);
    va_end(ap2);
    if (n < 0) return {};
    std::vector<char> buf(static_cast<size_t>(n) + 1);
    std::vsnprintf(buf.data(), buf.size(), fmt, ap);
    return std::string(buf.data(), static_cast<size_t>(n));
}
} // namespace

void open(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_file.is_open()) g_file.close();
    // Keep the last two runs' logs (<name>.prev, <name>.prev2): the log of a crash must survive
    // the restart that follows it. (2026-11-23: a device-lost report was lost that way.)
    // (a copy the game started itself after a start that failed - crash_handler.cpp start_again - writes on
    //  in the same file: four such starts must not push the crash's own log out of the two that are kept)
    if (std::getenv("VIBE_START_AGAIN")) { g_file.open(path, std::ios::out | std::ios::app); if (g_file.is_open()) return; }
    {
        std::error_code ec;
        std::filesystem::rename(path + ".prev", path + ".prev2", ec);
        ec.clear();
        std::filesystem::rename(path, path + ".prev", ec);
    }
    g_file.open(path, std::ios::out | std::ios::trunc);
}

void close() {
    mirror_drain(500);
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_file.is_open()) g_file.close();
}

void info(std::string_view m)  { write_line(0, m); }
void warn(std::string_view m)  { write_line(1, m); }
void error(std::string_view m) { write_line(2, m); }

void infof(const char* fmt, ...)  { va_list ap; va_start(ap, fmt); info(vformat(fmt, ap));  va_end(ap); }
void warnf(const char* fmt, ...)  { va_list ap; va_start(ap, fmt); warn(vformat(fmt, ap));  va_end(ap); }
void errorf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); error(vformat(fmt, ap)); va_end(ap); }

} // namespace vibe::log
