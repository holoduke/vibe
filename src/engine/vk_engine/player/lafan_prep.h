#pragma once
// LaFAN1 AT THE FIRST START (2026-12-11, agent "lafan"; docs/animation/lafan.md). The motion-matching base of everybody's
// walking, running, turning and jumping is the LaFAN1 dataset (Ubisoft La Forge, CC BY-NC-ND 4.0). Its licence lets the
// game adapt it for non-commercial use but not SHARE what it made, so nothing cooked from it is in the repository or a
// release: the game itself, on the player's machine,
//   1. finds assets/lafan/lafan1.zip (a release ships it unmodified; tools/anim/lafan_fetch.sh puts it there) - or, when it
//      is missing, downloads the unmodified zip from the dataset's own GitHub repository at a pinned commit and checks its
//      SHA-256 (its licence text and the notice line beside it);
//   2. cooks it onto our skeleton on top of the shipped soldier.qanim (anim/offline/lafan.h build_lafan_asset), on a thread
//      of its own, into cache/anim/soldier_lafan_v<version>_<key>.qanim - the key is a fingerprint of the zip and of the
//      shipped asset, so a new game version or another zip cooks again, and only once;
//   3. init_player_body loads that file instead of soldier.qanim.
// Start-up waits for it with "Preparing animations" and its progress on the loading screen: a cook (seconds) always;
// a download for at most a minute - longer, the game starts on the shipped database and the download and cook finish
// behind the game for the next start. No network / a bad download: one log line, the shipped database, a retry at the
// next start. VIBE_NO_LAFAN=1: none of it (the shipped database, as before 2026-12-11). VIBE_NO_LAFAN_FETCH=1: no download.
#include <string>

namespace vibe::lafan_prep {

// Early in start-up: starts the thread that fetches / cooks whatever is missing (does nothing when the cooked file is there).
void begin(const std::string& base_asset);
// From init_player_body: the cooked asset's path, or "" for the shipped one. Waits as described above, keeping the loading
// screen alive with progress words.
std::string asset_for_start();
// At exit: a download or cook still running is told to stop and is waited for.
void shutdown();

}  // namespace vibe::lafan_prep
