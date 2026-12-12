// The log's contract (engine/log.cpp, 2026-12-12): a line is in the FILE when the call returns (a crash loses
// nothing); only the console's copy is written later, by a thread of its own.
#include "engine/log.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

TEST_CASE("a log line is in the file when the call returns", "[log]") {
    namespace fs = std::filesystem;
    const fs::path p = fs::temp_directory_path() / "vibe_test_log_contract.txt";
    std::error_code ec;
    fs::remove(p, ec);
    vibe::log::open(p.string());
    for (int i = 0; i < 30; ++i) {
        if (i % 3 == 0) vibe::log::warnf("contract line %d", i);
        else vibe::log::infof("contract line %d", i);
    }
    // NOT closed yet: what the caller wrote must be readable now
    int lines = 0;
    std::string last, s;
    {
        std::ifstream f(p);
        while (std::getline(f, s)) { ++lines; last = s; }
    }
    vibe::log::close();
    CHECK(lines == 30);
    CHECK(last.find("contract line 29") != std::string::npos);
    CHECK(last.find(" INFO ") != std::string::npos);
    fs::remove(p, ec);
    fs::remove(fs::path(p.string() + ".prev"), ec);
    fs::remove(fs::path(p.string() + ".prev2"), ec);
}
