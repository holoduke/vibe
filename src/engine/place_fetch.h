#pragma once
// PLACE PACKAGES FETCHED ON DEMAND (2026-12-10; docs/ARCHITECTURE.md "On-demand download of place packages").
//
// VIBE_PLACE_REMOTE=<base URL>: a folder of place packages that is not on this machine - `file:///C:/some/folder`
// (a local folder standing in for a server: the test) or `http://host[:port]/path` (WinHTTP). It holds what a
// shipped places folder holds: `places.index` (vibe_placepack --index) and a folder a package.
//   * At start-up the remote's index is fetched into cache:places/places.index (a few hundred bytes a package) and its
//     records are the run's (place_package.cpp make_records: a remote's index is not held to the cache's folders -
//     they fill in as the player comes near; a sealed package is checked file by file instead).
//   * A package's files are fetched when the loader first wants them: the eye within its reach (package_stream.cpp),
//     on a worker, the nearest first, two at a time - the manifest, then every file it names, each written whole or
//     not at all (a temporary file renamed into place) and, in a sealed package, checked against its size and
//     fnv1a64. Until then the place is nothing (its ground shapes are there: they are in the index).
// Nothing is uploaded; nothing is fetched without VIBE_PLACE_REMOTE.
// No engine types.

#include <cstdint>
#include <string>

namespace vibe::place_fetch {

bool on();                                  // VIBE_PLACE_REMOTE is set
const std::string& base();                  // its value, without a trailing '/'
void set_base(const std::string& url);         // (tests: another remote than the environment's; "" none)
// One file of the remote (`rel`: a path under the base, '/' between parts) into the local file `dest`, whole or not
// at all. Any thread. `bytes`: its size.
bool get(const std::string& rel, const std::string& dest, std::string* error = nullptr, uint64_t* bytes = nullptr);
// The remote's places.index into cache:places/places.index (start-up). False: not fetched - a copy cached before stays.
bool fetch_index(std::string* error = nullptr);
// Whether the package `id` is one of the remote's (its folder is the cache's) and its manifest is not here yet.
bool remote_package(const std::string& root);
bool complete(const std::string& root);
// A cached copy the remote has replaced (review 2026-12-10): the folder is complete, but its manifest is of an older
// version than `want_version` (the remote index's) - its `.complete` mark is taken away, so that it is fetched again
// when the player comes near. True: it was stale. (Without this a package fetched once was never fetched again: the
// index said version 2, the ground was version 2's, the model and colliders stayed version 1's for ever.)
bool drop_if_stale(const std::string& root, int want_version);
// The package whose folder in the remote is `name` (its folder name: the index names it so) made complete in `root`
// (cache:places/<name>): its manifest, then every file it names that is not
// here or (sealed) does not match. A worker's call. False, and why.
bool ensure_package(const std::string& name, const std::string& root, std::string* error = nullptr, uint64_t* bytes = nullptr);

}  // namespace vibe::place_fetch
