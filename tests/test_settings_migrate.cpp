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

// Which upscaler runs and at what size the world is drawn for it (engine/upscale_plan.h). The AMD machine got an exe
// built without the upscaler SDK on 2026-12-06: 77 % of the window, enlarged by filtering - "very blocky".
#include "engine/upscale_plan.h"

TEST_CASE("upscale: what is asked for against what the exe can run", "[upscale][settings]") {
    using namespace upscale_plan;
    CHECK(resolve(1, true, true, false) == 1);             // FSR 3 asked and there
    CHECK(resolve(1, false, true, false) == 0);            // not there: FSR 2
    CHECK(resolve(1, false, false, false) == kNone);       // the exe of 2026-12-06: nothing
    CHECK(resolve(0, true, false, false) == 1);            // FSR 2 asked, only FSR 3 built in
    CHECK(resolve(2, true, true, true) == 2);
    CHECK(resolve(2, true, true, false) == 0);             // DLSS that cannot run lands on FSR 2 (frame.cpp)
    CHECK(resolve(2, false, false, false) == kNone);
}

TEST_CASE("upscale: the render size", "[upscale][settings]") {
    using namespace upscale_plan;
    CHECK(render_scale(0.5f, true, 1, 0.77f) == 0.77f);    // FSR 3: its floor wins over a smaller wish
    CHECK(render_scale(0.9f, true, 1, 0.77f) == 0.9f);
    CHECK(render_scale(0.5f, true, 2, 0.77f) == 0.5f);     // the floor is FSR 3's only
    CHECK(render_scale(0.5f, true, 0, 0.77f) == 0.5f);
    CHECK(render_scale(0.5f, true, kNone, 0.77f) == 1.0f); // no upscaler: never a small picture enlarged by filtering
    CHECK(render_scale(0.5f, false, 1, 0.77f) == 0.5f);    // the upscaler switched off by the user: the slider is theirs
    CHECK(render_scale(0.0f, false, 1, 0.77f) == 0.1f);
}
