#pragma once
// PLACE PACKAGES FETCHED ON DEMAND (2026-12-10; docs/ARCHITECTURE.md "On-demand download of place packages").
//
// VIBE_PLACE_REMOTE=<base URL>: a folder of place packages that is not on this machine - `file:///C:/some/folder`
// (a local folder standing in for a server), `http://host:port/path` (the port is REQUIRED: port 80 is never assumed) or `https://host[:port]/path` (WinHTTP; https
// is the same request with the secure flag - written, never run against a real server). It holds what a shipped
// places folder holds: `places.index` (vibe_placepack --index) and a folder a package.
//   * At start-up the remote's index is fetched into cache:places/places.index (a few hundred bytes a package) and its
//     records are the run's (place_package.cpp make_records: a remote's index is not held to the cache's folders -
//     they fill in as the player comes near; a sealed package is checked file by file instead).
//   * A package comes IN TWO STEPS, each a job on a worker started by the loader (package_stream.cpp), the nearest
//     first, two at a time:
//       1. ITS STAND-IN, when the eye first comes within its reach: the manifest, its small files (places, sidecars,
//          roads, nav) and the model files of its LAST level - the far stand-in, which the index line names (`far
//          <file>,..`: place_package.h Record::far_files) so that the whole step is one job of a few small files and
//          the place is seen from kilometres away before its megabytes are here. The folder is then marked `.standin`.
//       2. THE REST, when the eye comes within the `read` distance of a file that is not here: every other file the
//          manifest names. The folder is then marked `.complete`.
//     Each file is written whole or not at all (a temporary file renamed into place) and, in a sealed package, checked
//     against its size and fnv1a64. A folder is built beside the cache's (`<name>.new`) and put in place whole.
//   * A NEWER VERSION in the index replaces a cached folder: the markers say which version they hold; another one in
//     the record and the folder is fetched again (built beside, then swapped - the old one stands until then).
//   * A FETCH THAT FAILS IS TRIED AGAIN with a back-off (Retry: 2 s, 4, 8 .. 60 s while the place is within reach; a
//     failure that will not mend by itself - not on the server, a checksum that does not match - every 5 minutes).
//   * THE CACHE IS BOUNDED (VIBE_PLACE_CACHE_MB, default 4096): after a fetch the folders used longest ago are deleted
//     until it fits (pick_evictions; `.used` is touched when a package is wanted; what this run has used is kept).
//   * NOTHING HERE RUNS ON THE FRAME THREAD except the cheap questions (on, Retry): every request has timeouts
//     (kTimeoutMs), a job checks cancel() between files, and the loader never waits for one.
// Nothing is uploaded; nothing is fetched without VIBE_PLACE_REMOTE.
// No engine types: tests/test_place_fetch.cpp (the cache, the retry rule, http against a server on 127.0.0.1).

#include <cstdint>
#include <string>
#include <vector>

namespace vibe::place_fetch {

bool on();                                  // VIBE_PLACE_REMOTE is set
const std::string& base();                  // its value, without a trailing '/'
void set_base(const std::string& url);         // (tests: another remote than the environment's; "" none)

// Why a fetch failed. kNotThere, kMismatch and kManifest do not mend by waiting (Retry: tried again rarely).
enum Fail : int { kOk = 0, kNoAnswer = 1, kHttp = 2, kNotThere = 3, kWrite = 4, kMismatch = 5, kManifest = 6, kCancelled = 7, kBadUrl = 8 };
inline bool permanent(int why) { return why == kNotThere || why == kMismatch || why == kManifest || why == kBadUrl; }
constexpr int kTimeoutMs[4] = { 4000, 4000, 8000, 15000 };      // WinHTTP: resolve, connect, send, receive
constexpr int kMaxConnections = 2;                           // http requests open at once, whoever asks (the loader starts two jobs at most; this holds for any caller)

// One file of the remote (`rel`: a path under the base, '/' between parts) into the local file `dest`, whole or not
// at all. Any thread. `bytes`: its size.
bool get(const std::string& rel, const std::string& dest, std::string* error = nullptr, uint64_t* bytes = nullptr, int* why = nullptr);
// The remote's places.index into cache:places/places.index (start-up). False: not fetched - a copy cached before stays.
bool fetch_index(std::string* error = nullptr);
// Whether `root` is a folder of the remote's (a folder of the cache's).
bool remote_package(const std::string& root);

// WHAT OF A PACKAGE IS IN ITS CACHE FOLDER. `version`: the one wanted (the index's record); -1: any.
enum Have : int { kNothing = 0, kStandin = 1, kComplete = 2 };
int  have(const std::string& root, int version = -1);
inline bool complete(const std::string& root, int version = -1) { return have(root, version) == kComplete; }
// A cached copy the remote has replaced (review 2026-12-10, 43046a4e): the folder holds a package whose manifest is of an
// older version than `want_version` (the remote index's) - its marks are taken away, so that it is fetched again when
// the player comes near (ensure_standin asks the same of the marks' own version; this is for a folder fetched before
// the marks carried one). True: it was stale.
bool drop_if_stale(const std::string& root, int want_version);
// Step 1 and step 2 above (a worker's calls). `name`: the package's folder in the remote; `root`: cache:places/<name>;
// `far_files`: the stand-in's model files as the index names them (empty: the manifest's last level is asked).
// True when the folder holds at least that afterwards (nothing is fetched when it did already).
bool ensure_standin(const std::string& name, const std::string& root, int version, const std::vector<std::string>& far_files,
                    std::string* error = nullptr, uint64_t* bytes = nullptr, int* why = nullptr);
bool ensure_package(const std::string& name, const std::string& root, std::string* error = nullptr, uint64_t* bytes = nullptr, int version = -1, int* why = nullptr);

// TRYING AGAIN (the loader keeps one a package; seconds on any steady clock).
double retry_delay(int tries, bool permanent);      // after the `tries`-th failure in a row
struct Retry {
    int    tries = 0;
    double next_s = 0.0;
    bool due(double now_s) const { return now_s >= next_s; }
    void failed(double now_s, bool perm) { ++tries; next_s = now_s + retry_delay(tries, perm); }
    void ok() { tries = 0; next_s = 0.0; }
};

// THE CACHE'S BOUND. An entry a package folder; `used`: when it was last wanted (any clock that only grows);
// `pinned`: wanted in this run - never deleted. The folders to delete so that the rest fits `limit` bytes: the ones
// used longest ago first (of two the larger name first: the same answer every time).
struct CacheEntry { std::string name; uint64_t bytes = 0; int64_t used = 0; bool pinned = false; };
std::vector<std::string> pick_evictions(std::vector<CacheEntry> entries, uint64_t limit);
uint64_t cache_limit();                             // bytes (VIBE_PLACE_CACHE_MB)
void set_cache_limit(uint64_t bytes);               // (tests)
void touch(const std::string& root);                // this package is wanted now: `.used` written, pinned for the run
// The cache's folders measured (once a run, then kept up by the fetches) and the least recently used deleted until it
// fits. A worker's call (after a fetch). Returns how many folders went; `freed`: their bytes.
size_t evict(uint64_t* freed = nullptr);
uint64_t cache_bytes();                             // what the cache holds, as last measured

// Shutdown: jobs stop between two files (a request under way ends by its timeouts).
void cancel();
bool cancelled();

}  // namespace vibe::place_fetch
