#pragma once
// THE SETTINGS FILE'S VERSION (2026-12-05). Every copy of the game saves EVERY setting, so a value in an older file is
// most often the default of its day saved again, not a choice: when a default changes, an install that never touched
// the option kept the old one for good (the anti-aircraft fire, on since 2026-12-04, stayed off everywhere). The file
// carries `settings_version`; a key whose default changed in a later version than the file's is dropped on loading, so
// the new default holds. From the version on, a value in the file is kept (it was saved by this rule: a change in the
// menu, or the default of the same version). A file of before 2026-12-05 cannot tell a choice from a default: such a
// file takes the new default. ADD A ROW HERE when a default is changed on purpose.
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace vibe::settings_migrate {

constexpr int kVersion = 4;                       // (1: every file before this rule - no settings_version line)
struct Change { int version; const char* key; };
inline constexpr Change kChanges[] = {
    { 2, "aa_enabled" },                          // off -> on (81b34e60, 2026-12-04)
    { 3, "bind_pad_flashlight" },                 // the controller's layout on foot (game/pad_map.h kFootPad, 2026-12-05): R3 -> D-pad up
    { 3, "bind_pad_fly" },                        //   D-pad up -> D-pad left
    { 3, "bind_pad_brush_prev" },                 //   D-pad left -> none
    { 3, "bind_pad_third_person" },               //   none -> R3
    { 4, "third_person_strafe" },                 // on -> off (2026-12-12, "gait2"): the body turns to its travel unless aiming
};

// The file's version (taken out of `kv`, it is no setting), then every changed key of a later version dropped.
// Returns the file's version.
inline int apply(std::unordered_map<std::string, std::string>& kv) {
    int have = 1;
    if (auto it = kv.find("settings_version"); it != kv.end()) { have = std::atoi(it->second.c_str()); kv.erase(it); }
    for (const Change& c : kChanges) if (c.version > have) kv.erase(c.key);
    return have;
}

}  // namespace vibe::settings_migrate
