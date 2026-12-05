// The settings file's version (engine/settings_migrate.h): a default changed on purpose reaches an install that only
// ever saved the old default; a file of the new version keeps what it says.
#include "engine/settings_migrate.h"

#include <catch2/catch_test_macros.hpp>

using namespace vibe;

TEST_CASE("settings: a file of before the version takes a changed default, a newer one keeps its value", "[settings]") {
    // the owner's file of 2026-12-04: aa_enabled = 0 saved by every copy, no version line
    std::unordered_map<std::string, std::string> old_file{ { "aa_enabled", "0" }, { "weapons_enabled", "0" } };
    CHECK(settings_migrate::apply(old_file) == 1);
    CHECK(old_file.count("aa_enabled") == 0);              // dropped: the new default (on) holds
    CHECK(old_file.at("weapons_enabled") == "0");          // an unchanged default's key is kept as it was
    // written by this version: what it says is a choice (the menu) - kept, and the version line is no setting
    std::unordered_map<std::string, std::string> new_file{ { "settings_version", "2" }, { "aa_enabled", "0" } };
    CHECK(settings_migrate::apply(new_file) == 2);
    CHECK(new_file.at("aa_enabled") == "0");
    CHECK(new_file.count("settings_version") == 0);
    // every row's version is one this build writes, or older
    for (const auto& c : settings_migrate::kChanges) CHECK(c.version <= settings_migrate::kVersion);
}
