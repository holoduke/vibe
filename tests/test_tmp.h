#pragma once
// A TEST'S OWN TEMPORARY FILES (2026-12-10). The quick run failed now and then and passed on a rerun: several agents
// build and test side by side, and two runs of vibe_tests at once wrote, read and deleted the SAME files - fixed names
// in %TEMP% (vibe_region_test_*, vibe_pkg_test_*, vibe_test_*_index, ...) and in the working folder (*.tmp, *.wav).
// Run six copies of the file tests at once and a third of them failed (the height tiles' store most often). Every
// path a test writes is made here: the temporary folder, this process's number, the name - so runs never share one.
#include <chrono>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace vibe::test {

inline int pid() {
#ifdef _WIN32
    return _getpid();
#else
    return int(getpid());
#endif
}
// (a name per run would pile up in the temporary folder: what this process made goes when the run ends, and what an
//  earlier run could not delete - a file still open then - goes at the next run's start, two hours on. Names are
//  compared as the system's own (native) strings: %TEMP% holds names that do not convert to the code page.)
struct TmpSweep {
    using Str = std::filesystem::path::string_type;
    static bool starts(const Str& s, const Str& pre) { return s.size() >= pre.size() && s.compare(0, pre.size(), pre) == 0; }
    template <class F> static void each(F&& f) {
        std::error_code ec;
        std::filesystem::directory_iterator it(std::filesystem::temp_directory_path(ec), ec), end;
        for (; !ec && it != end; it.increment(ec)) f(it->path());
    }
    TmpSweep() {
        const Str pre = std::filesystem::path("vibe_t").native();
        const auto now = std::filesystem::file_time_type::clock::now();
        each([&](const std::filesystem::path& p) {
            const Str n = p.filename().native();
            if (!starts(n, pre) || n.size() < 8 || n[6] < '0' || n[6] > '9') return;
            std::error_code ec;
            const auto t = std::filesystem::last_write_time(p, ec);
            if (!ec && now - t > std::chrono::hours(2)) std::filesystem::remove_all(p, ec);
        });
    }
    ~TmpSweep() {
        const Str pre = std::filesystem::path("vibe_t" + std::to_string(pid()) + "_").native();
        each([&](const std::filesystem::path& p) {
            std::error_code ec;
            if (starts(p.filename().native(), pre)) std::filesystem::remove_all(p, ec);
        });
    }
};
// <temp>/vibe_t<pid>_<name>
inline std::filesystem::path tmp_path(const std::string& name) {
    static TmpSweep sweep;      // (made at the first path; its sweep runs at exit)
    return std::filesystem::temp_directory_path() / ("vibe_t" + std::to_string(pid()) + "_" + name);
}
// The same name with this process's number in it, for a folder that is not the temporary one (a cache).
inline std::string own_name(const std::string& name) { return name + "_" + std::to_string(pid()); }

}  // namespace vibe::test
